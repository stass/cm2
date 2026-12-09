# Snapshot design

A snapshot is a file that holds everything a cm2 machine needs to go on
exactly as it would have gone on, modeled time included. Two formats
exist. `cm2-emu` and the native API write and read **machine
snapshots**: of a native API stream, or, at a `pause` request on the
control channel, of a full-system stream. The `cm2-launcher` writes and
reads **paired snapshots**: one file that holds a header of the
launcher's, the machine snapshot of a full-system run, and QEMU's half.

Every byte of a machine snapshot is a saved form that the state schema
declares (`design-state-schema.md`, decision D27), the array's canonical
walk (`design-array.md` §7.8), or the container's framing. One root
table orders them, and one layout digest, the SHA-256 of a text derived
from all of those declarations, identifies the format, so no saved form
can change without changing which files a build reads. A restore builds
a fresh machine and hands each section to its owner's checked entry
point.

A paired snapshot is taken where QEMU stopped on a PAUSE reply. The
machine writes its half and reports it before it sends that reply, QEMU
writes its half through a migration to a file, and the launcher keeps
the pair only if nothing shows that QEMU's guest ran after the reply: no
felink frame, which the machine reports, and neither a RESUME event nor
a run state other than the migration's before the launcher has read
QEMU's half. Every attempt stops QEMU's VM itself and ends only once it
has started the VM again, unless the run ends QEMU first. A restore
starts `cm2-emu` from the machine half, and QEMU stopped with an
incoming migration, once a tag under the per-user key and the hashes of
the parts verify. The key lives in the user's state directory; only the
launcher reads it, and it also tags image manifests, under a label of
its own.

Decisions every reader must know:

- **One root table.** Every piece of the machine's saved state is a
  root: identity, funnel, timing, array, machine, sequencer and FEBI.
  One table lists them in restore order, and saving, restoring, the
  layout text and the machine's state digest all walk it (section 5.3).
- **Declared, never re-specified.** The machine's own state, the
  front-end funnel's and the identity record are owners in state schema
  files, as the sequencer's, the FEBI's and the cost model's are;
  the array's state is its item tables' canonical walk, followed by each
  modeled part's schema state (sections 5.1, 5.4).
- **One digest.** The header holds the magic, the stream's route and the
  layout digest, nothing else. The layout text covers every saved form's
  fields, kinds, counts and enumeration values, the route values, the
  resource at each position of the budget totals, the array's fields
  with their widths and index ranges, each part's form and the width of
  its length, the container's framing and the encodings. A build reads
  exactly the snapshots of its own digest, and no converter exists
  (sections 5.5, 8; decision D28).
- **The header names the route.** A machine snapshot holds a native API
  stream or a full-system stream, and its header names which by the
  recording header's route number. The save writes the route of the
  stream it saves, a restore refuses a route other than its caller's,
  and the funnel takes its route from the header, so the funnel's saved
  form holds none and the two can never disagree. The user-mode route
  has no snapshots (sections 2.3, 5.4).
- **Zeros are skipped, nothing else.** The array section lists the walk's
  elements in runs that skip zeros, so its meaning depends on no
  power-up value (section 5.4).
- **A rest point or nothing.** A machine is saved only between two calls,
  at a delivery point, before it stops; the save drains the array first,
  so no bundle is queued. A stopped machine is refused before anything is
  written and before `seq_save()` is called, with a diagnostic naming the
  stop (section 6.1).
- **Totals are saved.** The budget's use of every resource it never
  releases (microcycles, the recording's bytes), whose exhaustion is a
  modeled stop, is saved, so a restored run stops where the saved one
  would have; levels, such as host memory, follow from construction
  (section 5.1).
- **Identity by content.** A machine snapshot names the configuration,
  by its hash and its canonical text, the cost-model version, the strict
  switch and the initial FEBI EEPROM digest. A restore reads that
  identity first, in its own step, and then builds the machine from the
  snapshot's configuration, cost model and strict switch, so it needs no
  configuration given, and its caller has the configuration before
  anything is built; it refuses a given configuration that names
  another, and another EEPROM input; a paired snapshot's header also
  names the front end's identity, which the restore's launch must match
  (sections 5.4, 6.2, 6.4).
- **Paired snapshots on request, assembled by the launcher.** SIGUSR1 to
  `cm2-launcher run -O FILE` or `cm2-launcher restore -O FILE` makes the
  launcher send `pause` once QMP is idle, after a restore's joining; at
  the next pausable yield the machine writes its snapshot, reports
  `paused`, and only then replies with PAUSE. The launcher reads every
  report before it acts on a QMP message, so every message QEMU made after
  the PAUSE reply finds its attempt. One request makes one attempt. The
  attempt is a table that gives an action for every report and QMP message
  in every state, replies matched to their commands whatever the state. It
  stops the VM itself with QMP's `stop`, after which nothing of the PAUSE's
  can stop a running VM, and it ends only at the success of its `cont`, or
  with the run, which ends QEMU (section 6.3).
- **One file.** A paired snapshot is the launcher's header of 256 bytes,
  the machine half, QEMU's migration stream and the system disk's
  overlay, in that order. The header ends with a tag, an HMAC-SHA-256 of
  the header's other bytes, which hold each part's length and SHA-256
  (section 5.2).
- **`cm2-launcher restore`** restores a paired snapshot as a batch run or
  into a session it creates. It copies the parts out, starts `cm2-emu serve
  -r` on the machine half and QEMU with `-S` and `-incoming defer`;
  vme-remote sends nothing until the restored VM first starts, at the
  launcher's `cont`, and then a HELLO that sets RESUME, at which the
  machine begins the restored stream at the snapshot's delivery point
  (sections 6.4, 6.5).
- **The key** is one per user: 32 random bytes in
  `$XDG_STATE_HOME/cm2/key`, or `~/.local/state/cm2/key`, mode 0600,
  which only the launcher reads and which it checks at every use; its
  labels are `cm2 snapshot` and `cm2 image manifest` (section 5.6).
- **Binary traces.** A binary trace is a machine snapshot and a recording
  that starts from it, whose header names the snapshot digest;
  `cm2-emu replay` replays one, and `cm2-launcher replay` hands it a paired
  snapshot's machine half, which it checks against damage but not by
  its tag (section 6.7).
- **The project owner's decisions** (section 16): one key per user; a
  paired snapshot records the exchange disk's size, not its contents; one
  snapshot per run; SIGUSR1 as the only trigger; no compatibility across
  layouts; no restore into an existing session; `cm2-launcher replay`
  checks no tag; the configuration travels with the machine snapshot.

## 1. Context

### 1.1 The problem

A cold boot of the machine and a SunOS boot of the front end each take
minutes of host time, and a session lasts days. Tests, users and
debugging all want to start from a state reached once: a booted machine,
a booted guest, the moment before a divergence. The architecture promises
snapshots (design §2.4, decision D13), the front end's PAUSE exists to
pair them (`design-frontend.md` §6.4), and each subsystem that keeps state
writes and reads a saved form of its own (`design-state-schema.md`). What
is missing is the frame: one file that holds those forms, an order for
their restores, an identity for the format, a declaration of the state no
subsystem owns, and the taking and restoring of a pair of halves that two
processes make and a third assembles. The launcher also needs the
per-user key before it can seal an image, because the key tags image
manifests (`design-frontend.md` §5.4).

The hard parts are exactness, which holds only if a snapshot holds every
piece of state a run depends on and a restore rebuilds everything else; a
pair made by two processes that must describe one instant, assembled by
a third that sees each only through its own channel; untrusted input on
both sides, the machine's parsers for the machine half and QEMU's
unhardened loaders for QEMU's; and formats that change with the
subsystems.

### 1.2 Where it sits

A `cm2_machine_t` owns all state (design §3; the struct is at
`src/core/machine.c:84-112`). Decision D30 divides the work: `cm2-emu`
writes and reads machine snapshots and knows nothing of QEMU or of the
key, and the `cm2-launcher`, which starts and connects the processes of a
run, builds the paired file around a machine snapshot. This design
refines design §2.4's snapshot rule and key, decisions D13 and D28 and
item 5 of the front-end contract (design §10.2), and applies decision D30
to snapshots. It builds on:

- the state schema (decision D27): its generated encode, parse, digest
  and layout functions, the saved forms and restore entry points of the
  cost model, the sequencer and the FEBI (`cm2_timing_save()` and
  `cm2_timing_restore()`, `src/core/timing_impl.h:284-313`; `seq_save()`
  and `seq_restore_state()`, `design-sequencer.md` §7.1; `febi_save()`
  and `febi_restore()`, `src/febi/febi.h:532-548`), each parsing
  untrusted bytes and checking elements, then relations
  (`design-state-schema.md` §6.3);
- the array's one canonical walk, `array_canonical_state()`
  (`src/array/array.c:1312-1355`), its element restore
  `cm2_array_restore()` and its record restore
  `cm2_array_restore_inference()` (`include/cm2/array.h:573-599`), and
  its part interface, through which a modeled part's schema state is
  encoded, digested and restored (`design-router.md` §7.1);
- the front-end funnel, the one entry of every access (decision D19),
  whose state is its stream, its times and its credit
  (`src/frontend/funnel.c:85-103`), and the felink session, its control
  channel and the launcher of `design-frontend.md` §§5.9 and 6.4 to 6.8;
- the resource budget (`include/cm2/budget.h`), whose microcycle and
  trace-byte charges are never released (design §2.4);
- the publication of a trace in `design-array.md` §7.6: a staging
  directory under a random name, then `linkat()` into place, which the
  launcher repeats in Ruby for a paired snapshot;
- cm2's SHA-256 (`include/cm2/sha256.h`) in the machine, and Ruby's
  `Digest::SHA256`, `JSON`, `SecureRandom` and `openssl` in the launcher
  (`design-frontend.md` §14).

What other documents leave to this one:

| Document | Leaves here | Section |
|---|---|---|
| design §2.4, D13 | the formats; where the key lives, how it is created, the label of each use | 5, 6.6 |
| `design-state-schema.md` §§1.2, 2.3, 8, 11.5 | the container; the restore order; the layout text that detects a layout change; the machine's and the funnel's state; the machine-level snapshot-continue harness | 5.1, 5.3, 5.5, 11.3 |
| `design-sequencer.md` §§5.9, 7.5 | framing `seq_save()`'s form; the in-step check once the route is derived; destroying the machine after a refused restore; no bundle queued | 5.3, 6.1, 6.2 |
| `design-timing.md` §§6.11, 7.3 | recording the cost-model version; restoring only through `cm2_timing_restore()` | 5.4, 6.2 |
| `design-febi.md` §5.6 | the snapshot time `febi_restore()` checks a pending EEPROM write against | 6.2 |
| `design-array.md` §§5.9, 7.8, 8 | the format; the binary trace; the array's layout as part of the snapshot's | 5.4, 5.5, 6.7 |
| `design-partitions.md` §7.10 | a layout that covers each section's clocked-bundle count, each core's slot count and each output word's quarter tag | 5.5 |
| `design-microword.md` §7.8 | the control store's raw words, restored through its write funnel | 5.3 |
| `design-panel.md` §§7.7, 8 | the lights, as array items | 5.3 |
| `design-router.md` §§5.2, 5.3, 7.5 | the router's item-table fields and its schema state, saved, laid out and digested with the array | 5.4, 5.5 |
| `design-frontend.md` §§1.2, 5.3, 5.4, 5.9, 6.4, 6.5, 6.7, 7.6, 11.6, 17.1 | the machine snapshot a `pause` writes and the machine's going on from a restored stream at a resuming HELLO; when the launcher asks for a pair and keeps it; the pause request as an input; the key; raising the session clock; the restore-against-uninterrupted test | 6.3 to 6.6, 11 |

### 1.3 Terms

- **Snapshot:** a file holding a machine's state at a rest point. A
  **machine snapshot** holds the machine's state alone, and its header
  names its stream's **route** by the number the recording header gives
  it: 1 for the full-system route, 3 for the native API
  (`design-frontend.md` §5.3). A **paired snapshot** is the launcher's
  file: a header, a machine snapshot of the full-system route and QEMU's
  state.
- **Rest point:** a moment between two calls into the machine at which its
  funnel's stream has begun and not ended, its last completion equals its
  last reply (a delivery point, design §10.2), and the machine has not
  stopped.
- **Snapshot time, T:** the funnel's last completion at the rest point.
  The machine has been advanced to T.
- **Root:** one row of the root table: a piece of state with one saved
  form, one writer and one restore entry point. **Section:** a root's
  bytes in a file.
- **The machine half:** the machine snapshot inside a paired snapshot.
  **QEMU's half:** the migration stream (the **vmstate**) and the system
  disk's qcow2 overlay (the **disk part**). The machine half, the vmstate
  and the disk part are a paired snapshot's three **parts**.
- **Snapshot digest:** the SHA-256 of a machine snapshot's header and
  sections, which make up the whole file. **Layout text:** the text that
  states every rule by which a machine snapshot is read (section 5.5);
  the **layout digest** is its SHA-256.
- **Tag:** the HMAC-SHA-256, under the per-user key, of a use's label, a
  NUL byte and a message (section 5.6). A paired snapshot's tag has the
  label `cm2 snapshot` and covers its header up to the tag.
- **Configuration hash:** the SHA-256 of a configuration's canonical text
  (section 5.7).
- **Total** and **level:** a budget resource whose charges are never
  released, such as microcycles, and one charged while held and released
  when given back, such as host memory.
- **Session:** in this document, the felink session that `cm2-emu
  serve` runs, from HELLO to its end (`design-frontend.md` §6.5). A
  **session run** is the launcher's run on a session directory, whose
  disk and guest clock persist from run to run; a **batch run** discards
  its overlay when it ends (`design-frontend.md` §§5.5, 6.7).
- **PAUSE** and **PAUSABLE:** the vme-remote protocol's reply flag by
  which the machine asks QEMU to stop its VM at a yield, and the yield
  flag by which QEMU says that it can stop there without running another
  instruction (cm2-qemu `docs/interop/vme-remote.rst` *Pausing*;
  `design-frontend.md` §6.4).
- **B, H** and **A:** the guest clock's base, the seconds since 1970 at
  which the guest's clock reads virtual time 0; a session's high-water
  mark, an upper bound on every time the guest can have written to its
  disk; and the allowance, 86,400 s, by which a session run keeps H ahead
  of the guest's time (`design-frontend.md` §6.7).
- **Control channel:** the line protocol on descriptor 4 through which the
  launcher asks `cm2-emu` for `pause`, `check` and `end`, and the
  machine reports what it did (`design-frontend.md` §5.9).
- **QMP pair:** the socket pair over which the launcher speaks QMP to
  QEMU, QEMU's end being its descriptor 5 (section 6.8).
- **Attempt:** the launcher's work on one snapshot request, from the
  `paused` report to the end that section 6.3 gives. **QMP idle:** QMP is
  negotiated, a restore's joining has ended, and no command is
  outstanding (section 6.8).
- **Binary trace:** a machine snapshot and a recording that starts from
  it, whose header names the snapshot digest (section 6.7).

## 2. Requirements

### 2.1 Functional

- **F1. Machine snapshots.** A machine driven through the native API is
  saved at any rest point and restored, through `cm2_machine_save()` and
  `cm2_machine_restore()`.
- **F2. Paired snapshots.** A full-system run takes one at the user's
  request, at a pausable yield: `cm2-emu` writes the machine half,
  and the launcher pairs it with QEMU's half. `cm2-launcher restore`
  restores one as a batch run or as a session.
- **F3. Exact continuation.** A restored machine goes on exactly as the
  saved one would have: the same replies, completion times and credits,
  the same state digests, inference record and stop record, budget stops
  included, the same modeled time (design §12.1).
- **F4. Identity.** A snapshot names its machine as a recording does, by
  the configuration, whose canonical text it carries, the cost model and
  the initial FEBI EEPROM digest, and also names the strict switch; a
  paired snapshot's header also names the front end's identity. A
  restore builds the machine from the snapshot's configuration, cost
  model and strict switch, with no configuration given; a restore given
  another configuration or another EEPROM input, or a launch with
  another front end, fails (design §1.3; `design-frontend.md` §6.4).
- **F5. Declaration.** Every piece of saved state is declared once, in a
  state schema file or in the array's item tables, and the format frames
  those declarations without restating them (decision D27).
- **F6. Stopped machines.** A snapshot of a stopped machine is refused
  before anything is written and before `seq_save()` runs, naming the
  stop.
- **F7. Untrusted input.** Every parse is bounded, no input drives
  recursion, and a refusal is a diagnostic that leaves no machine behind;
  QEMU reads only bytes the key vouches for (design §2.4).
- **F8. Layouts.** A change to any saved form, to the array's item tables,
  to a part's form, to the framing or to an encoding changes which files a
  build reads; a reader refuses another layout with a diagnostic and never
  misreads it.
- **F9. The key.** Where it lives, how the launcher creates it, how every
  use checks it, and one label per use, for snapshots and image
  manifests.
- **F10. Binary traces.** A recording made from a restored machine names
  its starting snapshot, and replay reproduces it.
- **F11. Tests.** Machine-level snapshot-continue harnesses; the
  machine's `pause` and `check` and its resuming HELLO against a
  synthetic QEMU side and a synthetic control program; the launcher's
  attempt and joining against a fake `cm2-emu` and a fake QEMU;
  scenarios with QEMU; and fuzzing or property tests of every parser.

### 2.2 Non-functional

- **N1.** Dependencies: `cm2-emu` adds none, its SHA-256 being the
  vendored code cm2 already uses; the launcher uses Ruby's standard
  library, with its `openssl` extension for the tags and `JSON` for QMP,
  as design §2.2 records (section 14).
- **N2.** Snapshots of machines up to 65,536 processors, in time and size
  linear in their state (section 12).
- **N3.** No host time in a run: the waits of taking and joining end on
  QEMU's events and replies and on the machine's reports, never on
  timeouts, and nothing QEMU reports about host time enters the machine
  (decisions D8, D24).
- **N4.** POSIX calls only in `cm2-emu`, behind the platform layer
  where hosts differ; portable Ruby in the launcher, with its host
  differences in one module (section 13).
- **N5.** Proportionate security: the guarantees of design §2.4 and no
  sandboxing.

### 2.3 Non-goals

- **The user-mode route's snapshots.** Design §2.4 says what they hold.
  The route is a fallback decided only if it is built
  (`design-frontend.md` §1.5); its design then adds the route to the
  table of routes that have snapshots (section 5.4) and its root under
  the rules of sections 5.3 and 8; this design's save and restore refuse
  the route.
- **Stopped machines, converters, several layouts per build** (sections
  6.1, 8).
- **More than one snapshot per run, snapshots at a modeled time, and
  retried attempts:** a run takes one snapshot, on SIGUSR1, and a user
  whose attempt was discarded sends SIGUSR1 again (sections 6.3, 16).
- **A paired snapshot with a CD or the guest network attached**
  (`cm2-launcher run -C`, `cm2-launcher run -N`; section 6.3).
- **QEMU's internal snapshots** (`savevm`, `loadvm`); a `loadvm` ends
  vme-remote's exchange (`design-frontend.md` §6.4).
- **Compression and encryption** of snapshot files.

## 3. Design overview

### 3.1 The core idea

A snapshot is the list of a machine's roots, each in the saved form its
declaration gives. The container adds three things: the order, which
follows from what each restore reads; the identity, which says which
machine to build; and the layout digest, which makes any changed rule of
reading a different format by construction, because the text it hashes
is generated from the same declarations that drive the encoders and
decoders.

A paired snapshot puts a machine snapshot of the full-system route
beside QEMU's half under one tag. The machine half is an ordinary
machine snapshot: `cm2-emu` writes it without knowing that it is paired,
and the launcher handles it as bytes with a hash (decision D30). The
pair's soundness rests on two facts: the machine's state changes only
when a frame arrives, and QEMU's guest cannot run without QEMU first
reporting it. So if no frame arrived after the PAUSE reply and QEMU
reported no resume before the launcher had read QEMU's half, the two
halves describe the same delivery point. The argument has one exception,
which the design leaves to the user: a block command typed in QEMU's
monitor during an attempt, which changes the disk files without running
the guest or sending a frame (section 6.3, *The exception*); a `loadvm`
closes vme-remote's connection, which the machine sees. Three processes
take part, and two orders carry that argument across them. The machine
reports its half before it sends the PAUSE reply, and the launcher reads
every report before it acts on a QMP message, so every message QEMU
makes after the PAUSE reply, a resume included, finds its attempt. A
`check` round trip after the launcher has written the file shows it
every frame that QEMU sent before its half was saved, and QEMU's run
state at the decision shows that its guest did not run while the
launcher copied. Taking one is a small table of states, reports and QEMU
messages. It stops the VM itself with QMP's `stop`, after which nothing
of the PAUSE's can stop a running VM, and its one way to end is the
success of its `cont`; so while the launcher lives, no failure leaves
the guest stopped: the run's own end ends QEMU or finds it gone.

### 3.2 Diagram and data flow

```text
 a machine snapshot, written by cm2-emu and the native API
 +-----------------------------------------------------------------+
 | header      CM2SNAP, route, layout digest                       | snapshot
 | section 1   identity: configuration hash and text, cost model,  | digest =
 |             strict, initial EEPROM digest                       | SHA-256 of
 | section 2   funnel: stream, times, credit; T = last completion  | the file
 | section 3   timing: cm2_timing_save()                           |
 | section 4   array: runs over the canonical walk; parts' forms   |
 | section 5   machine: budget totals, inference record            |
 | section 6   sequencer: seq_save()                               |
 | section 7   FEBI: febi_save()                                   |
 +-----------------------------------------------------------------+

 a paired snapshot, written by the launcher
 +-----------------------------------------------------------------+
 | header      CM2PAIR, version, identity, base image, B, T,       | 256 bytes
 |             exchange disk size, each part's length and SHA-256; |
 |             tag: HMAC-SHA-256(key, "cm2 snapshot" NUL header)   |
 | machine     a machine snapshot of the full-system route         | the machine
 |   half                                                          | half
 | vmstate     QEMU's migration stream                             | QEMU's half
 | disk part   the system disk's qcow2 overlay                     |
 +-----------------------------------------------------------------+

 take: SIGUSR1 to the launcher -> "pause", sent while QMP is idle
   -> cm2-emu, at the next PAUSABLE yield: writes
      RUN/machine.snapshot, reports "paused saved DIGEST T", then
      replies with PAUSE
   -> the launcher reads "paused" and sends stop, which QEMU runs only
      after it has applied the PAUSE reply
   -> at stop's reply: migrate to RUN/vmstate -> MIGRATION completed
   -> write the paired file in a staging directory, hashing the parts
   -> "check" -> "checked still" -> query-status; at its reply, no
      RESUME since "paused" and the VM in postmigrate or
      finish-migrate: publish
   -> query-status until not finish-migrate -> cont -> its success
      ends the attempt
   "checked moved", RESUME or "ended" discards; every path after
   "paused" ends in cont, or in the run's end

 restore: key -> magic, version and tag -> launch checks
   -> directories -> copy the parts, hashing
   -> cm2-emu serve -r RUN/restore.snapshot -s ... -> "ready CONFIG T"
   -> QEMU with -S and -incoming defer
   -> no frame: vme-remote waits for the VM's first start
   -> QMP negotiated -> migrate-incoming -> completed -> cont
   -> inside cont: HELLO with RESUME and start_ns T
      -> fe_begin_restored() -> HELLO_REPLY -> serving
```

## 4. Invariants

**SN1. Every root once, in table order.**
- *Statement.* A machine snapshot holds each root exactly once, in the
  root table's order, and saving and restoring act on the same roots in
  the same order.
- *Why it holds.* Save and restore iterate one table (section 5.3); the
  reader requires each section's id to be the next row's.
- *What would violate it.* A save or restore step outside the table.
- *How it is checked.* The container tests refuse each section out of
  order, missing and doubled (section 11.2); the snapshot-continue
  harnesses.

**SN2. Restored state enters only through its owner.**
- *Statement.* No byte of a snapshot reaches machine state except through
  an owner's restore entry point: the generated restore of a schema root
  or the owning file's entry point of a private one
  (`fe_restore_state()`, `machine_restore_state()`,
  `seq_restore_state()`), `cm2_timing_restore()`, `febi_restore()`,
  `cm2_array_restore()`, `cm2_array_restore_inference()` and each
  part's restore hook.
- *Why it holds.* The rows call only those functions; no file in
  `src/snap/` includes a schema file's private include, so no container
  code can reach a private owner's hooks (`design-state-schema.md` §5.1);
  and each owner's restore is the only reader of its form.
- *What would violate it.* A container that writes a member directly.
- *How it is checked.* The readability review; fuzzing under the
  sanitizers (section 11.6).

**SN3. A refused restore leaves nothing.**
- *Statement.* When any check refuses, `cm2-emu` returns no machine.
  A paired restore that the launcher refuses before it makes its
  directories has created nothing; one that fails later ends the run
  `launch-failed`, ends the machine and QEMU if it started them, and
  removes the session directory it made and the copies it made in the
  run directory, which keeps only `machine.err` and the result file.
- *Why it holds.* A restore builds a machine of its own and destroys it at
  every refusal. The launcher checks the key, the header and the launch
  before it creates anything, starts `cm2-emu` only after the parts'
  hashes pass and QEMU only after the machine has reported `ready` with
  the header's time, and every failure after that point takes section
  6.4's one cleanup.
- *What would violate it.* An early return that keeps the machine, a copy
  or the session directory.
- *How it is checked.* A refusal test at every step, under
  `make check-asan` for the machine, which fails on a leak, and against
  fakes for the launcher (section 11.4).

**SN4. Exact continuation.**
- *Statement.* For the same subsequent inputs, a machine restored from a
  snapshot taken at a rest point gives the replies, state digests,
  inference record, stop record and modeled time the saved machine gives,
  budget stops included.
- *Why it holds.* Every member of the structs that hold machine state is
  declared: the schema's generator writes the structs of the machine, the
  funnel and the subsystems from their lines, each member storing a saved
  field or saying why it is not state (`design-state-schema.md`
  invariant S1), and the array's state is its tables' canonical walk. The
  saved set of every owner, canonical and parameter fields
  (decision D27), is everything subsequent behavior reads; everything
  else is derived, rebuilt or the caller's (section 5.1); and the rest
  point leaves nothing in flight.
- *What would violate it.* A member whose `means` text calls it not state
  while a later step reads it, such as a field marked transient that a
  slot reads.
- *How it is checked.* The snapshot-continue harnesses at random rest
  points with the fast paths toggled, one of them run against a budget
  limit and one across a pending EEPROM write (section 11.3).

**SN5. Taking a snapshot changes nothing in the machine.**
- *Statement.* For the same frames, a machine that has been saved gives
  the replies, state digests, inference record and modeled time it would
  have given unsaved. A paired snapshot changes the stream itself, and
  only through what the recording carries: the pause request, the PAUSE
  flag of one reply, and the frames QEMU sends from its stop on. QEMU's
  clock can move on before the stop, at most to the next yield's time,
  one quantum after the last reply, and the withheld yields go out
  without PAUSABLE (`design-frontend.md` §6.4), so the guest's later
  timing can differ from a run that took no snapshot; the machine's
  response to the frames it receives cannot.
- *Why it holds.* Saving drains the array, which changes when bundles
  execute, never what they do (decision D3), and otherwise only reads.
  The pause request is an input of the stream (`design-frontend.md`
  §§5.3, 6.5), and the recording holds every frame as the machine
  received it.
- *What would violate it.* A save that commits state, such as a counter.
- *How it is checked.* A script run with a save at a rest point and the
  same script run without one give equal replies and digests (section
  11.3); the recording of a run that took a paired snapshot replays,
  pause flags included, on a machine that takes none (section 11.4).

**SN6. A pair is sound or absent.**
- *Statement.* A published paired snapshot's halves describe the same
  delivery point.
- *Why it holds.* The machine writes its half at the delivery point that
  the PAUSE reply ends, before it sends that reply, and its state changes
  only through frames. Section 6.3 (*Why the check is sound*) shows that
  every frame that could reach QEMU's half is in the felink socket before
  the launcher sends `check`, so that the machine's answer shows it; that
  a RESUME QEMU made before it read the deciding `query-status` reaches
  the launcher before that reply; and that the reply's run state shows
  the VM not started since the migration completed. The guest's disk
  changes only while the guest runs. The launcher sends `pause` only once
  QMP is negotiated, so QEMU drops none of the events the attempt reads,
  and it discards the attempt on `checked moved`, RESUME, `ended` or
  another run state between `paused` and that reply.
- *What would violate it.* A frame sent without the global lock that the
  device's `pre_save` check of a busy link misses (`design-frontend.md`
  §6.4, option B of its §16.3); a command typed in QEMU's monitor during
  an attempt that changes QEMU's half with no frame and no RESUME, such
  as a block command that writes the disk files (section 6.3, *The
  exception*; section 10); a vme-remote that let a load's reset pass
  without closing its connection; a QEMU that sent an event out of
  its order with the replies, which the QMP spike checks (section 16); a
  launcher that decided before the `check` was answered.
- *How it is checked.* The machine's `pause` and `check` tests and the
  launcher's attempt tests, which hold back each report and message so
  that it arrives in either order (section 11.4); the cm2-qemu tests
  `remote-pause`, `remote-pause-hold`, `remote-pause-reset` and
  `remote-loadvm` (`design-frontend.md` §11.5).

**SN7. QEMU loads only key-vouched bytes.**
- *Statement.* The parts a restore hands to `cm2-emu` and QEMU are,
  byte for byte, those whose SHA-256 the paired header records, under a
  tag that verified with this user's key.
- *Why it holds.* The tag is checked before any field of the header is
  believed and before anything is copied; the magic and the version,
  read before it, only choose the diagnostic. Each part is hashed as it
  is copied into a private directory, and the machine and QEMU are
  spawned only after every hash matches. `cm2-launcher replay`, which
  checks no tag, starts no QEMU: it hands only the machine half to `cm2-emu
  replay`, which reads it as any untrusted machine snapshot (section
  6.7).
- *What would violate it.* A copy QEMU opens that is not the one hashed;
  the same user can make one between the check and the open (section
  10).
- *How it is checked.* Tests with a changed tag, a changed byte in each
  part and another user's key (section 11.4).

**SN8. Only whole snapshots under a name.**
- *Statement.* The name a paired snapshot is taken to holds a complete
  snapshot or nothing, and the launcher reads the machine half only after
  the machine has reported it whole.
- *Why it holds.* The launcher writes the paired file in a staging
  directory and publishes it with `File.link`, which refuses an existing
  name (section 6.3); the machine reports `paused saved` only after it
  has written and closed its `-O` file, and removes the file when the
  write fails.
- *What would violate it.* Writing the target directly, or renaming over
  a name.
- *How it is checked.* A write error, an interrupted take and a target
  that appears during the take each leave no file and no staging
  directory.

**SN9. Never read under another layout.**
- *Statement.* A reader parses a section only when the file's layout
  digest is its own, and the layout text covers every declared rule by
  which a byte of a machine snapshot is read.
- *Why it holds.* The header holds the digest and nothing else that
  could stand in for it. The text is written by the same declarations
  that drive the encoders and decoders: the schema generator's layout
  function from the model it emits the encode and parse from, the array's
  lines from the item tables its walk reads, each part's from its schema,
  the root lines from the table, the budget totals' line from the
  enumeration their hooks index, and the framing, encoding, run and
  part-framing lines from the constants beside the code that applies
  them (section 5.5).
- *What would violate it.* A change to the framing, an encoder, the run
  writer or the part framing that leaves the constant line beside it
  unchanged; a positional field whose positions no line names; a change
  of meaning that no declaration states, such as a field's unit.
- *How it is checked.* `test_snapshot_layout` pins the digest and prints
  the text; the golden snapshot changes when any encoding does, so an
  encoding change with an unchanged digest fails it; golden tests of each
  constant line's code (section 11.2).

**SN10. No host paths in what cm2 writes.**
- *Statement.* No field of a machine snapshot or of the paired header
  holds a host path, and the disk part names no backing or data file.
  The vmstate is QEMU's format, which cm2 does not parse; that it names
  no host path rests on QEMU's migration descriptions and on the
  scenario below, not on a check.
- *Why it holds.* No field of either format holds a path; the disk part
  passes the image header check, which refuses a backing or data file
  name (`design-frontend.md` §5.4).
- *What would violate it.* A field added to either format that holds a
  path; a QEMU device whose migration description saves one.
- *How it is checked.* A scenario searches the vmstate for the run
  directory's and the home directory's paths (section 11.5).

**SN11. A tag verifies for one use.**
- *Statement.* A tag made for one use never verifies for another.
- *Why it holds.* One function of the launcher's key module makes every
  tag and puts the use's label and a NUL byte before the message; the
  labels differ and hold no NUL (section 5.6).
- *What would violate it.* A tag computed outside `Cm2fe::Key.tag`, which
  the test that no other file names `OpenSSL::HMAC` finds.
- *How it is checked.* Cross-use tests (section 11.2).

**SN12. The restored stream starts at T.**
- *Statement.* The restored funnel sees no frame stamped before T, and its
  first frame is QEMU's first after the load.
- *Why it holds.* In a QEMU started with `-incoming`, vme-remote sends
  nothing until the VM first starts (`design-frontend.md` §6.4,
  *Opening the exchange*), and QEMU starts with `-S`, so its VM runs
  only after the launcher's `cont` (QEMU `system/vl.c:3174-3175`;
  `migration/migration.c:697-729`), which the launcher sends after the
  load's `completed`. At that start the device sends HELLO with RESUME
  and `start_ns` T, the last reply it migrated, and the session begins
  the restored stream only at a HELLO that carries both, with T the
  restored delivery point's time (section 6.5). Every later frame keeps
  the time rules from T. A reset between the load and the start makes
  the device forget the migrated facts, so it sends no HELLO and the
  restore fails.
- *What would violate it.* A vme-remote that sent a frame before the
  VM's first start, or a session that accepted a HELLO without RESUME,
  or with another `start_ns`, under `-r`.
- *How it is checked.* The joining tests (section 11.4); the cm2-qemu
  test `remote-resume` (`design-frontend.md` §11.5).

**SN13. Every attempt resumes the VM it stopped.**
- *Statement.* An attempt ends only at the success reply of its `cont`,
  which it sends after the success of its own `stop` and once no other
  command is outstanding; or with the run, which then ends QEMU or finds
  it gone. From that `stop` on, nothing of the PAUSE's can stop a
  running VM, so the VM runs when the attempt ends, whatever the machine
  reported or failed to report.
- *Why it holds.* The attempt sends `stop` when it reads `paused`. QEMU
  runs it only after it has applied the PAUSE reply, the `stop` leaves
  the VM stopped, and from then on the PAUSE is pending only while the
  VM is stopped, so the PAUSE's bottom half, which stops the VM only
  while the PAUSE is pending, never finds it running (section 6.3, *Why
  the attempt stops the VM itself*). An attempt is the table of section
  6.3, which gives an action for every report and message in every
  state: every cell that leaves Stopping leads to Migrating or to
  Resuming, decided, every cell that leaves Migrating leads to Resuming,
  and Resuming sends `cont` once the migration has ended and QEMU has
  left `finish-migrate`. The cells that end the run instead end QEMU
  with it, and every other run ending reaches the attempt through
  `abandon`. Replies are matched to their commands in every state, so a
  late reply finds its cell. No step of the argument rests on a report
  of the machine's, so a machine that falls silent at any point leaves
  it whole.
- *What would violate it.* An exit from an attempt outside the table,
  such as an early return on a write error; a message the table does not
  cover, which the table's load-time check and the classifier's test rule
  out (section 7.2); a way to start the VM that does not run the
  device's state-change handler, which `resume-callers` finds
  (`design-frontend.md` §11.5); a bottom half that stops the VM without
  checking that the PAUSE is pending; a QMP command that QEMU runs
  outside the BQL, which out-of-band execution would allow and which the
  launcher never enables (section 6.8).
- *How it is checked.* One test per cell of the table that can occur,
  each requiring that the attempt ends only at the success of a `cont`
  sent after the success of its `stop`, with a failed write of the
  machine half, both arrival orders of a terminal status and a reply,
  and the machine's end in each state among them (section 11.4); the
  cm2-qemu test `remote-pause-stop`, which runs the PAUSE's bottom half
  after the attempt's `stop` and `cont` and requires a running VM
  (`design-frontend.md` §11.5); the property test over message sequences
  (section 11.6).

## 5. Data model

### 5.1 What a snapshot holds

The two structs that hold the machine's own state, `struct cm2_machine`
(`src/core/machine.c:84-112`) and `struct fe_funnel`
(`src/frontend/funnel.c:85-103`), are private owners of state schema
files (section 5.4). The generator writes each struct from its file's
`member` lines, and each member's `means` text says which saved fields
it stores or why it is not state (`design-state-schema.md` invariant
S1), so no member exists without that statement, which review and the
snapshot-continue harnesses check. The table summarizes where each piece
of state goes; the schema files are the binding list.

| State | In the snapshot | Why |
|---|---|---|
| configuration (its hash and its canonical text), cost-model version, strict switch, initial FEBI EEPROM digest | identity root | they name the machine; the restore builds from them, the configuration from its text (section 6.2) |
| fast paths, budget limits | no: the restoring caller's | fast paths change no machine state (design §12.1); limits are the process's policy |
| the stream's posting switch | funnel root | `fe-posting` decides it where a stream begins; a restored stream has begun, so it keeps the snapshot's switch (section 6.2) |
| the stream's route | the header | the save writes the route of the stream it saves (section 6.1), and the restore gives the funnel the header's route (section 6.2); the end of the run selects the disconnected image by it, and the recording's header names it (`design-frontend.md` §§5.1, 5.3, 6.5) |
| budget totals: microcycles executed, the recording's bytes | machine root | exhausting either is a modeled stop (design §2.4), so a restored run must stop where the saved one would have |
| budget levels: host memory | no | construction charges them (`src/array/array.c:255`, `src/seq/seq.c:239`), and destruction releases them |
| funnel: stream, last completion, last reply, the pair before the latest delivery point, credit | funnel root | the contract's state (design §10.2) |
| the funnel's count of records drawn | no: a member | it counts the records since the stream began or was restored, which END reports, so a binary trace's END counts its own (`src/frontend/funnel.c:1178-1205`) |
| cost model's state | timing root | `design-timing.md` §5.2 |
| array's canonical state, the lights included | array root | `design-array.md` §7.8; `design-panel.md` §8 |
| each modeled part's schema state, such as the router's | array root, after the walk | `design-router.md` §7.5 |
| inference record | machine root | the record is compared (`design-array.md` §5.9), and a restored halt sample records into it |
| whether the native API drives the stream | no: the restoring caller's | `cm2_machine_restore()` gives the native API the stream, and `cm2-emu serve -r` and `cm2-emu replay` drive it themselves (`design-sequencer.md` §7.3) |
| sequencer: cores, memories, host generation | sequencer root | `design-sequencer.md` §5.9 |
| FEBI units and Nexus, EEPROM bytes and pending write | FEBI root | `design-febi.md` §5.6 |
| event queue | no: it holds no state of its own | its one kind of event is a unit's accepted EEPROM write, whose commit time the FEBI root holds; the scheduler reads it from the FEBI (`src/febi/febi.h:424-430`; `design-sequencer.md` §6.12) |
| warning log | no: a member | it reports what this process loaded and identified, and no result reads it; a restored store is dirty, so the first slot each core runs identifies it again (`design-sequencer.md` §§5.9, 6.11) |
| stop record | no: a stopped machine is refused | a restore builds a running machine (`design-state-schema.md` §16, question 3) |
| bundles issued ahead of the array | none: the save drains | decision D3 |
| the Nexus route, reach, timing profile, chip kinds, slot environment, port wiring, port stamp, skipped periods | no: members | derived from the configuration, the cost model or committed R0, wiring, or set by each operation before it is read |
| recording state | no: members | a restored run starts a recording of its own (section 6.7) |
| QEMU's machine state and the system disk | QEMU's half | paired snapshots only, beside the machine half |
| the front end's identity, the base image, the guest clock's base, the exchange disk's size | the paired header | the launch a restore must repeat (section 6.4) |
| exchange disk contents | no: its size alone | the disk is an input of each run (section 6.3; the project owner's decision, section 16) |

**Size.** A snapshot's size follows from the configuration and, for a
paired snapshot, from the guest's memory and disk, which the budget and
the disk's virtual size bound already. Taking one is the user's request,
never a guest action, so it draws on no allowance of the budget's (design
§2.4).

### 5.2 The files

All integers are little-endian, as in the owners' saved forms.

**A machine snapshot,** which `cm2-emu` and the native API write
and read.

*Header,* 41 bytes:

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | magic `CM2SNAP` and a NUL byte |
| 8 | 1 | the stream's route, numbered as in a recording's header: 1, full-system; 3, native API (section 5.4) |
| 9 | 32 | layout digest (section 5.5) |

The header has no other field. Everything else a reader must know about
the format lies under the digest. The reader checks the magic, then the
digest, then the route, so a file of another layout is refused for its
layout whatever its route byte says, and the meaning of the route byte
lies under the digest too (section 5.5).

*Sections,* one per root, in table order. A section is the root's id, 4
bytes, followed by blocks, each a 4-byte length L and L bytes. A **data
block** has L from 1 to 1,048,576; the **end marker**, a block with L
= 0, ends the section. Data blocks are canonical: every data block but a
section's last holds 1,048,576 bytes, so a section has one encoding, and
a reader refuses a data block shorter than that which another data block
follows. The blocks carry the root's payload, so a writer streams a
section without knowing its length, and a reader bounds each section by
its root's bound as it reads.

The file ends after the last section. A machine snapshot is its header
and its sections, so the SHA-256 of the file is its snapshot digest.

**A paired snapshot,** which the launcher writes and reads: a header of
256 bytes, then the machine half, the vmstate and the disk part, with
the lengths the header gives; the file ends after the disk part's last
byte.

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | magic `CM2PAIR` and a NUL byte |
| 8 | 4 | format version, 1 |
| 12 | 4 | reserved, zero |
| 16 | 32 | the front end's identity hash (`design-frontend.md` §7.4) |
| 48 | 32 | the base image's SHA-256; zero for a blank-disk lineage |
| 80 | 4 | the guest clock's base B, seconds since 1970, below 2^31 (`design-frontend.md` §6.7) |
| 84 | 4 | reserved, zero |
| 88 | 8 | the snapshot time T, in nanoseconds, below 2^63 |
| 96 | 8 | the exchange disk's size in bytes, at most 2^40; 0 for none |
| 104 | 8 | the machine half's length, 97 to 2^40: no machine snapshot is shorter than a header and seven sections that each hold only an id and an end marker |
| 112 | 32 | the machine half's SHA-256, its snapshot digest |
| 144 | 8 | the vmstate's length, 1 to 2^40 |
| 152 | 32 | the vmstate's SHA-256 |
| 184 | 8 | the disk part's length, 104 to 2^40, a qcow2 version 3 header's length at least |
| 192 | 32 | the disk part's SHA-256 |
| 224 | 32 | the tag: HMAC-SHA-256 under the per-user key of the label `cm2 snapshot`, a NUL byte and bytes 0 to 223 (section 5.6) |

The header holds what the launcher needs before it starts anything: the
front end that ran (the identity, the base image and the exchange
disk's size), the clock (B and T, for rule 7 of `design-frontend.md`
§6.7), and each part, by length and hash. It names no layout: the
machine half carries its own layout digest, which `cm2-emu` checks
when it reads the half. T is also inside the machine half, as the
funnel's last completion; the machine reports it in `ready`, and the
launcher requires the two to agree (section 6.4). The version changes
with any change to the header, and a launcher reads only its own
(section 8).

### 5.3 The root table

`src/core/machine.c` holds the table, because the machine owns every
root's state and holds the pointer to each part:

```c
/* What a row's reader reads and fills, row by row. */
typedef struct machine_snap_in {
	fe_route_t		 route;		/* the header's */
	const cm2_config_t	*given;		/* the caller's, or NULL */
	cm2_config_t		 config;	/* row 1 parses it */
	machine_identity_t	 identity;	/* row 1 reads it */
	cm2_machine_t		*machine;	/* NULL before the build */
	uint64_t		 time_ns;	/* T, row 2 */
} machine_snap_in_t;

/* One root: a piece of state with one saved form. */
typedef struct machine_root {
	uint32_t	 id;
	const char	*name;		/* diagnostics, the layout text */
	/* Write the payload to the open section's sink. */
	cm2_status_t	(*save)(cm2_machine_t *m,
			    const cm2_schema_writer_t *out, cm2_error_t *error);
	/* Read the open section's payload, apply it and close the section. */
	cm2_status_t	(*restore)(machine_snap_in_t *in, snap_reader_t *r,
			    cm2_error_t *error);
	/* Write the root's lines of the layout text. */
	void		(*layout)(const cm2_schema_writer_t *out);
	/* The root's part of the machine's state digest; NULL: none. */
	cm2_status_t	(*digest)(cm2_machine_t *m, bool with_memory,
			    uint64_t *digest, cm2_error_t *error);
	/*
	 * Whether a and b differ in the root's fields of set,
	 * CM2_SCHEMA_SAVED or CM2_SCHEMA_COMPARED, read without the save's
	 * checks, so stopped machines compare too; memory, which only the
	 * array holds, is compared when with_memory.
	 */
	cm2_status_t	(*differs)(cm2_machine_t *a, cm2_machine_t *b,
			    uint32_t set, bool with_memory, bool *differs,
			    cm2_error_t *error);
} machine_root_t;
```

The writer needs nothing but the machine, so `save` takes it directly.
The build's parameters reach the restore's second step as its argument
(section 6.2), not through `machine_snap_in_t`.

| Id | Root | Written by | Restored by | Payload bound | State digest |
|---|---|---|---|---|---|
| 1 | identity | `machine_identity_encode()` | `machine_identity_restore()`; the configuration parsed from its text and checked against its hash, then against the caller's configuration, if given; nothing is built, and the restore's second step builds the machine from this row before row 2 (section 6.2) | 1,093 bytes | none |
| 2 | funnel | `fe_save()` | `fe_restore_state()` with the header's route; `fe_begin_restored()` later, by the caller | `fe_saved_max_bytes()`, 63 bytes | none |
| 3 | timing | `cm2_timing_save()` | `cm2_timing_restore()`, then `cm2_timing_check_at()` with T | `CM2_TIMING_STATE_BYTES`, 26 bytes | `cm2_timing_digest()` |
| 4 | array | `array_snapshot_write()` | `array_snapshot_read()` | the walk, then each part's bound (5.4) | `cm2_array_state_digest()` |
| 5 | machine | the generated encode of `cm2_machine` | `machine_restore_state()` | the generated bound, 18 + 10 × (`CM2_INFERENCE_COUNT` − 1) bytes: 988 for a registry of 97 inferences | none |
| 6 | sequencer | `seq_save()` | `seq_restore_state()` | `seq_saved_max_bytes()` | `seq_state_digest()` |
| 7 | FEBI | `febi_save()` | `febi_restore()` with T | `febi_saved_max_bytes()` | `febi_digest()` |

**The order** follows from what each restore reads. Identity comes
first, so another machine is refused before any is built, and a caller
has the configuration before it builds anything, with no seek: the
restore reads the file once, in order (section 6.2). The funnel comes
second because its last completion is T, which two later checks read:
the timing row's check that the next slot starts no later than the
longest slot after T's first tick, and `febi_restore()`'s check of a
pending EEPROM write. The array comes before the machine root, whose
relation compares each inference's first cycle with the array's restored
cycle count; within the array the counter comes first, by the walk's
order (`design-array.md` §7.8), and the parts' forms follow the walk.
The sequencer comes after the timing state, the array and the machine
root: its restore takes the halt sample of each core restored not
running, at the next cycle to issue, and records into the inference
record, which must hold the snapshot's entries first
(`design-sequencer.md` §5.9). The FEBI comes after the sequencer,
because its root relation derives the Nexus route from the restored R0
and refuses a group out of step (`design-partitions.md` §5.6). The
control store's raw words are part of the sequencer's form, restored
through its one write funnel, so the decoded copy is rebuilt
(`design-microword.md` §7.8); the lights are array items
(`design-panel.md` §7.7).

Every row has a writer, a reader, a layout function and a `differs`
function. C17 cannot assert over a table's initializers
at build time, so `machine_snapshot_layout()`, which every save, every
restore and `test_snapshot_layout` compute, first walks the table and
stops the process through `cm2_fatal()` on a missing function and on
ids that do not increase.

**Parts have no rows.** A part of the array side whose state a schema
declares, such as the router (`src/net/router.schema`,
`design-router.md` §5.3), is saved, restored, laid out and digested
inside the array root, through the array's part interface (section 5.4).
The machine layer builds the array's parts from one table of part
operations, indexed by part, and the array root iterates that table in
part order, so a part that the machine models is in snapshots, in the
layout text and in the state digest because it is in that table. A part's
item-table fields, such as the router's `flag6` plane and each section's
`router-pending` field (`design-router.md` §5.2), are canonical array
elements, which the walk covers like any other.

**The machine's state digest** (`machine_state_digest()`) folds the
digest of every row that has one, in table order, rather than naming the
owners itself, so a root added to the table is saved, restored and
digested by the same edit. The state digest compares two runs of the
same work paced differently, as the engine pairs do (`design-sequencer.md`
§11.4), so it leaves out what the pacing alone changes. The identity has
no state to compare. The funnel's times follow the producer's stamps, and
the machine root's trace-byte total counts the records that pacing draws,
so neither row has a digest: two machines that agree in every other row
are the same machine at different points of their streams.

**What a snapshot saves** is compared by `machine_saved_differs()`,
which asks each row's `differs` function in table order for the saved
set. A schema row compares its owner's saved fields through the
generated comparison (`design-state-schema.md` §5.2), the funnel's and
the machine root's included; the array compares its canonical walk and
its parts' forms through the state digest with memory. It reads without
the save's checks, so it compares stopped machines too, which have no
snapshot. The snapshot-continue harnesses use it where a run has
stopped (section 11.3). Each schema row's state digest hashes its saved
form, so neither it nor the comparison reads transient state, such as
the mark the restore's control-store writes leave, which says that the
store was written since its image was identified (`seq_store_dirty()`)
and which the saved machine may have cleared. So the state digest of a
machine just restored equals the saved machine's.

**The compared set,** the saved fields and the transient ones, is
compared by `machine_compared_differs()`, which asks the `differs`
function of each row that has a state digest, for the compared set and
with memory or without; the array adds its parts' transient fields
through their `differs` hooks, and the sequencer row its stop record,
which its digest folds too (`seq_state_differs()`,
`design-state-schema.md` §6.4). It leaves out the rows the digest leaves
out, for the same reason. The engine pairs use it, so a transient field
a schema adds to any digested root is compared without a list naming
it.

### 5.4 The declared roots and the array's

**Two schema files** declare the state this design adds, in the
grammar of `design-state-schema.md` §5.6, and join `STATE_SCHEMAS`:

| File | Context | Owners |
|---|---|---|
| `src/core/machine.schema` | `cm2_config_t` | `machine_identity` (generated, `restore`); `cm2_machine` (private, owned by `src/core/machine.c`) |
| `src/frontend/funnel.schema` | `cm2_config_t` | `fe_funnel` (private, owned by `src/frontend/funnel.c`) |

Each file begins with its `output` line, an `owning` line for a private
owner and its `context` line (`design-state-schema.md` §5.6); the
excerpts below start at the owners. No owner here declares a reset kind:
construction and the owning files' own code set these structs.

**Identity (root 1),** 1,093 bytes:

```text
owner machine_identity restore
	means The machine a snapshot describes, which its restore builds.
field config_sha256 bytes:32 role=canonical
	means the SHA-256 of the configuration's canonical text
field config_text bytes:1024 role=canonical
	means the configuration's canonical text, 1 to 1,023 bytes, then
	means zero bytes to the field's end
field cost_model_version u32 role=canonical check
	means the cost model the machine ran; 0 names none
field strict bool role=canonical
	means the strict switch, under which an unknown or mismatched input
	means file is refused instead of drawing a warning
field febi_eeprom_sha256 bytes:32 role=canonical
	means the initial FEBI EEPROM digest, as a recording names it
```

The check hook refuses version 0, which names no cost model. The save
writes the text with `cm2_config_format()` from the machine's
configuration, and the hash of that text. The restore treats the text as
untrusted input, as a recording's reader does (`design-frontend.md`
§5.3): the bytes before the first zero byte, 1 to 1,023 of them with
zero bytes only after them, go to `cm2_config_parse()`, and the parsed
configuration's canonical text must equal them byte for byte and its
hash must equal `config_sha256`; any other text is refused with
`CM2_ERR_INVALID` naming the rule, before a machine is built. The row
refuses a configuration that its caller gives and whose hash differs,
with `CM2_ERR_MISMATCH` naming both, and builds nothing. The restore's
second step builds the machine from the row (section 6.2), so a restore
needs no configuration given, and a caller can use the configuration
between the two steps, as `cm2-emu serve -r` does to write the front
panel's HELLO before it builds anything (`design-panel.md` §7.3). That
step refuses an EEPROM digest other than that of the caller's EEPROM
input (`design-frontend.md` §5.3) with `CM2_ERR_MISMATCH` naming both,
and a version the build lacks with `CM2_ERR_UNSUPPORTED` naming it
(`design-timing.md` §9). The FEBI root holds each unit's initial digest
as well, and `febi_restore()` compares those with the machine's
(`design-febi.md` §5.6); the identity root names the machine before any
is built. `machine.c` asserts at build time that the text field holds
exactly `CM2_CONFIG_TEXT_MAX` bytes (section 7.1), so the field and the
longest canonical text cannot drift apart:

```c
_Static_assert(sizeof(((machine_identity_t *)0)->config_text) ==
    CM2_CONFIG_TEXT_MAX, "the identity's text field is one canonical text");
```

**Funnel (root 2),** 63 bytes. The funnel's times live in nested structs
that the funnel's code uses as values, so the schema declares its fields
flat and the access hooks in `funnel.c` map each to its member:

```text
owner fe_funnel struct=private hooks=relations
	means The front-end contract's one entry: its stream, its times
	means and its credit, and what is not state.
member port type=fe_port_t
	means not state: the machine's port, set when the funnel is made
member stream type=fe_stream_t
	means storage of start_ns, quantum_ns, bus_timeout_ns, instruction_ns
	means and posting; its route is not state: the snapshot's header
	means names it
member end type=fe_end_info_t
	means not state: how the run ended; a rest point has not ended
member record_ident type=fe_record_ident_t
	means not state: the recording's identity; a restored run has its own
member latest_completion_ns type=uint64_t
	means storage of last_completion_ns
member latest_reply_ns type=uint64_t
	means storage of last_reply_ns
member before_reply type=fe_times_t
	means storage of before_completion_ns and before_reply_ns
member records type=uint64_t
	means not state: the records drawn since the stream began or was
	means restored, which END counts
member credit_left type=uint32_t
	means storage of credit
member record_fd type=int
	means not state: the recording's descriptor, -1 for none
member phase type=funnel_phase_t
	means not state: where the funnel is in its life, fresh, filled by a
	means restore, restored or begun (funnel.c)
member ended type=bool
	means not state: whether the run has ended
member restored_snapshot type=cm2_sha256_digest_t
	means not state: the digest of the snapshot whose restore filled the
	means fields, valid from FUNNEL_RESTORED on
field start_ns u63 role=canonical
	means the stream's start
field quantum_ns u63 role=canonical
	means the quantum; 0 for no quantum rule
field bus_timeout_ns u63 role=canonical
	means the bus timeout; 0 for no bus timer
field instruction_ns u32 role=canonical
	means the front end's instruction time as it was announced; 0 for none
field posting bool role=canonical
	means posted writes allowed
field last_completion_ns u63 role=canonical
	means the last completion: T at a rest point
field last_reply_ns u63 role=canonical
	means the last reply
field before_completion_ns u63 role=canonical
	means the last completion before the latest delivery point
field before_reply_ns u63 role=canonical
	means the last reply before the latest delivery point
field credit u16 role=canonical
	means the writes that may still be posted
```

An owner's fields and members share one namespace
(`design-state-schema.md` §5.6), so a member that stores a field of its
name is named apart from it: `latest_completion_ns`, `latest_reply_ns`
and `credit_left` here.

A `u63` field is 8 bytes and admits at most `FE_TIME_MAX`, 2^63 − 1 ns
(`src/frontend/frontend.h:71`), by its kind; a `u16` admits at most
65,535, `FE_CREDIT_MAX`, the most a REPLY carries
(`src/frontend/frontend.h:59`); a `u32` admits every value HELLO's
`instruction_ns` can carry, so no instruction time is refused. The
relation hook refuses times out of the funnel's order, start ≤ earlier
last reply ≤ earlier last completion ≤ last reply ≤ last completion
(`src/frontend/funnel.c:518-530, 996-1004`), and a credit above 0 with
posting off. `fe_restore_state()` also refuses a last completion other
than the last reply, which no rest point has, and a funnel whose stream
has begun or that a restore has filled. The set hooks are `static` in
`funnel.c`, reached only from `fe_restore_state()`.

**The stream's route** is not in the form: the header names it.
`src/core/machine.c` lists the routes whose streams have snapshots,
`FE_ROUTE_FULL_SYSTEM` and `FE_ROUTE_NATIVE_API`, in one table. A route
that is not in it, such as the user-mode route, has none: the save and
the restore refuse it with `CM2_ERR_UNSUPPORTED`, so a route left out
fails loudly and is never misread. The save writes the route its caller
names, which `fe_check_rest()` has checked is the stream's (section
6.1); the restore refuses a header whose route is not its caller's, and
the funnel row passes that route to `fe_restore_state()`, which sets it
with the saved fields. No file can pair a stream with another route.
The end of a restored run therefore selects the disconnected image
exactly when the saved run's end would have, and a recording's header
names the saved run's route (`design-frontend.md` §§5.1, 5.3, 6.5).
After its owner's generated lines, the funnel row writes the line
`enum fe_route full-system=1 native-api=3`, one pair for each entry of
that table, each named by `fe_route_key()`, so the meaning of every
route byte a build reads is in its layout digest (section 5.5).

**Machine (root 5).** `machine.schema` declares one member line for each
member of `struct cm2_machine` and two fields:

```text
owner cm2_machine struct=private hooks=relations
	means The machine: its parts, its configuration and the state no
	means part holds.
field budget_totals u64 count=CM2_RESOURCE_TOTALS role=canonical
	means the use of each budget resource that is never released
field inferences record role=canonical
	means the first cycle of each inference the machine has exercised
```

| Member | Line in `machine.schema` |
|---|---|
| `config` | not state: the configuration; the identity root names it by its hash and carries its canonical text, from which a restore builds it |
| `identity`, `strict` | not state: what the machine was built with, which the identity root records |
| `fastpaths` | not state: the caller's |
| `budget` | storage of `budget_totals`; its limits are the caller's and its levels follow from construction |
| `native` | not state: whether the native API drives the stream, which the restoring caller decides |
| `warnings` | not state: the warning log (section 5.1) |
| `chip_kinds`, `board`, `profile`, `reach_ns`, `seq_port` | not state: derived from the configuration and the cost model, or wiring; `board` is the matrix boards' status word, which follows from the memory size (`src/array/board.h`) |
| `array` | not state here: the array root; also storage of `inferences`, the record the array owns (`design-array.md` §7.4) |
| `timing`, `seq`, `febi`, `funnel` | not state here: each is a root of its own |
| `route`, `env`, `port_stamp_ns` | not state: the Nexus route, derived from committed R0, or set by each operation before it is read |
| `stop`, `stopped` | not state: the stop record; a stopped machine is never saved |
| `periods_skipped` | not state: a count for the engine pairs (`machine_periods_skipped()`) |
| `restoring` | not state: set while `machine_restore_state()` parses, which the set hooks check |
| `parsed_inferences` | not state: the record a restore's parse read, which `machine_restore_state()` applies and the restore requires the machine to hold once every row has restored |

`budget_totals` has one element per total, element i holding resource
i: the budget's enumeration puts the totals first, before
`CM2_RESOURCE_TOTALS`, and the levels after it (section 7.2), and the
field's get and set hooks pass `(cm2_resource_t)i` to
`cm2_budget_used()` and `cm2_budget_restore_total()`. Which resource
each element holds is part of the layout: after its owner's lines the
machine row writes `enum cm2_resource microcycles=0 trace-bytes=1`, one
pair per element, from the same indices, each named by
`cm2_resource_key()` (section 5.5). A total reordered, added or moved
among the levels changes that line and so the layout digest, and a total
added to the budget is saved, laid out and digested with no edit outside
the budget, whose name and key functions `-Wswitch-enum` keeps complete.
After the parse and the relations, `machine_restore_state()` refuses a
total above the restoring run's limit with `CM2_ERR_BUDGET`, naming the
resource, the snapshot's use and the limit (`cm2_budget_check()`): a
caller that wants the restored run to go further raises the limit.

The `record` kind is the inference record's encoding (section 7.2): a
2-byte count n, then n entries, each an increasing 2-byte identifier
from 1 to `CM2_INFERENCE_COUNT` − 1 and its 8-byte first cycle, below
`CM2_ARRAY_CYCLE_LIMIT`. Identifiers are
append-only (`include/cm2/inference.h:37-42`), so the meaning of an
identifier never changes, and the layout text names the kind but not the
registry's size: an inference added to the registry leaves snapshots
readable. A build refuses an identifier it does not know with
`CM2_ERR_INVALID` naming it, and a static assertion keeps
`CM2_INFERENCE_COUNT` below 2^16, so the count fits its two bytes. The
array owns the record (`design-array.md` §7.4), and the machine row
reads it only through `cm2_array_inferences()`, which stops the process
if a bundle is queued: the get hook of `inferences` copies it out, and
the relation hook and the restore's final check read it. None of them
finds a bundle queued: the machine row's save and comparison observe
the array at `CM2_ARRAY_NOW` themselves before they read, so they
depend on no other row's drain, and the relation hook and the final
check run within a restore, which issues nothing. The
set hook of `inferences` only stages the parsed record in
`parsed_inferences`, since applying it can fail and a set hook cannot
report; after the parse, `machine_restore_state()` applies each entry
through `cm2_array_restore_inference()`, the record's one restore path,
returning its refusal. Once every row has restored, the restore requires
the machine's record to equal the parsed one, entry for entry and cycle
for cycle (section 6.2, step 5). Besides the applied entries, the
machine's record then holds what construction exercised and what the
sequencer row's halt samples recorded (section 5.3). A saved run took
both before its save, at a cycle no later than the restore's, since
construction is fixed by the identity and a halted core's section clocks
no bundle (the inference `halted-section-unclocked`); and a record keeps
the earlier cycle. So a saved record always passes, and a record that
leaves out such an entry, names a later cycle for it or holds an entry
the restored machine lacks is refused with `CM2_ERR_INVALID`; each
inference is compared both ways. The check runs
after the last row rather than in the machine row because the
sequencer's halt samples come after it. The relation hook refuses a
first cycle above the
array's cycle count (`cm2_array_next_cycle()`), which the array root
restored before.

**Array (root 4).** Runs that cover the canonical walk exactly, then the
parts' forms. Each run is a skip, 8 bytes, counting elements that hold
0; a count, 8 bytes; and count values, each ⌈w / 8⌉ bytes, w being the
element's field width in the item table (`cm2_array_field_info()`). The
elements are those of `array_canonical_state()`, in its order. After the
walk come the forms of the modeled parts whose state a schema declares,
in part order: each a little-endian length L of
`ARRAY_SNAP_PART_LENGTH_BYTES`, 4 bytes, at most the part's `max_bytes`,
then L bytes, which go to the part's restore hook. That one constant
sizes the length in the writer, in the reader and in the layout's
`parts` line (section 5.5).

The reader keeps the count of the walk's elements still to come,
`remaining`, and refuses a run with `skip > remaining` or
`count > remaining − skip`, so no sum can wrap; a run whose skip and
count are both 0; a section that ends before the walk does; a part's
length above its bound; a part's refusal, which keeps the part's status,
such as `CM2_ERR_MISMATCH` for a router form whose parameters are not the
machine's; and bytes after the last part.
For each element it compares the snapshot's value, 0 for a skipped one,
with the fresh machine's and restores a differing one through
`cm2_array_restore()`, which refuses a value wider than its field and
every value the element's writer refuses; a refusal of a value or of a
run names the element's chip, row, section and entry. The writer skips
exactly the elements that hold 0 and makes every run as long as it can
be, ending one at a zero or at `ARRAY_SNAP_RUN_MAX`, 65,536 values, and
ending the walk with a run of count 0 when it ends on zeros, so a state
has one encoding and the golden snapshot is stable; the reader accepts
any covering. The cap bounds the writer's buffer of one run's values to
512 KiB at 8 bytes a value; it is part of the encoding, so the layout's
`runs` line names it (section 5.5).

The rule depends on no power-up value: a skipped element holds 0 in every
build. Its cost is the elements whose power-up value is not 0. Among the
canonical fields that is the memory's check bits, which hold the check
code of a zero word, 0x0f (`src/array/items.c:433-449`;
`src/array/array_tables.h:199`), so a machine's array section holds one
byte for every chip and row whose data the machine has not changed: 32
MiB at the smallest configuration, 8,192 processors of 65,536 bits
(section 12). The walk visits all of a field's elements before the next
field's (`src/array/array.c:1312-1355`), so the zero data words of a
fresh machine are one run and their check bits another.

The array module writes and reads this root, `array_snapshot_write()`,
`array_snapshot_read()` and `array_snapshot_layout()` in
`src/array/snapshot.c` (`design-array.md` §7.8), through its one walk.
The walk's visitor returns whether the walk goes on, so the reader stops
at the first value it refuses instead of walking the rest of the machine.
The parts' forms pass through the array's part interface
(`design-array.md` §7.2): beside the `encode`, `differs` and `restore`
hooks, a part whose state a schema declares supplies `layout`,
which writes its root owner's generated layout lines, and `max_bytes`,
the generated bound for the part's context. The writer reads each part
through `array_part_settled()`, the one funnel that brings a part that
keeps work in flight lazily, such as SPRINT's, to its canonical state
before anything reads it (`design-array.md` §7.8), and the reader gives
the restore hook every section's restored count of clocked bundles. The
writer encodes a part's form into a buffer of that bound before it
writes L, and the reader reads L bytes into one, so both hold at most
one part's form at a time: about 8.5 MB for the I/O part of a machine
with a framebuffer (`design-framebuffer.md` §5.7), and otherwise
400 KiB for the router of 4,096 chips (*estimated* in
`design-router.md` §5.3).

### 5.5 Digests and the layout text

The **snapshot digest** is the SHA-256 of the header and the sections as
written, which is the SHA-256 of the whole file; the writer and the
reader compute it as the bytes pass. It names the snapshot: in a
recording that starts from it (section 6.7), in the `paused` report, in
the paired header, and in messages.

The **layout digest** is the SHA-256 of the layout text: printable ASCII
lines, each ended by a line feed, in this grammar (RFC 5234):

```text
layout   = "cm2-snapshot" LF frame encoding 1*root
frame    = "frame" 1*(SP attr) LF
encoding = "encoding" 1*(SP attr) LF
root     = "root" SP number SP name LF *item
item     = owner / field / enum / runs / array / parts / part
owner    = "owner" SP name LF
field    = "field" SP name SP kind [SP "count=" number] [SP "live"]
           [SP "length=" name] LF
kind     = "u" number / "bool" / "enum:" name / "bytes:" number
         / "prov" / "record" / "owner:" name
enum     = "enum" SP name 1*(SP name "=" number) LF
runs     = "runs" 1*(SP attr) LF
array    = "array" SP name "." name SP "u" number *(SP index) LF
index    = "chip" / "row" / "section" / "entry=" number "-" number
parts    = "parts" 1*(SP attr) LF
part     = "part" SP name LF
attr     = name "=" 1*(ALPHA / DIGIT / "_" / "-" / "," / ".")
name     = 1*(ALPHA / DIGIT / "_" / "-")
number   = "0" / %x31-39 *DIGIT        ; decimal, no leading zero
```

Each line comes from the code that applies the rule it states:

- **The preamble.** `cm2-snapshot`; then the framing, which
  `src/snap/frame.c` formats from the constants its reader and writer
  use (shown wrapped; it is one line):
  `frame magic=CM2SNAP route-bytes=1 digest-bytes=32 id-bytes=4
  length-bytes=4 block-bytes=1048576 blocks=full-then-short`;
  then the schema library's `CM2_SCHEMA_ENCODING`, kept beside its
  encoders in `src/core/schema.c` (one line):
  `encoding integer=little-endian,whole-bytes bool=byte enum=integer
  prov=count2,id2 record=count2,id2,cycle8`.
- **Each row** of the root table contributes its `root` line, then its
  lines. The funnel row adds, after its owner's generated lines, the
  routes' line `enum fe_route full-system=1 native-api=3` (section 5.4).
  The machine row adds, after its owner's generated lines, the totals'
  line
  `enum cm2_resource microcycles=0 trace-bytes=1`: one `KEY=INDEX` pair
  for each element of `budget_totals`, from 0 to `CM2_RESOURCE_TOTALS`
  − 1, the key from `cm2_resource_key()`, so the resource each position
  holds is in the digest (section 5.4).
- **A schema root** contributes what its generated layout function
  writes (`design-state-schema.md` §§7.2, 8): each owner it reaches,
  declared before the owners that use it, as an `owner` line and one
  `field` line per saved field in encoding order, the count formatted
  from the constant the struct uses, `live` and `length=` as declared;
  and one `enum` line per enumeration a saved field uses, each value
  numbered as the schema numbers it. That is everything the encoding and
  the meaning of an encoded value depend on that the schema states. Each
  core's count of slots and each output word's quarter tag enter here
  (`design-partitions.md` §7.10).
- **The array** contributes what `array_snapshot_layout()` writes: the
  line `runs skip=8 count=8 value=little-endian,whole-bytes
  skipped=zero order=chip,row,section,entry run-max=65536`, formatted
  from the constants of its run writer; one `array` line per canonical field in
  walk order, from the item tables: the kind and field names, `u` and
  the width, and each index the field uses, with the entry range of a
  pipeline field (`src/array/items.c:307-318`); then the line
  `parts length=4`, formatted from `ARRAY_SNAP_PART_LENGTH_BYTES`; then,
  for each part in the machine layer's table whose state a schema
  declares, a `part` line and what the part's `layout` hook writes.
  Each section's count of clocked bundles enters here
  (`design-partitions.md` §7.10). The chip, row and section ranges come
  from the configuration, which the identity root pins, so they appear
  by name.

The four constant lines, `frame`, `encoding`, `runs` and `parts`, change
only with the code beside them, and each has a golden test of that
code's bytes (section 11.2), which fails until the code and its line
change together. A change of meaning that no declaration states, such
as a field's unit, enters no text; review catches it, as for the cost
model's parameters (section 8). The text and its digest are properties
of the build: the writer and the reader compute them at each save and
restore, a few kilobytes hashed in microseconds (*estimated* from
`host-measurements.md` §4), so no process-wide state holds them.
`test_snapshot_layout` pins the digest and prints the text when it
differs, so a reviewer sees which rule changed.

Part of the timing root's text, from `design-timing.md` §5.2's schema:

```text
root 3 timing
owner cm2_timing_record
field clk_cntl u4
field ref_cntl bool
field sync_cntl bool
field new_page bool
owner cm2_timing_state
field next_start_tick u64
field sections u8
field refresh_pending bool
field pending owner:cm2_timing_record count=4
```

### 5.6 The per-user key

- **Where.** The directory is `$XDG_STATE_HOME/cm2` when `XDG_STATE_HOME`
  holds an absolute path, otherwise `$HOME/.local/state/cm2`, as the XDG
  Base Directory Specification gives the state directory and tells
  programs to ignore a relative one; an unset or relative `HOME`, when
  needed, is refused. The key is the file `key` in that directory: one
  key per user, whatever the host (the project owner's decision, section
  16).
- **What.** Exactly 32 bytes from the operating system's cryptographic
  source, mode 0600, owned by the user, with no header and no version: a
  key is bytes.
- **Whose.** The launcher's. Its key module, `key.rb` in the launcher's
  library (section 7.2), is the only code that reads the key or computes
  a tag; `cm2-emu` never sees either.
- **Labels.** `cm2 image manifest`, for the manifest's tag over every byte
  before its tag line (`design-frontend.md` §5.4), and `cm2 snapshot`, for
  a paired snapshot's tag over its header's first 224 bytes (section
  5.2). A tag is the HMAC-SHA-256 (RFC 2104) under the key of the label,
  one NUL byte and the message.
- **One funnel.** `Cm2fe::Key.tag` is the only function that computes a
  tag, from a use whose symbol selects the label from one table; no
  caller passes a label, and no other file of the launcher's library
  calls `OpenSSL::HMAC`, which a test checks.
- **When it is read.** Each use loads the key, uses it and drops it:
  `cm2-launcher image-seal` around its tag; `cm2-launcher run -O` at
  launch, to check it and create it if missing, so that a missing or
  unsafe key fails before anything starts; `cm2-launcher restore`, with or
  without `-O`, before it reads the snapshot; and an attempt when it
  computes its tag (section 6.3). `cm2-launcher replay` reads no key,
  since it checks no tag (section 6.7). A session that lasts days holds no
  key between uses.
- **Who creates it.** The first use that may create finds none and makes
  it: `cm2-launcher image-seal` in every form, `cm2-launcher run -O`, and
  `cm2-mkimage`'s first step. No form of `cm2-launcher restore` creates
  it, since a key made then could verify nothing; a restore with `-O` tags
  its snapshot with the key that verified its input. An attempt's load
  never creates either: the key exists unless it was removed since the
  launch, and then the attempt is discarded, naming the key's state.
  Sealed images and paired snapshots share the one key file, so whichever
  use comes first creates it.

A home directory shared between hosts shares the key, so the same user's
snapshots and sealed images verify on each of those hosts (section 10).

### 5.7 The configuration hash

The configuration's **canonical text** is, for each key of the key table
(`src/core/config_keys.h`), in its order, the key's name, one space, its
value (decimal without leading zeros, or the name the key's name list
gives), and a line feed; every key appears, since a configuration names
every key exactly once (design §9.4). One function renders it from a
parsed configuration, `cm2_config_format()`, walking the key table and
reading each value through `cm2_config_get()`, so a key added to the
table enters the text with no other edit; the configuration hash is its
SHA-256, `cm2_config_hash()`, and `cm2-emu config` prints both
(`design-frontend.md` §7.1). Comments, blank lines, spacing and the
order of a file's lines do not change it, and a configuration parses
back from its canonical text to itself. The hash derives from the parsed
configuration, so a configuration built in code has one too, provided it
passes `cm2_config_validate()`: a configuration that does not has no
canonical text and no hash, and both functions fail as validation does,
so no value outside a key's name list is ever rendered. A configuration
given as a file (`-c`) or as `-s` flags, whose entries go through the
same per-entry rules (`cm2_config_parse_settings()`,
`design-frontend.md` §5.7), has the same text and hash whatever its
form (`design-frontend.md` invariant I15). Recordings, snapshots, the
control channel's `ready` report and the front panel name the machine
by this hash (design §1.3), and recordings and machine snapshots also
carry the text, at most `CM2_CONFIG_TEXT_MAX` − 1 = 1,023 bytes, which
their readers parse back with the same parser and check against the
hash (section 5.4; `design-frontend.md` §5.3).

### 5.8 Limits

**A machine snapshot,** read by `cm2-emu`:

| Input | Limit | On excess |
|---|---|---|
| header | exactly 41 bytes, checked in this order: the magic; this build's layout digest; the route the caller asked for | `CM2_ERR_INVALID` for the magic and for another route; `CM2_ERR_UNSUPPORTED` for the digest |
| section id | the next row's | `CM2_ERR_INVALID` naming both ids |
| block | a data block of 1 to 1,048,576 bytes, full but for a section's last, or the end marker | `CM2_ERR_INVALID` |
| buffered payload | the root's bound (5.3), allocated once at that size | `CM2_ERR_INVALID` naming the root and the bound |
| the identity's configuration text | 1 to 1,023 bytes before the first zero byte and zero bytes after it; it parses, re-renders to the same bytes and has the stored hash (5.4) | `CM2_ERR_INVALID` naming the rule; a configuration the caller gives with another hash, `CM2_ERR_MISMATCH` naming both |
| array runs | the walk's elements, exactly, checked without overflow | `CM2_ERR_INVALID` naming the element |
| a part's form | its `max_bytes` | `CM2_ERR_INVALID` naming the part and the bound |
| budget totals | the restoring run's limits | `CM2_ERR_BUDGET` naming the resource |
| trailing bytes | none after section 7 | `CM2_ERR_INVALID` |

**A paired snapshot, the key and QMP,** read by the launcher, which
refuses with a diagnostic naming the file, the field and the rule:

| Input | Limit |
|---|---|
| paired header | exactly 256 bytes; the magic and then the version are read first, only to choose the diagnostic for a file that is not a paired snapshot of version 1; the tag is checked before any other field is believed, except by `cm2-launcher replay`, which does not check it (section 6.7); then the reserved bytes zero; B below 2^31; T below 2^63; the exchange disk's size at most 2^40; each part's length within its range in section 5.2 |
| the file's length | exactly 256 bytes plus the three parts' lengths |
| each part copied | its length and SHA-256 in the header; the disk part passes the image header check (`design-frontend.md` §5.4) |
| key file | exactly 32 bytes, with the checks of section 6.6 |
| QMP message | 65,536 bytes up to its line feed; at most 64 nested containers that hold a value (*labelled choices*, section 6.8); the run ends, as on the first signal |

## 6. Algorithms and behavior

### 6.1 Save

`machine_snapshot_write()` saves a machine snapshot of the route its
caller names: `cm2_machine_save()` names the native API route, and the
felink session, at a `pause` request, the full-system route. A route
that has no snapshots is `CM2_ERR_UNSUPPORTED` (section 5.4). It starts
with `machine_snapshot_ready()`, which writes nothing:

1. **The funnel is at rest on the caller's route.** `fe_check_rest()`
   with that route: the stream has begun on it and not ended, and its
   last completion equals its last reply. The route the header names is
   therefore always the stream's, which is what lets the restore give
   the funnel the header's route (section 5.4). Otherwise
   `CM2_ERR_INVALID`, naming the first condition that fails.
2. **The array is drained** through `cm2_array_observe()`, the array's
   one draining accessor, so no bundle is queued. Draining changes when
   bundles execute, never what they do (decision D3).
3. **The machine has not stopped:** its stop record is empty and no
   sequencer core has stopped. Otherwise `CM2_ERR_INVALID`, naming the
   stop by its code and explanation. A stop of the array becomes the
   machine's in the call that ran into it, so the drained array still
   runs unless the drain met a stop, and it cannot: the scheduler
   drains a bundle that may stop at the end of the slot that issued it,
   and no other bundle stops (`design-sequencer.md` §4 and §6.14, the
   `may_stop` bound), so no rest point holds a queued bundle that stops
   when drained. The check that the drained array runs guards that
   bound: a breach is a defect of the sequencer, reported as
   `CM2_ERR_INTERNAL`.

Then, for each row of the root table in order: the row's id, its
payload through the row's writer, and the section's blocks. The writer
sink (`snap_section_sink()`) buffers at most one block, writes each full
block as it fills and the last, shorter one at the section's end, then
the end marker. A write error is kept by the sink, which drops every
later byte; `snap_write_end()` reports it as
`CM2_ERR_IO` naming the error, and the caller removes the file. Saving
only reads the machine, so a failed save leaves it as it was.

*Cost.* One pass over the state, O(S) time for S bytes of state, and one
block of buffer, 1 MiB; a schema row also builds its payload in a buffer
of its bound before the sink takes it.

### 6.2 Restore

A restore reads a machine snapshot of the route its caller names:
`cm2_machine_restore()` the native API route, `cm2-emu serve -r` the
full-system route, and `cm2-emu replay` the route its recording's header
names (section 6.7). A route that has no snapshots is
`CM2_ERR_UNSUPPORTED` before anything is read (section 5.4). The restore
reads the file once, in order, as a stream, in two steps (section 7.2).
The first, `machine_restore_begin()`, reads the header and the identity
row and hands the caller the configuration the snapshot carries, parsed
and checked, having built nothing. The second,
`machine_restore_finish()`, builds the machine and reads the rest.
`machine_snapshot_read()` runs both for the callers that need nothing in
between; `cm2-emu serve -r` writes the front panel's HELLO between them
(`design-panel.md` §7.3), and `cm2-emu replay` checks the carried
configuration against its recording's (section 6.7). The restore hands
the machine to the caller only when every step has passed; at any
refusal it destroys what it built and returns the error (SN3).

1. **Header.** Read 41 bytes. Refuse another magic with
   `CM2_ERR_INVALID`: "FILE is not a cm2 machine snapshot". Then refuse
   another layout digest with `CM2_ERR_UNSUPPORTED`: "snapshot FILE has
   layout DIGEST; this build reads LAYOUT; take the snapshot again with
   this build" (decision D28; no build reads another layout, section 8).
   Only then refuse a route other than the caller's with
   `CM2_ERR_INVALID`, naming both, since the route's meaning lies under
   the digest.
2. **Identity.** Read section 1 into a buffer of its bound and parse it
   with `machine_identity_restore()`: parse the configuration text and
   check it against the stored hash, refusing a text that breaks a rule
   of section 5.4 with `CM2_ERR_INVALID`, and compare the hash with that
   of the caller's configuration when the caller gives one, with
   `CM2_ERR_MISMATCH` naming both. The first step ends here.
3. **Build.** Build the machine from the snapshot's configuration,
   cost-model version and strict switch, and the caller's budget limits,
   fast paths and EEPROM input, then compare the identity's EEPROM
   digest with the built machine's initial one, refusing another with
   `CM2_ERR_MISMATCH` naming both. The build computes that digest, as it
   does for a recording's identification (`design-frontend.md` §5.3), so
   one function derives it for both. `cm2-emu serve` takes its limits
   from its `-M` flags (`design-frontend.md` §7.1); a resource that no
   flag names has no limit.
4. **The other rows, in table order.** For each, check the section id,
   then hand the section to the row's reader: a schema row reads the
   whole payload into a buffer of the row's bound, refusing a longer one
   before it reads past the bound, and calls the owner's restore entry
   point; the array row reads its runs as they come (section 5.4). Row 2
   passes `fe_restore_state()` the header's route and sets
   T, the restored last completion. The checks that span two roots
   run in the row whose input arrives last (section 5.3):
   - the timing row runs `cm2_timing_check_at(T)`: the next slot starts no
     later than the first tick at or after T plus the longest slot's
     ticks, which every rest point meets (`design-timing.md` §7.2);
   - the machine row checks every inference's first cycle against the
     restored cycle count and every total against the caller's limit;
   - the sequencer row refuses a restore whose halt sample stops a
     strict run, with `CM2_ERR_INVALID`: the halt sample records the
     inference of each core restored not running (section 5.3), and
     under the strict switch an exercised inference stops the run, which
     no saved run left unrecorded, since a stopped machine is never
     saved;
   - the FEBI row passes T to `febi_restore()`, which checks a pending
     EEPROM write against it (`design-febi.md` §5.6), and then derives
     the Nexus route from the restored R0.
5. **The record and the end.** The machine's inference record must
   equal the record the machine row read (section 5.4), refused with
   `CM2_ERR_INVALID` naming the first inference that differs. A
   machine snapshot ends after section 7: one more byte is
   `CM2_ERR_INVALID`, "bytes after the last section".

**The restored funnel.** `fe_restore_state()` fills a funnel whose
stream has not begun with the saved stream, times and credit and the
header's route, and marks it restored; it leaves `records` at 0 and
writes nothing. Once the last section and the end have read back,
`machine_restore_finish()` gives the funnel the snapshot digest the
restore computed, through `fe_restore_finish()`; no caller supplies it.
`fe_begin_restored()` begins the stream later, and only after that: for the
native API at once, inside `cm2_machine_restore()`, which also gives the
native API the stream; for a full-system snapshot at QEMU's resuming
HELLO, which comes once QEMU has loaded its half and its VM first starts
(section 6.5); for a replay inside `fe_replay()` (section 6.7). It
writes the recording's header if `fe_record_start()` came first, the
header naming the digest the funnel holds (section 6.7), and marks the
stream begun. It neither
advances the machine nor collects a reply: the state at T is the
restored one, and the credit is the restored credit. It charges nothing
to the trace allowance, because the restored total holds what
`fe_begin()` charged when the saved stream began, so every later record
draws on the allowance exactly as in the run that was saved. From then
on, every access goes through `fe_access()` as in any stream, and END
counts the records since `fe_begin_restored()`.

**Fast paths and the posting switch.** The caller's fast paths apply to
the restored machine. They change no state, with one reach beyond it:
`fe-posting` decides the posting switch of a stream when the stream
begins (`design-frontend.md` §5.2), and a restored stream has begun, so
it keeps the snapshot's switch. A restored run is compared with a
synchronous rerun as any recording is, by replaying its binary trace with
every posted write sent synchronously (`design-frontend.md` §5.3).

*Cost.* One pass over the file, O(S); the array row compares every
element and restores those that differ from the fresh machine (section
12).

### 6.3 Taking a paired snapshot

Three processes take a paired snapshot. `cm2-emu` writes the
machine half, QEMU writes its own half through a migration, and the
launcher asks for both, decides whether they describe one instant, and
writes the file. The launcher sees the machine only through the control
channel and QEMU only through QMP, so the design rests on two orders that
the programs keep by construction (`design-frontend.md` §5.9): the
machine reports its half before it sends the reply that carries PAUSE,
and the launcher reads every report before it acts on a QMP message.

**The request.** `cm2-launcher run -O FILE` and `cm2-launcher restore -O
FILE` take one snapshot into FILE when the launcher receives SIGUSR1. At
launch the launcher refuses a FILE that exists or whose directory does
not, so a mistyped name fails before the guest boots, and it starts `cm2-emu`
with `-O RUN/machine.snapshot` (`design-frontend.md` §6.8); publishing
refuses a FILE that has appeared since (below). A run without `-O`
handles SIGUSR1 too, so that it does not die of it, and prints
"cm2-launcher: SIGUSR1 ignored: this run was started without -O".

The signal makes a request *pending* and prints "cm2-launcher: snapshot
requested; it is taken at the guest's next pausable yield". The launcher
sends `pause` for a pending request once QMP is idle (section 6.8), and
sends no QMP command while the `pause` is outstanding, so QMP is still
idle when the attempt begins. A signal that finds a request pending, a
`pause` outstanding or an attempt running prints "cm2-launcher: a snapshot is
being taken", and one after the run has taken its snapshot prints
"cm2-launcher: this run has taken its snapshot"; neither is kept. Once the
machine has reported `ended`, it answers no `pause`, so a signal, a
pending request and an outstanding `pause` each print "cm2-launcher: snapshot
not taken: the machine has ended the run". Once the launcher is ending
the run (`design-frontend.md` §6.8, *Ending the run*), a pending request
and an outstanding `pause` print "cm2-launcher: snapshot not taken: the run is
ending", and a later signal is not kept. One request makes one attempt:
a discarded attempt prints why, and the user sends SIGUSR1 again.

**When the pause comes.** The machine answers `pause` at the next yield
that carries PAUSABLE. vme-remote arms its yield timer one quantum after
every reply, and flags a yield PAUSABLE only while the guest's CPU runs
and the interface holds no CPU (`design-frontend.md` §6.4). A guest that
reaches the FEBI at least once per quantum, such as a CM program that
polls a FEBI register, therefore meets no yield at all, and the snapshot
waits until the guest spends a quantum without a FEBI access, as at a
shell prompt. Nothing cancels a pending pause but the run's end. While
it waits it changes nothing, since the machine acts on it only at that
yield.

**Why QMP must be idle.** QEMU drops every event a QMP monitor would
send until the client has negotiated (QEMU `monitor/qmp.c:160-171`), and
it sends MIGRATION events only with the `events` capability on (QEMU
`migration/migration.c:499-503`). An attempt depends on seeing RESUME
and MIGRATION events, so the launcher asks for one only after both
replies of the launch's negotiation (section 6.8). A restore's joining
sends commands of its own, and QEMU's guest runs only after the
joining's `cont`, so no pausable yield can come before it: the launcher
waits for that `cont`'s reply too (section 6.5). With no command
outstanding when the attempt begins, every reply during the attempt
answers one of its own commands.

**The machine half.** `pause` asks the session for PAUSE at the next
yield that carries PAUSABLE (`design-frontend.md` §§5.9, 6.5). At that
yield the session first writes the yield's `time` report, if one is due,
then creates the `-O` file
(`O_CREAT | O_EXCL | O_WRONLY | O_NOFOLLOW | O_CLOEXEC`, mode 0600) and
writes a machine snapshot of the full-system route with
`machine_snapshot_write()`. It reports `paused saved DIGEST NS`, the
snapshot digest and T, or, having removed the file it created,
`paused unsaved TEXT`, and only then sends the reply that carries PAUSE,
so nothing that the yield owes follows `paused` (`design-frontend.md`
§5.9, order 3). The machine's state at that moment is the state of the
delivery point the reply ends. A failure here makes the attempt unsound,
never shorter: the attempt still stops and resumes the VM, so the PAUSE
ends with it.

**The drain rule.** Before it acts on any QMP message, the launcher reads
the control channel until a read would block and acts on every whole
report it holds (`design-frontend.md` §6.8). The machine writes `paused`
whole before it sends the PAUSE reply, and QEMU makes a message about
anything that follows the PAUSE only after it has received that reply,
so the launcher reads `paused` first: a RESUME that QEMU makes after the
PAUSE reply always finds its attempt.

**The attempt** begins when the launcher reads `paused`, and its first
act is to send QMP's `stop` (*Why the attempt stops the VM itself*,
below). It has four states, **Stopping**, until the reply to that
`stop`, **Migrating**, **Resuming, undecided** and **Resuming,
decided**, and two flags:

- *sound*, set by `paused saved` and cleared by every message the table
  says discards;
- *completed*, set when the attempt's migration reports `completed`.

The cells also read what the attempt has done and what is outstanding:
whether the paired file is written, whether a `migrate_cancel` has been
sent, whether a `query-status` is outstanding, and whether a `check` is,
which it is from its sending until `checked`, `ended` or the end of the
control channel (`design-frontend.md` §6.8).

The table gives an action for every report and QMP message in every
state, so no combination is left undefined. A dash marks a message that
cannot reach that state: a reply to a command the attempt has not sent
there, which the QMP client never delivers, since it matches each reply
to an outstanding command by its `id` whatever the attempt's state and
ends the run on a reply that matches none (section 6.8); or a `checked`
report with no `check` outstanding, which the launcher's report reader
refuses as a report out of its place (`design-frontend.md` §6.8). Only
messages read after `paused` count; QMP events read while neither an
attempt nor a joining runs are parsed, checked and dropped, so nothing
accumulates between attempts, and the client drops every STOP, which no
cell needs (section 6.8). The attempt keeps flags, never a list of
messages, so what it retains is bounded by construction. The machine
serves frames during an attempt as always, and the launcher's loop waits
on the control channel and QMP together.

| Message | Stopping | Migrating | Resuming, undecided | Resuming, decided |
|---|---|---|---|---|
| success reply to `stop` | if sound, send `migrate` to the file `RUN/vmstate` and go to Migrating; otherwise decide to discard, send `cont` and go to Resuming, decided | - | - | - |
| error reply to `stop` | end the run | - | - | - |
| RESUME | clear sound | clear sound; send `migrate_cancel` unless sent | clear sound | nothing: the attempt's own `cont` causes one |
| `ended`, or the end of the control channel | clear sound | clear sound; send `migrate_cancel` unless sent | clear sound; send `query-status` unless one is outstanding | nothing |
| `checked still` | - | - | send `query-status` | - |
| `checked moved` | - | - | clear sound; send `query-status` | - |
| MIGRATION `completed` | nothing | set completed; if sound, write the paired file (below), then send `check` if it is written and `query-status` if the write failed; if not sound, send `query-status`; go to Resuming, undecided | nothing | nothing |
| MIGRATION `failed` or `cancelled` | nothing | clear sound; send `query-status`; go to Resuming, undecided | clear sound | nothing |
| MIGRATION, another status | nothing | nothing: `failing` and `cancelling` are not final (QEMU `migration/migration.c:1372-1378`) | nothing | nothing |
| success reply to `migrate` | - | nothing | nothing | nothing |
| error reply to `migrate` | - | clear sound; send `query-status`; go to Resuming, undecided | clear sound | nothing |
| reply to `migrate_cancel` | - | nothing | nothing | nothing |
| success reply to `query-status`, status `postmigrate` | - | - | decide: publish if sound and the paired file is written, otherwise discard; send `cont`; go to Resuming, decided | send `cont` |
| success reply to `query-status`, status `finish-migrate` | - | - | decide as for `postmigrate`; go to Resuming, decided; then, if completed is set, send `query-status` again, and otherwise end the run | if completed is set, send `query-status` again, and otherwise end the run |
| success reply to `query-status`, any other status | - | - | decide to discard; send `cont`; go to Resuming, decided | send `cont` |
| error reply to `query-status` | - | - | end the run | end the run |
| success reply to `cont` | - | - | - | end the attempt |
| error reply to `cont` | - | - | - | end the run |

Three actions recur:

- **Decide.** Publish or discard, as the cell says; either way remove
  `RUN/vmstate`, `RUN/machine.snapshot` and the staging directory where
  they exist, and print the outcome. A removal that fails prints a
  warning naming the path and the error, and the decision stands; the
  run's end removes what is left (`design-frontend.md` §6.8, step 12).
  An attempt decides once.
- **End the attempt.** The attempt is over, and a later request can
  start another unless the run has taken its snapshot.
- **End the run.** The attempt decides to discard if it has not decided,
  naming QMP's error class or, for `finish-migrate` after a migration
  that failed, that QEMU cannot resume its VM; the launcher then ends the
  run as on the first signal (`design-frontend.md` §6.8, *Ending the
  run*): `end` to the machine and SIGTERM to QEMU, whose VM the attempt
  can no longer resume.

The launcher's other run endings reach the attempt through its one
method `abandon`: a signal, the end of the QMP channel, a malformed QMP
message or a reply that matches no command (section 6.8), a malformed
report (`design-frontend.md` §6.8), and an unexpected exception in the
launcher. The attempt then sends nothing more and decides to discard if
it has not decided. From then on the report reader drops `paused` and
`checked` and the loop drops QMP messages (`design-frontend.md` §6.8,
*Ending the run*), so nothing that the machine or QEMU sent before it
learned of the end reaches the abandoned attempt or begins another.
Whatever an attempt or a restore left, the launcher removes
`RUN/machine.snapshot`, `RUN/restore.snapshot`, `RUN/vmstate` and any
staging directory once both children have been reaped
(`design-frontend.md` §6.8, step 12), so a `migrate` that QEMU runs after
the launcher decided to end the run cannot leave its file behind.

**Why the attempt stops the VM itself.** The PAUSE's own stop comes from
a bottom half in QEMU, which stops the VM if the PAUSE is still pending
when it runs (`design-frontend.md` §6.4). If that stop could come after
the attempt's `cont`, it would leave the VM stopped with no attempt to
resume it. The attempt's `stop` rules that out, whatever the machine
reports or fails to report:

1. QEMU runs the `stop` only after it has applied the PAUSE reply. The
   machine writes `paused` while it answers the yield, before it sends
   the reply, and the thread that sent the yield holds the BQL from the
   yield's sending until it has applied the reply (`design-frontend.md`
   §6.4). The launcher sends `stop` only after it has read `paused`, and
   QEMU runs a QMP command in a bottom half of its main loop, which
   dispatches only with the BQL held (QEMU
   `qapi/qmp-dispatch.c:122-130, 267-268`; `util/main-loop.c:307-315`).
2. The `stop` leaves the VM stopped: `qmp_stop()` calls `vm_stop()` on
   the main thread, which stops a running VM before it returns (QEMU
   `monitor/qmp-cmds.c:50-64`; `system/cpus.c:296-323, 744-758`).
3. From then on the PAUSE is pending only while the VM is stopped. The
   VM runs again only through a start (fact 3 of *Why the check is
   sound*, below), and every start runs the device's state-change
   handler, which ends the PAUSE before any CPU resumes
   (`design-frontend.md` §6.4; QEMU `system/cpus.c:765-801`). A PAUSE
   begins only at a PAUSE reply, which the machine sends only in answer
   to a `pause`, and the launcher sends no `pause` while an attempt
   runs.
4. So the bottom half, which calls `vm_stop()` only while the PAUSE is
   pending, finds the VM stopped whenever it acts, and changes nothing.

The attempt's `cont`, which follows its `stop`, therefore leaves the VM
running, and nothing of the PAUSE's can stop it afterwards. The bottom
half stays all the same: it stops the VM within one pass of QEMU's main
loop after the PAUSE reply, while the `stop` arrives a launcher round
trip later, and a CPU left paused that long in a running VM would let
the instruction-counted clock jump from timer to timer past the delivery
point (QEMU `util/main-loop.c:598-605`;
`accel/tcg/icount-common.c:292-358`; `system/cpus.c:89-104`).

**When the machine falls silent.** After `ended`, or at the end of the
control channel, the machine answers no `check` (`design-frontend.md`
§5.9), so the table clears sound and goes on to the decision without
`checked`: the attempt discards, resumes the VM once any migration is
over and ends at the success of its `cont`, as after any discard. The
argument above uses nothing the machine reports, so a machine that dies
or ends the run at any point of an attempt leaves QEMU's VM running, and
its guest can be halted, as in a run without an attempt
(`design-frontend.md` §6.8, *When a child dies*).

**Replies in every state.** QEMU runs in-band commands one at a time, in
the order it reads them, and sends each reply when its command ends
(QEMU `monitor/qmp.c:388-468, 481-543`); out-of-band execution stays
off, since the launcher enables no QMP capability (section 6.8). So the
reply to `stop` comes before that of any later command, and finds the
attempt in Stopping. QEMU sends an event when the thread that raises it
raises it, so a MIGRATION status can reach the launcher before the reply
to the `migrate` or `migrate_cancel` sent before it. The table therefore
defines the replies to both in every state from Migrating on, and either
arrival order of a terminal status and a reply leads to the same place:
Resuming, with sound cleared or the paired file written (section 11.4
tests both). Since QEMU answers commands in order, the replies to
`migrate` and `migrate_cancel` arrive before the reply to any
`query-status` sent after them. QEMU sends an error reply to `migrate`
only after that migration's terminal status, or without starting a
migration (QEMU
`migration/migration.c:1428-1475, 1679-1734, 2098-2156`), and a terminal
status is a migration's last, so no status of one attempt's migration
reaches a later attempt. The `cont` is the attempt's last command, so
when its reply arrives every command the attempt sent has been answered.

**Why the table always resumes** (SN13). Every cell that leaves Stopping
leads to Migrating or to Resuming, decided, every cell that leaves
Migrating leads to Resuming, and Resuming sends `cont` once QEMU has left
`finish-migrate`. The attempt ends only at the success of that `cont`,
and the cells that end the run instead end QEMU with it. The
`query-status` loop exists because QEMU reports `completed` while the VM
is still in `finish-migrate` (QEMU `migration/migration.c:3198-3219`)
and only then moves it to `postmigrate`
(`migration/migration.c:3455-3473`), and `cont` refuses `finish-migrate`
(QEMU `monitor/qmp-cmds.c:84-86`). A failed or cancelled migration puts
the VM back in its state before the migration, here paused, before QEMU
reports it (`migration/migration.c:3479-3520, 1372-1378`), unless QEMU
cannot take back the disks it inactivated at the switchover. The VM then
stays in `finish-migrate`, which no `cont` can leave
(`migration/migration.c:3482-3503`), so the attempt polls only after
`completed` and otherwise ends the run, naming the cause. The attempt's
`stop` leaves the VM paused, or in `prelaunch` if the monitor resets the
stopped VM (QEMU `system/runstate.c:922-926`), and `cont` starts it from
either (`monitor/qmp-cmds.c:103-116`). The loop ends when QEMU's
migration thread takes the BQL after its last report; a QEMU that never
leaves `finish-migrate` after `completed` keeps the attempt asking, and
the user's SIGINT ends the run.

**Stale messages.** The drain rule puts every report before the QMP
messages QEMU made after it, but a RESUME that the user's monitor caused
before the PAUSE reply can be read only after `paused`. It clears sound,
so it costs the pair and never makes a wrong one; the user sends SIGUSR1
again. A stale STOP is dropped with every other STOP. A `stop` that the
user types in the monitor during the attempt is undone by the attempt's
`cont`, and one typed after the attempt has ended stays, as the user
asked (section 10).

**Why the check is sound** (SN6). The `check` that the launcher sends
after it has written the paired file, and the first `query-status` reply
after that `check` has been answered, are a barrier. Five facts make
them one:

1. *One ordered output.* Every message to a QMP monitor, event or reply,
   goes through `qmp_send_response()`, which appends it to the monitor's
   one output buffer under the monitor's lock; the buffer is written to
   the channel from its start, and what a partial write leaves stays at
   its front (QEMU `monitor/qmp.c:160-171, 244-269`;
   `monitor/monitor.c:171-180, 204-272`). Messages therefore leave in
   the order in which QEMU made them. A write error other than `EAGAIN`
   drops the buffer (`monitor/monitor.c:225-228`), which on the private
   socket pair means that the launcher has gone.
2. *Events at once.* An event that is not rate-limited, as RESUME and
   MIGRATION are not, is made by the thread that raises it before the
   raising call returns; a nested event waits only for the outer one
   (QEMU `monitor/monitor.c:328-339, 357-368, 376-447, 449-488`).
3. *No guest code without RESUME.* The vCPUs run only in the `running`
   state (QEMU `system/cpus.c:672-684`), which `vm_prepare_start()`
   enters only after it has made RESUME and run the state-change
   handlers (`system/cpus.c:765-801`). The only other way into `running`
   is a wakeup from `suspended` (`system/runstate.c:776-791`), a state
   the 600MP machine never enters: no device of it requests a suspend,
   QEMU's requesters being the ACPI, sPAPR and Loongson boards (QEMU
   `hw/acpi/core.c:603`, `hw/ppc/spapr_rtas.c:270`,
   `hw/mips/loongson3_virt.c:135`). cm2-qemu's test `resume-callers`
   also lists every call that sets the run state, so a QEMU release that
   adds a way into `running` fails it (`design-frontend.md` §11.5).
4. *A reply after its command.* QEMU reads `query-status` only after the
   launcher has sent it, and the launcher sends it only after `checked`,
   which follows its writing of the paired file.
5. *Frames before the save are in the socket.* A synchronous frame holds
   the BQL until its reply is applied, and a posted write's bytes are in
   the socket before the BQL is released (`design-frontend.md` §6.4);
   the migration saves the device state holding the BQL (QEMU
   `migration/migration.c:2860-2883`) before it reports `completed`. So
   every frame that could have changed QEMU's half was in the felink
   socket before the launcher read `completed`, and so before it sent
   `check`, and the machine answers `checked moved` when it has read any
   felink byte since the PAUSE reply, a frame's first included, or felink
   is readable at that moment
   (`design-frontend.md` §5.9, order 2).

So if the guest ran before the launcher finished reading, RESUME was
made before QEMU read `query-status`, hence before its reply, and
reaches the launcher first; and if QEMU sent a frame before its half was
saved, the `check` finds it. A frame after the save changes neither
half: the machine's was written at the PAUSE reply and QEMU's at the
save, and the guest writes its disk only while it runs. The decision
also requires the reply's run state to be `postmigrate` or
`finish-migrate`. Only a completed migration enters `postmigrate` (QEMU
`migration/migration.c:3471-3472`), and the VM leaves either state for
`running` only through a start, after which nothing but another
migration returns it there. For the time from `completed` to the
decision, the reply itself therefore shows that the guest did not run,
whatever the order of QEMU's messages; the time before `completed` rests
on facts 1 to 3. An event QEMU made before the PAUSE reply but the
launcher reads after `paused` can only clear sound: the client drops a
STOP, and a RESUME clears sound (*Stale messages*). The QMP spike
confirms the ordering of QEMU's messages on the patched QEMU (section
16); the orders of the control channel are the programs' own.

**The exception: the monitor's block commands.** The five facts cover
what QEMU does by itself and what its guest does. They do not cover a
command that the user types in QEMU's monitor and that changes QEMU's
half while the VM is stopped, with no frame and no RESUME; such a
command can make an unsound pair that nothing the launcher reads shows.
The monitor's block commands are such commands: they write the disk
files without a frame or an event, and the design leaves them to the
user (SN6, section 10). `loadvm`, which puts back a snapshot that the
user saved earlier with `savevm`, is not one. It reverts the disks to
the snapshot, resets the machine, registers the migration's yank
instance and loads the vmstate, in that order (QEMU
`migration/migration-hmp-cmds.c:475-489`;
`migration/savevm.c:3456-3548`, the steps at 3507, 3519, 3522 and
3526), and its reset has the type `RESET_TYPE_SNAPSHOT_LOAD` (QEMU
`system/runstate.c:527-528`), at which vme-remote closes its connection
without a frame (`design-frontend.md` §6.4, *Snapshots and loads*). The
machine then finds felink readable at end of file, so the `check`
answers `checked moved`, or it has ended at that end of file, and the
attempt discards the pair whatever the load left. A `loadvm` during the
migration still reverts the disks and resets the machine before it
fails on the yank instance, which the migration holds from its start to
its cleanup (QEMU `migration/migration.c:2068, 1389`; `util/yank.c:86-88`),
a defect of QEMU's that `TODO.md` records for a report upstream; the
closed connection discards that pair too. From the switchover of a
migration that completes until the VM runs again, `loadvm` fails before
it changes anything, because the switchover inactivates the disks
(`migration/migration.c:2839-2849`) and loading needs every disk
writable (`migration/savevm.c:3469-3471`; `block/snapshot.c:195-214,
532-563`; `block.c:2198-2215`).

**Writing the paired file.** When the migration reports `completed`,
QEMU has flushed the vmstate (QEMU `migration/savevm.c:1772-1798`) and
inactivated the disks before its last device state
(`migration/migration.c:2839-2849`), and the VM stays stopped until the
launcher's `cont`. The launcher then:

1. creates a staging directory beside FILE (`Dir.mktmpdir` with the
   prefix `.cm2-snapshot.`, mode 0700) and in it `snapshot`
   (`File::CREAT | File::EXCL | File::WRONLY | File::NOFOLLOW`, mode
   0600);
2. leaves 256 bytes for the header and copies after them the machine
   half from `RUN/machine.snapshot`, the vmstate from `RUN/vmstate` and
   the system disk (`RUN/overlay.qcow2`, or `disk.qcow2` in the
   session), each opened through the input funnel (`design-frontend.md`
   §10.4) and hashed as it is copied, each at most 2^40 bytes; the
   machine half's hash must be the digest `paused` reported, and the
   image header check runs on the disk part's first bytes as they pass
   (`design-frontend.md` §5.4), so no part that names a host file is
   kept (SN10);
3. writes the header at the start: the launch's identity hash, the base
   image's hash, B, T from `paused`, the exchange disk's size, and the
   three lengths and hashes, then the tag, which the key module computes
   under the label `cm2 snapshot` with the key loaded for this use,
   without creating it (section 5.6);
4. flushes the file durably (`design-frontend.md` §13) and closes it.

Any failure clears sound and names itself in the outcome. Each part is
read once, and the header holds the hashes of the bytes written, so the
file agrees with itself by construction.

**The copy and the loop.** The copy runs inside one pass of the
launcher's loop, in pieces of 1 MiB, and the staged file is flushed
durably once, in step 4: the copy's writes reach the disk as it goes, so
on the primary host that flush takes 6 to 10 ms after a 2.8 GiB copy,
whether or not the copy flushed before it (*measured*,
`host-measurements.md` §11). After each piece the copy stops at a queued
signal that ends the run and at the first byte that the control channel
holds. A stopped copy counts as a failed write that names what stopped
it, and the loop then acts on the signal or reads the report
(`design-frontend.md` §6.8, *Before the loop*). No report therefore
waits behind the copy for more than one piece or its one flush, far less
than the minutes of host time the guest clock's lead lasts, so the
`time` reports from which the launcher keeps the guest clock's
high-water mark take effect in time (`design-frontend.md` §6.7, rule 3,
and I8). Stopping at a report costs no pair that could be published:

1. *The copy meets only reports written after the PAUSE reply.* Each
   report written before it was whole in the channel before QEMU
   received the reply (`design-frontend.md` §5.9, *Order*). QEMU runs
   the attempt's `stop` only after it has applied the reply (*Why the
   attempt stops the VM itself*, fact 1, above), the drain rule reads
   the channel before the launcher acts on the reply to `stop`, and the
   attempt leaves Stopping only at that reply.
2. *Every such report discards the attempt.* During the copy no request
   is outstanding: the attempt sends `check` only after the copy, and
   the launcher sends no `pause` while an attempt runs. The only reports
   in their place are then `time` and those of the run's end, `ended`
   and then `warning` and `end` (`design-frontend.md` §6.8, *Reports*).
   The machine writes a `time` before the reply of the frame that made
   it due, and the PAUSE yield's own before `paused`
   (`design-frontend.md` §§5.9, order 3, and 6.5), so a `time` written
   after the PAUSE reply was made due by a frame that the machine read
   after that reply, and `check` would answer `checked moved`; `ended`
   and the channel's end discard by the table; and a report out of its
   place ends the run.

**Publishing.** At the decision, `File.link` gives the staged file the
name FILE, refusing a name that exists by then (SN8). The link is the
publication: once it has succeeded, FILE holds the whole snapshot, which
was flushed before the link, the run is marked as having taken its
snapshot, and the outcome says so. The launcher then flushes the target's
directory, so that the name survives a crash of the host, and removes
the staged name and the staging directory. A failure of either step is
printed as a warning that names the step, the path and the error, and
changes nothing else: the snapshot stays published and taken. A failed
link discards the attempt, naming the error, like any other failure, so
the user can send SIGUSR1 again.

**Outcomes printed:**

- "cm2-launcher: snapshot written to FILE (machine snapshot DIGEST)", the digest
  that a binary trace started from it names (section 6.7), followed by
  "cm2-launcher: warning: MESSAGE" for a flush of the directory, or a removal of
  the staged name or the staging directory, that failed after the link;
- "cm2-launcher: snapshot not taken: QEMU's guest ran after the PAUSE reply; send
  SIGUSR1 again", for `checked moved`, RESUME, or a run state other than
  `postmigrate` and `finish-migrate` at the decision;
- "cm2-launcher: snapshot not taken: the machine has ended the run", for `ended`
  or the end of the control channel;
- "cm2-launcher: snapshot not taken: the run is ending", for `abandon`;
- "cm2-launcher: snapshot not taken: MESSAGE", for every other cause, MESSAGE
  naming it: the machine's reason, the write error, the signal or the
  report that stopped the copy, the migration's failure, a part over its
  limit, a machine half whose hash is not the digest reported, the image
  header rule, the key's state, the link's error or QMP's error class.

When several causes discard an attempt, the outcome names the first.

A paired snapshot of a run with a CD attached is refused when the run
starts: `-O` with `-C` is a usage error, because a CD's contents are
neither in the snapshot nor pinned by the identity. So is one of a run
with the guest network: `-O` with `-N` is a usage error, because slirp
saves none of the connections the guest opened, and a migration stream
with slirp's section loads only into a QEMU that has the network
(`design-frontend.md` §6.14).

### 6.4 Restoring a paired snapshot

`cm2-launcher restore` checks the key, the paired snapshot's header and the
launch before it creates anything. It then hashes each part as it copies
it into the run's private directories, and hands `cm2-emu` and QEMU
only the copies it hashed:

1. **Arguments** as `cm2-launcher run` checks them (`design-frontend.md`
   §§6.8, 7.1): the launcher configuration, its machine settings through
   `cm2-emu config`, the QEMU directory, the image directory with `-g`,
   the exchange disk with `-x`, and with `-O` the target (section 6.3).
   With `-N` the restore attaches the guest network, which it may add
   to any paired snapshot, since no paired snapshot holds network state
   (`design-frontend.md` §6.14).
2. **The key**, loaded without creating it: it must exist and pass the
   checks of section 6.6. A missing key is refused, since no snapshot of
   this user's can verify without it. No form of `cm2-launcher restore`
   creates the key, `-O` included.
3. **The header.** Open the file through the launcher's input funnel,
   which refuses anything but a regular file before a byte is read
   (`design-frontend.md` §10.4), and read 256 bytes; step 6 copies the
   parts from the same descriptor. The magic and the version are looked
   at first, only to choose the diagnostic, since nothing in the file is
   believed yet: a file whose first 8 bytes are not `CM2PAIR` and a NUL
   byte is refused as "FILE is a machine snapshot, not a paired
   snapshot" when they are `CM2SNAP` and a NUL byte, and as "FILE is not
   a paired snapshot" otherwise; a version other than 1 is refused as
   "FILE is a paired snapshot of version V; this launcher reads version
   1". Then the launcher computes the tag over bytes 0 to 223 and
   compares it with bytes 224 to 255 in constant time. A mismatch is
   refused: "snapshot FILE was not taken by this user, or was changed
   since". Only then are the other fields' rules checked, and that the
   file's size is 256 bytes plus the three parts' lengths (section 5.8).
4. **The launch checks.** The launch's identity hash equals the header's
   (`design-frontend.md` §7.4); the image given with `-g` has the base
   image hash, or no `-g` is given for a zero hash; the exchange disk
   given with `-x` has the recorded size, or no `-x` is given for size
   0; and B + ⌈T / 10^9⌉ + A < 2^31 − 1, A being the session clock's
   allowance (`design-frontend.md` §6.7, rules 6 and 7).
5. **The directories.** The run directory, and with `-S` the session
   directory, which must not exist: the restore makes it under a
   temporary name, as `cm2-launcher run` makes a new session
   (`design-frontend.md` §6.8, step 3), with H = B + ⌈T / 10^9⌉ + A and
   state `running` (rule 7).
6. **The parts.** Copy the machine half to `RUN/restore.snapshot`, the
   vmstate to `RUN/vmstate` and the disk part to `RUN/overlay.qcow2`, or
   to `disk.qcow2` in the session's directory, each created with
   `File::CREAT | File::EXCL | File::WRONLY | File::NOFOLLOW`, mode
   0600, hashing as it copies; compare each hash with the header's; and
   run the image header check on the disk copy's first bytes as they
   pass (SN7, SN10).
7. **The machine.** Spawn `cm2-emu serve -r RUN/restore.snapshot`,
   with the launcher configuration's machine settings as `-s` flags
   and `-O RUN/machine.snapshot` for `cm2-launcher restore -O`, as
   `cm2-launcher run` spawns the machine (`design-frontend.md` §6.8, step
   9). The machine restores itself from its half, building the
   configuration the half carries and refusing it when the flags name
   another, and refusing another layout, cost model or EEPROM input
   (section 6.2), and reports `ready CONFIG T`: CONFIG must be the hash
   step 1 read, and T the header's. At `ready` the machine has read its
   half whole, and the launcher removes `RUN/restore.snapshot`.
8. **QEMU**, spawned as `cm2-launcher run` spawns it (step 11), once the
   session directory has its name, with the snapshot's B, QEMU's `-S`,
   `-incoming defer` and the QMP pair (section 6.8), then the joining of
   section 6.5.

**Cleanup.** A refusal in steps 1 to 4 has created nothing. A failure
from step 5 to the end of the joining ends the run `launch-failed`: the
launcher sends `end` to the machine and SIGTERM to QEMU if it has
spawned them, removes the session directory the restore made, under its
temporary name or its own, and removes the three copies from the run
directory. The run directory itself stays, with `machine.err` and the
result file, as for any failed run (`design-frontend.md` §5.5). A batch
restore writes nothing back; a session restored with `-S` goes on under
the rules of a session run.

### 6.5 Joining the restored stream

The session that `cm2-emu serve -r` runs begins in the *waiting* state
of `design-frontend.md` §6.5, as every session does, and begins the
restored stream at QEMU's HELLO. The launcher's use of QMP passes
through three **phases**: *negotiating*, until both replies of the
negotiation (section 6.8); *joining*, for a restore only, until the
reply to the joining's `cont`; and *serving*. A run with `-O` goes from
negotiating straight to serving. The launcher's loop drives the joining
without blocking (`design-frontend.md` §6.8):

1. **No frame before the start.** QEMU resets the machine once while it
   creates it, with `-S` and `-incoming defer` too, inside its
   initialization and so before its main loop dispatches any QMP command
   (QEMU `hw/core/machine.c:1779`, in `qdev_machine_creation_done()`,
   which `system/vl.c:2795` calls from the function that
   `vl.c:2814-2823` reaches from `vl.c:3862`). By then QEMU is in the
   run state `inmigrate`, which it enters when it parses `-incoming`
   (`system/vl.c:3559-3563`), and in that state vme-remote opens no
   exchange: it sends nothing until the VM first starts
   (`design-frontend.md` §6.4). The reset therefore never reaches the
   machine, whose half is at a delivery point that saw no reset.
2. **The load.** In the joining phase the launcher sends
   `migrate-incoming` with the file `RUN/vmstate` (section 6.8). QEMU
   loads its half, the device's pending PAUSE and its last reply T
   among it, and reports MIGRATION `completed`, and the launcher removes
   `RUN/vmstate`.
3. **The start.** On `completed`, the launcher sends `cont`. With
   QEMU's `-S`, the VM runs only after `cont` (QEMU
   `system/vl.c:3174-3175`; `migration/migration.c:697-729`). Inside
   `cont`, before any CPU runs, the device's state-change handler sends
   HELLO with RESUME and `start_ns` T (`design-frontend.md` §6.4,
   *Snapshots and loads*).
4. **HELLO** is checked as for any run and also against the restored
   stream: RESUME set, `start_ns` equal to T, and the quantum, the bus
   timeout and the instruction time equal to the saved ones
   (`design-frontend.md` §§5.2, 6.6). The session calls
   `fe_begin_restored()` and answers without `fe_begin()`:
   HELLO_REPLY carries the posting windows of the restored stream's
   switch, the disconnected image, and the interrupt levels and credit
   of the restored machine at T, read without advancing it.
5. **Serve.** The handler then ends the migrated PAUSE and sends the
   withheld yields, each stamped at its own time (`design-frontend.md`
   §6.4), so the stream's first frame after HELLO is QEMU's first after
   T (SN12), and the session serves from here as any session does. The
   success reply of `cont` ends the joining phase.

Modeled time and replay are those of the run that took the snapshot:
the machine begins the restored stream at T with the saved state, the
frames that follow are the ones QEMU sends from its migrated state, and
the recording, whose header `fe_begin_restored()` writes with HELLO's
version string, holds them as any stream's (section 6.7).

**Failures.** The joining waits only on QEMU's replies and events and on
the machine's reports (N3), so each failure ends the run instead of
leaving a wait open:

| Event while joining | What the launcher does |
|---|---|
| an error reply to `qmp_capabilities`, `migrate-set-capabilities`, `migrate-incoming` or the joining's `cont` | ends the run as on the first signal, naming the command and QMP's error class; a QEMU at `-incoming defer` would otherwise wait for ever |
| MIGRATION `failed` or `cancelled` | the same, naming the status; QEMU normally exits first, since `migrate-incoming`'s `exit-on-error` is true unless the command sets it (QEMU `qapi/migration.json:1477-1480`) and a load that fails then exits QEMU (`migration/migration.c:792-805`) |
| `ended not-begun`: HELLO's mismatch, a migrated state without a pending PAUSE, which makes vme-remote close felink without HELLO, end of file before HELLO, or the error of `fe_begin_restored()` | SIGTERM to QEMU; the run ends with the machine's text |
| QEMU's exit | the machine reads end of file before HELLO and reports `ended not-begun`; the loop reaps both |
| a signal | as in any run (`design-frontend.md` §6.8) |

Each of these ends comes before the stream begins: the machine reports
it as `not-begun` (`design-frontend.md` §§5.9, 6.5), the run's result
reads `launch-failed`, and section 6.4's cleanup applies. The machine
reports a refusal before it sends the refusing HELLO_REPLY, so the drain
rule hands the launcher `ended` before the reply to `cont`, which QEMU
sends only after HELLO's exchange (section 6.3). An error reply to
`cont` means that the VM did not start, since QEMU returns every error
of `cont` before it starts the VM (QEMU `monitor/qmp-cmds.c:66-114`), so
QEMU has sent no HELLO. A SIGUSR1 during the joining stays pending until
the joining's `cont` has succeeded (section 6.3).

**The device state QEMU migrates.** QEMU's half carries what each
device's migration description saves. The FEBI device's guest-visible
state is in its description (`design-frontend.md` §5.8). The M48T08
clock's description in QEMU saves the lock, the address and the NVRAM,
but not the offset of a time the guest wrote or the time at which the
guest stopped the clock (QEMU `hw/rtc/m48t59.c:525-535`;
`hw/rtc/m48t59-internal.h:48-49`). cm2-qemu change 9 adds a subsection
holding both, sent when either is nonzero, so a guest that wrote its
clock before a snapshot reads the same time after a restore
(`design-frontend.md` §15; test `rtc-migrate`, §11.5).

### 6.6 Creating and checking the key

The launcher's key module does all of this; `cm2-emu` never reads
the key.

**Checks at every use.** The key file is opened through the launcher's
one input funnel, `Cm2fe::Files.open_input` (`design-frontend.md`
§10.4), with `File::RDONLY | File::NOFOLLOW | File::NONBLOCK |
File::NOCTTY`, and checked with `stat` on the open descriptor before any
byte is read: a regular file, owned by the user, mode 0600 exactly, 32
bytes. The open cannot block, so a FIFO or a device in the key's place
is refused by the check instead of holding the launcher in `open`. The
directory is checked with `File.lstat`: a directory owned by the user,
writable by no one else. A key that fails a check is refused with its
path and the rule it breaks; no option skips the check (design §2.4).

**Creation,** by a use that may create, when the open fails with
`Errno::ENOENT`:

1. Create the directory and its missing parents with mode 0700, set by
   `chmod` after each `mkdir`, so the umask cannot narrow it.
2. Remove stale temporaries: entries named `key.` followed by 16
   hexadecimal digits, older than one hour, the user's own.
3. Draw 32 bytes from `SecureRandom.random_bytes`, which reads the
   operating system's generator, into a temporary named `key.` and 16
   random hexadecimal digits, created with `File::CREAT | File::EXCL |
   File::WRONLY | File::NOFOLLOW`, mode 0600; write, flush durably and
   close it.
4. `File.link` the temporary to `key`, then remove the temporary and
   flush the directory. `Errno::EEXIST` from the link means that another
   process created the key first, whose key step 5 loads. Any other
   error of the link is refused, naming the path and the error, once the
   temporary is removed. Once the link has succeeded the key exists, as
   with a snapshot's publication (section 6.3): a removal or a flush
   that fails afterwards prints a warning naming the path and the error,
   and step 5 goes on.
5. Load the key as any use does, so the creator also checks what it
   made.

`link` is atomic on every POSIX filesystem, home directories on NFS
included, where `O_EXCL` on the target and `flock()` are not reliable, so
two first uses never leave two keys. The launcher keeps the key's bytes
only for the use that loaded them; Ruby cannot reliably erase them, so
they stay in the process's memory until it exits
(`design-frontend.md` §10.6).

### 6.7 Binary traces

A binary trace is a machine snapshot and a recording that starts from
it. `cm2-launcher restore -o REC`, which passes `-o` to `cm2-emu serve
-r`, and any caller of the restore that starts a recording before
`fe_begin_restored()`, as the harnesses of section 11.3 do, record from
the restored delivery point: the recording's header names the snapshot
digest in its starting-snapshot field, which is zero for a stream that
starts at power-up (`design-frontend.md` §5.3). `cm2_machine_restore()`
begins the native stream at once and records nothing, as
`cm2_machine_create()` does. `cm2-emu replay REC SNAPSHOT` restores the
machine from SNAPSHOT first, on the route the header names, without
beginning the stream: its first step reads the identity, and a snapshot
that carries another configuration than the header is refused, naming
both hashes, before anything is built; its second builds the machine
and reads the rest. `fe_replay()` then checks that the header names the
digest of the snapshot restored and the restored funnel's stream, before
the header's machine identity, and replays from there. The digest is
checked after the restore, not before it, because the restore hashes
exactly the bytes it parses (`snap_read_end()`, section 7.2): the digest
`fe_replay()` checks is the digest of what was restored, computed in the
one pass that restored it, with no gap between a check and the use of
what it checked. Checking first would read the file twice, about 35 MB
each time at the smallest configuration, and the restore would still
read bytes that could have changed since the check. The funnel is the
replay's one starting point: a funnel a finished restore filled replays from the snapshot whose digest it holds, the one
the restore computed, and any other from power-up. `fe_replay()` refuses
a header that names another starting point, so no caller can name one
snapshot and replay on a machine restored from another; it then begins
the restored stream with that digest. Because a wrong snapshot carries
its own cost model, strict switch and totals, `fe_replay()` checks the
starting point before the machine identity, so that the refusal names
the snapshot rather than one of those. QEMU does not run. A recording of
the user-mode route, which has no snapshots, takes no snapshot operand
and is refused whenever its header names a snapshot (section 5.4). A
recording that names a snapshot is refused without one, and one that
names none with one, before the snapshot is opened. Records, END and the
posted-against-synchronous comparison are those of any recording.

`cm2-launcher replay` recognizes a paired snapshot operand by its first eight
bytes, `CM2PAIR` and a NUL byte, and checks its header's structure as a
restore does (section 6.4, step 3), every rule but the tag: the version,
the reserved bytes, each field's range and the file's length. It loads
no key and prints `cm2-launcher: snapshot FILE: tag not checked`, so a user
replays a binary trace that another user took, and a header changed on
purpose replays as what it says (the project owner's decision 7, section
16). The checks it keeps stop damage, not forgery: the machine half
reaches nothing but `cm2-emu replay`, which parses it as untrusted input
(section 10). Any other operand it passes to `cm2-emu replay` as it is,
which reads a machine snapshot and refuses anything else by its magic.
For a paired snapshot it copies the machine half into a private
temporary directory (`Dir.mktmpdir` with the prefix `cm2-replay.`, mode
0700), hashing it, and passes the copy only if its hash is the header's.
The copy can hold Thinking Machines microcode (section 10), so the
launcher removes the directory on every way out of the command: once
`cm2-emu replay` has exited, at once when the hash differs, and after an
interrupt, which reaches the child as SIGTERM (`design-frontend.md`
§7.1). Only the launcher's own death leaves it in `TMPDIR`.

### 6.8 The QMP client

**Transport.** A socket pair the launcher makes at launch
(`UNIXSocket.pair`), QEMU's end passed as descriptor 5 and named by
`-chardev socket,id=ctl0,fd=5 -qmp chardev:ctl0`
(`design-frontend.md` §7.4). Only runs with `-O` and restores have one.

**In the loop.** The client takes part in the launcher's loop like the
control channel: it never blocks, and every message it reads comes out
of `each_ready` (section 7.2), so creating a client only stores its
socket. Its use passes through the phases of section 6.5:
*negotiating*, *joining* for a restore, and *serving*.

**Negotiation.** In the negotiating phase the client takes the greeting
from `each_ready`, then sends `qmp_capabilities` with no `enable`
argument, so QEMU's out-of-band execution stays off and it runs every
command in the order it reads them (QEMU `monitor/qmp.c:481-543`); at
its reply it sends `migrate-set-capabilities` with `events` on, and at
that reply negotiation is done. QEMU creates its monitors only after its
character devices, and a console socket with `wait=on` holds QEMU there
until a client connects (QEMU `system/vl.c:3794, 3835`;
`chardev/char-socket.c:1234-1235`), so the greeting can be long in
coming; since the loop never blocks on it, a signal ends the run
meanwhile. An error reply during negotiation ends the run, naming the
command and QMP's error class. **QMP is idle** when negotiation is done,
a restore's joining has ended, and no command is outstanding.

**Replies and events.** Every command carries an `id`, a decimal
counter, and a reply is matched to its outstanding command by it, in
every phase and every state of an attempt; a reply whose `id` matches no
outstanding command, or whose shape differs from its command's, ends the
run as a malformed message does. Events other than RESUME and MIGRATION
are checked against the limits below and dropped: QEMU raises others,
such as RESET when the guest reboots (QEMU `system/runstate.c:563-570`)
and STOP whenever the VM stops, and none of them bears on an attempt or
the joining, whose one stop is its own `stop` command (section 6.3). A
RESUME or MIGRATION event read while neither an attempt nor the joining
runs is dropped too, and so is every message read once the launcher is
ending the run, when a QMP failure only closes the channel
(`design-frontend.md` §6.8, *Ending the run*).

**Messages.** QMP messages are JSON objects, each ended by a line feed,
which QEMU precedes with a carriage return, JSON whitespace to the
parser (QEMU `monitor/monitor.c:249-266`). The client reads at most
65,536 bytes up to the line feed and parses them with `JSON.parse` and
`max_nesting: 64`, which refuses a container nested 65 deep that holds
a value before it descends further, and accepts an empty one there
(`host-measurements.md` §10); these limits are *labelled choices*, about
ten times the longest message the client expects. A message that is not
an object, or that breaks a limit, ends the run. The client reads the
event names RESUME and MIGRATION, the `status` of MIGRATION and of
`query-status`'s reply, which it compares with QEMU's status names, and
the `class` of an error, which a message shows only when it is 1 to 32
ASCII letters and shows as `unknown` otherwise. A string may hold any
character, U+0000 included (`host-measurements.md` §10), but the client
only compares strings with fixed names and shows nothing of QEMU's text
but such a class, so no byte QEMU chose reaches the terminal. Every
message it sends is made by `JSON.generate` from a Hash, so one encoder
escapes every string.

**Commands.** The client sends `qmp_capabilities` and
`migrate-set-capabilities` while negotiating, `migrate-incoming` and
`cont` while joining, and `stop`, `migrate`, `migrate_cancel`,
`query-status` and `cont` in an attempt. `migrate` and
`migrate-incoming` name the file through the structured `channels`
argument: one channel of type `main` whose address has transport `file`,
the path and offset 0 (QEMU
`qapi/migration.json:1318-1328, 1349-1386, 1460-1463, 1532-1535`), never
a URI that QEMU would parse. QEMU opens the outgoing file with
`O_CREAT | O_WRONLY`, mode 0600, and truncates it (QEMU
`migration/file.c:106-115`); the run directory is private to the user
(`design-frontend.md` §5.5).

### 6.9 Cost and termination

Saving, restoring and copying make one pass over their input, bounded by
its length, and the array row visits each canonical element once. Every
loop in the reader advances by at least one byte or one element, and
every count it trusts is checked against what remains first, so a
restore ends on any input.

The launcher's waits end on QEMU's events and replies, on the machine's
reports or on the run's end, never on a timeout (N3), and its loop acts
on signals in every one of them (`design-frontend.md` §6.8):

- *the QMP greeting and the negotiation's replies,* once QEMU has
  created its monitors, which a console socket with `wait=on` holds back
  until a client connects (section 6.8);
- *a restore's joining:* `ready`, the load's `completed` and the reply
  to `cont`, each ended by QEMU or the machine, or by a failure that
  ends the run (section 6.5);
- *a pending request,* until QMP is idle;
- *an outstanding `pause`,* until the next pausable yield, which a guest
  that reaches the FEBI at least once per quantum defers for as long as
  it does so (section 6.3);
- *the reply to the attempt's `stop`,* which QEMU sends once it has
  applied the PAUSE reply, stopped the VM and drained and flushed its
  disks (section 6.3; QEMU `system/cpus.c:296-323`);
- *the migration's terminal status and the replies to `migrate` and
  `migrate_cancel`,* which QEMU sends as the migration ends;
- *the `check` round trip,* which the machine answers between frames, or
  which `ended` or the channel's end replaces (section 6.3);
- *the `query-status` loop,* until QEMU leaves `finish-migrate`, which
  it does when its migration thread takes the BQL after `completed`;
- *the reply to the attempt's `cont`,* which QEMU sends when it has
  started the VM.

Numbers are in section 12.

## 7. Interfaces

### 7.1 The public API

`include/cm2/machine.h` gains:

```c
/*
 * What a restore takes from its caller. The cost model and the strict
 * switch are the snapshot's, so they have no field here.
 */
typedef struct cm2_machine_restore_params {
	cm2_budget_limits_t		 limits;	/* budget limits */
	cm2_fastpath_set_t		 fastpaths;	/* those that may run */
	const cm2_febi_eeprom_image_t	*febi_eeprom;	/* NULL: empty log */
} cm2_machine_restore_params_t;

/*
 * Save m as a machine snapshot of the native API route, written to fd
 * from its offset; fd stays the caller's. m must be at a rest point: its
 * native stream has begun and not ended, its last completion equals its
 * last reply, and it has not stopped. Otherwise fails with
 * CM2_ERR_INVALID naming the first condition that fails, before writing
 * anything. A write error is CM2_ERR_IO, after which the caller removes
 * what was written. Saving drains the array, which changes when bundles
 * execute and nothing else, and fills *digest, which may be NULL, with
 * the SHA-256 of the bytes written.
 */
cm2_status_t	cm2_machine_save(cm2_machine_t *m, int fd,
		    cm2_sha256_digest_t *digest, cm2_error_t *error);

/*
 * Build a machine from the machine snapshot read from fd, from its
 * offset to its end, with the configuration the snapshot carries.
 * config may be NULL; otherwise it must name that configuration, as a
 * cross-check. On success *machinep is a running machine whose native
 * stream has begun at the snapshot's time, and *digest, which may be
 * NULL, holds the SHA-256 of the bytes read. Fails, with *machinep NULL
 * and nothing left behind, with CM2_ERR_INVALID for a malformed snapshot,
 * one whose configuration text does not parse back to itself or to its
 * hash, or one of another route, CM2_ERR_UNSUPPORTED for another layout
 * or a cost model this build lacks, CM2_ERR_MISMATCH for a config that
 * names another configuration or for another EEPROM input,
 * CM2_ERR_BUDGET for a total above params->limits, CM2_ERR_IO for a read
 * error and CM2_ERR_NOMEM.
 */
cm2_status_t	cm2_machine_restore(int fd, const cm2_config_t *config,
		    const cm2_machine_restore_params_t *params,
		    cm2_machine_t **machinep, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);
```

`include/cm2/config.h` has the canonical text and the configuration
hash of section 5.7. Both validate first: a configuration that fails
`cm2_config_validate()` has neither, and the call returns validation's
status and message with the text empty or the digest zero. The fast-path
set decides only whether the host's SHA-256 instructions compute the
digest, never its value, so the hash keeps its fast path's off switch
(design §12.1).

```c
/* Room for the longest canonical text and its NUL. */
#define CM2_CONFIG_TEXT_MAX	1024

cm2_status_t	cm2_config_format(const cm2_config_t *config,
		    char text[CM2_CONFIG_TEXT_MAX], size_t *length,
		    cm2_error_t *error);
cm2_status_t	cm2_config_hash(const cm2_config_t *config,
		    cm2_fastpath_set_t fastpaths, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);
/*
 * Read a configuration a file carries, as a recording's header and the
 * identity root do: the canonical text in a field of CM2_CONFIG_TEXT_MAX
 * bytes, zero bytes after it, and its hash. The text must parse, render
 * back to the same bytes and hash to sha256; CM2_ERR_INVALID names the
 * rule broken, and the caller puts the file's name in front.
 */
cm2_status_t	cm2_config_from_carried(
		    const uint8_t text[CM2_CONFIG_TEXT_MAX],
		    const uint8_t sha256[CM2_SHA256_DIGEST_SIZE],
		    cm2_config_t *config, cm2_error_t *error);
```

The identity root and a recording's reader (`design-frontend.md` §5.3)
both read the carried text through `cm2_config_from_carried()`, so the
two apply one set of rules to it.

`include/cm2/sha256.h` has an incremental form, which the container
uses to compute the snapshot digest as the bytes pass. It wraps the
vendored FreeBSD code's own `SHA256_Init()`, `SHA256_Update()` and
`SHA256_Final()` (design §2.2), in the variant the fast-path set selects
when the hash begins. The context holds the members of FreeBSD's
`SHA256_CTX` under cm2's own names, since that type cannot appear in a
public header; each call copies them member by member into a
`SHA256_CTX` on the stack, runs the vendored function and copies them
back, and `sha256.c` asserts that the members' sizes agree. Handing the
vendored code a pointer into cm2's struct instead, as storage cast to
`SHA256_CTX`, would access the object through a type it does not have,
which the C aliasing rules leave undefined. Begin zeroes its stack copy
before the vendored init, which sets the chaining value and the bit
count but not the partial block, so every byte of the context is
defined. No secret passes through cm2's SHA-256, since the key and its
tags belong to the launcher (section 5.6), so the header has no clearing
function. `cm2_sha256()` calls the vendored functions on one local
context directly, without the copies, and equals begin, one update and
end, which the tests check:

```c
/*
 * A hash in progress. The members are private to sha256.c: the
 * fast-path set the hash began under and the vendored hash state.
 */
typedef struct cm2_sha256_context {
	cm2_fastpath_set_t	private_fastpaths;
	uint32_t		private_state[8];	/* chaining value */
	uint64_t		private_bit_count;
	uint8_t			private_buffer[CM2_SHA256_BLOCK_SIZE];
} cm2_sha256_context_t;

/*
 * Hash a message given in pieces: begin, update for each piece in
 * order, then end. The digest equals cm2_sha256() of the pieces joined,
 * however the message is split, and the fast-path set given to begin
 * serves the whole hash. Begin must come again before the context is
 * used for another message.
 */
void	cm2_sha256_begin(cm2_sha256_context_t *context,
	    cm2_fastpath_set_t fastpaths);
void	cm2_sha256_update(cm2_sha256_context_t *context, const void *data,
	    size_t length);
void	cm2_sha256_end(cm2_sha256_context_t *context,
	    cm2_sha256_digest_t *digest);
```

### 7.2 Internal interfaces

**The container,** `src/snap/snap.h`. It knows the header's route only
as a byte, which the machine layer checks (section 6.2):

```c
#define SNAP_HEADER_BYTES	41
#define SNAP_BLOCK_MAX		1048576u	/* longest data block */

typedef struct snap_writer snap_writer_t;	/* opaque */
typedef struct snap_reader snap_reader_t;	/* opaque */

/*
 * Write the header, the magic, route and layout, to fd and start the
 * snapshot digest over every byte written. Fails only with
 * CM2_ERR_NOMEM; write errors are kept for snap_write_end().
 */
cm2_status_t	snap_write_begin(int fd, uint8_t route,
		    const cm2_sha256_digest_t *layout,
		    cm2_fastpath_set_t fastpaths, snap_writer_t **w,
		    cm2_error_t *error);
/* Write root id's section id; no section may be open. */
void		snap_section_begin(snap_writer_t *w, uint32_t id);
/*
 * The sink a row's writer writes its payload to while a section is
 * open. It buffers at most one data block and writes each full one.
 */
const cm2_schema_writer_t *snap_section_sink(snap_writer_t *w);
/* Write the open section's last data block, if any, and its end marker. */
void		snap_section_end(snap_writer_t *w);
/*
 * Flush, report the first write error as CM2_ERR_IO naming it, fill
 * *digest, which may be NULL, with the snapshot digest, and free w,
 * whatever the outcome.
 */
cm2_status_t	snap_write_end(snap_writer_t *w, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);

/*
 * Read the 41-byte header from fd and start the snapshot digest. Refuses
 * another magic with CM2_ERR_INVALID, then a layout digest other than
 * layout with CM2_ERR_UNSUPPORTED naming both; on success sets *route to
 * the header's route byte, for the caller to check. On failure *r is
 * NULL and nothing is left.
 */
cm2_status_t	snap_read_begin(int fd, const cm2_sha256_digest_t *layout,
		    cm2_fastpath_set_t fastpaths, snap_reader_t **r,
		    uint8_t *route, cm2_error_t *error);
/* Read the next section's id; CM2_ERR_INVALID naming both unless id. */
cm2_status_t	snap_section_open(snap_reader_t *r, uint32_t id,
		    cm2_error_t *error);
/*
 * Read exactly length bytes of the open section's payload, across data
 * blocks. CM2_ERR_INVALID if the section ends first, a block is longer
 * than SNAP_BLOCK_MAX, or a data block shorter than SNAP_BLOCK_MAX is
 * followed by another.
 */
cm2_status_t	snap_section_read(snap_reader_t *r, void *bytes,
		    size_t length, cm2_error_t *error);
/*
 * Read the open section's whole payload into buffer and its length into
 * *length, then end the section. A payload longer than bound is
 * CM2_ERR_INVALID as soon as it passes the bound, before more is read.
 */
cm2_status_t	snap_section_read_all(snap_reader_t *r, uint8_t *buffer,
		    size_t bound, size_t *length, cm2_error_t *error);
/*
 * End the open section; CM2_ERR_INVALID if payload bytes come before
 * its end marker.
 */
cm2_status_t	snap_section_close(snap_reader_t *r, cm2_error_t *error);
/*
 * After the last section: CM2_ERR_INVALID if any byte is left in fd,
 * otherwise fill *digest, which may be NULL, with the snapshot digest.
 * Frees r whatever the outcome.
 */
cm2_status_t	snap_read_end(snap_reader_t *r, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);
/* Free r after a refusal, without the end's checks; NULL does nothing. */
void		snap_read_free(snap_reader_t *r);
/*
 * Write the framing line of the layout text, formatted from the
 * constants the reader and the writer use.
 */
void		snap_frame_layout(const cm2_schema_writer_t *out);
```

The writer and the reader stop through `cm2_fatal()` when called out of
order, such as a section begun inside another; no input reaches that
check.

**The machine,** `src/core/machine_impl.h`. `machine.c` keeps the routes
that have snapshots, `FE_ROUTE_FULL_SYSTEM` and `FE_ROUTE_NATIVE_API`,
in one static table, which the save, the restore and the funnel row's
routes line read (section 5.4):

```c
/*
 * Drain m's array, then check that m is at a rest point of a stream on
 * route: the stream has begun on route and not ended, its last
 * completion equals its last reply, and neither m, a sequencer core nor
 * the drained array has stopped. CM2_ERR_UNSUPPORTED for a route that
 * has no snapshots; CM2_ERR_INVALID naming the first condition that
 * fails, a stop by its code and explanation. Writes nothing.
 */
cm2_status_t	machine_snapshot_ready(cm2_machine_t *m, fe_route_t route,
		    cm2_error_t *error);
/*
 * Write a machine snapshot of m's stream on route to fd:
 * machine_snapshot_ready(), then the header and every root in table
 * order. cm2_machine_save() passes FE_ROUTE_NATIVE_API and the felink
 * session, at a pause request, FE_ROUTE_FULL_SYSTEM. The errors of
 * machine_snapshot_ready(), and CM2_ERR_IO for a write error, after
 * which the caller removes the file. Fills *digest, which may be NULL,
 * with the snapshot digest.
 */
cm2_status_t	machine_snapshot_write(cm2_machine_t *m, fe_route_t route,
		    int fd, cm2_sha256_digest_t *digest, cm2_error_t *error);
/* A restore in progress: header and identity row read, nothing built. */
typedef struct machine_restore machine_restore_t;	/* opaque */

/*
 * The restore's first step (section 6.2, steps 1 and 2): read the
 * header and the identity row of the machine snapshot of route on fd,
 * from its offset; refuse another magic, layout or route; parse the
 * configuration text and check it against its hash and, when config is
 * not NULL, against config's hash. On success *restorep holds the
 * reader at the second section, and *carried points at the snapshot's
 * configuration, valid until the restore is finished or abandoned.
 * Builds nothing. The errors of cm2_machine_restore() that the header
 * and the identity row raise, and CM2_ERR_UNSUPPORTED for a route that
 * has no snapshots; on any error *restorep is NULL and nothing is left.
 */
cm2_status_t	machine_restore_begin(int fd, fe_route_t route,
		    const cm2_config_t *config, machine_restore_t **restorep,
		    const cm2_config_t **carried, cm2_error_t *error);
/*
 * The second step (section 6.2, steps 3 to 5): build the machine from
 * the carried configuration and params, refuse another initial EEPROM,
 * read the other rows in table order; require the machine's inference
 * record, with the sequencer's halt samples taken, to equal the one the
 * machine row read; read the end; and free restore whatever the
 * outcome. The funnel then holds the snapshot digest the restore
 * computed (fe_restore_finish()), and its stream is restored, not
 * begun: the caller begins it with fe_begin_restored(). The remaining
 * errors of cm2_machine_restore(); on any error *machinep is NULL and
 * nothing is left. Fills *digest, which may be NULL, with the snapshot
 * digest.
 */
cm2_status_t	machine_restore_finish(machine_restore_t *restore,
		    const cm2_machine_restore_params_t *params,
		    cm2_machine_t **machinep, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);
/* Free a restore that is not to be finished; NULL does nothing. */
void		machine_restore_abandon(machine_restore_t *restore);
/*
 * Both steps with nothing between them: machine_restore_begin(), then
 * machine_restore_finish(). cm2_machine_restore() and the snapshot
 * operand of cm2-emu replay use it; cm2-emu serve -r calls the steps
 * itself, to write the front panel's HELLO between them.
 */
cm2_status_t	machine_snapshot_read(int fd, fe_route_t route,
		    const cm2_config_t *config,
		    const cm2_machine_restore_params_t *params,
		    cm2_machine_t **machinep, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);
/*
 * This build's layout text: the framing line, the encoding line and
 * every root's lines in table order; and its SHA-256, the layout digest.
 */
void		machine_snapshot_layout(const cm2_schema_writer_t *out);
void		machine_snapshot_layout_digest(cm2_sha256_digest_t *digest);
/*
 * The machine's state digest: the digests of the rows that have one,
 * folded in table order (section 5.3). Fails as the array's drain fails.
 */
cm2_status_t	machine_state_digest(cm2_machine_t *m, bool with_memory,
		    uint64_t *digest, cm2_error_t *error);
/*
 * Whether a and b, machines of one configuration, differ in what a
 * snapshot saves: *root names the first root that differs, or is NULL.
 * Reads stopped machines too. Fails as the arrays' drains fail.
 * machine_compared_differs() is the same over the compared set of the
 * rows that have a state digest, memory only when with_memory.
 */
cm2_status_t	machine_saved_differs(cm2_machine_t *a, cm2_machine_t *b,
		    const char **root, cm2_error_t *error);
cm2_status_t	machine_compared_differs(cm2_machine_t *a, cm2_machine_t *b,
		    bool with_memory, const char **root, cm2_error_t *error);
/* The use of a budget resource, which the harnesses set limits from. */
uint64_t	machine_budget_used(const cm2_machine_t *m,
		    cm2_resource_t resource);
```

**The funnel,** `src/frontend/frontend.h`:

```c
/*
 * CM2_OK when f's stream has begun on route, has not ended and is at a
 * delivery point; otherwise CM2_ERR_INVALID naming the first condition
 * that fails.
 */
cm2_status_t	fe_check_rest(const fe_funnel_t *f, fe_route_t route,
		    cm2_error_t *error);
/*
 * The funnel's saved form, generated from funnel.schema: write it, its
 * largest length, its layout lines and its state digest. fe_save()
 * requires f at rest.
 */
void		fe_save(const fe_funnel_t *f, const cm2_schema_writer_t *out);
size_t		fe_saved_max_bytes(void);
void		fe_saved_layout(const cm2_schema_writer_t *out);
uint64_t	fe_state_digest(const fe_funnel_t *f);
/*
 * Parse and check a saved form into f, whose stream has not begun and
 * which no restore has filled: elements, relations, and a last
 * completion equal to the last reply. The stream's route, which the
 * form does not hold, is route: the snapshot header's. CM2_ERR_INVALID
 * naming the field or relation; a refusal leaves f as it was.
 */
cm2_status_t	fe_restore_state(fe_funnel_t *f, fe_route_t route,
		    const uint8_t *bytes, size_t length, cm2_error_t *error);
/*
 * Begin the stream a restore filled: write the recording's header, if
 * fe_record_start() came first, naming snapshot, the digest of the
 * snapshot whose restore filled f, as its starting snapshot; and mark
 * the stream begun, without charging the budget, advancing the machine
 * or collecting a reply. CM2_ERR_INVALID unless a restore has filled f
 * and its stream has not begun; CM2_ERR_IO for a failed write of the
 * recording's header.
 */
cm2_status_t	fe_begin_restored(fe_funnel_t *f,
		    const cm2_sha256_digest_t *snapshot, cm2_error_t *error);
/*
 * Whether a restore has filled f and its stream has not begun; if so,
 * *stream is the restored stream, route included, which replay compares
 * with a recording's header.
 */
bool		fe_restored_stream(const fe_funnel_t *f, fe_stream_t *stream);
/*
 * A route's key in a snapshot's layout text, such as "full-system":
 * lowercase letters and hyphens. A switch over route, which
 * -Wswitch-enum keeps complete.
 */
const char	*fe_route_key(fe_route_t route);
```

The starting snapshot digest, the recording header's field at offset 168
(`design-frontend.md` §5.3), is `fe_record_header_t.start_snapshot`, not
part of the caller's `fe_record_ident_t`: the funnel writes it from how
the stream begins, zero from `fe_begin()`, whose stream starts at
power-up, and the restored snapshot's digest from `fe_begin_restored()`,
which takes the digest the restore computed and `fe_restore_finish()`
recorded in the funnel; none of its callers (`cm2_machine_restore()`,
the session of `cm2-emu serve -r` at the resuming HELLO, and
`fe_replay()`) passes one. So a power-up stream names no snapshot by
construction, and no caller check is needed. A header read from a file
may name any digest; replay refuses one that differs from what it
expects. `fe_replay_options_t` names no starting point: the funnel is
the one source. `fe_replay()` replays from the snapshot a finished
restore recorded in the funnel (`fe_restored_stream()`), refusing a
header whose digest or stream, the route included, differs from it, and
begins with `fe_begin_restored()`; into any other funnel it replays from
power-up, refusing a header that names a snapshot, and begins with
`fe_begin()`. `fe_begin()` refuses a funnel that a restore has filled.

**The array,** `src/array/snapshot.h`, a header of its own, so the
machine layer reaches the array root without `array_impl.h`, the array's
internals:

```c
/* The most values in one run, which the layout's runs line names. */
#define ARRAY_SNAP_RUN_MAX		65536u
/*
 * The bytes of each part form's length in the array root, which the
 * writer, the reader and the layout's parts line all use.
 */
#define ARRAY_SNAP_PART_LENGTH_BYTES	4u

/*
 * Write the array root's payload to out: runs over the canonical walk,
 * each as long as it can be up to ARRAY_SNAP_RUN_MAX values, that skip
 * exactly the zero elements, then each declared part's form after its
 * length. CM2_ERR_NOMEM for a run's or a part's buffer; write errors
 * are the sink's.
 */
cm2_status_t	array_snapshot_write(cm2_array_t *array,
		    const cm2_schema_writer_t *out, cm2_error_t *error);
/*
 * Read the array root's payload from the open section of r into array,
 * fresh from creation, restoring each element that differs from it
 * through cm2_array_restore() and each part's form through its restore
 * hook. CM2_ERR_INVALID, naming the element or the part, for a run that
 * overruns the walk or is empty, a payload that ends before the walk, a
 * part's length above its bound and bytes after the last part; a part's
 * refusal keeps the part's status. Stops at the first refusal.
 */
cm2_status_t	array_snapshot_read(cm2_array_t *array, snap_reader_t *r,
		    cm2_error_t *error);
/*
 * The array root's layout lines: the runs line, one line per canonical
 * field in walk order, the parts line, then the lines of each part in
 * parts, the machine layer's table, that has a layout hook. The layout
 * depends on no machine, so it takes the table, not an array.
 */
void		array_snapshot_layout(const cm2_schema_writer_t *out,
		    const cm2_array_part_ops_t *const parts[CM2_ARRAY_PART_COUNT]);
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

`cm2_array_part_ops_t` (`design-router.md` §7.1) gains, for a part whose
state a schema declares:

```c
	/* The generated layout lines of the part's root owner. */
	void	(*layout)(const cm2_schema_writer_t *out);
	/* The generated bound of the part's saved form for its context. */
	size_t	(*max_bytes)(const void *self);
```

The walk's visitor returns `bool`: true to go on (`design-array.md`
§7.8).

**The other owners.** `cm2_timing_check_at(const cm2_timing_state_t *,
const cm2_timing_profile_t *, uint64_t t_ns, cm2_error_t *)` refuses a
next slot start beyond the first tick at or after T plus the longest
slot's ticks with `CM2_ERR_INVALID` (`design-timing.md` §7.2);
`cm2_timing_state_layout()` is the generated layout of the timing
owner. `seq_saved_max_bytes()` and `seq_saved_layout()` export the
sequencer's generated bound and layout (`design-sequencer.md` §7.1), and
`febi_saved_layout()` the FEBI's. The machine row's generated functions
are `static` in `machine.c`, the owning file.

**The budget,** `include/cm2/budget.h`. The enumeration lists the totals
first:

```c
typedef enum cm2_resource {
	CM2_RESOURCE_MICROCYCLES,	/* total */
	CM2_RESOURCE_TRACE_BYTES,	/* total */
	CM2_RESOURCE_TOTALS,		/* the number of totals */
	CM2_RESOURCE_HOST_MEMORY = CM2_RESOURCE_TOTALS,	/* level */
	CM2_RESOURCE_COUNT
} cm2_resource_t;

/* Set a total's use during a restore; a level is cm2_fatal(). */
void		cm2_budget_restore_total(cm2_budget_t *budget,
		    cm2_resource_t total, uint64_t used);
/* CM2_ERR_BUDGET naming the first resource used beyond its limit. */
cm2_status_t	cm2_budget_check(const cm2_budget_t *budget,
		    cm2_error_t *error);
/* At the machine's destruction: cm2_fatal() unless every level is 0. */
void		cm2_budget_fini(const cm2_budget_t *budget);
/*
 * The resource's key in a snapshot's layout text, such as "trace-bytes":
 * lowercase letters, digits and hyphens.
 */
const char	*cm2_resource_key(cm2_resource_t resource);
```

`cm2_resource_key()` is a `switch` over the enumeration, as
`cm2_resource_name()` is, so `-Wswitch-enum` holds both complete, and
the machine row's totals line takes each position's key from it
(section 5.5). `cm2_budget_release()` of a total stops through
`cm2_fatal()`. A resource that is never released must be a total, and
`cm2_budget_fini()` catches one listed as a level in every test that
destroys a machine, so the classification that decides what a snapshot
saves is checked rather than trusted. The only window in which a use may
exceed its limit is inside a restore, between the set hook and
`cm2_budget_check()`, and nothing charges the budget there.

**The schema library** gains the `record` kind (`CM2_SCHEMA_RECORD`),
its encoder and decoder, and `CM2_SCHEMA_ENCODING`, the encoding line of
section 5.5; the generator emits `T_layout(const cm2_schema_writer_t *)`
for every owner, `static` for a private owner as its other functions are
(`design-state-schema.md` §§7.2, 8).

**The session,** `src/felink/session.c`, takes the machine's part of
pairing through the control channel's `pause` and `check` requests, and
of joining through QEMU's resuming HELLO (`design-frontend.md` §§5.9,
6.5). At a `pause` it calls `machine_snapshot_write()` with
`FE_ROUTE_FULL_SYSTEM` on the `-O` file. With `-r`, `cm2-emu serve`
calls `machine_restore_begin()` with `FE_ROUTE_FULL_SYSTEM` and the
configuration given with `-c` or `-s`, or none, opens the front panel
with the configuration the snapshot carries (`design-panel.md` §7.3),
then calls `machine_restore_finish()` before it reports `ready`; the
session keeps the snapshot digest that call computed and passes it to
`fe_begin_restored()` at the HELLO that sets RESUME. It reads no key and
speaks no QMP.

**The launcher's modules,** in Ruby, in `tools/frontend/lib/cm2fe/`.
The key module is the only code of the launcher's library that reads the
key or calls `OpenSSL::HMAC`:

```ruby
# key.rb: the per-user key, its checks and its tags.
module Cm2fe
  module Key
    # A key that cannot be used; the message names the path and the rule
    # broken, never the key's bytes.
    class Error < StandardError
    end

    # The key or its directory does not exist and the use may not create
    # it, so the caller can name the key's state: a launch says that
    # images must be sealed or adopted first, and an attempt is discarded.
    class Missing < Error
    end

    # One label per use. No caller passes a label: a use that is not a key
    # here raises KeyError.
    LABELS = {
      image_manifest: "cm2 image manifest",
      snapshot: "cm2 snapshot",
    }.freeze

    # The directory that holds the key, from env (section 5.6):
    # XDG_STATE_HOME/cm2 when XDG_STATE_HOME is absolute, otherwise
    # HOME/.local/state/cm2. Raises Error for an unset or relative HOME.
    def self.directory(env = ENV); end

    # The key's 32 bytes. The key file is opened through
    # Files.open_input, without following a symbolic link, and refused
    # unless the open descriptor is a regular file of 32 bytes, owned by
    # the user, mode 0600, in a directory owned by the user and writable
    # by no one else. With create: true a missing key is made
    # first, through a temporary and a link, so two first uses end with
    # one key; a removal or a flush that fails after the link is a
    # warning written to err. The directory comes from env. Raises
    # Missing for a missing key without create, and Error naming the path
    # and the rule broken.
    def self.load(create:, env: ENV, err: $stderr); end

    # HMAC-SHA-256 under key of LABELS[use], a NUL byte and message.
    def self.tag(key, use, message); end

    # Whether two 32-byte tags are equal, in time independent of their
    # contents (OpenSSL.fixed_length_secure_compare).
    def self.tags_equal?(a, b); end
  end
end
```

The QMP client keeps the protocol and nothing of the attempt or the
joining:

```ruby
# qmp.rb: a QMP client over one socket, driven by the launcher's loop.
module Cm2fe
  module Qmp
    class Error < StandardError
    end

    MESSAGE_MAX = 65_536    # bytes up to the line feed
    NESTING_MAX = 64        # JSON.parse's max_nesting
    EVENTS = %w[RESUME MIGRATION].freeze
    # The commands command() sends; negotiation sends its own two.
    COMMANDS = %w[migrate-incoming stop migrate migrate_cancel
                  query-status cont].freeze

    # One message the client delivers: kind is :resume or :migration for
    # an event of EVENTS, or a command of COMMANDS for its reply; status
    # is a MIGRATION's or a query-status reply's status;
    # error is true for an error reply, whose class is error_class when
    # it is 1 to 32 ASCII letters and "unknown" otherwise.
    Message = Struct.new(:kind, :status, :error, :error_class,
                         keyword_init: true)

    class Client
      # Keep io, a socket the loop watches; nothing is read or sent until
      # each_ready runs.
      def initialize(io); end

      # The greeting has come and both negotiation commands have
      # succeeded.
      def negotiated?; end

      # No command is outstanding.
      def quiet?; end

      # Send name, one of COMMANDS, with arguments and the next id; it is
      # outstanding until its reply arrives. Requires negotiated?.
      def command(name, arguments = {}); end

      # Read what io holds without blocking and yield each whole message
      # in order: events of EVENTS and the replies to command(), each
      # matched to its outstanding command by its id. The greeting and
      # the negotiation's replies are consumed here, each answered by the
      # next negotiation command; other events are checked and dropped.
      # Raises Error on a message that breaks a limit, a reply that
      # matches no command or whose shape is not its command's, an error
      # reply during negotiation, and the end of io.
      def each_ready; end
    end
  end
end
```

The pair module holds the paired file, the attempt and the joining:

```ruby
# pair.rb: the paired snapshot's file, the attempt and the joining.
module Cm2fe
  module Pair
    class Error < StandardError
    end

    HEADER_BYTES = 256
    PART_MAX = 1 << 40
    PARTS = %i[machine vmstate disk].freeze

    # A part's length and SHA-256.
    Part = Struct.new(:bytes, :sha256, keyword_init: true)

    # The header's fields, as read and checked.
    Header = Struct.new(:identity, :base_image, :clock_base_s, :time_ns,
                        :exchange_bytes, :parts, keyword_init: true)

    # Read the header of the file at path: refuse another magic or
    # version with a message that says what the file is, then check the
    # tag under key in constant time, then every field's rule and the
    # file's length. Raises Error naming the file, the field and the rule.
    def self.read_header(path, key); end

    class Attempt
      STATES = %i[stopping migrating undecided decided].freeze
      # :silent is ended or the end of the control channel.
      MESSAGES = %i[stop_ok stop_error resume silent checked_still
                    checked_moved migration_completed migration_failed
                    migration_other migrate_ok migrate_error
                    migrate_cancel_reply query_status_postmigrate
                    query_status_finish_migrate query_status_other
                    query_status_error cont_ok cont_error].freeze

      # The member of MESSAGES for item: a Control::Report that the
      # report reader passes to an attempt (checked or ended),
      # :channel_end for the end of the control channel, or a
      # Qmp::Message. Raises Error for anything else.
      def self.classify(item); end

      # TABLE[message][state] names the method that acts on message in
      # state. :impossible marks a pair that cannot occur: a reply to a
      # command the attempt has not sent in that state, which the QMP
      # client never delivers, or a checked report with no check
      # outstanding, which the report reader refuses.
      TABLE = {}.freeze

      # Begun at a paused report: saved, its digest and its time, or the
      # reason the machine half was not written. The attempt is in
      # Stopping and has sent nothing.
      def initialize(saved:, digest:, time_ns:, reason:); end

      # The attempt's first act: returns the stop command to send, the
      # only command outstanding until its reply (section 6.3).
      def start; end

      # Act on one member of MESSAGES; returns the QMP commands and
      # control requests to send, the outcome once decided, and whether
      # the attempt has ended or the run must end.
      def deliver(message); end

      # The run ends for a reason outside the table: send nothing more,
      # and decide to discard, naming reason, unless decided.
      def abandon(reason); end
    end

    class Joining
      # Begun once QMP is negotiated, in a restore.
      def initialize; end

      # Act on a Qmp::Message, a Control::Report (ended) or :channel_end;
      # returns what to send, and whether the joining has ended or the run
      # must end. An error reply, a migration that fails and an ended
      # before cont's reply each end the run.
      def deliver(item); end
    end
  end
end
```

`TABLE` is data: one row per message and one action per state. When
`pair.rb` loads, it checks that `TABLE`'s keys are exactly `MESSAGES`
and that every row's keys are exactly `STATES`, and raises otherwise, so
a missing cell fails every launch and every test at load, never in an
attempt. `classify` is a `case` that returns only members of `MESSAGES`,
and its test walks every report word of `Control::REPORTS` in each of
its forms, the end of the channel, every event of `Qmp::EVENTS` with
every status QEMU defines and an unknown one, and every command of
`Qmp::COMMANDS` with a success and an error reply, and checks that each
maps to a member or raises for an item an attempt cannot receive, such
as the reply to `migrate-incoming`. The two checks stand where
`-Wswitch-enum` would stand in C, over the closed lists the table and
the classifier read (SN13).

### 7.3 Commands

- **`cm2-launcher run -O FILE`** and **`cm2-launcher restore -O FILE`**:
  take one paired snapshot into FILE, which must not exist and whose
  directory must exist, on SIGUSR1 (section 6.3); refused with `-C` or `-N`.
  `cm2-launcher run -O` loads the key at launch with create, and
  `cm2-launcher restore` loads it without, so
  a key that fails its checks fails before anything starts
  (`design-frontend.md` §7.1). The launcher passes `cm2-emu serve -O
  RUN/machine.snapshot`.
- **`cm2-launcher restore`** `[-FNRil] [-M resource=limit] [-O snapshot]
  [-P port] [-S sessiondir] -c config [-g imagedir] [-n fastpath] [-o
  recording] [-q qemudir] [-w rundir] [-x exchange] snapshot`: section
  6.4; exit statuses as `cm2-launcher run`'s; `-c` names the launcher
  configuration (`design-frontend.md` §5.7). The launcher passes `cm2-emu
  serve -r RUN/restore.snapshot` with the configuration's machine settings as
  `-s` flags, which the machine checks against those its half carries.
- **`cm2-launcher replay`** `[-Rv] [-P port] [-c config] recording
  [snapshot]`: section 6.7; a paired snapshot operand is checked against
  damage, not by its tag, and a copy of its machine half passed to
  `cm2-emu replay`, and any other operand is passed on as it is.
- **`cm2-emu serve -O file`** writes a machine snapshot of the
  full-system route at a `pause` request; **`cm2-emu serve -r file`**
  restores one, with the configuration it carries, and goes on from the
  restored stream at QEMU's resuming HELLO; **`cm2-emu replay
  [-c config | -s key=value ...] recording [snapshot]`** builds the
  machine from the configuration its recording carries and replays from
  a machine snapshot of the route the recording's header names; settings
  given to either must name the configuration carried
  (`design-frontend.md` §7.1).

Flags keep their meanings across the commands (`design-frontend.md`
§7.1); `-O` names an output file, as `-o` does.

### 7.4 Where the pieces live

| Path | What |
|---|---|
| `src/snap/frame.c`, `snap.h` | the container: header, sections, blocks, digests, the framing line |
| `src/core/machine.c`, `machine.schema` | the root table, the identity and machine rows, `machine_snapshot_*()`, `cm2_machine_save()`, `cm2_machine_restore()` |
| `src/core/config.c` | `cm2_config_format()`, `cm2_config_hash()` |
| `src/frontend/funnel.c`, `funnel.schema` | the funnel row |
| `src/array/snapshot.c` | the array row |
| `src/felink/session.c` | the `pause` and `check` requests, and `-r` with its resuming HELLO |
| `tools/cm2-emu/` | `serve -O`, `serve -r`, `replay`'s snapshot operand |
| `tools/frontend/lib/cm2fe/key.rb` | the per-user key and its tags |
| `tools/frontend/lib/cm2fe/qmp.rb` | the QMP client |
| `tools/frontend/lib/cm2fe/pair.rb` | the paired file, the attempt of section 6.3 and the joining of section 6.5 |
| `tools/frontend/cm2-launcher` | `cm2-launcher run -O`, `cm2-launcher restore`, `cm2-launcher replay`'s operand |
| `tests/test_snap.c`, `tests/test_snapshot.c`, `tests/test_array_snapshot.c`, `tests/test_snapshot_continue.c`, `tests/support/machine_scripts.c`, `tests/support/machine_pairs.c`, `tests/fuzz/fuzz_snapshot.c` | the machine's tests (section 11) |
| `tests/test_coldboot_replay.c` | the cold-boot replay's snapshot-continue case, beside the replay's walk, which it drives on the saved and the restored machine and whose decisions read both (section 11.3) |
| `tests/binary-trace.c`, `tests/tools/cm2-emu.sh` | `cm2-emu replay`'s snapshot operand: the traces and snapshots the machine's own code writes, and the command's replays and refusals (section 11.3) |
| `tests/frontend-tools/test-key.rb`, `test-qmp.rb`, `test-pair.rb` | the launcher's tests (section 11) |

### 7.5 Other subsystems

| Subsystem | What this design uses or gives |
|---|---|
| state schema | the generated encode, parse, restore, digest and bound of every schema row; `T_layout()`; the `record` kind; the two schema files |
| array | the canonical walk; `cm2_array_restore()`, `cm2_array_restore_inference()`, `cm2_array_next_cycle()`; the part interface's `layout` and `max_bytes` |
| router and other modeled parts | their schema state inside the array row (`design-router.md` §7.5) |
| sequencer | `seq_save()`, `seq_restore_state()`, `seq_saved_max_bytes()`, `seq_saved_layout()`, `seq_state_digest()` |
| FEBI | `febi_save()`, `febi_restore()` with T, `febi_saved_max_bytes()`, `febi_saved_layout()`, `febi_digest()` |
| cost model | `cm2_timing_save()`, `cm2_timing_restore()`, `cm2_timing_check_at()`, the layout and the digest |
| front end | the funnel's row and functions; the PAUSE and RESUME; the control channel's `pause`, `check`, `paused`, `checked` and `ready`'s time; vme-remote's silence until a restored VM first starts; the launcher's input funnel; descriptor 5 for QMP; the recording header's starting-snapshot field; `cm2-launcher restore` and the clock rule 7 (`design-frontend.md` §§5.3, 5.9, 6.4, 6.5, 6.7, 6.8) |
| front panel | the configuration hash in its channel's header (`design-panel.md` §5.4); the lights as array items (`design-panel.md` §8) |
| platform | nothing added: the machine's files use POSIX calls, and the launcher's durable flush is its host module's (`design-frontend.md` §13) |

## 8. Compatibility and migration

No other snapshot format exists, so nothing migrates.

**One layout per build.** A build reads exactly the machine snapshots
whose layout digest is its own (decision D28). A change to any saved
form, to an enumeration's values, to the budget totals' order, to the
array's canonical fields, to a part's form, to the framing or to an
encoding changes the digest, and a snapshot of another digest is refused
with `CM2_ERR_UNSUPPORTED` and a message that says to take it again. No
converter exists and no build reads two layouts: compatibility across
layouts is not offered, by the project owner's decision (section 16),
before or after a release. `test_snapshot_layout` and the golden
snapshot are re-pinned in the change that alters the layout, and the
test prints the layout text, so the review sees the rule that changed.
A paired snapshot holds a machine snapshot, so the same rule refuses it
when `cm2-emu` reads its machine half; its own header has a version,
1, which a launcher reads only if it is its own.

**What leaves snapshots readable.** An inference added to the registry,
since identifiers are append-only and the layout names the record's kind
but not the registry's size (section 5.4). A change of meaning that no
declaration states also leaves the digest alone; such a change is a bug
of the change, which review catches as it does for the cost model's
parameters (design §11.3).

**Identity is not layout.** Within the build's layout, another
configuration, cost model or EEPROM input is refused by the identity
row, with `CM2_ERR_MISMATCH` or `CM2_ERR_UNSUPPORTED`; a file of another
layout is refused for its layout before the identity row is read. Two
consequences follow for the front end's rate:

- A machine snapshot that names a frozen cost-model version restores in
  every build of its layout, since every build keeps a frozen ordinary
  version (`design-timing.md` §6.11). Its funnel row holds the stream's
  instruction time, and a resuming HELLO must report that time
  (section 6.5, step 4).
- A paired snapshot's header also pins the front end's identity, which
  names the QEMU binary, the firmware, the base image and the machine
  list, whose options name the CPU and the `-icount` shift
  (`design-frontend.md` §7.4). So `cm2-launcher restore` refuses a paired
  snapshot taken on another CPU or at another rate at the identity
  check, naming both identity hashes, before it starts anything
  (section 6.4, step 4).

**The pinned policy across formats** (decision D28). Each format has
its own rule:

- An ordinary cost-model version, one numbered below 1000, is re-pinned
  in place until a kept recording names it, one that a release writes
  or one that a dated research record cites. From then on it is frozen:
  a change that could change its results takes a new cost-model
  version, and every build keeps the frozen one. A research version,
  numbered from 1000 up, is never in cm2's tree, so a cm2 build refuses
  a snapshot that names one as a version it lacks (design §11.3;
  `design-timing.md` §6.11).
- The recording format takes the next format version at every change of
  its layout, and a build reads only its own (`design-frontend.md`
  §8.1).
- Machine snapshots follow their layout digest.
- The paired header follows its own format version, 1.

**Other formats this design touches.**

- *Recordings* name the starting snapshot digest at offset 168 of their
  1,248-byte header, which carries the run's strict switch at offset
  58, the front end's instruction time at offset 60, its budget limits
  at offset 200 and the configuration's canonical text at offset 224,
  in format version 3 (`design-frontend.md` §5.3).
- *The configuration hash* is the SHA-256 of the canonical text (section
  5.7) wherever it is recorded: recordings, test expectations, the
  control channel's `ready` report and the panel's header. A recording
  or a machine snapshot whose stored hash is not the SHA-256 of the
  canonical text it carries is refused by its reader, and is made
  again.
- *The machine's state digest* folds the digest of every row that has
  one, the funnel's and the machine row's included (section 5.3), and
  the tests that pin a state digest pin that fold.
- *The budget's enumeration* lists the totals first (section 7.2). A
  snapshot persists the totals by position, and the machine row's
  `enum cm2_resource` line names the resource at each position (section
  5.5), so reordering the totals changes the layout digest. Nothing else
  persists the enumeration's values: budgets are configured by name.
- *cm2-qemu change 9* adds a migration subsection to the M48T08 clock
  (section 6.5). The identity hash pins the QEMU binary, so a snapshot
  taken with one build of QEMU is never restored into another.

## 9. Failure handling, diagnostics and debuggability

| Failure | Detected by | State left | Cleanup | What the user sees |
|---|---|---|---|---|
| save not at a rest point, or of a stopped machine | `machine_snapshot_ready()` | the machine unchanged; nothing written | none | `CM2_ERR_INVALID` naming the condition or the stop; at a `pause`, `paused unsaved` with it |
| write error, disk full, an `-O` file that exists | the sink, reported by `snap_write_end()`; the file's creation | a partial file, or none | the caller removes a file it created; at a `pause` the session removes the file if it created it and leaves an existing one as it was, and the launcher removes `RUN/machine.snapshot` at the decision and at the run's end | `CM2_ERR_IO` with the error; for an attempt, `paused unsaved` and then "snapshot not taken" with the error |
| malformed machine snapshot | the container's and the owners' checks | no machine | the restore destroys what it built | `CM2_ERR_INVALID` naming the root, the field or the relation; `cm2-emu serve -r` exits before `ready`, and the run ends `launch-failed` with section 6.4's cleanup |
| another layout | the header | nothing built | none | `CM2_ERR_UNSUPPORTED` with both digests and "take the snapshot again" |
| a configuration text that is not 1 to 1,023 bytes followed by zero bytes, does not parse, re-renders to other bytes or does not have the stored hash | the identity row (section 5.4) | nothing built | none | `CM2_ERR_INVALID` naming the rule |
| a given configuration other than the one the snapshot carries, another EEPROM input, cost model or front end | the identity row; the launcher's launch checks | nothing built, or the machine destroyed | as above | both hashes or versions |
| a total above the restoring run's limit | `cm2_budget_check()` | the machine destroyed | as above | `CM2_ERR_BUDGET` with the resource, the use and the limit |
| a file that is not a paired snapshot of version 1, a tag mismatch, a missing or unsafe key, a paired header that breaks a rule | the launcher's magic, version, tag, key and header checks; `cm2-launcher replay` checks neither the tag nor the key (section 6.7) | nothing created | none | what the file is, that the snapshot was not taken by this user or was changed, the key's path and rule, or the field and its rule; from `cm2-launcher replay`, that the tag was not checked |
| part hash mismatch, a file longer or shorter than its parts, image header rule | the launcher's copy | copies in the restoring run's directories | section 6.4's cleanup: the session directory and the copies removed | the part and both hashes, or the rule; `launch-failed` |
| `cm2-emu` refuses the machine half, or reports another time than the header's T | the end of the control channel before `ready`; `ready`'s time | the machine gone or ended; QEMU not started | section 6.4's cleanup | `launch-failed`, and the machine's message from `machine.err` or both times |
| QEMU fails to load its half | MIGRATION `failed`, an error reply to `migrate-incoming`, or QEMU's exit, seen as the channels' end | QEMU gone, or ended by the launcher | the run ends as on the first signal; section 6.4's cleanup | `launch-failed`, with QMP's error class or QEMU's message in `qemu.err` |
| QEMU's resuming HELLO refused, a migrated state without a pending PAUSE, or `fe_begin_restored()` failing | `ended not-begun`, which the machine reports before it sends the refusing HELLO_REPLY or closes felink | the machine ending; QEMU's VM started, with felink closed | SIGTERM to QEMU; section 6.4's cleanup | `launch-failed` and the machine's text |
| an error reply during negotiation or the joining | the QMP client; the joining | the run ends as on the first signal | as at any run end; during the joining, section 6.4's cleanup | the command and QMP's error class |
| attempt discarded | the attempt table | the run goes on | `RUN/vmstate`, `RUN/machine.snapshot` and the staging directory removed at the decision | "snapshot not taken" with the reason (section 6.3) |
| a flush of the target's directory, or a removal of the staged name or the staging directory, fails after the link | the call's error | the snapshot published under FILE and the run marked as having taken it; the name possibly not yet durable, or the staging directory left beside FILE | the user removes a `.cm2-snapshot.` directory that is left | "snapshot written to FILE", then a warning naming the step, the path and the error (section 6.3) |
| the machine ends the run or exits during an attempt | `ended`, or the end of the control channel | the attempt discards, resumes QEMU's VM once any migration is over and ends at its `cont`; the run goes on without the machine | the attempt's files removed at the decision and at the run's end | "snapshot not taken: the machine has ended the run", with the launcher's notice that the guest should be halted (`design-frontend.md` §6.8) |
| `stop`, `cont` or `query-status` refused, or `finish-migrate` after a migration that failed | the error reply; the reply's status | QEMU stopped, or in the state the refusal left | the run ends as on the first signal; the attempt's files are removed once both children have been reaped | the run's end, naming QMP's error class or the cause |
| malformed QMP message, a reply that matches no command, or the end of the QMP channel | the launcher's QMP reader | the run ends as on the first signal | as at any run end | the reader's diagnostic: the limit or the shape broken |
| the launcher killed during an attempt | none | the staging directory beside FILE; a VM that the PAUSE or the attempt stopped stays stopped; QEMU and the machine run on (`design-frontend.md` §6.8) | the user's: `cont` or `quit` in QEMU's monitor, and removing the `.cm2-snapshot.` directory | nothing from the launcher |
| internal error in the machine, such as a container call out of order | `cm2_fatal()` | the process ends | the launcher sees the machine end without a report (`design-frontend.md` §9.1) | the function and the broken rule |

Messages name paths the user gave, hashes, field names and limits, never
the contents of a snapshot or a key. A refused restore leaves no
machine; a refusal before the restore makes its directories leaves
nothing, and a later failure leaves only the run directory, with
`machine.err` and the result file (SN3). `test_snapshot_layout` prints
the build's layout text, which is how a maintainer sees why two builds'
digests differ; `cm2-emu replay -v` prints the starting snapshot's
digest; and the digests of the root table's rows (section 5.3) compare a
restored machine with the saved one root by root.

## 10. Security

**Trust boundaries and inputs.**

| Input | From | Checked by |
|---|---|---|
| a machine snapshot, alone or as a paired snapshot's machine half | any file the user names | `cm2-emu`: the container's bounds (section 5.8), each owner's element checks and relations, the configuration text read back by the configuration parser and checked against its hash (section 5.4), the cross-owner checks against T, and the checked accessors through which restored state enters (SN2; design §2.4) |
| a paired snapshot's header | the same file | the launcher: the magic and the version, read first only to choose the diagnostic; the tag, checked before any other field is believed, except by `cm2-launcher replay`, whose copy of the machine half reaches only `cm2-emu replay` (section 6.7); then each field's rule (section 5.8) |
| a paired snapshot's QEMU half | the same file | nothing but its hashes and the tag: QEMU's loaders are not hardened, so QEMU reads only bytes the key vouches for (SN7) |
| QMP messages | QEMU, which runs guest code | the launcher's QMP reader: its limits, its matching of every reply to a command the launcher sent, and the attempt table, which covers every message it delivers (sections 6.3, 6.8) |
| `cm2-emu`'s reports | the machine, which serves a guest | the launcher's report reader (`design-frontend.md` §5.9) |
| felink frames during an attempt or a join | QEMU | the session's validation (`design-frontend.md` §5.2), unchanged |
| the key file and its directory | the user's state directory | section 6.6's checks at every use |
| paths: FILE, the snapshot operand, `XDG_STATE_HOME`, `HOME` | the user | absolute-path rules for the key; the launcher's input funnel, which opens without blocking and refuses anything but a regular file, for every file read (`design-frontend.md` §10.4); `O_EXCL` or `File::EXCL`, and `link`, for every file created; structured `channels` for paths sent to QEMU |

**Bounds and recursion.** Every length in a machine snapshot is checked
against what remains and against its root's bound before anything is
allocated or read; allocations are one buffer per root at its bound and
one block. No parser recurses on input without a bound: the schema's
generated parsers are straight-line code over a static nesting, the
array runs are a loop, the paired header is a fixed layout, and the QMP
reader's JSON parser refuses a 65th level of containers that holds a
value (`host-measurements.md` §10). The array row's work is bounded by the
configured machine, which the budget admitted when the machine was built.

**One funnel per output.** Every tag comes from the launcher's key
module; every message sent to QEMU is generated by Ruby's JSON encoder;
every path QEMU opens for a migration travels in a structured argument;
every byte of a machine snapshot reaches machine state through an
owner's entry point. The launcher starts `cm2-emu` and QEMU with
`Process.spawn` and an argument vector, never a shell.

**Secrets.** Only the launcher reads the key, at each use; it never
appears in a message, a log, a recording, a report or a file other than
its own, and `cm2-emu` never sees it. Tags are compared in constant
time. The key's file and every file a snapshot creates are mode 0600 in
directories the user owns.

**Leaks through artifacts.** A snapshot holds the guest's memory and disk
and the machine's memories, the control store included. A snapshot of a
run that loaded Thinking Machines microcode contains it, so such
snapshots are historical material and stay out of cm2's tree (design
§2.3), as recordings do. No field cm2 writes holds a host path, and the
vmstate's freedom from one rests on QEMU's format (SN10).

**Residual risks, accepted** (N5):

- Code running as the same user can read the key and forge a snapshot,
  or replace a copied part between its check and its open by QEMU or by
  `cm2-emu`; design §2.4 accepts both.
- The key's checks read the key's directory and the key file
  (section 6.6), not the directories above them. Another user who can
  write to one of those ancestors can rename the checked directory away
  and put one of their own in its place after the check. The key file
  must still be the user's own, mode 0600, so the other user can remove
  the key or swap in another 32-byte file of the user's, but cannot read
  the key or plant a key of their own. On macOS an access control list
  can grant another user rights that the mode bits, which are all the
  checks read, do not show, reading the key included
  (`design-frontend.md` §10.6 states the same of the session
  directories).
- Home directories shared between hosts share the key, so a snapshot
  taken on one verifies on another (section 16).
- The key's bytes stay in the launcher's memory, in Ruby strings it
  cannot reliably erase, until the process exits
  (`design-frontend.md` §10.6).
- A block command typed in QEMU's monitor during an attempt writes the
  disk files without a frame or an event, so it can make a pair that the
  check cannot see (section 6.3, *The exception*). The monitor is the
  user's own tool (SN6). A `loadvm` typed there closes vme-remote's
  connection, which the check sees, and a `stop` typed there during an
  attempt is undone by the attempt's `cont` (section 6.3, *Stale
  messages*).
- A QEMU that stays in `finish-migrate` after `completed` keeps an
  attempt polling until the user interrupts the run (section 6.3).
- `cm2-launcher replay` checks no tag, so it replays a paired snapshot changed
  on purpose as what the changed bytes say. Its machine half passes
  every check of a machine snapshot, QEMU reads nothing of it, and a
  replay changes nothing but its own temporary copy (section 6.7;
  decision 7, section 16).
- A launcher killed during an attempt leaves the staging directory
  beside FILE, named `.cm2-snapshot.` and random characters, and a VM
  that the PAUSE or the attempt stopped, which stays stopped until the
  user types `cont` or `quit` in QEMU's monitor (`design-frontend.md`
  §6.8).

## 11. Verification and testing

### 11.1 Map

| Requirement or invariant | Tests |
|---|---|
| F1, F3, SN4 | the snapshot-continue harnesses (11.3) |
| F2, SN6, SN12, SN13 | the machine's `pause`, `check` and resuming HELLO tests and the launcher's attempt and joining tests (11.4); the scenarios (11.5) |
| F4 | identity refusals (11.2, 11.4) |
| F5, SN9 | `test_snapshot_layout`; the constant lines' golden tests (11.2) |
| F6 | refusal of stopped machines (11.2) |
| F7, SN2, SN3 | refusal tests at every step, under `make check-asan` for the machine; fuzzing and property tests (11.6) |
| F8 | the layout tests (11.2) |
| F9, SN11 | the key and tag tests (11.2) |
| F10 | binary-trace replay (11.3, 11.4) |
| SN1 | the container tests (11.2) |
| SN5 | save-against-no-save and the replay of a run that took a paired snapshot (11.3, 11.4) |
| SN7, SN8, SN10 | the restore refusals (11.4); the publishing tests (11.4); the vmstate path search (11.5) |

### 11.2 Unit tests

In C, for `cm2-emu` and the native API:

- **Container** (`tests/test_snap.c`): each section out of order, missing
  and doubled; an end marker where payload remains to be read, a data
  block of 1,048,577 bytes, a short data block followed by another; a
  payload one byte over its root's bound, refused before the next block
  is read; trailing bytes after section 7; a header of each wrong magic,
  route and digest, and one of another layout whose route is also wrong,
  refused for its layout; `snap_read_free()` after each refusal, which
  leaves nothing for `make check-asan` to report; an out-of-order call
  stops through `cm2_fatal()` (a death test); the digest that
  `snap_write_end()` returns equals the SHA-256 of the file.
- **Layout** (`test_snapshot_layout` in `tests/test_snapshot.c`): the
  pinned digest, with
  the text printed on a difference; the root table's checks of section
  5.3; golden tests of the four constant lines' code: the writer's
  header and blocks of a fixed payload against the bytes the framing line
  states, each encoder against the encoding line, the run writer's
  output for a fixed walk against the runs line, and a test part's
  framed form against the parts line; the routes line, which reads
  `enum fe_route full-system=1 native-api=3` and names exactly the
  routes the save and the restore accept; and the totals line: it reads
  `enum cm2_resource microcycles=0 trace-bytes=1`, and a machine whose
  totals hold distinct values restores each to the resource the line
  names at its position.
- **Golden snapshot** (`tests/test_snapshot.c`): the snapshot digest of
  a fixed machine, a random loop program of a fixed seed run through the
  native API, is pinned, and equal under every fast-path set. The pin is
  a digest, not a file, since the smallest configuration's snapshot is
  about 35 MB; a difference prints the digest the build makes. Its
  restore, like that of a machine of two sequencers in two groups, has
  the saved machine's state digest.
- **Array root** (`tests/test_array_snapshot.c`): round trips over the
  generator's shapes, router and SPRINT, each payload checked against the
  test's own encoding of the runs, a shape whose runs reach
  `ARRAY_SNAP_RUN_MAX` among them; and each refusal of the reader,
  a value's and a run's naming the element.
- **Rows:** a round trip of each schema row, with a refusal per check
  hook and relation: version 0, a funnel time out of order, a credit
  with posting off, a last completion other than the last reply, an
  inference cycle above the array's cycle count, an unknown inference
  identifier, a total above its limit; a halted core whose section
  holds pending error lines that the record leaves out, refused once
  every row has restored, and the same snapshot under the strict
  switch, whose halt sample stops the run, refused by the sequencer
  row; a run with `skip > remaining`,
  with `count > remaining - skip` near 2^64, and with both 0; a part's
  length above its bound; and on a machine of two sequencers, R0 edited
  to join two whose output FIFOs hold different counts, and a pending
  output word given to one of two joined sequencers, each refused by the
  FEBI row's route check with no machine left.
- **Identity:** a restore with no configuration given builds the
  machine from the text the snapshot carries, and has the saved state
  digest; one given an equal configuration, from a file or from
  settings, succeeds, and one given another is refused with
  `CM2_ERR_MISMATCH` naming both hashes; a carried text that fills all
  1,024 bytes, that has a nonzero byte after its first zero byte, that
  does not parse, that re-renders to other bytes (a comment, two lines
  swapped, a trailing blank) or whose hash differs from `config_sha256`
  is refused with `CM2_ERR_INVALID` before a machine is built, under
  `make check-asan`. `machine_restore_begin()` returns the carried
  configuration with no machine built and the reader at the second
  section, read through a pipe so that no step can seek;
  `machine_restore_finish()` then gives the state digest that
  `machine_snapshot_read()` gives; `machine_restore_abandon()` after the
  first step leaves nothing for `make check-asan` to report; and an
  EEPROM input other than the identity's is refused by the second step
  with `CM2_ERR_MISMATCH`, with nothing built.
- **Save refusals:** a stopped machine, refused before anything is
  written and before `seq_save()` runs; a funnel that has not begun or
  has ended; a native API snapshot of a full-system stream and a
  full-system snapshot of a native API stream; a save and a restore of
  the user-mode route, refused with `CM2_ERR_UNSUPPORTED`; and the guard
  of the `may_stop` bound (section 6.1, step 3): a bundle that stops
  when drained, a LOADA of the reserved flag 4, planted in the queue
  below the sequencer through `machine_array()`, which no producer
  issues, makes the save fail with `CM2_ERR_INTERNAL`, writing nothing.
- **Routes:** a funnel restored from each route that has snapshots has
  that route, which `fe_begin_restored()` writes into a recording's
  header; a header whose route is not the caller's is refused, naming
  both.
- **Begin:** `fe_begin_restored()` whose recording header cannot be
  written fails with `CM2_ERR_IO` and leaves the stream not begun.
- **Configuration text:** comments, blank lines, spacing and key order
  leave the hash unchanged; the same settings given as `-s` flags, in
  any order, give the same text and hash (`design-frontend.md`
  invariant I15); a parsed configuration parses back from its text to
  itself; every key appears once; the longest text of any valid
  configuration fits in 1,023 bytes.
- **Hashes:** the incremental SHA-256 equals `cm2_sha256()` over random
  splits, with fast paths on and off.
- **Budget:** releasing a total stops through `cm2_fatal()`;
  `cm2_budget_fini()` stops on a level left charged (death tests).

In Ruby, for the launcher, in `tests/frontend-tools/`:

- **Tags:** the labelled tags that `Cm2fe::Key.tag` makes under key
  bytes 0x00 to 0x1f for message `abc` equal these vectors, which
  OpenSSL's `openssl mac` command computed and Ruby's extension
  reproduces (`host-measurements.md` §10). The test file itself checks the
  primitive the key module uses: RFC 4231's test cases 1 to 7, and the
  plain HMAC of `abc` below, through `OpenSSL::HMAC` called in the test:

| Label | Tag |
|---|---|
| `cm2 snapshot` | `732cf3e67cecd3ac7019728ad1d1cb04ffaa661a5011c127915f1573951c7c86` |
| `cm2 image manifest` | `d61a3f42d70abd10f75438f26c74e64a9fcb86d1bdc1bc55432b256f4fc83ed2` |
| none (plain HMAC of `abc`) | `f0133729c4163dede81e21cd47839256da58171238c8a0d874397c73b14e1e47` |

- **Cross-use:** a manifest tag never verifies as a snapshot tag and the
  reverse; every use has a label, no label holds a NUL and no two are
  equal; no file of the launcher's library but the key module names
  `OpenSSL::HMAC` (SN11).
- **Key:** creation in an empty state directory; two processes creating
  at once end with one key both load; stale temporaries removed, fresh
  ones kept; refusals of a symbolic link, mode 0640, another owner, 31
  and 33 bytes, a group-writable directory; a FIFO with no writer and a
  directory in the key's place, each refused at once as not a regular
  file; a relative `XDG_STATE_HOME` ignored; an unset `HOME` refused; no
  form of `cm2-launcher restore` creates the key, and an attempt's load never
  does; once the link has succeeded, a failing removal of the temporary
  warns and the key loads.
- **Paired header:** a round trip; a machine snapshot refused as one, a
  file of other bytes as not a paired snapshot and version 2 as another
  version, each before the tag is computed; a header whose tag does not
  verify refused before any other field is read; then each field's rule
  refused on its own: a nonzero reserved byte, B at 2^31, T at 2^63, an
  exchange disk's size above 2^40, each part's length one below its
  minimum (96, 0 and 103 bytes) and one above 2^40, and lengths whose sum
  is not the file's size less 256. `cm2-launcher replay` accepts a header
  whose tag does not verify, or that no key could verify, prints that the tag
  was not checked and still refuses each field's rule; it loads no key,
  and runs with none present.

### 11.3 Snapshot-continue harnesses

The machine-level harness (`tests/test_snapshot_continue.c`) runs a
script through the native API, saves at rest points the test draws at
random, restores each snapshot into a fresh machine, which must at once
save to the bytes the save wrote, showing that every saved field starts
as the saved run had it, continues it with the rest of the script and
compares, after every step, the reply, the
time, the stop record, the inference record and the microcycles drawn
with the run that was saved, bit for bit; at the end the two save to
equal snapshots, or, if the run stopped, agree in what a snapshot saves
(`machine_saved_differs()`, section 5.3). A third machine runs the
script without a save and agrees with the saved one as the engine pairs
require, the state digest included.
The harness runs with the fast paths toggled (design §12.1). Cases:

- **a booted machine** (`tests/test_snapshot_continue.c`): CMOST 6.1.1's
  image booted, the basic cold-boot set-up of
  `tests/support/paris_machine.h` and a short Paris program issued
  through the snapshot pair, saved inside a macroinstruction and in the
  dispatch wait after it, with the image and its symbol file read from
  `CM2_RUNTIME_DIR` and the case skipped, with a message, without it;
- **a cold-boot replay** (`test_replay_continue` in
  `tests/test_coldboot_replay.c`): the replay of cold boot's
  macroinstruction table, read from `CM2_COLDBOOT_FIXTURE_DIR` with the
  image from `CM2_RUNTIME_DIR` and skipped, with a message, without
  them, saved inside the routine of a use drawn from the table's first
  half and in a dispatch wait drawn from its second, each restored
  machine saving at once to the snapshot's bytes, then taking every
  later call of the walk beside the saved one, answering it alike and
  agreeing after it, the last saving to the same snapshot at the end,
  and the saved replay ending as the one never saved. Every read of
  machine state that steers the walk, a sequencer register or the
  control store's identity, is made on both machines and must agree,
  which shows that the walk's decisions are the restored machine's as
  well as the saved one's; the white-box case
  `test_replay_restored_reads` halts the restored core alone and
  requires the next wait check to find the difference. The case lives
  with the replay because the replay's walk, which decides every call from the machine's answers, is that
  file's: a copy would be a second host side of cold boot. It runs only
  under the fast-path sets that run the gang's replay (`runs_gang()`),
  for cost: under the others the replay takes minutes a set, and the
  case runs it once more; the replay of every set, unsaved, is
  compared with the default set's by `test_replay_lenient`;
- **save against no save:** the same script with a save at a rest point
  and without one gives equal replies and digests (SN5);
- **budget stops:** a microcycle limit and a trace allowance that run
  out after the restore point stop the restored run at the same slot and
  the same record as the uninterrupted one; a limit below the snapshot's
  total refuses the restore with `CM2_ERR_BUDGET`;
- **a pending EEPROM write** accepted before the save and committed after
  it, at the same time in both runs;
- **a posting stream:** restored with `fe-posting` off, it keeps posting,
  and its binary trace replays with every posted write sent
  synchronously in its stand-in (section 6.2; `design-frontend.md`
  §5.3);
- **a full-system stream:** the posting stream's case on the
  full-system route, with a nonzero quantum and bus timeout, every
  yield one quantum after the last reply and pushes into a full input
  FIFO meeting the timeout; saved and restored as a full-system
  snapshot, it is compared after every step as above, and its binary
  trace replays from the snapshot;
- **binary traces:** a recording started before `fe_begin_restored()`
  names the snapshot and replays from it with no configuration given,
  through `fe_replay()` in the posting and full-system cases above and
  through `cm2-emu replay` in `tests/tools/cm2-emu.sh`, which takes its
  traces from `tests/binary-trace`, a program that writes a native and
  a full-system pair with the snapshot pairs' own code, a recording from
  power-up with a snapshot of the same configuration, and a snapshot of
  another configuration. `cm2-emu replay` replays each trace from its
  snapshot, the native one also with its configuration given and with
  the fast paths off, and refuses, each by the check named: no snapshot
  operand, and an operand for a recording from power-up, by its operand
  check before anything is opened; a user-mode recording whose header
  names a snapshot, by the same check, whether or not an operand is
  given; a given configuration other than the recording's, by the
  settings check before the snapshot is opened; a snapshot of another
  route, by the restore's header; a snapshot of another configuration,
  by the restore's first step, naming both hashes, before anything is
  built; a snapshot of the recording's configuration but another
  digest, by `fe_replay()`'s starting-point check, ahead of its machine
  checks, unless the restore refuses it first for what it cannot
  build: another initial EEPROM, or totals above the recording's
  limits; and an operand that is a directory, missing, or not a machine
  snapshot, by the open and the restore's magic. In `fe_replay()`'s own
  tests (`tests/test_frontend_replay.c`) a restore of another snapshot
  whose machine also has another strict switch is refused for the
  snapshot, and a header whose stream differs from the restored one,
  for the field.

### 11.4 The pairing and the joining without QEMU

**The machine's side,** in C. The synthetic QEMU side and the synthetic
control program of the session's tests (`design-frontend.md` §11.2) hold
the other ends of felink and the control channel and follow a script, so
the machine's part of taking and joining runs in `make check`:

- `pause` reaches the next yield that carries PAUSABLE: the `-O` file
  holds a full-system snapshot whose digest and time are the `paused`
  report's, and the report is in the control channel before the reply
  that carries PAUSE is sent; at such a yield that also reaches a
  multiple of the `-U` interval, the yield's `time` comes before
  `paused` and no report comes between `paused` and that reply; a yield
  without PAUSABLE in between gets no PAUSE;
- a write failure of the machine half, made by a file-size limit
  (`RLIMIT_FSIZE`, with SIGXFSZ ignored) in the test's child process,
  and an `-O` file that exists each give `paused unsaved`, and the reply
  still carries PAUSE;
- `check` gives `checked still` with felink empty, `checked moved` with
  one byte of a frame in the socket, unread, `checked moved` once a
  frame has been served since the PAUSE reply, and `checked moved` with
  felink at end of file, as a `loadvm` in QEMU leaves it;
- after `ended`, a `pause` and a `check` are dropped, and an
  outstanding `check` gets no answer; `ended` is in the channel before
  the reply to any later frame;
- joining with `-r`: `ready` names the restored time; a HELLO without
  RESUME, with a `start_ns` other than that time, with another quantum
  or with another instruction time, 0 against a saved 64 among them, is
  refused, naming field 5, 56, 48 or 20, after `ended not-begun`, and
  nothing is recorded; a HELLO with RESUME and that time begins the
  stream, the first recorded frame is the first after it (SN12), and
  the recording's header holds the saved instruction time; a
  `fe_begin_restored()` that fails gives `ended not-begun` with its
  error and closes felink; `end` before HELLO gives `ended not-begun`;
- a restored run that ends without EXIT records
  `febi-disconnected-image` as the uninterrupted run does, and its
  recording's header names the full-system route (section 5.4);
- the recording of a run that took a snapshot replays, pause flags
  included, on a machine that takes none (SN5).

**The launcher's side,** in Ruby. A fake `cm2-emu` and a fake QEMU
with a QMP end (`design-frontend.md` §11.2) follow a script of reports,
events and replies, and can hold back any report or message, so each
arrives in either order with the others:

- one test per cell of the attempt table that can occur, each checking
  the commands the launcher sends, that `stop` is the attempt's first
  and `cont` its last, and that the attempt ends only at the success of
  that `cont` (SN13);
- `classify` maps every report word of `Control::REPORTS` the reader
  passes on, the channel's end, every event of `Qmp::EVENTS` with every
  status QEMU defines and an unknown one, and every command's success
  and error reply, to a member of `MESSAGES`, and raises for the rest
  (section 7.2);
- the drain rule: a RESUME delivered at the same time as `paused` finds
  the attempt begun, whichever channel the loop reads first, and so does
  one delivered behind more than 2,048 bytes of earlier reports, which
  the loop reads until a read would block;
- STOP events before and after the reply to the attempt's `stop`, and
  between attempts: dropped by the client, the attempt unchanged;
- `ended`, and the end of the control channel, in each state, Stopping
  included: the attempt discards, naming the machine's end, sends no
  `migrate` if it has not, resumes the VM and ends at the success of its
  `cont`; with a `check` outstanding it sends `query-status` instead of
  waiting for `checked`;
- the run's end during an attempt: after a first SIGINT, a `checked`
  that the fake machine writes before it reads `end` is dropped, the
  abandoned attempt sends nothing, and the fake machine is not killed; a
  `pause` outstanding at the SIGINT and answered by `paused` begins no
  attempt, and `RUN/machine.snapshot` is gone once both children are
  reaped;
- `failed` followed by a `query-status` reply of `finish-migrate`: the
  run ends, naming the cause; an error reply to `stop`, to
  `query-status` or to `cont`: the run ends as on the first signal;
- a run state of `paused` or `running` at the decision, with no RESUME
  read: the attempt discards;
- both arrival orders of a terminal MIGRATION status and the reply to
  `migrate`, with a success and with an error reply, and of `cancelled`
  and the reply to `migrate_cancel`: each order resumes the VM and
  reaches the same outcome;
- a RESET event, outside the two the client delivers, during an attempt
  and between attempts: dropped, the attempt unchanged;
- `paused unsaved`: the attempt goes through to `cont` and publishes
  nothing;
- `completed` answered by `finish-migrate` three times, then
  `postmigrate`: the launcher polls, then sends `cont`;
- the idle rule: SIGUSR1 during negotiation sends no `pause` until both
  replies have arrived, and SIGUSR1 at each step of a restore's joining
  none until the joining's `cont` has succeeded; a SIGINT while the fake
  QEMU withholds its greeting ends the run;
- a stale RESUME delivered after `paused`: the attempt is discarded,
  resumes the VM and ends at its `cont`;
- a RESUME or a `checked moved` before the first `query-status` reply
  after the parts were written discards; a RESUME after it does not;
- a machine half whose hash is not the `paused` report's digest
  discards, naming both;
- the copy and the loop: a `time` that the fake machine writes just
  before `paused`, as the machine writes the PAUSE yield's own, raises H
  before the attempt begins, and the attempt publishes; a `time` report
  that the fake machine writes once the copy of a part of several pieces
  has begun stops the copy at the next piece, and the session file holds
  that report's H while the fake QEMU withholds the `query-status`
  reply; the attempt sends no `check` and discards, naming the stopped
  copy; an `ended` written during the copy does the same, the outcome
  naming the stopped copy, its first cause; a SIGINT stops the copy at
  the next piece too, and the outcome names the signal before the run
  ends; with the test's stand-in for the host module's flush counting
  its calls, a copy of several parts flushes the staged file exactly
  once, after its last byte and before the link;
- a target that appears during the attempt: no file replaced, nothing
  left (SN8); once the target is removed, the next SIGUSR1 takes the
  snapshot, since only a published snapshot marks the run;
- failures after the link: with the test's stand-ins for the host
  module's directory flush and for the staging directory's removal
  raising, FILE holds the whole snapshot, the outcome reports it
  written, one warning names each failure, and a later SIGUSR1 prints
  that the run has taken its snapshot;
- SIGUSR1 during an attempt, after the snapshot, after `ended`, and
  without `-O`;
- `cm2-launcher restore -O` followed by SIGUSR1 publishes on the first
  attempt, since the restore's input is `RUN/restore.snapshot`;
- the run's end: a `migrate` that the fake QEMU runs after a SIGINT
  leaves no `RUN/vmstate` once both children are reaped, and a second
  signal after the fake machine wrote `RUN/machine.snapshot` but before
  the launcher read `paused` leaves none either;
- restore refusals: a changed tag, a changed byte in each part, another
  user's key, a missing key, a file one byte longer than its parts,
  another identity hash, a missing or extra `-g` or `-x`, machine
  settings in the launcher configuration that name another
  configuration than the machine half carries, a `ready` whose time is
  not the header's T (SN7); a failure at each step from
  the directories on leaves only the run directory, with `machine.err`
  and the result file (SN3);
- joining: `cont` is sent only after MIGRATION `completed`;
  `RUN/restore.snapshot` is removed at `ready` and `RUN/vmstate` at
  `completed`; an error reply to the negotiation, to `migrate-incoming`
  or to the joining's `cont`, a MIGRATION `failed`, and an `ended
  not-begun` that the fake machine writes before the fake QEMU's `cont`
  reply each end the run with section 6.4's cleanup.

### 11.5 Scenarios with QEMU

With the patched QEMU (`design-frontend.md` §11.4): take a paired
snapshot of a booted guest at a shell prompt, restore it as a batch run
and as a session, and run the same console script on the restored run
and on the uninterrupted one; their recordings after the snapshot's
delivery point are equal (`design-frontend.md` §11.6). The vmstate and
the disk part hold neither the run directory's nor the home directory's
path (SN10). A `cont` typed in QEMU's monitor during the attempt's
migration, and one typed while the launcher copies the parts, each make
the attempt discard and resume the VM, so the scenario checks the
barrier and the run-state check on QEMU itself. A `loadvm` of a snapshot
saved earlier in the run, typed while the attempt's migration runs,
slowed from the monitor, fails with "duplicate yank instance" after its
reset has closed vme-remote's connection, and the attempt discards the
pair (section 6.3, *The exception*). The cm2-qemu test `rtc-migrate`
writes the clock in the guest, migrates to a file and back, and reads
the same time (`design-frontend.md` §11.5).

### 11.6 Fuzzing, properties and sanitizers

- `fuzz_snapshot` restores from inputs made by edit lists applied to
  seed snapshots of both routes, small configurations: edits of the
  header, the section ids and block lengths and every row's payload,
  the identity's configuration text included, so every decoder and the
  configuration parser see inputs a byte away from valid ones. A seed is
  tens of megabytes, past what a fuzzer mutates, so the target makes its
  two seeds itself, once, and an input is a header byte choosing the
  seed and the route and a list of edits, each addressing a region of
  the seed: the header, a section's first or last block, any byte, any
  block length, or the bytes around one. The seed machine has a span of
  memory check bits cleared, so that a run header and a multi-byte
  value of the array's section cross block boundaries, which the target
  confirms on each seed; the seed corpus holds one input per check the
  edits reach, edits on both sides of each crossing among them.
  An unedited seed must restore and save to its own digest again.
- The attempt has a Ruby property test: random sequences of reports,
  events and replies, `ended` and the channel's end among them,
  interleaved in every order the channels allow, never send a command
  before `stop` or after `cont`, never end an attempt but at the success
  of its `cont` or through `abandon`, never reach a cell marked with a
  dash, and never publish after a RESUME, `checked moved` or `ended`
  that came before the decision. The sequences come from a model of QEMU
  whose PAUSE stops the VM at any point while it is pending, before or
  after the attempt's `stop`, whose every start ends the PAUSE, and
  whose machine can fall silent at any point; the model's VM must be
  running whenever an attempt ends at its `cont`.
- The paired header's reader and the QMP reader have Ruby property tests
  over random inputs and valid ones with bytes flipped, cut or appended:
  each refuses with a diagnostic, never an exception.
- The configuration text's round trip is a property test over random
  configurations, each given as a file and as `-s` settings
  (`design-frontend.md` §11.6).
- The C tests above run under `make check-asan`, with allocations that
  may return NULL, and `make check-ubsan`. Nothing here shares memory
  between threads; the key's creation race is between processes.

## 12. Performance

**Cost model.** A save or a restore is dominated by the array row's walk
over the memory's elements, two per chip and row: W = 2 × chips × rows
visits. Each visit is an indirect call and a table-driven read, *estimated*
at 5 to 20 ns on the primary host, between the measured scalar array
loop's 1 ns per processor and bundle and the 20 ns decode of a microword
(`host-measurements.md` §§1, 4). A restore adds, for each element that
differs from the fresh machine, a `cm2_array_restore()` call, *estimated*
at 30 to 100 ns from its checks and its drain. Hashing costs 0.43 ms per
MiB with the host's SHA-2 instructions (*measured*,
`host-measurements.md` §4), and the file's bytes are written once.
Everything else is a few MiB at most. The largest schema payload is the
sequencer's, each core's raw control store, scratch RAM and FIFOs, about
1.1 MiB per core and 4.5 MiB for four cores, and the largest part form
is the router's, 400 KiB at 4,096 chips (both *estimated*, from
`design-sequencer.md` §12 and `design-router.md` §5.3), except on a
machine with a framebuffer, whose I/O part's form, about 8.5 MB of
video and scratch memory, is the largest of all (*derived* in
`design-framebuffer.md` §5.7).

**Sizes,** from section 5.4's rule (*derived*): a fresh machine's array
row holds one byte per chip and row, the check bits of the zero words,
and a machine whose every memory word is written holds three.

| Configuration | Chips × rows | Fresh | Every word written |
|---|---|---|---|
| 8,192 processors × 64 Kbit | 512 × 65,536 | 32 MiB | 96 MiB |
| 65,536 × 64 Kbit | 4,096 × 65,536 | 256 MiB | 768 MiB |
| 65,536 × 1 Mbit | 4,096 × 1,048,576 | 4 GiB | 12 GiB |

**Expected times** (*estimated* from the cost model), for the smallest
configuration, the one the boot tests use: W = 67 M visits, so a save
takes 0.34 to 1.3 s and a fresh restore about as long. A restore of a
machine whose every word is written adds a restore call for almost every
element, 2.0 to 6.7 s, so it takes 2.3 to 8.0 s with the walk. All
three scale with W: a 65,536 × 64 Kbit machine takes eight times as
long, and a 65,536 × 1 Mbit machine 128 times. A paired snapshot adds one
pass of the launcher over the parts, copying and hashing: for a machine
half of 32 to 96 MiB, the vmstate of a guest of 64 MiB of memory
(`design-frontend.md` §5.7) and an overlay of a few hundred MiB, under a
second at Ruby's measured SHA-256 rate, about 2,800 MiB/s
(`host-measurements.md` §10), and the disk's copy rate (*estimated*).
Its one durable flush, at the end, takes 6 to 10 ms on the primary
host's disk after a 2.8 GiB copy, and its look at the control channel
about 1 µs a piece (*measured*, `host-measurements.md` §11).

**Budgets** for the smallest configuration on the primary host: a save
within 1.5 s; a fresh restore within 1.5 s; a restore of a fully written
machine within 8 s. While the machine writes its half, QEMU waits for the
PAUSE reply holding the BQL, so the console and the monitor wait for the
save, which `design-frontend.md` §12.3 exempts from its 100 ms budget as
a wait the user asked for. A paired snapshot then leaves QEMU's VM
stopped for the rest of the attempt, which the migration's time and the
launcher's pass bound. QEMU's virtual clock does not move while the VM
is stopped or the CPU waits for a reply, so the guest sees the stop only
as SN5 describes: its clock can move on before the stop, at most to the
next yield's time.

**The benchmark.** `cm2-bench` gains `snapshot-save`, `snapshot-restore`
and `snapshot-restore-written`: a fresh machine and one whose every
memory word holds a pattern, at the smallest configuration and at
65,536 × 64 Kbit, saved to and restored from a file in `$TMPDIR`. Host
Apple M4 Max, clang with the build's `-O2`, the default fast paths; the
first measurement is the baseline the next change compares with
(design §13). If the budgets fail, the remedy is a fast path for the
memory fields that encodes whole rows from the engine's packed words,
defined as equal to the walk, with its off switch and a differential
test, as design §12.1 asks of every fast path.

## 13. Portability

`cm2-emu`'s part is POSIX: `open()` with `O_CREAT`, `O_EXCL`,
`O_NOFOLLOW` and `O_CLOEXEC` for the `-O` file, `read()`, `write()`,
`unlink()` for a write that failed, and the session's `poll()`, behind
the platform layer where hosts differ. The launcher's
part is portable Ruby: `File.link`, `File::NOFOLLOW`, `File.lstat`,
`SecureRandom`, and the durable flush of its host module, `F_FULLFSYNC`
on macOS and `fsync` on Linux (`design-frontend.md` §13). The key's
directory follows the XDG Base Directory Specification on macOS too, so
one rule names it on every host. File formats are little-endian by
definition, independent of the host.

## 14. Dependencies

`cm2-emu` adds none: SHA-256 is the vendored FreeBSD code (design
§2.2), whose incremental functions the wrapper of section 7.1 exposes.
The launcher uses Ruby's standard library: `Digest::SHA256` for the
parts, `JSON` for QMP, `SecureRandom` for the key's bytes, and the
`openssl` extension for HMAC-SHA-256 and the comparison of tags in
constant time, which design §2.2 records with its license
(`design-frontend.md` §14). QEMU is an external tool already, started as
a subprocess; QMP is part of it, reached over a private socket pair.
OpenSSL's command computed the tag vectors of section 11.2, and Ruby's
extension reproduces them (`host-measurements.md` §10).

## 15. Alternatives considered

| Alternative | How it works | Why it lost |
|---|---|---|
| A format version beside the layout digest, or instead of it | a number bumped by hand when a layout changes | correctness would rest on every change remembering the bump; the digest derives the same fact from the declarations, and a version beside it says nothing the digest does not |
| Skipping elements at their power-up value | runs skip what `ARRAY_STATE_CHANGED_ONLY` skips | the meaning of a skipped element would depend on power-up values, which the layout would then have to cover; skipping zeros needs none, for the price of the check bits' byte per word (section 12) |
| A root row per modeled part | the router and every other part as rows of their own | two lists, the part table and the root table, would have to agree; parts inside the array row follow the one part table |
| `cm2-emu` writing the whole paired file | the machine's file gains a QEMU section and a trailer with the tag, the vmstate and the disk part, and the machine speaks QMP | the machine would hold the per-user key and know QEMU's migration, against design D30; QMP's JSON would need a C parser and a fuzz target. The launcher already holds the key and the run's facts, and the machine half is a machine snapshot like any other |
| A frame report instead of a `check` round trip | the machine reports QEMU's first frame after the PAUSE reply as it reads it, and the launcher trusts that a frame QEMU sent before the barrier has been reported | the report is written when the machine reads the frame, which can come after the launcher has read the barrier's reply, so the check would rest on timing; the round trip makes the machine look at felink after the barrier (section 6.3) |
| Waiting for QEMU's next frame instead of stopping the VM | the attempt answers every STOP with `cont` until the machine reports QEMU's first frame after the PAUSE reply, after which the PAUSE has ended | a machine that dies before that frame leaves nothing to wait for, and an attempt that ends then lets the PAUSE's stop follow its `cont` and leave the VM stopped; the wait took a report, a cell per STOP and a rule for silence, while the attempt's own `stop` makes the PAUSE's stop harmless whatever the machine does (SN13) |
| The launcher's `stop` alone, without the PAUSE's bottom half | the device only pauses its CPU, and the attempt's `stop` stops the VM | the CPU would stay paused in a running VM for a launcher round trip, during which the instruction-counted clock jumps from timer to timer past the delivery point; the bottom half stops the VM within one pass of QEMU's main loop (section 6.3, *Why the attempt stops the VM itself*) |
| A snapshot kind with numbers of its own | kinds 1 and 2 for the native API and the full-system stream, mapped to and from the recording header's routes | two numberings need a mapping each way, a refusal of the user-mode route in one of them and a test that the two agree; a header that holds the route needs none (section 5.4) |
| A request that cancels a pending pause | the launcher sends `cancel`, and the machine forgets a `pause` it has not acted on | a pending pause changes nothing while it waits, and the run's end cancels it; a cancel would race with the yield that reaches it, and the race would need rules of its own (section 6.3) |
| SIGTERM to QEMU when the machine falls silent during an attempt | the run ends at once, as on the first signal | the guest would lose what it has not written to its disk, against the promise that it can be halted when the machine is gone (`design-frontend.md` invariant I10); the attempt instead discards, resumes the VM and ends at its `cont`, as after any discard (section 6.3) |
| Retried attempts | the launcher asks for PAUSE again after a discarded pair | a retry policy, its count and its interplay with the user's actions buy little: the user, who asked, sends SIGUSR1 again |
| Waiting for an event before `cont` | `cont` only after an event that says the migration has finished | QEMU sends none when it leaves `finish-migrate`; `query-status` is the only report, and retrying `cont` on its error would confuse that error with others |
| QEMU's internal snapshots | `savevm` writes the VM state into the qcow2 overlay | the state would live inside QEMU's disk format, the launcher could not hash and carry it as one stream, and the overlay would no longer be a plain disk for the header check; a `loadvm` ends vme-remote's exchange (`design-frontend.md` §6.4, *Snapshots and loads*), so a run goes on from a saved state only through `cm2-launcher restore` |
| Two passes over the parts | hash every part, write the header and the tag, then copy the parts and hash them again, comparing | twice the reading; the second hash sees only a change between the passes, and a change the guest makes is seen anyway, through RESUME at the check. One pass writes the parts after a gap, then the header over the gap, so the hashes are those of the bytes written |
| An archive of files (tar) | the machine half, the vmstate and the disk as members | a second parser for an archive format and several items to authenticate; one file with a fixed header and a tag over it is smaller |
| Key creation under `flock()` | lock, check, create | `flock()` is unreliable on NFS home directories, where `link()` is atomic |
| The exchange disk's contents in the snapshot | copy the disk like the system disk | the project owner's decision: the exchange disk is an input of each run, and only its size is recorded (section 16) |

## 16. Risks and open questions

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| A field marked as not state that a later step reads | medium | a restored run diverges | the snapshot-continue harnesses at random rest points, with the fast paths toggled (11.3) |
| A semantic change that no declaration states | low | a snapshot misread under the same digest | review; the golden snapshot; the harnesses |
| QEMU behaves other than its source reads, in the attempt's events or the joining | medium | discarded pairs or a refused restore; an unsound pair only if QEMU sent an event after a reply it made later, and only for a guest that ran less than a quantum before the migration's switchover, since the `check` and the run-state check cover the rest | the QMP spike of the plan, the launcher's tests against fakes, the scenarios with a `cont` typed during the attempt (11.5) |
| The launcher acts on a QMP message before the reports already sent | low | a RESUME made after the PAUSE reply finds no attempt, so a pair can be published after the guest ran for less than a quantum, too briefly to send the frame that the `check` would find | the drain rule is one step of the launcher's loop (`design-frontend.md` §6.8); the attempt tests deliver each report and message in both orders (11.4) |
| QEMU runs the attempt's `stop` before it has applied the PAUSE reply, or starts the VM without running the device's state-change handler | low | the PAUSE's stop can follow the attempt's `cont` and leave the VM stopped | both rest on QEMU's source (section 6.3); `resume-callers` lists every way into `running`, and `remote-pause-stop` checks the order of the `stop` and runs the bottom half after the attempt (`design-frontend.md` §11.5); the user's `cont` in QEMU's monitor resumes the VM |
| The walk is too slow for the largest machines | medium | minutes per snapshot at 1 Mbit per processor | `cm2-bench`; a memory fast path equal to the walk (section 12) |
| The machine's write of its half stalls QEMU | certain | the console and the monitor wait about a second for the smallest machine, longer for larger ones, once per snapshot | accepted: it happens only when the user asks (`design-frontend.md` §12.3); the walk's fast path shortens it |
| The check bits' byte per word inflates snapshots of large fresh machines | certain | 4 GiB at 65,536 × 1 Mbit | accepted for layout independence; the power-up rule is the recorded alternative (section 15) |
| A block command typed in QEMU's monitor during an attempt writes the disk files without resuming the guest | low | an unsound pair that the check cannot see | documented as the user's own action (sections 6.3, 10); a `loadvm` is not such a command, since it closes vme-remote's connection, which the check sees (section 11.5; `design-frontend.md` §11.5, test `remote-loadvm`) |
| A QEMU stuck in `finish-migrate` after `completed` | low | an attempt that polls until interrupted | the user's SIGINT; after a failed migration the attempt ends the run at once (section 6.3) |
| vme-remote sends a frame during a PAUSE by a path its withholding rules miss | low | the `check` finds the frame and the attempt discards; the user sends SIGUSR1 again | the withholding rules and the tests `remote-pause`, `remote-pause-hold` and `remote-pause-reset` (`design-frontend.md` §§6.4, 11.5) |
| A guest that reaches the FEBI at least once per quantum | medium, for CM programs that poll | a requested snapshot waits until the guest idles | the request's message says that the snapshot waits for a pausable yield (section 6.3) |
| A QEMU device's migration description misses guest-visible state, as the M48T08 clock's does without cm2-qemu change 9 | medium | the restored guest differs from the saved one, such as in its time of day | change 9 and its test `rtc-migrate` (section 6.5); the scenarios' comparison of a restored run with the uninterrupted one (11.5) |

**The project owner's decisions:**

1. **One key per user,** in the user's state directory, shared by every
   host that shares the home directory (section 5.6).
2. **The exchange disk's size only:** a paired snapshot records the size,
   and `cm2-launcher restore` requires a disk of that size, whose contents
   are the run's input (sections 5.1, 6.4).
3. **One snapshot per run** (section 6.3).
4. **SIGUSR1 is the only trigger;** no snapshot is taken at a modeled
   time or by a command (section 6.3).
5. **No compatibility across layouts:** a build reads its own layout
   only, with no converter (section 8). The paired header's version
   follows the same rule.
6. **No restore into an existing session:** `cm2-launcher restore -S`
   creates the session it restores into (section 6.4).
7. **`cm2-launcher replay` checks no tag.** A paired snapshot given to
   `cm2-launcher replay` is checked against damage, its header's
   structure and its machine half's hash, and not by its tag under the
   per-user key; the launcher prints that the tag was not checked
   (section 6.7). A replay changes nothing but its own temporary copy,
   and `cm2-emu` parses the machine half as untrusted input whoever
   wrote it, so the tag would add no safety there, while dropping it
   lets a user replay a binary trace that another user took, with no
   key.
8. **The configuration travels with the machine snapshot,** as with a
   recording: the identity root carries the configuration's canonical
   text beside its hash, and a restore builds the machine from it with
   no configuration given (sections 5.4, 6.2). The project owner chose
   to carry the text in both, beside the launcher configuration, under
   which `cm2-emu` takes its settings as flags and keeps its file form
   for convenience (`design-frontend.md` §17.2, decision M13). A restore
   reads the identity before it builds anything, so `cm2-emu serve -r`
   with no settings given has its configuration in time for the front
   panel's HELLO (section 7.2).

**Open questions.** None needs the project owner. Two facts rest on
QEMU's source rather than on a run, and the QMP spike of the plan checks
them on the patched QEMU: that the window in which `cont` is refused
after `completed` closes within a few `query-status` round trips
(section 6.3); and that the QMP channel carries events and replies in
the order QEMU makes them, so that a RESUME made before a `query-status`
reply arrives before it, the barrier of the check (section 6.3, facts 1
to 4). The recommended answer is the design as written; a spike that
shows otherwise changes the loop or the check, not the format. That
QEMU is in `inmigrate` when it makes its start-up reset follows from
where QEMU enters the state and makes the reset (section 6.5), and the
cm2-qemu test `remote-resume` confirms that vme-remote sends no frame
before the VM first starts (`design-frontend.md` §11.5). The orders
between the control channel, felink and QMP that the attempt relies on
are the machine's and the launcher's own (`design-frontend.md` §5.9) and
need no spike.

## 17. References

- QEMU 11.1.2, the release the cm2-qemu commits (`design-frontend.md`
  §15) cite, files read from its source archive: `monitor/qmp.c:160-171` (events
  dropped before negotiation, then sent as replies are), `244-269`
  (`qmp_send_response()`, the one path of events and replies), `388-468`
  and `481-543` (in-band commands queued and run one at a time, in
  order); `monitor/monitor.c:171-180` and `204-272` (the monitor's one
  output buffer, appended under its lock and written from its start; a
  carriage return before each line feed), `225-228` (the buffer dropped
  on a write error other than `EAGAIN`), `328-339` (the events QEMU
  rate-limits), `357-368`, `376-447` and `449-488` (an event sent by the
  thread that raises it, before the raising call returns);
  `monitor/qmp-cmds.c:50-64` (`qmp_stop()`, which stops a running VM
  before it returns), `66-116` (`qmp_cont()`, its refusal of
  `finish-migrate` at lines 84-86, its start of the VM from any other
  stopped state at 103-116); `migration/migration.c:499-503` (MIGRATION
  events under the `events` capability), `697-729` (incoming completion
  and the run state with `-S`), `792-805` (a failed incoming load exits
  QEMU), `1372-1378` (`failed` and `cancelled` set at cleanup),
  `1428-1475` and `2098-2156` (a migration that fails inside `migrate`
  reports its last status before the error reply), `1679-1734` (a
  migration's statuses begin at `setup`), `2839-2849` (disks inactivated
  at switchover), `2860-2883` (the VM stopped and its device state saved
  under the BQL), `3198-3219` (`completed` set), `3455-3520` (the run
  state after completion, `postmigrate` at 3471-3472, and after failure,
  with the disks not taken back at 3482-3503);
  `migration/savevm.c:1772-1798` (the stream flushed before completion),
  `1899` (`qemu_savevm_state()` refused during a migration), `3456-3540`
  (`load_snapshot()`, which needs every disk writable at 3469-3471,
  reverts the disks at 3507, resets the machine at 3519, registers the
  migration's yank instance at 3522, failing if it exists, and loads the
  vmstate at 3526) and `3542-3548` (`load_snapshot_resume()`);
  `migration/migration.c:2068` (the yank instance registered by
  `migrate_prepare()`) and `1389` (released at the migration's cleanup);
  `util/yank.c:80-97` (`yank_register_instance()`, which refuses a
  duplicate at 86-88); `include/hw/core/resettable.h:37-43` and
  `docs/devel/reset.rst` (the reset types, among them
  `RESET_TYPE_SNAPSHOT_LOAD`); `migration/migration-hmp-cmds.c:475-489`
  (`hmp_loadvm()`); `block/snapshot.c:195-214` (`bdrv_can_snapshot()`,
  false for a disk that cannot be written) and `532-563`
  (`bdrv_all_can_snapshot()`); `block.c:2198-2215`
  (`bdrv_is_writable()`, false for an inactivated image);
  `migration/file.c:106-115` (the outgoing file's open);
  `qapi/qmp-dispatch.c:122-130, 267-268` (an in-band command run in a
  bottom half of the main loop); `util/main-loop.c:307-315` (the main
  loop takes the BQL before it dispatches), `598-605` (the
  instruction-counted clock's warp after each pass);
  `accel/tcg/icount-common.c:292-358` (the warp of an idle guest's clock
  to the next timer, never in a stopped VM); `system/cpus.c:89-104` (a
  stopped CPU is idle), `296-323` (`do_vm_stop()`), `744-758`
  (`vm_stop()`, only queued on a vCPU's thread), `810-817`
  (`vm_resume()`, which starts only a live state), `672-684` (the vCPUs
  resumed only in `running`), `765-808` (RESUME made, and the
  state-change handlers run, before `running` is entered and the vCPUs
  run); `system/runstate.c:527-528` (a snapshot's load resets with
  `RESET_TYPE_SNAPSHOT_LOAD`), `563-570` (the RESET event), `776-791`
  (the wakeup from `suspended`, the other way into `running`), `922-926`
  (a reset of a stopped VM leaves it in `prelaunch`);
  `system/vl.c:3174-3175` (`-S`), `2795`, `2814-2823` and `3862` (the
  machine created, and reset, during initialization),
  `3559-3563` (`inmigrate` entered when `-incoming` is parsed), `3794`
  and `3835` (character devices created before monitors);
  `chardev/char-socket.c:1234-1235` (a `wait=on` socket waits for its
  client); `hw/core/machine.c:1779` (the start-up reset, in
  `qdev_machine_creation_done()`); `hw/rtc/m48t59.c:525-535` and
  `hw/rtc/m48t59-internal.h:48-49` (the clock's migrated fields);
  `qapi/migration.json:1318-1328, 1349-1386, 1460-1463, 1532-1535` (the
  file arguments, the channel, `migrate`, `migrate-incoming`),
  `1477-1480` (`exit-on-error`, true by default); `hw/acpi/core.c:603`,
  `hw/ppc/spapr_rtas.c:270` and `hw/mips/loongson3_virt.c:135` (QEMU's
  only requests for a suspend); `docs/interop/qmp-spec.rst` (the
  protocol's framing, negotiation and events).
- H. Krawczyk, M. Bellare, R. Canetti, *HMAC: Keyed-Hashing for Message
  Authentication*, RFC 2104, February 1997.
- M. Nystrom, *Identifiers and Test Vectors for HMAC-SHA-224,
  HMAC-SHA-256, HMAC-SHA-384, and HMAC-SHA-512*, RFC 4231, December
  2005, section 4.
- NIST, *Secure Hash Standard (SHS)*, FIPS 180-4, August 2015.
- D. Crocker, P. Overell, *Augmented BNF for Syntax Specifications:
  ABNF*, RFC 5234, January 2008.
- T. Bray, *The JavaScript Object Notation (JSON) Data Interchange
  Format*, RFC 8259, December 2017.
- freedesktop.org, *XDG Base Directory Specification*, version 0.8, May
  2021, `XDG_STATE_HOME`.
- The Open Group, *POSIX.1-2024* (IEEE Std 1003.1-2024): `link()`,
  `open()`, `poll()`, `unlink()`.
- OpenSSL 4.0.3, 29 September 2026, `openssl mac`, used for the vectors
  of section 11.2 on the primary host, 2026-10-25.
- Ruby 4.0.7 with its `openssl` extension 4.0.2 and `json` 2.18.0, as
  Homebrew ships them, read on the primary host, 2026-10-26: the
  reference documentation (`ri`) of `OpenSSL::HMAC`,
  `OpenSSL.fixed_length_secure_compare` and `JSON.parse`, whose
  `max_nesting` option bounds the parser's depth; `SecureRandom`, which
  reads `Random.urandom` (`lib/ruby/4.0.0/securerandom.rb`).
- cm2's own documents: design §§1.3, 2.3, 2.4, 10.2, 11.3, 12, decisions
  D3, D12, D13, D27, D28, D30; `design-state-schema.md`,
  `design-array.md`, `design-router.md`, `design-sequencer.md`,
  `design-febi.md`, `design-timing.md`, `design-partitions.md`,
  `design-microword.md`, `design-panel.md`, `design-frontend.md`;
  `host-measurements.md` §§1, 4, 10.

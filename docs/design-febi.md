# FEBI and Nexus design

The Front-End Bus Interface (FEBI) connects the front end's VME bus to
the CM-2 through the HBUS and the Nexus. The Nexus connects that host to
the sequencer over the GBUS (manual §10.1). This document specifies the
Sun VME FEBI rev 2 register block, its bus cycles, interrupts, EEPROM,
posting credit, reset and disconnected image, and the rev 3 Nexus path
for one front end and one sequencer; `docs/design-partitions.md` extends
both to every machine of design §9.4. It refines design §§9 and 10.2.

The front-end contract funnel validates and records each request. At its
stamp the timing access cut orders it between microcycles; the FEBI
decodes it and prepares an operation from committed state. Preparation
reserves nothing. Completion commits the operation once; timeout drops
it. Sequencer execution during a wait remains real machine execution.

Decisions every reader must know:

- **The front-end funnel owns entry.** Native calls, replay and forwarded
  VME cycles enter through `fe_access()` and `fe_yield()`
  (`design-frontend.md` §6.5; design D19). FEBI accessors are private to
  that funnel; inspection does not perform a guest register read.
- **Accesses run between microcycles.** An access precedes a microcycle
  beginning at its stamp. No microcycle runs between preparation and
  commit. Clocked components retain their compute/commit phases
  (design D15; `design-timing.md` §6.6).
- **The FIFOs belong to the sequencer.** Section 7.2 states requirements
  on their interface without specifying their representation, depth or
  flag implementation. FEBI readiness uses exported hardware signals;
  posting uses guaranteed acceptance capacity.
- **Time belongs to the cost model.** `design-timing.md` supplies time
  units, conversion and HBUS waiting limits. This document defines the
  ordering and effects of completion and abort, not a clock rate or a
  front-end instruction cost.
- **Only input-FIFO writes are posted.** Credit comes from the immediate
  push test of section 6.5. Each posted operation passes the same transfer
  preparation as a synchronous write at its stamp (design §10.2).
- **The board stays present after a session ends.** A single immutable
  disconnected image supplies both stopped and detached reads; writes
  change nothing and IACK passes (design D20).
- **Evidence and choices stay distinct.** Manual citations carry the
  historical sources; section 16.2 registers the model's inferences.
  Unknown control operations stop with a diagnostic. Section 16.3 lists
  the research required for the remaining unknowns.

## 1. Context

### 1.1 The problem

The driver and loader reach the CM-2 through mapped registers, initialize
FEBI and discover the sequencer before downloading microcode (manual
§§10.1, 16.2, 16.4). FIFO waits, interrupts and master aborts require bus
behavior as well as register contents. Electrical timing and latch gaps
remain labelled even when cold boot succeeds (evidence map §10).

### 1.2 Where it sits

| Owner | Responsibility |
|---|---|
| Front end | Request validation, stream ordering, recording, delivery |
| FEBI | Register decode, HBUS cycles, latches, interrupts, EEPROM |
| Nexus | Host identity, routing, shadow registers, returned signals |
| Sequencer | Registers inward of GBUS, control store and both FIFOs |
| Timing | Modeled units, clock events, waiting limits and conversion |
| Array | All array changes through nanoinstruction bundles |

This document follows design D7, D9, D12, D15, D16, D18, D19, D20, D25 and
D26. The front end owns the VME master, its timer, CPU holds, write
buffer, the forwarding protocol's framing
(cm2-qemu's `docs/interop/vme-remote.rst`) and guest interrupt delivery
(`design-frontend.md` §§5.2, 6.1-6.5). The FEBI is its slave. The manual
states there is no DMA on the host transfer path (manual §10.1, through
OS88 p. 3); this model originates no VME master cycles.

### 1.3 Terms and evidence

- **Stamp:** modeled time when the master begins an access.
- **Completion:** modeled time when the cycle ends, successfully or with
  a bus condition. It is not the host time when cm2 sends a reply.
- **Deadline:** the master's latest permitted completion, supplied by
  the funnel. Native streams have no master deadline (design §9.3).
- **HBUS limit:** the FEBI's own waiting limit, distinct from the master's
  timer. CSR bits 3:0 select it; its historical unit is unknown
  (manual §10.2).
- **Slot:** the interval of one sequencer microcycle. The access cut
  orders an access after slots starting before its stamp and before
  slots starting at or after it (`design-timing.md` §§1.3, 6.6).
- **Acceptance boundary:** the first tick of a candidate completion stamp,
  `cm2_time_tick_ceil(C)`. Section 6.1 compares it with waiting limits.
- **IACK:** interrupt acknowledge at one VME interrupt level.
- **Live condition:** a signal sampled from current committed state.
- **Latched condition:** a remembered occurrence, visible in the CSR.
- **Credit:** the number of FIFO writes the stream may post before its
  next synchronous reply; it is not the HSTAT ready flag.

"Manual §n" refers to [cm2-manual.md](cm2-manual.md); "companion §n"
refers to [cm2-manual-microcode.md](cm2-manual-microcode.md). Their
citations identify sources, sheets, pages and recovered archive paths.
Source paths below are relative to `historical/`. No historical file is
an implicit runtime input. Tools receive explicit paths, and tests skip
with a message when those paths
are not supplied (CLAUDE.md; design §2.3).

### 1.4 Scope and machine identity

The machine is a CM-2 with `febi sun-vme-rev-2`, `nexus rev-3` and the
configured sequencer revision. `rev-2` and `single-channel` Nexus values
are recognized and refused (design §9.4; manual §21). They do not fall
back to rev 3 decoding. This document does not model a VAXBI or Symbolics
interface. It specifies one FEBI unit on Nexus host port 0 and the Nexus
path to one sequencer on sequencer port 0. Routing to an absent
sequencer port is an unacknowledged guest cycle.

`docs/design-partitions.md` owns every machine with more: several FEBI
units, which are several front ends in the one modeled Sun, gang
routing, partitions of several sequencers, independent partitions and
sequencers on different control-flow paths. With one unit and one
sequencer its rules reduce to this document's. A configuration that
names no machine of design §9.4 is refused when the machine is created
(section 14.1).

## 2. Requirements

### 2.1 Functional

| ID | Requirement |
|---|---|
| F1 | Decode every documented register and its 1 KB aliases. |
| F2 | Separate live status, retained data, controls and error latches. |
| F3 | Complete each cycle once, within its supplied deadline. |
| F4 | Commit each acknowledged FIFO operation once, including a bad-parity output pop (§6.3); cancel an unacknowledged operation. |
| F5 | Request interrupts from CSR level, enables and conditions. |
| F6 | Claim IACK at the requested level and return the vector's low byte. |
| F7 | Post only writes that synchronously enqueue at their stamp. |
| F8 | Define bus reset and one image for stop and detach. |
| F9 | Discover the sequencer through rev 3 Nexus register accesses. |
| F10 | Carry provenance in dependent state and signals; FIFO words carry data and parity only, with producers recording their choices. |

F1, F2 and F5 use manual §10.2; F9 uses manual §§3.3 and 16.4.
F3-F4, F6-F8 and F10 refine the architecture's emulator contracts. The
historical readings within those contracts are labelled in section 16.2.

### 2.2 Correctness

Stepping, idle skipping and posting agree on data, status, completion,
IRQ, inference records and stops at their comparison boundaries (design
§12.1). Host time affects no result. Snapshots identify the machine,
cost model and EEPROM input hash and restore through checked setters
(design §§1.3, 2.4). Inspection performs no guest access.

## 3. Design overview

### 3.1 One transfer path

One descriptor table names each target kind, permissions and HBUS select;
posting-window construction uses it too. Preparation selects a typed
operation and returns accepted, dropped (a push to full input chips),
waiting (a pop of an empty output FIFO), a named stop or no target, as
`cm2_seq_outcome_allowed()` admits them for the operation, with read data
and parity where needed. It reads committed state and
reserves nothing. A sequencer operation that rests on the array, a UCSR0
read's received global, has its array samples taken at the cut just before
preparation, which reads them as fixed inputs (`design-sequencer.md` §7.2,
§6.14). Commit follows without an intervening microcycle. A UCSR0 write
that stops a sequencer is followed, in its commit, by the sequencer's halt
sample, which records what its error lines hold pending
(`design-sequencer.md` §6.5). The FEBI owns its waits: a wait advances the
machine to the next candidate stamp, which runs one slot, takes fresh
samples and prepares again (section 6.1): every preparation, a retry after
a wait included, takes its own samples at its own cut, because samples
from an earlier cut carry an older epoch, on which preparation stops the
process through `cm2_fatal()`. Expiry drops the pending request. No
callback owns a deferred target action.

```text
native / replay / felink -> front-end funnel -> FEBI decode
                                               | local / EEPROM
                                               v
                              HBUS -> Nexus -> sequencer registers/FIFOs
```

### 3.2 State ownership

FEBI owns control bits, CSR condition latches, vector, last HBUS data and
transaction metadata, EEPROM bytes and its pending write, and one
outstanding bus transfer for the machine's sole active access stream.
Native, replay and forwarded clients select that same stream; they do
not operate concurrently behind each other's credit. Nexus owns R0
routing and access selection, the route derived from R0
(`design-partitions.md` §5.2), R1 storage, R2 controls, R3 storage and
error state.
The sequencer owns every FIFO word and control-store transfer cursor.

No separate FEBI FIFO or posted-write queue exists. A posted frame is a
request at its recorded stamp and enters the same input push as an
ordinary write. Credit accounting belongs to the funnel; capacity and
the immediate push test belong to the FEBI (design §10.2).

### 3.3 Where the pieces live

| Path | Target responsibility |
|---|---|
| `src/febi/` | FEBI descriptors, cycles, EEPROM and Nexus |
| `src/frontend/` | Sole caller of mutating FEBI accessors |
| `src/seq/seq_port.h` | The sequencer's host-interface types and operations table, the FEBI's adapter contract (§§7.2, 7.3) |
| `src/core/inference.c` | Entries of section 16.2 |
| `include/cm2/inference.h` | Append-only inference identifiers |
| `tests/` | Register, cycle, Nexus and differential fixtures |

These are design locations, not additional public entry points.

## 4. Invariants

**P1. Every guest transfer is decoded once.** A bounded unit and a
bounded offset produce a descriptor and selected byte lanes before any
device state is accessed. Other modules receive typed operations, never
raw guest-controlled indices. Inspection reads committed state without
invoking register side effects (design D12, D19).

**P2. A transfer commits once or is canceled.** Its pending state owns no
target mutation. An acknowledged commit performs the register write,
FIFO push or FIFO pop and supplies its reply, including section 6.3's
bad-parity pop and error response. Cancellation removes the
pending state. No later event can rediscover an aborted transfer.

**P3. Preparation is pure by construction.** The access cut totally
orders host and microcode operations. No microcycle or scheduled event
runs between a preparation and its commit, nor between the sequencer's
samples for it and the preparation; preparation changes only its result
object, and the samples change nothing the preparation reads. A retry
follows an advance and takes fresh samples and a new preparation: samples
serve the one preparation made at their cut, and samples from an earlier
cut carry an older epoch, on which preparation stops the process through
`cm2_fatal()`.

**P4. Interrupt request is derived.** There is no independent mutable
IRQ flag. Level, master enable and enabled latches determine the request
from the committed CSR.

**P5. Credit does not create another execution path.** At a posted stamp,
the normal preparation must prove immediate, successful acceptance. A
failure ends the run with the posting stop required by design §10.2;
it cannot silently discard the word or move its stamp.

**P6. Skipping preserves all observable events.** Every component reports
its next possible state change. The scheduler skips only their common
quiescent interval and stops at a requested access, timer or commit.
Inference recording occurs at execution or dependent observation, not
when an event is speculatively scheduled (design D7, D15).

**P7. Disconnect has one representation.** The model and forwarding
slave use the same generated image. It contains values only; writes,
reset and IACK cannot reach stopped machine state.

## 5. Registers and state

### 5.1 Decode and VME lanes

The board occupies 64 KB. Each register below 0x8000 occupies its named
1 KB window, repeated at every aligned word in that window. The EEPROM
occupies the upper 32 KB (manual §10.2, through ARC611 `sys/cmreg.h`).

| Offset | Register | Kind | Read/write |
|---|---|---|---|
| 0x0000 | CSR | local | R/W |
| 0x0400 | Interrupt vector | local | R/W |
| 0x0800 | Last HBUS data | local | R/W |
| 0x0C00 | HSTAT | local live status | R |
| 0x1000 | Nexus R0 | HBUS | R/W |
| 0x1400 | Nexus shadow R1-R3 | HBUS | R/W |
| 0x1800 | UCSR0 | GBUS | R/W |
| 0x1C00 | UCSR1 | GBUS | R |
| 0x2000 | UCSR2, CM-1 register | unsupported CM-2 read | R |
| 0x2400 | UCCSA / selected sequencer register | GBUS | R/W |
| 0x2800 | UCCSD | GBUS | R/W |
| 0x2C00 | HBUS no-op | deliberate no acknowledge | R/W, inferred (§6.3) |
| 0x3000-0x3FFF | Reserved | unknown | -- |
| 0x4000 | UCFIFO | GBUS input write / output read | R/W |
| 0x4400-0x7FFF | Reserved | unknown | -- |
| 0x8000-0xFFFF | FEBI EEPROM | local | R/W |

The register map is from manual §10.2; neither it nor `sys/cmreg.h`
establishes the no-op's access directions. Section 6.3 labels that
choice. A reserved access or
a CM-2 UCSR2 read raises a modeled stop naming the offset and operation;
the latter's response is unknown (manual §10.2; design §9.1).
Writes to HSTAT, UCSR1 and UCSR2 use the
documented local access-error path (section 6.3).

**Inference `febi-vme-lanes`.** The model supports aligned D8, D16 and D32
accesses within one word, in big-endian VME byte order. A misaligned or
word-crossing cycle never reaches it: felink and the funnel refuse one as
a protocol error before any access (`design-frontend.md` §5.2, §6.5 step
2). No source says how the board answers such a cycle, so the model keeps
no path for one; a source that gave the board's answer would change the
funnel's rule and this section together. The forwarding contract carries
these widths (`design-frontend.md` §5.1); the physical FEBI's narrow-cycle
decode is not established by manual §10.2. `ghidra/vbutil-all.c`,
`_test_access_err` (0x6F20), uses a D16 `sth` to read-only registers and
expects access error. This supports D16 decode and permission-first
ordering, without establishing every lane rule. The table's aliases apply
after lane selection.

**Lane numbering.** Lane k of a word is its byte at offset k. In the
big-endian order of `febi-vme-lanes` the lowest address holds the most
significant byte, so lane 0 is bits 31:24 and lane 3 bits 7:0, the order
in which `design-frontend.md` §5.2 places the bytes of a narrow read,
the lowest address on D31-D24. A D16 cycle at offset 2 thus selects
lanes 2 and 3, bits 15:0. In the CSR, lane 3 holds the waiting-limit
code, the level and the master enable; lane 2 the condition enables and
parity forcing; lane 1 bits 23:16, from bus error on timeout to the
soft reset; and lane 0 the latches.

A local partial write changes only selected writable lanes. It does not
read a register first. A CSR partial write clears only selected condition
bits written as one. The permission check selects a read-only write's
local access-error response before any launched-HBUS width rule. Any
narrow launched HBUS access, including Nexus, sequencer, FIFO and no-op,
stops as unknown: the model has no evidence for byte enables on a 32-bit
HBUS transfer. Narrow EEPROM accesses select lanes of its synthesized
word; only the low-byte lane addresses EEPROM data (section 5.5).

### 5.2 CSR controls and conditions

The CSR layout is manual §10.2, through ARC611 `sys/cmreg.h` and the
definitions cited there. Bit 21 is live and read-only. The other controls
below bit 24 store writes except bit 23, a soft-reset command that reads
zero. The high byte contains conditions.

| Bits | Control or status |
|---|---|
| 3:0 | HBUS waiting-limit code |
| 6:4 | VME interrupt level |
| 7 | Master interrupt enable |
| 8, 9, 10 | Input empty, input ready, output ready enables |
| 11 | Force parity error |
| 12, 13, 14, 15 | Access, timeout, parity, CM exception enables |
| 16 | Bus error on HBUS timeout |
| 17 | Check parity |
| 18 | Disable HBUS on error |
| 19 | Asynchronous HBUS |
| 20 | HBUS enable |
| 21 | EEPROM not busy, read-only |
| 22 | EEPROM write enable |
| 23 | Soft reset |

| Bit | Latched condition | Matching enable |
|---|---|---|
| 24 | Input FIFO empty | 8 |
| 25 | Input FIFO ready | 9 |
| 26 | Output FIFO ready | 10 |
| 27 | HBUS dirty | none |
| 28 | Access error | 12 |
| 29 | HBUS timeout | 13 |
| 30 | HBUS parity error | 14 |
| 31 | CM exception | 15 |

**Inference `febi-csr-write-one-clear`.** Writing one to a high-byte
condition clears it; writing zero preserves it. Ordinary controls take
the selected written values. This is the manual's inference, supported
by the driver's clear-before-Nexus-read, interrupt handler and HBUS-dirty
reset and by the loader (manual §§10.2, 16.2; question 25). The other
reading the evidence leaves is that the condition bits store the value
written, as the controls do. A CSR write records the entry only when the
two readings leave different latches once the whole access has run: the
write, the soft reset it pulses when a selected lane writes bit 23 as
one (§10.1), and the access's sampling (`febi-condition-level`, below).
That comparison is the one rule, and it reduces to:

```text
records  iff  ~reset & (latches | written) & selected & conditions & ~held != 0
reset    =    all ones when the write pulses the soft reset, else 0
held     =    the FIFO and CM-exception conditions true after the access
```

A selected latch that is clear and written zero is the same under both
readings, and so is one that its live condition sets again, whatever the
write left in it. Every latch is the same under both after a soft reset:
the reset clears them all, whatever the write left, and the sampling
then sets the live ones again, so such a write records only the soft
reset's own entry (§10.1). A write whose lanes select only latches that
agree therefore records nothing, a CSR write of the set-up word (below)
to a freshly created unit among them: its condition bits are zero, and
the latches set there, input empty and input ready, are set by
conditions that still hold.

**One funnel for control decisions.** A control bit carries the
provenance of what set it. A guest write carries none, and a soft reset
keeps the controls its write leaves. Construction and a VME bus reset
leave `febi-local-reset` on every control, because nothing but that
reading gives the values they set, and neither records the entry itself
(§10.1). For those values the evidence leaves two candidate states:
zero, the reading's, and the **set-up word** 0x001A00B2, which the SunOS
driver writes after every reset of the board: time-limit code 2,
interrupt level 3, the master interrupt enable, check parity,
asynchronous HBUS and HBUS enable, with every condition's enable clear
(ARC611 `sys/cmreg.h` lines 95-96, `sys/cm.c` `cmreset`; manual §§10.2,
16.2; research survey §26 finding 3, §31 item 7). It is the state the
driver gives the board before it uses it, as the Nexus is constructed in
the state `cmpowerup` leaves (§10.1). Both states clear the latches, so
the latches construction and a bus reset leave carry nothing, and
sampling then sets the live ones with the provenance of their lines.

A decision rests on `febi-local-reset` only when the two states give it
different results, the rule `febi-csr-write-one-clear` follows. Every
decision that reads controls goes through one funnel, which applies it:

```c
/*
 * One control decision: its result from the CSR control bits in
 * controls, which hold only the decision's mask, and from the inputs at
 * arg, merging into *rests_on what those inputs carry. It reads no CSR
 * state of its own; a decision of several values packs them.
 */
typedef uint64_t	febi_decision_fn_t(uint32_t controls, const void *arg,
			    febi_prov_t *rests_on);

/*
 * A decision and the controls it reads, defined once as a static const
 * beside its function, so no caller can hand febi_decide() a mask that
 * leaves out a control the function reads.
 */
typedef struct febi_decision {
	uint32_t		 mask;		/* stored controls it reads */
	febi_decision_fn_t	*decide;
} febi_decision_t;

/*
 * The one way to read CSR controls for a decision. Calls decide with
 * the stored bits of mask, merging into *rests_on what those bits carry
 * besides febi-local-reset. When the set-up word changes a bit of mask
 * that still carries febi-local-reset, calls decide again with those
 * bits as the set-up word gives them, discarding what that call merges,
 * and adds febi-local-reset to *rests_on only when the two results
 * differ. Returns the first result.
 */
uint64_t	febi_decide(const febi_t *febi, const febi_decision_t *decision,
		    const void *arg, febi_prov_t *rests_on);

/*
 * The stored controls of mask, read as the decision whose result is the
 * bits themselves: they rest on febi-local-reset exactly when the set-up
 * word gives one of them another value.
 */
uint32_t	febi_control_bits(const febi_t *febi, uint32_t mask,
		    febi_prov_t *rests_on);
```

Four decisions read several controls together, each a `static const
febi_decision_t` beside its function: how a transfer ends at its first
expiry, parity, the interrupt request and disable-on-error. Every other
read of a control is `febi_control_bits()`. The controls' layout is
closed (manual §10.2). The set-up word differs from zero in bits 1, 4,
5, 7, 17, 19 and 20, so only a decision that reads one of them while it
still holds the value construction or the last bus reset gave it,
before a CSR write replaces it, can record the entry:

| Decision | Controls it reads | Section | Can the two states differ? |
|---|---|---|---|
| How a transfer ends at its first expiry | limit code (bits 3:0), asynchronous HBUS (19), bus error on timeout (16) | §6.1, §6.3 | Yes, when the expiry ends the transfer: the reset's code 0 gives a shorter limit than the set-up word's code 2 |
| Parity of an acknowledged transfer | force parity (11), check parity (17) | §6.3 | Checking only, when the checked parity is bad |
| The interrupt request | level, master enable, the seven condition enables (bits 8-10, 12-15) | §9.1 | Yes, once an enable is written while the level and master enable still carry the entry and that enable's latch is set |
| Disable-on-error | HBUS enable (20), disable on error (18) | §6.3 | No: it acts only when both are set, and bit 18 is clear in both |
| HBUS enable, read | bit 20 | §6.3 | Yes, at every HBUS access |
| A push's forced parity and the retained parity bit, read | bit 11 | §5.3, §6.3 | No: clear in both |
| BERR for a read-only write or a parity error, read | bit 16 | §6.3 | No: clear in both |
| The EEPROM write enable, read | bit 22 | §5.5 | No: clear in both |
| The CSR's own read | the control lanes it selects | §5.1 | Yes, for lanes 1 and 3 |

So neither construction nor a bus reset stops a strict run by itself,
and no decision uses a control bit without what the bit rests on.
Besides the funnel, only what sets controls, a CSR write, a reset or
disable-on-error, and the saved form reach the stored controls, and a
test plants provenance on each control bit in turn and drives each
decision under both states (§11.1). The comparison needs every control
bit that carries `febi-local-reset` to be zero, the reading's own value.
Every run's state has that property, since construction and a bus reset
leave the controls zero and a write that sets a bit replaces its
provenance, and restore refuses a saved form without it (§5.6).

**Inference `febi-condition-level`.** FIFO and CM-exception latches sample
their live conditions after each access or signal-changing commit. A true
condition sets its latch even if the same access clears it. Clearing a FIFO
ready latch while readiness remains true does not lose the interrupt.
Access, timeout and parity conditions set on their transaction events;
dirty sets on the activity defined in section 6.2. Enables gate IRQ only,
not latching. Supporting evidence is `ghidra/vbutil-all.c`,
`_InterruptTest` (0x86A8): it clears latches with the input FIFO still
empty and expects IC_IFMT and an interrupt again. `_IllegalOps`
(0x748C) checks for a missing condition while enables are off. Contrary
leads are `sys/cmreg.h` lines 101-103, which describe becoming
empty/ready, and `vmefebi-code.lisp` line 915's diagnostic about an error
with a clear interrupt condition. They do not settle the latch equations
or clear/set priority (manual §10.2). The vbutil evidence covers the
IFMT, IFIR and OFOR latches only (research survey §26); level latching
of the CM-exception latch is this design's own extension.

**When sampling runs.** Sampling runs right after each commit that
changes a unit's lines: a slot's, a host operation's and, with several
units, an R0 write's, which can change every host's lines
(`design-partitions.md` §6.12). It runs also after a slot that halts the
sequencer. It reads committed signals and updates latches without
running a microcycle, and it takes no stamp; replies collect IRQ
afterward.

**What a sample stands for.** What sampling latches after a slot stands
for the machine from `cm2_time_ns_after(s)`, the first whole nanosecond
after the slot's start s. The access cut runs that slot before every
access stamped then or later and after none stamped earlier
(`design-timing.md` §6.6; `design-sequencer.md` §6.12), so waiting and
fresh accesses observe these effects at the same stamps (section 6.1).
This delay choice belongs to `febi-condition-level`; its electrical value
is unknown.

### 5.3 HSTAT and retained HBUS data

HSTAT is synthesized from committed lines and retained transaction state.
It is not a copy of the CSR. Its layout is manual §10.2:

| Bits | Meaning |
|---|---|
| 0 | Input FIFO ready |
| 1 | Input FIFO empty |
| 2 | HBUS error pending |
| 3 | Output FIFO ready |
| 4 | HBUS-disabled error |
| 5 | CM exception |
| 7 | Input ready with no pending error |
| 11:8 | Last transaction's register select |
| 12 | Last transaction's parity bit |
| 13 | Last transaction's parity-valid indication |
| 15 | Output ready with no pending error |

Bits 0, 1, 3 and 5 are live. Bit 13 is per transaction
(`sys/cmreg.h` line 135: parity valid on the last transaction).
The manual states input readiness as
room for at least 256 words and output readiness as nonempty; the exact
input-ready PAL rule is unknown. The sequencer's exported ready signal
implements that reading and owns its inference (section 7.2; companion
§2.10). Credit does not infer readiness from occupancy. Bit 15 excludes
CM exception on the VME FEBI, so software also tests bit 5 (manual §10.2).

**Inference `febi-hstat-errors`.** Bit 2 is the OR of access, timeout and
parity latches; bit 4 remembers an attempted HBUS access while disabled,
until the timeout latch is cleared. Bit 7 is input ready with neither
bit 2 nor CM exception set; bit 15 is output ready with bit 2 clear.
Unassigned HSTAT bits read zero. The precise composition of pending error
and the lifetime of the disabled indication are not established.

**Inference `febi-hbus-metadata`.** A launched transaction records its
select at issue, records write data at issue and successful read data at
completion. A failed read preserves last data. For data word w, the
normal parity bit p makes `popcount(w) + p` odd; forced parity complements
p. Bit 12 retains that transmitted bit, not the word's parity alone.
Bit 13 retains the transaction's parity-valid indication. The sources
establish the fields, not these sampling or
parity conventions (manual §§10.1, 10.2). A write to the local last-data
register replaces that storage without launching an HBUS cycle and
clears its metadata provenance. Retained select, parity and last data
carry provenance until a guest reads their lanes; issue records no
metadata inference (§16.1). Validity updates only for an acknowledged
transfer; an unacknowledged cycle preserves it.

**Inference `febi-hbus-select`.** The mapping follows the Lisp register
numbers in manual §10.1 and `vmefebi-low-level.c` lines 511-547:

| Register | Read select | Write select |
|---|---:|---:|
| FIFO | 4 | 1 |
| UCSR0 | 5 | 2 |
| UCSR1 | 6 | -- |
| UCSR2 | 7 | -- |
| Nexus R0 | 8 | 9 |
| Nexus shadow | 10 | 11 |
| UCCSA | 12 | 13 |
| UCCSD | 14 | 15 |

No select is established for no-op; it retains the previous select.
Reading a select field uses both select and metadata provenance (§16.1).

### 5.4 Interrupt vector

The vector register stores and reads all 32 bits; partial writes change
their selected lanes. `ghidra/vbutil-all.c`, `_WalkOnesVEC` (0x4228),
calls `_RegWalk1s` at offset 0x400 with an ignore mask of zero (`mov
0,%o3` in the delay slot), walking every bit. The binary is
`archive/cmss611-full/.../etc.sun4/vbutil` (manual §10.2).
IACK returns the low 8 bits (`design-frontend.md` §5.1), with no condition
or unit number added.

### 5.5 EEPROM

The FEBI EEPROM is 2,048 bytes. Its documented words are at
0x8000-0x9FFC, with data in the low 8 bits; the reserved window holds
8,192 words (manual §10.2). It holds a maintenance log, not machine
geometry or microcode identity. The examined utility reads until a zero
byte, writes with the enable set and waits for not-busy. Factory contents
are unknown (manual §10.2).

**Inference `febi-eeprom-alias`.** The selected byte index is
`((offset - 0x8000) / 4) & 0x7FF`. The four successive 8 KB ranges
therefore reach the same device. Accesses at or above 0xA000 exercise
this inference, even when writing a byte equal to its stored value.

**Inference `febi-eeprom-high-zero`.** A word read is the zero-extended
EEPROM byte. A read selecting any of its high three lanes records this
inference; a low-byte-only read does not. High-lane writes change no
EEPROM byte and record this choice. No source gives those high bits
(design §9.1; manual §10.2 gives the low byte only).

**Inference `febi-eeprom-empty-log`.** Construction without an explicit
EEPROM image supplies zero bytes. Reads depending on those bytes carry
that provenance; writing a supplied byte removes it for that byte. This
models an empty log, not a factory image (manual §10.2).

**Inference `febi-eeprom-write`.** An enabled low-byte write accepts one
byte at its stamp, marks not-busy false and commits that byte at the
cost model's EEPROM completion event. Reads during busy return the old
byte and record this inference, since their value rests on it. Writes
while busy or with the enable clear are ignored. Clearing
the enable does not cancel an accepted write. The write event and its
provenance are owned by the EEPROM, not the bus transaction. Busy timing
and these exceptional-write rules are unknown; the timing document
provides the event duration without claiming a measured device value.

Construction takes an explicit EEPROM input: the exact 2,048 bytes and
their SHA-256 digest, identified from one bounded read of the supplied
file. The constructor uses the same bytes that were hashed. The input is
not a configuration path; an explicit absent input selects the inferred
empty log above, whose zero bytes also have a content hash.

Machine identity, recordings, replay and snapshots name the initial
EEPROM content hash (design §§1.3, 2.3; D8, D10). Replay refuses a
different initial hash before its first access. Loading an unknown or
mismatched input warns with its file, hash and contradiction and
continues; the strict switch refuses it. Structural errors remain errors.
EEPROM is persistent state: snapshots also carry its current bytes,
per-byte provenance and pending write, in the saved form of §5.6.

### 5.6 Saved form

A snapshot holds the FEBI units and the Nexus only in one byte layout,
the **saved form**: the encoding of the root owner `febi_state` of
`src/febi/state.schema` (below), whose field order is the layout's.
`febi_save()` writes it through the generated
`febi_state_encode()`, and `febi_restore()` alone reads it, as untrusted
input (design D13), through the generated `febi_state_restore()`, the
one restore path: it parses into a copy of the state, checking that the
bytes hold each member before reading it and checking each member as
the tables below give; checks the relations between members; and
assigns the copy to the machine's only when everything passed, so a
refusal changes nothing. No structure is formed by copying bytes, and a
flag is read as a byte and refused unless it is 0 or 1 before any
`bool` is formed from it, as for the timing state (`design-timing.md`
§5.2). Integers are least significant byte first.

The layout depends on no build constant but the EEPROM's size. A
provenance set is a **list**: a 2-byte count n, then n 2-byte registry
identifiers in increasing order. Identifiers are append-only
(`include/cm2/inference.h`), as stop values are (design D26), so a
registry that grows leaves the layout unchanged; restore refuses an
identifier this build does not know, a list out of order, and a count
larger than the bytes that follow can hold, before it reads the
identifiers. Each set therefore has one encoding.

The form is the Nexus part, then one unit part for each FEBI unit in
unit order, so the one Nexus the units share is held once; it ends
exactly after the last unit's last list, and restore refuses trailing
bytes.

The **Nexus part:**

| Bytes | Member | Restore refuses |
|---|---|---|
| 0-3 | R0's stored bits 28:0: loopback, the access field and its claim, the port fields | a bit in 31:29, which each read forms |
| 4-7 | R1 | nothing |
| 8-11 | R2 | the NVRAM's chip and output enables both active, a read no run leaves (§8.3) |
| 12-15 | R3's stored bits | a bit outside them; a clock code the machine's timing profile refuses (§8.3) |
| 16 | parity events, bit h for host h | a bit for a host port without a FEBI unit |
| 17- | the lists of R0, R1, R2 and R3, in that order | a malformed list |

The **unit part:**

| Bytes | Member | Restore refuses |
|---|---|---|
| 0-3 | CSR: stored controls and latches | a bit outside them, bits 21 and 23 among them |
| 4-7 | interrupt vector | nothing |
| 8-11 | last HBUS data | nothing |
| 12 | last select | a value above 15 |
| 13 | the retained parity bit, 0 or 1 | another value |
| 14 | its validity, 0 or 1 | another value |
| 15 | HSTAT's disabled indication, 0 or 1 | another value |
| 16-2063 | the EEPROM's bytes | nothing |
| 2064-2319 | bit i of byte i / 8: byte i still holds the empty log's zero | a set bit with a supplied image, or for a byte that is not zero |
| 2320-2351 | the initial EEPROM's SHA-256 | another digest than the machine's, with `CM2_ERR_MISMATCH` |
| 2352 | an accepted EEPROM write pending, 0 or 1 | another value |
| 2353-2354 | its byte index | an index of 2,048 or more; a nonzero value with none pending |
| 2355 | its byte | a nonzero value with none pending |
| 2356-2363 | its commit time, ns | with a write pending, a time at or before the snapshot's time or above `CM2_TIME_MAX_NS`; a nonzero value with none pending |
| 2364- | the lists of CSR bits 0 to 31, vector lanes 0 to 3, last-data lanes 0 to 3, the select, the parity bit, its validity and the disabled indication, 44 in that order | a malformed list; a nonempty list for CSR bit 21 or 23, which store nothing; `febi-local-reset` in the list of a control bit the CSR holds set, a state no run leaves (§5.2) |

A snapshot is taken at a delivery point, after every event due by its
time has run (§6.1), so a pending write commits later than the
snapshot's time; `febi_restore()` takes that time from the snapshot's
caller to check it. Every check states a property that the saved form
of every state a run reaches has. Restore fails with `CM2_ERR_INVALID`
naming the member's path, which gives the part, the unit and the member,
or with `CM2_ERR_MISMATCH` naming both EEPROM digests, and changes
nothing.

**The schema.** `src/febi/state.schema` declares the state in the saved
form's order (`design-state-schema.md` §7.4). Its context,
`febi_context_t`, holds the timing profile with the CM clock it runs at,
the number of sequencers, the units present and the host ports that
have one, whether each unit's image was supplied, the snapshot's time,
and the sequencer's table of operations with the sequencer it acts on
(§7.2). Its owners,
all generated, are `nexus_state`, the Nexus part; `febi_eeprom_state`, a
unit's EEPROM bytes, empty-log bits, initial digest, a parameter, and
pending write, whose index, byte and commit time are zero `unless` one
is pending; `febi_unit_state`, the unit part, which holds its EEPROM;
and the root `febi_state`, marked `restore`, which holds the Nexus and
one unit part for each unit present. A restore parses each unit part
into a copy of the machine's, so the saved initial digest is compared
with the machine's (`design-state-schema.md` §6.2). The reset kinds are
§10.1's: `power_up`, construction; `local`, a VME bus reset; and `soft`,
a unit's soft reset. The root and `febi_unit_state` declare `power_up`
and `local`, which reach every unit present; only `febi_unit_state`
declares `soft`, which a CSR write applies to its own unit. `nexus_state`
and `febi_eeprom_state` declare only `power_up`. Power-up and a local
reset zero a unit's CSR,
vector and retained HBUS state; a soft reset zeroes the retained HBUS
state, keeps the vector, and clears the CSR's latches but not its
controls through the unit's reset hook. `febi_eeprom_state` declares
only `power_up`, which zeroes its bytes, its empty-log bits and its
pending write; construction then writes the unit's image into it, or
marks every byte as the empty log's, since that input differs from unit
to unit (`design-state-schema.md` §5.5). The unit part's EEPROM field is
`nested` at power-up and `keep` at the local and soft resets, so those
keep the EEPROM, a pending write included. Only power-up sets the Nexus,
to `nexus-power-up`'s values. The reset hooks give the provenance §10.1
states: `febi-local-reset` on the controls, the vector and the retained
HBUS state after a power-up or local reset, `nexus-power-up` on R2 and
R3 after power-up, and on R2 also `nexus-nvram-enable`, since the
electrical reading `nexus-power-up` weighs turns the NVRAM's enables on. The check hooks hold R2's NVRAM enables, R3's
clock code, the parity events and the empty lists of CSR bits 21 and 23;
the relation hooks hold the `febi-local-reset` rule, the empty log's
zero bytes and the pending write's commit time. The root's relation
hook, which knows each unit's index, holds the rules that need the
whole machine: no empty-log mark in a unit whose image was supplied,
and the route derived from R0, which must group only sequencers in step
(`design-partitions.md` §5.6). `febi_save()` and `febi_restore()` call
the generated encode and restore, `febi_digest()` hashes the saved
form, and `febi_differs()` compares two units through
`febi_state_differs()` over the saved or the compared set.

## 6. Bus behavior

### 6.1 Access and completion

The accessor takes an operation, stamp T and optional master deadline D,
and returns status, read data and completion. The funnel owns recording
and advances through the machine scheduler (`design-frontend.md` §6.5).
The FEBI owns its waits and drives them through that scheduler (below).

The access cut of `design-timing.md` §6.6 runs every slot whose start tick
is less than `cm2_time_tick_ceil(T)`, then applies the access. A slot
starting at T follows the access. A slot starting before T runs whole,
even if it ends after T; its effects belong to its start time, and the
FEBI samples right after its commit (section 5.2). The sequencer's samples
for the operation, its preparation from the resulting committed state and
the commit follow with no slot between them. Repeated accesses at T see
preceding stream operations at T and run no additional slot. Replies
collect IRQ and credit after the host commit and its sampling.

**FEBI events use their own timestamps.** An EEPROM completion at E is
applied before an access at T exactly when E <= T. Before a slot starts,
the scheduler applies only events due by that slot's start, never by its
end or by a later `next_start`. After the slot prefix it applies remaining
events due by T. Thus a slot spanning T does not expose an EEPROM event
later than T, even if E and T round to the same tick. HBUS expiry likewise
uses H in nanoseconds. The queue retains these nanosecond stamps; tick
conversion cannot make an event visible early.

Waiting transfers use the same cut at each possible completion stamp C.
They complete at the earliest stamp at which a fresh access would
succeed, subject to the expiry rule below. A slot's changed FIFO state
is first visible at the smallest integer nanosecond stamp strictly after
its start: at a nonintegral start this is its ceiling, and at an integral
start it is one nanosecond later. For example, a slot starting at 250 ns
follows an access at 250 ns and precedes one at 251 ns. An EEPROM event
at E is visible at E. No waiting transfer uses a separate slot-end rule.

**The FEBI owns the wait loop.** While a core of the operation's group
runs, `cm2_seq_next_change()` gives the next slot's start s as the
earliest possible change. The FEBI first compares s with the first tick
of each expiry. When s is below min(`cm2_time_tick_ceil(H)`,
`cm2_time_tick_ceil(D)`), or below the first alone when there is no D,
it converts s with `cm2_time_ns_after()` into the candidate C, the first
stamp at which an access sees that slot's commit, which therefore lies
at or before the earlier of H and D (`design-timing.md` §6.6). It
advances the machine to C, which runs exactly one slot, then samples
and prepares again from the committed state there, as a fresh access at
C does, and repeats until the operation is accepted or the expiry rule
below ends it. When s is at or past that tick, no slot can make the
transfer succeed before an expiry, and it advances to the earlier
expiry; so it does while every core of the group is halted, held or in
reset, when there is no next change. The scheduler has no wait
condition of its own (`design-sequencer.md` §6.12; `design-timing.md`
§6.1). A wait therefore steps every slot it spans, at most about 1,434
slots for the longest HBUS limit under cost-model version 1 at 7 MHz
(*estimated*, `design-sequencer.md` §6.12).

**Cost-model reading: HBUS completion.** An enabled, acknowledged register
or FIFO transfer adds no fixed HBUS delay. An immediate input push
completes at T, as posting requires (design §10.2), and so does a write
to a full input FIFO, whose word is lost (`febi-ififo-full`). Synchronous and
asynchronous modes have the same transaction effects. Acknowledge delay
and asynchronous timing are unknown (manual §22 question 6); these
timing choices are labelled in `design-timing.md` and identified by its
version, without a registry entry.

H is T plus the timing profile's finite HBUS duration; D is optional. For
a candidate C let b = `cm2_time_tick_ceil(C)`. Acceptance requires
`b < cm2_time_tick_ceil(H)` and, if D exists, `b < cm2_time_tick_ceil(D)`.
Readiness at an expiry boundary does not win. The first expiry cancels
target preparation. Ordinarily D returns TIMEOUT at D and H returns
section 6.3's HBUS response at H. If both expire at one tick boundary, D
wins, including H == D. When H < D in that boundary, cancel at H and fix
TIMEOUT at D; advance unrelated work through D for the reply, without
retrying the canceled target. The tie policy belongs to
`febi-deadline-abort` and precedes target commit. Completion stays at C
for an accepted transfer, at H for HBUS expiry or at D for master expiry.
Every reply lies at or after T and, when D exists, at or before D. Time
additions and conversions are checked. Every time derived from T, whether
H, D or an EEPROM completion E, is at most `CM2_TIME_MAX_NS`: the funnel
admits only stamps that leave the bus timeout and the longest time the
FEBI adds, the cost model's reach, within that bound (`design-frontend.md`
§6.5; `design-timing.md` §6.10), so no conversion of a derived time fails.
`design-timing.md` §6.6 sums these rules up in one table and works a
waiting transfer through them at 7 MHz: its candidate stamps and cut
ticks, the tie of H and D, cancellation at H with completion at D, and the
event cutoff.

**Every waiting limit lasts at least a tick.** Under every cost-model
version, at every clock the version supports, each HBUS waiting limit,
of every code in both modes, is at least one tick long. H's first tick
then always follows the tick of the stamp T, so a transfer ready at T
passes the acceptance rule above, `b < cm2_time_tick_ceil(H)`, at its
stamp's own candidate, and no HBUS expiry can come first. A posted write
rests on this: it carries no master deadline and completes at its stamp
as an accepted transfer, so it plans no expiry (section 6.5). A profile
and clock that break the rule are a bug in the build:
`cm2_timing_init()` stops with a fatal error on them, and
`febi_create()` refuses such a clock with a diagnostic.

**How a transfer ends at its first expiry** is one decision of
`febi_decide()` over the limit code, bit 19 and bit 16 (section 5.2),
made when the transfer begins. When D exists and its first tick is not
after H's, the master wins. Otherwise the result is the waiting limit,
in nanoseconds rather than H's tick, since two limits can share a tick
and still complete at different stamps, and whether bit 16 selects
BERR. The decision is recorded when the expiry ends the transfer, and
at once for a transfer nothing acknowledges, whose end it decides from
the start.

**The wait's length is no result of the decision.** An accepted
transfer records nothing of it. The limit grows with the code, and bit
19 changes none in cost-model version 1 (`design-timing.md` §6.10). The
code's four bits share lane 3, so a write sets all of them or none, and
while they carry `febi-local-reset` they hold the reset's code 0, the
shortest limit, against the set-up word's code 2. So H under the stored
controls is never later than H under the set-up word, and an acceptance
before the stored H is an acceptance at the same candidate under both.
Only an expiry, which the stored controls reach first, can rest on the
choice. The argument rests on the zero value of every control bit that
carries the entry, which restore enforces (section 5.6): a forged form
holding code 5 under the entry would put the stored H after the set-up
word's, and an acceptance between the two would rest on the entry
unrecorded.

### 6.2 Routing and successful effects

Local CSR, vector, retained-data, HSTAT and EEPROM operations require no
HBUS enable. Nexus operations require HBUS enable but no sequencer
connection. Sequencer operations also require a selected existing target
under the Nexus route (section 8). A missing target never indexes a
sequencer object: it is an unacknowledged transaction.

An input write asks the sequencer to push; an output read asks it to pop
and return the word.

**Inference `febi-ififo-full`:** an input write to a full FIFO completes
at its stamp like an accepted one, with the same bookkeeping, and enqueues
nothing. No condition records the lost word. At the sequencer board this
is drawn: the acknowledge does not depend on the FIFOs, the chips ignore
the write, nothing records it, and no full line leaves the board (manual
§12.1; research survey §31, finding 3). The inference is that the Nexus
and the FEBI pass the acknowledge on unchanged.

A write to the input FIFO while the sequencer is in reset is the
sequencer's modeled stop `push-in-reset` (`design-sequencer.md`
§6.15). A 7201A requires its write enable inactive from shortly before
the end of a reset until shortly after it, and its data sheet does not
say what a write in that window does (IDT7201 pp. 4, 5); when the
board's reset ends is unknown (manual §10.2).

**Inference `febi-fifo-wait`:** an output read of an empty FIFO waits
until the FIFO holds a word, or until the HBUS limit or the master
deadline expires. The board acknowledges such a read, and its chips leave
the data undriven. The driver's read path waits once, then reads every
requested word before it tests for a timeout, which suggests a wait
upstream (manual §12.1; research survey §31, finding 6). A waiting read
has no partial pop.

**Inference `febi-hbus-dirty`.** A decoded D32 FIFO read or write with
HBUS enabled sets dirty when the bus transaction launches, even if its
route does not acknowledge or the FIFO wait expires. Local, Nexus,
sequencer-register, no-op and disabled-HBUS accesses leave dirty alone.
A width stop or local permission error launches no transaction and sets
no dirty bit. The exact activity is unknown (manual §10.2).
`sys/cm.c` line 2990 names the counter `cms_ififo_busy_ticks`; with
accounting on, `IdleTimer` reads UCSR0 after sampling dirty. Both suggest
FIFO traffic alone. Research survey §16 finding 23 reports that the
utility treats dirty on a Nexus-status read as a board correction.
These leads support the choice without proving the FIFO access matrix.

UCSR0, UCSR1, UCCSA and UCCSD are passed to the sequencer interface. It
owns their register semantics, partial-word cursor, trap-image reads,
reset and RUN behavior. UCSR0 register mode 1 redirects UCCSA to
sequencer register 2 and mode 2 to register 3 (manual §10.3). A
register-2 write that sets bit 11 and every write under mode 2 would
drive the sequencer EEPROM, whose write cycle no source gives, and are
the sequencer's stop `nvm-access`. A read under mode 2 returns
0xFFFFFFFF, the reading `seq-registers-2-3`: TMC's hard-error report
reads register 3 on every hard error and only prints it, and with bit 31
set the EEPROM's outputs are off, so the value assumes nothing about
its contents (`design-sequencer.md` §5.3; research survey §68). Mode 3
is unknown and stops. Control-store addressing preserves the visible
18-bit micro-address while the store itself decodes 16 bits (manual
§10.3). All writes reach its single raw/predecoded-store write funnel
(`design-microword.md` §6.4).

### 6.3 Access, timeout and parity errors

Writing HSTAT, UCSR1 or UCSR2 sets access error locally, without an HBUS
transaction (manual §10.2). HBUS no-op and an HBUS access with enable
clear set timeout on expiry (same section).

**Inference `febi-missing-target`.** No-op reads and writes, disabled
HBUS accesses and routes with no selected target wait for H or D without
calling a target. Neither source specifies the no-op's access directions
or the disabled cycle's completion time. Section 6.1 supplies the
versioned duration and the ordering. A disabled access also sets HSTAT's
disabled indication when attempted (section 5.3). This entry records when
the unacknowledged wait is chosen, including no-op and disabled accesses.

**Inference `febi-error-response`.** At an HBUS expiry, or on a write to
a read-only register (HSTAT, UCSR1 or UCSR2), bit 16 selects BERR
instead of OK; at an expiry it is part of the expiry decision (section
6.1), and elsewhere `febi_control_bits()` reads it. A failed read
returned as OK supplies all ones in the byte lanes the access selects,
0xFFFFFFFF for a D32 read. A master expiry always returns TIMEOUT at D,
irrespective of bit 16. The diagnostic's bus-error expectation for
read-only writes is reported in research survey §16 finding 21; manual
§10.2 establishes the latch and bit 16's name but not all reply values.
No target effect accompanies these access or expiry failures. A checked
bad-parity output read has the pop effect specified below.

**Inference `febi-parity-policy`.** Normal outgoing data has the odd
parity bit defined in section 5.3; force-parity-error complements it.
Parity is evaluated only for an acknowledged preparation. No-op,
disabled and missing routes expire without a parity check.

| Transfer | Parity and effect |
|---|---|
| Input push | Commit the word with `parity_ok` false when parity is forced, true otherwise. The receiving FIFO keeps that flag, including with FEBI checking on; the sequencer checks it on its own read. |
| Register write | FEBI checks outgoing data before target commit when bit 17 is set. Bad parity sets the parity error and suppresses the register write, cursor change or reset; with checking off the write commits. The sequencer receives data whose write parity policy is already resolved. |
| Register read | With checking on, a mismatch or invalid indication reports parity error and suppresses read side effects; with checking off it returns the data. |
| Output pop | Commit removal once when a word is available. With checking on, bad or invalid parity reports parity error; the consumed word stays removed. With checking off, return it normally. |

Parity errors set the parity latch and use `febi-error-response`; an OK
error read returns all ones in its selected lanes and retains the
previous last-data word.
Checking a corrupt output word consumes it because acknowledging the
transfer removes the word; retaining it would make every retry see the
same error. No parity fault causes a second pop. The precise checking
and suppression rules remain inferred (manual §10.2).

FEBI records this inference before pushing a word with corrupted parity,
and when its check selects a parity-dependent result. FIFO words carry
no provenance: the producer records at the action that creates them.
Strict mode stops before the push or pop it would otherwise perform.
The Nexus records a parity event independently of FEBI interrupt enables,
and only for a transfer the FEBI puts on the HBUS (section 8.3); normal
connected runs invent no spontaneous cable error.

Disable-on-error clears HBUS enable on access, timeout, parity error or
CM exception. It is one decision over bits 18 and 20 and acts only when
both are set; then the cleared enable rests on the event and on
`febi-parity-policy`, and otherwise nothing changes and nothing is added
(section 5.2). The CM-exception case is supported by `vmefebi-code.lisp`
lines 871-873: its comment says that enabling this control prevents
software from talking to the Nexus after a CM error. Other gating and
coincident-event rules belong to `febi-parity-policy`.

### 6.4 What an aborted cycle leaves

**Inference `febi-deadline-abort`.** At the master deadline, an unfinished
cycle is canceled and the timeout latch sets. Disable-on-error applies.
For the shared-tick H < D case, target preparation is already canceled
at H; the chosen master-expiry path sets timeout and applies
disable-on-error at D, with no HBUS-expiry side effects at H.
A launched FIFO access retains dirty; other accesses follow section
6.2's dirty rule. Issued transaction metadata remains. A failed read
retains the previous last-data word. No push, pop, register write,
control-store cursor movement or target reset from
that transfer occurs then or later.

Machine events committed before D remain committed: sequencer pops,
output production, traps, array operations and an EEPROM write accepted
by an earlier completed bus cycle. Abort is not rollback of modeled
time. At D, the same access cut applies to unrelated slots and events;
a slot starting at D follows the abort, while an independent EEPROM
event due at D remains due. Only the bus transfer is canceled. Expiry
also precedes acceptance if another event makes a word available at D.

The historical residual state after an externally terminated cycle is
unknown (manual §22 question 6). The atomic cancellation rule is the
model's inference and is pinned independently of the timing profile.

### 6.5 Immediate push and posting credit

A posted write is a four-byte write wholly inside a unit's posting
window, offsets 0x4000 through 0x43FF of its 64 KB block, `base +
0x4000` through `base + 0x43FF` for unit 0. Narrow cycles do not post,
and CSR, vector, Nexus, control-store and EEPROM writes are synchronous.

**The one admission.** Whether a write may post, and the credit, come
from one question, which the FEBI's normal preparation answers: would a
D32 write to the posting window, prepared at that instant as a
synchronous write is prepared (section 6.1), commit only its successful
enqueue at its stamp? Such a write is an **immediate push**. It carries
no master deadline, and no HBUS waiting limit ends before its stamp's
candidate, so a post plans no expiry (section 6.1). The preparation
applies the FEBI's own admission first, in the order a synchronous write
applies it: HBUS enable, the route and its target, the parity controls;
only then does it prepare the sequencer's push (`design-sequencer.md`
§7.2). Asked for the credit, it runs outside any access, samples
nothing, changes nothing, records nothing and is never committed. Its
one failure is the sequencer's internal error, a push outcome
`cm2_seq_outcome_allowed()` refuses, which `febi_credit()` reports as
`febi_post()` does; the funnel then ends the run, so a failure never
reads as zero credit (`design-frontend.md` §7.2). A disabled HBUS, a
route without a target, a forced parity error, a push the full chips
would drop, the stop `push-in-reset`, and in strict mode a preparation
resting on an entry the record lacks are each no immediate push. The
posted and the synchronous path run the same preparation, so they cannot
disagree on admission, and no list of control bits exists beside it.

The credit is the input capacity `cm2_seq_host_lines()` gives for the
unit's host when the answer is an immediate push, capped at 65,535
(`design-frontend.md` §5.2), and 0 otherwise. The unit's target
supplies its capacity; no guessed FIFO depth appears in the formula.
With several units the session has one credit, the least of the units'
credits, each computed by this rule from its own host's capacity
(`design-partitions.md` §6.13). Credit consumes no provenance: it
changes transport cost alone, and each actual write records the same
dependencies as a synchronous write at that stamp. The FEBI computes the
credit the same way in every stream: the funnel, not the FEBI, applies
protocol minor 0 and the posting off switch, by reporting zero credit
and accepting no posted write (`design-frontend.md` §5.2, §6.5).

Bookkeeping shared with synchronous writes includes transaction data,
select, dirty and condition sampling. "Only enqueue" excludes an extra
command, target change or fault; it does not erase that bookkeeping. Old
condition latches do not independently block acceptance. A halted
sequencer can grant credit if its interface still accepts pushes.

Only the front end produces input words through that interface. Between
synchronous accesses it can consume granted capacity, and sequencer pops
can release capacity. A sequencer fault can revoke acceptance; the
funnel repeats the same preparation at every posted stamp. A write that
would not enqueue its word, because the FIFO is full (`febi-ififo-full`)
or the transfer faults, raises the modeled posting stop, without
performing the transfer. Credit-zero replay supplies the synchronous
result for diagnosis (design §10.2; `design-frontend.md` §6.5).

## 7. Interfaces to other owners

### 7.1 Front-end and timing contracts

Accessors return `FE_OK`, `FE_BERR`, `FE_TIMEOUT` or `FE_PASS`, data and
completion. The funnel handles stops, recording and delivery
(`design-frontend.md` §§5.1, 6.5). IACK and reset complete at their
stamp; IRQ and credit use committed state at completion. Collecting the
interrupt levels can end in a modeled stop, since in strict mode a
request that rests on an inference stops the run before a reply carries
it (section 9.1); the credit consumes no provenance and models no stop,
and its one failure, the sequencer's internal error, ends the run rather
than reading as zero credit (section 6.5).

`design-timing.md` supplies checked conversions, versioned HBUS and
EEPROM durations, and advance/next-event services. They apply section
6.1's cut and expiry ordering, sample signal changes right after each
slot whose lines changed, run exactly one slot when a waiting transfer
advances to its next candidate, preserve nanosecond FEBI events while
halted, and bound idle skipping.
The historical HBUS unit is unknown. The 600MP's master timer belongs to
the front-end machine (`design-frontend.md` §5.7).

### 7.2 Requirements on sequencer FIFOs

`design-sequencer.md` supplies these FIFO operations and signals through
one header, `src/seq/seq_port.h`, which is the FEBI's adapter contract:
its word, lines, operation, outcomes, samples, prepared and committed
operation, provenance bits and stop reasons are the FEBI's types, and the
FEBI calls the sequencer only through its table of operations,
`cm2_seq_port_ops_t`, which `seq_febi.c` fills for a machine and a
stand-in fills in the FEBI's tests (`design-sequencer.md` §7.2). The FEBI
declares no types of its own for these values and includes no other
header of `src/seq/`, so no second set exists to keep in agreement.

- Export committed input-ready, input-empty, output-ready and other
  Nexus-facing hardware signals, with canonical senses, each value with
  its own inference provenance. The sequencer owns depth, flag thresholds,
  prefetch and whether a prefetched head consumes acceptance capacity.
- Export guaranteed input acceptance capacity: the words the host can
  enqueue without loss. It is 512 minus the input chips' count. The
  holding register adds a 513th place, but only when a running slot
  refills it, so the guarantee does not count it (research survey §31,
  finding 2).
- Prepare one input push of a 32-bit word and `parity_ok`, without
  mutation or reservation; commit it once without an intervening slot.
- Prepare one output pop with its 32-bit word and parity, without
  removal; commit removal once, including a checked parity-error pop.
  FIFO words carry no provenance; each producer records at production.
- Host and microcode FIFO operations are totally ordered by the access
  cut. There is no same-edge pop/push case.
- A canceled preparation leaves no word, reservation or eventual action.
  A later retry is a new transfer, not continuation of the aborted one.
- Report the earliest possible readiness or capacity change and export
  reset as a prepared sequencer operation. Resetting a FIFO remains a
  sequencer responsibility; the FEBI does not clear its storage directly.

An input push is accepted, or dropped with nothing changed when the chips
are full, which the FEBI completes as `febi-ififo-full` says; a push while
the sequencer is in reset is the stop `push-in-reset`. An output pop is
accepted or waits. The outcomes each operation can have are those
`cm2_seq_outcome_allowed()` in `seq_port.h` admits (`design-sequencer.md`
§7.2), and the FEBI treats any other as an internal error. Sampling a push
takes nothing, changes nothing and never stops, so the credit's
preparation, which ends in a push's, can run outside any access (section
6.5). FEBI supplies bus conditions. No unchecked pointer or index crosses
the interface. HSTAT and IRQ record signal provenance from the sequencer's
entries. Status reads do not pop words.

### 7.3 Other sequencer signals and registers

The Nexus requires error/exception and FIFO lines, plus typed register
preparation with data, parity and parity-valid information, all through
`seq_port.h` as section 7.2 gives it. No FEBI or
Nexus register reads the time-sharing state, so the Nexus forwards none
(`design-partitions.md` §5.3). UCSR0 control bits, error masks, trap
requests, register mode and control-store word order belong to that owner
(manual §§8.5, 10.2-10.3; companion §§2.10, 4.7, 6).

For the sole connected sequencer the Nexus returns the selected
endpoints' signals of section 8.2. **Inference `nexus-signal-path`**
(`design-partitions.md` §16.2): the single route forwards its selected
exception and FIFO lines unchanged; the Nexus's handshake and routing
equations are unknown (manual §22 question 6; companion §2.10). With
several sequencers, `design-partitions.md` §6.4 forms each host's lines
from its groups.

The clock source and refresh-request schedule belong to timing. A Nexus
clock-control write reaches that owner as a prepared change at the
same commit as the register write (section 8.3).

## 8. The rev 3 Nexus

### 8.1 Register access and discovery

R0 is at FEBI offset 0x1000. Its access field selects R1, R2 or R3 and
names the claiming host; offset 0x1400 reaches that shadow register
(manual §3.3, through ARC611 `sys/nexus-code.h`, `sys/cm.c` and the
Nexus diagnostic). R0 reads its host port in bits 30:29 independently
of sequencer attachment. Thus the driver can find its host and inspect
routes before any download or FIFO traffic (manual §§16.2, 16.4).

The machine's array starts at physical chip 0 (`design-array.md` §6.8),
and Nexus route writes do not relocate it. With several sequencers,
section x's chips follow those of section x − 1; on every machine of
design §9.4 this agrees with TMC's guess of port times processors in
`boot/beta/f6101/boot.lisp` lines 153-160, which does not itself
establish the wiring. `docs/design-partitions.md` §6.9 gives the
placement and the inference it rests on (U10).

### 8.2 R0 routing and R1 lock storage

| Register | Bits | Function |
|---|---|---|
| R0 | 31 | This host's channel parity error, read-only |
| R0 | 30:29 | This host's HBUS port, read-only |
| R0 write | 30 | Clear the access field |
| R0 | 28 | Diagnostic loopback |
| R0 | 27:26 | Shadow register number |
| R0 | 25:24 | Claiming host number |
| R0 | 12+3n, three bits | Host n read target plus direct bit |
| R0 | 3x, three bits | Sequencer x write host plus disable bit |
| R1 | 31:0 | Software storage, including the Nexus lock |

These fields and the ownership rule are manual §3.3. Normal writes to
R0 are ignored while a nonzero access selection names another host.
Writing bit 30 breaks that claim.
**Inference `nexus-access-control`:** bit 30 clears the old access field
before the same write installs its other writable fields, including a
replacement claim. The driver supports this rule: on its
`rnr123`/`wnr123` path, `sys/cm.c` `cm_write_nexstat` (lines 2683-2694)
writes bit 30 with its own claim and verifies installation. Against it
stands only the name of `test-rev-3-nexus.lisp`'s `clear-nexus-busy-bits`
(line 877), which writes R0 with bit 30 while preserving a foreign claim;
its only caller is in no test list and never checks the result. The
driver's `UCCSet_Grab`/`UCCSet_Free` paths, the clear sequences and the
GBUS tests fit both readings (manual §3.3; research survey §26 finding
8). Under this rule a preserved foreign selection is installed again.
Shadow access requires a
nonzero R1-R3 selection owned by the calling host. A conflicting claim
leaves an HBUS transaction unacknowledged; selection zero stops as an
unknown control access. Collateral effects and unsuccessful shadow
accesses are not established by the manual.

Reads with the direct bit select exactly the named existing sequencer.
Without it, an existing sequencer is eligible only when its write port
names the calling host with disable clear. The sole eligible sequencer
supplies the read; with none eligible, the transaction is unacknowledged.
The low two read-port bits do not select a different producer in this
non-direct mode. This eligibility rule is part of `nexus-signal-path`:
the manual describes selection among a host's sequencers but does not
give the arbitration equations (manual §3.3). The FEBI records the
entry at a read without the direct bit whose low two read-port bits
name a sequencer other than the read source, the reads whose result
the rule decides (`design-partitions.md` §§6.1, 16.2).

Writes reach sequencer 0 only if its field names host 0 with disable
clear. The same resolved write endpoint supplies input FIFO signals;
the read endpoint supplies output FIFO signals. With no endpoint, ready
is false and empty is true. The write endpoint supplies the host's
exception; its absent value is zero. These signal-routing choices also
belong to `nexus-signal-path`. With several sequencers, a write reaches
the host's whole write group, and a read acts on its read source's group
and answers from the member `design-partitions.md` §6.3's rule names
(*inference* `nexus-read-arbitration` without the direct bit;
`design-partitions.md` §6.4 for the lines). With one sequencer those
rules are this section's. An R0 write that would join
cores that are not in step (`design-partitions.md` §1.3) commits
nothing and ends the run with the modeled stop `gang-skew` through the
FEBI's own stop path; its stop
record carries the writing host and the sequencer's `cm2_seq_skew_t`
(`design-partitions.md` §6.12; `design-sequencer.md` §9).
Selecting an absent port gives an unacknowledged target (section 6.3),
without destroying data or changing that sequencer's execution.

R1 stores all 32 bits. Software interprets its low three bits as 0 for
free or host number plus one for held. The device does not acquire the
lock for a program, ping another host or call the driver (manual §3.3).
Access-field ownership serializes shadow writes; the software lock is
separate storage, not a second hardware mutex.

**R0's provenance.** R0 carries the provenance of what formed its stored
bits: a guest write carries none, and a write whose outcome
`nexus-access-control` decided carries that entry. R0 is read only
through `febi_r0()`, which returns its stored bits and, when asked, the
route derived from them, and merges R0's provenance into the caller's
record, as `febi_decide()` does for the CSR controls (§5.2):

```c
/*
 * R0's stored bits, and the route derived from them into *route unless
 * route is NULL; merges R0's provenance into *rests_on. The one way to
 * read R0 or its route.
 */
uint32_t	febi_r0(const febi_t *febi, cm2_nexus_route_t *route,
		    febi_prov_t *rests_on);
```

A decision therefore cannot use R0 or its route without what they rest
on, and no list of the decisions that read R0 has to be kept.
Construction leaves R0 and R1 without provenance
(§10.1), so a run that has not depended on an inference records nothing
through R0, and an R0 write itself does not stop strict mode.

### 8.3 R2, R3, errors and clocks

| Register | Bits | Function |
|---|---|---|
| R2 | 31, 30 | NVRAM output enable and chip enable |
| R2 | 29:16 | NVRAM address |
| R2 | 15:9 | Read/write storage of unknown use |
| R2 | 8, 7:0 | NVRAM write enable and byte data |
| R3 | 3n | Host n HBUS parity error |
| R3 | 3n+1, 3n+2 | Error reset and Nexus-exception disable |
| R3 | 12, 13, 14 | Transceiver 2, transceiver 1, Nexus thermal warnings |
| R3 | 16:15 | Clock select |
| R3 | 30:17 | Read/write storage with unknown hardware use |
| R3 | 31 | NVRAM write pulse on write; not-busy on read (inferred) |

The map is manual §3.3. R2's enables are active low by the manual's
inference, registered here as `nexus-nvram-enable`. That entry also owns
the inferred powered-down R2 representation. All 32 bits store written
values, including bits 15:9 of unknown use. The rev 3 walk in
`test-rev-3-nexus.lisp` line 303 uses mask 0x3FFFFEFF, excluding only
bits 31, 30 and 8; `write-nexus-nvram` line 896 preserves bits 15:9.
The powered-down control pattern
0xC0000000 is accepted as control storage. Activating NVRAM read or write
stops as an unknown operation: its contents, timing
and behavior are not specified here. FEBI EEPROM and Nexus NVRAM are
distinct devices and do not share an image.

**Inference `nexus-r3-storage`.** The model stores bits 30:17 without an
additional hardware effect. Parity-error bits are retained event state;
their reset bits are commands that read zero. Exception-disable and
clock bits store written values. Thermal warnings are zero in the
configured normal machine; bit 31 reads one while idle with NVRAM powered
down. `test-rev-3-nexus.lisp`, `write-nexus-nvram`, lines 892-904,
treats zero as busy and waits for one. The commented clock setter at
line 840 masks bit 31 before writing R3 back, supporting a read status
rather than writable storage there.
Writing reset and a coincident parity event leaves the event set.
Error mask and warning-write behavior are not fully established. This
choice also makes the rev 3 identification reads of reset bits 7 and
10 zero; it does not emulate a single-channel signature (manual §21;
research survey §16 finding 18).

An HBUS parity event sets the calling host's channel indication in R0
and its R3 error bit. Resetting that host's error clears both. Only a
transfer the FEBI puts on the HBUS raises one: a transfer the target
acknowledges and the FEBI's own parity check has not suppressed,
carrying data whose parity the force-parity control made bad. A register
write the FEBI's check suppresses, an R0 or shadow write among them,
never reaches the HBUS and raises none; an input push with forced parity
raises one, also when the chips are full and drop its word, because the
board acknowledges that push like any other (`febi-ififo-full`); an
unacknowledged transfer raises none. Which transfers raise the event is
part of `febi-parity-policy` (*inference*): the manual names the parity
controls and the error bits (manual §§3.3, 10.2), not which transfers
reach the Nexus's parity checker. For the
single connection, an unmasked channel error joins the sequencer's
exception sent to FEBI; disabling the Nexus exception suppresses its
channel contribution, not storage of the parity event
(`nexus-signal-path`). The contribution rests on R3 only while that
host's channel error is set, since the disable bit changes nothing
otherwise. The sequencer owns the trap generated from a
returned error line; FEBI does not synthesize a trap vector.

Clock code 0 selects 7 MHz for a CM-2; codes 1 and 2 describe other
rev 3 rates and code 3 an external clock (manual §9.1). A clock request
must match a timing profile supported for the configured machine;
unsupported requests stop before changing R3 or the clock. No write
silently changes a CM-2 into a CM-200. Timing owns rate changes and
refresh, and their identity/version rules.

### 8.4 Diagnostic loopback

R0 bit 28 enables diagnostic GBUS readback (manual §3.3). Research survey
§16 finding 21 states that UCSR0, UCCSA and UCCSD read back written data
and other registers read all ones. The manual does not establish the
per-register loopback details. **Unknown U8:** GBUS register and FIFO
reads/writes while this bit is set are the stop `loopback`. Local FEBI and
Nexus R0/shadow accesses remain available, so software can read and clear
the diagnostic control through the normal path. HBUS no-op retains its
unacknowledged-cycle behavior. This routing boundary is the emulator's
explicit unsupported-operation policy; it makes no loopback data claim.
The sequencer's own diagnostic mode is a separate UCSR0 control and is not
stopped by this rule.

By the project owner's decision, Nexus loopback and active Nexus NVRAM
access are named stops. They are the target behavior of this model.

## 9. Interrupts

### 9.1 Interrupt request

Let L be CSR bits 6:4. A unit requests level L when L is 1-7, master
enable is set and at least one condition has its corresponding enable
set (section 5.2). HBUS dirty has no matching interrupt enable. Level 0
requests none. **Inference `febi-irq-latched`:** enables test the
latched copies, and changing the level moves the request atomically;
IACK does not clear a condition. The manual gives conditions and enables
and the driver clears conditions in its handler, but does not state all
these rules (manual §§10.2, 16.2).

**Strict mode.** The request is a decision of `febi_decide()` (section
5.2). It rests on the controls it reads; when the level and master
enable allow a request, on `febi-irq-latched` and on the latch's
provenance, that of the line it sampled, for each latch whose enable is
set, and on nothing for one whose enable is clear; and on
`febi-local-reset` only when the two candidate states of the controls
construction or a bus reset leaves give different levels. Collecting the
levels for a reply records what the request rests on, and in strict mode
an entry the record lacks stops the run before the reply carries the
request. After construction or a bus reset neither state enables a
condition, so both request nothing, and collecting the levels for the
initial reply of `fe_begin()` or for a bus reset's reply records
nothing. The port's interrupt-level operation has a stop path, as every
operation whose result can rest on an inference has
(`design-frontend.md` §6.5, §7.2). The levels have no stamp of their
own, so the funnel passes the operation the stamp of the cycle whose
reply collects them, an access's or a yield's, or the stream's start for
the initial reply of `fe_begin()`. The FEBI's stop record keeps that
stamp; the port's stop has none, and the funnel ends the run at the
stamp it passed.

The exported IRQ mask uses bits 0-6 for levels 1-7, bit 7 zero
(`design-frontend.md` §5.1). Polling HSTAT and enabling interrupts are
both real paths. Sampling and event scheduling continue while the guest
makes no register access. At the next synchronous completion or yield,
the funnel returns the current mask; QEMU owns delivery to its CPU
(design D16).

### 9.2 IACK

At the access cut, a machine of one unit claims an IACK if the unit's
current request matches the level. It returns the vector's low byte with
OK, otherwise PASS, at the stamp. A slot starting at that stamp follows
IACK and cannot create its request or its reply IRQ. Prior slots and due
FEBI events are already sampled; the reply uses the committed CSR after
the access. IACK clears no condition and creates no pending-vector queue
(`febi-irq-latched`). The funnel validates levels before any shift.

With several units, an IACK is offered to the units in ascending unit
number, and the first whose request is at the acknowledged level claims
it; the others keep their requests (`design-partitions.md` §6.13,
`febi-unit-chain`).

## 10. Reset, disconnect and input handling

### 10.1 Reset domains

Construction, FEBI soft reset, VME bus reset and sequencer reset are
distinct operations. Sequencer reset is an acknowledged UCSR0 write; the
sequencer owns its effect, including FIFO reset and the reset word, whose
idle bundle the sequencer issues in its first slot after the reset is
released. The write itself forms no bundle (manual §10.3; design
§§4.1-4.2; `design-sequencer.md` §6.5). A local FEBI reset does not write
directly into array or control-store state.

**Inference `febi-local-reset`.** Construction and VME bus reset set CSR
controls, retained transaction state and vector to zero, clear condition
latches and cancel an outstanding HBUS transfer. Soft reset is a pulse
that reads zero, clears latches, the last HBUS data and its transaction
metadata, cancels a transfer and preserves the other controls and vector
from its selected write. After either reset, normal live-condition
sampling resumes and may set FIFO latches. Reset preserves EEPROM bytes
and an accepted EEPROM write. It neither resets the Nexus nor asserts
sequencer reset. The manual describes the driver's disable/reset/setup
sequence but does not establish these electrical reset effects (manual
§§10.2, 16.2). No drawing or diagnostic gives the CSR's power-up or
bus-reset state.

Construction and a VME bus reset leave the same local state, the CSR,
the vector and the retained HBUS state, with the same provenance, and
neither records the entry itself. For the controls the evidence leaves
two candidate states, zero and the driver's set-up word; the controls
they leave carry this entry, which a decision records only when the two
states give it different results (§5.2). Neither state requests an
interrupt, so neither construction nor a bus reset stops a strict run by
itself: collecting the levels for the initial reply of `fe_begin()` or
for a bus reset's reply records nothing (§9.1; `design-frontend.md`
§6.5, §7.2). Both states clear the latches, which therefore carry
nothing from either. The vector and the retained HBUS state lie outside
the CSR and its two states: they carry the entry from construction or
the last bus reset until a write or a transfer replaces them, and the
first result that reads them records it. A soft reset records the entry
at once (§16.1), so what it sets carries nothing.

VME reset applies to every FEBI unit at the access cut, in one commit,
and completes at its stamp (`design-frontend.md` §6.5;
`design-partitions.md` §6.13). The front-end master
serializes it after any preceding cycle; the cancellation rule also
defines a reset presented to a pending transfer in component tests.
An already disconnected slave accepts reset without changing its image.

**Inference `nexus-power-up`.** Construction models the initialized state
that `cmpowerup` leaves, rather than electrical power-up. It supplies R0
routing zero with host ID generated on reads, R1 zero and R2 0xC0000000.
R3 has the exception-disable controls set, clock code 0, zero error,
reset, thermal and spare fields, and idle bit 31 one: its read value is
0x80000924. This is the canonical result of applying the software's
0x7FFF reset/disable write under section 8.3's inferred rules; 0x7FFF is
a command pattern, not the
stored read image (manual §3.3; research survey §16 finding 19).
Contrary evidence for electrical startup is
`test-rev-3-nexus.lisp`, `test-nexus-powerup-state`, line 907: R0 is
zero apart from host bits, R1 is zero, R2[31:8] and R3[30:0] are zero.
`clear-nexus-registers` calls zeros the default values. The constructor
uses software initialization because it presents a powered, initialized
Nexus to the front end, without modeling electrical sequencing
(design §1.4). A FEBI reset does not
rerun that sequence or erase the Nexus software lock.

R0 and R1 carry no provenance from construction: both readings,
`cmpowerup`'s state and the electrical startup the diagnostic expects,
give R0 zero apart from the host bits and R1 zero (manual §3.3), so no
result rests on the inference there. R2 and R3, where the readings
differ, carry `nexus-power-up` until a write replaces them, and a result
that reads them records it. That records what the comparison of §5.2
would. The Nexus registers are read only as whole words, which hold the
bits the readings set differently. Two decisions read part of a
register, and both read such bits: the R3 pulse reads R2's NVRAM
enables, which the electrical reading turns on, and the Nexus
exception's channel contribution reads R3's exception-disable bit, only
while the host's channel error is set (§8.3). Every decision reads R0
through `febi_r0()`, which merges R0's provenance (§8.2).

### 10.2 Disconnected image

The image is generated from the configuration at session start. It fits
the forwarding protocol's image format: up to sixteen ordered
mask/match/value entries and a default word (cm2-qemu
`docs/interop/vme-remote.rst` *The disconnected image*;
`design-frontend.md` §5.2). Its entries mask offsets within a 64 KB block,
so the same entries answer in every unit's block (`design-partitions.md`
§6.13). No EEPROM or other historical data is transmitted in the image.

**Inference `febi-disconnected-image`.** The default read word is zero.
Two entries override it, using offsets relative to the complete window:

| Mask | Match | Value |
|---|---|---|
| 0x0000FC00 | 0x00000000 | 0xF0200000 |
| 0x0000FC00 | 0x00000C00 | 0x00000034 |

CSR reports EEPROM not busy, access error, timeout, parity error and CM
exception, with HBUS and interrupt enables clear. HSTAT reports pending
error, disabled error and CM exception, and no FIFO ready signal. Other
registers and EEPROM read zero. Narrow reads select the same big-endian
lanes as connected reads. Writes and reset complete at their stamp and
change nothing; IACK passes; IRQ and credit are zero.

These values make the driver's clear-before-R0-read find an error after
the read, so it records no host port and skips that interface in its
periodic timer and allocation search (manual §16.2). The driver's
behavior is established; success of this particular immutable image is
an inference that the stop and detach scenarios test. A late-session
Nexus status ioctl must also find the error; a stale successful R0 is
never preserved in the image. Disconnection is not a VME timeout.

The image remains immutable for the rest of the QEMU process. The cm2
stopped-session path selects the same image and never resumes machine
execution. Creating a new session is the route's responsibility
(design D20; `design-frontend.md` §6.4).

### 10.3 Untrusted accesses

Guest loads and stores, register values, configuration and forwarded
messages are untrusted input (CLAUDE.md; design D12). The existing codec,
session and funnel validate frames, units, offsets, widths, sequence and
time. Device decode checks complete word containment before lane shifts
and produces a typed target before any memory access. Nexus port values
are matched against the configured topology, not used to index it first.

Values remain canonical at their register width. Time overflow, an
invalid configuration or exhausted existing machine budget gives a
diagnostic or modeled stop. Reserved control actions follow D7. The
device uses fixed-size state except for sequencer-owned storage and the
architecture's existing trace budget. It adds no sandbox or separate
hardening machinery.

### 10.4 Modeled stops

A stop the FEBI or the Nexus raises for a reason of its own has the
source `CM2_STOP_FEBI` and a reason from one list, whose values are
written in it and never renumbered or reused, because a recording's END
carries the code (design D26; `design-sequencer.md` §7.3, §9):

| Value | Name | Raised by |
|---|---|---|
| 0 | `strict-inference` | strict mode, at a FEBI or Nexus result that rests on an entry the record lacks (§16.1) |
| 1 | `reserved-offset` | an access to a reserved offset (§5.1, U2) |
| 2 | `ucsr2-read` | a read of UCSR2, the CM-1 register (§5.1, U2) |
| 3 | `narrow-hbus` | a D8 or D16 access that would launch an HBUS transfer (§5.1, U13) |
| 4 | `shadow-no-selection` | a shadow access with access selection 0 (§8.2, U14) |
| 5 | `loopback` | a GBUS register or FIFO access while R0 bit 28 is set (§8.4, U8) |
| 6 | `nvram` | an active Nexus NVRAM read or write (§8.3, U4) |
| 7 | `clock-change` | an R3 write that asks for a clock the timing profile refuses (§8.3) |

The list is one X-list in `src/febi/febi.h`, from which the enumeration
and the names are expanded, as the sequencer's list is. A sequencer stop
that reaches the FEBI keeps the sequencer's source and reason: the
`gang-skew` an R0 write raises (§8.2), and every stop a prepared
operation carries, `push-in-reset` and `nvm-access` among them. A stop
the array raises during an advance the FEBI makes keeps the array's. So
this list holds only reasons no other subsystem names, and a stop's code
says whose rule it applies. A failure, such as an array drain that
fails, is no stop of this list: it ends the run with the reason
`CM2_STOP_FAILED` of the source whose operation failed
(`design-sequencer.md` §7.3).

## 11. Verification

### 11.1 Independent fixtures

Register fixtures cite manual §10.2 and name CM-2, Sun VME rev 2 and
Nexus rev 3. Expected offsets and field values are independent literals,
not outputs of the implementation's descriptor table. Historical assets
are supplied explicitly; pure register and FIFO-adapter tests require
none.

| Test group | Evidence or contract |
|---|---|
| Every aligned alias and EEPROM first/last word | Manual §10.2 |
| CSR lane writes, clear/set ties and strict stops | §§5.1-5.2 inferences |
| Live FIFO status versus retained CSR conditions | Manual §10.2 |
| HSTAT output-ready with CM exception | Manual §10.2 |
| Read-only writes, no-op and disabled HBUS | Manual §10.2 |
| R0 host discovery and R1-R3 selection | Manual §§3.3, 16.2 |
| R0 claim breaking and write-port disable | Manual §3.3 |
| Full vector readback, IACK low byte, level changes and PASS | §9; vbutil `_WalkOnesVEC` |
| Soft reset versus bus reset versus UCSR0 reset | §10.1 inferences |
| Disconnected CSR/HSTAT and narrower reads | §10.2 inference |

EEPROM tests cover both ends of each alias range, high-byte provenance,
write-enable and busy behavior, partial lanes and reset preservation.
Nexus tests include absent ports, selection zero, conflicting access
claims, bit-30 claim replacement, R2 bits 15:9, R3 idle bit 31, reset
pulses, unsupported clocks and NVRAM controls. Construction fixtures
distinguish the initialized image from the electrical-startup diagnostic.
EEPROM identity tests compare the bytes hashed with those constructed,
warn on unknown/mismatched hashes, refuse them under strict mode, and
refuse replay and snapshot identity mismatches.

Provenance and recording fixtures, each against an expected record:

- **Control bits.** Provenance planted on each CSR control bit in turn
  reaches every decision that reads the bit: through `febi_decide()`,
  how a transfer ends at its first expiry, parity, the interrupt request
  and disable-on-error; through `febi_control_bits()`, HBUS enable, a
  push's forced parity and the retained parity bit, the BERR of a
  read-only write and of a parity error, the EEPROM write enable and the
  CSR's own read. Disable-on-error clears the HBUS enable only with bits
  18 and 20 both set. The interrupt request records `febi-irq-latched`
  and the latch's provenance for each enabled latch it tests, and
  neither while no enable is set or while the level or the master
  enable forbids a request. The expiry decision gives the master's win
  when D's first tick is not after H's, code 15 against the 204,800 ns
  master timer included, and otherwise the limit in nanoseconds with
  bit 16's choice of BERR.
- **The wait's length.** A unit outside strict mode whose lane 3 still
  carries `febi-local-reset`, its HBUS enabled by a D8 write to lane 1,
  reads an empty output FIFO; its twin takes a D32 CSR write of the
  set-up word in place of the lane-1 write. A word whose candidate lies
  in a tick before code 0's H's first tick completes the read at that
  candidate and records `febi-fifo-wait` alone, nothing of
  `febi-local-reset`, and the twin completes at the same candidate with
  the same word. With none, the read expires at code 0's H and records
  `febi-local-reset`, and the twin expires later, at code 2's H. A strict
  unit given the first unit's state through its saved form (its own D8
  write would stop on `febi-vme-lanes`) stops at the read's first cut on
  `febi-fifo-wait`, the wait's own entry, with nothing changed, so no
  strict wait reaches an acceptance or an expiry. A saved form whose CSR
  holds a control bit set with `febi-local-reset` in its list is
  refused.
- **The reset's two states.** A strict unit fresh from construction
  collects the levels of `fe_begin()`'s initial reply, and then takes a
  CSR write of the set-up word, without a record or a stop. A VME bus
  reset then records nothing and stops nothing, its reply's levels
  included, and leaves every control, the vector and the retained HBUS
  state carrying `febi-local-reset` again. With the controls
  construction or a bus reset leaves, each decision of §5.2 whose two
  states give equal results records nothing: the request with no enable
  written, disable-on-error, bus error on timeout, the EEPROM write
  enable and a CSR read of lane 2. Each whose two states differ records
  `febi-local-reset`, and in strict mode stops before its action: an
  HBUS access before the next CSR write, a CSR read of lane 1 or lane 3,
  and, on a lenient unit, a request whose enable a D8 write to lane 2
  set while lane 3 holds the reset's level and master enable and the
  enabled latch is set. A vector read and a read of the last HBUS data
  record it until a write or a transfer replaces what they read. Each
  case runs after construction and again after a bus reset that follows
  a CSR write of the set-up word. A soft reset records
  `febi-local-reset` at the reset, in strict mode stopping before it
  changes anything, and what it sets carries nothing.
- **Write-one-clear.** A CSR write records `febi-csr-write-one-clear`
  exactly when the two readings leave different latches after the
  write, its soft reset and its sampling. A write whose lanes select
  only latches that are clear and written zero, or held by their
  conditions, records nothing, among them the set-up word written to a
  fresh unit and a one written to the input-empty latch of an empty
  input FIFO, and so does a write that pulses the soft reset, whatever
  latches it selects and writes, which records `febi-local-reset`
  alone. A one written to a clear access-error latch, and a write that
  meets a set latch whose condition has ended, record it.
- **R0.** A freshly created machine's R0 and R1 carry no provenance, so in
  strict mode, once a CSR write of the set-up word has enabled the HBUS
  without a record (§5.2), an R0 write, an R0 read and the route they
  derive complete; a write whose claim `nexus-access-control` decided
  leaves that entry on R0, and the next operation prepared under the
  route records it.
- **Parity events.** With parity forced, an input push raises the
  Nexus parity event, also when the full chips drop its word; a
  register write the FEBI's check suppresses, an R0 and a shadow write
  among them, and an unacknowledged transfer raise none.
- **EEPROM busy.** A read while a write is pending returns the old byte
  and records `febi-eeprom-write`; a read after the commit records only
  what the byte carries.
- **Interrupt levels.** In strict mode, a request whose enabled latch
  rests on an inference the record lacks stops the run at the access or
  yield that collects it, before the reply carries it.
- **Soft reset.** It clears the last HBUS data and its metadata, the
  latches and a pending transfer, and keeps the other controls and the
  vector as written.
- **Saved form.** A state round-trips through `febi_save()` and
  `febi_restore()` byte for byte, with several units sharing one Nexus
  part; each refusal of §5.6, made alone, is refused with its member
  named and the state unchanged; a form whose lists name an identifier
  past the registry's end, list one twice or out of order, or claim more
  identifiers than bytes remain, and a form with a trailing byte, are
  refused.
- **Stop codes.** Each stop of §10.4 is raised by its case and reported
  with source `CM2_STOP_FEBI` and its listed value, and a test names
  every value of the list, so that a renumbering fails.

### 11.2 Completion and abort fixtures

Use a stand-in table of `cm2_seq_port_ops_t` (`design-sequencer.md`
§7.2) whose capacity and output events are explicit, independent of a
specific FIFO implementation; the FEBI's tests build against
`seq_port.h` alone. Test acceptance
at the stamp, just before expiry, at the HBUS limit, at the master
deadline and after it. At either expiry boundary acceptance loses.
Cover H < D, D < H, H == D, and unequal nanosecond expiries sharing a
tick boundary; D wins the shared boundary. Check HBUS completion at H
and master TIMEOUT at D with bit 16 clear and set.

A full-input write completes at its stamp, latches no timeout and
enqueues nothing, even if room appears before the HBUS limit. A write to
the input FIFO of a sequencer in reset stops with `push-in-reset`. An
empty-output read that times out removes nothing even if a word appears
later. Check retained last data, select, dirty, timeout,
disable-on-error, IRQ and completion. Check that unrelated microcode
and array work before the deadline remains. Compare both master and
HBUS expiry with bit 16 clear and set. Native accesses omit D but retain
the finite HBUS bound; replay retains its recorded master's bound. A
stand-in that gives a push an outcome `cm2_seq_outcome_allowed()`
refuses makes `febi_credit()` and `febi_post()` fail with
`CM2_ERR_INTERNAL` rather than return zero credit or a refused post.

Compare a waiting output read with fresh reads at the first stamp where
the producer slot is before the cut, including an integral slot start
and an access inside that slot. Each advance of the wait to a candidate
runs exactly one slot, and a wait over halted cores advances straight to
its expiry. Their data, status and completion agree.
At a slot's start, IACK precedes production; at the next observable
stamp it sees the sampled request. Repeated accesses at one stamp apply
the same slot prefix. A slot that changes FIFO signals and halts still
samples them without another register access.

For an EEPROM event E, access at E-1, E and E+1, including T < E in the
same tick and a slot spanning both. The byte commits at E only. Include
an expiry and EEPROM completion sharing a stamp.

Force parity on an input push and check its stored false `parity_ok`;
check register writes before target commit. A bad-parity output read
with checking on consumes one word and reports its error; a following
read reaches the next word. Repeat with checking off, strict mode and
disable-on-error, including a CM exception disabling HBUS before a
subsequent Nexus access. Check metadata provenance only at its reads.

### 11.3 Differential tests

- Feed the same random access stream to stepping and idle skipping and
  compare every access boundary, including modeled time, state, replies,
  IRQ, credit, provenance, inference records and stops.
- Transform legal posted input writes into synchronous writes at the
  same stamps. Compare machine effects and all common delivery points.
  Exercise faults that revoke acceptance and verify the named posting
  stop and its credit-zero diagnostic replay.
- Run traffic with different stand-in tables satisfying section 7.2,
  with capacities and signal thresholds deliberately distinct. This checks
  that FEBI does not embed a depth, prefetch or threshold assumption.
- Round-trip checked state at delivery points, including EEPROM busy
  state, and compare continuation to an uninterrupted run.

### 11.4 Guest and loader paths

An integration fixture performs FEBI setup, reads host port, claims the
Nexus shadow access, claims the existing sequencer write port, selects
its direct read route and reads its configuration through UCCSA register
mode before any microcode download (manual §§3.3, 10.3, 16.4).

The loader fixture downloads and reads back the selected image through
the same UCCSA/UCCSD route, checking errors per microword. The native
loader uses `design-microword.md`'s image and layout interfaces. Tests
identify routines only through the supplied symbol file
(`design-microword.md` §§5.7, 7.5); this document contains no opcode
mapping. Sequencer start and FIFO execution fixtures belong to the
sequencer design.

The front-end stop, detach, interrupt-wait and bus-timeout scenarios
verify the image and delivery contract (`design-frontend.md` §11).
In particular both a failed initial attach and a late R0 read take the
driver's no-host path without a kernel VME timeout (manual §16.2).
For `fw-stall`, enable HBUS, set time-limit code 0 and read the D32 no-op
register with bit 16 set: it returns BERR at H, before the master timer.
For `fw-febi-timeout`, use code 15: H equals the 600MP deadline and D
wins, giving TIMEOUT exactly 204,800 ns after the stamp.

### 11.5 Fuzzing and sanitizers

Fuzz direct typed accesses and framed traffic through the existing
codec/funnel. Include arbitrary CSR words, EEPROM offsets, Nexus fields,
widths, levels, deadlines, reset and FIFO pressure; pair them with random
microcode. Keep long traffic runs within documented operations; separate
short fuzz cases deliberately hit each named stop and compare its reason
and state. Reset the fixture after an expected stop so it does not end
all coverage at the first diagnostic. Every input yields a bounded
modeled operation, condition or
diagnostic. No guest input reaches the registry's internal invalid-ID
fatal path: inference IDs are device-selected constants.

Run `make check-asan` and `make check-ubsan` on device implementation
changes, and the full suite at major changes (CLAUDE.md; plan Stage 3
criterion 6). Threaded execution tests use the project's TSan gate when
shared state changes. A nontrivial discovered bug receives a regression
fixture that fails before its fix and passes afterward.

## 12. Performance and modeled time

Immediate access allocates nothing and commits once. Posting and idle
skipping have off switches and differential coverage (design §12.1).
The cost-model version names HBUS and EEPROM timing choices. Benchmarks
cover polling, FIFO traffic, waits, IRQ and loading on the primary host,
naming compiler, flags, workload and baseline; front-end responsiveness
uses plan gate FR. `cm2-launcher run -o recording` writes a full-system
recording.

## 13. Portability and compatibility

C17 fixed-width values and explicit endian conversion represent VME
lanes; a host struct is never mapped as guest registers (design §2.1;
docs/style.md). Native and forwarded accesses share device semantics;
native streams omit the quantum and master timer (design §9.3).

## 14. Configuration and dependencies

### 14.1 Format and owned keys

This document owns the configuration syntax and whole-machine key table;
design §9.4 summarizes it. Subsystem documents define their values.
The syntax is ASCII `key value` lines, 64 KB maximum file, 256-byte
maximum line, comments beginning with `#`, decimal numbers without signs
or leading zeros, known keys
only, duplicates refused and cross-field validation. There are no
defaults, and each key appears exactly once. The configuration
describes the CM-2 and its FEBI boards and nothing about the front end
that drives them; the full-system front end's own settings are the
`frontend.` keys of `cm2-launcher`'s configuration (design §9.4,
decision D30; `design-frontend.md` §5.7). Besides a file, `cm2-emu`
takes the same entries as `-s key=value` flags, one per key, each held
to the rules of a file's line by the same per-entry code
(`cm2_config_parse_settings()`, `design-frontend.md` §5.7). A
configuration is named by the SHA-256 of its canonical text, each key
in the key table's order with its value as parsed, so comments,
spacing, the order of a file's lines and the form that gave the
entries do not change the name; recordings and machine snapshots carry
the text, which their readers parse back with the same parser (design
§1.3; `design-snapshot.md` §§5.4, 5.7).

| Key | Required value or constraint |
|---|---|
| `model` | `cm-2`; recognize and refuse `cm-2a` and `cm-200` (design §1.3) |
| `clock-hz` | 7000000; timing defines the clock identity |
| `processors` | 8192, 16384, 32768 or 65536, paired with `sequencers` as one of the machines design §9.4 lists |
| `sequencers` | 1, 2 or 4, paired with `processors` as design §9.4 lists; sequencer x drives section x (`design-partitions.md` §5.1) |
| `memory-bits` | Memory size defined by `design-array.md` §5.5 |
| `chip` | `beta`, `boxer` or `stud`, uniform (`design-array.md` §7.7) |
| `sprint` | `version-1` or `version-2` (design §6) |
| `fpu` | `none`, `wtl3132` or `wtl3164`, uniform (design §6) |
| `io` | `none`, or `framebuffer:B:I`, one framebuffer at backplane B with I/O board number I, as `design-framebuffer.md` §§5.1 and 7.1 accept them for the machine (design §9.4) |
| `microcontroller` | `rev-4` (`design-sequencer.md`) |
| `febi` | `sun-vme-rev-2` |
| `nexus` | `rev-3`; recognize and refuse the other named revisions |
| `febi-units` | 1 to 4; unit u is cabled to Nexus host port u (`design-partitions.md` §5.1) |
| `febi-vme-base` | A24, 64 KB aligned, every unit's block inside A24; documented example 8388608 |
| `febi-vme-am` | 61, supervisor-data A24 (0x3D) |

The base example is manual §10.2. Unit u answers in the 64 KB window at
`base + 65536 * u`. Validate `base % 65536 == 0` and
`base <= 16777216 - 65536 * units` before any addition or narrowing
(`design-partitions.md` §6.13).
A nonmatching modifier is not decoded by this slave; the VME master's
timer handles an unclaimed cycle (`design-frontend.md` decision Q4).
The address-modifier decode is inference `febi-vme-am`: the mappings
and runs establish the cycles used, not every modifier the board can
decode (evidence map §10; research survey §10). Supporting evidence is
`ghidra/vbutil-all.c`, `_TestAmode`: a corrected board must not answer
A32 cycles; it does not establish every accepted modifier.

Revision and topology checks run when the configuration is parsed,
before the machine is built and before `cm2-emu config` prints
anything a front end reads (`design-frontend.md` §7.1), and refuse a
configuration that names no machine of design §9.4. No `febi-timeout`,
`febi-async`, `febi-interrupt-level` or `febi-vector` configuration key
duplicates a guest CSR control. No `febi-eeprom-path` introduces a
default historical path. The VME master's timer is the front-end
machine's: the launcher derives its period from the launcher
configuration's `frontend.machine` and passes it to `cm2-emu serve -E`
for the machine to check HELLO against. The instruction time is the
front-end machine's too: the launcher runs QEMU at its entry's rate,
and the machine only records it (`design-frontend.md` §§5.7, 6.6).

### 14.2 Dependencies

No dependency is added. QEMU is a subprocess of the `cm2-launcher`,
never of `cm2-emu` (design §2.2, decision D30).

## 15. Alternatives considered

Separate client implementations duplicate semantics. A staging FIFO or
reservation duplicates storage and cancellation rules. Pure preparation
and the access cut remove both. Posting takes the normal preparation's
answer, so it needs no control allowlist. Named stops keep unknown
controls visible (design D7); explicit identity avoids guessed NVRAM or
port geometry.

## 16. Inferences, risks and research

### 16.1 Recording and strict mode

Each inference below is an append-only `cm2_inference_t` entry with its
name, owner section, statement and manual evidence in
`src/core/inference.c`. Existing identifiers are never renumbered
(`include/cm2/inference.h`; design D7).

The recorder is `cm2_array_record_inference()`, which first drains the
array's queued bundles, then updates the machine's record through
`cm2_inference_exercise()` at the next cycle to issue and reports the
entry to an attached trace, so the record and a trace see entries in
execution order, as `cm2_array_restore_inference()` does. The array owns
the record and lets nothing read it while a bundle is queued
(`design-array.md` §7.4, invariant I16). Accesses that record at every
occurrence, and so drain the queue at every occurrence, include:

- every HSTAT read, which records `febi-hstat-errors`;
- every UCSR0 read, whose reply carries the sequencer's host provenance
  bit `IO_READY` for bit 15, which records `io-ready-always`
  (`design-framebuffer.md` §7.3; decision D34);
- every reply of a unit with an interrupt source enabled, whose
  interrupt collection records `febi-irq-latched`;
- every answered pop of a gang, which records `nexus-gang-read`
  (`design-partitions.md` §6.3).

Host measurements §16.1 counts these drains in the booted copy loop, and
`design-array.md` §15 says why the recorder drains all the same. A UCSR0
read drains for a reason of its own, whatever the recorder does: when a
member of the read's group sends its section's global lines, the read
samples them at its cut, which needs every bundle issued before it
(`design-partitions.md` §6.6; `design-array.md` §12.1). The recorder's
drain cannot stop, because every bundle that may stop is drained at the
end of its own slot (`design-sequencer.md` §6.14), so a stop met there
fails the array with `CM2_ERR_INTERNAL`. It never stops or advances
time, and may be called on a stopped array while the machine's record
is open (`design-array.md` §7.1).
During active execution the caller checks strict
mode before an inferred action or dependent result; a strict stop occurs
before target mutation and the stopping inference is not exercised.
Other work before the cut remains committed. The sequencer's provenance
is complete in the prepared operation, UCSR0's bit 26 and its
`HALTED_SECTION` included, because the array samples it rests on are
taken at the cut before preparation (`design-sequencer.md` §7.2); a
strict stop the array raises at such a sample ends the access there,
before preparation, as a stopped run. The halt sample of a write that
stops a sequencer comes after the write instead: the sequencer's stop
transition takes it at the write's cut, before any result rests on its
reading, so a strict stop there ends the access as a stopped run with
the write applied (`design-sequencer.md` §6.5, §7.2).

A dependent read records at completion. Inferred stored data and signals
carry provenance until a result uses them. HSTAT and IRQ use exported
signal provenance; retained HBUS fields carry metadata provenance.
Reading HSTAT lanes containing bits 11:8 or 12, or reading retained last
data, records `febi-hbus-metadata` when that field still carries it. Bit
13's retained validity uses the same rule. Reading select also records
`febi-hbus-select`. A local last-data write clears its metadata
provenance. Construction and a VME bus reset mark the state they set
without recording eagerly (§10.1). FIFO words carry only data and parity:
microcode records its production choices, and FEBI records
`febi-parity-policy` before a corrupted push. Credit reads consume no
provenance (§6.5).

**End finalization.** The funnel first fixes the original end reason. If
the session selects the disconnected image, it then calls the
non-stopping recorder for `febi-disconnected-image` at that cut, before
closing the machine record and writing END. This call is permitted after
the machine has stopped, while its record remains open; it never changes
the stop or end reason, including in strict mode. No call is permitted
after record closure. The forwarding slave cannot extend the record.
HELLO image transmission alone records nothing, and an exit selecting
no image records nothing. The session result labels the policy too
(design D20). An attached trace shows the entry after the stop record;
replaying the trace applies such an entry to the machine's record without
resuming the array, so the replay ends with the original stop and the
same record (`design-array.md` §7.1).

Conservative recording is confined to these declared cases: a soft reset
records `febi-local-reset` even if initialization hides the values;
every narrow local access records `febi-vme-lanes`; every EEPROM alias
access at or above 0xA000 records aliasing, including a high-lane-only or
ignored write; image selection records even without another guest read.
All other entries record at their stated dependent read or chosen action.
HBUS issue sets metadata provenance and records no metadata entry.
Cost-model readings, including zero-delay HBUS completion, are identified
by the timing version rather than the inference registry.

### 16.2 Registry and required research

Each entry names a concrete choice above and the work that can replace
or corroborate it. Passing model tests never raises its confidence.

| Name | Owner | Research |
|---|---|---|
| `febi-vme-lanes` | §5.1 | VME FEBI byte-lane decode or narrow-cycle tests |
| `febi-csr-write-one-clear` | §5.2 | CSR drawing; clear/set diagnostic |
| `febi-condition-level` | §5.2 | Latch clock and edge/level equations |
| `febi-hstat-errors` | §5.3 | HSTAT error composition and clear rules |
| `febi-hbus-metadata` | §5.3 | Data/select/parity sampling and polarity |
| `febi-hbus-select` | §5.3 | HBUS decode equations, compare manual §10.1 |
| `febi-eeprom-alias` | §5.5 | Address decode or alias probes (§10.2) |
| `febi-eeprom-high-zero` | §5.5 | Data-lane wiring or high-lane measurements |
| `febi-eeprom-empty-log` | §5.5 | Provenanced factory/service EEPROM dumps |
| `febi-eeprom-write` | §5.5 | Part sheet and busy/enable/reset tests |
| `febi-ififo-full` | §6.2 | A full-input write's completion and conditions on a VME FEBI and Nexus |
| `febi-fifo-wait` | §6.2 | An empty-output read on a VME FEBI and Nexus: a drawing or a timed capture |
| `febi-hbus-dirty` | §6.2 | Access matrix on corrected FEBI hardware |
| `febi-missing-target` | §6.3 | No-op access directions and disabled/absent-route acknowledge |
| `febi-error-response` | §6.3 | Reply data and BERR with bit 16 toggled |
| `febi-parity-policy` | §6.3 | Parity controls, errors and target effects |
| `febi-deadline-abort` | §6.4 | VME abort timing and residual device state |
| `nexus-access-control` | §8.2 | Claim-break and unsuccessful shadow cycles |
| `nexus-nvram-enable` | §8.3 | Enable polarity; R2 storage supported by the rev 3 diagnostic |
| `nexus-r3-storage` | §8.3 | R3 reset/mask/thermal/storage readback |
| `febi-irq-latched` | §9.1 | IRQ/IACK and enable/condition latch logic |
| `febi-local-reset` | §10.1 | Bus/soft reset domains and EEPROM effects |
| `nexus-power-up` | §10.1 | Electrical startup versus software power-up |
| `febi-disconnected-image` | §10.2 | Stop/detach and late-status tests |
| `febi-vme-am` | §14.1 | VME modifier decoder or broader cycle probes |

The single route's signal choices of sections 7.3, 8.2 and 8.3 record
`nexus-signal-path`, the entry `design-partitions.md` §16.2 owns for
every machine, the single route included.

The primary evidence leads are manual §§3.3, 10.1-10.3, 16.2 and 22
questions 6 and 25; their citations lead to ARC611 `sys/cmreg.h`,
`sys/nexus-code.h`, `sys/cm.c`, `etc.sun4/vbutil`, the FEBI definitions,
the Nexus diagnostics and VMEPH. Research survey §16.2 and evidence map
§10 explain the limits of that evidence family.

### 16.3 Unknowns and research boundaries

- **U1: HBUS time-limit unit, acknowledge delay and asynchronous mode.**
  Timing owns a versioned inference for the limit map; find a FEBI/Nexus
  drawing or capture timed cycles (manual §22 question 6). The same find
  settles what the Nexus or FEBI does with a read of an empty output FIFO
  (`febi-fifo-wait`).
- **U2: CM-2 UCSR2 read and reserved offsets.** They stop; read the GBUS
  decode or a diagnostic with these accesses (manual §10.2). The GBUS
  decode PAL U219 makes no strobe for UCSR2's select; whether it
  acknowledges one is in its undrawn equations (SEQSCH sheet 7; research
  survey §31, finding 7).
- **U3: FIFO flag and refill timing.** The sequencer owns them. TMC's 1991
  FIFO tests settle the input capacity (513 words), the UCSR0 flag
  thresholds and the reset of both FIFOs, and expect 513 on the output
  side (research survey §31). The U140,
  U186 and U216 equations would still give the refill timing, a second
  push to a full output FIFO and the Nexus-facing lines (manual §22
  question 14; companion §2.10).
- **U4: Nexus NVRAM contents, capacity decode, timing and active access.**
  Active access stops. Obtain the part identity, schematic, diagnostics
  and a dump with provenance (manual §3.3).
- **U5: Sequencer EEPROM contents, register 3's power-up state and
  access timing.** A write that would drive the EEPROM (a write of
  register 3, or one that sets register 2's bit 11) is the sequencer's
  stop `nvm-access`; a read of register 3 returns the reading's
  0xFFFFFFFF, which assumes nothing about the contents (§6.2;
  `design-sequencer.md` §5.3). Obtain a
  provenanced dump, a real sequencer's register 3 read after power-up,
  and the data sheets of the EEPROM and of its ALS652 registers (manual
  §10.3; companion §6).
- **U6: FEBI factory log.** Zero means the model's empty log only. Obtain
  maintenance EEPROM dumps and identify their board/service history
  (manual §10.2).
- **U7: R2 bits 15:9, R3 bits 30:17 and thermal/error-mask behavior.**
  R2 storage is evidenced by `test-rev-3-nexus.lisp` lines 303 and 896;
  its hardware use is unknown. R3 storage-only and
  normal thermal values are inferred; examine the Nexus drawing and
  register diagnostic (manual §3.3).
- **U8: Exact Nexus diagnostic loopback.** Access is a named stop (§8.4).
  The static reading does not establish its latch/transfer rules.
- **U10: Nonzero-port physical chip offset.** TMC's guess is port times
  processors, or port times 8,192 on board-over-board systems
  (`boot/beta/f6101/boot.lisp` lines 153-160), which cold boot's probe
  replaces; it is not an established wiring rule.
  `docs/design-partitions.md` §6.9 answers it for the model: the array
  starts at physical chip 0, and section x's chips follow section
  x − 1's, which agrees with the guess on every machine of design §9.4.
  The placement rests on `design-array.md`'s `chip-select-decode`; the
  CHIPSEL and QTR PAL equations would settle it (manual §§3.3, 16.4;
  §22 question 15).
- **U12: AT28C17 busy duration and abnormal writes.** The FEBI uses this
  EEPROM part (manual §10.2); timing supplies a versioned duration.
  DATA polling on related parts is a lead, not evidence that this part
  returns the old byte during busy. Its data sheet and busy/enable/reset
  tests settle the electrical behavior.
- **U13: Narrow HBUS accesses.** D8/D16 Nexus, sequencer, FIFO and no-op
  cycles are named stops after permission checks (§5.1). The D16
  read-only-write test does not establish HBUS byte enables
  (`ghidra/vbutil-all.c`, `_test_access_err`, 0x6F20).
- **U14: Shadow selection zero.** Access is a named stop (§8.2); no
  selected R1-R3 register exists and the response is unknown.

The principal integration risks are inferred FIFO-condition latching,
abort residuals, parity-error target effects and disconnected-image
driver behavior. Sections 11.2-11.4 exercise these directly.
Unsupported configurations and unknown control actions fail explicitly;
they are research boundaries, not silent alternate machines.

## 17. References

- [Architecture](design.md): §§1.2-1.3, 2.4, 9, 10.2, 11-12 and 15.
- [Plan](plan.md): Stage 3 deliverables and criteria 5-6; research track.
- [Front-end design](design-frontend.md): §§5.1-5.2, 5.7, 6.5, 7.6,
  11 and decision Q4.
- [Array design](design-array.md): §§6.8, 6.10 and 7.4.
- [Microword design](design-microword.md): §§5.7, 6.4 and 7.5.
- [Panel design](design-panel.md): §§4 and 7.7.
- [Manual](cm2-manual.md): §§3.3, 9.1, 10.1-10.3, 16.2, 16.4, 21-22,
  through the historical citations in those sections.
- [Microcode companion](cm2-manual-microcode.md): §§2.10, 4.7-4.8 and 6.
- [Evidence map](evidence-map.md): §§2, 8-10 and their confidence notes.
- [Research survey](research-survey.md): §§10-11, 16.2 and 24.
- `design-sequencer.md`: the requirements of §7.2 and GBUS register owner.
- `design-timing.md`: the requirements of §7.1 and modeled-time owner.
- `docs/design-partitions.md`: several units (§6.13), the route and gang
  routing (§§5.2, 6.3, 6.4), the answering member and the quarter tag
  (§§5.4, 6.3), section placement (§6.9), and `nexus-signal-path` and
  `nexus-read-arbitration` (§16.2).

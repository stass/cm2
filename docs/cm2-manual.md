# The Connection Machine CM-2: A Reference Manual

This manual explains how the Thinking Machines Connection Machine Model CM-2
works, from first principles down to the microword. It is written for a
reader who has never seen the machine: someone who knows what a CPU,
memory and an instruction are, but not what "bit-serial", "sequencer",
"nanoinstruction" or "virtual processor" mean on this machine.

It is also the behavioral reference for the cm2 emulator. Every factual
statement cites its source. Where the sources are silent, the text says so
and marks its own conclusions as **inferences**. Where nothing is known, it
says **unknown**.

## How to read this manual

- **Part I** explains the ideas behind the machine and gives a tour of the
  whole system. Read it first.
- **Part II** describes the hardware: processors, memory, floating point,
  communication networks, the sequencer, timing, the front-end interface and
  the I/O system.
- **Part III** describes the microcode layer: macroinstructions, IMPs, CMIS,
  and the microcode images that survive. The companion document
  [The CM-2 Microcode](cm2-manual-microcode.md) is the full reference for
  the sequencer and its microword.
- **Part IV** describes the system software on the front end: the device
  driver, attach and boot, timesharing, Paris and the languages.
- **Part V** covers machine variants, open questions and references.

Appendices collect key numbers, an index of which source covers which
topic, the layout of the recovered software, and a glossary.

Three labels qualify statements. *Inference:* marks a conclusion of ours
that no source states. *Unknown:* marks something no source settles.
*Note:* marks a remark about a source: a disagreement within one source
or between sources, a slip in a source, or a limit on what it covers.

The [evidence map](evidence-map.md) lists, for each fact the emulator
rests on, the sources that state and corroborate it, the research record
that checked it and how much weight it bears, and ranks the weakest
points.

### Citation conventions

Citations look like **[TS90 p. 91]**: a source identifier from the
[references](#references) and a **PDF page number** of the scan we used.
Printed page numbers differ; where it matters both are given. A SHA-256
in a reference entry identifies the copy whose pages are cited. A few
sources are cited another way, stated in their reference entry: the
sequencer schematics by sheet, the chip data sheets by the pages of an
extract, and photographs by number. Recovered
software is cited by its path inside the Bitsavers archive, for example
**[ARC611 `sys/cmreg.h`]**. A recovered executable or compiled Lisp file
cited with "static analysis" was read as code, never run; one cited with
"strings", "symbol table" or "field names" was read only for its text or
names ([research methods §4.2](research-methods.md#42-lucid-fasl-files),
[§5](research-methods.md#5-executables)). These artifacts
are proprietary Thinking Machines material; this manual describes what
they show in its own words and
does not reproduce them.

Numbers are decimal unless written `0x...`. "K" means 1,024 processors
(64K = 65,536), as in the original documentation [TS90 p. 12].

---

# Part I. Concepts

## 1. Why the CM-2 looks the way it does

### 1.1 Data parallelism

Most computers process data one item at a time: load an item, operate on
it, store it, move to the next. The Connection Machine was built for
problems where the same operation applies to a huge number of data items at
once: every pixel of an image, every particle in a simulation, every word of
a document collection. Instead of one fast processor visiting each item, the
CM-2 gives each item its own small processor and its own memory, and tells
all of them to perform the same operation at the same moment
[TS90 pp. 12-13]. This style is called **data parallel** computing, and a
machine that broadcasts one instruction stream to many processors is a
**SIMD** machine (single instruction, multiple data).

A CM-2 has up to 65,536 such processors [TS90 p. 12]. They do not fetch
their own instructions. A central controller, the **sequencer**, decodes
commands and broadcasts the resulting low-level instructions to all
processors simultaneously [TS90 p. 89].

### 1.2 Bit-serial processors

Each CM-2 data processor operates on **one bit at a time**. To add two
32-bit numbers it performs 32 one-bit steps, starting at the least
significant bit and carrying from step to step through a one-bit flag
[TS90 p. 91]. This sounds slow, and per processor it is: the 1990 summary
gives about 21 microseconds for a 32-bit add [TS90 p. 93]. But 65,536
processors doing it at once deliver about 2.5 billion 32-bit additions per
second [TS90 p. 93].

*Note:* the two figures disagree, since 65,536 additions every 21
microseconds would be about 3.1 billion a second. The 1987 Technical
Summary's instruction-set summary (section 3.4, in its chapter on the
Paris language) gives two pairs that each agree with their own
arithmetic: a 32-bit move takes about 21 microseconds, 3,000 million
moves a second, and a 32-bit signed add about 26 microseconds, 2,500
million additions a second [TS87 p. 17]; its performance chapter gives
the same two rates [TS87 p. 64]. Its architecture chapter and the 1990
summary pair the add with 21 microseconds and 2,500 million [TS87 p. 25;
TS90 p. 93]. *Inference:* those passages took the move's time for the
add, and a 32-bit add takes about 26 microseconds. A third rate comes from
the 1988 architecture report: 4,300 million 32-bit integer adds a second
[HA88 p. 18], about 15 microseconds per add on 65,536 processors; the
same table gives 8,600 and 17,200 million for 16-bit and 8-bit adds,
exactly in proportion to the width. *Inference:* the figure counts one
CM cycle for each of LOADB, LOADA and STORE at the 6.5 MHz HA88 assumes
elsewhere (section 9.1), about 14.8 microseconds for 32 bits, with no
allowance for decoding, longer STOREs or page changes.

One-bit processors have advantages that motivated the design
[HA88 p. 5]:

- They are tiny. A one-bit arithmetic unit has three one-bit inputs, so any
  function it computes is fully described by an 8-entry truth table. There
  is no carry chain and almost no instruction decoding. Sixteen processors
  fit on one chip.
- Data can have any width. A 5-bit field uses exactly 5 bits of memory and
  5 steps; nothing is wasted on padding to 32 bits.
- Every Boolean operation is equally cheap, so flags, tags and logical
  operations are natural.

Their weakness is anything where each output bit depends on all input bits:
multiplication, division, floating point normalization [HA88 p. 7]. For
those, the CM-2 adds one conventional 32-bit (or 64-bit) floating-point
unit per 32 bit-serial processors, plus a device called a **transposer**
that converts data between the two representations [HA88 p. 1].

### 1.3 Truth-table arithmetic

The heart of a CM-2 processor is a logic element with three input bits and
two output bits. Each output is an arbitrary Boolean function of the three
inputs, specified by an 8-bit truth table: bit *i* of the table is the
output value when the three inputs, read as a 3-bit number, equal *i*
[TS90 p. 91]. One output is written back to memory; the other goes to a
one-bit **flag** register.

Addition shows how this works [TS90 p. 91]. The inputs are a bit of operand
A, a bit of operand B, and the carry flag. The memory output is the sum
(A XOR B XOR carry); the flag output is the carry-out (the majority of the
three inputs). Repeating this for each bit position, carry flag feeding the
next step, adds two numbers of any length. The overflow condition is found
by storing the last carry into a different flag and comparing the last two
carries.

The truth tables are not fixed in the hardware. The sequencer supplies them
as part of every instruction, so the same circuit computes AND, OR, XOR,
comparisons, multiplexing, or any of the 256 possible three-input functions.

### 1.4 Context: conditional execution without branches

Since all processors obey the same instruction stream, a processor cannot
skip an instruction by branching. Instead, every processor has a
**context flag**. When it is 0, the processor still goes through the
motions, but nothing it computes is kept: its memory is rewritten with the
old value and its flag writes are suppressed [HA88 p. 15].
To execute `if (x > 0) y = y + 1` on all processors, the program computes
`x > 0` into the context flag, then performs the add; only processors where
the condition held change `y`.

### 1.5 Virtual processors

Real problems rarely have exactly as many data items as there are
processors. Paris, the CM-2's low-level programming interface, presents
**virtual processors** (VPs): a program asks for as many processors as it
has data items, and each physical processor simulates several of them,
dividing its memory among them and executing each instruction once per
virtual processor [TS90 pp. 79-81]. The ratio of virtual to physical
processors is the **VP ratio**. Virtual processors are a software concept
implemented by microcode loops; the hardware helps in a few places (the
router delivers messages into the correct VP memory region, and the
floating-point path pipelines across VPs) [TS90 pp. 94, 96].

### 1.6 Communication

Processors must exchange data. The 1990 summary names three mechanisms
[TS90 p. 89]; the 1987 summary names two forms of communication, the router and
the NEWS grid [TS87 pp. 9-10]. Scans run over the same wires as these
two; section 7.5 discusses what hardware supports them:

- **Routing.** Any processor can send a message to any other processor. A
  hardware router on every chip forwards messages across a 12-dimensional
  hypercube network, buffering and combining them as needed [TS90 pp. 94-96].
- **NEWS.** Processors arranged in a multi-dimensional grid can pass data to
  their north, east, west or south neighbors (hence "NEWS"), which is much
  faster than general routing [TS90 pp. 96-97].
- **Scanning.** Prefix operations (running sums, maxima, and so on) along
  grid axes, and global reductions, run on special algorithms over the same
  wires [TS90 pp. 97-98].

## 2. The machine at a glance

```text
   Front-end computer (Sun-4 / VAX / Symbolics)
   +--------------------------------------------+
   | user program + Paris library + CM driver    |
   |            FEBI (bus interface)            |
   +---------------------+----------------------+
                         |  registers, FIFOs
                         v
                     +-------+   up to 4 front ends
                     | Nexus |   x up to 4 sections
                     +---+---+
                         |
          +--------------+---------------+   one per section
          |          Sequencer           |
          |  microcode, registers, ALU,  |
          |  scratch RAM, I/O FIFOs      |
          +--------------+---------------+
                         | instruction bus: one nanoinstruction
                         | per cycle, broadcast to every node
     +-------------------+--------------------+
     |  node 0      node 1     ...  node 2047 |   (64K machine)
     |  +------------------------------+      |
     |  | 2 processor chips (16 PEs ea)|      |
     |  | memory (16 data + 6 ECC bits |      |
     |  |   per chip)                  |      |
     |  | SPRINT (FP interface chip)   |      |
     |  | FPU (Weitek), optional       |      |
     |  +------------------------------+      |
     |        router + NEWS on hypercube      |
     +----------------------------------------+
                         |
                 I/O controllers, framebuffers
                 -> CMIO bus -> DataVault, HIPPI, SCSI, VME
```

The pieces, from the user's point of view downward:

1. **The front end.** A conventional computer runs the user's program. All
   scalar code and all control flow execute here. Parallel operations are
   issued to the CM as commands [TS90 p. 12]. Front ends are Sun-4
   workstations with a VMEbus running SunOS, or VAX 8000/6300 systems with a
   VAXBI bus running ULTRIX; earlier, Symbolics 3600 Lisp machines
   [TS90 p. 21; TS87 p. 28].
2. **The FEBI.** The Front-End Bus Interface is a board on the front end's
   I/O bus. Its registers are mapped directly into the user program's
   address space, so issuing a CM command is just a store to a memory
   address [OS88 pp. 5-6].
3. **The Nexus.** A crossbar switch connects up to four front ends to up to
   four sections of the machine in any valid combination [TS87 p. 12].
   Each front end's FEBI reaches it over a bus called the HBUS, and it
   reaches each section's sequencer over a bus called the GBUS (section
   10.2).
4. **The sequencer.** Each section has a microprogrammed controller that
   receives commands ("macroinstructions") from the front end through a
   FIFO, runs microcode to carry them out, and on every cycle broadcasts one
   **nanoinstruction** to all processors in its section [TS90 pp. 89-90].
5. **The parallel processing array.** Processor chips with 16 bit-serial
   processors each, paired with memory, a floating-point interface chip
   (SPRINT) and an optional floating-point unit [TS90 p. 92].
6. **The networks.** Router and NEWS communication over a hypercube of chip
   connections [TS90 pp. 94-97].
7. **The I/O system.** I/O controllers and framebuffers in the backplane,
   connected to the CMIO bus and its storage and network devices
   [TS90 pp. 99-103].

### 2.1 Levels of instructions

The single most important idea for understanding the CM-2 is that there
are **four levels of instructions**, each implemented by the one below:

| Level | Who issues it | Who executes it | Example |
|---|---|---|---|
| Paris operation | user program on the front end (a library call) | Paris library on the front end, which emits macroinstructions | `CM_s_add_2_1L(dest, src, len)` |
| Macroinstruction | Paris library, by writing to the FEBI FIFO | sequencer microcode | "call microcode routine at address X with these arguments" |
| Microinstruction | sequencer's control store | sequencer hardware, one per cycle | a wide word (stored as four 32-bit words) controlling the sequencer ALU, buses, branch logic, and the nanoinstruction it emits |
| Nanoinstruction | sequencer hardware, one per cycle | every processor chip, SPRINT and FPU in the section | LOADA, LOADB, STORE, ROUTE, ... |

[TS90 pp. 89-90, 93, 98; IMP pp. 5-6; ARC611 `uc-assembler`]

Between Paris and macroinstructions sit two documented low-level layers:
**IMPs** (Internal Macroinstruction Procedures), which let the front end
download short sequences of macroinstruction calls into the sequencer and
run them there, and **CMIS** (Connection Machine Instruction Set), a library
of macroinstructions that drive the hardware directly [IMP pp. 5-6;
CMIS p. 7]. Part III describes them.

### 2.2 Sizes

| Configuration | Processors | Processor chips | Nodes (32 PEs) | Sequencers |
|---|---:|---:|---:|---:|
| CM-2a | 4K or 8K | 256 or 512 | 128 or 256 | 1 |
| CM-2 | 16K | 1,024 | 512 | 2 |
| CM-2 | 32K | 2,048 | 1,024 | 2 or 4 |
| CM-2 | 64K | 4,096 | 2,048 | 4 |

[TS90 p. 12; TS87 p. 30]. TS87 gives the sequencer counts for the CM-2
sizes. No source states the CM-2a's; *inference:* it has one, because
TS90 lists the whole machine as the only partition of each CM-2a size,
where the CM-2 sizes have partitions down to 8K or 16K [TS90 p. 23].
The Paris manual lets one user work on a portion of 8,192, 16,384, 32,768
or 65,536 processors of a 16K, 32K or 64K system [PARIS60 p. 23]. A
full machine has 4,096 processor chips, 2,048
floating-point interface chips and 2,048 floating-point execution chips
[TS87 p. 24].

Memory per processor is 64 Kbit (8 KB) in the 1987 configuration
[TS87 p. 24], 256 Kbit in later ones, and up to 128 KB (1 Mbit) by 1990
[TS90 p. 12; CMIS p. 7]. A full 64K machine with 8 KB per processor has
512 MB of array memory [TS87 p. 24].

### 2.3 Vocabulary

A full glossary is in [Appendix D](#appendix-d-glossary). The terms used
throughout:

- **PE** or **data processor**: one bit-serial processor.
- **Processor chip** or **Beta chip**: the custom chip with 16 PEs and one
  router node [CMIS p. 13; TS90 p. 95].
- **Node** or **section** (CMIS usage): two processor chips, their memory,
  one SPRINT chip and an optional FPU; 32 PEs [CMIS p. 7]. (The Technical
  Summary uses "section" for the much larger unit served by one sequencer;
  this manual says **sequencer section** for that and **node** for the
  32-PE unit.)
- **Fieldwise / slicewise**: two ways of storing a number in memory. In
  fieldwise layout all bits of a value belong to one PE, at consecutive bit
  addresses. In slicewise layout a 32-bit memory word of a node holds one
  value for the floating-point unit [CMIS p. 8; P818].
- **Nanocycle** or **microcycle**: one sequencer cycle, during which one
  microinstruction executes and one nanoinstruction is broadcast.
- **Petit cycle**: one round of router operation [TS90 p. 95].

---

# Part II. Hardware

## 3. Physical organization

### 3.1 From chips to machines

The building blocks nest as follows.

| Unit | Contents | Source |
|---|---|---|
| Processor chip ("Beta") | 16 bit-serial PEs, one router node, NEWS/permutation logic, one I/O line | [TS90 pp. 92, 95; TS90 p. 101; CMIS p. 13] |
| Node (CMIS "SPRINT section") | 2 processor chips, memory 32 data bits wide (+12 ECC bits), 1 SPRINT chip, optional FPU chip | [TS90 p. 92; CMIS p. 7] |
| Backplane | 8K PEs (256 nodes), two I/O slots for a CMIOC or framebuffer | [TS90 pp. 100-101, 115] |
| Sequencer section | 8K or 16K PEs controlled by one sequencer; has its own router and NEWS grid | [TS87 pp. 11-12] |
| Machine | up to 4 sequencer sections (64K PEs), the Nexus, up to 4 front ends | [TS87 p. 12] |

### 3.2 Sequencers, ganging and partitions

Each sequencer section is a complete parallel machine. Sections can be
**ganged**: their sequencers then behave as one sequencer, their
routers act as one router, and their NEWS grids join into one grid
[TS87 p. 12]. A user attaches to a **partition**, which is one sequencer
section or a valid ganged combination. The smallest attachable unit is
whatever one sequencer controls [TS87 p. 29]. The permitted partitions are
[TS87 p. 30]:

| Machine | Sequencers | PEs per sequencer | Attachable partitions |
|---|---:|---:|---|
| 16K | 2 | 8K | 8K, 16K |
| 32K | 2 | 16K | 16K, 32K |
| 32K | 4 | 8K | 8K, 16K, 32K |
| 64K | 4 | 16K | 16K, 32K, 64K |

Only TS87 gives the sequencer counts. The 1990 Technical Summary lists
the partitions by machine size alone: its CM-2 rows match the 16K row
and the two four-sequencer rows above, and it has no row for a 32K
machine with two sequencers [TS90 p. 23].

When several sequencers are ganged, each still executes the same microcode;
operations such as "CM direct R/W access" note that in a multi-sequencer
configuration each sequencer receives valid data
[ARC611 `rev-4-uwdefs-ram`, ENC FLD B]. *Inference,* from that note:
ganged sequencers run the same microcode in lockstep, and front-end
writes to the FIFO reach all of them through the Nexus. Two dispatch
cycles check, after every routine, that all sequencers hold the same
registers, a check their source describes as meant for configurations
with several sequencers (companion section 4.4).

Ganged sequencers can still hold different data and branch on it. Cold
boot's chip-offset routine has each sequencer test the word its own
section returns to a READ and take one of two one-word paths; the path
that records nothing is there, by the routine's comments, to keep the
sequencers in step, and both of the routine's conditional branches set
SYNC-CNTL, which forces synchronization with the Nexus clock (companion
section 3.8)
[ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp`,
FIND-UC-CHIP-OFFSET-INTERNAL]. *Unknown:* what keeps ganged sequencers in
step, and what happens when their paths differ in length (section 22,
question 18).

### 3.3 The Nexus

The Nexus is a programmable bidirectional switch between front ends and
sequencers. Under front-end software control it connects any front end to
any section or valid section combination, and can be reconfigured in
seconds; after configuration, data and instructions flow between front end
and sequencers without visible intervention [TS87 p. 12]. Four of the
sixteen CM registers a front end sees control the Nexus [OS88 p. 5]. The Sun
FEBI exposes them as a Nexus status register and a Nexus shadow register
[ARC611 `sys/cmreg.h`], described below. The Nexus supplies the
sequencers' clocks, a high-speed clock and the low-speed clock that is
the CM clock, and their refresh request (section 9.1) [SEQSCH sheets 20,
42], and the documentation of TMC's Nexus code warns that its clock
setter sets the clocks of all the sequencers [ARC61 tape 2, cm-optional
`hardware/nexus/f6100/nexus-code.sbin4`, documentation string]; a
microword bit can force synchronization of the sequencer clock with
the low-speed clock (the "LS-Clock") [ARC611 `rev-4-uwdefs-ram`, SYNC
CNTL]. The memory refresh overhead is 7% "in systems with Rev 2 Nexus
boards" rather than 3.5% [IMP p. 19].
A TMC patent family describes a switch of this kind between several hosts
and several arrays: one write multiplexer per array, one read multiplexer
per host, and a status register holding the host-to-array connections, from
which each multiplexer's select is derived [P627 FIGS. 3-5; P865].
*Inference:* this is the Nexus; the patents do not use the name.

**Registers.** The rev 3 Nexus has four 32-bit registers, R0 to R3. The
host reads and writes R0 directly; it reaches R1, R2 or R3 by first
writing R0's access field with the register number and its own host
number, then using the shadow register [ARC611 `sys/nexus-code.h`,
`sys/cm.c`]. TMC's software calls R1-R3 the shadow registers
[ARC611 cm-required `patch/paris/f6104/nexus-clock-patch.lisp`].

| Register | Bits | Contents |
|---|---|---|
| R0 | 31 | channel error, as the driver's header and the Nexus diagnostic name it (read only): by the documentation string of TMC's Nexus code, a parity error on this host's HBUS |
| | 30:29 | the HBUS port, 0-3, this host is connected to (read only); writing 1 to bit 30 breaks a claim on the access field (below) |
| | 28 | diagnostic mode: the Nexus diagnostic sets it to read GBUS data back to the host [`test-rev-3-nexus.lisp`] |
| | 27:26, 25:24 | access field: the register R1-R3 to reach, and the host claiming the access |
| | 23:12 | one 3-bit read port per host n at bit 12 + 3n: the sequencer the host reads (bits 1:0) and a "direct" bit (bit 2) |
| | 11:0 | one 3-bit write port per sequencer x at bit 3x: the host whose writes reach it (bits 1:0) and a disable bit (bit 2) |
| R1 | 31:0 | storage with no hardware function; the software keeps the Nexus lock here, 0 when free and n + 1 when host n holds it |
| R2 | 31, 30 | output and chip enable of the Nexus's NVRAM (*inference:* active low) |
| | 29:16, 8, 7:0 | NVRAM address, write enable, data |
| | 15:9 | read/write storage with no known use (rev 3) |
| R3 | 3n, 3n + 1, 3n + 2 | for host n: HBUS parity error, its reset, Nexus-exception disable |
| | 12, 13, 14 | thermal warnings: transceiver 2, transceiver 1, the Nexus |
| | 16:15 | clock select (section 9.1) |
| | 31 | NVRAM write: writing 1, with the NVRAM selected and its write enable (R2 bit 8) set, starts a write; reads 0 while the write is in progress and 1 when idle (what writing 1 does otherwise: below) |

[ARC611 `sys/nexus-code.h`; ARC61 tape 2, cm-optional
`hardware/nexus/diagnostics/f6100/test-rev-3-nexus.lisp`,
`hardware/nexus/f6100/nexus-code.sbin4`, documentation strings; research
survey §16, findings 16-19, and §26, findings 2 and 7.] When the driver
finds R0's channel error set
on resetting an interface, it resets this host's HBUS parity error in R3
(section 16.2) [ARC611 `sys/cm.c`]. While R0's access field names
another host, a host's write to R0 does not take effect; a host breaks
another's claim by writing bit 30 [ARC61 tape 2, cm-optional
`hardware/nexus/diagnostics/f6100/test-rev-3-nexus.lisp`; ARC611
`sys/cm.c`]. The driver's header describes the bit as acting when
written, and the driver's own R0 writer, like several of the
diagnostic's, writes it as 0 except when breaking a claim. Neither
program does so everywhere: a driver request writes a caller's word to
R0 unchanged, and the diagnostic's GBUS tests write R0 back as read, so
from hosts 2 and 3, whose port number has bit 30 set, they write the bit
as 1, each test having first written the access field as 0 [ARC611 `sys/nexus-code.h`, `sys/cm.c`,
`wnr0`, `CM_SET_NSTAT`; `test-rev-3-nexus.lisp`, `test-write-read-gbus`,
`test-disable-bit`, `test-gbus-crosstalk`]. *Inference:* if those
tests pass from hosts 2 and 3, a write with bit 30 and no claim in force
takes effect in its other fields.

*Note:* the sources disagree, weakly, about one case: a write that
carries bit 30 and a nonzero access field while another host holds a
claim. When another host's claim has defeated two attempts to select a
register, the driver writes bit 30 together with its own claim in the
access field and then checks that its own claim reads back, so on that
path it expects one write to break the claim and install its own. When
it changes only port fields, it writes the other host's claim back as
read with bit 30, and its check ignores the access field [ARC611
`sys/cm.c`, `cm_write_nexstat`, `rnr123`, `wnr123`, `UCCSet_Grab`,
`UCCSet_Free`]. The diagnostic's routine for clearing a claim writes R0
back as read, the other host's claim included, with bit 30 set; that it
clears the claim rests on its name alone, since its only caller, a
lockout test that is in no test list and that nothing calls, never reads
R0 after it [`test-rev-3-nexus.lisp`, `clear-nexus-busy-bits`,
`test-nexus-register-lockout`]. *Unknown:* whether the access field
written with bit 30 ends as written or clear. If as written, the
driver's override succeeds and the diagnostic's routine clears nothing;
if clear, the routine works as named and the driver's override breaks
the claim but fails its own check, so that access fails and a later one
succeeds [research survey §26, finding 8].

The lock in R1 uses its low three bits. A front end takes it
through a driver request. The user program asks only when the lock is
free, already its own, or held by a host that does not answer a network
ping, which it treats as down; the driver writes the new holder's number
plus 1 and resets the interface. The scheme depends on the Nexus never
accepting writes to R1 from two hosts at once [ARC611 `sys/cmioctl.h`,
`sys/cm.c`]. According to the
documentation string of TMC's Nexus code,
without the direct bit the sequencers decide which of a host's sequencers it
reads, and with it the host reads the sequencer its field names, which
software uses to read each sequencer of a gang in turn [ARC61 tape 2,
cm-optional `hardware/nexus/f6100/nexus-code.sbin4`, documentation string].

**Reaching one sequencer of a gang.** The 1991 loader reads one member
of a gang by pointing its own read port at that sequencer with the
direct bit. It writes one member by naming its own host in that
member's write port and moving the other members' write ports to a host
number no front end uses, with the disable bit set; once done it writes
R0's 24 port bits back as it found them, which joins the gang again.
Cold boot writes sequencer register 2 to each member this way
(section 16.4). Attaching sets both kinds of port: the attach routine,
which `cmattach` and the cold-boot program share, points the host's read
port at each requested sequencer from the highest down, with the direct
bit only when one sequencer is requested, so the field ends naming the
lowest member; it then names the host in each requested write port, and
moves any other port that named the host to an unused host with the
disable bit set [ARC611 `etc.sun4/coldboot-paris` and
`bin.sun4/cmattach`, static analysis; research survey §52, findings 1-6].
The driver's own claim of sequencers instead leaves the OR of their
numbers in the read port, also without the direct bit [ARC611
`sys/cm.c`, `UCCSet_Grab`]. *Inference,* from that disagreement:
without the direct bit the Nexus ignores the read port's sequencer field
[research survey §52, finding 14].

**A read without the direct bit.** Each sequencer board stores a 2-bit
value, QTR, beside the upper half of every word it loads into its output
FIFO, and returns it with the word. Its QTR PAL drives QTR and two lines
named MEM QTR, which go to the backplane connector beside the FIFO lines
that go to the Nexus; among its inputs are a delayed copy of chip-select
bits 11:8, register 2's sequencer ID and board configuration, and the
oldest word's QTR, which the FIFO returns (section 5.8) [SEQSCH sheets
3, 6, 34, 42; research survey §52.1]. Which inputs each output depends
on is not drawn. *Inference:* QTR is a tag naming the section that holds
the chip or board the word was read from, MEM QTR carries the oldest
word's tag, and without the direct bit the Nexus returns the word of the
sequencer whose section the tag names. The 1991 cold boot sizes a ganged
machine through reads without the direct bit, of chips and boards that
only one section holds (section 16.4, steps 5 and 8): under this reading
a gang of four 16K sequencers sizes as 64K, as it would under any rule
that returns the holding section's value, such as an AND of the members'
words; if the lowest member always answered, it would size as 16K, with
only a warning that the probed size differs from the configured one
[research survey §52, findings 11, 12 and 16]. The sizing thus needs the
holder's value, which the tag is the drawn way to select, but does not
single out the tag. *Unknown:* the Nexus's logic for these reads, and
which member answers a register read without the direct bit. The
members' registers can differ, as register 2's sequencer IDs do, and the
1991 loader reads a gang's registers member by member, with the direct
bit, where they can; the driver's time-sharing suspend polls a gang's
status register 0 and reads its UCCSA without the direct bit, and
decides on their time-sharing bits and address [ARC611 `sys/cm.c`,
`cmioctl_helper`; research survey §52.1, finding 24], which members in
lockstep share (*inference*).

The read and write ports match the patents' multiplexers, each driven by a
2-bit select plus a third line [P627 FIG. 5, col. 7]. Writing 0x7FFF to
R3 resets and disables every error. At power-up the software clears R0
and R1, powers the NVRAM down, resets the errors and sets the clock
[ARC611 cm-required
`patch/paris/f6104/nexus-clock-patch.lisp`].

On a rev 3 Nexus the diagnostic's walk of R2 requires bits 29:9 and 7:0
to read back what was written, leaving bits 31, 30 and 8 untested, and
its NVRAM write carries bits 15:9 over from the value it reads; nothing
gives those seven bits a function. Its NVRAM routines treat R3 bit 31 at
0 as busy, refusing to write, start a write by writing the bit as 1 and
then wait for it to read 1 again; a clock setter left commented out in
the same file removes bit 31 from a value it has read before writing it
back, and the driver's error reset keeps only exception-disable and
clock bits, of the disables those of hosts 0-2, a slip that drops host
3's [`test-rev-3-nexus.lisp`, `TEST-WRITE-READ-NEXUS-REGISTER-2`,
`write-nexus-nvram`; ARC611 `sys/cm.c`, `reset_nexus`; research survey
§16, finding 25]. The diagnostic's helpers for the error bits, however,
write R3 back as read, so with the NVRAM idle they write bit 31 as 1,
and its listed reset test does so on every run, just after writing R2
as 0, that is with the write enable clear
[`test-rev-3-nexus.lisp`, `reset-nexus-error`, `clear-nexus-registers`,
`test-reset-status-register`]. *Inference:* writing bit 31 as 1 while
the write enable is clear, or the NVRAM deselected, does nothing; no
source states it [research survey §26, finding 7]. The same
routines read the NVRAM by writing the address with R2 bits 31 and 30
both 0 and taking the byte from bits 7:0, and write it with bit 31 set,
bit 30 clear and the write enable set, then set both bits again, which
fits the inference that the two enables are active low
[`test-rev-3-nexus.lisp`, `read-nexus-nvram`, `write-nexus-nvram`;
research survey §26, findings 2 and 7].

The diagnostic states what it expects to find at power-up, which it
calls the cleared state: R0 zero apart from the host port, R1 zero, R2
bits 31:8 zero and R3 bits 30:0 zero; it does not examine R2's data byte
or R3 bit 31, and its routine that sets the registers to their default
values writes zeros [`test-rev-3-nexus.lisp`, `test-nexus-powerup-state`,
`clear-nexus-registers`]. *Note:* the test compares the registers as it
finds them and nothing in the archives calls it, so this is TMC's
expectation, not a measurement [research survey §26, finding 6].
*Inference:* if the machine powers up so, every host's Nexus exception
is enabled and the clock is at code 0 until software writes R3, and,
with the active-low reading, the NVRAM is selected with its output
enabled until software writes R2.
*Unknown:* R3 bits 30:17 and R2 bits 15:9, which are read/write storage
with no known use; the NVRAM's timing and contents; the Nexus's logic
for a read without the direct bit (above); what else a write of bit 30
changes; what a write of R3 bit 31 as 1 does with the write enable
clear.

### 3.4 Front ends

A machine has one to four front ends, possibly of different types
[TS90 pp. 21-22]. A VAX front end can hold up to four FEBIs, so up to four
users of one VAX can run CM programs at once; a Symbolics front end holds
one [TS87 pp. 30-31]. The FEBI on a Sun-4 is a VMEbus board
[TS90 p. 21; ARC611 `sys/cmreg.h`]. Sun front ends included the Sun 4/600
series, supported from CMOST 6.1.1 on [RN611 p. 8]: the same release
notes disable one FEBI diagnostic, the VME FEBI illegal-operations test,
on those systems because the VMEbus timeouts it provokes cannot be
handled safely there [RN611 p. 13]. TMC's technical bulletin of March
1992 requires the "Rev A7 VBI" board in a Sun 600-series front end,
without which the system panics at startup or later. On such a front
end it tells the installer to install 6.1 without its driver, then the
6.1.1 patches, then to run `install-sun4-driver` from the 6.1.1 patch
tree [TB92 p. 1; II611 p. 3]. *Inference:* "VBI" is TMC's name for the
VME FEBI board. The diagnostic whose test 19 RN611 calls the VMEFEBI
illegal-operations test is named `vbutil`, and its "vb" matches the
"VB" of VBI [RN611 p. 13]; TMC's 6.1.2 restrictions count VBIs in a
front end, as boards are counted [BUG612 TMCaa01724; research survey
§37]. The Sun-4/630,
4/670 and 4/690 are sun4m machines [SUNOS414 sun4m `GENERIC`], and Sun's
porting guide describes the SPARCsystem 600MP as a sun4m multiprocessor
that supports both SBus and VMEbus devices [S4MPG pp. 1-2]. The driver's
installation files include replacement kernel files for sun4, sun4c and,
for SunOS 4.1.2, sun4m kernels, but a kernel configuration entry only for
sun4 [ARC612 `sys/`].

## 4. The data processor

### 4.1 Structure

Each of the 16 PEs on a processor chip has [TS87 p. 24; TS90 p. 91;
CMIS pp. 7-8, 12]:

- an **ALU**: a logic element with three one-bit inputs and two one-bit
  outputs, each output defined by an 8-bit truth table;
- three **latches**, A, B and C, which hold bits read from memory;
- four **flags**: one-bit registers conventionally named TEST, OVERFLOW,
  CARRY and CONTEXT. Any flag can serve as the read flag, the write flag or
  the condition flag of an operation. A fifth selector, **ZERO** (also
  called **SINK**), reads as 0 and discards writes;
- interfaces to memory, the router, the NEWS logic and the I/O line.

The Beta chip specification gives each processor four general read/write
flags and four special-purpose ones, one of which reads as zero and ignores
writes [BETA p. 5]. The 1991 chip definitions number them: 0 CARRY, 1
CONTEXT, 2 TEST, 3 OVERFLOW, 4 and 5 reserved, 6 the router's
request/grant flag (Com-E), 7 ZERO, also called SINK; every 3-bit flag
field of a nanoinstruction uses this one numbering [ARC61 tape 2,
cm-optional `defs/beta/f6101/chip-specification.sbin4`,
`beta-chip-instructions.sbin4`; research survey §16, finding 49]. These
are the numbers the 1991 software was built with, and they fit BETA's
layout of the flag table.

BETA's table marks flags 4 and 5 not writable and says that the effect
of writing a flag that is not writable is undefined and reserved for
future expansion [BETA p. 5]; the 1991 definitions count four writable
flags of the eight [ARC61 tape 2, cm-optional
`defs/beta/f6101/constant.lisp`]. The 1991 software writes them all the
same. No read of either is known: no LOADA or LOADB word of the 6.1.04
image names flag 4 or 5 in its literal, and the 143 such words that
XOR the Y bus into their instruction, and so take their flag from data,
were not followed (research survey §61, finding 5). The writes:

- TMC's chip test, written in 1990, writes all ones and then all zeros
  into each of flags 4 to 7 with a LOADB, LOADA and STORE whose
  condition is 1 in every processor. After each write it requires each
  of flags 0 to 3 to hold the value it held before, and it gives no
  expected value for flags 4 to 7, which it does not read [ARC61 tape 2,
  cm-optional `diagnostics/chip/f6102/contract-flagtest.sbin4`, static
  analysis; `paris/hardware/common/f6101/common-ucode-interface.lisp`;
  research survey §61, findings 3-4].
- The 6.1.04 microcode's PHYSICAL-OFFCHIP-SWAP-ALWAYS, a cube swap that
  spreads and *Lisp's many-collisions get use, hands its cube dimension
  to the NEWS routine it calls in the place where that routine takes a
  mask its STOREs XOR into their instruction. Those STOREs therefore
  write a 0, with the condition 1 everywhere, into flag 7 XOR (the
  dimension AND 7): flag 5 or 4 for a dimension of 2 or 3, and of 10 or
  11 on a machine of 2,048 chips or more; flag 6 for dimension 1 or 9;
  flags 3 to 0 for dimensions 4 to 7. Dimensions 8 to 11 also set a bit
  of the instruction that BETA says must be 0 [BETA p. 7; ARC611 `microcode-cm2/paris-ucode.cs`;
  ARC61 tape 2, cm-optional `paris/hardware/news-scan/f6100/scan-news-uc.lisp`,
  `news-uc.lisp`; research survey §61, findings 1-2]. Paris keeps its
  flags in memory and loads them into the chip's flags when it needs
  them (section 4.4) [CMIS p. 13].

*Inference:* a write of flag 4 or 5 changes nothing the software can
see. TMC's chip test requires it of flags 0 to 3 on every chip it
passes; what else such a write might touch, and what a read of either
flag returns, no source says. BETA's pin table lists the I/O pin in a
LOADB as an input for the flag read, which may be what one of the two
reads [BETA p. 29].

The CMIS manual's diagram of the chip shows memory loading the B latch on
Load B and both the A and C latches on Load A, a path labelled Rug-W-A
from memory into the C latch, and a Load I path into the A latch alone.
The A and B latches and the read flag feed the ALU, the carry output goes
to the write flag, and a multiplexer steered by the context flag that
Load B reads stores either the sum output or the C latch to memory. The
flag file holds Test, Overflow, Carry, Context and a constant 0
[CMIS p. 12]. The diagram draws no RUG registers; RUG is a small set of
registers inside the chip reached by the RUG nanoinstruction (section
4.3). HA88's drawing of a processor also has a box labelled C, but it is
loaded from the flags and drives the ALU's context input [HA88 p. 8];
*inference:* it is the condition latch that LOADB loads (section 4.2),
not the C latch.

### 4.2 The basic ALU cycle

The basic operation reads two memory bits and one flag, computes two
results, and writes one result to memory and the other to a flag, all
conditional on the context flag [TS90 p. 91]. The memory can perform one
read or one write per cycle, so the operation takes three nanoinstructions
[TS90 p. 93; CMIS pp. 8, 14]:

| Nanoinstruction | Memory | Latches | Flags | Truth table |
|---|---|---|---|---|
| **LOADA** | read the bit at address A | A latch and C latch receive the bit | the **read flag** is read as the third ALU input | the CARRY function is latched |
| **LOADB** | read the bit at address B | B latch receives the bit | the **condition flag** is read (optionally inverted) | the SUM function is latched |
| **STORE** | write the bit at the store address | | the CARRY output is written to the **write flag** | |

On STORE, a PE whose condition is true writes the SUM output to memory and
the CARRY output to the write flag. A PE whose condition is false writes the
**C latch** (the original value read by LOADA) back to memory and does not
write its flag, so its state is unchanged [CMIS pp. 8, 14; HA88 p. 15].

*Inference:* flag 6, the router's request/grant flag, is an exception. A
write of flag 6 strobes the bit the last LOADB read into the router's
request latch [BETA p. 5], and it does so in every PE, whatever its
condition. The 1991 send writes flag 6 with STOREs whose condition
flag is the test flag, which the send's set-up has cleared in
every PE, so under a conditional write no send could ever request a
message; the 6.1.04 microcode does the same, every one of its writes of
flag 6 in a recorded send finding the condition false in every PE
[ARC61 tape 2, cm-optional `paris/hardware/router/f6102/router-uc.lisp`;
research survey §48, findings 1 to 3]. BETA also says some route
operations may load the request latch [BETA p. 15] (section 7.2,
*Unknown*). The send's choice of write flag tells against a request
made that way: only its two microinstructions that inject write flag
6, and all the others write the sink flag, which matters only if the
write is what loads the latch [research survey §48, finding 3].

Two consequences follow, and the CMIS manual spells both out:

- Because C is loaded from the A address, a conditional operation must store
  back to the A address to leave deselected PEs unchanged. A three-address
  operation that stores to a third address C would copy the A operand into C
  on deselected PEs [CMIS p. 17].
- To make a three-address operation truly conditional, an extra cycle loads
  the C latch with the old contents of the destination (the RUG-W-A
  nanoinstruction) before the STORE. CMIS calls this sequence
  LOADB/LOADA/RUG-W-A/STORE [CMIS p. 18].

### 4.3 The nanoinstruction set

Every cycle the sequencer drives the instruction bus with a 3-bit **CM
opcode**, a 16-bit instruction field INSTR<15:0> with a parity bit, a
memory address, and other control lines [ARC611 `rev-4-uwdefs-ram`]. The
Beta chip specification defines the opcodes and the meaning of each
instruction bit for each of them [BETA pp. 7-10], and the microcode
assembler's definitions name the same opcodes and fields
[ARC611 `mop/beta/f5300/beta-instr`; CMIS pp. 14-19], at the same bit
positions [ARC61 tape 2, cm-optional
`defs/beta/f6101/beta-chip-instructions.sbin4`,
`beta-chip-rug-instructions.sbin4`]:

| Code | Opcode | Effect |
|---:|---|---|
| 0 | NOP | no PE operation |
| 1 | LOADA | see section 4.2. With the `bsel` bit set, the B latch is also loaded: from the router's data bus when the Which-Dims-Send field of the chip's Cube-Control RUG register holds 19, the value used for routing, and otherwise from the cube-in latches, which hold bits received over the cube wires [BETA pp. 7, 16, 23] |
| 2 | LOADB | see section 4.2 |
| 3 | STORE | see section 4.2; also latches the chip's global signal, the NOR over its 16 processors of (condition latch AND carry out), which BETA's cycle description shortens to the NOR of the carries (section 7.6) [BETA pp. 8, 16] |
| 4 | READ | no state change; a selected chip returns the unpermuted data read from memory on its instruction pins |
| 5 | LOADI | loads the A latch from the instruction pins and the C latch from memory, forces the sum table to pass A, and sets the condition latch from the chip-select pin [BETA p. 8]; CMIS uses it to supply constant operand bits [CMIS p. 19], and its text differs on the C latch (below) |
| 6 | ROUTE | one step of router operation (section 7.2). Its `odd` bit picks a half of the memory pins for each direction: with `odd` 1 the RBP latch, which feeds the router, loads from pins 8-15, and pins 0-7 are driven from the RBO latch, which holds the router's output; with `odd` 0 the halves swap. A ROUTE always runs in parity mode [BETA pp. 8-9] |
| 7 | RUG | moves data between the latches and the chip's RUG registers; named variants RUG-R-C, RUG-R-A, RUG-W-C, RUG-W-A, RUG-NEWS, RUG-CUBE |

[BETA pp. 7-9]. Which instruction bits each cycle uses, and for what, is
companion section
[3.11](cm2-manual-microcode.md#311-array-fields-and-the-nanoinstruction).
The microword's opcode codes are the same numbers [rev-4-uwdefs, CM-OP-SF].

BETA marks the instruction bits that LOADA, LOADB, STORE and RUG leave
unused "must be 0": I14:12 in LOADA and LOADB, I6:3 and I14:12 in STORE, and
I3 and I14:9 in RUG. LOADI and ROUTE use all 16 bits, NOP's bits are
don't-care, and in a READ the instruction pins are high-impedance, since a
selected chip drives them [BETA pp. 7-8]. *Note:* the 1991 microcode breaks
the rule in 73 words of the 6.1.04 image, LOADA, LOADB, STORE and RUG words
that also issue the SPRINT operation SOP and write memory. *Inference:* the
SPRINT chips take their controls from the same 16 instruction bits, and the
bits set are SOP controls that the processor-chip cycle does not use.
*Unknown:* whether the processor chips ignore them (research survey §19).

The CMIS manual's text gives LOADI differently: it loads the constant into
both the A and the C latch [CMIS pp. 8, 19], although its own drawing takes
the Load I path to the A latch alone [CMIS p. 12]. BETA loads C from
memory, and its sequence notes say the same [BETA pp. 8, 12]; this manual
follows BETA. *Inference:* only BETA's version lets the constant-operand
sequence, which CMIS offers for conditional operations [CMIS p. 19], leave
deselected processors unchanged. TMC's 1991 microcode follows BETA too: a
routine that writes a mask into one processor issues a LOADI at the
address of a slice of zeros and then a STORE at another address, and its
comments count on the deselected chips writing back the zeros that the
LOADI put in C [ARC61 tape 2, cm-optional `cmis/uc/f6101/mi-read-write.lisp`,
CMIS-SELECT-PROCESSOR-INTERNAL]. *Unknown:* which version the chips
implement. BETA, CMIS and the routine's comments are all TMC's
statements, and no file of ARC611's run-time libraries, programs and microcode
directories, or of tape 2's cm-optional tree, names that routine except
where it is defined [research survey §30, finding 2]; a call would make
the product depend on BETA's version (section 22, question 19). A second routine leans the same way. The
slice write CMIS-WRITE-CHIP-SLICE-%P3-%A3 issues a LOADI and a STORE
with one chip selected (section 14.3). The CMIS manual says it writes
only the section named [CMIS p. 21]. The shipped library of FPU
utilities, one of those the Paris runtime opens (section 13.6), holds an
IMP that runs it [ARC611 `microcode-cm2/fpu-utility-imps.ilb`; ARC61
tape 2, cm-optional `cmis/uc/f6101/mi-read-write.lisp`; research survey
§28, finding 7]. TMC's Lisp host software calls that IMP through
U-WRITE-SLICE, a function its IMP package exports [ARC61 tape 2,
cm-optional `imps/f6102/memory-accessors.lisp`,
`memory-accessor-imps.lisp`]. *Inference:* the other chips keep their
memory only if their LOADI loaded C from memory, BETA's version. This
too is evidence from TMC's software design, not a measurement, and
which programs call U-WRITE-SLICE or run the IMP in normal operation is
not recorded.

A cycle runs its memory access in parity mode instead of ECC mode when its
`pmode` bit or the Parity-p bit of the chip's RUG status register is set.
LOADA, LOADB, STORE and RUG carry `pmode`; READ and LOADI have none and
follow Parity-p alone; ROUTE always runs in parity mode [BETA pp. 7-9, 16;
CMIS p. 14]. *Note:* BETA's parity section names only Parity-p and ROUTE
[BETA p. 21]; the cycle definitions add `pmode`. The change log at the
head of the specification gives parity mode as a way to run partly
compatible with the earlier Alpha chips [BETA p. 2] (section 18). The
log of the Beta chip's first checkout notes, as a possible chip problem,
a route cycle that gets a parity error in ECC mode and works in parity
mode [BETA-NB p. 64]. *Note:* the entry runs a route cycle in ECC mode,
which the rule above does not allow, but it does not say whether the
test or the chip was at fault, so it bears on the rule without deciding
it.

Every nanoinstruction except NOP (and READ; see the note) carries an even
parity bit, I16, over I0-I15 [BETA p. 7]. *Note:* the same page's cycle
table marks all the instruction pins, I16 included, high-impedance in READ.
The parity section is not consistent either: its opening sentence exempts
from instruction parity only NOP and an unselected READ, while its
paragraph on instruction parity errors checks every cycle except READ and
NOP [BETA pp. 7, 21].

The microword's write-enable control, which is not part of the
nanoinstruction, drives two memory write enables, WE HI and WE LO: it can
assert both, or one of them on alternate cycles as an "odd" flip-flop
directs [ARC611 `rev-4-uwdefs-ram`, WE CNTL; SEQSCH sheet 29]. *Inference:*
WE LO covers memory pins 0-7 and WE HI pins 8-15 of every chip, not one chip
of a node each. A ROUTE, whose `odd` bit comes from the same flip-flop
(section 8.4), drives pins 0-7 when `odd` is 1 and pins 8-15 when it is 0
(ROUTE row above) [BETA p. 9]; the setting that asserts WE LO on odd cycles
is the one the 1991 microcode gives 294 of its 298 ROUTE words (research
survey §19); and a node's 32-bit word spans both of its chips (section 5.2).
The March 1987 microcontroller definition calls WE HI and WE LO the write
enables of the memory's high and low bytes [DEF5 p. 11]. The log of the
Beta chip's first checkout records that a test named
TEST-WRITE-READ-WELO-WEHI cannot work in ECC mode and was changed to
force parity mode [BETA-NB p. 68]. *Inference:* the test writes with the
byte enables apart, and a write of half a word cannot keep the word's
check bits right.

**Truth tables.** Each 8-bit table is indexed by 4A + 2B + F, with A the
high index bit, B the middle and the flag F the low; table bit n is the
output for index n. The specification's example gives A AND B as binary
11000000 [BETA pp. 4-5]. The sum of an add, A XOR B XOR F, is therefore
0x96, and its carry, the majority of A, B and F, is 0xE8 (companion
section [3.11](cm2-manual-microcode.md#311-array-fields-and-the-nanoinstruction)).

The specification also defines the RUG registers [BETA pp. 15-18]; among
them, address 30 is illegal, so that writing it signals an error and reading
it gives zeros, and address 31 is a sink that ignores writes [BETA
pp. 17-18]. It also defines the flipper [BETA pp. 19-20], which section 7.3
describes; parity and ECC [BETA pp. 21-22], which section 5.5 summarizes;
and the cube and NEWS controls [BETA pp. 23-25], which section 7 draws on
without restating them. The 1991 definitions that the microcode was
assembled with agree with this revision (revision 139, January 1987)
wherever they were compared: the opcode numbers, every field's position and
width, the RUG bit senses, the flag numbers and the truth-table index order
(research survey §16, finding 49); the RUG register map, the flipper's
control bits, the ECC code, the cube encodings and the pinout (research
survey §19). The RUG map agrees field by field with sizes given as named
constants, but the 1991 values of those constants are the Beta kind's router
sizes, 5 buffers, 4 injectors and 4 combining buffers, where BETA's comments
give 7 buffers and 6 injectors (sections 7.2, 18). The 1991 table of named
flipper settings gives seven of the names other permutations (section 7.3).
*Unknown:* whether the chips that ran the 1991 microcode follow the
specification in every detail; the definitions record what the software
assumed, not a measurement of the chips.

How the 16-bit INSTR field is built is known from the sequencer side
[ARC611 `rev-4-uwdefs-ram`]: INSTR<3:0> comes from a 4-bit FLAG literal,
INSTR<11:4> from an 8-bit ALU literal (the truth table), INSTR<14:12>
from a PMODE literal, and INSTR<15> from PMODE or, under a condition the
documentation calls "OP6", the odd flip-flop (*inference:* in ROUTE
cycles; section 8.4). Each literal can instead be XORed with sequencer
Y-bus data, which is how microcode passes truth tables and flag numbers
supplied at run time (section 8.4).

### 4.4 Worked examples

**Add with carry.** CMIS implements ADD-WITH-CARRY as an LLS sequence
(LOADB, LOADA, STORE) with SUM = A XOR B XOR F, CARRY = majority(A, B, F),
read flag = write flag = CARRY, repeated for each bit with both pointers
incremented [CMIS p. 16]. In the Paris version, the virtual processor's
context bit is first loaded into a hardware flag to serve as the condition,
the carry flag is cleared, and the last bit's carry goes to another flag so
overflow can be detected [TS90 p. 91]. *Note:* the same paragraph of TS90
says each step reads the operand bits "and the carry bit from memory",
although it keeps the carry in a hardware flag, as the chip does: LOADA
reads the third ALU input from a flag [BETA p. 7]. The 1987 wording of the
sentence does not place the carry in memory [TS87 p. 25]; the 1990 wording
is a slip.

**Subtract.** The 1991 integer microcode subtracts B from A with the same
loop and two other tables, SUM = A XOR (NOT B) XOR F and CARRY =
majority(A, NOT B, F): it adds the complement of B. A plain subtract
does not read the carry flag: its first-bit tables ignore the flag
and are SUM = A XOR B and CARRY = A OR (NOT B), which are the general
tables with F = 1, so the first bit supplies the carry-in of 1 that
two's-complement subtraction needs; the add's first bit likewise uses
SUM = A XOR B and CARRY = A AND B. The subtract-with-borrow variants read
and set the carry flag instead, which the source calls the not-borrow
flag [ARC61 tape 2, cm-optional
`paris/hardware/integer/f6101/integer-add-subtract.lisp`].

**Unsigned comparison.** The comparisons run the same loop with the
subtract's carry table but change no memory: SUM = A, so each bit of A
is written back as it was, and CARRY = majority(A, NOT B, F), with F = 0
on the first bit, goes to the test flag. After the last bit the test
flag holds the carry out of A + NOT B, which is 1 exactly when A > B;
u< runs the same loop with the operands swapped. u<= and u>= keep the
complement in the flag instead. Their carry table is the minority
function, NOT majority, which takes the flag's complement as its third
input after the first bit. So u<= ends with NOT (A > B) in the flag, and
u>= with NOT (B > A)
[ARC61 tape 2, cm-optional
`paris/hardware/integer/f6101/integer-comparison-uc.lisp`].

**Constant operand.** CMIS-LILS runs LOADA, LOADI, LOADB and STORE for
each bit, taking the constant from an %A register, least significant bit
first; beyond 32 iterations the constant bits read as zero [CMIS p. 19].
The chip specification gives the same four cycles and what each leaves for
the STORE. The LOADA supplies only the carry table and the read flag; the
LOADI replaces its latches, so its address does not matter. The LOADI puts
the constant bit in A and the memory bit at its own address in C, so for a
conditional two-address operation that address must be the store address.
The LOADB loads B, the condition and the sum table, replacing what LOADI
set [BETA p. 12].

**Flags to and from memory.** Paris keeps each virtual processor's flags in
memory. CMIS-LOAD-FLAGS and CMIS-STORE-FLAGS move them between memory
locations held in the sequencer's flag base registers and the physical flag
latches, conditionally or unconditionally [CMIS p. 13].

**Multiplication.** Multiplying two 16-bit numbers on the bit-serial
processors is 16 conditional additions: each bit of one operand becomes the
context flag for adding the shifted other operand [HA88 p. 15]. In the 1991
microcode each step is one LOADB-LOADA-STORE sequence that sets the test
flag to the multiplier bit AND the context flag, one that clears the carry,
an n-bit loop that adds the multiplicand at that bit's position under the
test flag, and one that adds the final carry [ARC61 tape 2, cm-optional
`paris/hardware/integer/f6101/multiply-uc.lisp`]. *Inference:* an n-bit
multiply issues about 3n(n + 3) nanoinstructions besides clearing and
moving the product. HA88 assigns integer multiplication to the
floating-point unit [HA88 pp. 7, 9], and TMC's 1991 Paris code does so on
machines with a WTL3164: multiplies of two fields go to the FPU at lengths
of 4 to 32 bits (signed) or 5 to 31 bits (unsigned), and other lengths,
and every multiply on other machines, run bit-serially [ARC61 tape 2,
cm-optional `paris/hardware/fp/f6101/integer-multiplies.lisp`; ARC611
`lib.sun4/libparis2-6104-pg.a`, strings].

**Selecting one processor.** CMIS-SELECT-PROCESSOR sets the context flag of
one physical processor (number in a sequencer register) and clears all
others; combined with a conditional constant write it writes a value into a
single processor [CMIS p. 20]. The 1991 microcode splits the processor's
number into its low four bits, the processor's place in its chip, and the
rest, the chip, which it adds to the chip offset kept in scratch RAM and
loads into the chip select; it then issues a LOADI whose data has a
single 1 at the processor's place, and stores the result to the context
flag [ARC61 tape 2, cm-optional `cmis/uc/f6101/mi-read-write.lisp`,
CMIS-SELECT-PROCESSOR and PROCESSOR-TO-MASK-AND-CHIP; research survey
§30, finding 1]. *Inference:* the documented effect follows only if
processor k of a chip takes bit k of a LOADI's data, which no source
states (companion section 3.11). No file of ARC611's run-time libraries,
programs and microcode directories, or of tape 2's cm-optional tree,
names the routine except where it is defined [research survey §30,
finding 2].

### 4.5 Speed

A bit-serial operation costs about half a microsecond per bit, plus
microseconds of instruction decoding and overhead [TS90 p. 93]. A 32-bit add
takes about 26 microseconds, 2,500 million adds a second on 65,536
processors, and a 32-bit move about 21 [TS87 p. 17]; the 21 microseconds
that other passages give for the add is, by inference, the move's time
(section 1.2). Section 9 derives the per-bit cost from the cycle timing.

## 5. Memory

### 5.1 Organization

The memory of one node is **32 bits wide**: each 32-bit word holds one bit
for each of the node's 32 PEs, and the word's address is the bit address
those PEs see [CMIS p. 7]. A PE's memory is therefore a column of bits
through all the words. A field of k bits at address a occupies bits a
through a+k-1 of every PE.

The memory is addressed by a 20-bit **bit address** [CMIS p. 7], allowing up
to 1M bits per PE. Configurations have 65,536 or 262,144 bits per PE
[CMIS p. 7] and, by 1990, up to 128 KB (1 Mbit) [TS90 p. 12]. The SPRINT
configuration register records the memory size [CMIS p. 23].

Physically each processor chip has a 22-bit memory path: 16 data bits (one
per PE) and 6 ECC bits. A node's two chips give 44 bits [TS90 p. 92]. The
memory is built from commercial DRAM chips [TS87 p. 24].

The Paris 6.1 release notes name the memory options by DRAM size: 256K-bit
chips, "small memories", give each processor 64K bits; 1M-bit chips,
"large memories", 256K bits; and 4M-bit chips, "jumbo memories", 1M bits
[PARIS60 pp. 700-701]. *Inference:* a part holds four times as many bits
as one processor's memory, so each part holds four bits at every address
and the parts are four bits wide (64K x 4, 256K x 4 and 1M x 4). The
addressing agrees: for the three sizes SPRINT forms a row and a column of
8, 9 or 10 bits each, 16, 18 or 20 address bits in all (section 5.3),
the address counts of those parts. That the DRAMs take SPRINT's rows and
columns is itself an inference, resting on SPRINT driving the DRAM
address pins and on the board wiring inferred in section 5.3. TMC's 1991
memory diagnostic, which names the RAM part behind a failing bit, puts each
processor chip's 16 data bits four to a part, on four parts per chip, and
the 12 check bits of a node's two chips on two further parts, six on each:
ten parts per node [ARC61 tape 2, cm-optional
`diagnostics/chip/f6102/memory-tester.sbin4`, RAM-CHIP, static analysis].
That supports four-bit data parts. A TMC seminar slide of the node, which
it calls the processor section, draws eight data chips and three ECC
chips beside the node's two processor chips and its SPRINT chip, with
the floating-point unit attached to SPRINT. Each processor chip takes
16 + 6 memory bits and SPRINT 32 + 12, and the memory is labelled 32
sets of 64K x 1 bits [R5SLIDES p. 3]. *Inference:* eleven parts of
64K x 4 bits, the 12 check bits four to a part, on a machine of 65,536
bits per processor.
*Conflicting:* the memory tester's two check parts of six bits and the
slide's three ECC chips; both are TMC statements. *Inference:* they
describe different memory options. *Unknown:* the width of the check-bit
parts on the larger memories. No source read states the chip
organization outright. HA88's figure of one bit-serial
processor labels its memory "64K x 1 bits", and its text gives each
processor 64K bits [HA88 p. 8]. *Inference:* the label describes one
processor's view of memory, one bit at each of 64K addresses, not the
organization of the chips; the page calls the memory off-chip but does
not describe the memory parts.

### 5.2 Two views of the same words

The same memory word serves two consumers [CMIS pp. 7-8; HA88 p. 11]:

- the 32 PEs, which each read or write one bit of it per cycle (the
  **fieldwise** view: a number is a column of bits in one PE);
- the SPRINT chip, which reads or writes the whole 32-bit word (a **slice**)
  at once.

A 32-bit value that fills one slice, one bit in each of the node's 32 PEs,
is **slicewise** data: SPRINT reads the whole value in one memory cycle and
can pass it to the floating-point unit [CMIS p. 8; TGF p. 3; PARIS60
p. 656]. The SPRINT transposers convert between the views (section 6.2):
32 fieldwise values read into a transposer and written back to memory are
stored slicewise [CMIS p. 8].

The node's two processor chips each hold 16 bits of the word: bits 15:0 of a
slice are the memory pins of the node's even chip and bits 31:16 those of
its odd chip. The evidence is a round trip in the 1991 read-processor
routine, CMIS-READ-PROC-INTERNAL: SPRINT writes a processor's 32-bit value
from a transposer to memory as one slice, and the routine reads it back with
a READ of the even chip into the low half of the result and a READ of the
odd chip into the high half [ARC61 tape 2, cm-optional
`cmis/uc/f6101/mi-read-write.lisp`] (section 5.7).

### 5.3 Addressing

Normally the sequencer drives one address to all nodes, so every PE accesses
the same bit address in the same cycle. The address comes from the
sequencer's **MADDR** register [CMIS p. 7; ARC611 `rev-4-uwdefs-ram`]. In
**SPRINT indirect addressing**, each node's SPRINT chip supplies its own
address computed from per-node data (section 6.4) [CMIS p. 7].

**From MADDR to the DRAM pins.** The address the microcode computes does
not reach the processor boards unchanged. Three PALs register it into
MADDR rearranged by the memory-size code of sequencer register 2 (section
10.3), and the sequencer drives the 20 rearranged lines, bit for bit
through parity transceivers, to the processor boards, together with a
new-page signal (section 5.4) [SEQSCH sheets 29, 35]. TMC's 1991 test of
the MADDR register sets each code in turn, loads MADDR with an address p
and reads it back on the D bus, which takes each nibble of the MADDR lines
through a PAL to the same nibble of the bus [SEQSCH sheet 18]. It expects
these lines, where pN is bit N of p [ARC61 tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-maddr.sbin4`, static analysis;
`diagnostics/ucode/beta/f6101/uc-maddr-ucode.lisp`]:

| MADDR line | 64K code | 256K code | 1M code |
|---|---|---|---|
| 19 | p19 | p19 | p19 |
| 18 | p18 | p18 or p9 (either accepted) | p9 |
| 17 | p17 | p17 | p18 |
| 16 | p16 | p8 | p8 |
| 15:8 | p15:8 | p16:9 | p17:10 |
| 7:0 | p7:0 | p7:0 | p7:0 |

The PALs take exactly the address bits this needs: the PAL for lines
19:14 takes bits 19:14, 9 and 8; the one for lines 13:8 takes bits 15:8;
the one for lines 7:0 takes bits 7:0; all three take the code [SEQSCH
sheet 29]. TMC's software says the same in words: its routines for a
matrix board's configuration memory (section 5.8) switch to the 1M code
so that the address bits arrive in the right places, and restore the code
afterwards [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-interface.lisp`]. The bounds
checkers take the address before the rearrangement (section 5.6).

SPRINT forms a row and a column itself. It has ten address outputs, an
output-enable input and a RAS/CAS select input. Its RAS/CAS register
holds the row and column it forms, the column in bits 9:0 and the row in
bits 19:10, and a 2-bit field of its configuration register gives the
memory size: 0 64K, 1 256K, 2 1M, with 3 reserved [ARC61 tape 2,
cm-optional `defs/beta/f6101/sprint-chip-specification.sbin4`]. TMC's
1991 SPRINT test sets the memory-size field to each size in turn, passes
addresses through the indirect-address logic, and expects the RAS/CAS
register to hold p itself under the 1M setting, p with bits 18:10
replaced by p17:9 under 256K, and p with bits 18:10 replaced by p16:8
under 64K [ARC61 tape 2, cm-optional
`diagnostics/sprint/f6100/indirect-address-tests.sbin4`, static
analysis]. Under the setting that matches the memory, the column is the
address's low 8, 9 or 10 bits and the row the next 8, 9 or 10.

*Inference,* from those pins: in indirect addressing SPRINT drives the
DRAM address pins in place of the MADDR lines. Two details fit. SPRINT's
pin table numbers each pin for three packages. In the first, numbered 1
to 120, address outputs 8 and 9 and status inputs 2 and 3 have no
number; in the third the same four pins are numbered last, 121 to 124
[ARC61 tape 2, cm-optional
`defs/beta/f6101/sprint-chip-specification.sbin4`]. One package, it seems, had only the eight address outputs
a 65,536-bit memory needs. And the 1991 indirect-addressing microcode
follows each run of SPRINT indirect cycles with a full 8-tick cycle,
which its comment says resynchronizes the sequencer's MADDR latch with a
full row and column cycle [ARC61 tape 2, cm-optional
`cmis/uc/f6101/mi-ia.lisp`]: the sequencer must open its own row again
after SPRINT has driven the pins.

*Inference (strong):* each processor board wires MADDR lines 8-15, 17 and
19 to the DRAM row address A0-A9 and lines 0-7, 16 and 18 to the column
address A0-A9, and a memory uses the low address pins its parts have:
A0-A7 with 65,536 bits per processor, A0-A8 with 262,144, A0-A9 with
1,048,576, which are MADDR lines 0-15, 0-17 and 0-19. No processor-board
drawing has been found. The wiring follows from the two tests. The
processors and SPRINT read and write the same memory, so for every address
they must reach the same cell. Under the 1M code each address bit sits on
exactly one MADDR line and on exactly one SPRINT pin, and only this wiring
makes the two agree; it then makes them agree under the other two codes
on every pin a memory of the matching size uses [research survey §23].
The uniqueness rests on three further inferences: the boards' wiring does
not depend on the code (the code appears only on the sequencer's register
and PAL sheets, and nothing carries it to the boards [SEQSCH sheets 6,
29, 35]); SPRINT's address output j and the board's address output j
drive the same DRAM address input; and one board design serves all three
sizes, with the smaller parts on the low address pins.
The mapping that results, with row and column given from their top pin
down:

| Bits per processor | Code | Row | Column | Address bits ignored |
|---|---|---|---|---|
| 65,536 | 64K | p15:8 | p7:0 | 19-16 |
| 65,536 | 256K | p16:9 | p7:0 | 19-17 and 8 |
| 65,536 | 1M | p17:10 | p7:0 | 19, 18, 9 and 8 |
| 262,144 | 64K | p17, p15:8 | p16, p7:0 | 19 and 18 |
| 262,144 | 256K | p17:9 | p8:0 | 19 and 18 |
| 262,144 | 1M | p18:10 | p8:0 | 19 and 9 |
| 1,048,576 | 64K | p19, p17, p15:8 | p18, p16, p7:0 | none |
| 1,048,576 | 256K | p19, p17:9 | line 18, p8:0 | 18 if line 18 carries p9 |
| 1,048,576 | 1M | p19:10 | p9:0 | none |

Under the code that matches its size, a memory therefore decodes its own
addresses one to one and ignores the address bits above its size. Cold
boot sizes memory under the 1M code, where the smaller memories ignore
other bits (section 16.4). Which bits a memory ignores, and so which
addresses reach the same cell, does not depend on the wiring: it follows
from the MADDR line table alone if a memory of 2^m bits decodes lines 0
to m - 1. The wiring decides only which bits form the row, and so the
pages (section 5.4).

*Inference:* the two answers the test accepts for line 18 under the 256K
code are two versions of the sequencer. The line matters only to a
1,048,576-bit memory under that code, which is what cold boot installs on
a machine with boards of both larger sizes (section 16.4). With p9 on the
line, the sequencer and SPRINT agree there on every pin; with p18, they
reach different cells for half the addresses. The Lisp cold boot's comment
says that an "ECO'd sequencer" handles the two sizes together [ARC61 tape
2, cm-optional `boot/beta/f6101/init.lisp`]; the change would be the move
to p9. *Unknown:* which machines have which version, and what the PALs
drive under register-2 code 3, which the loader never writes (section
10.3). SPRINT's own memory-size field calls its value 3 reserved (above);
no source says the same of register 2's code.

### 5.4 Pages, page faults and refresh

The memory is DRAM, organized in pages (rows). A read from a different page
than the previous access needs a row strobe, a **page fault** in the CM
documentation. The IMP manual gives pages of 256 bits in machines with
"64k memories" and of 1,024 bits in machines with "1 Megabyte memories"
[IMP p. 19].

*Inference,* from the mapping of section 5.3, which rests on the inferred
board wiring: under the code that matches the memory, a DRAM row holds
256, 512 or 1,024 consecutive addresses with 65,536, 262,144 or
1,048,576 bits per processor, since the column is the address's low 8,
9 or 10 bits. IMP's two figures are then
the smallest and largest options, its names read as bits per processor;
no configuration has a megabyte per processor (section 5.1), and IMP does
not mention 512. TMC's microcontroller definition of March 1987 gives the
page by DRAM part: 256 bits for 256-Kbit parts, 512 for 1-Mbit and 1,024
for 4-Mbit, and asks the controller to run consecutive accesses within a
page as column cycles only [DEF5 pp. 22-23]. With the part sizes of
section 5.1 these are the three page lengths above; the statement is
TMC's, while the row-and-column mapping that yields them remains the
inference of section 5.3. One point weighs against that reading: CMIS, of the
same year as IMP, lists only 64K and 256K bits per processor [CMIS p. 7],
so IMP's second figure would describe an option CMIS does not list. The
1M-bit option appears in TS90 [TS90 p. 12] and in the Paris 6.1 release
notes as the "jumbo memories" of 4M-bit chips [PARIS60 pp. 700-701].

The 1991 memory layout reserves for the router a 512-bit area, aligned to
512 bits, which it calls a memory page; its change log says the router
areas were placed to stay within one DRAM page [ARC61 tape 2, cm-optional
`defs/beta/f6101/memory.lisp`]. *Inference,* from the page lengths
above: that holds with 262,144 and 1,048,576 bits per processor; with
65,536 the area spans two pages.

The sequencer's page comparison is split over two combinational PALs
(20L8B). NEWPG A takes address bits 19:14 of the address being loaded,
MADDR lines 19:12 as they stand and the memory-size code; NEWPG B takes
address bits 13:8, lines 13:8 and the code. Their outputs, one per
address bit, are named PMDEQ<19:8>. A third PAL, NEWPG C (20R4B), combines
the twelve with the page mode into the registered new-page signal; it
does not take the code [SEQSCH sheet 29] (companion section 2.8).
*Inference:* each PMDEQ output compares an address bit that the code
places on a row line with the line that holds it, and the outputs for
column bits always report equal; since NEWPG C does not see the code,
the per-bit comparisons must already allow for it. Under each of the
three codes, every row bit and the line that holds it enter the same
PAL, for example address bits 15:14 and lines 13:12 (both in NEWPG A)
under the 1M code (section 5.3). Under that code address bits 9 and 8
sit on lines 18 and 16. NEWPG B, which takes those two address bits,
does not take those two lines and, being combinational, keeps no copy of
the earlier address, so the bits cannot count towards a new page: they
are column bits, as a 1,024-address page needs.
*Unknown:* the equations, and so whether a change in an address bit above
the installed size, which reaches no DRAM pin, counts as a new page. A
page fault lengthens the cycle from 4 to 8 clock ticks, as
does every memory write [IMP p. 19]; the assembler's rule gives a STORE
7 ticks instead (section 9.2). Microcode can set the page mode to
normal, to "always fault" or to "never fault" [ARC611 `rev-4-uwdefs-ram`,
ENC FLD A].

The DRAM is refreshed at regular intervals. A refresh costs 4 or 8 ticks
and reduces overall speed by 3.5% (7% with Rev 2 Nexus boards) [IMP p. 19].
TMC's 1991 clock test accepts a real-time count of the performance
monitor only if each refresh adds two to three counts. *Inference:* at
one count per 4 ticks (section 9.1) it expects a refresh to take 8 to
12 ticks, which admits the IMP manual's 8 and, once a run holds more
than 16 refreshes, not its 4 [ARC61 tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-performance-monitor.sbin4`, static
analysis; research survey §33] (section 9.2).
Each microinstruction says whether a refresh may follow it. The field's
documentation gives reads, routes and stores as operations that must not
be followed immediately by a refresh and leaves the full list to a table
for the assembler [ARC611 `rev-4-uwdefs-ram`, REF CNTL]. The assembler's
table forbids a refresh after a CM STORE, READ or ROUTE and after a
SPRINT RUG or ISOP [ARC611 `uc-assembler/beta/f6101/compute-length-of-cycle`,
static analysis] (companion section
[3.8](cm2-manual-microcode.md#38-cycle-length-refresh-synchronization-and-the-performance-monitor)).

A memory-to-memory cube swap shows the effect: 0.75 microseconds per bit
when source and destination are on the same DRAM page, 1.05 otherwise
[CMIS p. 42].

### 5.5 Error checking

Every memory read is checked, by ECC or, in parity mode, by one even parity
bit on the chip's ECC pin 0, while ECC pins 1-5 carry copies of memory pins
1-5 [BETA p. 21]; section 4.3 gives which cycles run in parity mode.

**The code.** Each of the six check bits is the exclusive OR, or its
inverse, of eight of the chip's 16 data bits [BETA p. 21]. In the
specification's table each data bit enters exactly three of the six
checks and no two data bits enter the same three [BETA p. 22; research
survey §19, finding 7], so a
single wrong data bit gives a syndrome, the XOR of the stored and the
recomputed check bits [BETA p. 14], that names it. The chip corrects a
single-bit error and treats any error whose syndrome has an even number
of ones, every two-bit error among them, as uncorrectable [BETA p. 22].

**Reporting.** The chip loads the syndrome and an error code into its RUG
error register, and signals a corrected error on its error pin only when
that register's Signal-All-Errors bit is set [BETA pp. 14, 16, 22].

**Write-back.** The reading cycle does not write the correction back to
memory: the chip leaves its memory pins undriven in LOADA, LOADB and READ
cycles [BETA p. 8]. *Inference:* the bit stays wrong in memory until its
address is next written, for example by a STORE that writes the
corrected value back from the C latch.

*Note:* BETA's table marks check bits 0-3 as computed with XNOR, while its
note says bits 0-2 [BETA p. 22]; and its text calls a corrected single-bit
error code 4, which its own table numbers 3, with 4 the uncorrectable error
[BETA p. 14]. The 1991 definitions carry the same table, and TMC's 1991
model of the chip's ECC inverts check bits 0-3, as the table does [ARC61
tape 2, cm-optional `defs/beta/f6101/chip-specification.sbin4`, `ecc.lisp`;
research survey §19].

*Note:* BETA asks that a change between the two modes be made while the chip
references a word valid in both, one whose check bits are the same in either
mode, and gives 16 as an example [BETA p. 21]. By the table or by its note,
16 is not such a word, nor under any other convention tried: check bits 0-3,
0-2, none or all inverted, even or odd parity on ECC pin 0, and the word's
bits on the memory pins in either order. 1,024 words are, the lowest 205 by
the table's reading, and the 1991 model's search for such a word finds 205
(research survey §19).

*Inference:* ECC is the normal mode wherever the memory has check bits.
The CMIS argument constructors default every cycle to ECC [CMIS p. 14],
and TMC's Lisp hardware code has a routine that writes a test word in
parity mode, reads it back in ECC mode, and stays in ECC mode if the word
came back corrected, in parity mode otherwise [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-interface.lisp`].

The SPRINT configuration register enables error reporting for
single-bit and double-bit ECC errors [CMIS p. 23]. The diagnostic `cmverify`
ends by scanning CM memory for single-bit ECC errors; double-bit errors are
fatal to the running application and reported by the error system
[RN611 p. 31].

**SPRINT's check bits.** In the 6.1.04 image, 2,084 words write memory
while their CM opcode is 0, a NOP for the processor chips, and every one
of them issues a SPRINT operation, SOP, ISOP or SPRINT-RUG (research
survey §19, finding 5). SPRINT has twelve bidirectional check-bit pins,
six for each 16-bit half of its memory bus [ARC61 tape 2, cm-optional
`defs/beta/f6101/sprint-chip-specification.sbin4`, the pinout], and
TMC's 1987 user's manual joins each half's check bus to the ECC pins of
the processor chip whose memory pins that half shares [VAS87 p. 3].
SPRINT checks the words it loads: it corrects a single-bit error,
detects a double-bit error, and records each half's errors and syndrome
[VAS87 p. 10; ARC61 tape 2, cm-optional
`diagnostics/sprint/f6100/ecc-tests.sbin4`]. Its configuration register
enables the reports (above), and TMC's error finder decodes a SPRINT
syndrome with the table it uses for the chips' [ARC61 tape 2,
cm-optional `hardware/error/f6101/find-cm-error.lisp`]. The 1991 code
relies on SPRINT and the chips using one code. In 31 literal words of
each layout the chips load, in ECC mode, a word that SPRINT drives onto
the memory bus, the cube swaps of section 6.2 among them, and in 42
SPRINT takes in a word that a chip STORE drives; and the chips read the
words SPRINT stores, floating-point results and Paris constants among
them, in ECC mode (research survey §44, findings 9 and 10). *Inference:* SPRINT drives on
each half's check pins the chips' check bits for the data it drives, so
a word that SPRINT stores carries the chips' code. No source says who
supplies those bits. No field selects a parity mode for SPRINT, and
TMC's routine that sets the error mode skips SPRINT's error enables when
the machine runs in parity mode [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-interface.lisp`] (section 22,
question 20).

### 5.6 Bounds checking

The sequencer checks memory addresses against two windows: a VP/user window
and a scratch window, each given by 16-bit lower and upper bound registers
compared against bits 19:4 of the address being loaded into MADDR, which
the field's documentation calls MADDR<19:4>, so a window's limits fall on
multiples of 16 bit addresses. The bits compared are those of the address
as the microcode computes it, before the rearrangement of section 5.3:
the checkers take the ALU output, as the next paragraph shows. An
address outside both windows is an error
unless the microinstruction overrides bounds checking
[ARC611 `rev-4-uwdefs-ram`, LD MADDR and BOUND CHK]. These are the hardware
bounds registers that keep timeshared users out of each other's CM memory
[OS88 p. 10].

For an address being loaded into MADDR, every bound is inclusive. An
address is legal when its bits 19:4 lie between the lower and the upper
bound of either window, both included, so each bound admits all 16
addresses of the block it names; it is an error when it lies below the
user window's lower bound, above the user window's upper bound and below
the scratch window's lower bound, or above the scratch window's upper
bound. The documentation draws the scratch window above the user window
[ARC611 `rev-4-uwdefs-ram`, LD MADDR]. TMC's other statements agree;
every source that confirms the rule is TMC's own, a document, a comment
or a diagnostic's expectation:

- TMC's Lisp boot of 1990 notes that the "REV 4" sequencer's upper bound
  is inclusive, and sets the scratch window's upper bound to the last
  address of memory, PML − 1, as the C cold boot does (section 16.4)
  [ARC61 tape 2, cm-optional `boot/beta/f6101/init.lisp`].
- TMC's 1991 MADDR diagnostic expects the rule at the scratch window's
  upper bound and at the user window's lower bound. One test sets the
  scratch window's upper bound to B, for B each power of 2 from 16 to
  2^19, and expects address B + 15 to pass and B + 16 to set the
  above-window error; another expects address 0xFFFF0 to pass with
  every bound but the user window's lower one at 0xFFFFF, and address B
  to pass and B − 1 to fail with the user window's lower bound at B
  [ARC61 tape 2, cm-optional
  `diagnostics/microcontroller/f6100/uc-maddr.sbin4`, static analysis of
  TEST-UC-MADDR-HI-BOUND and TEST-UC-MADDR-LO-BOUND; research survey
  §38]. No test probes the user window's upper bound. These are TMC's
  expectations, not a measurement.
- Cold boot's memory check reads memory up to PML − 2 with the scratch
  window's upper bound at PML − 1 and the sequencer's errors unmasked
  (section 16.4). In cm2's model, with exclusive upper bounds the move
  latches the above-window error on every machine [research survey §36,
  finding 7].
- The timesharing daemon gives each process a scratch window whose upper
  bound is the last address of the process's top page [ARC611
  `etc.sun4/ts-daemon`, static analysis; research survey §38].

Two of the values the software passes fit the opposite convention as
well. Every caller gives the user window an upper bound of 0x600, the
scratch window's lower bound, where an exclusive upper bound would end
the window; and the timesharing daemon gives the scratch window a lower
bound one below the process's low limit, where an exclusive lower bound
would start it, so under inclusive bounds the window admits the 16
addresses below the limit [research survey §38, finding 4]. Neither
needs the edge in question: block 0x60 lies in the scratch window
either way, and no record shows a process reaching below its limit.

The March 1987 microcontroller definition, which has a single window,
had the opposite rule for the upper bound: it flags an address at or
above the upper bound, and notes that the top 16 addresses of a 1-Mbit
memory therefore cannot be reached [DEF5 p. 7]. The drawing of the rev 4
board, the revision the Lisp boot's note names, allows either rule: an
Am29337 makes each limit inclusive or exclusive according to its two
carry inputs [AMD88 p. 3-109], and the two checkers share those inputs,
with the signed-compare input, which come from the registered PAL U292,
whose inputs are LD-MADDR's three bits and whose equations are not drawn
[SEQSCH sheet 30]. So on the drawing both windows follow one rule in a
given microinstruction; the 1991 documentation states it for MADDR
loads. The drawing forms each error from its own comparisons: below from
the user checker's lower limit, above from the scratch checker's upper
limit, and between from the user checker's upper and the scratch
checker's lower limit together [SEQSCH sheet 30]. With the windows in
order that is the rule above. While a program reloads the bound
registers one at a time the windows can be out of order, and then, by
inference from the drawing, an address inside one window can still set
an error. The Lisp boot notes that the rev 4 board needs the scratch
registers set before the user window's [ARC61 tape 2, cm-optional
`boot/beta/f6101/init.lisp`]; with both windows starting at zero, that
order keeps them in order throughout, which matters only if the
comparisons are separate (an inference).

On the board each window is an Am29337 16-bit bounds checker. Both take
bits 19:4 of the sequencer ALU's output, the value being loaded into
MADDR, on their data inputs: their limit registers load from those inputs
under enables decoded from the load-MADDR field, and their comparators
test the address being loaded in that microinstruction. The checkers'
outputs give three errors, below the user window, above the scratch window
and between the two, which the error register records only when the
microinstruction's bounds-check bit asks for the check [SEQSCH sheets 22,
30; AMD88 pp. 3-104 to 3-107]. The assembler asks for the check in every
microinstruction that loads MADDR, unless its source says otherwise, and
for no check in every other one (companion section
[3.10](cm2-manual-microcode.md#310-memory-address-and-scratch-fields)). Status
register 1 reports the three errors (section 8.5).

*Unknown:* how the check behaves in a microinstruction that asks for it
without loading MADDR (section 22, question 21). Two kinds exist:

- The dispatch-table words, which the linker builds without the
  assembler's rule, ask for the check while loading nothing, and their
  ALU output is 0 (companion section 3.10). On the drawing the
  bounds-check bit alone gates the errors [SEQSCH sheets 22, 30;
  research survey §16, finding 34], so if the checkers flag that output,
  every dispatch checks address 0 against the windows [research survey
  §21, finding 7]. Cold boot, the Lisp boot and the timesharing daemon
  all set the user window's lower bound to 0, so with an inclusive
  lower bound such a check always passes [research survey §38, finding
  4].
- A word that loads a bound register and asks for the check. TMC's
  MADDR diagnostic loads its bounds with such words and, after raising
  the scratch window's upper bound, expects no above-window error,
  although the word's own output lies above the old bound [ARC61 tape 2,
  cm-optional `diagnostics/microcontroller/f6100/uc-maddr.sbin4`, static
  analysis; research survey §38, finding 6]. By inference from that
  expectation, such a word does not latch against the bound it
  replaces: it compares against the new bound, or its comparison is
  suppressed or changed. The error register and the checkers' limit
  registers run on different clocks [SEQSCH sheets 22, 30], and U292,
  which decodes the load-MADDR field into the checkers' carry and
  signed-compare inputs, could alter or suppress the comparison for
  each load-MADDR code. The 1991 product's four bound-loading words all
  ask for no check (research survey §38, finding 5).

### 5.7 Other access paths

- **Scalar access.** The front end can read or write one 32-bit value
  anywhere in any processor [TS90 p. 98]. This is done by microcode routines
  such as the CMIS read-processor and chip-slice instructions [CMIS
  pp. 20-21]. The 1991 read-processor routine goes through SPRINT: it loads
  the field into transposer A, writes the wanted processor's row, picked by
  the low five bits of the processor number, back to memory as one slice at
  a scratch address, and reads that slice with two READ cycles, the first
  from the node's even chip, whose word becomes bits 15:0 of the value, and
  the second from its odd one, bits 31:16. It names each chip in the
  chip-select register: the processor number divided by 16 with its low bit
  cleared, which gives the even chip, plus a physical chip offset kept in
  scratch RAM, and then that value plus 1. Ganged sequencers then share the
  value over the global line (section 7.6) [ARC61 tape 2, cm-optional
  `cmis/uc/f6101/mi-read-write.lisp`]. Section 5.8 describes the
  chip-select register.
- **CM direct read/write.** Microcode can use CM memory as scratch memory
  through a dedicated microword function [ARC611 `rev-4-uwdefs-ram`,
  ENC FLD B].
- **Reserved memory.** Cold boot clears memory and initializes
  per-processor memory-resident global data [TS87 p. 30]. A 1992 diagnostic
  run on a 2,048-processor machine reports a "CM physical memory limit" of
  254,464 [RN611 p. 31]. *Inference:* bits available to programs on a
  262,144-bit machine after 7,680 bits of system reservations.

### 5.8 Chip select and the matrix boards

**The chip-select register.** The microcode loads the register from the
Y-bus and can read it back on the D-bus, where the sequencer documentation
places it in bits 12:0, 13 bits, with a board-identity bit above it [ARC611
`rev-4-uwdefs-ram`, DBUS SRC SEL]. The board's I/O-control sheet draws the
register in two parts, clocked together and fed the same load strobe. A
9-bit register latches bits 12 and 7:0 from the Y-bus. A registered PAL,
which the sheet calls the CHIPSEL PAL, forms bits 11:8 from Y-bus bits 11:8,
a 2-bit field the drawing calls UC ID, a 2-bit board configuration and a
signal named CM DRW; it also drives two board-address enables. Two 3-to-8
decoders turn bits 7:5 into 16 board selects: bit 8 enables one decoder or
the other, and one of the PAL's enables gates both [SEQSCH sheet 33]. The
transceiver sheet drives bits 4:0 to the processor boards as a chip address,
bits 8:5 as a board address and bit 12 on a line it names REG0, with a
parity line over the chip address and REG0 [SEQSCH sheet 36]. One 8-bit
register, used as two stages, delays bits 11:8; its outputs feed the RDATA
PAL, which makes the RDATA latch strobe, and the QTR PAL [SEQSCH sheet
34]. The QTR PAL also takes UC ID, the board configuration, the output
FIFO's read strobe, the strobe that loads the FIFO's upper half, RDATA
EN, IORD and the two bits the output FIFO returns with its oldest word,
and drives signals named QTR, THIS QTR, BID EVEN, BID ODD and MEM QTR;
THIS QTR goes on to the DIM PAL, and the two MEM QTR lines to the
backplane connector that carries the Nexus's FIFO lines [SEQSCH sheets
34, 42]. The output FIFO stores QTR beside the upper half of every word
it is loaded with, in the ninth bits of two of its four chips, and
returns it with the word [SEQSCH sheet 3]. UC ID and the board
configuration are bits 1:0 and 6:5 of sequencer register 2, and bits
4:2, DIM ENA, go to the DIM PAL, which drives lines named XDIM 8 ENA to
XDIM 11 ENA (section 10.3) [SEQSCH sheets 6, 34; research survey §52,
findings 18-21]. *Inference:* QTR names the section that holds the
chip or board the chip select addresses, and the Nexus uses it to choose
which sequencer of a gang answers a read without the direct bit
(section 3.3) [research survey §52, finding 16]. The
board's block diagram draws the register 12 bits wide and omits bit 12: bits
4:0 go to the array with the nanoinstruction, and bits 11:5, with the board
configuration and UC ID, drive a decoder with 16 board-select outputs
[SEQSCH sheet 43]. *Unknown:* the CHIPSEL and QTR PALs' equations, which
the drawings do not give, and how the processor boards decode these lines
into the chips' chip-select pins (section 22, question 15). *Inference,* from its
name only: CM DRW is a direct CM read or write strobe, which would tie the
PAL to ENC-FLD-B's CM-RW code (companion section 3.9). *Note:* BETA's
status register marks the chip's chip-select bit "high active(?)", while
its pin table gives the chip-select pin, LED-CS, as active low [BETA
pp. 16, 28]; the pin also drives an LED [BETA pp. 28-29] (*inference:*
the chip's front-panel light, section 11.4).

**The matrix RUG.** The 1991 software reaches a register block it calls
the matrix RUG on each of what it calls matrix boards, numbering the
boards in steps of 32 chip numbers [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-interface.lisp`,
`defs/beta/f6101/matrix-board-specification.sbin4`]. A matrix board is a
processor board: a 1988 paper by Thinking Machines authors calls the 16
processor boards of a subcube matrix boards, each with 512 processors on
32 custom chips, 16 floating-point chips, 16 floating-point
memory-interface chips and 176 RAM chips [TR88 p. 7]. The sequencer
drawings call the array the matrix ("UC MATRIX TRANSIEVERS" [SEQSCH sheet
36]; "nano instruction to matrix" [SEQSCH sheet 43]), and the loader
reports problems reading data from a matrix board over the instruction bus
[ARC611 `etc.sun4/coldboot-paris`]. *Inference:* the five low chip-select
bits number a board's 32 chips. The 1991 fault-finding code agrees: to
mark the boards that report a thermal warning it writes chip numbers 32b
to 32b + 31 for board b [ARC61 tape 2, cm-optional
`hardware/error/f6101/find-cm-error.lisp`, `defs/beta/f6101/constant.lisp`]. The host reaches the block through the read and LOADI
macroinstructions with bit 12 of the chip-select value set, the board's
first chip number (the board number times 32) above bit 4, and a register
number in bits 4:0 (same sources). The source's comments call the bit "bit
13", counting from 1. Bit 12 is the bit the sequencer board drives to the
processor boards as REG0 [SEQSCH sheets 33, 36]. *Inference:* REG0 makes a
board answer with its register block instead of a chip. The March 1987
microcontroller definition describes such a bit, REG SEL, which with the
five-bit chip address reads registers on the matrix board, the chip
address keeping its usual meaning when the bit is clear [DEF5 p. 12].
The registers are:

| Register | Use |
|---:|---|
| 0 | status, 16 bits, read |
| 1 | the board's configuration EEPROM, 8 bits, addressed by MADDR; the software writes it with the sequencer's NVM enable set (section 10.3) |
| 2 | a LOADI to it clears the board's bus parity |

The status register's bits [same sources]:

| Bits | Content |
|---|---|
| 6:0 | parity errors on cube dimensions 5-11 |
| 7 | named twice (see the note) |
| 8 | thermal warning |
| 9, 10, 11 | instruction, I/O and MADDR parity errors |
| 14:12 | memory parts fitted: 1, 2 or 4 for 64K, 256K or 1M bits per processor; any other value is an error |
| 15 | configuration memory busy |

*Note:* the 1991 definitions give bit 7 two names, a dimension-control
parity error and DC-on, and their register map sizes the memory-part field
as one bit where their bit definitions give three (research survey §19).
Cold boot clears the matrix boards' bus parity (section 16.4).

The chip-select register keeps its value until a microword loads it
[SEQSCH sheet 33]. A routine that issues a LOADI without loading the
register, as the microcode routine OCMI::SET-CONTEXT does [ARC611
`microcode-cm2/paris-ucode.cs`, decoded; research survey §56, finding
4], sends the LOADI under whatever value the register last received.
When that value has bit 12 set, the LOADI is addressed to a board
register although its routine aims at none. `cmverify`'s
thermal-warning check leaves the register so: its last read is of the
last board's status register, and the LOADIs that follow, until a
routine loads the register again, are addressed to that board's
register 0 (section 18; research survey §56, findings 3, 5 and 7).
*Inference:* the board receives them as writes, as it receives the
software's own LOADIs at registers 1 and 2; what it does with a write
to register 0 is not documented (section 16.4).

## 6. Floating point: SPRINT and the Weitek FPU

### 6.1 Why a second kind of processor

Bit-serial processors are poor at floating point because normalization and
multiplication need many input bits at once [HA88 p. 7]. Each node therefore
has an optional conventional floating-point unit serving its 32 PEs, and an
interface chip, called **SPRINT**, between memory and that FPU [CMIS p. 7;
TS90 pp. 92-93]. The Technical Summary calls the pair the
"floating-point interface chip" and "floating-point execution chip"
[TS90 p. 92]; HA88 calls the interface chip the **transposer chip**
[HA88 p. 11].

### 6.2 SPRINT

SPRINT sits between two 32-bit buses [CMIS p. 8; HA88 p. 11]:

- the **memory bus (Mbus)**, which carries 32-bit slices to and from the
  node's memory, and
- the **float bus (Fbus)**, which connects to the FPU's 32-bit data port.

Inside SPRINT are [CMIS pp. 8-9, 11]:

| Device | Description |
|---|---|
| Transposers A, B, C (and D on later revisions) | 32 x 32 bit arrays. Written row-wise and read column-wise, so writing 32 memory slices (bit k of 32 PEs' values) and reading 32 words yields the 32 PEs' complete 32-bit values. Each has a **transposer pointer** that normally increments after each access and can be loaded directly. |
| Bypass register | one 32-bit latch, untransposed; moves slicewise data straight between memory and FPU, or holds constants |
| Conditionalization register | 32 bits; bit N controls the transfer when the transposer pointer is N |
| Status transposer | 32 x 13; collects 5 FPU status bits plus an 8-bit decoded form, per operation, for storing to memory as 13-bit fields |
| Configuration ("RUG") register | error and exception enables, memory size, test modes, even/odd, serial number, conditional-transfer controls [CMIS p. 23] |
| Indirect addressing registers | base, bounds and scratch address registers (section 6.4) |

A TMC patent on this interface shows the same structure: a transposer chip
with four 32 x 32 arrays, a 13 x 32 status array, pointers, a bypass
register, and condition and status registers, with cycle schedules at
6.5 MHz [P547 FIGS. 4-5, Tables 1-3]. The number of transposers differs
by source: TMC's floating-point plan of July 1987 schedules four, A to D
[FPALG p. 5], HA88 gives the chip three [HA88 p. 11], and CMIS gives
three, with D on later chips [CMIS p. 8]. P547 continues an application
filed on 8 April 1988 [P547 col. 1]. *Inference:* a continuation carries
its parent's description unchanged, so a four-array design was on paper
by April 1988, the month OS88 gives for HA88 and its three transposers
[OS88 p. 3]. *Inference:* SPRINT was built first with three transposers
and later with four, the two chip versions that cold boot tells apart
(below).

A two-operand operation on fieldwise data moves 32 values per node through
a transposer: 32 cycles of Mbus writes fill a transposer from memory, then 32
cycles of Fbus reads deliver the values to the FPU, and results return the
same way [HA88 p. 13; TS90 pp. 93-94].

**Conditional (contextualized) transfers** use the conditionalization
register, loaded from a memory slice that holds the PEs' context bits
[CMIS p. 27]. When the condition bit for the current pointer is 0, an Fbus
read takes data from the bypass register instead of the transposer, and an
Fbus write takes data from the **companion** transposer instead of the FPU
(A pairs with C, B with D), so the destination keeps its original value;
the pointers of a transposer and its companion advance together
[CMIS p. 9]. This is how floating-point operations respect the context
flag: the original data must be retained in a transposer so it can be
written back for deselected PEs, which is one reason SPRINT has several
transposers [HA88 p. 15].

The microcode controls SPRINT with a 3-bit SPRINT opcode per cycle. The
assembler names the operations SOP (memory-bus device, pointer control and
direction; float-bus device, pointer control and direction; status-bus
pointer control and enable), ISOP (the indirect-addressing form, with an
even/odd select), SPRINT-RUG (register read or write), and LBL and LBH
[ARC611 `mop/beta/f5300/sprint-macros`]. *Inference:* LBL and LBH load the
low and high halves of the bypass register from the instruction stream.

The system software tells the two SPRINT revisions apart by a probe during
cold boot and records a chip version of 1 for a SPRINT with three
transposers and 2 for one with four [ARC611 `etc.sun4/coldboot-paris`,
static analysis]. The program's strings show only that the variable,
`__CMI_sprint_chip_version`, exists; the probe and the two values are read
from its machine code.

The 1991 definitions number ten SPRINT registers, all reached by the
register operation SPRINT-RUG: the configuration register of the table
above is register 4, and the others include, by their names, the
indirect-addressing registers and a pointer register (section 16.4
lists them) [ARC61
tape 2, cm-optional `defs/beta/f6101/sprint-chip-specification.sbin4`].

**SPRINT reaches only its own node.** The 1991 definitions list
SPRINT's pins: the memory bus in two 16-bit halves, each with six
check-bit pins (section 5.5); ten address outputs with an output-enable
and a RAS/CAS select input (section 5.3); the 32-bit float bus; the
FPU's exception pin, FPEX, and four status pins; 16 instruction pins and
three opcode pins; two clock inputs; an error output; and an open-drain
global pin [ARC61 tape 2, cm-optional
`defs/beta/f6101/sprint-chip-specification.sbin4`, the pinout]. It has
no pins for the cube wires, the router or the NEWS grid, so it moves
words only among its own node's memory, its own FPU and its internal
devices; data that changes nodes crosses the processor chips' cube
wires. In the transposer cube swaps (section 7.4) the words pass between
SPRINT and the chips only over the node's memory bus: SPRINT puts the
source transposer's words on it, the chips send them over the wires and
store what they receive, and SPRINT takes that from the memory bus into
the destination transposer. TMC's source calls each such routine
equivalent to writing the source transposer to a memory field,
cube-swapping the field and writing it into the destination transposer
[ARC61 tape 2, cm-optional `cmis/uc/f6101/mi-news.lisp`]. The 6.1.04
image agrees. In each of its two layouts, 23 literal words have the
chips load, by LOADA or LOADB, a word that SPRINT drives onto the memory
bus in the same cycle. In the primary layout all 23 lie in seven
routines that the symbol file names as cube swaps: in the nine LOADA
words SPRINT drives its bypass register, which these routines fill with
a slice telling the node's two chips apart, and in the 14 LOADB words it
drives transposer A [ARC611 `microcode-cm2/paris-ucode.cs`, decoded, and
`paris-ucode.mis`; ARC61 tape 2, cm-optional
`cmis/uc/f6101/mi-news.lisp`; host measurements §9].

The pins also bound the status path. TMC's interface patent puts a
decoder in front of its status array because the status arrives coded
[P547 col. 7], and SPRINT's only status inputs are FPEX and the four
status pins (the pinout above). *Inference:* SPRINT forms the status
transposer's eight decoded bits itself, from those five. *Unknown:* the
decoding.

### 6.3 The FPUs

A node has no FPU, a Weitek **WTL3132**, or a Weitek **WTL3164**
[CMIS p. 9]. The User's Guide offers the same choice as a single-precision
(32-bit) or a double-precision (64-bit) floating-point accelerator, each
raising floating-point speed "by more than a factor of 20" [UG61 p. 22].
Cold boot warns that on a machine with mixed FPU types Paris
floating-point instructions run "through software emulation" [ARC611
`etc.sun4/coldboot-paris`, strings]. The symbol file has 22 floating-point
routines named `MM-BETA-F-...` (add, subtract, multiply, divide, square
root, maximum, minimum and comparisons), at the same addresses in both
layouts [ARC611 `microcode-cm2/paris-ucode.mis`]. For double-precision
division on WTL3132 machines, TMC's 1987 floating-point plan proposes a
16-bit table lookup through SPRINT followed by five double-precision
multiplies, done with a double-precision multiply routine for the
WTL3132, and two subtractions. It compares this with the method then in
use, of which it says only "(performance 70 MFLOPS on Beta)" [FPALG
p. 67]. Floating point, double precision included, also runs without
an accelerator, executed bit-serially on the processor chips by
microcode whose source survives (section 19.5) [ARC61 tape 2,
cm-optional `paris/hardware/fp/beta/f6101/beta-float-ops.lisp`].
*Unknown:* whether "on Beta" places that 1987 divide on the
processor chips or only names the machine it was measured on.

| | WTL3132 | WTL3164 |
|---|---|---|
| Precision | single (32-bit) | single and double (64-bit) |
| Operations | add, subtract, multiply; multiply-add; divide by an on-chip seed table plus two Newton-Raphson iterations | add, subtract, multiply, divide, square root, conversions between single, double and 32-bit integer, integer add/subtract/multiply and logical operations |
| Structure | multiplier/ALU, 3-cycle operations, a new operation can start every cycle | separate add and multiply pipes; operations can be chained into an IEEE-compliant multiply-add |
| Registers | 32 general registers (four-port 32 x 32 register file) | 32 general registers |
| IEEE behavior | multiply-add not rounded between multiply and add (up to two LSBs off per CMIS; under three LSBs per the data sheet) | "fully IEEE compliant" per CMIS |

[CMIS p. 9; WTL3132 pp. 3, 43]. The CMIS manual tells programmers to read
the Weitek manual for their chip. Weitek's data sheet for the WTL3164 and
its two-bus sibling, the WTL3364, is that manual for the 64-bit part: the
chip has a multiplier, an ALU and a divide and square-root unit, a
six-port register file of 32 64-bit words and two temporary latches, T0
and T1 [WTL3164 pp. 1-5]. Research survey §57 compares it point by point
with the other sources. Two other vendor documents describe the part
from outside: the data sheet of a controller that drives it, with the
3164's control word, transfer codes, latency modes and mode and status
registers [NS32580 pp. 20-23], and Weitek's product slides, which give a
64-bit ALU, multiplier and divide/square-root unit, a six-port register
file of 32 64-bit words, two-cycle register-to-register latency, IEEE
support and exception handling [WT3X64 pp. 14, 16, 18, 22]. Where they
differ from the data sheet, in the status registers below, this manual
follows the data sheet. TMC's floating-point design
note gives schedules of the memory and float buses for both FPUs, in rows
of about 32 cycles [FPALG pp. 5-73], and four exception modes: record or
trap on fatal errors, and record or trap on any IEEE exception
[FPALG pp. 75-91].

Cold boot finds the FPU type with two different tests. The first sets
the nodes up as WTL3132s and passes two values out through SPRINT's
memory-bus bypass and back through its float-bus bypass. The second sets
them up as WTL3164s, stores their mode registers (the status registers
below) and compares them with the words a WTL3164 should hold. A
mismatch only in the WTL3164 test
means "WTL3132", only in the WTL3132 test "WTL3164", in neither "none",
and in both "mixed". *Inference:* "mixed" is the answer of a machine
with nodes of each type. Its message for the mixed case says a mix of FPU
types "prevents the CM software from using the FPU", and the mixed answer
enables neither FPU, so a mixed machine runs as if it had none.
*Unknown:* which answer a machine without FPUs gives, because what a node
without an FPU returns to the two tests is unknown. "None" needs such a
node to return the WTL3164 mode words exactly (*inference:* unlikely, so
"none" may be unreachable). "WTL3132" follows if the bypass round trip
comes back intact without an FPU, and then cold boot sets the nodes up as
WTL3132s; "mixed" follows otherwise (section 16.4; research survey §22,
finding 6). A software switch can force the WTL3164 setting.
The same code clears a flag for a third FPU type named AMD29326; none of
the other sources listed in the references mentions such a part [ARC611
`etc.sun4/coldboot-paris`, static analysis]. The FPU type also selects the
microcode layout (section 10.3).

The WTL3132 data sheet lists its deviations from IEEE 754 [WTL3132 p. 43]:
denormalized operands are flushed to zero (keeping the sign) and
denormalized results are replaced by zero with the Zero register set;
operations on NaNs and infinities are not detected; results too large are
clamped to infinity with status set; only round-to-nearest-even is
supported; and the multiply-accumulate functions skip the intermediate
rounding. The one exception to round-to-nearest is the fix
(float-to-integer) operation, which rounds toward negative infinity when
mode bit M1 is 0 [WTL3132 pp. 37, 43]. CMIS nonetheless calls the chip's
add, subtract and multiply compliant with IEEE 754 [CMIS p. 9], and the
User's Guide says both accelerators support IEEE formats and operations
[UG61 p. 22].

**The WTL3132 mode register.** The fmode operation loads the 13 mode
bits from its instruction word, M0 to M4 from the A address, M5 to M9
from the C address and M10 to M12 from the ALU B-input select, and
completes in its first cycle [WTL3132 pp. 37-38]:

| Bit | 0 | 1 |
|---|---|---|
| M0 | internal bypass (A address = C address) off | on |
| M1 | fix rounds toward negative infinity | fix rounds to nearest, with a fix/float range test |
| M2 | reserved, to be 0 | |
| M3 | input bypass off | on |
| M4 | output bypass off | on |
| M5 | FPEX output off | on |
| M6 | coprocessor load mode off | on |
| M7 | reserved, to be 1 | |
| M8 | FPEX active low and sticky | FPEX active high |
| M9 | double-pump mode off | on |
| M10 | reserved, to be 1 | |
| M11 | internal bypass (B address = C address) off | on |
| M12 | Y late input mode off | on |

The data sheet forbids some pairs: internal bypass with double-pump mode
or the floadrc operation; input bypass with coprocessor load mode;
double-pump mode with output bypass, coprocessor load mode or use of the
NEUT-, STALL- and ABORT- inputs; and floadrc with coprocessor load mode
or those inputs. A mode change has undefined effects on instructions in
progress, I/O included, and the data sheet asks for every register to be
initialized after an fmode [WTL3132 p. 39].

The 1991 microcode loads the WTL3132 mode register at initialization
with 0x5B8: M3, M4, M5 and M8 set, so input and output bypass are on and
FPEX is enabled and active high; M7 and M10 set as the data sheet asks;
and every other bit 0, so fix rounds toward negative infinity, its
comment adding that the system does not use fix [ARC61 tape 2,
cm-optional `paris/hardware/sprint/f6100/wtl3132-init-uc.lisp`].
*Note:* the routine's table of mode bits lists output bypass as off,
while its change log records turning it on in January 1990, and the
code sets it. The same table calls M2, which the data sheet reserves, an
undocumented bit that makes FPEX signal underflow; the routine leaves it
0 [same file]. The IMP constructor for the mode register puts its
fix-rounding argument into M1 unchanged [ARC61 tape 2, cm-optional
`imps/f6102/impass-constructors.lisp`].
*Note:* CMIS's example of that constructor claims to change fix from
rounding to nearest to rounding toward negative infinity by setting the
field to 0, the value its own listing of the defaults already gives
[CMIS p. 25]; by the constructor and the data sheet, 0 selects negative
infinity in both, so the example changes nothing.

**Instruction format.** An FPU instruction has a 9-bit **static** part that
selects the function and a 24-bit **dynamic** part that selects source and
destination registers. Executing a dynamic part starts an operation; a
common pattern issues one static part and then N dynamic parts for N
operations of the same kind [CMIS p. 9]. The static part is latched on the
processor boards; only one of the two parts can be issued per cycle
[TGF p. 4]. In the microword the static part travels in the literal field
with the "FP static" overlay, which raises a latch signal on the matrix
boards; the dynamic part travels with the "FP dynamic" overlay, and any
cycle without a dynamic part raises STALL, killing that cycle's Weitek
operation [ARC611 `rev-4-uwdefs-ram`, LIT-VERT]. The assembler's field names
for the WTL3164 static part are a function code and four input selects
(adder A and B inputs, multiplier A and B inputs); its dynamic part names
four register addresses, AADDR, BADDR, CDADDR and EFADDR, and XCNT. The
WTL3132 dynamic part names three register addresses, the multiplier B
input, the condition register, the I/O direction, the ALU destination and
the ALU B input [ARC611 `mop/beta/f5300/wtl3164-macros`, `wtl3132-macros`,
field names]. XCNT is the WTL3164's transfer code for its X port, the
3164's one data port. On a single 32-bit bus codes 1 to 3 store the low
half, the high half or an integer from the register EFADD names to the
port; 5 to 7 load the port into that register and the X input register
at once, 9 to 11 into the register alone and 13 to 15 into X alone,
each in the same low-half, high-half and integer order; 4, 8 and 12 load
the Y input register; and 0 transfers nothing [WTL3164 pp. 15, 146;
NS32580 p. 21]. The CMIS examples use these codes [CMIS p. 30]. The 3164
takes a 38-bit code word on pins C41 to C4: the 5-bit function code in
bits 41:37, the four input selects AAIN, ABIN, MAIN and MBIN in bits
36:33, five 5-bit register addresses, AADD, BADD, CADD, DADD and EFADD,
in bits 32:8, and XCNT in bits 7:4. Bits 41:13 are the operation and
bits 12:4 the transfer, and the two are independent except when a status
or code register is loaded or stored; the 3364's word adds four bits for
its Y input and Z output ports [WTL3164 pp. 6-7, 105-107]. Its register
file has three read ports, A, B and E, and three write ports, C, D and
F: C takes the ALU's results, D the multiplier's and the divide unit's,
and E and F, which share EFADD, are the store and load paths
[WTL3164 pp. 42-43; WT3X64 p. 13]. The NS32580 controller drives the
chip with a 33-bit control word that wires the C and D addresses to one
field and keeps the other fields [NS32580 pp. 20-21]. *Inference:* the
CM-2's 9-bit static and 24-bit dynamic parts are those 33 bits, and the
field name CDADDR reflects the same pairing. The order of the selects
within the static part is TMC's wiring, on which the data sheet does
not bear.

**WTL3164 functions.** The function code chooses the operation and the
four selects its operands, a select of 1 taking the register AADD or
BADD names and 0 the X or Y input register, except in the chained forms
(below) [WTL3164 pp. 152-155]:

| Codes | Operation |
|---|---|
| 3, 11 | multiply the MAIN operand by the MBIN operand, single and double precision |
| 7, 15 | divide the MAIN operand by the MBIN operand, in the divide unit |
| 4, 12 | add the AAIN and ABIN operands; MAIN and MBIN choose add (0, 0), reverse subtract (0, 1) or subtract (1, 0) |
| 5, 13 | compare the MAIN and MBIN operands; AAIN and ABIN choose the condition, equal, greater, less or unordered, that drives FPCN; no register is written |
| 0-2, 8-10 | concurrent multiply-add: in one instruction the MAIN and MBIN operands are multiplied into the D register and the AAIN and ABIN operands added, reverse subtracted or subtracted into the C register |
| 16-23 | chained multiply-add (below); 19 and 23 multiply single by single and single by double into a double, then add in double precision |
| 24 | 32-bit integer add of the MAIN and MBIN operands, AAIN choosing a carry in and ABIN a reverse subtract |
| 25 | 64-bit and, or and xor of the MAIN and MBIN operands, and a move of the MBIN operand |
| 26, 27 | the low and the high word of the 32-by-32-bit integer product of the MAIN and MBIN operands |
| 29 | minimum (ABIN 0) or maximum (ABIN 1) of the MAIN and MBIN operands |
| 31 | monadic: BADD chooses a group and ABIN and MBIN the operation; in groups 1 to 3, all four selects name the register |
| 6, 14, 28, 30 | reserved |

[WTL3164 pp. 109, 111, 113-118, 120-129]. Minimum and maximum take
floating-point operands of either precision, and integers only if they
are unsigned; they are logical operations, which raise no exception and
so do not treat NaNs as IEEE 754 asks [WTL3164 p. 128]. The monadic
groups are: 0, NOP, RESET, which zeroes all twelve status registers, and
re-execution of the code register; 1, byte loads and stores of the code
register; 2 and 3, the status register stores and loads (below); 4, the
square roots; 5, integer absolute value and negation and their carry
forms; 6, the floating-point passes and absolute values; 7, clear,
negate, not and move; 8, the conversions to integer, truncating or
rounding by the mode; 9, the conversions from integer; 10, the
conversions between the two precisions; 12, one-bit shifts; and 14 and
15, the conversions between unrounded, denormal and wrapped forms that
IEEE trap handlers use. Groups 4 to 7 are multiplier operations on the
MAIN operand, AAIN being 0, and groups 8 to 15 ALU operations on the
AAIN operand, MAIN being 0; the divide unit takes its operands through
the multiplier's selects [WTL3164 pp. 58, 130-140, 150, 154-155]. Clear,
negate, not and move are logical: they raise no exception, set no sticky
flag, and a move drives no status code, while the floating-point passes
and absolute values set the NaN and denormal flags and drive the code
[WTL3164 pp. 137-138, 155]. *Note:* the map of clear, negate, not and
move marks SR4, SR6, SR8 and SR10 as changed [WTL3164 p. 139], against
the statements that a move drives no status and that logical operations
change no status register [WTL3164 pp. 81, 137].

A chained multiply-add multiplies X (MAIN 0) or Y (MAIN 1) by the
register BADD names (MBIN 1), into a temporary latch and the D
register. MBIN 0 passes X or Y on unmultiplied in codes 16 to 18 and 20
to 22, and is invalid in codes 19 and 23. The add takes the register
AADD names and the latch, T0 when (AAIN, ABIN) is (0, 0) and T1 when
it is (1, 0), into the C register; with (0, 1) no latch is loaded and
the add takes the register BADD names instead, and (1, 1) is not
listed. The subtracting forms subtract the latch from the register or
the register from the latch [WTL3164 pp. 119-121, 153]. A
single-precision value occupies bits 63:32 of a register and a 32-bit
integer bits 52:21; a single-precision result clears bits 31:0, and an
integer result or load clears the bits around the integer
[WTL3164 pp. 42, 109, 125, 137, 141].

**STALL on WTL3132 boards.** The WTL3132 cancels the instruction it is
given in a cycle in which its STALL input is asserted [WTL3132 p. 30],
and TMC's 1987 user's manual describes the board the same way: the word
that latches a static part on the matrix board asserts STALL, which
cancels that word's instruction, while the dynamic part stays in its
latch [VAS87 p. 22]. The same page adds that on the WTL3132 of the day
STALL did not cancel an instruction that loads or stores, so a static
word after a load would execute the latched load again and overwrite the
register it names, and it ends a run of loads with a dynamic word that
transfers nothing [VAS87 p. 22]. TMC's 1991 code calls the timing a bug
of the matrix board and ends every run of dynamic words with such a
word, to clear the dynamic latches, as its comments say; it assembles
that word only for the WTL3132, and its WTL3164 pipelines state that
they run on boards without the bug [ARC61 tape 2, cm-optional
`cmis/uc/f6101/ucmacros.lisp`, `defs.lisp`, `mi-fpu-pipes.lisp`,
`mi-w64-pipes.lisp`;
`paris/hardware/sprint/f6100/wtl3132-init-uc.lisp`]. The 6.1.04 image
rules out the documented rule for the boards it ran on: under it, the
extra word that ends the multiply pass would square register 0 over the
first element's product. It also rules out a rule under which a word's
STALL cancels the next word's instruction, since cold boot's FPU probe
stores in words that follow words that are not dynamic (research survey
§44, finding 13). *Inference:* on the 1991 WTL3132 boards the
instruction formed in one word executes when the next word is dynamic
and is cancelled otherwise, and the dynamic latch holds its last value
through every word that is not dynamic. One other rule fits the same
code: the documented STALL with the static part reaching the chip one
word ahead of the dynamic part. *Unknown:* which of the two the boards
follow. No recovered word tells them apart; the matrix board's equations
or a logic trace of a static word followed by a dynamic would.

**WTL3164 status registers.** The WTL3164 keeps its modes and its
exception state in twelve 8-bit status registers, SR0 to SR11
[WTL3164 pp. 66-69; WT3X64 pp. 13, 24], which TMC's routines call its
mode registers. The monadic function, code 31, reaches them: BADD 3
loads one from the data port and BADD 2 stores one to it, and the four
input selects name it, the register number being
8 × ABIN + 4 × MBIN + 2 × AAIN + MAIN; only SR0 to SR11 exist. The
register's byte travels in bits 31:24 of the port's word. A load needs
bits 23:0 zero and a store leaves them undefined, and a status load or
store needs the transfer part of its code word zero [WTL3164 pp. 69,
148, 154; ARC61 tape 2, cm-optional `defs/beta/f6101/wtl3164-spec.sbin4`,
field names, and `paris/hardware/sprint/f6100/wtl3164-init-uc.lisp`]. A
mode change takes effect in the next cycle, so no operation should be in
flight when one is loaded [WTL3164 p. 66]. SR0 to SR2 hold the modes,
the enables and two controls [WTL3164 pp. 67, 71-73, 96-97]:

| Register | Bits | Field |
|---|---|---|
| SR0 | 0 | fast mode: an underflowed result is 0; 0 selects IEEE mode |
| SR0 | 2:1 | rounding: 0 to nearest even, 1 toward zero, 2 toward positive infinity, 3 toward negative infinity |
| SR0 | 3 | internal NEUT on: the operation part of the instruction current when an enabled exception is detected is neutralized and its code word saved; for a result exception that is the instruction issued two cycles after the excepting one |
| SR0 | 5:4 | reserved, loaded as 0 |
| SR0 | 6 | FPEX sticky and active low; 0 pulses FPEX for one cycle, active high |
| SR0 | 7 | multiplier latency: 0 the two-cycle mode, 1 the three-cycle mode |
| SR1 | 4:0 | I/O mode, one of fourteen codes (below) |
| SR1 | 5 | FPEX delayed |
| SR1 | 6 | register-file bypass on (below) |
| SR1 | 7 | software underflow, for IEEE trap handlers; 0 otherwise |
| SR2 | 7, 6, 5, 3, 1, 0 | trap enables: NaN, invalid, division by zero, overflow, inexact, integer overflow |
| SR2 | 4 | denormal control: 0 reads denormal operands as zero and raises nothing, 1 raises the denormal exception |
| SR2 | 2 | underflow control, in IEEE mode only: 1 rounds an underflowed result, 0 does not |

Weitek's slides agree except in SR2, where they give bits 4 and 2 as
the denormal and underflow trap enables [WT3X64 p. 24]. The controller
data sheet gives SR2 as the slides do, and calls SR0 bit 3 an internal
abort and bit 5 an interlock enable [NS32580 p. 22]. SR3 holds the eight
sticky flags in SR2's bit order: NaN, invalid, division by zero,
denormal, overflow, underflow, inexact and integer overflow. An
exception sets its flag whether or not it is enabled, except that with
the denormal control at 0 the denormal flag is never set: multiplying
1.0 by a denormal then gives 0 and sets neither the denormal, the
inexact nor the underflow flag. In IEEE mode an underflow raises FPEX
whether or not it is enabled [WTL3164 pp. 68, 73]. The chip itself
writes SR4 to SR11 as results land: the multiplier's and the ALU's
destination registers and unit status codes in two-entry queues, SR4 to
SR6 and SR8 to SR10, with the temporary latch a chained multiply wrote;
the divide unit's destination in SR7 and its unit status in SR11 bits
3:0; and in SR11 the carry of the integer operations (bit 4), the
outcome of the last compare (bit 5), divide in progress (bit 6) and
FPEX taken (bit 7), which every enabled exception sets and only
software clears [WTL3164 pp. 66-69, 71-72, 76-83; WT3X64 p. 24].
Logical operations change no status register [WTL3164 p. 81]. TMC's
definitions use the data sheet's names, the internal NEUT bit and the
software-underflow bit among them, and name the fourteen I/O-mode codes
[`wtl3164-spec.sbin4`, field names].

**Register-file bypass.** With bypass on, the chip saves a cycle in
three cases: a store issued in the cycle a result is written to the
register it stores puts that result out, except in the delayed store
mode; an operand that reads the register a load of the same cycle
writes takes the loaded word; and an instruction issued in the cycle an
earlier result is written, two cycles after that result's instruction
in the two-cycle mode, takes the result as an operand. Loads into the X
and Y input registers are always bypassed. When a load, the ALU and the
multiplier write one register in the same cycle, the load wins, then
the ALU [WTL3164 pp. 45, 47-51, 72]. An instruction may read a register
before a pending result reaches it, and gets the old value
[WTL3164 pp. 102-103]. A value bypassed from one data type to another
is unpredictable except double to double, double to logical, logical to
logical, integer to integer, integer to logical and single to single
[WTL3164 p. 101].

**WTL3164 exceptions and status codes.** The eight exceptions are of two
kinds. NaN, denormal, division by zero and invalid are source
exceptions, detected on the operands in a unit's first stage; overflow,
integer overflow, underflow and inexact are result exceptions, detected
as the result is rounded in its third stage. An operation raises one
kind or the other, never both [WTL3164 pp. 52, 57, 64, 73;
WT3X64 p. 18]. Each result drives a 4-bit status code on S3 to S0. The
data sheet and TMC's status decoding give the sixteen codes in the same
order: +0 and −0, +∞ and −∞, exact finite positive and negative, inexact
positive and negative, integer overflow, overflow, an unrounded
normalized result, exact and inexact (unnormalized in TMC's names),
denormal, division by zero, invalid and NaN. When several apply, the
code of the higher number wins [WTL3164 p. 64; `wtl3164-spec.sbin4`, the
status decoding]. A compare drives 0 for equal, 4 for greater, 5 for
less and 15 for unordered [WTL3164 p. 64], the codes TMC's routines test
[ARC61 tape 2, cm-optional `cmis/uc/f6101/mi-w64-pipes.lisp`]. TMC's
definitions name a second set of codes, by result width, normalized or
not, exact or inexact, and overflow, with one name for underflow
[`wtl3164-spec.sbin4`]. They are the unit status codes the chip writes
into SR6, SR10 and SR11, which never appear on S3 to S0 [WTL3164 p. 77].

The units never operate on a denormal operand: with the denormal
control at 0 a denormal operand reads as zero, in either mode, and with
it at 1 the operation raises the denormal exception, so that software
can wrap the operand first [WTL3164 pp. 73, 109, 159]. In fast mode an
underflowed result is 0. In IEEE mode with the underflow control at 0
it is an unrounded normalized number, whose fraction and hidden bit are
kept and whose exponent wraps below the format's range, with the
underflow exception; trap-handling software turns it into a denormal
with the ALU's unwrap operations. With the control at 1 the result is
rounded, and the data sheet says no more of it. Underflow is judged on
the rounded result, and an exact zero does not underflow [WTL3164
pp. 67, 71, 159-161]. The magnitude subtraction of infinities, 0 × ∞,
0/0, ∞/∞, the square root of a value below zero (that of −0 is −0) and
an ordered compare of unordered operands raise invalid, with a NaN
result; the NaN the chip generates, the default NaN, has sign 0 and
exponent and fraction all ones [WTL3164 pp. 159, 161]. The IEEE
chapter lists an operation with a NaN operand among the invalid
operations too [WTL3164 p. 161], while the chip has an exception of its
own for NaN operands, the NaN enable and flag and code 15, which
outranks invalid's 14 [WTL3164 pp. 64, 67-68], and the compare's map
marks the NaN flag alone [WTL3164 p. 115]. *Unknown:* whether a NaN
operand sets the invalid flag as well as the NaN flag. A pass hands a
NaN on unchanged, an absolute value clears its sign, and the logical
operations treat it as bits. Division of a finite nonzero value by zero
gives an infinity. An overflow gives the infinity or the largest finite
value that the rounding mode selects, and a conversion to integer whose
result leaves the 32-bit range raises integer overflow [WTL3164
p. 161]. A compare on the unordered condition never sets the NaN flag
[WTL3164 p. 115]. Converting an integer to single precision truncates whatever
the rounding mode, a deviation from IEEE 754 that the data sheet
states; converting one to double precision is exact; and of the
conversions to integer one truncates and one rounds by the mode
[WTL3164 pp. 130, 132-133].

Paris says that an overflow on a machine with double-precision
accelerators produces IEEE 754's "biased" result [PARIS60 p. 707]. Its
1991 WTL3164 routines store the chip's result register into the
destination without operating on it, and take only FPEX, and for a
divide a test of codes 13 and 14 as well, into the overflow flag; no
routine rescales a result, and cold boot turns SPRINT's floating-point
exception signal off [ARC61 tape 2, cm-optional
`paris/hardware/fp/wtl3164/f6101/basics.lisp`, `defs.lisp`;
`cmis/uc/f6101/mi-w64-pipes.lisp`, the divide's status reader;
`paris/hardware/sprint/f6100/sprint-init.lisp`] (research survey §62.2).
The release note, if right, therefore describes what the chip itself
writes under the CM-2's modes, which enable the overflow exception. The
data sheet describes no such result, and no instruction's map lists the
overflow enable among the bits that change its result [WTL3164 pp. 110,
112, 118, 122, 134]. *Unknown:* what the CM-2's WTL3164 delivers for an
overflow with the enable set, the data sheet's result or the release
note's; whether a NaN operand also raises invalid; what IEEE mode's
rounded underflow result is; the sign of the zero that fast mode gives
an underflowed result, and the flags it raises; the value an
out-of-range conversion to integer delivers; and what the inexact enable
changes, which the maps of the add, multiply, divide and multiply-add
instructions list among the bits that change their results without
saying how [WTL3164 pp. 110, 112, 118, 122] (section 22, question 8).
*Inference:* the narrowing conversion's map marks the underflow control,
the field beside the inexact enable, and not the enable [WTL3164
p. 134], so the arithmetic maps may mark the enable by a drafting slip
of one column.

The 1991 set-up routine, which cold boot's WTL3164 test runs, issues a
RESET and loads SR1
with 0x48, SR0 with 0x01 and SR2 with 0x28, each as the top byte of a
word that SPRINT's bypass register puts on the float bus. It then zeroes
SR3 to SR11, the 32 registers, X and Y, and clears T0 and T1 with two
chained multiply-adds. TMC's routine for storing the registers writes
them in the order SR1, SR0, SR2 to SR11 [ARC61 tape 2, cm-optional
`paris/hardware/sprint/f6100/wtl3164-init-uc.lisp`], so the test's
expected words 0x48000000, 0x01000000 and 0x28000000 (section 16.4) are
the three values loaded. By the table, the CM-2 runs the WTL3164 with
operand bypass on, FPEX undelayed and pulsed, I/O mode 8, fast mode,
rounding to nearest even, internal NEUT off, the two-cycle latency mode,
denormal operands read as zero without an exception, and traps enabled
for division by zero and overflow only. Weitek suggests a start-up in
seven steps: a RESET, which zeroes all twelve status registers and so
selects I/O mode 0; the I/O mode; the other modes and the enables; a
wait for the divide unit to empty; the latches cleared with chained
multiply-adds; SR4 to SR11 cleared; and the registers loaded
[WTL3164 pp. 140, 156]. The routine numbers its steps as Weitek does
but takes them in another order: steps 1 to 3; step 4's wait only as a
comment that calls it unnecessary so long after power-on; a step of
its own that clears every register; then steps 7, 5 and 6, its step 6
clearing SR3 to SR11 [`wtl3164-init-uc.lisp`]. TMC names
I/O mode 8 SPU-SPDD [`wtl3164-spec.sbin4`, field names]. Mode 0, the
only mode the controller data sheet describes [NS32580 pp. 21-22], and
mode 8 both load single-pumped and undelayed, a load writing its
register in the second half of its own cycle; they differ in the store.
Mode 0's store, issued in cycle w, drives the port from the middle of w
to the middle of w + 1, and mode 8's delayed-data store drives it
through w + 1 until just after the edge that starts w + 2
[WTL3164 pp. 18-20, 22, 33-37]. At power-up the chip's state, its I/O
mode included, is undefined, and RESET selects mode 0
[WTL3164 p. 156]. *Note:* the routine's change log gives SR1 as 0x68,
which would also delay FPEX, while describing it as bypass on with I/O
mode 8, which is 0x48, the value the code loads and cold boot expects
[`wtl3164-init-uc.lisp`]. The chip has no interlocks: an instruction
that reads a register before a pending result reaches it gets the old
value, and a divide or square root issued too soon after another is
ignored (below) [WTL3164 pp. 60, 67, 102-103]. The microcode's fixed
waits are what keep a result from being read before it is ready.

**Pipeline.** On the WTL3164 as used by the convolution compiler, a multiply
started at cycle k feeds an add started at k+2, whose result is stored at
k+4; one multiplication operand must come from off-chip (the data bus)
[TGF p. 4]. The data sheet gives the timing behind it. The multiplier
and the ALU have three stages each. In the two-cycle mode an instruction
issued in cycle w writes its result in the second half of cycle w + 2,
where an instruction issued in w + 2 can take it through the bypass, or
one issued in w + 3 from the register; the register file is read in the
first half of a cycle and written in the second [WTL3164 pp. 43-44,
50-53]. The three-cycle mode changes only integer and double-precision
multiplies, to a latency of 3 and one issue every two cycles
[WTL3164 pp. 52, 54-56]. The multiply-add comes in two forms. A
concurrent multiply-add multiplies the MAIN and MBIN operands into the
D register and adds or subtracts the AAIN and ABIN operands into the C
register, in one instruction [WTL3164 pp. 116-118]. A chained
multiply-add writes its product into a temporary latch, T0 or T1 by its
AAIN select, and into the D register, and its add takes the latch as it
stands when the instruction issues, with the A register, into the C
register. The add therefore consumes the product of the chained
multiply issued into that latch two or more cycles before, and a run of
chained instructions sums products, each add taking the product of the
instruction two before it [WTL3164 pp. 61-63, 119-121]. TMC's stencil
code relies on the same pairing, its comments warning that a pause of
one cycle breaks the run because it uses one latch [ARC61 tape 2,
cm-optional `cmis/uc/f6101/mi-general-stencil-2.lisp`].
Double-precision values cross the 32-bit data bus in two cycles
[CMIS p. 9]; Weitek's examples move the low half first and start the
operation with the high half [WTL3164 pp. 19, 23-28]. Passing a value
across the bus while starting an operation on it is called **input
bypass** [CMIS pp. 9-10].

**Divide and square root.** On the WTL3164 the CMIS instructions wait a
programmed number of cycles, loaded into %C3, after each divide or
square-root instruction: 8 for a single-precision divide and 14 for a square
root, 14 and 28 in double precision [CMIS pp. 31-32]. *Note:* CMIS
introduces the double-precision table as single precision, a slip; p. 31 has
the same sentence [CMIS pp. 31-32]. The chip's divide and square-root
unit has a clock of its own, DIVCLK, at once or twice the data path's
clock; in the two-cycle mode twice is the most it allows [WTL3164 pp. 7,
58; NS32580 pp. 21, 23; WT3X64 p. 13]. The unit reads its operands
through the multiplier's selects, forms two quotient bits or one root
bit per DIVCLK cycle, and unloads its result through the multiplier
into the D register of the instruction that started it, waiting for a
cycle in which the multiplier is free. Its latency, from the issue to
the first instruction that can use the result through the bypass, is
its own cycles plus three, one to take the operands in and two to
unload. At twice CLK it is 10 cycles for a single divide, 16 for a
single square root, 17 for a double divide and 30 for a double square
root, and at once CLK 17, 28, 31 and 57 in the same order. The result
is written in the second half of the cycle in which that first user
issues. A second divide or square root issued before the first has
reached the multiplier's second stage is ignored; one issued in the
next cycle is accepted, at the risk that both operations' exception
records are lost [WTL3164 pp. 58, 60, 100].
Weitek's slides give the twice-CLK figures [WT3X64 p. 16]. The CM-2
selects the two-cycle mode (SR0 bit 7, above). The 1991 Paris code
loads CMIS's counts into %C3, and 15 for its double-precision divides
with a constant operand [ARC61 tape 2, cm-optional
`paris/hardware/fp/wtl3164/f6101/defs.lisp`, `constants.lisp`].
TMC's source for these pipelines gives the wait of its single-precision
pipeline as the unit's latency less two, for latencies of 10, 16, 17
and 30, the twice-CLK figures [ARC61 tape 2, cm-optional
`cmis/uc/f6101/mi-w64-pipes.lisp`]. That rule gives 8, 14, 15 and 28,
which match every count but the double divide's 14; the
constant-operand count, 15, does match it. Counted cycle by cycle in
the 6.1.04 image, each pipeline puts its count of cycles between a
divide or square root and the next cycle of its stream. A pipeline that
issues one instruction per operation therefore issues the next
operation at the latency less one, the earliest cycle the data sheet
accepts, and collects each status at the latency plus one, a cycle
after the result can first be used. The double divide's pipeline issues
three more instructions after its wait, the next pair's NOP static, its
first operand half and the divide's static, so a count of the latency
less three gives the same collection at the latency plus one and puts
the next divide there too, two cycles after the earliest the data sheet
accepts; a divide by a constant has no such pair and waits the latency
less two [research survey §62.1]. Paris's tangent and logarithm
routines issue four divides at the latency less one too, 9 cycles apart
in single precision and 16 in double, with padding their source counts
in cycles, and a cycle more where the microcode loop that steps through
the routine closes between two of them [ARC61 tape 2, cm-optional
`paris/hardware/transcendentals/f6101/trig-imps.lisp`,
`scaling-imps.lisp`; research survey §62.1]. *Inference:* the CM-2's
boards clock the divide unit at twice CLK, since CMIS's counts and these
spacings fit those latencies and fall far short of the once-CLK ones,
and TMC relied on a divide issued at the latency less one being
accepted. The data sheet records one bug: a result bypassed into the
divisor of a divide of the same precision can give a wrong quotient,
rarely, and one extra cycle before the divide avoids it [WTL3164
p. 207].

**Status.** FPU status bits are captured into the status transposer at a
fixed latency after each dynamic instruction; CMIS instruction names such
as `STATUS-L3` mean "collect status three cycles after each dynamic
instruction" [CMIS p. 23]. SPRINT's status inputs are FPEX and four
status pins (section 6.2). TMC's documents connect the WTL3164's four
status outputs to those pins in order, and on the WTL3132 put the
condition output FPCN on status pin 0 and the zero output on pin 1,
leaving pins 2 and 3 unconnected [VAS87 p. 3; CMIS p. 37]. The 1991 code
reads the WTL3132's zero flag from the slice after FPEX's and FPCN from
the next, and its WTL3164 code reads the four slices after FPEX's as
that chip's status bits 0 to 3 [ARC61 tape 2, cm-optional
`paris/hardware/fp/wtl3132/f6101/wtl3132-vp-macros.lisp`,
`cmis/uc/f6101/mi-w64-pipes.lisp`]. Paris's WTL3132 comparisons give
wrong results unless the slices hold what that code reads [ARC61 tape 2,
cm-optional `paris/hardware/fp/wtl3132/f6101/wtl3132-uc.lisp`]. If the
slices took the pins in order on both boards, the documents would put
FPCN where the 1991 code reads the zero flag. *Unknown:* the order in
which the slices take the pins, and so whether the documents or the
WTL3132 boards that ran the 1991 code have the two outputs the other way
round. The WTL3132 puts out its flags in an operation's fourth cycle, as
it writes the result [WTL3132 p. 28], and TMC's WTL3132 pipelines
capture status four words after each dynamic word [ARC61 tape 2,
cm-optional `cmis/uc/f6101/mi-fpu-pipes.lisp`]; the 1991 WTL3164 code
captures it three words after an operation, and two words after the next
dynamic word after a divide or square root (research survey §44,
finding 14). The WTL3164's code for an instruction issued in cycle w is
valid from the second half of w + 2 to the first half of w + 3; a
concurrent multiply-add puts out the ALU's code and then the
multiplier's within that cycle, and a divide's code follows its unload
through the multiplier. Source exceptions are delayed inside the chip
so that their code appears in the same slot. The pins hold their state
until another operation drives them, but the slot of an instruction
killed by STALL-, NEUT- or ABORT- shows code 4 [WTL3164 pp. 64-65, 84,
167]. Those inputs kill one instruction without stopping the clocks, so
work issued earlier completes [WTL3164 pp. 84-85]. Undelayed FPEX rises
at the end of the cycle in which an enabled exception is detected,
which for a source exception is the issue cycle, two cycles before a
result exception would raise it [WTL3164 pp. 71-72, 74-75]. FPCN, the
outcome of the condition a compare selects, is driven in the cycle
after the compare [WTL3164 pp. 7, 81, 83]. STALL- held in one cycle
cancels the instruction clocked in at the next [WTL3164 pp. 6, 21, 84],
and the 1991 WTL3164 pipelines issue dynamic parts right after cycles
without one, a double divide's operation among them, so a board that
held STALL- in every cycle without a dynamic part would cancel them
(research survey §62.1, finding 11). *Inference:* the boards that ran
the 1991 code hold no STALL- in a cycle without a dynamic part that
precedes one with a dynamic part. *Unknown:* whether they stall the
chip in the other words without a dynamic part, as the microword
definition says of all of them (above), and so whether code 4 reaches
the status transposer in such words. The microcode routines that test
captured bits read the
slices of FPEX and the four status pins at most. A diagnostic and time
sharing's save copy the slices of SPRINT's eight decoded bits to memory,
and the restore writes them back; CMIS's slice-copy instructions move
whichever slice the calling code selects (research survey §44,
finding 5).

### 6.4 SPRINT indirect addressing

SPRINT can read or write memory at per-node addresses. In a sequence of N
transfers it takes N offsets from a transposer (transposer C, in the
documented implementation), checks each against a bounds register, adds a
base register, and uses the result as the memory address for the data
transfer; when the condition bit is off, a store goes to a scratch address
instead [CMIS pp. 38-39]. SPRINT forms the DRAM row and column of such an
address itself, with its own memory-size setting, and by inference drives
them onto the DRAM address pins (section 5.3). `cmverify` checks this
hardware with the Paris
operation `CM_aset32_shared_2L` [RN611 p. 31]. It is one of Paris's fast
array operations: with `aref32` and `aset32` each processor indexes its
own array kept in slicewise form, and with their shared forms all the
virtual processors on a group of 32 physical processors index one array
they share; Paris calls both indirect addressing [PARIS60 pp. 58,
128-137]. The 1991 microcode for these operations sets SPRINT up for
indirect addressing and loads SPRINT's bounds register so that no index
reaches past the end of the user's memory, a limit added for timesharing
[ARC61 tape 2, cm-optional `paris/hardware/sprint/f6100/aref-aset-uc.lisp`].
The 1991 definitions name SPRINT registers 0, 1 and 2 VP base, VP size
and VP scratch address, and cold boot sets VP size to the memory size
less one (section 16.4) [ARC61 tape 2, cm-optional
`defs/beta/f6101/sprint-chip-specification.sbin4`; ARC611
`etc.sun4/coldboot-paris`, static analysis]. The array microcode uses the
first two as the base and bounds registers of CMIS's description: its
change log calls VP size SPRINT's bounds register, and each routine loads
VP base with the array's offset and VP size with the user's memory limit
less that offset, then clears VP base and sets VP size to the limit less
one when it is done [ARC61 tape 2, cm-optional
`paris/hardware/sprint/f6100/aref-aset-uc.lisp`]. The file never loads
VP scratch address. CMIS names an indirect-addressing scratch address
register, which holds the address that receives the data an indirect
store writes while the condition bit is off [CMIS p. 38]. *Inference,*
from the names: VP scratch address is that register.
*Unknown:* how Paris indexes ordinary arrays.

### 6.5 Fieldwise and slicewise programming

Paris stores numbers fieldwise (all bits in one PE) and converts them to
slicewise form in the transposers to use the FPU [P818 cols. 2, 11]; the
convolution-compiler paper calls the fieldwise arrangement the
processorwise format [TGF p. 3]. In TS90's description a floating-point
add or multiply proceeds in five stages of 32 cycles each, one cycle for
each of a node's 32 processors [TS90 pp. 93-94]:

1. first operands, memory to transposer;
2. first operands, transposer to FPU registers, while second operands go
   memory to transposer;
3. second operands, transposer to FPU, operation performed;
4. results, FPU to transposer;
5. results, transposer to memory.

With a VP ratio of N, stages overlap so the work takes 3N+2 stages instead
of 5N, giving one floating-point operation per three memory references
[TS90 p. 94]. HA88 gives the schedule as a table whose lines each stand
for 32 cycles [HA88 pp. 12, 17], using a third
transposer to fetch the next virtual processor's operands while the current
one executes, and reports 4,300 single-precision MFLOPS for high VP ratios
versus 2,600 without overlap [HA88 p. 17].

The CM Fortran **slicewise** model instead stores each number in one 32-bit
word of a node's memory and treats each node's FPU as a 32- or 64-bit
processor; the bit-serial processors are not used [P818]. In that model a
2,048-node machine is 2,048 processors, each with the memory of 32 PEs, and
the compiler (PEAC) uses the FPU registers as short vector registers [P818].
This changes VP ratios: the same array has 32 times fewer slicewise VPs
than fieldwise VPs.

## 7. Communication

### 7.1 The hypercube

Each processor chip contains one **router node** serving its 16 PEs. The
router nodes are wired as a Boolean n-cube: in a full machine, a 12-cube of
4,096 chips. Router node i connects to router node j exactly when i and j
differ in one bit k; the link is "dimension k" [TS90 p. 95]. *Note:* the
Technical Summaries' formulas for this rule are in error: TS87 gives
|i - j| = 2^k, which also pairs nodes such as 1 and 2 that differ in two
bits [TS87 p. 25], and TS90's formula is garbled; only TS90's words state
the rule [TS90 p. 95]. The formula is older than the summaries: Hillis's
1985 thesis gives it for the CM-1's routers and, three sentences later,
equates it with addresses that differ in bit k [HIL85 p. 75].

Viewed per PE, the machine is a 16-dimensional cube: the low 4 dimensions
are inside the chip, handled by an on-chip permutation circuit called the
**flipper**, and the high 12 dimensions connect chips. Of those 12, the
lowest connects the two chips of a node [CMIS p. 40].

The same physical wires serve the router, NEWS grids, cube swaps and scans
[TS90 p. 96]. The microword's cube-control field drives four signals,
SENDREVEN, SENDRODD, LATCHREVN and LATCHRODD, in eight combinations
[ARC611 `rev-4-uwdefs-ram`, CUBE CNTL]. *Note:* the field's table and
the board drawing spell the third LATCHREVN, the code mnemonics
LATCHREVEN [ARC611 `rev-4-uwdefs-ram`, CUBE CNTL; SEQSCH sheet 18].
Each chip has one SendR pin,
which lets it drive its enabled cube wires, and one LatchR pin, which
lets it latch what arrives [BETA p. 23]; the specification's NEWS cycle
pairs "Sendr-even/Latchr-odd" with "Sendr-odd/Latchr-even" [BETA p. 24],
and the NEWS microcode sends "from even to odd" and then back [ARC61
tape 2, cm-optional `paris/hardware/news-scan/f6100/news-uc.lisp`].
The same microcode gives each chip its own NEWS wires; section 7.3
explains NEWS grids, their axes and the Gray-coded chip addresses along
an axis. For each axis it computes every chip's binary position k along
the axis from the chip's address bits for that axis, read as a Gray code
and converted by a running exclusive OR from the top bit down, and loads
each chip's cube-control register from memory with the result. The chip
sends on the wire of the lowest 0 bit of k and receives on the wire of
the lowest 1 bit, in either case the axis's top wire when there is no
such bit, the wires being counted from the axis's first cube dimension.
So chip k sends on the one wire where its Gray-coded address and that
of chip k + 1 differ, and chip k + 1 receives on it. For each bit slice
the microcode runs two phases: the even group sends and the odd group
latches, then the odd group sends and the even group latches [ARC61
tape 2, cm-optional `paris/hardware/news-scan/f6100/news-uc.lisp`,
`paris/hardware/mechanisms/f6101/vp-mechanism-uc.lisp`; research survey
§30, findings 3, 4]. *Inference:* even and odd name two groups of
chips, not two sets of wires, and the groups are the chips with an even
and an odd number of 1s in their address. Chips k and k + 1 have
addresses that differ in one bit, so the two phases carry every chip's
bit to its successor only if the two chips lie in different groups. If
NEWS works along every axis of a geometry whose axes together cover
every address bit between chips, the group must change at every step
along every axis; those steps reach every chip and each flips one
address bit, so the group must be the parity of the address, up to
which parity is called even. The microcode always runs both phases, so
it does not show which parity class is called even, nor whether the
parity is that of the physical chip address or of the address relative
to the attached chips [research survey §30, finding 5]. The only
microwords of the 6.1.04 image in which one group both sends and
latches belong to a diagnostic macroinstruction documented as making a
chip send to itself, which fits the grouping without settling it [ARC61
tape 2, cm-optional `paris/hardware/common/f6101/common-news-router.lisp`,
SENDR-LATCHR-SELF; research survey §30, finding 7].

### 7.2 The router

The router lets every PE send a message to any other PE, all at once
[TS90 p. 94]. A draft paper describes the CM-1 router in detail, its
message format, injector, ejector, arbitration and pipelining, and lists
what the CM-2 changed: indirect addressing and the combining of messages to
the same address [RTR89 pp. 4-14, 17]. A message travels from router node
to router node until it reaches the chip holding its destination
[TS90 p. 95]. The router performs
five functions [COMM p. 15]:

- **inject**: take a message from a processor into the network;
- **route**: switch a message onto a wire;
- **buffer**: hold a message when the wire it needs is busy;
- **refer**: when buffers are full, send a message over any free wire, even
  a wrong one; in the 1991 software this is "desperation routing", which
  the router-mode RUG register enables per buffer row [BETA p. 17; ARC61
  tape 2, cm-optional `paris/hardware/router/f6102/router-uc.lisp`];
- **deliver**: hand a message that has arrived to its destination processor.

The routing rule [COMM p. 15]: compute the relative address, the XOR of the
addresses of the sending and receiving processors in COMM's words; RTR89
forms it from chip addresses, the 12 bits a message carries [RTR89 p. 4].
Send the message over any unused wire
whose dimension has a 1 in the relative address. Each wire crossing inverts
that bit; when the relative address is all zeros, the message has arrived.
Messages may cross dimensions in any order, so a router node can route
around a busy wire; the Technical Summary gives the example of a message
from router 7 to router 22 going either 7 to 6 to 22 or 7 to 23 to 22
[TS90 p. 95].

**Petit cycles.** Router operation is divided into **petit cycles**. Each
petit cycle has enough ALU/route cycles to process all the bits of a
destination address and a message, where an ALU/route cycle is a LOADA,
LOADB, STORE sequence followed by a ROUTE nanoinstruction. Within a petit
cycle a message can cross many dimensions, even all twelve, its data
pipelined through the router nodes as if over a reserved circuit. A message
not delivered by the end of the petit cycle stays buffered in the node it
reached and continues in the next petit cycle. Seen petit cycle by petit
cycle, the router is a store-and-forward packet network; within a petit
cycle it is circuit-switched [TS90 pp. 95-96]. In the 1991 router
microcode the LOADA, LOADB and STORE of each ALU/route cycle come in the
order LOADB, LOADA with `bsel`, STORE, before the ROUTE: the LOADB reads
the outgoing message bit, which also loads the chip's R latch, the
router's input [BETA pp. 8-9]; the LOADA
takes the arriving bit from the router into the B latch [BETA pp. 7, 23];
and the STORE writes it to memory [ARC61 tape 2, cm-optional
`paris/hardware/router/f6102/router-uc.lisp`].

**Combining.** Each router node has a small ALU of its own. During each
petit cycle it checks whether its buffers hold several messages for the same
processor and combines them: numeric maximum, sum, bitwise OR, or keep one
and discard the rest. Other combining functions are built from these by the
microcode; AND is done by inverting the data, OR-combining and inverting the
result. Read requests of Paris `get` are combined too, so one fetched value
returns to many requesters [TS90 p. 96]. In the 1991 software the
router-mode register's 2-bit function field selects 0 max, 1 add, 2 OR or 3
overwrite [ARC61 tape 2, cm-optional `defs/beta/f6101/router-utils.sbin4`];
BETA calls code 0 the "pass A" function [BETA p. 17]. A match box compares
two buffer rows bit by bit over the cube-address, bank and processor bits of
their messages, and on a match the higher-numbered row is folded into the
lower and emptied [ARC61 tape 2, cm-optional
`diagnostics/router/component/f6101/function-box-tester.lisp`;
`defs/beta/f6101/constant.lisp`]. The match-box RUG register numbers its
boxes by a table for each chip kind in the same definitions: with K
combining rows, the box that compares rows i < j is bit
T(K − 2 − i) + (j − i − 1), where T(n) = n(n + 1)/2, and TMC's match-box
diagnostic names the rows each box compares from the same tables
[`constant.lisp`; ARC61 tape 2, cm-optional
`diagnostics/router/component/f6101/match-box-tester.lisp`; research
survey §40, finding 5]. The router diagnostics' test vectors
show add as serial with the least significant bit first, max as taking the
stream with a 1 at the first bit where the two differ (so most significant
bit first), OR as bitwise, and overwrite as keeping the lower-numbered
row [ARC61 tape 2, cm-optional
`diagnostics/router/component/f6101/match-box-tester.lisp`,
`function-box-tester.lisp`]. The routing patent, which describes a design
rather than the 1991 chips, says instead that the last delivered message
survives [P235 col. 9]. The two agree only if the lower-numbered row always
holds the later message; *unknown* whether it does. This manual follows the
test vectors for the CM-2. The microcode therefore bit-reverses data for
max, toggles the sign bit for signed max, inverts the data for min and for
AND, and does not combine XOR in the router at all [ARC61 tape 2,
cm-optional `paris/hardware/router/f6102/router-uc.lisp`]. Backward routing
replays each petit cycle's saved router state in reverse, and the match
boxes then fan a reply out to every requester that was combined; this is how
a `get` returns one value to many processors (same source).

**Virtual processors.** When a router node delivers a message it places it
in the memory region of the virtual processor the message was addressed to
[TS90 p. 96].

**Speed.** A one-to-one pattern of 65,536 32-bit messages routes in about
800 microseconds [COMM p. 15]. *Note:* this paper describes the
Connection Machine generally and may predate the CM-2.

**Router nanoinstruction.** ROUTE carries the fields `odd`, `snarf`, `xor`,
`check` and `cycle` [ARC611 `beta-instr`]. The 1991 software defines the
values of `snarf` and `check` [ARC61 tape 2, cm-optional
`defs/beta/f6101/router-utils.sbin4`]; the router microcode's schedule shows
how `cycle` and `xor` are used [ARC61 tape 2, cm-optional
`paris/hardware/router/f6102/router-uc.lisp`; tests of the heart in
`diagnostics/router/component/f6101/heart-tester.lisp`]:

| Field | Bits | Values |
|---|---|---|
| `cycle` | INSTR<5:0> | 2d + 1 makes the heart column for dimension d decide; 61 makes every column decide at once (a diagnostic use); 62 is the idle value; by the inferred forward path below, the value also sets each column's mode for the next ROUTE |
| `check` | INSTR<7:6> | 0 neither, 1 check for 0, 2 check for 1, 3 either: what the zero detectors of the buffer rows accept for the current bit |
| `xor` | INSTR<11:8> | a dimension, 0-11, or 15 for none; the regular path names dimension k at `cycle` values 2k and 2k + 13 |
| `snarf` | INSTR<14:12> | 0 none, 1 latch empty-p, 2 reset the zero detectors, 3 latch message-p, 4 reserved, 5 match, 6 latch cell address, 7 latch deliver |
| `odd` | INSTR<15> | which half of the memory word the ROUTE reads and which it writes (section 4.3) |

**The llsr.** The 1991 router microcode builds each ALU/route cycle
with its llsr macro, and this manual calls an ALU/route cycle of that
microcode an llsr: a LOADB, a LOADA, a STORE and a ROUTE, in that
order, so at least four microinstructions. It names an llsr by the
`cycle` its ROUTE carries: the llsr of cycle c [ARC61 tape 2, cm-optional
`paris/hardware/router/f6102/router-uc.lisp`, the llsr macro].

During routing, the CUBE field of STORE controls message parity: 1 and 2
clear the forward and backward parity, 3 and 4 select it, 5 and 6 enable
parity errors, 7 clears forward parity and latches message-p backward
[ARC61 tape 2, cm-optional `defs/beta/f6101/router-utils.sbin4`,
`*CHIP-STORE-PARITY-ENCODINGS*`]. *Note:* TMC's other sources swap the
directions those definitions give codes 1 and 2. The router microcode
marks both with a comment that the
command's name says forward but means backward, and the message-parity
diagnostic expects code 1 to clear the backward-parity bits of the
chip's parity-error register and code 2 the forward ones [ARC61 tape 2,
cm-optional `paris/hardware/router/f6102/router-uc.lisp`;
`diagnostics/router/component/f6101/msg-parity-tester.lisp`]. The
message-parity entry below gives a reading that reconciles these sources
going forward; going backward TMC's sources disagree.

The definitions give eight codes, 0 to 7, while the CUBE field has four
bits. SPRINT's overwrite send, which the run-time library uses from VP
ratio 4 up, routes after STOREs whose CUBE field is 8 or 9: there one
word is both the chips' STORE and a SPRINT operation, the macro that
builds it puts the parity code in CUBE<1:0> only, and CUBE<3> is
SPRINT's post-add bit [ARC61 tape 2, cm-optional
`paris/hardware/router/f6102/sprint-router.lisp`, `store-to-TA`;
`paris/hardware/router/f6102/router-fe.lisp`;
`paris/hardware/sprint/f6100/instr-bits.lisp`; research survey §51].
*Inference:* the router takes its parity command from CUBE<2:0> and
ignores CUBE<3>, so 8 acts as 0 and 9 as 1; were it otherwise, the
send's parity check would fail or its delivery break. Looking up to
six words back within each routine, no ROUTE of the 6.1.04 image
follows a STORE with CUBE 10 to 15; a ROUTE the host issues can follow
any STORE, among them NEWS and cube-swap STOREs with those values
[research survey §51, finding 1].

**The router as built.** Research survey §16, findings 9-12, gives the
sources of this description in detail.

A chip keeps its router buffers in its own memory, as delay lines. A
ROUTE always runs in parity mode, whatever Parity-p says, and reads one
half of the addressed memory word while it writes the other [BETA pp. 9,
21]. With seven buffers each half holds one bit per buffer. The
specification says the eighth bit of each half makes the half "an even
number of bits", so that the parity bit is always zero, and that the
buffers must be cleared in parity mode before routing starts [BETA
p. 21]. *Inference:* the eighth bit is set so that each half holds an
even number of 1s; that is what lets the parity check work on a word
whose halves a ROUTE writes on different cycles. The microcode steps the
buffer address down one bit slice at a
time and toggles the odd flip-flop when it wraps [ARC61 tape 2,
cm-optional `paris/hardware/router/f6102/router-uc.lisp`]. The chip kinds
of section 21 differ in size [ARC61 tape 2, cm-optional
`defs/beta/f6101/constant.lisp`]; BETA describes seven buffers [BETA
p. 21], the Boxer's and the Stud's count, not that of the kind this
manual calls the Beta (section 18):

| Chip kind | Buffer rows | Injectors | Combining rows | Match boxes |
|---|---:|---:|---:|---:|
| Beta | 5 | 4 | 4 | 6 |
| Boxer, Stud | 7 | 6 | 6 | 15 |

A message travels as one bit stream, in this order [`router-uc.lisp`]:

| Order | Bits | Content |
|---:|---:|---|
| 1 | 1 | message present |
| 2 | 12 | relative cube address, low bit first |
| 3 | 2 | virtual-processor bank |
| 4 | 4 | processor on the destination chip |
| 5 | as sent | data |
| 6 | 1 | parity |

RTR89, which describes the CM-1 router, puts the processor address before
the VP address [RTR89 p. 4].

- **The heart** is the stage between injector and ejector that passes
  messages across the cube dimensions one after another [RTR89 p. 3]. It
  has a column for each dimension and, in each column, a cell for each
  buffer row; a ROUTE whose `cycle` is 2d + 1 makes column d decide
  which messages cross (table above). Its logic survives in two forms.
  The 1991 definitions hold it as two compiled tables without named
  inputs, a decision table and a selection table [`router-utils.sbin4`].
  TMC's heart diagnostic records, for twelve settings of the columns,
  which it writes to the per-dimension RUG registers [BETA p. 15], and
  for both chip kinds, the values of the heart-out and cube-out
  registers after every step and, going backward, the values delivered;
  it calls them observed, and a data-gathering mode, which the file
  keeps as commented-out code, reads them back from a chip or from TMC's
  gate-level simulator [ARC61 tape 2, cm-optional
  `diagnostics/router/component/f6101/heart-tester.lisp`]. The three
  readings below are *inferences* from these two sources. Scripts check
  each against every value it bears on, for both chip kinds: each
  reproduces all of them, and every deliberately wrong variant tried
  fails [research survey §40, findings 1-3].
  - *Decisions.* A column takes its rows from the top. A grant enters at
    the top unless the column's bit of BAD-WIRE-BITS is set (section
    16.4) and passes down until a row valves, which means that the row
    sends its message out on the column's wire. A second signal, full,
    enters at the top and passes down while each row above holds a
    message and does not valve. A row with the grant valves when its
    message is present with a 1 in its cube-address bit for the column's
    dimension, or when desperation routing is enabled for the row and
    full reaches it. The first row that is empty or valves, and every
    row below it, merges, taking the message of the row below or, in the
    bottom row, what arrives on the wire. The decision table has 38 rows
    in two forms, 14 and 24, which give 115 completions when each input
    the table leaves open is taken both ways; the rule fits all of them
    and every expectation of the diagnostic's hold, merge, desperation
    and bad-wire tests as the diagnostic runs them. The table names no
    column. Two assignments of its columns fit, the second exchanging
    the address bit with the desperation enable and the present bit with
    full, and the diagnostic's named patterns pick the first. For 3 of
    the 32 combinations of the inputs, each with address bit 1 and
    present bit 0, neither form gives every output, so the rule's
    outputs there rest on no recorded value [research survey §40.1,
    finding 12]. It is RTR89's algorithm for the CM-1, with desperation
    routing enabled per row where the CM-1 always uses the bottom row:
    the topmost message that wants the dimension crosses, the others
    close up toward the top, a message that arrives enters the bottom
    row, and a full column with no message to send misroutes the bottom
    row's [RTR89 p. 9].
  - *Forward data path.* Each cell has two latches, S and H. Column d's
    mode in a ROUTE comes from the `cycle` of the router's previous
    ROUTE, c: hold while 2d + 2 ≤ c ≤ 2d + 12, release at c = 2d + 13,
    and shift otherwise. A cell's output is S under hold and H
    otherwise. A valved row's output goes to the wire, complemented
    under release, instead of onward; every other row passes on its own
    output, or the next row's when it merges, the bottom row the cube-in
    bit of dimension d. The complement keeps the relative address right:
    that address is the exclusive OR of the address a message is at and
    the one it goes to [COMM p. 15], so crossing dimension d must change
    its bit d, the bit the column keeps and sends at release. A ROUTE
    loads each S from the bit passed to it, the first column's from the
    heart's input latch, and each H from its S except under hold. The
    cube-out register shows what the wires carry, computed from the
    latches as they stand. The bits leaving the last column are the exit
    bits: the next LOADA latches them into heart-out and copies the RBP
    latch, which holds the buffer bits the ROUTE read, into the heart's
    input latch. The path reproduces all 1,536 forward values. It has
    the shape RTR89 gives the CM-1's heart: two bits of storage per
    message in each column, two bit-times per column, and each column
    keeping its address bit until the other address bits have passed and
    then sending it on, so that the cube address rotates [RTR89 p. 13].
    *Note:* BETA gives the copy from RBP to the heart's input latch,
    which it calls RBI, to STORE [BETA p. 8]. Each step of the
    diagnostic's switch tests puts a STORE between its LOADA and the
    next ROUTE, so the steps cannot tell a copy at the LOADA from one at
    the STORE; but its flush before each pattern and its hold-merge test
    issue ROUTE and LOADA pairs with no STORE between them, its comment
    on each of those LOADAs says that it primes the heart, and their
    recordings need the LOADA to make the copy as well [research survey
    §40.1, finding 11]. BETA notes that a LOADA resets heart-out [BETA
    p. 17]; the recordings show that it loads the exit bits there rather
    than clearing it, and a comment in TMC's function-box diagnostic
    says that a RUG write or a LOADA loads the heart-out latch [ARC61
    tape 2, cm-optional
    `diagnostics/router/component/f6101/function-box-tester.lisp`].
  - *Backward data path.* The stream crosses the columns from the last
    to the first, through one latch per cell. An entry latch takes, in
    each combining row, the bit of the processor that the row's cell
    address names. A valved row takes the bit that arrived on its
    column's wire at the previous ROUTE, held per row; a row below a
    merging row takes the bit of the row above; and the wire of column d
    carries the bottom row of what would enter column d + 1 next. The
    LOADA after a ROUTE latches into heart-out the entry latch as it
    stood before that ROUTE, except that when the last column merges its
    bottom row, the bottom row shows the cube-in bit of dimension 11.
    The route bus gives the processors the first column's latches. The
    path reproduces all 1,584 backward values. The switch test does not
    exercise the entry from the buffers, the fan-out of one reply to
    combined rows, or the router output going backward. Two TMC
    schedules bear on the first and last of these through their timing
    (inference). TMC's backward router diagnostic and the 1991 get
    each write reply bit j into a buffer word in the ROUTE that brings
    it out of the first column, and read the word back in the next
    petit cycle so that it re-enters beside bit j of a reply taken from
    R. That works only if the router output going backward is what the
    first column passes on in the writing ROUTE, and the entry from the
    buffers is the word the LOADA copies from RBP into RBI [ARC61 tape
    2, cm-optional
    `diagnostics/router/component/f6101/backward-router-tester.lisp`;
    `paris/hardware/router/f6102/backward.lisp`]. An emulator built on
    that reading returns *Lisp's gets intact at 8,192 and 65,536
    processors (research survey §59). Nor does any
    source say whether a backward ROUTE heeds the column modes that the
    previous ROUTE's `cycle` selects (unknown). The switch test runs at
    `cycle` 62, under which every column shifts. A 1991 get's first
    backward ROUTE follows the forward done-check's ROUTE at `cycle` 29,
    under which a forward ROUTE would hold columns 9 to 11 and release
    column 8 [ARC61 tape 2, cm-optional
    `paris/hardware/router/f6102/router-uc.lisp`, phase 3]; every later
    one follows `cycle` 0. The columns would hold only bits left from
    the forward pass, since the replies enter the entry latch at that
    ROUTE, so the get's replies come out alike either way (inference).
- **The backward pass.** The 1991 forward pass saves 17 registers of
  every petit cycle at the end of its delivery, after the match and the
  two latch-delivers: empty-p and eject-p, request, the match boxes, the
  twelve per-dimension registers, message-p, and heart-out with
  deliver-p. The backward pass writes them back petit cycle by petit
  cycle in reverse order and routes with `cycle` 0, so that no column
  holds or decides [ARC61 tape 2, cm-optional
  `paris/hardware/router/f6102/backward.lisp`; `router-uc.lisp`;
  research survey §40.1, finding 14]. It does not replay the cell
  addresses: its set-up writes them so that combining row r names
  processor r, and writes router-mode with the OR function and the
  backward bit, which leaves inject-p and the desperation enables 0.
  Each reply bit reaches R from SPRINT's transposer A, one per llsr
  [`backward.lisp`]. The trace table's comment says that the match
  boxes act as fan-out nodes, and the file's change log records a fix
  to the combiner's fan-out made by giving the first ROUTE of each
  backward petit cycle the match code. *Inference:* the backward match
  lets a reply fan out, through the boxes the trace saved, from the row
  that delivered to the rows combined into it. A get's forward messages
  carry no data, so two requests for one address carry the same bits
  after the match as before it [ARC61 tape 2, cm-optional
  `paris/hardware/router/f6102/router-fe.lisp`, PHYSICAL-GET]; the
  saved boxes name the rows that combined whether or not the boxes go
  on comparing after the match, which is not known [research survey
  §40.1, finding 14].
- **The schedule.** In the regular path the microcode issues, ROUTE by
  ROUTE, a fixed sequence of field values for each petit cycle: it
  resets the zero detectors, checks the message-present bit and then
  that the 12 cube-address bits are 0, which marks a message at its
  destination (RTR89 p. 6), checks the two bank
  bits against the bank being received, and then latches the cell
  addresses, matches and latches delivery [`router-uc.lisp`]. Research
  survey §16, finding 11, lists the cycle numbers. The forward path
  above brings the message-present bit out of the heart at cycle 24
  and cube-address bit k at cycle 25 + k, the cycles in which the
  schedule checks them for 1 and for 0. The schedule latches message-p
  at cycle 24, where its comment says the action was moved from cycle
  25 because it also clears the match boxes, and at the end of the
  ALU/route cycle of cycle 25 it copies the RUG register that holds
  heart-out and deliver-p into the message-p register
  [`router-uc.lisp`; research survey §40, finding 4].
- **Injection.** Requesting processors are granted injector rows in
  ascending processor order, as many as there are free rows; a
  processor not granted keeps its send flag [`router-uc.lisp`; ARC61
  tape 2, cm-optional `diagnostics/router/component/f6101/grant-tester.lisp`].
- **The address checker,** which TMC calls the snarfifier, keeps a zero
  detector per row, which each ROUTE's `check` field tests against the
  current bit (table above). TMC's diagnostic of the stage describes
  three of the `snarf` actions [ARC61 tape 2, cm-optional
  `diagnostics/router/component/f6101/snarfifier-tester.lisp`; research
  survey §40, finding 5]. Latch cell address loads each row's
  4-bit cell address from the last three bits that came out of the
  heart and what the diagnostic calls "the last bit of the heart".
  Reset the zero detectors sets a row's detector to check the bits that
  follow, under the `check` field, when the row's eject-p bit is 1.
  Latch deliver sets a row's deliver-p bit to the AND of its
  message-present bit out of the combiner and its zero detector's
  output, and its empty-p bit to that output OR NOT message-present.
  Empty-p is therefore 1 for an empty row. The heart diagnostic says
  the same: it writes 0 to empty-p to mark every buffer as holding a
  message, so that a ROUTE reads them all, and all ones to mark them
  empty [`heart-tester.lisp`]; the grant diagnostic's ones make buffers
  look empty [`grant-tester.lisp`]. Cold boot writes all ones to the
  empty-p register of an idle router (section 16.4). The snarfifier
  diagnostic's error messages word the two values the other way round,
  against its own set-up comment. *Note:* the snarfifier diagnostic
  reads empty-p only after a latch empty-p, never after a latch deliver
  alone, and the values it expects there fit the same formula. The 1991
  schedule latches deliver at cycles 44 and 46, while a message longer
  than 45 bits that waited in a row's buffer still has bits to enter
  from it, which a change of empty-p would cut off; the comment may give
  latch deliver what only latch empty-p does [research survey §40.1,
  finding 17].
- **Delivery.** Two rows delivering to one processor are ORed. TMC's
  ejector test gives every combining row the same cell address, puts a 1
  in one row and 0 in the others, expects the processor to receive 1, and
  calls the result a bitwise OR [ARC61 tape 2, cm-optional
  `diagnostics/router/component/f6101/ejector-tester.lisp`].
  *Note:* each of its vectors holds a single 1, so the test alone does
  not tell OR from exclusive OR. A comment on the llsr macro of SPRINT's
  send says that a latch deliver presents the old deliver-p to the
  processors at once, which is why the schedule latches deliver twice:
  the first latch loads deliver-p while presenting the old bits, which
  the processors ignore, and the second presents the bits the first
  loaded. A note beside the comment, by another hand, explains it the
  same way and adds that the register's contents come out of the
  combiner one llsr after the latch [ARC61 tape 2, cm-optional
  `paris/hardware/router/f6102/sprint-router.lisp`; research survey
  §40.1, finding 16; §49, finding 4].
  *Note:* the 1991 send's schedule fixes when the bits reach the
  processors. In each of its llsrs the LOADA loads B from the route
  bus and the STORE that follows consumes it. Data bit 0 of a message,
  which leaves the heart in the llsr of cycle 43, is on the bus in the
  llsr of cycle 48, the first llsr of the receive phase, and the
  message-present bit in the llsr of cycle 47, right after the latch
  deliver of cycle 46 [ARC61 tape 2, cm-optional
  `paris/hardware/router/f6102/router-uc.lisp`; research survey §48,
  finding 4]. A bit that leaves the heart in one llsr is on the bus
  *five llsrs later*, counting the llsrs the send issues rather than
  their cycle numbers, which keep one value through the send's last
  phase and start again at the next petit cycle's cycle 63
  [`router-uc.lisp`; research survey §49, finding 2]. The send's
  parity bit, selected in the petit cycle's last llsr and so leaving
  the heart in the next petit cycle's llsr of cycle 22, is therefore
  in B in the llsr of cycle 27, whose
  documentation string says it receives the parity and throws it away
  and whose STORE writes A back, discarding B. The llsr of cycle 28
  receives the send flag the next messages entered with, takes B into
  the carry and writes it to the sink flag, a bit bucket; an inline
  comment on it says it grabs the parity bit, and SPRINT's send repeats
  the comment and labels the llsr of cycle 27 idle and that of cycle 28
  as receiving parity. Both llsrs discard what they receive, so the two
  placements change nothing the send keeps; the select timing and the
  five-llsr delay put the parity at cycle 27 [`router-uc.lisp`,
  `sprint-router.lisp`, `msg-parity-tester.lisp`; research survey §48,
  finding 4; §49, finding 9]. A note in the same schedule says the
  message-present offset was one, not five, "in alpha land", which
  survey §49 reads as the earlier Alpha chip that the same file names
  beside its minimum message length; on that reading the send took its
  message-present bit four llsrs sooner on that chip [`router-uc.lisp`;
  research survey §49, finding 1]. SPRINT's send keeps the same
  five-llsr delay in each of its three schedules, for no index bits,
  one to four and five or more, and its comment gives five as the
  number of cycles, llsrs here, that a bit takes through the match
  boxes and the combiners; when there are index bits it puts two zero
  bits between them and the data, in exactly the two llsrs whose bits
  the presentations of its two latch delivers replace. TMC's ejector
  diagnostic writes heart-out and deliver-p through the RUG and reads
  the route bus after four ROUTEs, its comment saying that the ejector
  needs three dead cycles [ARC61 tape 2, cm-optional
  `sprint-router.lisp`, `ejector-tester.lisp`,
  `function-box-tester.lisp`; research survey §49, findings 1 to 3].
  *Inference,* from these: between the combiner's output and the route
  bus the ejector holds three latches per combining row, and each
  forward ROUTE moves a bit one latch on; the LOADBs, LOADAs, STOREs and
  RUG cycles between ROUTEs do not. A bit that leaves the heart in one
  ROUTE is latched into heart-out by the next LOADA, combined in the
  next ROUTE and carried through the three latches by the three ROUTEs
  after it, so the diagnostic's RUG write stands for the LOADA and its
  four ROUTEs for the combiner and the three latches. The function-box
  diagnostic finds the combined value in the buffer word of the ROUTE
  right after its heart-out write, and the message-parity diagnostic
  checks heart-out bit by bit, so the three latches lie after the
  combiner's output to memory and outside the parity units. The 1991
  send keeps the same delay across the RUG cycles and the LOADB, LOADA
  and STORE sequences without a ROUTE that it issues between its
  llsrs of cycles 63 and 0, so only ROUTE moves the latches
  [`router-uc.lisp`; research survey §49, findings 1, 2 and 5].
  *Note:* a comment before the first llsr of SPRINT's receive phase
  says that without the register set-up placed there the first llsr
  seems to deliver only zeros, for a reason its author did not know;
  the set-up issues no ROUTE, so the latches above do not explain it,
  and whether the route bus needs time after a ROUTE is unknown
  [`sprint-router.lisp`; research survey §49, finding 10].
  *Inference,* from the comment and both schedules: in the llsr after a
  latch deliver the processors receive the deliver-p the latch
  replaced, in place of the bit the latches would have delivered, and
  from the next llsr on the latched deliver-p selects which rows
  deliver. Every routine read latches deliver twice with one value, so
  that the presented value is the old one rests on the comment alone
  [research survey §49, finding 4].
- **Message parity.** Going forward, parity is generated at the heart's
  input, where it can be put into the message, and checked at its
  output; going backward the roles swap [BETA p. 21]. The parity-errors
  RUG register has two fields, which TMC names forward parity and
  backward parity [BETA p. 17]. Beyond the clearing codes noted above,
  TMC's message-parity diagnostic expects four things
  [`msg-parity-tester.lisp`; research survey §40, finding 7]: after a
  select, the parity generated stays in its field and is sent; a
  checker fed a message and its parity ends at 0 without an error; a
  bit written into the forward-parity field and copied by a LOADA,
  which the diagnostic's comment says puts the bad parity in both of
  the checker's latches, raises the message-parity error under code 5;
  and code 7 latches the bits entering the heart into backward
  message-p. *Inference,* from these expectations: each unit has a
  second latch, which LOADA loads from the unit's field; the unit that
  generates parity going forward keeps its sum in the field named
  backward parity, and the unit that checks it going forward in the
  field named forward parity. Codes 1 and 2 then do what the 1991
  definitions name them, if each name means the unit that generates
  parity in that direction: code 1 clears the forward generator, and
  code 2 the backward generator, which is also the forward checker. The
  swap that TMC's other sources note lies in the fields' names. The
  1991 forward schedule fits: it issues code 1 at
  cycles 1 to 12, while the cube address enters the heart, code 2 at
  cycle 37 when the bank field is two bits long, code 3 after the data
  and code 5 at cycle 24 [`router-uc.lisp`; research survey §40,
  finding 9]. *Inference,* from that schedule and the forward path
  above: the software's message parity covers the bank bits, the
  processor bits and the data, and not the cube address, which each
  wire crossing changes and which BETA says the mechanism could also
  protect [BETA p. 21]. *Inference:* a check compares the checker's
  second latch alone. It raises the error where that latch holds 1 in a
  row whose message-p bit is set, and the bits of the checking ROUTE
  reach the second latch only through the next LOADA. Four facts fit
  it: the 1991 check at cycle 24 is the first ROUTE at which the second
  latch holds the sum through the parity bit, which leaves the heart at
  cycle 22; the Boxer comment below says that the checking ROUTE pushes
  message-p through the checker and that a load before the cancelling
  STORE then gives a false error, which only a second-latch check
  explains; the message-parity diagnostic pumps the parity bit through
  the checker with one more ROUTE and LOADA before it enables the check;
  and a check that also took the checking ROUTE's bits would flag every
  1991 send from its second petit cycle on, since heart-out then holds
  the first bit of the next messages. The diagnostics alone cannot tell
  the two apart, since heart-out holds 0 at each of their checks
  [`router-uc.lisp`, `msg-parity-tester.lisp`; research survey §48,
  finding 6; §49, finding 6]. Going backward the sources disagree. TMC's
  backward router diagnostic clears generation with code 2, selects
  with code 4, clears the checker with code 1 and checks with code 6,
  as the reading above predicts [ARC61 tape 2, cm-optional
  `diagnostics/router/component/f6101/backward-router-tester.lisp`];
  the 1991 backward microcode issues code 1 for both clears and code 2
  to select [ARC61 tape 2, cm-optional
  `paris/hardware/router/f6102/backward.lisp`; research survey §40,
  finding 8]. *Unknown:* which of the two the chips follow. In a 1991
  get no backward message-p bit is set, so the backward check cannot
  raise an error under either reading, and after every get the backward
  pass clears message-p, its comment saying that this avoids false
  parity errors on Boxers in NEWS [`backward.lisp`; research survey
  §40.1, finding 15]. *Note:* a
  comment in the 1991 router microcode says that a Boxer raises the
  message-parity error not in the ROUTE but in the cycles after the
  enabling STORE, until a STORE cancels the check, and the software
  adds a STORE after the checking ALU/route cycle to cancel it
  [`router-uc.lisp`; research survey §40, finding 9].
- **Buffer empty.** During a ROUTE the chip's global pin carries its
  buffer-empty signal, asserted when any of its router buffers holds a
  message [BETA pp. 9, 29], which the microcode uses to test that all
  buffers are empty
  [`router-uc.lisp`] (section 7.6).
- **Determinism.** TMC's verification tools expect two runs of the same
  send to leave identical router state in every chip at every petit
  cycle [ARC61 tape 2, cm-optional
  `verifiers/router/f6103/router-utils.lisp`]. *Inference:* an emulator
  must reproduce the arbitration exactly, not just the delivered data.

*Unknown:*

- what the selection table beside the heart's decision table
  describes; its columns are not named;
- what `xor` does: the 1991 schedule names dimension k at `cycle`
  values 2k and 2k + 13, and the heart diagnostic's switch tests, which
  issue 15 throughout, record nothing that depends on it;
- where deliver-p and the cell addresses act on the ejector's three
  latches: at the second, at the third or at the route bus, which no
  routine read tells apart, since none changes them while a bit it
  keeps is in the latches; whether a backward ROUTE moves the latches;
  and whether the deliver-p a latch deliver presents is the old one, as
  TMC's comment says, or the one it latches (delivery, above; research
  survey §49);
- whether latch deliver also loads empty-p, as TMC's diagnostic says;
- whether ROUTE loads the request register, which BETA allows [BETA
  p. 15]; TMC's grant diagnostic reads the register back after its
  ROUTE and expects the value it wrote, which rules it out for the
  ROUTEs the diagnostic issues [`grant-tester.lisp`; research survey
  §49, finding 7];
- the heart's backward entry from the buffers, its fan-out of a reply
  to combined rows, which registers the chips' mapping of replies to
  processors uses, and the router output going backward, which the
  switch tests do not exercise; TMC's buffer schedules fix the timing
  of the entry and the output by inference only (backward data path,
  above);
- which backward use of message-parity codes 1 and 2 the chips follow
  (message parity, above);
- whether CUBE<3> of the parity command does anything to the router,
  and whether codes 12 to 15 act as 4 to 7 (the parity codes, above);
- the order in which three or more messages for one address combine.

### 7.3 NEWS grids

Paris lets a program arrange each VP set as a NEWS grid of 1 to 31
dimensions [TS90 p. 80]. Neighbor communication along a grid axis uses three
methods at once [TS90 pp. 96-97]:

1. Virtual processors that share a physical processor exchange data by
   rearranging memory within that processor; no communication hardware is
   used.
2. Physical processors on the same chip exchange data through the per-chip
   permutation circuit, without the router.
3. Chips exchange data over hypercube wires. The grid is embedded in the
   hypercube with **Gray-coded** coordinates, so grid neighbors are hypercube
   neighbors; the permutation circuit selects the wires directly instead of
   computing addresses for the router. In NEWS mode, Which-Dims-Send
   values 0 to 11, a chip sends one processor's bit on the one cube wire
   the value names. The Cube-Sel latch picks the processor; every STORE
   loads it with the XOR of the STORE's CUBE field and the RUG's
   Cube-Sel-Xor register [BETA pp. 8, 16, 23-24]. Values 18, for direct
   cube writes, and 19, for routing, drive all twelve wires at once
   [BETA p. 23] (section 7.5). The 1991 NEWS microcode sends each bit
   slice as a loop over the chip's processors that face the neighbouring
   chip, each pass a single microword that issues a STORE setting Cube-Sel
   and sends and latches on the cube wires [ARC61 tape 2, cm-optional
   `paris/hardware/news-scan/f6100/news-uc.lisp`].

In the Technical Summary's example, a 64K machine runs a 2,048 x 2,048 grid
of about four million VPs: 4,096 chips arranged 64 x 64, 16 PEs per chip
arranged 4 x 4, and 64 VPs per PE arranged 8 x 8. For an eastward shift, 7/8
of the work is memory rearrangement, 3/4 of the rest stays on chip, and the
remainder crosses one hypercube wire per chip [TS90 pp. 96-97]. The
permutation circuit can arrange a chip's 16 PEs in many shapes (8 x 2,
1 x 16, 4 x 2 x 2, 2 x 2 x 2 x 2, and so on) [TS90 p. 97].

**The flipper.** The chip specification calls the per-chip permutation
circuit the flipper. It permutes the 16 ALU sum outputs before a STORE
writes them to memory, and each processor then writes either its
permuted sum or its C latch, as its condition selects [BETA p. 19]; the
two RUG read cycles also pass data through it [BETA p. 9]. Two 16-bit
RUG registers control it, Flip0 for the two stages that exchange bits 1
and 2 apart and Flip1 for those 4 and 8 apart [BETA p. 16]. Each of
their 32 bits controls one exchanger, which swaps its two data bits when
the bit is 1 and passes them when it is 0; the four stages of eight
exchangers each feed the next, stage s pairing the bits whose numbers
differ by 2^s [BETA pp. 19-20]. A table of useful settings, the ones the
diagnostics use to test the chip, lists these permutations [BETA p. 20]:

- the identity, and rotations of all 16 outputs by 1 to 15 places
  (FORWARD, BACKWARD and ROTATE-2 to ROTATE-14);
- EAST and WEST, which rotate each group of four outputs by one place
  with wrap-round, in opposite directions in alternate groups;
- NORTH and SOUTH, which move each group of four to the neighbouring
  group, with wrap-round, and reverse its order; NORTH is (7 6 5 4 11 10
  9 8 15 14 13 12 3 2 1 0);
- W, X, Y and Z, which reverse the order within groups of 2, 4, 8 and 16
  outputs; Z equals the full reversal, also listed.

*Inference:* the names and shapes fit a 4 x 4 grid of processors whose
rows are the groups of four, running in alternate directions; the
specification describes no grid, but the 1990 summary's example
arranges a chip's 16 processors 4 x 4 [TS90 p. 97].

The 1991 definitions keep BETA's 32 control bits and 18 of its 25 settings
(the identity, the rotations, W and the full reversal) but give seven of the
names other settings. WEST and EAST rotate every group of four outputs by
one place in the same direction; NORTH and SOUTH are the rotations by four
places, the settings of ROTATE-12 and ROTATE-4; X, Y and Z exchange pairs,
groups of four and halves, so that output i takes the sum of processor i XOR
2, i XOR 4 or i XOR 8. The table adds IFLIP-0 to IFLIP-15, under which
output i takes processor i XOR k [ARC61 tape 2, cm-optional
`defs/beta/f6101/chip-specification.sbin4`; research survey §19].
*Inference:* these settings suit the 1991 layout below, which numbers the
processors of every row on a chip the same way.

In the 1991 microcode's physical two-dimensional layout, the low two bits
of each coordinate select the processor on the chip in plain binary, and
the remaining bits of each coordinate form chip-address bits in the
binary-reflected Gray code, each the XOR of two adjacent coordinate bits
[ARC61 tape 2, cm-optional
`paris/hardware/mechanisms/f6101/vp-mechanism-uc.lisp`]. *Unknown:* how
other geometries assign axis bits to cube dimensions. Paris's
get-from-news wraps around at the ends of an axis: the processor with the
highest coordinate takes its value from coordinate 0, and the reverse in
the other direction [PARIS60 p. 248].

Each axis of a Paris geometry has an ordering. **NEWS order** is the usual
embedding in which processors with adjacent NEWS coordinates are hypercube
neighbors. **Send order** guarantees instead that a smaller NEWS coordinate
means a smaller send address; it is rarely used but suits FFTs. Scans,
spreads, reductions and NEWS sends and gets are allowed only on NEWS-ordered
axes. Axis descriptors also carry a weight (a hint for laying the grid out
for fast communication) and explicit on-chip and off-chip bit counts
[PRN51 p. 43].

### 7.4 Cube swaps

CMIS exposes direct hypercube exchange. In a memory-to-memory cube swap,
for every chip c and every PE p from 0 to 11, the value in PE p of chip c is
sent to PE p of chip c XOR 2^p; PEs 12 to 15 receive undefined values. Each
PE uses its own dimension, so all twelve wires are busy at once [CMIS p. 42].
A transposer-based variant moves 24 values per node across two sets of 12
wires; it is intended for the slicewise model, where each node is one
processor of the communication graph [CMIS pp. 40-41]. SPRINT has no
cube-wire pins of its own: the processor chips carry the transposers'
words across (section 6.2).

### 7.5 Scans, spreads and reductions

Scans compute all partial results (sums, products, maxima, minima, AND, OR,
XOR) along a grid axis; reductions compute only the totals; spreads copy a
value along an axis; multispreads do so across several axes at once
[TS90 pp. 87, 97-98]. By using all twelve hypercube wires of each chip, a
single bit can be spread from one chip to all others in 75 steps, and doing
bit-serial arithmetic on the bits as they pass yields scans with the same
pattern [TS90 p. 98]; *unknown:* what TS90 counts as a step. A 1986 TMC
report describes how reductions and scans are pipelined over the hypercube
[STEELE86].

TS90 says scans are fast because they are "supported by special hardware"
[TS90 p. 87]. The 1991 microcode uses no unit that serves only scans: it
builds them from the processor ALUs, the on-chip flipper and direct writes
to the cube wires, with a RUG cube-control mode that drives all twelve
wires of a chip at once [ARC61 tape 2, cm-optional
`paris/hardware/mechanisms/f6101/cube-ops-uc.lisp`]. *Inference:* TS90's
special hardware is the flipper and that all-wires mode. Global add and count
follow STEELE86: each processor adds its own values, four flipper steps
combine a chip's processors, a bit-serial pipeline over the cube wires
combines the chips, and the microcode reads the result out of one
processor and sends it up the output FIFO [ARC61 tape 2, cm-optional
`paris/hardware/news-scan/f6100/global-count-enum-uc.lisp`; STEELE86 pp. 5,
9, 21]. It reads processor n - 1, where n is the number of dimensions
between chips: processor 11 on a full machine, which has twelve [same
file, `cmi::global-add-internal`]. A comment in the file's
`return-global-sum` macro, which reads the same processor for a
segmented scan, calls it the processor of a chip where the valid sum
resides. The front end sequences scans along NEWS axes in three passes:
each physical processor scans the values of its own virtual processors
along the axis; the per-processor totals are scanned in log steps, one
exchange per axis bit, through the flipper for the axis bits on the chip
and over one cube wire for each axis bit between chips; and each virtual
processor then combines the result with its own partial value [ARC61
tape 2, cm-optional `paris/hardware/news-scan/f6100/scan-news.lisp`]. The
microcode supplies the exchange and combining primitives (same directory,
`scan-news-uc.lisp`).

### 7.6 Global results

The PEs can each emit one bit, combined into a single value that reaches the
sequencer on the **global result bus** [TS90 p. 90]. TS90 lists global
combining, by which the front end obtains the sum, maximum or logical OR
of a value over all processors, among its ways of moving data between
front end and array, without naming the path [TS90 p. 98]; in the 1991
microcode OR and maximum use the global line and sums the cube wires
(below). In the sequencer, the microword can latch the global value
("save global"), branch on it ("saved global" condition), and route the
global output from either the processor array or the sequencer's shift
register [ARC611 `rev-4-uwdefs-ram`, ENC FLD A/B and BR CNTL]. The IMP
instruction that skips work when no processor is selected [IMP p. 18]
tests the OR of all physical context flags this way: it makes each
processor's carry output its context flag, issues a STORE so that the
chips drive the global, latches it two words later and branches on it
[ARC61 tape 2, cm-optional `imps/f6102/mi-control.lisp`].

**One chip's bit.** On a STORE each processor chip latches the NOR over
its 16 processors of (condition latch AND carry out) and drives it, active
low, on its open-drain global pin unless the global enable bit of its RUG
error register is clear [BETA pp. 16, 28-29]. A chip's own OR can also
be read inside the chip, as the RUG SPREAD register [BETA p. 17].
*Inference:* the chips share a line pulled up by a resistor, so the line
is the OR over chips of (some processor has condition and carry both 1).
The router microcode supports this. Before one of its ROUTE cycles it
inserts two idle microwords and gives the ROUTE a carry table of all
zeros, and its comments blame both workarounds on a pull-up resistor on
the matrix board that is too weak to bring the global line up in time
[ARC61 tape 2, cm-optional `paris/hardware/router/f6102/router-uc.lisp`].
The same routine reads
the Com-E flag to learn whether the router granted a send, as BETA
describes that flag [BETA p. 5] (section 4.1).

*Note:* the sources disagree about the condition term. The status
register's description of the latch includes it [BETA p. 16]; the STORE
cycle text and the pin table speak only of the carries [BETA pp. 8, 29].
TMC's 1991 chip test expects the global exactly when carry and condition
are both 1, as p. 16 has it [ARC61 tape 2, cm-optional
`diagnostics/chip/f6102/global-tester.sbin4`].

The pin has two other uses. During a ROUTE it carries the OR of the
chip's MSG-P (message-present) latches, which BETA's pin table calls
buffer empty, active low: a chip that holds a message in a router buffer
asserts the global [BETA pp. 9, 29]. The router microcode tests it to
learn that every buffer is empty (section 7.2). The same pin is also the
chip's I/O line (section 11.1).

**The path to the front end.** Two backplane lines bring the global to
the sequencer [SEQSCH sheets 38, 40-41]. The sequencer sends a global
bit to the Nexus, either the array's or bit 0 of its shift register, as
ENC-FLD-B's GLOBAL-OUT codes select [ARC61 tape 2, cm-optional
`diagnostics/ucode/beta/f6101/uc-shift-register-ucode.lisp`]; the Nexus
returns a global bit, which enters the shift register at bit 31 and the
saved-global latch [SEQSCH sheets 8, 16, 42]. The host reads the saved
global in UCSR0 bit 25 and the received global in bit 26 (section 10.2).
TMC's 1991 test expects both bits to follow bit 0 of the shift register,
one position per shift, when the shift register is selected; no test
that runs checks the entry at bit 31 [ARC61 tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-shift-register.sbin4`, static
analysis; research survey §33]. The microcode relies on 32 shifts, with
the shift register selected, leaving every sequencer of a gang with the
OR of all their shift registers: it uses them to check that ganged
sequencers agree and to broadcast a value [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`]. *Inference:* the
Nexus ORs the global outputs
of the sequencers attached to one front end, as the partitioning
patent's global-signal circuits do. In the patent each microcontroller
has an OR gate whose inputs, chosen through AND gates by the
host-to-array status register, are the global signals of the arrays
connected to the same host [P627 FIG. 5, cols. 7-8]. The sequencer never
drives a global back into the array. SAVE-GLOBAL samples the bit in the
second microinstruction after the STORE or ROUTE, and the
microinstruction between them is lengthened to 11 ticks with CLK-CNTL
GLOBAL-TICK [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/execute-nano-instr.lisp`]; the IMP routine
above stretches the same word to 9 ticks only [ARC61 tape 2, cm-optional
`imps/f6102/mi-control.lisp`]. *Inference:* the stretch lets the global
line settle. A change-log entry in the router microcode records two
no-operation words added before a ROUTE whose buffer-empty signal is
sampled, because after the preceding STORE the board's resistor could
not raise the line in time [ARC61 tape 2, cm-optional
`paris/hardware/router/f6102/router-uc.lisp`]. *Unknown:* how the
sequencer combines its two global lines, and how many ticks the line
needs.

**How the front end gets a result.** Global OR, maximum, minimum and
integer length use the global line one bit at a time, most significant bit
first [ARC61 tape 2, cm-optional
`paris/hardware/integer/f6101/global-ops-uc.lisp`]. Global sums and counts
do not travel on the global line: they are computed over the cube wires
(section 7.5) and read out of one processor.

## 8. The sequencer

This chapter is an overview. The companion document
[The CM-2 Microcode](cm2-manual-microcode.md) is the full reference for
the sequencer hardware, the microword, sequencing, dispatch, traps and
microcode loading.

### 8.1 Role

The sequencer (the CMIS and IMP manuals call it the **microcontroller**, the
driver calls it the **UCC**) is the CPU of the parallel machine. It
[TS90 pp. 89-90; IMP pp. 5-6; TGF p. 4]:

- receives macroinstructions and data from the front end through an
  **input FIFO** and returns results through an **output FIFO**;
- runs microcode from a writable control store, one microinstruction per
  cycle;
- in every cycle broadcasts one nanoinstruction, a memory address and other
  control signals to all nodes of its section;
- computes parallel-memory addresses, which is the main job of its ALU;
- loops over virtual processors, fields and vectors;
- controls the I/O channels.

Its design is a classic bit-slice microprogrammed machine, "a highly
idiosyncratic collection of specialized functional units commanded by a very
wide instruction word" [TGF p. 4]. A 1987 design note, which also calls the
sequencer the UCC, proposes using it as a simple macrocode engine behind a
host-side driver [FEARCH pp. 1-2]; it is a proposal, not a description of
the shipped machine.

### 8.2 Components

The microcode assembler's field documentation describes the sequencer of
the "rev 4" microcontroller and mentions an earlier "alpha microcontroller"
[ARC611 `uc-assembler/beta/f6101/rev-4-uwdefs-ram`]; the schematics of
the rev 4 sequencer board survive, dated from June to August 1987 and
most of them 11 July 1987 [SEQSCH]. Its
components (companion [section 2](cm2-manual-microcode.md#2-the-sequencer-hardware)):

| Component | Description | Source |
|---|---|---|
| Control store (WCS) | writable microinstruction memory of 64K words of 128 bits (eight 64K x 16 static RAM modules), loaded by the front end at cold boot; the driver reads the micro-address as the low 18 bits of the control-store address register, but only bits 15:0 address the store | [TS87 p. 30; ARC611 `sys/cm.c`, `sys/cmreg.h`; SEQSCH sheets 7, 23-25] |
| Microsequencer | IDT49C410A, functionally an AMD 2910 with 16-bit paths and a 33-entry stack; a PAL generates micro-address bits 17:16, which the host sees but the control store ignores | [rev-4-uwdefs; IDT410 pp. 1, 3; SEQSCH sheets 21, 23-25] |
| ALU | two 16-bit IDT49C402A slices forming a 32-bit AMD 2901-style ALU with a 64-entry register file and a Q register | [rev-4-uwdefs; IDT402 pp. 1, 5-8] |
| D-bus | the ALU's external data input; sources listed in companion section 3.5 | [rev-4-uwdefs] |
| Y-bus | the ALU's output, or the D-bus through a bypass; destinations listed in companion section 3.5 | [rev-4-uwdefs; SEQSCH sheet 12] |
| Scratch RAM | 16K words of data memory addressed by a counter that can increment or decrement without the ALU; reloading the counter costs an ALU cycle. The 1991 definitions (`constant.lisp`) give a "REV 5" sequencer 64K words, the CMSS 6.1.2 release notes give 16K words to a rev 4 sequencer and 64K to a rev 5, and cold boot's sizing accepts either (section 16.4) | [IMP p. 21; TGF p. 4; rev-4-uwdefs; ARC61 tape 2, cm-optional `defs/beta/f6101/constant.lisp`; RN612 p. 5; ARC611 `etc.sun4/coldboot-paris`, static analysis] |
| MADDR register | the 20-bit parallel-memory bit address driven to all nodes; loaded from the ALU output, its bits rearranged by the memory-size code (section 5.3) | [rev-4-uwdefs; CMIS p. 7; SEQSCH sheets 10, 29; ARC61 tape 2, cm-optional `diagnostics/microcontroller/f6100/uc-maddr.sbin4`] |
| Bound registers | VP/user and scratch windows, two Am29337 bounds checkers that load their limits from the ALU output and check the address being loaded into MADDR, bits 19:4 (section 5.6) | [rev-4-uwdefs; SEQSCH sheet 30; AMD88 pp. 3-104 to 3-107] |
| Shift register (SR) | 32-bit shift register that shifts toward bit 0, taking the global bit returned by the Nexus in at bit 31; its end bits are branch conditions; bit 0 can drive the global output | [rev-4-uwdefs; SEQSCH sheet 16] |
| Chip select and I/O select registers | select processor chips, boards and I/O devices | [rev-4-uwdefs] |
| Dispatch register | 16 bits loaded from the Y-bus and selectable onto the branch-address bus; the 1991 microcode uses it for computed control transfers and counts: the dispatch code of each front-end macroinstruction, the entry of each IMP step, calls through computed addresses and jump tables, and loop counts loaded into the sequencer's counter (companion sections 4.2, 4.3) | [rev-4-uwdefs; SEQSCH sheet 21; research survey §71, findings 1-4] |
| Op and FP register | readable on the D-bus | [rev-4-uwdefs] |
| Diagnostics register | reflects control signals (write enables, cube controls, page and refresh state, counter modes) | [rev-4-uwdefs] |
| Performance monitor | 40-bit counter of real time, microcycles, page faults or refreshes | [rev-4-uwdefs; IMP pp. 19-20] |
| Time-sharing register | 3 bits the microcode loads (*Note:* the microword documentation makes it a Y-bus destination, while on the board it loads from D-bus bits 2:0; *inference,* from six loads of the 6.1.04 image that put 0 on the Y-bus and the input FIFO's head word on the D-bus: the boards that ran the 1991 microcode load it from the Y-bus [research survey §27, finding 5]; companion sections 2.10, 8.4); bits 1:0 are the state the host reads in status register 0 bits 28:27, bit 2 selects which host request bit, 29 or 30, branch condition 14 tests | [rev-4-uwdefs, YBUS DEST SEL; SEQSCH sheet 4; ARC611 `sys/cm.c`; ARC61 tape 2, cm-optional `paris/hardware/common/f6101/common-ucode-uc.lisp`] |
| Input and output FIFOs | 32-bit words, 512 in each FIFO's chips with one parity bit per word; the input FIFO's head word is prefetched into a holding register, so the host can place 513 words; the output FIFO can be written as low half, high half or whole word, and TMC's 1991 tests expect a word pushed while it is full to be kept | [rev-4-uwdefs; SEQSCH sheets 1, 3; ARC61 tape 2, cm-optional `diagnostics/microcontroller/f6100/uc-fifo.sbin4`; research survey §31] |
| Odd flip-flop | toggles to mark alternate cycles; used for half-memory writes and nanoinstruction bit 15 | [rev-4-uwdefs] |
| Trap, breakpoint and parity logic | trap enable/disable, forced traps and eight trap vectors (section 8.5); a breakpoint bit holds the sequencer until the host sets "continue" in status register 0; odd parity on each microword | [rev-4-uwdefs; SEQSCH sheets 22, 28] |

There are 64 registers, %R0 to %R63 [IMP p. 11]; how the IMP layer assigns
them is in section 13.3.

The drawings show the board of 1987, and TMC's later software records
changes since: bit 89 gained a function (section 8.3); a "REV 5"
sequencer has 64K words of scratch RAM (above); and some sequencers put
a different address bit on MADDR line 18 under the 256K memory code, by
inference a change to the board (section 5.3). The time-sharing
register's bus also differs between the microword documentation and the
drawing (above). The 1987 set is the only drawing of the board among
this manual's sources, and the source search of research survey §14
found no sequencer manual, no field-service guide and no fuse maps of
the board's PALs. *Unknown:* whether the boards that ran the 1991
microcode match the 1987 drawings in everything else (section 22,
question 22).

### 8.3 The microword

The full reference for the microword, with every field, code, bit position
and source, is the companion document
[The CM-2 Microcode](cm2-manual-microcode.md#3-the-128-bit-microword),
section 3. This section is an overview.

A microinstruction is 128 bits, defined as four 32-bit words; bit b of
the microword is bit (b mod 32) of word (b div 32) [rev-4-uwdefs; ARC61
tape 2, cm-optional `uc-assembler/beta/minimal/f6101/minimum-assembler.lisp`].
The field positions were read from the assembler's compiled definitions.
The layout passes checks against the CMOST 6.1.04 image that seven
bit-permuted layouts fail [research survey §13]. On the sequencer board's
drawing the pipeline register takes in the control-store bits, one net per
bit, and puts out nets named for the fields; the bits compared with it,
the CM opcode at bits 82-84 and spares 1 and 6 at bits 110 and 124,
sit at the assembler's positions, and bit 89, STATIC-FPARG-INSTR to the
assembler, is a spare there [SEQSCH sheet 27; research survey §15,
findings 3, 8, 13]. No record compares the drawing with the field table
bit by bit. The fields tile all 128 bits; they overlap only
where the definitions declare subfields or literal overlays. A
restatement of every field and code, with the source of each, is the cm2
research file `research/microword-fields.txt`.

The fields fall into groups (microword bit numbers):

| Group | Fields and bits | Companion section |
|---|---|---|
| ALU | DP-SOURCE 0-2, DP-ALU 3-5, DP-DESTINATION 6-9, DP-CN 10, DP-A 11-16, DP-B 17-22 | 3.4 |
| Buses | YBUS-SRC-SEL 23, DBUS-SRC-SEL 24-27, YBUS-DEST-SEL 28-31 | 3.5 |
| Literal | LIT 32-63, divided by LIT-VERT 64-66 into an ALU truth table, cube and I/O controls, a 16-, 20- or 32-bit literal, a next address or loop count, or a floating-point field | 3.6 |
| Sequencing | SEQ-I 96-99 (the 2910 instruction), BR-CNTL 92-95, INVT-BR 91, BR-BUS-SRC-SEL 100 | 3.7 |
| Timing and housekeeping | CLK-CNTL 112-115, REF-CNTL 116, SYNC-CNTL 117, PERF-MON 120-122 | 3.8 |
| Encoded controls | ENC-FLD-A 101-104, ENC-FLD-B 105-107 | 3.9 |
| Memory address | LD-MADDR 67-69, BOUND-CHK 108, SRAM-W 71 | 3.10 |
| Array | OP 82-87, FLAG 72-75, PMODE 76-79, WE-CNTL 80-81, ARG-INSTR 109, FPARG-INSTR 90, STATIC-FPARG-INSTR 89 | 3.11 |
| Parity, breakpoint, spares | ODD-PARITY 88, BREAKPOINT 70, WCS-SP-1 to -9 at 110, 111, 118, 119, 123-127 | 3.12 |

Points other chapters rely on:

- **Branch conditions.** BR-CNTL selects one of 16 conditions and INVT-BR
  inverts it; the schematics show the multiplexer and its inputs in code
  order [rev-4-uwdefs; SEQSCH sheet 21]. Conditions 8-10, 12 and 13, the
  ALU status, test the result of the previous microword, which a register
  loaded on every microcode clock holds [SEQSCH sheet 21] (companion
  section 2.3).
- **Conditions 6 and 7, the output FIFO.** Both are lines returned to
  the board, not the FIFO chips' own flags. The output-FIFO chips'
  half-full and empty flags enter a flag PAL whose equations are not
  drawn; a design review of December 1986 records that each FIFO's flags
  ("4 each") are combined because the parts are asynchronous [DEF5
  p. 30]. The PAL's outputs LOCAL OFIR and LOCAL OFOR are registered and
  leave on the backplane connector as UC OFIR and GBUS OFOR. Two
  backplane inputs, NEXUS OFIR and NEXUS OF EMPTY, are inverted into NEX
  OFHF and NEX OF EMPTY, and a register turns these into OFIR and OF
  EMPTY, multiplexer inputs 6 and 7 [SEQSCH sheets 2, 3, 21, 38, 42]. So
  condition 6 is true when the Nexus reports the output FIFO half full,
  and condition 7 when it reports it empty [SEQSCH sheets 2, 21, 38]. The
  host reads the same registered signals as UCSR0 bits 24 and 23 [SEQSCH
  sheet 4], which the March 1987 definition calls the composite
  output-FIFO half-full and empty signals of all the sequencers [DEF5
  p. 16]. TMC's 1991 branch tests, run in the diagnostics' set-up, expect
  condition 6 true from 257 words in the output FIFO and condition 7 only
  with no word. 257 is the count at which a 7201A raises its half-full
  flag [ARC61 tape 2, cm-optional
  `diagnostics/microcontroller/f6100/uc-fifo.sbin4`, static analysis;
  IDT7201 pp. 4, 8; research survey §31, finding 5]. The documentation's
  table labels condition 6 OFIR [rev-4-uwdefs; DEF5 p. 3], the name of
  the net at input 6. Its mnemonics and the microcode's wait loops have
  the half-full sense [rev-4-uwdefs; research survey §15]. A design review
  of November 1986 agreed to use the output FIFO's half-full flag where
  OFIR, the not-full flag, had been [DEF5 p. 27].

  *Inference:* that decision changed what the OFIR signals mean without
  renaming them, which is why the label survived; the 1987 definition's
  condition table, still listing code 6 as OFIR [DEF5 p. 3], is
  consistent with it. *Inference:* the test's branch named OFIR is
  condition 6 inverted: the assembler gives a name and its NOT- form one
  code, and three other names show that rule in the 6.1.04 image
  (research survey §31, finding 5). *Inference:* the Nexus combines the
  sequencers' lines, as the 1987 definition's word "composite" says. Its
  hardware wish list likewise asks for each board's FIFO ready bits in
  place of "just the composite ready bit" received from the Nexus [DEF5
  p. 21].

  *Unknown:* how the Nexus combines several sequencers' lines, so the
  threshold the conditions see and which sequencers' FIFOs they cover when
  several are ganged (question 18; research survey §24).
- **Literal and branch address.** Because the next address and the
  dynamic FP instruction share the literal, a microword cannot both
  branch to an arbitrary address and issue a dynamic FP instruction
  [TGF p. 4]. *Inference:* the branch-address bus takes LIT<17:0>
  whatever LIT-VERT selects. Some branch words of the image rely on it
  [research survey §13], and the logic that drives the bus has no
  LIT-VERT input [SEQSCH sheet 22] (companion section 3.6).
- **Memory address.** MADDR is loaded from the ALU output, not from the
  Y-bus [SEQSCH sheets 10, 12, 29]. BOUND-CHK code 0, the default, checks
  the address being loaded against the bound registers (section 5.6). The
  assembler sets code 1, no check, in every microword whose LD-MADDR is 0,
  loading neither MADDR nor a bound register, whatever the source says; a
  word that loads either keeps code 0 unless its source asks for no check
  [ARC611 `cm-optional/uc-assembler/beta/f6101/cm-asm.sbin4`, ASM-PHASE-2;
  research survey §16, finding 41] (companion section 3.10).
- **Errors and traps.** ENC-FLD-A enables, disables and forces traps and
  forces CM parity errors; ENC-FLD-B forces matrix, output-FIFO and
  input-FIFO parity errors; the odd parity of each microword is checked
  [rev-4-uwdefs; SEQSCH sheets 22, 28] (companion sections 3.9, 3.12,
  4.7).
- **Cycle length.** CLK-CNTL gives a cycle length in high-speed clock
  ticks. The board registers the field a second time before the clock
  logic, so a microword's code sets the length of the following sequencer
  cycle, the one in which its nanoinstruction runs on the array
  [SEQSCH sheets 20, 27, 31]; a patch written for the CM-200 describes
  the same pipeline [ARC611 cm-required
  `patch/paris/f6104/ucode-timing-patch.lisp`] (section 9.1; companion
  section 3.8).
- **Spare bits.** Spares 3, 4 and 5 mark three words of each dispatch
  cycle and spare 9 one word of a light-blinking routine; *inference:*
  they are triggers for test equipment, which fits the "mark" bit that
  the March 1987 hardware wish list proposes as a hardware trigger for
  testing [DEF5 p. 21], and TMC's own name for other spares: its
  control-store utilities set "triggers" on three spare bits, and 40
  clock-loop routines of its diagnostic microcode, scope loops for the
  clock system, are documented as triggering on spare 9 [ARC61 tape 2,
  cm-optional `hardware/sequencer/f5301/control-store-utilities.sbin4`,
  `diagnostics/ucode/beta/f6101/uc-loopback-ucode.lisp`; research survey
  §30, finding 11]. On the 1987 board spare 1 (bit
  110) and spare 6 (bit 124) reach only the control-store parity check,
  and the spare line to the processor boards is driven from a constant
  [SEQSCH sheets 27, 28, 35, 36]. Both are set by the 1991 tools, not by
  any hardware need that is known: the assembler sets spare 1 in every
  word whose cycle length it computed, and a CM-200 post-link pass reads
  it; the macro ALU-SIMP sets spare 6 on ALU constants from 64000 to
  65534, for a purpose that is unknown [ARC611
  `cm-optional/uc-assembler/beta/f6101/cm-asm.sbin4`,
  `cm-optional/min-mic/f6102/macros.sbin4`; research survey §16, findings
  36, 43, 44]. Nothing found reads spare 6 beyond the parity check: not
  the 1987 board, the 1991 microcode or the code of the C and Lisp runtimes that handles
  microwords, which moves and compares whole words [research survey §30,
  findings 8-10]. Bit 89 is a spare on the 1987 board and in the 1989
  definitions, and STATIC-FPARG-INSTR in the 1991 assembler: a later
  sequencer change that the microcode probes for at run time (companion
  section 3.12). *Unknown:* whether later boards use bits 110 and 124.

### 8.4 How the nanoinstruction is formed

The full description, with the Beta chip's field layout for every cycle,
is companion section
[3.11](cm2-manual-microcode.md#311-array-fields-and-the-nanoinstruction).

Each cycle the sequencer drives the processor boards with
[rev-4-uwdefs; SEQSCH sheets 29, 31]:

- the 3-bit CM opcode and 3-bit SPRINT opcode from the OP field;
- INSTR<15:0>: INSTR<3:0> from FLAG, INSTR<11:4> from the ALU literal,
  INSTR<14:12> from PMODE<2:0>, and INSTR<15> from PMODE<3>, or from the
  odd flip-flop when a condition the documentation calls "OP6" holds.
  *Inference,* supported by three sources but stated by none: OP6 means
  CM opcode 6, ROUTE, whose bit 15 is its `odd` field [BETA p. 7]; the
  PAL that forms these bits has the odd flip-flop and the CM opcode
  as inputs and an output named ROUTEOP [SEQSCH sheet 31]; and the March
  1987 definition's table of opcodes gives 6 as ROUTE with bit 15 the odd
  flag [DEF5 p. 11]. That definition's equation also required ARG-INSTR
  for the odd-flip-flop term [DEF5 p. 7], a form the 1991 ROUTE words,
  which almost never set ARG-INSTR, could not have run with (research
  survey §21, finding 9; §24). *Inference:* the equation changed after
  March 1987. With
  ARG-INSTR set, each comes from the literal XOR the corresponding Y-bus
  bits. INSTR<16> is their even parity [BETA p. 7];
- FP INSTR<23:0>: the FP static or dynamic literal, optionally XORed with
  Y-bus <23:0>;
- MADDR (the bit address), write enables, cube controls, I/O controls, the
  latch-LED strobe, and LD STAT and STALL for the FPU.

The XOR mechanism is how one microcode routine serves many operations: the
front end passes a truth table or flag number as an argument, the microcode
puts it on the Y-bus, and the microword literal is set to zero so the Y-bus
value passes through unchanged. CMIS instructions take their LOADA, LOADB and
STORE nanoinstruction images as inline arguments in exactly this way
[CMIS p. 14].

### 8.5 Dispatch and traps

The full description is companion
[section 4](cm2-manual-microcode.md#4-sequencing); this is an outline.

A front-end macroinstruction's first FIFO word carries its 12-bit
dispatch code in bits 31:20 (section 12.1). Fixed low addresses set the
sequencer up and enter a **dispatch cycle**: a microcode loop that loads
the dispatch register from input-FIFO bits 31:20 while it waits for a
word, then calls through that register and pops the FIFO. The code is
therefore a control-store address. The **dispatch table** fills
addresses 50-1,299, 1,250 words, one per code in that range [ARC61 tape 2,
cm-optional `defs/beta/f6101/lc-constant.lisp`; research survey §16,
findings 39, 41]; the codes in use run from 51 to 1,155 [ARC611
`microcode-cm2/paris-ucode.mis`]. The entry for a code with a routine
in the layout loaded jumps to the routine's first address, and every
other entry forces a trap. The host loader can choose among variants of
the dispatch cycle by rewriting one word before it restarts the
sequencer [research survey §13; ARC611 `etc.sun4/coldboot-paris`,
static analysis] (companion sections 4.4, 4.5 and 6). *Inference:* the
IMP executor uses the same path.

Eight **trap vectors** sit at 0xFFF0-0xFFF7. Vector 0 is taken on an
error line from the Nexus, which the parity errors raise (*inference:*
it carries the Nexus composite error of status register 1 bit 31, so
the other sequencer errors raise it too), vector 3 on the
microword's forced trap, and vectors 4-7 on the host's request through
UCSR0 bits 12:10 (section 10.3); 1 and 2 are reserved. A trap reaches the
sequencer through its ordinary branch input, the trap logic supplying
both the address and the instruction. The trap sets micro-address bits
17:4 to ones, so the host sees the trap address as 0x3FFF0 + n; the
control store ignores bits 17:16, so the word that runs is the one at
0xFFF0 + n [ARC61 tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-traps.sbin4`; SEQSCH sheets 21-25;
research survey §16]. Companion
[section 4.7](cm2-manual-microcode.md#47-traps) gives the sources, the
gating, the mechanism and what remains unknown.

**Status register 1** records which error occurred; its bits stay set
until the host clears the errors [ARC61 tape 2, cm-optional
`hardware/beta/f5300/ucc-defs.sbin4`; SEQSCH sheet 5]:

| Bits | Meaning |
|---|---|
| 0 | sequencer error (summary) |
| 2:1, 4:3 | CM error and I/O error, upper and lower |
| 5 | microword (control-store) parity error |
| 6 | input-FIFO parity error |
| 9:7 | MADDR below, between and above the bound windows (section 5.6) |
| 11:10 | read-data parity error, INSTR bits 7:0 and 15:8 |
| 12, 13 | scratch-RAM pointer overflow, underflow |
| 14 | sequencer stack full |
| 15 | scratch-RAM parity error |
| 17:16 | thermal warnings |
| 18 | microcode-generated (forced) trap |
| 19 | input-FIFO output register ready |
| 20 | sync error (a glitch on the Nexus clock) |
| 30:21 | reserved; undriven on the drawing, so the bus pull-ups make them read 1 |
| 31 | Nexus composite error |

Bit 31 is the net NEXUS EXPTN and bit 0 the sequencer's LOCAL ERR
[SEQSCH sheet 5]. The diagnostics expect the forced trap and the two
parity errors each to set bits 0 and 31 as well as their own bit
[ARC61 tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-traps.sbin4`]; *inference:* every
other error does the same (companion section 4.7).

## 9. Timing

### 9.1 Clocks

The CM clock frequency is a configuration parameter: 7 MHz for a CM-2,
8 or 10 MHz for a CM-200 [RN611 p. 12]. A 1992 CM-2 diagnostic run reports
"CM speed = 7.00 MHz" [RN611 p. 31]. The CMSS 6.1 sample machine
configuration names the clock by the crystal location in use (4, 5 or
7 MHz, or external, for a CM-2) and, in comments that also cover the CM-1,
says that only one crystal is shipped and that 4 MHz is the value to use
[ARC61 tape 1, cm-required `configuration/sample-configuration.lisp`].
*Note:* the CMOST 6.1.1 release notes correct the CMOST 6.1 System
Administrator's Guide, which gives 4 MHz as a CM-2's clock-speed setting,
to 7 MHz [RN611 p. 12]. "4 MHz" is a crystal name from the rev 2 Nexus:
the rev 3 Nexus software maps both the 4 MHz and the 7 MHz setting to its
clock code 0, for
compatibility with rev 2 configurations, and code 0 selects 7 MHz on a
CM-2 [ARC61 tape 2, cm-optional `boot/beta/f6101/nexus-support.lisp`,
`hardware/nexus/diagnostics/f6100/test-rev-3-nexus.lisp`]. The Nexus's
2-bit clock select (section 3.3) offers three crystals and an external
clock: 7, 8 and 8.5 MHz on a CM-2, 8, 10 and 10.5 MHz on a CM-200
[ARC611 cm-required `patch/paris/f6104/nexus-clock-patch.lisp`]. Section
16.6 gives the clock keywords the 6.1.04 software accepts and how
`cmpowerup` applies them. The
convolution-compiler paper says the FPU runs at the basic CM-2 clock rate,
"about 8 MHz" [TGF p. 4], and reports measurements made at 7 MHz
[TGF p. 11]. HA88's examples assume 6.5 MHz [HA88 p. 12], the rate of
the interface patent's cycle schedules (section 6.2).

The Nexus supplies two clocks to every sequencer, a high-speed clock and a
low-speed clock, and the sequencer board does not divide one from the
other [SEQSCH sheets 20, 42]. The low-speed clock is the CM clock: TMC's
timer calibration counts low-speed ticks per second and reports the result
as the CM clock speed [ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/new-timer.lisp`]. One CM clock period is 4
high-speed ticks. Five TMC sources agree on that ratio: comments in the
microcode give a 28 MHz high-speed clock for a 7 MHz machine, time a loop
of 19 ticks as 720 ns at 6.6 MHz and 87 short cycles as 13 us, and the
microword documentation gives the real-time count as 125 ns, 4
high-speed ticks [ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/bitblt.lisp`, `hodgepodge-uc.lisp`;
`cmis/uc/f6101/mi-news.lisp`, `mi-read-write.lisp`; rev-4-uwdefs, PERF
MON]. A clock FPLS on the sequencer board, running on the high-speed
clock, makes the microcode clock and the other board clocks from the
CLK-CNTL field; the tick count each code selects is in its program, which
is not on the drawings [SEQSCH sheet 20].

The sequencer counts time in **high-speed clock ticks**. A microinstruction
lasts 4 ticks unless something lengthens it; CLK CNTL codes select 5 to 12
or 14 ticks [rev-4-uwdefs]. The IMP manual gives 4 to 13 ticks, with four
"by far the most common" [IMP p. 19]. TMC's 1991 clock test runs 4,000
words of each of nine CLK CNTL codes, those the table gives 4 to 11 and
14 ticks, and expects about N × 1,000 real-time counts for the code
named N ticks. It names each code by the table's mnemonic and states no
counting unit, so it restates the table rather than measuring it, and it
does not test the 12-tick code. *Inference:* the counts are the table's
tick count for each of those nine codes at one count per 4 ticks
[ARC61 tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-performance-monitor.sbin4`, static
analysis; research survey §33]. The board registers CLK CNTL a second
time before the clock logic, so a microword's code sets the length of the
next sequencer cycle, the one in which that microword's nanoinstruction runs
on the array [SEQSCH sheets 20, 27, 31]; a 1991 patch written for the
CM-200 lengthens "the CM part" of one word to give the next word's
sequencer work more time [ARC611 cm-required
`patch/paris/f6104/ucode-timing-patch.lisp`], and ARC611's CM-2 image
carries the same lengthened words (research survey §18.3).
The assembler computes a length from the CM and SPRINT opcodes and related
bits, using tables of "fast" stores and RUG operations and of operations
after which refresh is forbidden [ARC611
`uc-assembler/beta/f6101/compute-length-of-cycle`]. It stores that length
only in a microword whose OP field (the CM and SPRINT opcodes) is nonzero
and whose source does not name CLK CNTL, and marks such words with spare bit
110; a word with OP 0 keeps the default, 4 ticks. After linking, a pass
gives 6 ticks to every 4-tick word whose cube control has the even
side send and the odd side latch, or the reverse (CUBE-CNTL-SF 2 or 3,
SENDREVEN-LATCHRODD and SENDRODD-LATCHREVEN [rev-4-uwdefs, CUBE CNTL];
section 7.1 reads even and odd as groups of chips), on the CM-2 and the
CM-200; on the CM-200 only, a second pass
shortens marked 7-tick writes to 6 ticks [ARC611
`cm-optional/uc-assembler/beta/f6101/cm-asm.sbin4`; ARC61 tape 2,
cm-optional `uc-assembler/beta/minimal/f6101/link-paris.lisp`]. In the
6.1.04 image every reachable marked word carries the computed length or the
pass's 6 ticks, and the other words that differ from the rule name CLK CNTL
in their source [research survey §16, finding 42].

The microword documentation gives the performance monitor's real-time
count as one count every 4 high-speed ticks, 125 ns [rev-4-uwdefs, PERF
MON], which makes 4 ticks one period of an 8 MHz clock. The IMP manual
says the counted clock is the crystal divided by four, which agrees, but
gives each count as 500 ns on an 8 MHz machine [IMP pp. 19-20], four times
too long. *Inference:* the 500 ns is a slip for 125 ns. TMC's 1991 clock
test expects counts that fit 125 ns, one count per 4 ticks, with the
table's lengths; that reading is itself an inference (above), and the
test is a second TMC statement for the rate, not a measurement. A
recorded run is a measurement: `cmverify`'s calibrated 7.00 MHz [RN611 p. 31] is a
real-time count of about 7 million a second, as the front end's clock
measured it, which rules out 500 ns per count and a count on every
tick whatever the machine's clock. *Inference:* if that machine ran at
7 MHz, it fits one count per 4 ticks. The user's guide's unrounded
7.04633 MHz [UG61 p. 104], printed by a routine not identified, agrees
if it was computed the same way (section 18; research survey §54).
*Note:* the overflow figures on p. 20 fit neither rate. That page says that when
the counter counts high-speed clock ticks the low 32 bits overflow after
132 seconds, where 2^32 counts take 537 seconds at 125 ns and 2,147 at
500 ns; and that counting microcycles will not overflow the 40-bit
counter for more than 23 days, where 2^40 microcycles of 125 ns take
about 1.6 days [IMP p. 20]. 132 seconds is close to 2^32 periods of a
32 MHz clock, 134 seconds, which is the high-speed clock of an 8 MHz
machine. The figure thus fits the mode's name, a count per high-speed
tick, rather than the manual's own description of the mode as the
crystal divided by four [IMP pp. 19-20]; *inference:* it was worked out
for a count on every high-speed tick. The board drawings cannot
settle the rate, because the counter's clock comes from a programmed
state machine whose program is not drawn (section 9.4).

The published bit-serial speed agrees with 4 ticks per CM clock. Under the
assembler's rule a LOADB and a LOADA take 4 ticks each and a STORE 7 [ARC611
`uc-assembler/beta/f6101/compute-length-of-cycle`], and the image mostly
follows the rule (companion section
[3.13](cm2-manual-microcode.md#313-synthetic-examples)). One bit then takes
15 ticks, 469 ns at 8 MHz or 536 ns at 7 MHz, matching "about half a
microsecond per bit" [TS90 p. 93]. At 7 MHz, 32 bits take 17 us, which with
some microseconds of overhead fits the 26 us of a 32-bit add (section
1.2). A normal 4-tick microcycle is therefore one period
of the CM clock, 143 ns on a 7 MHz CM-2.

*Inference,* from the same rule and the page-fault rule [IMP p. 19]: when
A and B lie on different DRAM pages, each LOADB follows a STORE on A's
page and each LOADA a LOADB on B's page, so both reads are page faults of
8 ticks and a bit takes 23 ticks instead of 15. A constant operand takes
four cycles per bit, LOADA, LOADI, LOADB and STORE (section 4.4): 19 ticks
when all four address one page. With B on another page the LOADB is a
page fault and a bit takes 23 ticks, provided the LOADA, whose address
does not matter, uses the page of the store address.

### 9.2 What lengthens a cycle

[IMP p. 19]:

- writing CM memory: 8 ticks instead of 4 (the assembler's rule gives a
  STORE 7 ticks, and the image mostly follows it; section 9.1; a comment
  in the graphics microcode also counts a STORE as 8 ticks [ARC61 tape 2,
  cm-optional `paris/hardware/random/f6102/bitblt.lisp`]);
- reading CM memory on a different DRAM page than the previous access
  (page fault): 8 ticks;
- a refresh cycle: 4 or 8 ticks, overall 3.5% of time (7% with Rev 2 Nexus
  boards);
- explicitly longer cycles requested by CLK CNTL, up to 13 or 14 ticks
  (the IMP manual says 13; the microword table lists 14).

The clock state machine receives no line of the nanoinstruction, no
write enable and no other control that the sequencer sends to the
array. Its inputs are the word's CLK CNTL, REF CNTL and SYNC CNTL,
registered a second time (section 9.1); the run, breakpoint and
continue controls; a trap signal and the new-page signal; the Nexus's
refresh request; and the Nexus's low-speed clock. Three of its inputs
have no net drawn [SEQSCH sheet 20; research survey §27, finding 7].
*Inference:* a write has no length of its own: like any cycle, it lasts
what its word's CLK CNTL code selects, with whatever a new page or a
refresh adds, and the assembler gives a STORE the 7-tick code (section
9.1). This holds if the three undrawn inputs are unused and if the
boards that ran the 1991 microcode match the 1987 drawing here (section
22, question 22).

*Unknown:* the tick count the board gives each CLK CNTL code, which the
clock state machine's program sets and the drawings do not show (section
9.1), where TMC's 1991 clock test expects counts that fit the table's
count for nine of the ten codes at one count per 4 ticks, an inference,
and with it whether the code the assembler gives a STORE
lasts 7 ticks, as the microword table says, or 8, as the IMP manual and
the graphics comment count a write; how often the Nexus requests a
refresh, which the IMP manual gives only as a share of time, and what a
refresh costs, 4 or 8 ticks by the IMP manual, where the clock test
admits only 8 to 12, an inference from its bounds at that rate (section
5.4); and the performance monitor's real-time rate, which section 9.1
takes as one count per 4 ticks by reading the IMP manual's 500 ns as a
slip, an inference that the clock test's counts fit when read with the
table's lengths, and that `cmverify`'s recorded 7.00 MHz fits if that
machine ran at 7 MHz, while ruling out 500 ns whatever its clock
(sections 18 and 22, question 24; research survey §54).

### 9.3 Published operation costs

| Operation | Cost | Source |
|---|---|---|
| bit-serial operation | about 0.5 us per bit plus overhead | [TS90 p. 93] |
| 32-bit integer add | about 26 us, 2,500 million a second; TS87 p. 25 and TS90 give 21 us, by inference the move's time (section 1.2) | [TS87 pp. 17, 64] |
| 32-bit move | about 21 us, 3,000 million a second | [TS87 pp. 17, 64] |
| floating-point add or multiply | 5 stages of 32 cycles; 3N+2 stages at VP ratio N | [TS90 pp. 93-94] |
| memory-to-memory cube swap | 0.75 us per bit (same DRAM page), 1.05 us otherwise; 25 or 34 us for 32 bits | [CMIS p. 42] |
| transposer cube swap (24 values) | 26 (unit garbled in the scan; "ms" as printed, microseconds likely) | [CMIS p. 41] |
| IMP register push or pop | 5 cycles; masked multi-register push/pop about 40 cycles | [IMP pp. 12-13] |
| IMP coroutine call | 3 cycles plus 3 to return | [IMP p. 15] |
| IMP increment pointer | 1 cycle (add constant: 2) | [IMP p. 18] |
| IMP skip-if-none-selected | 6 cycles when not taken | [IMP p. 18] |
| one-to-one routing of 65,536 32-bit messages | about 800 us | [COMM p. 15] |
| spread one bit from one chip to all chips | 75 steps | [TS90 p. 98] |
| front end to sequencer scalar transfers | about 2.5-3.5 MB/s | [OS88 p. 3] |

### 9.4 The performance monitor

A 40-bit counter can count real time, microcycles, page faults or refreshes.
Microcode can clear, start, stop, increment and read it, and the IMP library
exposes it to the front end, which receives it as two FIFO words (low 32
bits, then high 8 bits) [IMP pp. 19-20; rev-4-uwdefs]. The counter is how
TMC measured the timings above, and it is a ready-made probe for checking an
emulator's timing against original software. The CM timers that programs use
rest on it: the CMOST 6.1.1 release notes report a fix for timings under
timesharing that came out wrong, even negative, because the counter was
reloaded incorrectly when a process was switched back in [RN611 p. 12]. The
counter is thus part of the process state that a context switch restores.

On the 1987 board the counter has a clock of its own. A second
programmed logic sequencer, labelled the PM clock state machine, runs on
the high-speed clock and makes the counter's clock from the counting
mode, the cycle-length code, the refresh, page and sync signals and the
Nexus low-speed clock [SEQSCH sheet 15]. Its program is not on the
drawing, so the count rate in each mode is not drawn either; TMC's 1991
clock test expects counts that fit one real-time count per 4 ticks, an
inference (section 9.1). The
same diagnostic expects the counter to read back all 40 bits, a single
increment to add one with carry and to wrap from all ones to 0, the
clear to leave 0, and the page-fault mode to count one fault for each
MADDR load that opens a new row in normal page mode, none in "fault
never" and some in "fault always" [ARC61 tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-performance-monitor.sbin4`, static
analysis; research survey §33]. The main
clock state machine also puts out a constant clock beside the microcode
clock, which clocks the error and status logic [SEQSCH sheets 2, 4, 20,
22]
(companion section
[3.8](cm2-manual-microcode.md#38-cycle-length-refresh-synchronization-and-the-performance-monitor)).

## 10. The front-end interface

### 10.1 The FEBI

The front end talks to the CM through the **Front-End Bus Interface**
(FEBI), a board on the front end's own I/O bus: VMEbus on a Sun-4 and
VAXBI on a VAX [TS90 p. 21; TS87 p. 30]. The 1987 summary also offers a
FEBI for Symbolics 3600 Lisp machines, whose registers appear in the Lisp
address space, without naming the bus it plugs into [TS87 pp. 28,
30-31]. Each front end's bus interface is linked to the Nexus, and the
Nexus to the sequencers [TS87 p. 10, Figure 1]. TMC's software calls the
link from the FEBI to the Nexus the HBUS and the link from the Nexus to
each sequencer the GBUS [ARC61 tape 1, cm-required
`hardware/vmefebi/f6100/vmefebi-code.lisp`; ARC611 `sys/cm.c`]. Both run
in cables: the FEBI code names a problem with the HBUS cables as one
cause of an HBUS error or timeout [`vmefebi-code.lisp`], and the
sequencer error handler names the GBUS cables from the Nexus to the
sequencer [ARC61 tape 2, cm-optional
`hardware/error/f6101/sequencer-error.lisp`].

The front end sees sixteen CM registers: four control the Nexus and twelve
reach registers of the attached sequencer(s), two of which read and write
the sequencer's FIFOs; each component also has a few status and
configuration registers [OS88 p. 5]. TMC's Lisp layer numbers them 0-15:
8 and 9 read and write Nexus register R0, 10 and 11 read and write R1-R3
(section 3.3), 1 writes the sequencer's input FIFO and 4 reads its output
FIFO, 2 writes and 5 reads UCSR0, 6 and 7 read UCSR1 and UCSR2, and 12-15
read and write the control-store address and data registers; 0 and 3
name no register of the VME FEBI [ARC61 tape 1, cm-required
`hardware/vmefebi/f6100/vmefebi-low-level.c`]. *Inference:* the number is
the HBUS register-select code. The March 1987 microcontroller definition
names a 4-bit select, RSEL<3:0>, and gives codes 1, 2, 4, 5, 6 and 12-15
to the same registers; its codes 8 and 9 also read and write Nexus
status, while 7, 10 and 11 were assigned differently or not at all
[DEF5 p. 14]. The registers are mapped directly into the
address space of the process attached to the CM, so CM instructions are
plain memory stores with no system call [OS88 p. 6; TS87 p. 30]. There is no
DMA: transfers are small scalar writes from the CPU, at about 2.5-3.5 MB/s
[OS88 p. 3].

### 10.2 The Sun VME FEBI register block

The SunOS driver header describes the registers of the "vmefebi" board,
Rev 2 of May 1988 [ARC611 `sys/cmreg.h`]. Each register is decoded over a
1 KB window (256 32-bit words); every address in the window reaches the same
register. The board's base address is set by eight DIP switches for VME
address bits A23-A16, where a switch that is on gives 0; a label on the
board gives the default as 0x800000 [VMEPH photo 01]. The driver's kernel
configuration agrees: A24 space at 0x800000, plus 0x10000 per unit
(research survey §7, §14). A corrected board does not answer the same
address in A32 space: `vbutil`'s address-mode test maps it through the A32 device
and reports a board that answers its read there without a bus error as
needing an "AMODE ECO" [ARC611 `etc.sun4/vbutil`, `_TestAmode`, static analysis;
research survey §26, finding 9].

| Offset | Register | Access |
|---|---|---|
| `0x0000` | control/status register (CSR) | read/write |
| `0x0400` | interrupt vector | read/write |
| `0x0800` | last HBUS data | read/write |
| `0x0C00` | HBUS status (HSTAT) | read only |
| `0x1000` | Nexus status | read/write |
| `0x1400` | Nexus shadow: Nexus register R1, R2 or R3, as R0's access field selects (section 3.3) | read/write |
| `0x1800` | microcontroller status register 0 (UCSR0) | read/write |
| `0x1C00` | microcontroller status register 1 | read only |
| `0x2000` | microcontroller status register 2 (CM-1 only) | read only |
| `0x2400` | microcontroller control-store address (UCCSA) | read/write |
| `0x2800` | microcontroller control-store data (UCCSD) | read/write |
| `0x2C00` | HBUS no-op (forces timeout errors) | |
| `0x3000`-`0x3FFF` | reserved | |
| `0x4000` | microcontroller input/output FIFO (UCFIFO) | read/write |
| `0x4400`-`0x7FFF` | reserved | |
| `0x8000` | EEPROM: 2,048 bytes, one in the low 8 bits of each word at `0x8000`-`0x9FFC`; the window reserves 8,192 words | read/write |

The block is 64 KB. Software registers kept by the driver are mapped
immediately after it [ARC611 `sys/cmreg.h`]. The "HBUS" is the bus from the
FEBI to the Nexus, which passes accesses on to a sequencer over the GBUS
(section 10.1). The FIFO is a single register:
writes go to the sequencer's input FIFO, reads come from its output FIFO.

**Interrupt vector.** The register holds a full 32-bit word: `vbutil`'s
walking-ones test of it writes and reads back every bit, with none
excluded, and counts any difference as an error [ARC611
`etc.sun4/vbutil`, `_WalkOnesVEC`, `_RegWalk1s`, static analysis]. The
driver writes the vector at every reset of the board, an 8-bit number
from its kernel configuration: 0x83, 0x85, 0x87 and 0x89 for units 0-3
[ARC611 `sys/cm.c`, `cmreset`; `sys/cm.config.sun4`; research survey
§26, finding 1]. *Inference:* the board supplies the low 8 bits as the
vector when the front end acknowledges its interrupt. *Unknown:* the
width of that acknowledge and any use of the upper 24 bits.

**CSR bits** [ARC611 `sys/cmreg.h`]: interrupt level and HBUS timeout value
in the low byte; a master interrupt enable and enables for input FIFO empty,
input FIFO ready, output FIFO ready, access error, HBUS timeout, HBUS parity
error and CM exception; force-parity-error, bus-error-on-timeout,
check-parity, disable-HBUS-on-error, asynchronous-HBUS and HBUS-enable
controls; EEPROM busy and write enable; soft reset; and in the top byte the
latched interrupt conditions (input FIFO empty, input FIFO ready, output
FIFO ready, HBUS dirty, access error, timeout, parity error, CM exception).
In bit order: 3:0 HBUS time limit, 6:4 interrupt level, 7 master interrupt
enable, 8-10 and 12-15 the interrupt enables, 11 force parity error, 16 bus
error on timeout, 17 check parity, 18 disable the HBUS on error, 19
asynchronous HBUS, 20 HBUS enable, 21 EEPROM not busy (read only), 22 EEPROM
write enable, 23 soft reset, 24-26 and 28-31 the latched conditions, 27 HBUS
dirty; the low 24 bits are read/write [ARC611 `sys/cmreg.h`; ARC61 tape 2,
cm-optional `hardware/defs/f5300/febi-code-defs.sbin4`]. *Inference:*
writing a one clears a latched condition. No document states the rule, but
every program that clears one behaves so: before every Nexus status read the
driver writes the CSR with ones in all of them except HBUS dirty, and treats
an access error, timeout or parity error still latched after the read as a
failed read; its macro for resetting HBUS dirty writes a one there with the
others zero; its reset and its interrupt handler write back the CSR value
they have just read [ARC611 `sys/cm.c`]; `vbutil` clears HBUS dirty the same
way [ARC611 `etc.sun4/vbutil`, static analysis]; and `coldboot-paris` writes
the input- or output-FIFO-ready bit just before it enables the matching
interrupt [research survey §11]. The driver's default enables HBUS signals,
parity checking, asynchronous operation and the master interrupt, with
HBUS time-limit code 2 and interrupt level 3 in the low byte, the word
0x001A00B2; error interrupts stay off because user code checks for
errors itself. It leaves disable-HBUS-on-error clear, as does every
program examined; TMC's
Lisp FEBI code stopped setting it because, its comment says, a host with
the bit set could not reach the Nexus after a CM error, which its error
handling must always be able to do [ARC611 `sys/cmreg.h`; ARC61 tape 1,
cm-required `hardware/vmefebi/f6100/vmefebi-code.lisp`; research survey
§26, finding 3]. *Inference:* with the bit set, a CM exception is among
the conditions that disable the HBUS. An access to
the HBUS no-op register, or to any HBUS register while HBUS enable is clear,
sets the latched timeout; a write to HSTAT, UCSR1 or UCSR2 sets the latched
access error without reaching the HBUS [ARC611 `etc.sun4/vbutil`, static
analysis]. The test of the access error makes that write a 16-bit store
to the first half of the register, while its timeout tests store whole
words [same source, `_test_access_err`; research survey §26, finding 9].
The driver and the Lisp layer access the board only with 32-bit words
[ARC611 `sys/cmreg.h`; ARC61 tape 1, cm-required
`hardware/vmefebi/f6100/ptr-ref.lisp`].

**Latching.** A latched FIFO condition is set whenever its condition
holds, whether or not its interrupt is enabled, and still reads set after a clear while the
condition lasts. `vbutil` clears every latch with all enables off and
then, for each FIFO condition that HSTAT shows, requires its latch to read
set, counting an error otherwise; its interrupt test clears the latches,
enables one FIFO condition at a time and requires both the latch and the
interrupt [ARC611 `etc.sun4/vbutil`, `_IllegalOps`, `_InterruptTest`,
static analysis; research survey §26, finding 5]. *Note:* the header
describes the input-FIFO-empty and output-FIFO-ready conditions as the
FIFO having "became" empty or ready [ARC611 `sys/cmreg.h`], wording that
suggests an event but states no rule for a clear. For the CM exception
the interrupt test expects the interrupt in the same way, but both of
`vbutil`'s checks of its latch read the input-FIFO-empty bit instead, and
TMC's Lisp error report has a message for an exception present while its
latch is clear [`vmefebi-code.lisp`]; whether the CM-exception latch
follows the same rule is *unknown*.

**HBUS dirty.** The driver's idle timer samples and clears the bit every
1/100 s and counts each tick in which it was set as a tick in which, in
the words of the accounting record's definition, the input FIFO "had
been used"; the VAX build of the driver
gets the same count from the hardware's modified bit of the page that
holds that interface's FIFO register [ARC611 `sys/cm.c`, `IdleTimer`;
`sys/cmacct.h`; `sys/cmreg.h`]. `vbutil` reports a board on which a Nexus
status read sets the bit as needing an "HDIRTY ECO" [ARC611
`etc.sun4/vbutil`, static analysis]. *Inference:* the bit records use
of the FIFO register, not every HBUS access, and reads of Nexus R0 and
of UCSR0 do not set it. In each tick, right after sampling and clearing
the bit, the driver reads both whenever accounting runs and the process
has sequencers attached. If those reads set the bit, the next tick would
always find it set, and every such tick would count as busy; yet a
sample accounting record in TMC's manual page counts the input FIFO busy
in 7,806 of the process's 8,084 active ticks, not all of them [ARC611
`man/CMOST/man8/cm-acctd.8`; research survey §26, finding 9].
*Unknown:* the unit of the time limit, what asynchronous mode changes,
whether soft reset clears itself, which conditions disable the HBUS when
bit 18 is set (a CM exception, by the inference above) and what enables
it again, whether output-FIFO reads or other sequencer register accesses
set HBUS dirty, and whether a 32-bit write to HSTAT, UCSR1 or UCSR2, or
a 16-bit access to any other register, sets the access error: the test
changes the register and the width together.

**FIFO accesses.** The sequencer board acknowledges every FIFO access,
whatever its FIFOs hold. The GBUS decode PAL U219 makes the board's
acknowledge and its FIFO strobes. Its only inputs are the register select,
the GBUS clock and a delay-line tap, and its acknowledge driver is always
enabled [SEQSCH sheets 7, 8]. Its equations are not drawn, but it has no
input from the FIFOs, so a FIFO access does not time out at the board.
What a read of an empty output FIFO does at the Nexus or the FEBI is
*unknown* (section 12.1) [research survey §31, findings 3, 6, 7].

**EEPROM.** The FEBI's EEPROM holds a free-text maintenance log. `vbutil`
prints it up to the first zero byte and appends a time stamp and the
operator's text, and reports the log full at offset `0xA000`; a write
waits for the CSR's EEPROM-not-busy bit with its write enable set. The
driver never touches the EEPROM, and no other program examined reads it
[ARC611 `etc.sun4/vbutil`, strings and static analysis; `sys/cm.c`].
*Inference:* an all-zero EEPROM is an empty log, and offsets `0xA000`
and above alias the 2,048-byte device. The board carries an Atmel
AT28C17 [VMEPH photo 05]; *inference:* this is the EEPROM, since that
part number names a 2K x 8 device, which agrees with the header's 2,048
bytes (no data sheet was consulted). *Unknown:* the factory contents.

**HSTAT bits** [ARC611 `sys/cmreg.h`]: 0 input FIFO ready, 1 input FIFO
empty, 2 HBUS error pending, 3 output FIFO ready, 4 HBUS-disabled error,
5 CM exception, 7 "input ready with no pending error", 11:8 the
register-select code of the last transaction, 12 its odd parity bit and
13 its "parity valid" bit, and 15 "output ready with no pending error".
Input FIFO ready means the sequencer's 512-word input FIFO has
room for at least 256 words, and output FIFO ready that the output FIFO is
not empty [ARC61 tape 1, cm-required
`hardware/vmefebi/f6100/vmefebi-code.lisp`; SEQSCH sheet 1]. Bits 0, 1,
3 and 5 show the present state, of which the CSR holds the latched
copies: the driver polls bit 0 in a loop and reads bits 1 and 5 for the
present condition, the Lisp FIFO tests read HSTAT for the FIFOs' present
state, and the Lisp error report tells an exception the CM is signalling,
bit 5 set, from one no longer present, only the CSR's latch set [ARC611
`sys/cm.c`, `CheckEvent`; `vmefebi-code.lisp`]. Bits 11:8, 12 and 13
describe the last HBUS transaction, and no program tests bit 13
[ARC611 `sys/cmreg.h`; research survey §26, finding 4]. *Inference:*
bit 13 records a parity-valid indication that came with the last
transfer, as the GBUS carries a parity-valid line [SEQSCH sheet 42].
The VME FEBI leaves the CM exception out of bit 15, so
software tests bit 5 as well [`vmefebi-code.lisp`]. *Inference:* room for 256
words is the input-FIFO chips' half-full flags high, since a 7201A keeps
that output high while it holds 256 words or fewer [IDT7201 p. 4]. On
the board, though, those flags and the full flags enter only a flag PAL
whose equations are not drawn, and its output GBUS IFIR leaves on the
backplane connector [SEQSCH sheets 2, 42], so the exact rule is
*unknown*.

**UCSR0 bits** [ARC611 `sys/cm.c`; ARC61 tape 2, cm-optional
`hardware/beta/f5300/ucc-defs.sbin4`; SEQSCH sheet 4]:

| Bits | Meaning |
|---|---|
| 0, 1, 2, 3 | run, reset, reset error, diagnostic mode |
| 4 | breakpoint reached |
| 5 | continue: releases the microword breakpoint [rev-4-uwdefs] |
| 8:6 | masks for sequencer, CM and I/O errors |
| 9 | control-store register control: the control-store registers show the saved micro-address and microword of a trap (section 8.5) |
| 12:10 | front-end trap request (write only; reads 0) |
| 14:13 | register mode: which sequencer register the UCCSA window reaches (section 10.3) |
| 15 | Nexus I/O ready |
| 16, 17, 18 | sequencer input FIFO full, half full, empty |
| 19, 20, 21 | sequencer output FIFO full, half full, empty |
| 22, 23, 24 | Nexus input FIFO empty, Nexus output FIFO empty, Nexus output FIFO half full |
| 25, 26 | saved global, received global (section 7.6) |
| 28:27 | sequencer-to-host time-sharing state: 1 idle, 2 suspending, 3 looping |
| 30:29 | host-to-sequencer time-sharing request: bit 29 suspend, bit 30 FIFO loop |
| 31 | Nexus input FIFO half full |

On the rev 4 board the host reads bits 16-21 through non-inverting
buffers from the board's own status nets, in the senses the table gives:
bits 16, 17, 20 and 21 are outputs of the flag PAL U186 (LOCAL IF FULL,
LOCAL IFHF, LOCAL OFIR and LOCAL OF EMPTY), bit 18 an output of the input
FIFO's read PAL (LOCAL IF EMPTY) and bit 19 an output of the output
FIFO's write PAL (LOCAL OFFF) [SEQSCH sheets 1-4]. Bits 23 and 24 are
the registered Nexus signals that are also branch conditions 7 and 6
(section 8.3) [SEQSCH sheets 2, 4]. The March 1987 microcontroller
definition named bits 16, 18, 19 and 21 in the ready sense (input FIFO
ready to accept, input FIFO holding data, and the same for the output
FIFO), the inverse of full and empty. It already gave bits 17 and 20 the
half-full sense [DEF5 pp. 15-16]. TMC's 1991 FIFO test reads all six in
the table's sense, set when full, half full or empty, and gives their
thresholds:

- bits 17 and 20 are set from 257 words in the chips;
- bits 16 and 19 are set at 512;
- bit 21 is set with no word in the output FIFO;
- bit 18 reads set while the input chips are empty, even when the
  prefetched holding register holds a word (section 12.1).

The 1991 software's own names for bits 16-21 say full, half full and
empty [ARC61 tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-fifo.sbin4`, static analysis;
ARC611 `sys/cm.c`; research survey §31, finding 2]. Bit 18's net, U140's
LOCAL IF EMPTY, has no drawn equations, so that reading rests on the
test.

The same definition differs from the table in other bits: bits 14:13
give the size of the memory chips, bits 28:27 Nexus dimension enables
and bits 30:29 the sequencer's ID, and diagnostic mode turns the opcode
and the control fields sent to the boards into no-operations [DEF5
pp. 14-16].

**Reset.** Writing bit 1 resets both sequencer FIFOs.

- The register's PAL drives the board's reset signal, which the host
  reads back as bit 1, and gates driven by that signal make three reset
  nets [SEQSCH sheet 4]. *Inference:* the PAL makes the signal from the
  written bit; its equations are not drawn, and the bit's name, DEF5 and
  the test below agree with that reading.
- One net goes to the input FIFO chips' reset pins and the input FIFO's
  read PAL [SEQSCH sheet 1].
- One goes to the output FIFO chips' reset pins, the output registers'
  clear pins and the output FIFO's write PAL [SEQSCH sheet 3].
- The third clears pipeline registers [SEQSCH sheet 27].
- A 7201A reset leaves it empty [IDT7201 pp. 4, 10].
- The March 1987 definition says the bit resets both FIFOs and stops the
  sequencer [DEF5 p. 14].
- TMC's 1991 FIFO test fills the input FIFO with 513 words, then makes the
  Lisp layer's reset writes (0x1CE, then 0x1CF), and expects both FIFOs
  empty [ARC61 tape 2, cm-optional
  `diagnostics/microcontroller/f6100/uc-fifo.sbin4`; research survey §31,
  finding 1].
- The input FIFO's holding register has no clear pin [SEQSCH sheet 1].

*Inference:* the reset leaves the read PAL marking the holding register
empty, since the test's next phase dispatches normally. *Unknown:* the
shape of the reset, a level held while bit 1 is written as 1 or a pulse,
because the PAL's equations are not drawn.

Bits 14:13, 9:6 and 3:0 read back what was written; bits 12:10 and 5 are
write only [ARC61 tape 2, cm-optional
`hardware/diagnostics/f6000/test-ucc-group-1.lisp`]. **UCSR1** is status
register 1 (section 8.5). **UCSR2** is marked as a CM-1 register; the CM-2
sequencer's direct register-select decode has read strobes for registers 0
and 1 only. The board does draw read strobes for registers 2 and 3 (RD SR2,
RD SR3), but those registers are reached through the register-mode window of
the control-store address register (section 10.3) [ARC611 `sys/cmreg.h`;
SEQSCH sheets 4-7]. *Unknown:* whether reading UCSR2 on a CM-2 times out or
returns all ones. The GBUS decode PAL U219 makes no strobe for UCSR2's
register select, and whether it acknowledges one is in its undrawn
equations [SEQSCH sheet 7; research survey §31, finding 7].

### 10.3 Loading microcode

Cold boot downloads microcode into the sequencer's writable control store
[TS87 p. 30] through the FEBI's control-store address and data registers,
UCCSA and UCCSD [ARC611 `sys/cmreg.h`]. `coldboot-paris` does it in three
steps [ARC611 `etc.sun4/coldboot-paris`, static analysis]:

1. It reads `paris-ucode.cs` (section 15.2) from the directory named by the
   `CM2-UCODE-DIR` or `CM200-UCODE-DIR` entry of the CM configuration,
   choosing CM-200 microcode when its description of the machine marks
   the sequencers as CM-200. A microcode test for the sequencer change
   that gives microword bit 89 its function checks the choice: after
   loading, the program runs the test and, if the result disagrees with
   the microcode it loaded, reloads from the other directory (companion
   section 3.12; research survey §16). It also reloads whenever a CM-200
   layout is loaded, so a CM-200 cold boot always downloads twice
   (section 16.4).
2. It chooses one of the image's two control-store layouts: the
   **alternate** layout when its description of the machine gives the
   sequencers WTL3164 FPUs, the **primary** layout otherwise. The FPU
   probe made after SPRINT initialization (section 6.3) can then cause a
   reload, and every reload downloads the layout the probe's result
   selects: the alternate for WTL3164, the primary for any other result.
   Only a CM-2 machine whose directory the test of step 1 confirmed can
   keep the first choice, and only when the probe agrees with it or
   reports neither FPU type ("none" or "mixed"); section 16.4 gives the
   rule as a table [research survey §22, finding 8].
3. For each control-store address from 0 to 65,535 it writes the address to
   UCCSA, then the four 32-bit words of that address's microword to UCCSD,
   in their order in the file; an unused address gets four zero words. After
   each microword it checks for an HBUS error and stops at the first one.

A run of `coldboot-paris` under QEMU, against a FEBI peer that models the
control store, shows the same order, with a read of the CSR and of HSTAT
after each microword, followed by a verification pass over every address
[research survey §11].

The driver reads the low 18 bits of UCCSA as the current micro-address
when it suspends a process [ARC611 `sys/cm.c`]; the loader fills only
the first 65,536 addresses, all the control store holds: the store has 64K
words and ignores micro-address bits 17:16, which only the host's address
register shows [SEQSCH sheets 7, 23-25] (section 8.5). *Inference:* the
hardware assembles the four UCCSD writes into microword words 0-3 in the
order received. The March 1987 microcontroller definition states that
order for its 112-bit microword: the four writes load bits 31:0, 63:32,
95:64 and 111:96, and the host writes the address again before each
microword [DEF5 p. 19]. The path
also works in reverse: after writing an address to UCCSA, the host reads
the microword back as four reads of UCCSD, which is how it verifies a
download and prints a control-store location [ARC611
`etc.sun4/coldboot-paris`, static analysis].

The handshake around the download goes through UCSR0 [ARC611
`etc.sun4/coldboot-paris`, static analysis; bit names from `sys/cm.c`;
observed in the run above, research survey §11]:

- **Halt.** The host writes RESET, RESET ERROR, DIAGNOSTIC MODE and the three
  error masks (0x1CE); then the same value with RUN (0x1CF); then the first
  value again. It then leaves the sequencer stopped with DIAGNOSTIC MODE and
  the masks set (0x1C8) while it downloads. The WCS register-control bit is
  not used on this path. In the observed run the reset pulse is preceded by
  a write of zero and followed by the write of the configuration value
  0x250 to sequencer register 2 (below) [research survey §11, §13].
- **Start.** The loader's routine `__CMI_start_ucc_from_0` writes the reset
  pulse (0x1CE, 0x1CF, 0x1CE) and then RUN with the error masks wanted,
  0x1C1 when all three are masked [ARC611 `etc.sun4/coldboot-paris`,
  static analysis; research survey §13]. Observed, the start is preceded
  by another reset pulse, another register-2 write and a write of the masks
  alone (0x1C0) [research survey §11]. The
  symbol file places the macroinstruction dispatch routine at
  control-store addresses 0-19 [ARC611 `microcode-cm2/paris-ucode.mis`],
  and address 0 begins the dispatch path of section 8.5. *Inference
  (strong):* a reset followed by RUN begins execution at address 0. Reset
  clears the pipeline register's sequencer-instruction field to 0, the
  2910's jump-to-zero instruction [SEQSCH sheet 27; IDT410 p. 6; research
  survey §15], and the routine is named for starting from 0; the PAL that
  can substitute that instruction carries no equations. The register-2
  write does not bear on it: 0x250 is configuration data (below).
- **Waiting.** After the start the host reads HSTAT in a short burst.
  With HSTAT reading 0, it clears the latched
  input-FIFO-ready condition, enables that interrupt and gives up after
  60 s [research survey §11]. *Inference:* it waits for the interrupt; no
  record reads the wait from the program's code (section 22, question
  25).
- The three error masks suppress sequencer errors, CM errors and I/O errors
  respectively.

Before each such sequence the host also issues the driver's reset ioctl
[ARC611 `etc.sun4/coldboot-paris`, static analysis; `sys/cmioctl.h`].
Before restarting the sequencer the loader may also rewrite control-store
address 13 to choose the dispatch cycle (section 8.5).

**Sequencer registers 2 and 3.** UCSR0 bits 14:13 form a register-mode
field. The loader's accessors for register 2 save UCSR0, write it with the
field set to 1 (0x2000), read or write the register through the UCCSA
window, and restore UCSR0; those for register 3 set the field to 2
(0x4000) [ARC611 `etc.sun4/coldboot-paris`, static analysis]. The
sequencer register definitions name the field the register mode [ARC61
tape 2, cm-optional `hardware/beta/f5300/ucc-defs`, field names]. The
observed run agrees: the host's register dump prints as registers 2 and 3
the values of UCCSA reads made with 0x21C0 and 0x41C0 in UCSR0, and the run
never reads UCSR2 [research survey §11].

Register 2 holds the sequencer's configuration. The loader builds it from
the sequencer ID and the machine's size [ARC611 `etc.sun4/coldboot-paris`,
static analysis of `_CMI_setup_ucc_reg_2`; research survey §13]. On a
gang it writes each attached sequencer's register by itself, with the
sequencer's number, its Nexus write port, as the ID (sections 3.3, 16.4)
[same source, `_CMI_do_for_each_ucc_writing`; research survey §52,
findings 4 and 5]. The two
size fields come from the CM configuration file: the processors per
sequencer is the configured `:sizes` entry of the last attached
sequencer, and the machine size is that number times the number of
attached sequencers (section 16.6) [ARC611 `etc.sun4/coldboot-paris`,
static analysis of `_CMI_setup_ucc_reg_2` and `__CMI_cold_boot_hardware`;
research survey §35]:

| Bits | Contents | Codes |
|---|---|---|
| 1:0 | sequencer ID | |
| 4:2 | machine size; the register definitions call it the dimension enable | 64K processors 0, 32K 1, 16K 2, 8K 3, any other size 4 |
| 6:5 | processors per sequencer | 16K 0, 8K 1, 4K 2, any other number 1 |
| 9:8 | memory per processor | 64K bits 0, 256K bits 1, 1M bits 2; any other size is reported as illegal and coded 2 |
| 10 | NVM enable | written by the host; reads back the enable after an RC delay |
| 11 | NVM write | reads back the EEPROM's ready line, inverted |

With the loader's board-checkout flag set, the processors-per-sequencer
code is forced to 1 and the machine-size code to 0. *Inference:* the
machine-size code counts the cube dimensions disabled below a full 64K
machine; this rests on the field name and the codes. The 0x250 of the
observed run is sequencer 0, size code 4, 4K processors per sequencer and
1M bits per processor. The memory code does not come from the
configuration: before it first initializes the sequencer, the loader's
cold-boot routine stores a memory size of 1,024K bits and a physical limit
of 0x100000 unconditionally [ARC611 `etc.sun4/coldboot-paris`, static
analysis of `__CMI_cold_boot_hardware`; research survey §13]. Only the
memory probe of cold boot's step 5 changes that size, so register 2
holds the 1-Mbit code until the reset after the probe and the probed
code from then on (section 16.4) [research survey §22, findings 3-4].
The memory size in the CM configuration file never enters register 2
during cold boot: the loader reads it only at the end of a cold boot
that completed, to compare it with the probe (section 16.4). Outside
cold boot, the run-time library that `coldboot-paris` links writes
register 2 only through `__CMI_initialize_febi_and_ucc`, which only cold
boot and four other routines call: `__CMI_find_cm_error`,
`__CMI_heal_cm_memory` and `_CMI_analyze_cm_error`, named for finding,
repairing and analysing CM errors, and `_CMI_get_ucc_state`. A
program's warm boot does not write register 2 [ARC611
`etc.sun4/coldboot-paris`, static analysis; research survey §29].
*Unknown:* whether those four routines run in a normal program, and so
whether, in a program started after `cmattach -n` on an exclusive
attach, they would write register 2 with the configured memory size,
which by the inference of section 16.3 such a program holds (section
22, question 28).
The register definitions
place bits 10 and 11, NVM enable and NVM write, in register 2 [ARC61 tape
2, cm-optional `hardware/beta/f5300/ucc-defs.sbin4`], and the board draws
bits 7:0 of register 2 as a latch whose outputs are named UC ID (bits
1:0), DIM ENA (bits 4:2, active low) and BOARD CONFIG (bits 6:5), the
lines the CHIPSEL, QTR and DIM PALs take (section 5.8), bits 9:8 as PM
COMP, which also goes to the MADDR logic, and bits 10 and 11 as the
enable and ready lines of the sequencer's EEPROM [SEQSCH sheets 6, 29,
33, 34; research survey §52, finding 21]. Paris's writer of the matrix
boards' configuration memory sets bits 11:8 to 6 (NVM enable and the 1M
memory code) and waits for the enable before writing [ARC61 tape 2,
cm-optional `paris/hardware/common/f6101/common-ucode-interface.lisp`].
*Inference:* the buffered enable leaves the board to enable writes to the
matrix boards' configuration memories. The same routines switch to the 1M
code for reads too, which their comments explain as putting the address
bits right for the configuration memory (section 5.3). The 1991 Lisp
initialization of the sequencer also places the memory-size code in bits
9:8 of the value it writes to register 2 [ARC61 tape 2, cm-optional
`hardware/sequencer/f5301/ucc-code.sbin4`, INITIALIZE-UCC, static
analysis]. The memory-size code rearranges the address on its way from
the ALU to MADDR (section 5.3). *Inference:* the rearrangement lets each
memory decode its own addresses one to one, if a memory of 2^m bits
decodes MADDR lines 0 to m - 1 (section 5.3), and the code tells the
page comparison which MADDR lines carry row bits (section 5.4).

Register 3 is the interface to the sequencer's EEPROM, an ER5916B of 2K x 8
bits: data in bits 7:0, address in bits 29:16, chip enable in bit 30 and
output enable in bit 31 [`ucc-defs`, field names; SEQSCH sheet 6]. Only bits
26:16 of the address field reach the chip, so the effective address has 11
bits [SEQSCH sheet 6]. Both enables pass through a non-inverting ALS652
register to the EEPROM's active-low chip-enable and output-enable pins, so
they are active low [SEQSCH sheet 6]; the register definitions mark the two
with a kind of their own. Three ALS652 transceivers with registers join
the register to the GBD bus: U382 holds bits 31:24, of which bit 31 drives
the EEPROM's output enable and the data transceiver's B-side enable, bit
30 the chip enable and bits 26:24 address lines A10-A8, while bits 29:27
reach no pin; U383 holds bits 23:16, address lines A7-A0; and U384 joins
bits 7:0 to the EEPROM's data pins. The register-3 write strobe clocks all
three, the read strobe puts their A sides on the bus, and nothing drives
bits 15:8 during a read [SEQSCH sheet 6]. *Inference,* from the ALS652's
function table as TI publishes it (not held): a read returns bits 31:16 as
last written, bits 7:0 from the EEPROM when bits 31 and 30 are both 0 and
from U384's own register when bit 31 is 1, and clocks nothing [research
survey §68, findings 4 and 5].

No program examined writes register 3. The loader has a routine that
writes it but never calls it [ARC611 `etc.sun4/coldboot-paris`, static
analysis]. The sequencer library defines routines that read and write the
EEPROM through register 3, the writer waiting on register 2's NVM enable
and write-complete bits, and nothing in the recovered software calls them
[ARC61 tape 2, cm-optional `hardware/sequencer/f5301/ucc-code`; research
survey §68, finding 6]. Reads are routine: C/Paris's hard-error report
reads register 3 of each attached sequencer every time it runs, whatever
the error, and only prints the value as a hexadecimal word, and the Lisp
library's sequencer error report does the same [ARC611
`etc.sun4/coldboot-paris`, `_CMI_get_ucc_state`, static analysis; ARC61
tape 2, cm-optional `hardware/error/f6101/sequencer-error.lisp`; research
survey §68, findings 1 and 2]. That report runs, for one, when \*Lisp
collects a deferred error, and the User's Guide prints the message it ends
in from a time-sharing session [UG61 p. 171]; *inference:* on that machine
the read returned without harm. The sequencer error code says the register
serves only the EEPROM [`sequencer-error.lisp`]. *Unknown:* what the
sequencer EEPROMs hold and what register 3 holds after power-up; no program
examined writes to them.

**Front-end traps.** UCSR0 bits 12:10 request a front-end trap. The
loader's trap routine, `__CMI_ucc_trap`, accepts trap numbers 4 to 7 only
and reports an error for any other. It writes UCSR0 with RESET ERROR and
the masks (0x1C4), then the trap number in bits 12:10 together with RUN and
the masks [ARC611 `etc.sun4/coldboot-paris`, static analysis]. The
microcode places front-end trap vectors 4 to 7 at 0xFFF4-0xFFF7 (section
8.5). Field value n makes the sequencer take vector n: TMC's trap test
writes each of 4 to 7 and expects the sequencer at micro-address 0x3FFF0 +
n, with or without traps enabled and the error mask set [ARC61 tape 2,
cm-optional `diagnostics/microcontroller/f6100/uc-traps.sbin4`; research
survey §16, findings 3, 5]. The trap logic has an output that clears the
request register [SEQSCH sheets 4, 22]; *inference:* a request is consumed
when its trap is taken. The loader's error handler uses these
traps to read the sequencer's state: it traps to the idle loop (4) and to
the FIFO loop-back routine (6), reads the 2901 registers through the
register-dump trap (7), and finally resumes dispatch (5)
[`_CMI_get_ucc_state` and `__CMI_read_2901_registers`, static analysis].
In the observed run these are the UCSR0 writes 0x11C1, 0x19C1, 0x1DC1 and
0x15C1, each after 0x1C4; they belong to the error report, not to cold
boot [research survey §11, §13]. All four carry the three masks because
the handler first runs the loader's set-up routine with every mask set
and with the restart from address 0 skipped; that routine includes the
reset pulse (0x1CE, 0x1CF, 0x1CE). Only then does it trap to the idle
loop, drain the output FIFO, trap to the loop-back routine and drain
again [ARC611 `etc.sun4/coldboot-paris`, static analysis; research
survey §28, finding 8]. That pulse empties both FIFOs: UCSR0 bit 1
drives both FIFOs' reset nets (section 10.2) [SEQSCH sheets 1, 3, 4;
research survey §31, finding 1]. So both drains find nothing the
sequencer held before the pulse, and the handler's read-back cannot show
the FIFOs' state at the error. After cold boot's last restart, which enables
all three error classes, the same trap routine writes RUN and the trap
number with no mask bits, 0x1801 for trap 6.

The loop-back routine, IF-TO-OF-FOREVER, waits for a word in the input
FIFO, pushes it unchanged to the output FIFO as a whole word, pops it,
and repeats. Unlike the copy loop of the time-sharing drain routine
HANDLE-FIFO-DRAIN (companion section 4.4), it does not first wait for
room in the output FIFO. The microcode source says this, and the
decoded words at its addresses and at vector 6 match it in both layouts
[ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`; ARC611
`microcode-cm2/paris-ucode.cs`; research survey §28, finding 3]. The
routine also has a front-end dispatch code, so it can be entered as a
macroinstruction [ARC611 `microcode-cm2/paris-ucode.mis`].
IF-TO-OF-SINGLE, at the next two addresses, copies one word and returns
to the dispatch cycle [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`]. TMC's
error software uses trap 6 to read back what the input FIFO still held:
the Lisp error analysis, without a reset, when status register 1 shows
the input FIFO not empty [ARC61 tape 2, cm-optional
`hardware/error/f6101/fifo-handlers.lisp`], and the C handler above,
after its reset pulse, which leaves it nothing to read.

### 10.4 The VAXBI FEBI

The VAX version of the header describes a BI node with the same functions:
CSR, input/output FIFO, microcontroller status registers 0-3, Nexus
registers, and "beta micro address" and data registers, each decoded over
512 bytes, plus a discard register [ARC611 `sys/cmreg.h`]. The ULTRIX driver
maps them into the user process with an ioctl rather than `mmap`
[OS88 p. 6].

## 11. The I/O system

### 11.1 I/O lines, banks and channels

Each processor chip has one I/O line. A backplane's 8K PEs form two
**banks** of 4K, each spread over 256 chips, so a bank moves 256 bits per
transfer; with byte parity the path is 288 bits wide [TS90 pp. 101-102;
TS87 p. 32]. Only one bank per backplane transfers at a time; the sequencer
controls a bank switch and alternates banks on successive bits
[TS90 p. 102].

BETA gives the chip one pin for I/O, which is also its global pin: in a
STORE or ROUTE it carries the chip's global signal (section 7.6), and in a
LOADA its level is loaded into the chip's I/O latch [BETA pp. 7-9, 28-29].
Setting the Which-Dims-Receive field of the Cube-Control RUG register to
29 copies the I/O latch into the Cube-In latch of the processor that
Cube-Sel selects [BETA p. 24], from which a LOADA with `bsel` takes it
into the B latch. The 1991 I/O microcode uses both directions. To receive,
a LOADA loads the I/O latch while the I/O board drives a word, a STORE
whose CUBE field names a processor moves the bit into that processor's
Cube-In latch, and a later pass stores it from the B latch. To send, it
enables one processor per chip, makes that processor's carry output the
inverse of the data bit and issues a STORE, so that the chip's global is
the bit itself [ARC61 tape 2, cm-optional
`paris/hardware/io/f6102/cmioc-ucode-very-new.lisp`, `old-ucmacros.lisp`].
*Inference:* this pin is the I/O line of the Technical Summaries.
*Unknown:* how a backplane gives a CMIOC 256 separate I/O lines and also
joins the same pins into one global line.

On the sequencer board a PAL decodes the microword's I/O control field
into four lines, READ IO A, READ IO B, LOAD IO A and LOAD IO B, which
leave on the backplane connector that carries the sixteen
processor-board selects. The lines whose names fit an I/O board's bus
(board select, strobe, read/write, block transfer, ready) carry no A or
B, and a copy of the undecoded three-bit field goes out with the
buffered memory-address and instruction lines, which by their names
serve a backplane behind a buffer board (section 16.6) [SEQSCH sheets
33, 40-42; research survey §67, finding 1]. *Inference:* the four are bank lines, their A and B being
those of READ-BLOCK-A and -B and so, by the inference on wedges in
section 11.3, the two banks; the processor boards gate their chips' I/O
pins onto the backplane's I/O lines under them, bank A on boards 0 to 7
and bank B on boards 8 to 15, so that the I/O board sees one bank; this
is the bank switch of TS90.
TMC's framebuffer microcode fits that reading: it primes a read of
either bank with the A form (section 11.3) [research survey §67,
finding 2]. *Unknown:* which control code asserts which bank line,
which the PAL's equations hold and the drawing does not.

Each backplane has two I/O slots, each holding a **CM I/O controller**
(CMIOC) or a **framebuffer**. A machine has 2 to 16 channels in pairs, one
pair per 8K backplane, and only one channel of a pair can be active at a time
[TS90 pp. 99-100]. The card cage of a CM-2a has slots labelled I/O0 and
I/O1 in the middle of its sixteen processor-board slots, on either side
of slots labelled NX and UC0 [CSPH photograph `cm2a-5`]. *Inference:*
the CM-2's I/O slots are as the CM-2a's; that the photographed machine
is a CM-2a rests on its owner's page, which describes it as one cube
cut from a CM-200, and its model plate cannot be read in the photograph
[CSPH; research survey §58, finding 26]. The front end starts I/O by
sending I/O instructions to the sequencer, whose microcoded I/O
routines drive the controller [TS90 p. 100]. The microword's I/O control field reads and writes I/O board
registers and transfers blocks A and B, an "I/O ready" branch condition
reports controller status, and chip-select and I/O-select registers address
the boards [rev-4-uwdefs]. The condition the microcode tests is the
Nexus's I/O-ready signal, registered on the sequencer by the constant
clock; the sequencer in turn sends the Nexus the AND of its own two
ready inputs, IO READY A and IO READY B [SEQSCH sheets 2, 40, 42;
research survey §67, finding 8]. *Inference:* the Nexus combines the
sequencers' signals so that a gang branches alike. *Unknown:* whether A
and B name the two banks or the two backplanes a sequencer can serve.
TMC's I/O microcode tests ready in the word that issues a block command
or loads the I/O latch, and waits after that word while ready is false;
the word is not repeated [ARC61 tape 2, cm-optional
`paris/hardware/io/f6102/old-ucmacros.lisp`, WITH-IO-READY-WAIT].

### 11.2 CMIOC and the CMIO bus

A CMIOC buffers data in a FIFO 288 bits wide and 512 deep, checks and
regenerates byte parity, and converts between the 288-bit processor path and
the 72-bit CMIO bus (64 data bits, 8 parity bits) [TS90 p. 102]. The CMIO bus
is a multidrop bus with 8 control lines and an asynchronous protocol; one
device acts as arbiter. Up to 16 devices share a bus, and each CMIOC and bus
peaks at 50 MB/s [TS90 pp. 101-103]; the 1988 operating-system paper gives
the CM I/O bus 64 MB/s [OS88 pp. 4, 11].

Devices on the CMIO bus [TS90 p. 101]:

- **DataVault**: disk storage of 30 or 60 GB. The basic unit has 42 drives:
  32 data, 7 ECC, 3 spares, one bit of each 39-bit (32 data + 7 ECC) word per
  drive; it sustains more than 25 MB/s, and two, four or eight DataVaults can
  be striped [TS90 pp. 105-106]. *Note:* TS90 calls the 84-drive unit, 64
  drives of data, 14 of ECC and 6 spares, a 40-gigabyte DataVault
  [TS90 p. 105]; *inference:* a slip for 60 GB, the expanded capacity the
  same page gives, since every count is twice the 30 GB unit's. It is a
  curved cabinet about three quarters of the CM-2's height, dark, with
  flat ends and its concave face covered in a grid of tiles three rows
  high, on a plinth set back from its faces [TS90 p. vii photograph,
  Fig. 11 p. 98; THIELPH; MIMMSPH]; the tiles are light grey in THIELPH
  and near-black in MIMMSPH (*conflicting*; *inference:* THIELPH's
  studio light, reflected, may make them look light). *Estimates*,
  measured on photographs: 1.13 m tall in THIELPH and 1.19 m in MIMMSPH
  (*conflicting*); its depth and curvature are *unknown* (research
  survey §53).
- **CM-HIPPI**: a CMIO-to-HIPPI interface.
- **CM-IOP**: a CMIO-to-SCSI interface built around a Sun-4/300 CPU, an
  internal VMEbus, a VMEIO board and up to eight SCSI controllers
  [TS90 p. 113].
- **VMEIO**: a board that connects a VME computer to the CMIO bus
  [TS90 p. 112].

Files are managed by the CM File System. A file server process runs on the
computer inside each I/O device; the front end's file-system library sends
it commands over Ethernet while the data moves over the CMIO bus
[TS90 p. 100; OS88 p. 5].

The 1987 Technical Summary describes an earlier configuration [TS87
pp. 32-33]: up to four sequencers in a fully configured machine, and at
most eight I/O channels in a 64K machine, one per 8K processors, with
two I/O controllers active at once on each sequencer; the I/O controller
itself arbitrates its bus; a DataVault of 39 drives and 3 spares holds
5 GB, expandable to 10 GB, and moves 40 MB/s; and the file server receives
its commands over the CM I/O bus. OS88 sends those commands by UNIX
interprocess communication over the network or over a command channel on
the CM I/O bus [OS88 pp. 5, 7], and gives the DataVault 25 MB/s
[OS88 p. 4].

A TMC patent describes a bus between an array's I/O interfaces and mass
stores, with arbitration, selection and data-transfer phases signalled on
cycle-identifier lines [P105 FIGS. 3-6B]. *Inference:* it is the CMIO bus;
the patent does not use that name.

### 11.3 The framebuffer

A framebuffer sits in an I/O slot of one 8K backplane and receives data
from that backplane's processors over 256 I/O lines; processors elsewhere
send data to those processors through the router first. It holds 2,048 x
1,024 pixels with three 8-bit color buffers and a 4-bit overlay buffer
(7 MB), drives a 19-inch monitor through 256-entry lookup tables, and runs
in 24-bit true-color or 8-bit pseudo-color mode, the latter allowing double
buffering [TS90 pp. 115-117]. The monitor shows 1,280 x 1,024 pixels, and
the framebuffer also produces an NTSC signal for video equipment
[TS90 pp. 74, 118]. *Note:* the two pages differ on the NTSC resolution:
usually 640 x 480 on one [TS90 p. 74], 640 x 512 on the other [TS90
p. 118]; TMC's 1991 library uses 640 x 512 [ARC61 tape 2, cm-optional
`graphics/framebuffer/f6102/low-level.lisp`, MONITOR-ID-WIDTH and
MONITOR-ID-HEIGHT; research survey §58, finding 13].

The 1987 summary adds that the memory is 28 one-bit planes of 2^21
pixels, that pan and zoom logic shows a subrectangle magnified by an
integer factor, that a table of scan-line start addresses defines what
is shown and the board switches between several such tables at vertical
retrace, that software sets the output format, the main ones being
1,280 x 1,024 for a 60 Hz non-interlaced high-resolution monitor and
NTSC, and that the backplane connection carries up to 1 gigabit per
second [TS87 pp. 36-37, 63]; TS90 names the high-resolution monitor a
Sony Trinitron [TS90 p. 117]. Data moves under the front end's
instructions, and a program must be attached to the section that holds
the board [OS88 p. 6]; under time-sharing one program at a time may use
it [UG61 p. 47]. *Conflicting:* in 8-bit mode TS87 shows any of the
three color buffers [TS87 p. 36] and TS90 green or blue [TS90 p. 116];
TS87's lookup tables have 259 entries, the last three for the overlay
[TS87 p. 36], where TS90 has three 24-bit overlay color registers
[TS90 p. 117].

A photograph and a paper bear on the board. The rear panel of a CM-2a
carries a group labelled "Frame Buffer 0" of three coaxial connectors
marked R, G and B, beside the connectors of front ends 0 and 1 and of
CMIO port 0 [CSPH photograph `cm2a-4`], which fits TS90's three coaxial
cables [TS90 pp. 115, 117]; *inference:* the CM-2's connectors are
alike (section 11.1 gives the photographs' limits). A 1989 paper by a
Berkeley mathematician and a TMC author timed the display of a 1,280 x
128 image with one virtual processor per pixel: 55 ms on an 8K machine
and about 38 ms on a 16K one, the time depending on the VP ratio [SS89
p. 17]; it also says the framebuffer can update an NTSC image at 30
frames per second [SS89 p. 9].

**How the software drives it.** The rest of this section is TMC's 1991
framebuffer library, its microcode and its diagnostics, read for what
they send and expect; no drawing of the board has been found [ARC61
tape 2, cm-optional `graphics/framebuffer/f6102/`,
`paris/hardware/io/f6102/fb-ucode-new.lisp`, `old-ucmacros.lisp`,
`io-microcode.lisp`, `diagnostics/framebuffer/f6102/`; research survey
§58, findings 4-15].

*Addressing.* A board is selected through the I/O select register: the
backplane mask in bits 9:2 (bit 2 for backplane 1) and the board's I/O
ID, set by switches on the board (section 16.6), in bits 1:0, a layout
TMC's comment ascribes to the IO-SEL PAL. For a single register read,
and when it polls the status register, the microcode also puts the
backplane pair (0 for backplanes 1-2 up to 3 for 7-8) in chip-select
bits 11:10; the block and superword reads do not. *Inference:* this
routes the read data to the sequencer of that pair (section 5.8);
whether it does on a machine whose sections hold 8,192 processors is
part of question 15 (section 22).

*Registers.* A register write puts the register number on MADDR with
the bound check off and issues IO-CNTL WRITE-REG with the 16-bit value
on the instruction bus, held for one more word. A read issues READ-REG
at the register, waits nine words, issues READ-REG at register 0x30,
waits one word and takes the value from RDATA. *Inference:* the first
READ-REG copies the register into register 0x30, which echoes the last
value written to it, and the second drives it onto the instruction bus.
TMC's CMIOC microcode reads a register with one READ-REG and takes
RDATA two words later [ARC61 tape 2, cm-optional
`paris/hardware/io/f6102/cmioc-ucode-very-new.lisp`]. *Inference:* on
both boards a register's value reaches RDATA two words after the
READ-REG that returns it, for the framebuffer if the second READ-REG is
the one that returns it, as above [research survey §67, finding 7].
The library names these registers:

| Register | Name in the library | Use |
|---|---|---|
| 0x00 | SYSCNTL | display control |
| 0x01 | XFERCNTL | transfer control |
| 0x02, 0x04, 0x05 | OFFSET, WIDTH, START-ADDRESS | a transfer's rectangle in video memory |
| 0x06 | LOAD-START-POINTER | the scan-line table to show |
| 0x0A | SET-XFER-GO | starts a transfer |
| 0x0B | LUT-GO | copies the color tables from scratch memory |
| 0x0E, 0x1E | CRTC-DATA, CRTC-ADDR | the sync generator's data and address |
| 0x0F | STATUS | status bits |
| 0x20 | AUTOINC | the scratch-memory address |
| 0x30 | INSTR-READBACK | the readback register |
| 0x57 | VMEM-PORT | video memory, 16 pixels of one plane |
| 0x60 | SCRATCH-PORT | scratch memory |

STATUS bit 6 is vertical sync. Bit 3 shows a pending color-table copy
(LUT-GO), bit 4 a pending transfer and bit 5 a thermal warning, all
three active low.

*Presence.* The library offers a configured framebuffer only if
register 0x30 echoes a walking one and the values 0 to 100; between
each write and its read it writes 0xFFFF to register 0x30 with the I/O
select set to no board. The CMIOC microcode finds its boards the same
way: it writes 0 to a register of every CMIOC, then 0xFFFF with no
board selected, reads, and takes the bits that read as ones for absent
boards, and its comment warns that reading an
absent buffer board reads an unterminated bus. The vertical-sync wait
(below) passes the status word through an AND across the sequencers of
a gang, which yields the board's bit only if the sequencers that do not
receive the board's word read ones [`fb-ucode-new.lisp`,
FB-GLOBAL-OR-BITS]. *Inference:* a register read that no board answers,
at an empty I/O slot of a backplane that is present, returns 0xFFFF,
the one value under which all three of TMC's uses work [research survey
§67, finding 7]. It does not extend to a backplane that is absent:
selecting a missing buffer board, by TMC's comment, reads garbage, with
RDATA parity errors. *Unknown:* whether pull-ups or a bus that kept the
last value written produced the ones.

*Video memory.* The library treats it as 1,024 lines of 2,048 pixels in
blocks of 8 x 4, 65,536 blocks. Through the video memory port it reads
and writes one plane 16 pixels at a time, an 8 x 2 half block. From the
processors it moves whole blocks, one wedge at a time, by the mechanism
of section 11.1. A wedge, in the microcode's terms, is the half of a
backplane that one self-address bit selects; *inference:* the wedges
are the two banks of section 11.1. For each bit of the field, sixteen
STOREs, each followed by IO-CNTL WRITE-BLOCK-A or -B, send one bit from
each of the 256 chips of a wedge, one processor of each chip per STORE.
A write marks no processors, and TMC's comment on the loop says that
all chips write: every chip of the machine, in both wedges, drives its
pin, and only the choice of WRITE-BLOCK-A or -B tells the wedges apart.
A read first marks the processors of the board's backplane and of each
wedge from their physical self-addresses, runs the same loop with
READ-BLOCK and the I/O latch, and lets only the selected wedge's
processors store what they read [`fb-ucode-new.lisp`,
FB-SUPERWORD-WRITE-INNER-LOOP, FB-SUPERWORD-READ-INNER-LOOP; research
survey §58, finding 8]. TMC's diagnostics map chip k of board b,
counted within the wedge, to pixel (k mod 8, (k div 8) mod 4) of a
block and to plane b, so each transfer is one block's eight planes; a
wedge's 4K processors send 128 blocks for an 8-bit field. Before
sending, the library permutes the image in CM memory so that each
pixel's eight bits lie on eight boards, with ordinary sends and memory
exchanges; images in Paris's `:framebuffer-order` skip part of that
work [PARIS60 p. 180]. Each of the sixteen STOREs latches the
front-panel lights (section 11.4). Each LOADA of the transfer loops
tests the I/O-ready condition in its own word, which in the write loop
also carries the WRITE-BLOCK, and waits after that word while ready is
false; the word is not repeated (section 11.1). A board that is not
ready thus delays the next STORE or block command, never the LOADA or
WRITE-BLOCK of the word that tested it [research survey §67, finding
8].

*Stepping.* For each tile of an image the library writes START-ADDRESS,
the tile's first block, with WIDTH, OFFSET and XFERCNTL, and touches
SET-XFER-GO once. It then transfers the board's own backplane once for
each backplane of the machine (on an 8K machine of two sequencers, the
board's own wedge twice), and between those transfers exchanges
another backplane's or wedge's data into the board's backplane in CM
memory with its swap routines, since only the processors of the board's
backplane reach it; no board register is written between the
transfers [`superword-io.lisp`, BACKPLANE-SWAPPING-AND-WRITING-STUFF,
BACKPLANE-SWAPPING-AND-READING-STUFF]. TMC's live diagnostics state
where each superword lands: numbering the superwords of a tile from 0,
over the wedges of the machine in physical order, then the field's bit
addresses, then the sixteen processors of a chip, superword s of a tile
X pixels wide fills block column (s mod (X/8)) and block row
(s div (X/8)) of the tile [`verifiers.lisp`, FIND-X-Y-Z-VALUE]. The
library sets WIDTH to the tile's width in blocks, W, and OFFSET to
4(257 - W); on the serial path 2W and 2(513 - 2W); and for single
accesses through the video memory port WIDTH 1 and OFFSET 0, which by
its comment keep the address from moving, so that WRITE-PIXEL reaches
one half block in every plane after one set-up; TMC's comments do not
explain the factors [`constants.lisp`; `instr-io.lisp`]. *Inference,*
which reproduces these three cases where two other readings (an
address in blocks, and OFFSET added on top of the step) do not: the
board keeps its address in quarter blocks (8 x 1 pixels), starting at 4
x START-ADDRESS, plus 2 when XFERCNTL bit 9 selects the lower half of a
serial access; each superword advances it by 4 and each serial word by
2, except that every WIDTH-th access since SET-XFER-GO advances it by
OFFSET instead [research survey §67, findings 4, 5]. A diagnostic that
TMC marked as too old to use agrees, and is not counted [research
survey §67]. On machines with four or two boards to a wedge the library
sends four or two planes per pass and writes the group's last plane
into XFERCNTL, 7 for an eight-plane transfer; *inference:* board b of
the wedge feeds plane last - n + 1 + b of an n-plane group [research
survey §67, finding 6].

*Read pipe and timing.* A read routine issues one READ-BLOCK-A before
its loop, a "bogus" read to fill the pipe in TMC's comment, unless bit
15 of its I/O-mask argument says that an earlier call for the same tile
has done so; the loop then issues sixteen READ-BLOCKs and sixteen LOADAs
per bit address. Numbered from 1 over a tile, with the priming read
first, LOADA k follows READ-BLOCK k + 1 and takes superword k
[`fb-ucode-new.lisp`; `superword-io.lisp`, READ-INTERNAL; diagnostics
`superdiags.lisp`]. *Inference:* each READ-BLOCK makes the board drive
the superword fetched at the previous block command and fetch the next
[research survey §67, finding 3]. As their clock fields set them, the
write loop's inner pairs take 16 ticks a superword and the read loop's
19, at most about 450 and 380 Mbit/s at 7 MHz; the words outside the
pairs and any wait for I/O ready add to that. No software reads the
transfer-pending status bit, and when a board dropped I/O ready is
unknown [research survey §67, finding 8].

*Display.* The board's scratch memory holds two scan-line tables at
4096 and 8192, the color tables at 0x400-0x6FF with the overlay colors
at 0x700-0x708, and the library's saved state. A scan-line table has
two words per line: the video-memory address of the line's first
block, which carries the block row and the horizontal pan in steps of
8 pixels, and a tag for the buffer (0 in 24-bit mode) and the row
within the block; vertical zoom repeats entries and vertical pan
offsets them. A routine polls until vertical sync reads low, points
LOAD-START-POINTER at the other scan-line table, polls until sync reads
high and writes SYSCNTL, so buffer swaps and pans take effect at a
retrace. In the 6.1.04 images each of these waits starts its count at
61,440 and gives up after 61,439 polls, about 340 ms at 7 MHz; the 1991
source starts it at 0x3000, about 68 ms. The 6.1.04 patch
`fb-ucode-patch` redefines the wait with the new count; that it changes
nothing else rests on that redefinition, since its reassembled routines
were not compared with an unpatched image [ARC61 tape 1, cm-required
`patch/paris/f6104/fb-ucode-patch.sbin4`; ARC611
`microcode-cm2/paris-ucode.cs`; research survey §67, finding 9].
*Inference:* the sync generator's vertical values count lines: the
library's Sony values put 1,024 lines between the blanking edges in a
frame of about 1,061, and its NTSC values 485 in 525, NTSC's line count
[research survey §67, finding 10]. LUT-GO copies the color tables from scratch memory into the
lookup tables; the library waits until STATUS shows the copy no longer
pending, which by its comment happens as the copy starts, and then 100
microseconds more. SYSCNTL holds overlay, video and display enables,
NTSC and genlock bits, and the horizontal zoom.

*Software.* In the surviving software the CMFB library, in Lisp and in
C (`include/cm/cmfb.h`, functions in `libparis2`), is the only path to
the board; no SunOS device serves it. The Generic Display Interface,
\*Render and \*Graphics reach the board through CMFB, and draw on X
servers instead with Xlib from C and with CLX, the Lisp X library, from
Lisp [GDI20 pp. 21-25; research survey §58, findings 16-22].

The microcode routines are in the CM-2 and CM-200 images of 6.1.04
alike [ARC611 `microcode-cm2/paris-ucode.mis`,
`microcode-cm200/paris-ucode.mis`], and differ only in 33 STOREs whose
length the assembler computes, which the CM-200 image runs for 6 ticks
instead of 7 (section 9.1) [ARC611 `microcode-cm2/paris-ucode.cs`,
`microcode-cm200/paris-ucode.cs`; research survey §67, finding 12]. No
CM-200 framebuffer document has been found. *Unknown:* which I/O control
code asserts which bank line, and what IO READY A and B name (section
11.1); when within a word the board drives the lines, and when it drops
I/O ready; whether the first READ-REG of a read loads register 0x30;
the address past the end of video memory; the meaning of the buffer
tags and of the special-8 and wide modes; the sync generator's part and
horizontal units; and the C library's configuration and allocation
code (section 16.6; section 22, question 10).

### 11.4 Front panel lights

The cabinet carries one red light per processor chip, 4,096 in a 64K
machine, on its front and back [TR88 p. 7], that is one light per 16
physical processors [TS87 p. 17; TS90 p. 85; PARIS60 p. 307]. Paris calls
them "the lights on the front and back" of the cabinet and lets a program
either set them itself or leave them to a display the system software
runs [PARIS60 pp. 68, 307, 591; TS87 p. 23]. Research survey §25 records
the evidence in full.

**How a light is driven.** Each processor chip has one pin, LED-CS. In
READ, LOADI and RUG cycles it is the chip-select input. In a STORE cycle
the chip latches, in its Global-latch, the NOR over its 16 processors of
(condition AND carry output), and drives LED-CS from the latch's output;
in a ROUTE cycle it drives the pin from the OR of its message-present
latches. A Led-Enable bit in the chip's RUG error register, enabled at
setup, gates both outputs [BETA pp. 8-9, 16, 28-29]. The condition term
comes from BETA's status register; section 7.6 explains why this manual
adopts it. The sequencer's microword has a latch-LED function
[rev-4-uwdefs], which "controls the latching of the LED on the matrix
board" [DEF5 pp. 8, 12]. The sequencer board sends it to the backplane as
one buffered, active-low strobe beside the buffered opcode lines [SEQSCH
sheets 36, 41].

A light keeps its value until the next strobe: a pattern a program writes
stays in the lights unless the system software replaces it [PARIS60
p. 307; DEF5 p. 12]. *Inference:* each processor board latches its 32
chips' LED-CS pins on the strobe and drives one LED from each latched
bit, so the LED a chip's pin drives is that chip's front-panel light.
*Unknown:* where on the sequencer board the strobe starts, and the
processor board's latch, clock edge, any inversion and the LED drivers;
no processor-board drawing has been found.

**When a light is lit.** A light is lit when no processor of its chip
has condition and carry both 1. Paris states it for its operands:
a group's LED is lit if and only if every selected virtual processor of
the group holds 0 [PARIS60 p. 307]. A comment on the 1991 LED microcode
reports that the routines "currently work opposite of the spec",
turning a chip's LED off if any of its sources is 1, which is the same
rule [ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/hodgepodge-uc.lisp`].

BETA's LED table puts the pin at 5 V, with the light on, in the row it
labels Global 0 [BETA p. 29]. It can be read two ways.

- Global is the logical global, 1 when some processor has condition and
  carry both 1. The pin, active low as BETA's pin tables give it [BETA
  pp. 28-29], is then high when no processor has, and BETA describes the
  Paris rule with no inversion on the board.
- Global is the value held in the Global-latch [BETA p. 8]. The table
  then lights the LED when some processor has a 1, but the pin would
  carry the inverse of the latch, which contradicts BETA's own
  "(low active)" [BETA p. 29] and "to match I/O pin" [BETA p. 16].

*Inference:* BETA meant the first reading. An earlier chip, the 1983
32-processor design, had an open-drain LED output "Same as Global", the
NOR of its Global flags, driving an LED tied to the supply, so its LED
lit when any flag was 1 [CHIP83 pp. 3, 29]. *Unknown:* which
specification the 1991 comment means; the 1983 design's rule is the
opposite of the CM-2's, which makes it one candidate.

**What strobes the lights.** A decode of every word of both 6.1.04 images
finds the latch-LED function in these routines only, the same in the
CM-2 and CM-200 images [ARC611 `microcode-cm2/paris-ucode.cs`,
`microcode-cm200/paris-ucode.cs`; research survey §25]. The sources are
on ARC61 tape 2, cm-optional, under `paris/hardware/`:

- Paris `latch-leds` and `latch-leds-always`, which OR the one-bit field
  over each physical processor's virtual processors and latch the result
  (`random/f6102/hodgepodge-uc.lisp`, `random/f6102/latch-leds.lisp`);
- the system display, described below (`common/f6101/blinking.lisp`);
- the CMIOC and framebuffer microcode, in the STOREs that move I/O data
  (`io/f6102/cmioc-ucode-very-new.lisp`, `io/f6102/fb-ucode-new.lisp`);
  *inference:* the lights flicker with the transferred bits during I/O;
- a host path that runs one LOADB, LOADA, STORE triple and saves the
  global, which host Lisp code uses for fault finding and to change RUG
  fields (`common/f6101/execute-nano-instr.lisp`,
  `common/f6101/common-ucode-interface.lisp`, `common/f6101/rug-code.lisp`);
- memory and processor diagnostics (`common/f6101/diag-read-write.lisp`,
  `common/f6101/memory-test-utils.lisp`);
- two router diagnostics: a diagnostic send (`router/f6102/diag-router.lisp`),
  and a microcode version of a router delivery cycle used by a router
  test (`common/f6101/common-news-router.lisp`). The router's own ROUTE
  macro can latch the lights, but no caller in these sources asks it to
  (`router/f6102/router-uc.lisp`).

Every one of these strobes is in a STORE, in both images. In the CM-2
image 120 run at the assembler's default of 4 ticks, all in the I/O read
routines; 180 at 6 ticks, in the I/O and framebuffer writes; 39 at 7
ticks, among them every strobe outside the I/O and framebuffer routines;
and 2 at 8 ticks and 64 at 11, in the framebuffer reads. The CM-200
image runs the 39 seven-tick words at 6 ticks [the decode above;
research survey §25].

So Paris arithmetic, communication and floating-point operations leave
the lights as they are. A fault-finding tool writes ones into every chip
on boards that report a thermal warning, latches, and asks the operator
to look at the lights, so a hot board's 32 lights go dark [ARC61 tape 2,
cm-optional `hardware/error/f6101/find-cm-error.lisp`].

**Display modes.** The modes are chosen with `set-system-leds-mode`
[PARIS60 p. 591; ARC611 `include/paris.h`]. The behaviour column is the
1991 microcode's [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`,
`paris/hardware/random/f6102/blinking.lisp`].

| C/Paris | Lisp/Paris | Behaviour |
|---|---|---|
| `CM_LEDS_OFF` (0) | `nil` | no system display; a `latch-leds` pattern persists |
| `CM_LEDS_ON` (1) | `t` | the blinking memory display |
| `CM_LEDS_THROB` (2) | `:throb` | no longer supported; it latched, on every macroinstruction, a memory bit chosen by the macroinstruction word, and ran the blinking display while idle |
| `CM_LEDS_DIAGNOSTICS` (3) | `:diagnostics` | lights untouched |
| `CM_LEDS_PERFMON` (4) | `:performance-monitor` | no longer supported |
| `CM_LEDS_SYNC` (5) | `:synch` | lights untouched; checks that ganged sequencers stay in step |
| `CM_LEDS_BLINK_SYNC` (6) | `:blink-and-synch` | the blinking display stepped about 15 times faster, with the same check |
| `CM_LEDS_TIMER` (7) | `:timer` | lights untouched; counts idle time |

PARIS60 lists the first seven modes and says the off mode turns all the
lights off [PARIS60 p. 591]; paris.h 6.1.04 adds the timer mode and marks
throb and the performance monitor unsupported [ARC611 `include/paris.h`].
*Note:* the 1991 Lisp code that switches modes latches nothing, so
switching to off leaves the last pattern in the lights [ARC61 tape 2,
cm-optional `paris/hardware/random/f6102/blinking.lisp`]. *Unknown:*
whether the C library clears the lights.

**The blinking display.** While the sequencer's input FIFO is empty, the
dispatch loop runs the display routine [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/blinking.lisp`, `common-ucode-uc.lisp`;
ARC611 `microcode-cm2/paris-ucode.cs`, decoded]. The routine:

1. waits a programmed count;
2. on its first pass since it was entered, reloads the saved memory
   address from scratch RAM;
3. moves to the next memory bit address, covering the physical
   self-address field and then user memory from the end of the system
   scratch area to the top of physical memory, and wrapping;
4. tests the address with two STOREs that do not latch the lights, the
   first offering each processor's bit at that address to the global
   line and the second its complement; if no processor offers a 1 in the
   first, or none in the second, the bit is the same in every processor
   of the section, and the routine goes back to step 3 without waiting;
5. otherwise offers the bit again in a third STORE, the one that latches
   every chip's light; every processor's condition is forced to 1 in all
   three;
6. goes back to step 1.

A FIFO word ends the routine within a few words during the wait and
around a show. While the routine skips addresses it tests for one once
or twice per address, so a FIFO word can wait up to one pass of the
skip loop, about 25 to 28 words. A time-sharing request ends the routine
only during the wait or right after a show. It is not tested while the
routine skips addresses, so a request that arrives during a scan waits
until the routine reaches a plane to show or a FIFO word arrives.

The routine saves the address to scratch RAM only when it leaves during
a test or in the two words right after a show; leaving during the wait
saves nothing. So a machine left idle steps one plane per wait, and an
idle period that ends during a wait discards the planes it showed: the
next period starts again after the saved address. *Inference:* most
idle periods end during a wait, since, when memory is not uniform, the
wait is nearly all of the routine's time. A program that runs with idle
gaps between one and two waits long then sees the same plane in every
gap, and the lights seem frozen. How long a scan delays a time-sharing
request rests on the timing below: up to seconds when memory holds
nothing.

**Speed.** Cold boot sets the wait to 120,000 counts, and the
blink-sync wait to 12,000 [ARC611 `etc.sun4/coldboot-paris`; research
survey §22]. Each count takes three microwords in the blinking routine
and two in the blink-sync one [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/blinking.lisp`]. *Inference*, taking one
microcycle per CM clock period (section 9.1):

- an idle CM-2 at 7 MHz shows a new bit plane about every 51 ms, a
  10 MHz CM-200 about every 36 ms, and blink-sync about every 3.4 ms;
- two of the wait loop's three words force a synchronization with the
  Nexus clock and allow a memory refresh after them, so the wait may be
  longer, by an amount not known;
- a skipped address costs about 28 clock periods, so a scan through
  memory holding nothing takes about 4 s at 1 Mbit per processor, during
  which the lights keep the last plane.

Dan Aronson, who wrote the CM-2 display, describes it as sending the
"bitwise or" of each chip's processors' memory to its light, and for a
simulator of it suggested a step of 100-250 ms [HUDSON]; that is a
suggestion, not a measurement of the machine.

**Defaults.** A C/Paris cold boot selects the blinking display [ARC611
`etc.sun4/coldboot-paris`]. The Lisp default is the same, set at the end
of cold boot [ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/blinking.lisp`,
`boot/beta/f6101/lisp-hardware-interface.lisp`]. The microcode image as
loaded, before cold boot, runs the diagnostics dispatch cycle, which
leaves the lights alone [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`]. A warm boot keeps
the mode [PARIS60 p. 669]. Cold boot clears all memory and writes
per-processor data [TS87 p. 30], among them each processor's cube
self-address at address 261 (section 16.4, step 7). *Inference:* an idle
machine then shows the
self-address planes: four planes with every light dark, from the bits
that number the processors on a chip, where every chip has a 1; then one
plane per chip-number bit, lighting the chips whose bit is 0. Then it
keeps the last of them while it scans the rest of memory. The other
per-processor data of step 7 lie between the address field and `0x600`,
which the scan skips; whether cold boot leaves anything above `0x600`
has not been checked, and anything it does leave would add planes.

**The random pattern.** A Lisp utility, `random-and-pleasing-lights`,
added in May 1988 [ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/hodgepodge-uc.lisp`, change log], selects
the blinking display and fills a 32,000-bit field with random bits in
processor 0 of every chip only [ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/hodgepodge.lisp`]. It relies on memory that
a cold boot has cleared, and its closing message tells the user to
cold-boot and try again if the pattern does not look nice. With the
other 15 processors at 0, the display then shows a fresh random half of
the lights at each step. The machine shown at MoMA runs a simulation of
this pattern on replica panels [HUDSON].

**Which STORE a light shows.** *Inference:* a light takes the value of
the STORE that strobes it. The pin carries the Global-latch's output and
the latch takes its new value on the STORE [BETA p. 8], so this depends
on timing that BETA does not give. In the blinking display the strobing
STORE offers the bit shown, and the STORE before it, the second test,
offers the bit's complement. With the random pattern only processor 0
of each chip holds a random bit and the other 15 hold 0, so the
complement has a 1 in every chip. Had the lights taken the preceding
STORE's value, the random pattern would show every chip the same, all
dark, instead of a random half [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/blinking.lisp`,
`paris/hardware/random/f6102/hodgepodge.lisp`]. The microcode samples the
shared global line itself two words after a STORE (section 7.6); a latch
on each chip's own pin need not wait.

**Where the lights are.** The cube is about 1.5 m on a side and is made
of eight subcubes; each holds 16 processor boards, a sequencer board and
two I/O boards, standing vertically [TR88 p. 7; THIEL94 p. 15]. The 16K,
32K and 64K machines share an enclosure of 56 x 56 x 62 inches [CMSPEC91
p. 2]. Each subcube holds nine dimensions of the 12-dimensional chip
hypercube, 512 chips [THIEL94 p. 15], and each subcube face shows two
panels of lights, 8 columns by 32 rows [CMSPEC91 p. 1; HUDSON].

In a surviving machine the card cage has twenty slots labelled, left to
right, CM8 to CM15, I/O1, an unlabelled slot, UC0, I/O0, and CM7 down to
CM0; the four middle slots show no lights [HUDSONPH 32907926133]. Each
processor board's front edge carries a vertical strip of black
right-angle housings at a pitch of 0.5 inch, each with room for two LEDs
about 5 mm apart. In the top 11 housings both places hold an LED; below,
only the lower place does [HUDSONPH 32878843504, 33337079670]. A strip
shows its board's 32 chip lights: a matrix board has 32 processor chips
and one light per chip [TR88 p. 7], and each panel column has 32 rows
[CMSPEC91 p. 1]. A strip carries more LEDs than that: 37 are in view in
the 26 housings that HUDSONPH 33337079670 shows before the photograph
ends. *Inference:* each housing holds one chip light, in its lower place,
and no housing is without one, so a strip has 32 housings and 43 LEDs.
HUDSON gives 32, and the strip's letters, one per two housings, give 32
if they run A to T without I, O, Q and S. The 11 further LEDs then sit in
the upper places of the top 11 housings, within the panel's top 11 rows,
so the housings keep the 32-row grid; in CMSPEC91's photograph of a
running machine no light shows off that grid [CMSPEC91 p. 1]. They are
described under "Other lights".

*Inference:* the horizontal pitch, one slot, is about 20 mm. The metric
tape along the slots in HUDSONPH 32907926133 gives 19.9 mm; every image
gives a ratio of horizontal to vertical pitch between 1.44 and 1.8, where
25.4 mm would need 2.0. *Conflicting:* HUDSON gives 1 inch. *Inference:*
the front shows the faces of the four front subcubes and the back those
of the four rear ones, 512 lights per face.

*Inference:* light m shows physical processors 16m to 16m + 15 [PARIS60
p. 307], and those are chip m in chip-select order. A processor's
self-address is its chip's position times 16 plus its position on the
chip (sections 7.1, 16.4), and the random pattern's choice of processor 0
by the low four bits agrees [ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/hodgepodge.lisp`]; the inference is that the
chip's position is its place in chip-select order. Within a sequencer's
chip-select space, bits 8:5 pick the board, read as the slot CMb, and
bits 4:0 the chip on it, as the sequencer board drives them (section
5.8). The chip-number bits above 8 pick the subcube, nine dimensions to a
subcube [THIEL94 p. 15]. *Unknown:* the order of the chips along a strip,
which backplane fills which subcube, whether the rear faces are
mirrored, and how ganged sections number their chips (section 22,
question 27).

*Inference:* a 16K or 32K machine has dark subcubes in the shared
enclosure [CMSPEC91 p. 2]. TR88 puts a sequencer board in every subcube,
while a 64K machine has four sequencers [TS87 p. 30]; whether some UC
slots are empty is *unknown*. The CM-2a, which has 4K or 8K processors
[TS90 p. 12], is a single cube [THIELWEB]. *Inference:* it is the
enclosure of 26 x 26 x 43 inches that CMSPEC91, which names no model,
gives for 4K and 8K systems [CMSPEC91 p. 2], with 256 or 512 lights;
their arrangement is *unknown*. The
CM-200 runs the same display microcode [ARC611
`microcode-cm200/paris-ucode.cs`]; *inference:* it has the same cabinet
and lights.

**Appearance.** The lights are red [TR88 p. 7; THIEL94 p. 15]: round,
domed, diffused LEDs in black right-angle housings on the board edges
[HUDSONPH 32878843504; CHMPH -03], seen through the skin [THIEL94 p. 15;
CMSPEC91 p. 1 photograph]. *Estimate:* a lens is about 3 mm across,
about a quarter of the housings' 12.7 mm pitch [CHMPH -03]
(research survey §53). With the doors shut an unlit LED does not show,
and an unlit door shows at most a faint reddish cast [SGIPH VAHWDvV].
A lit one shows as a soft red spot about one housing pitch across,
whose halo runs into its neighbours' along a strip; the spots' centres
are saturated red in THIELPH and MIMMSPH, pinkish red in ICMPH, and
white in none, though each photograph's exposure is unknown [THIELPH;
MIMMSPH; ICMPH] (research survey §53). Through the door's satin window
(below) a lit light keeps a small, distinct core inside a halo about a
pitch across at half its height [ICMPH; THIELBW]; nothing shows the
window spreading it further (research survey §60). *Estimates*, measured on two
photographs: the lights' grid spans about 0.56 to 0.61 of a door's
width and 0.63 of its height, and sits about 0.055 m off the door's
centre toward the channel between the columns [THIELPH; MIMMSPH]; the
height implies a row pitch near 13.6 mm, *conflicting* with the
0.5-inch housing pitch measured on a board (research survey §53). *Inference:* each light is
simply on or off, since its latch holds one bit. *Unknown:* the LED part,
its current and brightness. "The lights are there because we love them,"
Hillis wrote in 1987 [TMCMAIL87 p. 81].

The cabinet is black [THIEL94 p. 15], "matte-black" in ZKM's
description [ZKM], with soft, broad highlights in a museum photograph
[MIMMSPH], and photographs of several machines agree on its form
[THIELPH; THIELBW; SGIPH VAHWDvV, iAWfH9G, IHBKZJy; CHMPH -02;
MIMMSPH; ICMPH; HUDSONPH 33337090920]. Photographs of a CM-1 at the
Computer History Museum show the same form in close-up [CM1PH], and
each detail below that they add is confirmed on a CM-2 photograph
unless it is marked otherwise (research survey §60). The eight
subcubes stand apart. The gap between the two levels holds a recessed
band of thin plates over metal perforated with round holes, between
rails, with a post at each corner; head-on the plates look like vertical
fins [CHMPH -02; MIMMSPH], and from aside their edges zigzag [ICMPH; SGIPH
IHBKZJy, iAWfH9G; CM1PH 2714, 2716]. *Inference:* each plate is
perpendicular to the face, its front edge slanting in depth and the
next plate's the other way, as the zigzag grows with the angle of view
[CM1PH 2712, 2715, 2716]. The gaps between the columns hold recessed
channels: a row of vertical slats over perforated segments with bars at
their joints, running from the plinth through the band's level to
about 0.09 m below the tops [SGIPH IHBKZJy; ICMPH; MIMMSPH; CM1PH 2709,
2710, 2711], and above them the subcubes' sides facing the channel carry
a vent strip of slots [MIMMSPH; ICMPH; CM1PH 2718, 2719]. The upper
subcubes' tops are fine square-grid gratings in a frame [MIMMSPH;
THIELBW; CM1PH 2718, 2719]. The cabinet stands on a perforated plinth
set back from the faces; no lettering shows on any door. Each face of a
subcube is a door, a slab that slides aside [SGIPH IHBKZJy, iAWfH9G;
HUDSONPH 33565162382] and stands proud of the bands. Its outer face is a
large dark translucent window [HUDSONPH 33337090920, 33565162382], dark
red seen from inside, where red panels line the chassis [SGIPH
a2yFC0S]. The window runs edge to edge in a bezel of about 1/32 to 1/16
inch, with no fixture on the door's front, on the CM-2 and the CM-1
alike; round locks sit on the door's side face toward the channel, and
the channel's grilles lie about an inch behind the glass [CM2ACC;
research survey §60, finding 16]. Whether there is a latch slot is
*unknown*. The window's face is satin, frosted-looking: it shows the room
and its lamps only as broad, soft glows, while the edges show crisp
highlights [ICMPH; MIMMSPH; HUDSONPH 33337090920; SGIPH IHBKZJy], and
the CM-1's doors look the same [CM1PH 2709, 2711, 2713, 2716] and, to
the eye, "almost like frosted glass" [CM1OBS]. Nothing shows the two
machines' doors to differ. The window's material is *unknown*: MoMA's
record of its CM-2 gives "Steel, plexiglass, and electronics" [MOMA,
quoted second-hand], Thiel's "skin of the machine" names no material
[THIEL94 p. 15], and no other source names one; *inference:* a satin or
frosted acrylic would fit them all.

The front channel carries, in the upper level, a dark panel headed
"Status". Under the heading is a 2 x 2 block of raised square tiles
marked α and δ above, β and γ below; then a blank plate; then a 2 x 2
block of plates, each with a rotary switch under a bar knob, a small red
lamp and the same letter in the same place [CM1PH 2705, 2706, 2709,
2710]. A CM-2 shows the same layout of keys and switches [ICMPH]; its
heading is not resolved there, and a light spot at a corner of each key
is probably the letter, so that the CM-2 carries the heading and the
letters is an *inference*. On the CM-1 each switch's lamp, a red dome
above the knob [CM1PH 2706], shows that the switch has turned its
quarter of the machine on [CM1ACC]. No CM-2 photograph resolves the
switches' lamps. In THIELPH the panel shows eight places of a small
red point, in four rows of two a tile's pitch apart within each block,
seven lit and the top left one dark [THIELPH]; by their places the lower
four are the switches' lamps, so that the CM-2 has them too, and the
upper four lie on the tiles (*inference*; research survey §60, finding
15). *Inference*, after the project owner's
suggestion [CM1ACC]: a lamp behind each tile shows whether its
sequencer is active, unseen while dark, since the unpowered CM-1's
tiles show none [CM1PH 2705]; THIELPH's machine would then have four
sequencers switched on and three of them active. Near the level's foot
is an emergency stop: a square push button
marked EMERGENCY STOP SHUTDOWN, STOP in red-orange, in a brushed-metal
bezel [CM1PH 2708, 2709]. The CM-2 has its square switch in that place
[THIELBW; THIELPH; ICMPH]; that it has the same bezel and marking is an
*inference*. What the switches do beyond turning a quarter of the
machine on, and which sequencer each letter names, is *unknown*;
*inference:* the four letters name the four sections of a machine of
four sequencers, α to δ in the alphabet's order. *Estimates*, measured on
MIMMSPH and THIELBW with the cabinet's 56 and 62 inches as the scale:
the plinth about 0.13 m tall, 8% of the height, and set back about 0.1
m; the band between the levels about 0.11 m and the channel between the
columns about 0.12 m; the doors about 0.65 m wide and 0.67 m tall; the
Status panel about 0.13 m tall, centred about half-way down the level
(research survey §53). *Estimates*, measured on CM1PH 2705, 2708 and
2710 with a door's height as the scale: the Status panel about 0.074 m
wide, its tiles and switch plates about 0.022 m square, a switch's lamp
about 0.0023 m across with its centre about 0.004 m below the plate's
top; the stop's bezel
about 0.041 by 0.064 m and its button about 0.022 m across; the band's
plates about 0.012 m apart, as on MIMMSPH; the channel's slats about
0.013 m apart, 8 of them on the CM-1 (9 not excluded) and on CHMPH
-02, whose model is unknown, so that a CM-2's channel has 8 is an
*inference* (research survey §60). *Estimate*, from the spacing of
THIELPH's rows of points on a CM-2, the CM-1's tiles showing no lamp:
a tile's point about 0.007 to 0.009 m below the tile's top [THIELPH;
research survey §60, finding 15]. *Conflicting:* the CM-1's Status
panel sits about 0.03 m lower than the CM-2's (research survey §60). MoMA's record gives the machine as 62 x 58 x 57
inches [MOMA], *conflicting* with CMSPEC91's 56 x 56 x 62 in its
width and depth; the record is second-hand and may include the doors.

An opened surviving machine stands on a raised floor of square,
near-white tiles with dark seams under an exposed ceiling [SGIPH
a2yFC0S], a modern photograph; no photograph of a CM-2 in a machine
room of its time has been found (research survey §53).

**Other lights.** A strip carries more LEDs than its board's 32 chip
lights (see above); what the others show is *unknown*. *Inference:* they
are the upper LEDs of the top 11 housings and show something other than
the chips. The processor boards have error LEDs that cold boot clears
together with each board's bus-parity status [ARC61 tape 2, cm-optional
`boot/beta/f6101/boot.lisp`,
`paris/hardware/common/f6101/common-ucode-interface.lisp`]. The sequencer
board has an LED, U379, wired from the supply through a resistor to the
node that a jumper marked for disabling matrix refresh connects to
ground [SEQSCH sheet 20]; *inference:* it lights while that jumper is
fitted, that is, while matrix refresh is disabled. Where these sit, and
whether the error LEDs are the extra 11, is *unknown*.
The number 11 matches the processor board's status bits other than bit 7
(section 5.8); that is a lead, not a finding.

---

# Part III. Microcode

This part describes the layers between the front end's calls and the
sequencer's microcode: the macroinstructions that cross the FIFO, IMPs,
CMIS, and the surviving microcode images and tools. How the sequencer
executes microcode, the 128-bit microword field by field, dispatch, traps
and loading are in the companion document
[The CM-2 Microcode](cm2-manual-microcode.md), which chapter 8 summarizes.

## 12. Macroinstructions and the FIFO protocol

### 12.1 What crosses the FIFO

Everything the front end asks of the CM passes through the sequencer's input
FIFO as 32-bit words, and every answer comes back through the output FIFO
[OS88 p. 4; IMP p. 6]. The host library's primitives are "write one 32-bit
word to the FIFO" and "read one 32-bit word from the FIFO"
[ARC611 `include/impctl.h`].

A **macroinstruction** is a call to a microcode routine: the routine's entry
point, followed by the routine's arguments [IMP pp. 5, 7]. CMIS
instructions, IMP control operations and housekeeping functions are
macroinstructions, and Paris operations are carried out by sending them;
a Paris call sends none, one or several (section 12.5). The microcode's
front-end **dispatch table** maps the call to the routine [IMP p. 7].

A generated assembler file defines a constant `_UCE_<routine>` for each
of the 4,392 routines that the symbol file marks callable inline from an
IMP (properties bit 17, section 15.3) and that the WTL3164 layout holds,
holding the routine's IMP inline entry in that layout [ARC611
`microcode-cm2/paris-64-ucode.s`, `paris-ucode.mis`]. The CM Fortran
run time links it and refers to the constants from tables in its data;
the Paris libraries refer to none of them. *Inference:* the tables are
lists of IMP steps, whose step words are inline entries (section 13.5)
[ARC611 `lib.sun4/libcmrts-1.1-CM2-6104.a`, `libparis2-6104.a`, symbols
and relocations; research survey §71, finding 12]. *Unknown:* how that
run time works on a machine with WTL3132s, whose layout gives 572
CMIS-FPU routines other entries than the WTL3164 layout does [research
survey §28, finding 4; §71, finding 12].

**The first FIFO word of a front-end macroinstruction** carries a 12-bit
**dispatch code** in bits 31:20 and a 20-bit argument, often a CM memory
address, in bits 19:0; further arguments follow as whole words. For
example, the host loader's command that issues one LOADI is one word
with the routine's dispatch code and the target address in the low 20
bits, followed by a word packing two 16-bit arguments. Its command that
reads the saved global bit is one word with that routine's code, after
which the host reads the answer from the output FIFO [ARC611
`etc.sun4/coldboot-paris`, static analysis]. The symbol
file's second number after each routine's name is this dispatch code
(section 15.3); 1,069 routines have one, with values from 51 to 1,155
[ARC611 `microcode-cm2/paris-ucode.mis`]. The symbol file is the
reference for which code selects which routine (companion section 7).
This fits the sequencer's D-bus source that reads input-FIFO bits 31:20
as a 12-bit value and the symbol file's entry named
`MACROINSTRUCTION-DISPATCH-12-20` (section 8.5).

**Argument words.** The words after the first carry the remaining
arguments in a few fixed shapes, which TMC's generated host stubs record;
companion [section 7](cm2-manual-microcode.md#7-dispatch-codes) states
the convention. Which arguments a given routine takes is found from the
symbol file and the routine's stub; this manual lists them only for the
routines cold boot issues, in
[Appendix E](#appendix-e-argument-layouts-of-the-cold-boot-macroinstructions)
(section 16.4) [research survey §16, finding 47; §22, finding 1].

The host library keeps a count of free input-FIFO slots and refills the
count from the FEBI's HBUS status register (HSTAT) when it runs out. If the
input FIFO is empty, it assumes 510 free words; if the FIFO is only flagged
ready, it assumes 250. A CM exception or an HBUS error while waiting is
treated as a hard error [ARC611 `etc.sun4/coldboot-paris`, static
analysis; `sys/cmreg.h` for the HSTAT bits]. The routine is the Paris
library's: the library member that defines its entry point,
`_CMI_wait_for_room_in_ififo`, holds the two counts and the timeout
message `coldboot-paris` prints while waiting for the FIFO, and
`coldboot-paris` links it from there [ARC611
`lib.sun4/libparis2-6104.a`, symbol table, strings and static
disassembly].

The input FIFO's chips hold 512 words, and its ready flag means that at
least half of them are free, room for 256 words [SEQSCH sheet 1; ARC61
tape 1, cm-required `hardware/vmefebi/f6100/vmefebi-code.lisp`]. The
board also prefetches the head word into a holding register, so an empty
FIFO takes 513 words. TMC's 1991 FIFO test writes 513 words to a
sequencer that pops nothing. It expects the chips to read empty after the
first word and full after the last [ARC61 tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-fifo.sbin4`, static analysis;
research survey §31, finding 2]. *Inference:* the library's counts keep a
margin below what the flags promise: 250 against the 256 free words of
the ready flag, and 510 against the 512 words the chips hold when
HSTAT's input-empty bit is set. Whether that bit also counts the holding
register is *unknown* (research survey §31, findings 2, 3).

A write to a full input FIFO is acknowledged and lost.

- The sequencer board acknowledges every FIFO access whatever the FIFOs
  hold (section 10.2).
- A 7201A ignores a write while it is full [IDT7201 p. 4].
- No flag records the lost word, and no full line leaves the board, so
  neither the Nexus nor the FEBI can hold a write for lack of room
  [SEQSCH sheets 1, 2, 7, 8, 42].
- TMC's fill test writes past the point where the input-ready flag drops,
  and expects every word to land [same test].

*Inference:* the write completes like any other, with no error, and its
word is lost (research survey §31, finding 3).

The board acknowledges a read of an empty output FIFO too, and the empty
chips leave the data lines undriven [IDT7201 p. 4]. The driver's read path
waits once for output ready. It then reads every word the caller asked
for without checking again, and only then tests the latched HBUS timeout
[ARC611 `sys/cm.c`, `sys/cmreg.h`]. *Inference:* the Nexus or the FEBI
holds a read of an empty output FIFO until a word arrives or the time
limit expires. *Unknown:* what they do; no Nexus or FEBI drawing is
available (research survey §31, finding 6).

### 12.2 Two kinds of entry points

Microcode routines written with the older DEF-MIN-MIC macro have a
front-end entry point, which first pops the routine's arguments from the
input FIFO, and an "after FIFO pops" entry point used when the arguments are
already in registers. Routines written with DEF-MIN-MIC-CALLABLE take their
arguments in registers %R39 downward. Newer routines have only inline entry
points and cannot be called from the front end's dispatch path
[IMP p. 16]. IMPs call older routines through the after-FIFO-pops entry
(section 13.5).

### 12.3 Ordering, errors and results

A process may send many instructions before reading anything back. Errors
are usually checked only when results are read, so an error can exist for
some time before the program notices it [OS88 p. 9]. Microcode reports a
fatal condition by raising a **CM exception**, visible to the host in the
FEBI status and optionally as an interrupt [ARC611 `sys/cmreg.h`]. The
IMP-ERROR macroinstruction uses the microcode's "uc-ferror" mechanism to make
the front end print an error message with a code [IMP p. 17]. When the host
receives a CM exception, the runtime calls a Lisp daemon to probe the
hardware and interpret the condition [OS88 p. 6].

### 12.4 Data movement between front end and array

Besides commands, the FIFO carries data [TS90 p. 98]:

- **broadcast**: a front-end value replicated to all processors (passed as
  a macroinstruction argument, then written by microcode);
- **global combining**: one combined value from all processors, read back
  through the output FIFO;
- **scalar access**: one 32-bit value read or written anywhere in any
  processor.

### 12.5 From a Paris call to macroinstructions

PARIS60 says Paris is sometimes called a "macroinstruction set" and
that its functions act by sending macroinstructions to the sequencer
[PARIS60 p. 21]. The relation is not one to one. The 6.1.1 C library
shows how the calls map, by static analysis [ARC611
`lib.sun4/libparis2-6104.a`, `libparis.so.6104.0`, `include/paris.h`,
`include/paris-internal.h`; research survey §71, findings 6-11]. Below,
a **coded routine** is one of the 1,069 routines with a dispatch code
(sections 12.1 and 15.3), the routines the front end can call directly.

- **Writing a macroinstruction.** A library function writes each
  macroinstruction in line. It first records where the macroinstruction
  begins, by copying the pointer of the library's word buffer into a
  variable that marks the boundary between macroinstructions, and then
  stores each word at the input FIFO's mapped address, counting down
  the free slots (section 12.1) and waiting when they run out. The
  first word's dispatch code is a constant in the function's code.
- **One stub per routine.** 1,026 of the 1,069 coded routines have a
  library function of their own that issues that routine once and
  does nothing else but wait for room and report errors. The Lisp
  Paris has the same shape: its generated stubs each write one
  macroinstruction [ARC61 tape 2, cm-optional, the twelve
  `*-entrypoints.lisp` files under `paris/hardware/`; research survey
  §16, finding 47].
- **Entry points.** The library's 1,285 `CM_` entry points mostly call
  internal functions rather than stubs directly. Following those
  functions' direct calls:
  - 117 entry points can send no macroinstruction at all: attaching,
    geometries, field IDs and aliases, the `fe-` operations and other
    bookkeeping on the front end (PARIS60 p. 41 says the `fe-`
    operations run on the front end);
  - 324 can send at most one routine besides the VP set-up loads of
    the next item: 288 one operation routine after a set-up load, 33
    one operation routine alone and 3 only set-up loads;
  - 844 can send several, either because the operation has versions
    for different FPUs or because it loops, grows the stack or works in
    stages, as sends, scans, division and multiplication by a constant
    do.

  These are the routines an entry point can reach; one call sends those
  its arguments, the machine and the library's state select. The
  analysis does not follow indirect jumps and calls (through a pointer
  or a switch table), and 30 of the entry points in the first two
  groups reach one, among them the attach, detach and power-up entries;
  for those the count may be short.
- **VP set-up, cached.** Before an operation on fields the library
  loads the sequencer registers that step each operand from one VP to
  the next, with one of the LOAD-*-VP-REGISTER(S) routines, and skips
  the load when the values it last loaded already match. So a call of
  `CM_u_add_3_1L` sends U-ADD-3 alone, or a set-up load and then
  U-ADD-3. The Lisp Paris keeps the same cache [ARC61 tape 2,
  cm-optional `paris/hardware/mechanisms/f6101/new-vp.lisp`].
  *Inference:* the registers are the increment registers %I1-%I4 that
  the IMP manual describes Paris using for VP looping [IMP p. 8].
- **Floating point by FPU.** `CM_f_add_2_1L`, the one floating-point
  path traced, tests the format and the FPU type. With WTL3132s it
  sends the set-up and a WTL3132 routine. With WTL3164s, for single and
  double precision, it sends the set-up and EXECUTE-IMP with an IMP of
  the `paris-float-arithmetic` library and its arguments, so the
  operation runs as that IMP's steps (section 13). In the remaining
  cases it sends the set-up and an MM-BETA routine; *unknown:* what
  "MM" stands for. 402 entry points can reach EXECUTE-IMP;
  *inference:* most of them choose between the FPUs the same way.
- **Processor reads.** `CM_u_read_from_processor_1L` sends
  PHYSICAL-UNSIGNED-READ-PROCESSOR-N, a routine that uses SPRINT, on
  every machine. PHYSICAL-NON-SPRINT-READ-PROCESSOR-N is reached from no
  `CM_` entry point, only from the IMP library's field reader,
  transposer dump and command interpreter.

The routine names follow the operations but are not Paris's names. Of
the 1,069 coded routines, 799 have no package prefix, 137 are in `OCM:`
and 133 in `OCMI::`. Only 25 keep a Paris length-format suffix such as
-1L; the rest name the operation without one (U-ADD-3 for
`CM:u-add-3-1L`). 94, mostly in `OCM:` and `OCMI::`, equal a Paris
entry point's name without the package; the 22 MM-BETA-* names are
Paris floating-point names with that prefix; the 64 OCMI::WTL3132-*
routines are WTL3132 versions. Others name their mechanism: 166 begin
PHYSICAL, 163 IMP, 20 DIAG. By the library functions that reach them,
495 coded routines serve Paris entry points, 69 only the IMP library,
18 only CMSSL and 13 only the framebuffer functions; the other 474 have
stubs that none of those entry points reaches. No CMIS routine has a
code (section 14.1) [ARC611 `microcode-cm2/paris-ucode.mis`; research
survey §71, findings 14 and 15]. Which code belongs to which routine is
in the symbol file, which stays the reference (companion section 7).

## 13. IMPs: programs in the sequencer

### 13.1 Concept

An **IMP** (Internal Macroinstruction Procedure) is a list of
macroinstruction calls kept in the sequencer's scratch RAM, which a
microcode routine, the **IMP executor**, works through. Since the
sequencer steps through the list itself, the steps cost no host-to-CM
communication, and so each macroinstruction can be a small primitive
[IMP p. 5]. An IMP's steps can do sequencer
housekeeping (registers and a stack), control flow (branches and loops)
and work on data in the CM. The front end can pass an IMP parameters
through the input FIFO, and the IMP can hand results back through the
output FIFO [IMP pp. 5-6].

IMPs are written in Lisp syntax (Symbolics or Lucid Lisp on Sun) or in a
file processed by the IMP assembler IMPASS on UNIX [IMP p. 6]. The front end
runs an IMP by its identifier; the library loads it into the sequencer if it
is not already loaded and executes it once [IMP pp. 6, 8].

### 13.2 Format and execution

Each step of an IMP is the microcode entry address of a macroinstruction
followed by its arguments, one 32-bit word each [IMP pp. 5, 9]. The executor
keeps a step counter, calls the macroinstruction at the current step, and on
return moves to the next; control macroinstructions change the step counter
to implement jumps, loops and calls. Many steps skip that return and pass
control straight to the next step (the fast return, below). An IMP ends
only by executing IMP-EXIT [IMP pp. 8, 17].

The stored format is skewed: the arguments of step N are stored after
the entry address of step N+1, which the IMP manual puts down to the way
the executor steps through an IMP [IMP p. 21]. Some macroinstructions use the
"arg1-counter" form, in which their first argument occupies the place of the
next step's entry address so it can be loaded straight into the hardware loop
counter, possibly offset by a constant to account for pipeline effects
[IMP pp. 21-22]. IMPASS hides these details. CMIS describes the executor
as a very tight dispatching loop in the sequencer [CMIS p. 7].

The executor's source gives the order of reads behind the skew. In one
microword it loads the dispatch register with the next step's entry
address from scratch RAM, advances the scratch-RAM counter, and calls
the current step through the dispatch register. The current step's
routine therefore starts with the counter two words past its own entry,
which is where the skewed format puts its arguments [ARC61 tape 2,
cm-optional `imps/f6102/executor.lisp`]. The decoded EXECUTE-IMP words
of the 6.1.04 image have the same fields [ARC611
`microcode-cm2/paris-ucode.cs`; research survey §28, finding 6]. That
the call goes to the step loaded before, not to the one loaded in the
same word, is the source's comment; no measurement shows it.

More than half of the IMP and CMIS routines do not return to the
executor. Their last word is the IMP layer's **fast return**: it loads
the dispatch register with the next entry from scratch RAM, advances
the counter and jumps through the register to the step loaded before,
as the executor's word does, but with a jump instead of a call [ARC61
tape 2, cm-optional `imps/f6102/ucmacros.lisp`]. In the 6.1.04 image 2,206 words of the
WTL3132 layout have that form, in 2,137 routines, all named IMP-* or
CMIS-*, all with an IMP inline entry and none with a dispatch code; the
WTL3164 layout has 2,467 in 2,394 routines. With 25 variants that load
the next entry from Q or a register, 2,149 of the 3,571 IMP and CMIS
routines of the WTL3132 layout end this way, and 2,406 of the 4,419 of
the WTL3164 layout [ARC611
`microcode-cm2/paris-ucode.cs`; research survey §71, findings 2-3].
*Inference:* a jump pushes nothing, so the executor's return address
stays on top of the sequencer stack while steps chain this way, and the
first step that returns plainly goes back to the executor, whose next
word calls the step after it. Every step is then entered by one
transfer through the dispatch register, the executor's call or the
previous step's closing jump.

### 13.3 Registers

The sequencer has 64 registers. The IMP manual of September 1989 assigns
them as follows [IMP pp. 8, 11, 21]; the 1991 microcode moves the
pointers and counters (below):

| Name | Hardware register | Use |
|---|---|---|
| %A1-%A12 | %R1-%R12 | general and argument registers |
| %C3, %C4 | %R13, %R14 | counters |
| %P3, %P4 | %R16, %R17 | pointers (CM memory field addresses) |
| %V | %R41 | vector length (loop count for vector and VP loops) |
| %I1-%I4 | %R42-%R45 | increments (strides) added to %P1-%P4 |
| %CTX/TST/CAR/OFL-BASE | %R46, %R48, %R50, %R52 | memory addresses of the four flags (Paris keeps per-VP flags in memory) |
| %CTX/TST/CAR/OFL-INC | %R47, %R49, %R51, %R53 | flag address strides for VP looping |
| %C1, %C2 | %R54, %R55 | counters |
| %P1, %P2 | %R56, %R57 | pointers |
| %IMP-SP | %R58 | IMP control stack pointer |

In that assignment registers %R0, %R15, %R18-%R40 and %R59-%R63 belong
to other microcode; the IMP manual warns against changing them [IMP
p. 11]. By the same manual, Paris calls clobber %R1-%R39 (so %A1-%A12,
%C3, %C4, %P3, %P4) but preserve %P1, %P2, %C1, %C2; Paris relies on
%I1-%I4 and %V staying unchanged between instructions, because it caches
the VP-looping strides there [IMP pp. 16, 22-23].

**The 1991 assignment.** The 6.1.04 microcode places the registers as
follows. Each routine that receives a named register's value from the
input FIFO writes a single hardware register; the table gives those
registers, read from the decoded image in both layouts [ARC611 `microcode-cm2/paris-ucode.cs`, `paris-ucode.mis`; research
survey §28, finding 5]. The host software's own register list gives the
same numbers for every name except %IO-REG, which it does not list [ARC61
tape 2, cm-optional `imps/f6102/uc-accessors.lisp`]:

| Name | Hardware register | Compared with the 1989 table |
|---|---|---|
| %A1-%A12 | %R1-%R12 | the same |
| %C1-%C4 | %R17-%R20 | moved (1989: %R54, %R55, %R13, %R14) |
| %P1-%P4 | %R21-%R24 | moved (1989: %R56, %R57, %R16, %R17) |
| %N1-%N3 | %R25-%R27 | new; the sources read do not state their use |
| %P5-%P12 | %R32-%R39 | new; the IMP definitions mark them for CM Fortran only [ARC61 tape 2, cm-optional `imps/f6102/defs-uc.lisp`] |
| %V | %R41 | the same |
| %I1-%I4 | %R42-%R45 | the same |
| %CTX-BASE, %CTX-INC | %R46, %R47 | the same |
| %TST-BASE, %FLAG-INC | %R48, %R49 | %R49 is the stride shared by the test, carry and overflow flags (note below) |
| %CAR-BASE, %OFL-BASE | %R50, %R52 | the same; %R51 and %R53 have no IMP name |
| %IO-REG | %R57 | new |
| %IMP-SP | %R58 | the same |

Under the 1991 assignment %P1-%P4 and %C1-%C4 lie in %R17-%R24,
inside the range %R1-%R39 that the 1989 rule has Paris clobber, so that
rule cannot hold unchanged. *Unknown:* which registers Paris calls
preserve in the 1991 microcode.

*Note:* the 1991 microcode has two flag strides, not four: the context
flag keeps its own, and the carry, test and overflow flags share one.
Change-log entries of December 1989 record the removal of the separate
carry, test and overflow strides [ARC61 tape 2, cm-optional
`paris/hardware/mechanisms/f6101/new-vp-uc.lisp`, `new-vp.lisp`]. The IMP
manual, dated September 1989, lists one stride per flag [IMP pp. 8, 21].

### 13.4 Control stack and scratch memory

The IMP control stack lives in scratch RAM, grows upward, and is addressed
through %IMP-SP; offset 0 is the top. It saves the step counter for nested
IMP calls and holds pushed registers [IMP p. 9]. The 16K-word scratch memory
is divided as follows [IMP p. 21]:

| Words | Use |
|---|---|
| 15000-16767 (as printed) | reserved for microcode scratch use; some Paris functions put a scratch stack here |
| 13000-14999 | IMP control stack, growing upward |
| 12000-12999 | IMP scratch space, read and written by IMP-SCRATCH-LOAD and IMP-SCRATCH-STORE |
| 2000-11999 | the IMPs themselves |

*Note:* the printed upper bound 16767 exceeds 16,383, the highest address
of a 16K-word memory, a slip in the source. The IMP manual also places
the control stack in two places: the table puts it at 13000-14999, while
the rules for mixing IMPs with Paris calls say that a few Paris functions
build a stack from 12000 upward, "the same location" as the control
stack's default [IMP p. 23]. It places that Paris stack in two places
too: from 15000 up in the table, from 12000 up in the rules [IMP pp. 21,
23].

*Note:* the 6.1.04 runtime's cold boot lays scratch RAM out differently.
It writes its own values to locations 0-954, stores IMP code from
location 1,083 up, and puts the IMP control stack in the top 284 words,
whether the scratch RAM has 16K or 64K words (section 16.4) [ARC611
`etc.sun4/coldboot-paris`, static analysis; research survey §22, finding
10]. The table above is the IMP manual's, version 5.2 of September 1989
[IMP p. 21].

### 13.5 The control macroinstructions

The IMP mechanism supplies these built-in macroinstructions [IMP pp. 9-20]:

- **Registers:** increment and decrement counters and pointers; move among
  %A, %P, %I and %C registers and from flag bases to pointers; load a
  constant; receive a register value from the input FIFO or send one to the
  output FIFO (also callable directly from the front end, which is how the
  host reads sequencer registers); receive, send, push or pop a masked group
  of registers (four 16-bit masks, A to D, cover all 64 registers); add
  %A registers.
- **Stack:** adjust the stack pointer; push and pop single registers
  (5 cycles each), blocks of %A registers, or the four increment registers;
  read or write stack slots by offset.
- **Flow:** relative jump; jump if a counter is zero or nonzero; decrement
  and jump; call another IMP by scratch-RAM address or indirectly through
  %A11/%A12; fast coroutine calls through linkage registers %A9-%A12 (3
  cycles each way); fast unconditional loops (IMP-LOOP-TOP and a jump
  through an %A register); call a Paris microcode routine at its
  after-FIFO-pops entry; load call arguments; exit; signal an error.
- **Vectors:** copy %V to a counter; add or subtract an increment register
  to or from a pointer; advance all four pointers by their increments; skip a
  block when no processor is selected (6 cycles if not taken); advance,
  save, restore, push or pop flag base registers.
- **Timing statistics:** clear, start (ticks, cycles, page faults,
  refreshes), stop, increment, send and read the performance monitor.

*Note:* the IMP manual names only the single-register send routines as
callable from the front end as well [IMP p. 11]. In the 6104 symbol file,
163 of the 2,011 entries named as IMP routines carry a dispatch code, so
the front end can call them: 76 send routines, 76 receive routines, 9
performance-monitor routines and 2 others [ARC611
`microcode-cm2/paris-ucode.mis`]. The symbol file is the reference for
which code selects which routine (companion section 7).

**Running an IMP from the front end.** Three routines with dispatch
codes do it, each called as a macroinstruction (section 12.1) [ARC61
tape 2, cm-optional `imps/f6102/interface-ucode.lisp`, `mi-io.lisp`,
`executor.lisp`, `imps-entrypoints.lisp`, `interface.lisp`,
`memory-accessors.lisp`; research survey §28, finding 4]:

- IMP-LOAD-SRAM-INTERNAL stores words in scratch RAM. Its first word
  carries the word count as the argument; the next word is the scratch
  address, and the words to store follow, from that address up.
- IMP-RECEIVE-<register> (for example IMP-RECEIVE-%P3) sets one
  register. Its first word carries argument 0, and the next word, a
  whole 32-bit value, goes into the register.
- EXECUTE-IMP runs the IMP whose scratch address is its argument. It
  pushes a one-word frame on the IMP control stack, so %IMP-SP must
  already be valid, and runs the steps until IMP-EXIT pops the frame and
  returns to the dispatch cycle. When the IMP's own steps receive
  values from the input FIFO, the host sends those values after the
  EXECUTE-IMP word.

Each step word is the routine's IMP inline entry in the layout loaded:
the third number of its symbol-file entry for the primary layout, the
seventh for the alternate (section 15.3). The dispatch cycle writes each
front-end macroinstruction's 20-bit argument into register 1, which is
%A1 (companion section 4.4). So a value put in %A1 by a separate
IMP-RECEIVE-%A1 before EXECUTE-IMP is overwritten by EXECUTE-IMP's own
argument, the IMP's address. *Inference:* this fits the IMP manual's
statement, of 1989, that running an IMP destroys only %A1 [IMP p. 8];
the manual gives no reason for it. Inside an IMP no dispatch
intervenes, and shipped IMPs do receive %A1 as a step [ARC611
`microcode-cm2/shuffle.ilb`].

### 13.6 IMP libraries

At initialization the Paris runtime opens a standard set of IMP libraries
listed in `cmss-imp-library-list`: FPU utilities, Paris communication, Paris
floating-point arithmetic, leader spread, math library, utilities, shuffle,
"twuffle" and CMSSL [ARC611 `microcode-cm2/cmss-imp-library-list`]. A
library file is ASCII. Its first line marks it as an indexed library and
gives, in hexadecimal, the byte offset at which the first IMP begins,
which is the length of that line and the index together. The index gives
each IMP's name and its offset, also in hexadecimal, counted from the
end of the index. Each IMP then has a header naming the machine type and
microcode version (for example CM2, 6104), followed by numbered steps.
Each step is either a symbolic macroinstruction name or a literal
argument [ARC611 `microcode-cm2/utils.ilb`, `shuffle.ilb`]. The steps
are in the stored, skewed order of section 13.2: a literal argument
follows the entry of the step after its own, and only the first argument
of an arg1-counter routine directly follows its own step, in the place
of the next step's entry [ARC611 `microcode-cm2/shuffle.ilb`,
`math-library.ilb`, `utils.ilb`]. TMC's IMP assembler writes the
resolved body unchanged [ARC61 tape 2, cm-optional
`imps/f6102/impass.lisp`; research survey §28, finding 6].

The host library keeps a map of at most 4,000 loaded IMPs and holes and
uses the first 63 characters of a name. It verifies loads by reading
them back, up to three tries, if asked, and refuses IMPs compiled for
the wrong machine type or an older microcode. In an automatic mode it
opens libraries and loads the IMPs a load needs, and in a dynamic mode
it also moves or removes IMPs to make room [ARC611 `include/impctl.h`].
*Inference,* from the file format and from the library's error codes
for unresolved references and for a macroinstruction missing from the
control store (same source): the library resolves the symbolic names
against the loaded microcode when it downloads an IMP. The skew is
already in the file. The address a name resolves to can differ between
builds and between layouts. Between the two surviving builds of version
6104 every CMIS routine moves, and 572 CMIS-FPU routines differ between
the two layouts of one image; the IMP-* routines of the primary layout
and 74 of the 77 routines cold boot issues keep their addresses
(sections 14.1, 15.5). *Unknown:* how the host library chooses
between the two layouts' entries; its code was not examined. The
release notes say that Paris and the CM Fortran run-time system download
and run IMPs through the same mechanisms, without naming the library
[RN611 p. 30].

The CM-2 libraries of runtime 6104 hold 528 IMPs: 168 in Paris
floating-point arithmetic, 142 in twuffle, 84 in the math library, 71 in
Paris communication, 30 in CMSSL, 22 in the FPU utilities, 8 in shuffle,
2 in utilities and 1 in leader spread [ARC611 `microcode-cm2/*.ilb`].

## 14. CMIS

### 14.1 Purpose

CMIS is a set of macroinstructions for IMPs that drive the CM hardware
directly: the processor chips, SPRINT and the FPU, and the communication
system. Each one is a short, fixed hardware sequence, such as a pipeline
or a data transfer, and programs compose larger algorithms from them
[CMIS p. 7; IMP p. 6]. CMIS sits on top of the IMP mechanism and uses
the IMP registers [CMIS p. 13]. The slicewise CM Fortran compiler's PEAC
assembler translates its code into calls to CMIS microcode [P818 col. 24].

**Reaching a CMIS instruction.** None of the 2,697 routines named CMIS-*
in the 6.1.04 symbol file has a dispatch code. 2,671 are marked callable
inline from an IMP; the other 26 are marked callable with arguments in
registers only, and their names (ending -COMMON, -INTERNAL and the like)
mark them as parts shared by other routines [ARC611
`microcode-cm2/paris-ucode.mis`]. The front end therefore
reaches a CMIS instruction only as a step of an IMP that it loads and
runs (section 13.5) [research survey §28, finding 4]. The step words
depend on the image and on its layout [ARC611
`microcode-cm2/paris-ucode.mis`; ARC61 tape 2, cm-optional
`macrocode/cm2/paris/f6104/paris-ucode.mis`]:

- Between builds. Every CMIS routine present in a layout has its inline
  entry 3 words higher in the 6.1.04 runtime's image than in the tape 2
  build of the same version (section 15.5). The routines named IMP-* keep their
  entries, except two that exist only in the alternate layout.
- Between layouts. 572 CMIS routines have different inline entries in
  the two layouts of one image, all of them named CMIS-FPU-*.

An IMP's step words are therefore valid for one image and one layout.

**Compiled CM Fortran.** The first time a compiled block runs, a
function of the slicewise CM Fortran run-time library loads the CMIS
microcode that the PEAC assembler produced for the block into
"sequencer memory" and runs it; when that memory runs out, the code of
older blocks may be dropped and overwritten, least recently used first
[P818 col. 24]. *Inference:* the loaded code is an IMP of CMIS steps
held in scratch RAM. The patent does not say which memory it means, but
the front end reaches a CMIS instruction only as a step of an IMP
(above), and the release notes say that the CM Fortran run-time system
downloads and runs IMPs through the same mechanisms as Paris, in the
entry for a verifier test of the scratch RAM, which they call IMP memory
[RN611 p. 30].

A CMIS instruction is unconditional unless its description says
otherwise. Conditional execution is handled outside the instructions
that do the work, by instructions that set up the hardware's own
mechanisms: floating-point operations, for example, obey the SPRINT
configuration RUG, which CMIS-FPU-ALWAYS and CMIS-FPU-CONDITIONAL set
[CMIS p. 13]. SPRINT also counts a conditionalization register among its
devices [CMIS p. 8].

CMIS names use a meta-syntax: `{a,b}` means exactly one of the choices,
`[a,b]` means one or none, and ranges are written `{1-4}`. For example
`CMIS-FRTA-%P{1-4}[-DYN]` stands for eight instructions [CMIS p. 7].

*Note:* none of the TMC manuals read expands the abbreviation. The
expansion this manual uses, Connection Machine Instruction Set, is given
by a TMC patent [P818 col. 24] and by a 1990 paper by a CMIS user at Los
Alamos [BRICKNER90 p. 2].

### 14.2 Processor-chip operations

These take memory addresses from pointer registers %P1-%P3 and take the
nanoinstruction images (truth tables, flag selections, parity and so on) as
inline arguments built by IMPASS constructors [CMIS pp. 13-19]:

| Instruction family | Sequence | Notes |
|---|---|---|
| CMIS-{LOAD,STORE}-FLAGS-{COND,ALWAYS}-names | flag memory to or from flag latches | addresses from the flag base registers [CMIS p. 13] |
| CMIS-LA, CMIS-LB, CMIS-STORE | one LOADA, LOADB or STORE | [CMIS p. 14] |
| CMIS-LAS[-INC,-DEC,-UP-%Cn,-DOWN-%Cn] | LOADA, STORE | one-operand read-modify-write, counted loops on a counter register [CMIS p. 15] |
| CMIS-LBS[...] | LOADB, STORE | [CMIS pp. 15-16] |
| CMIS-LLS[...] | LOADB, LOADA, STORE | two-operand operations such as add with carry [CMIS p. 16] |
| CMIS-LLS3[...] | LOADB, LOADA, STORE to a third address | not truly conditional [CMIS p. 17] |
| CMIS-LLLS[...] | LOADB, LOADA, RUG-W-A, STORE | conditional three-address operations [CMIS p. 18] |
| CMIS-LILS-%An[...] | LOADA, LOADI (the constant), LOADB, STORE | operations with a constant operand; the LOADA supplies only the carry table and read flag (section 4.4) [CMIS p. 19; BETA p. 12] |

Counted forms either take the count as an argument or from %C1-%C4; the
UP/DOWN forms advance the pointers each iteration [CMIS pp. 15-19].

### 14.3 Fieldwise and slicewise data access

- Write a constant from an %A register into a field, conditionally or not;
  select a single processor (by number in %P4) by setting only its context
  flag; read a field from one processor into an %A register, signed or
  unsigned (destroying transposer A as a side effect) [CMIS p. 20]. The
  manual's example of a conditional write is headed as loading processor
  65, while its code and comment load processor 64 [CMIS p. 20], a slip
  in the source.
- Read, send to the front end, or write one 32-bit slice of a given SPRINT
  section; move vectors of slices with strides [CMIS p. 21]. From CMIS 1.1
  on, section numbers count from the first section of the attached
  sequencers rather than the whole machine [CMIS p. 21].

The slice write CMIS-WRITE-CHIP-SLICE-%P3-%A3 puts the 32-bit value in
%A3 into the slice at address %P3 of the section numbered by %P4, and
only there; a section is the 32 processors 32s to 32s + 31 [CMIS p. 21].
In the 1991 microcode it works through the processor chips, not SPRINT.
It names the section's even chip in the chip-select register, twice the
section number plus the physical chip offset kept at scratch-RAM
location 941 (section 16.4, step 7). It then issues a LOADI carrying the
value's low 16 bits and a STORE at the address, and repeats both on the
odd chip, the next chip number, with the high 16 bits [ARC61 tape 2,
cm-optional `cmis/uc/f6101/mi-read-write.lisp`; ARC611
`microcode-cm2/paris-ucode.cs`, decoded; research survey §28, finding
7]. A shipped IMP library holds an IMP that runs it [ARC611
`microcode-cm2/fpu-utility-imps.ilb`]. *Inference:* bit j of the value
lands in processor 32s + j. The CMIS manual does not say so; the
inference rests on LOADI loading the A latch from the instruction pins
(section 4.3) and on the processor-to-bit mapping of the
single-processor routines (companion section 3.11). That the other
chips' memory is left unchanged depends on what LOADI puts in the C
latch (section 4.3; section 22, question 19).

### 14.4 FPU and SPRINT instructions

Names spell out the pipeline they run [CMIS p. 23]: "MRTA-%P2" is "memory
reads transposer A at the address in %P2", "FWTC" is "float bus writes
transposer C", "DYN" means issue dynamic FPU instructions from inline
arguments, and "STATUS-L3" means capture FPU status three cycles after each
dynamic instruction. The groups are [CMIS pp. 4, 23-37]:

- configuration register read and write; static and dynamic FPU instruction
  issue, from inline arguments or %A registers; loading the WTL3132 mode
  register;
- transposer pointer reset, read and write; status pointer read and write;
  conditional and unconditional modes; loading the conditionalization
  register from memory;
- combined pipelines: in one instruction, move N slices between memory and
  transposer i (with unit or register stride), move N words from another
  transposer j to the FPU, issue N dynamic instructions, and collect status;
- double-precision variants that interleave two transposers onto the float
  bus; WTL3164 divide and square root with a delay counter;
- slicewise (bypass-register) variants, including loading constants into
  the bypass register;
- reading the status transposer.

**Striding versus incrementing** [CMIS p. 23]: an incrementing instruction
advances its pointer by one per element and restores it at the end; a
striding instruction advances it by the increment register and leaves it
past the last element.

### 14.5 Indirect addressing and cube wires

- SPRINT indirect addressing: clear part of a transposer, load the base,
  scratch and bound registers from the bypass register, and transfer
  between memory and transposers or the bypass register using a transposer
  or memory vector of offsets; gather and scatter slices [CMIS pp. 38-39].
- Cube wires: random access to a transposer through a table of pointers,
  cube swaps from transposer to transposer across 24 wires, and
  memory-to-memory fieldwise cube swaps [CMIS pp. 40-42].

### 14.6 Examples in the manual

The CMIS manual ends with complete IMPs [CMIS pp. 42-58]:

- a floating add for the WTL3164;
- the WTL3164 versions of the Paris CM:F-ADD-2-1L and CM:F-DIVIDE-2-1L
  IMPs, the only examples headed as Paris code;
- the modulo-pi argument reduction that prepares arguments for Paris's
  sine, in single precision on the WTL3132 and double precision on the
  WTL3164 [CMIS pp. 47-57];
- a WTL3132 division by seed lookup and Newton iterations
  [CMIS pp. 57-58].

They are the best available reference for how real microcode-level
programs drive SPRINT and the FPU.

## 15. Microcode images and tools

### 15.1 The surviving microcode

The CMOST 6.1.1 patch tape, as extracted on Bitsavers, contains a microcode
directory for each machine type, `microcode-cm2` and `microcode-cm200`, for
runtime version 6104 [ARC611]:

| File | Size (CM-2) | Contents |
|---|---:|---|
| `paris-ucode.cs` | 1,788,796 bytes | the control-store image loaded at cold boot |
| `paris-ucode.mis` | 473,522 bytes | symbol table of microcode routines |
| `paris-64-ucode.s` | 442,495 bytes | constants holding the WTL3164-layout IMP inline entries of the routines callable inline from an IMP, linked into the CM Fortran run time (section 12.1) |
| `trap-table.traps` | 4,052 bytes | microcode trap table |
| `*.ilb` | various | IMP libraries (section 13.6) |
| `cmss-imp-library-list` | 308 bytes | libraries opened by Paris initialization |

The CMOST 6.1.2 tape carries the same runtime version; its `.cs` file has
the same size and its `.mis` differs by 7 bytes [ARC612].

`coldboot-paris` finds the microcode through the `CM2-UCODE-DIR` and
`CM200-UCODE-DIR` entries of the CM base configuration file, loads
`paris-ucode.cs`, falls back to CM-2 microcode with a warning when a CM-200
sequencer has no CM-200 entry, and honors an environment variable that
forces CM-2 microcode [ARC611 `etc.sun4/coldboot-paris`, strings]. The
CM configuration file's CM-200 flag picks the first image, and cold
boot's probe for the CM-200 sequencer the final one (section 16.6)
[ARC611 `etc.sun4/coldboot-paris`, static analysis of
`__CMI_cold_boot_hardware`; research survey §35].

### 15.2 The control-store image

`paris-ucode.cs` has three parts, all little-endian [ARC611; research
survey §6]:

1. a 32-bit count (65,536) followed by a 65,536-entry table of 32-bit
   values;
2. a second count (65,536) and table;
3. a count (632,248) followed by that many 16-bit halfwords.

The halfword stream is a pool of **79,031 microwords of 128 bits** (eight
halfwords each). Grouped that way, every one of the 79,031 words has odd
parity across its 128 bits, as the microword's odd-parity field requires
[research survey §6; rev-4-uwdefs]. No other grouping comes close.

Each table maps the 65,536 control-store addresses to indices into that
pool; `0xFFFFFFFF` marks an unused address. Together the two tables
describe **two control-store layouts that share most of their code**
[research survey §6]:

| | Primary layout (first table) | Alternate layout (second table) |
|---|---|---|
| addresses in use | 60,812 | 63,342 |
| pool words used | 0-60,811 | 45,123 shared, plus 60,812-79,030 |

The layouts agree everywhere except two address ranges: the dispatch
table, 50-1,299 (section 8.5), whose entries point at each layout's own
routine addresses, and a range in the upper part of the store. The
symbol file places no routine in the dispatch table, and every routine
it places in the upper range is floating-point or transposer code
(`MEM->TA`, `CMIS-FPU-...`, `OCMI::WTL3132-...`) [ARC611
`microcode-cm2/paris-ucode.mis`]. The loader uses the alternate layout on
machines with WTL3164 FPUs and the primary layout otherwise (section 10.3);
its own names for the three parts are the primary and alternate
"instruction from location" maps and the "compiled instruction bits"
[ARC611 `etc.sun4/coldboot-paris`, symbol table]. The pool is stored as
little-endian 32-bit words, four per microword, and the loader sends them
to the control store in file order. The assembler wrote the file this way:
one pool of compiled microwords with a primary and an alternate address
map, written without transformation [ARC61 tape 2, cm-optional
`uc-assembler/beta/minimal/f6101/cs.lisp`, `write-microcode.lisp`]. Both
layouts therefore share one microword format (section 8.3).

Routines that need a WTL3164 exist only in the alternate layout, routines
written for the WTL3132 only in the primary one, and routines common to
both mostly sit at the same addresses [research survey §13].
*Inference:* the upper range holds the floating-point and transposer
routines that the two builds place differently.

### 15.3 The symbol file

`paris-ucode.mis` has 5,751 entries, each a parenthesized name followed by
ten numbers [ARC611]. Examples:

- the initial code location is the first address after the dispatch
  table (companion
  [section 4.5](cm2-manual-microcode.md#45-the-dispatch-table)); trap
  vectors occupy 65,520-65,535;
- low-level utility routines (reset the 2901 registers, zero scratch RAM,
  set bounds, set trap enable, set page mode, dump registers) have small
  dispatch numbers and sit just after the initial code location;
- IMP control macroinstructions such as IMP-EXIT have no dispatch number and
  sit far above them.

The assembler's writer defines the ten numbers [ARC61 tape 2, cm-optional
`uc-assembler/beta/minimal/f6101/write-microcode.lisp`]:

| Number | Meaning |
|---|---|
| 1 | the macroinstruction's properties word, 0 if none |
| 2 | the dispatch code (section 12.1), 0 for a routine without a front-end entry |
| 3 | the address of the routine's IMP inline entry, 0 if none |
| 4 | the address of the entry after the input-FIFO pops (section 12.2), 0 if none |
| 5, 6 | the routine's first and last address |
| 7-10 | numbers 3-6 again, for the alternate layout |

Numbers 3-6 are for the control store built for the WTL3132 and numbers
7-10 for the one built for the WTL3164: the primary layout is the WTL3132
build and the alternate the WTL3164 build, the one the loader downloads
for WTL3164 FPUs (section 15.2). All four addresses of a set are 0 when
the routine is absent from that layout. The dispatch-table entry of every
coded routine jumps to its first address in each layout [research survey
§13]. The properties word's bits [ARC61 tape 2, cm-optional
`uc-assembler/beta/minimal/f6101/minimum-assembler.lisp`,
`imps/f6102/impass.lisp`]: 4:0 a multiplier for counted arguments, 9:5
the counter offset of argument 1, 14:10 the number of inline arguments,
15 argument 1 is a counter, 16 callable with arguments in registers, 17
callable inline from an IMP (the inline count is used only with this
bit), 18 skip the end-of-call step, 19 a "prepipe" flag. 668 of the
1,069 coded routines carry 0x2000, an inline count of 8 without bit 17.
Assembling the same sources with the macro layer in TMC's 1991 Lisp
images gives 663 of them 0x10000 (bit 16) instead, with identical
microwords; the other five are the WTL3164 routines, whose source does
not survive (research survey §18.2). *Inference:* 0x2000 is the default
of the older macro layer the files were first compiled with, not a
deliberate setting.

The trap table `trap-table.traps` has one line per error site, in the format
its header gives: the routine that contains the site, the control-store
address of the microword that raises the error in the primary layout, the
same address in the alternate layout, and a table index. The indexes run
from 0 to 98, one per line, and each selects that site's message in a
generated C error-message interpreter. The generator then writes one
last line by itself, for the site of the routine ERROR-IF-LOCATION, with
index -1. That site also has a numbered line of its own: the 6104 table
gives ERROR-IF-LOCATION index 13 on line 21 and the -1 entry on line 107,
at the same address, so the last line is a second entry for a site that
has a numbered message (research survey §68, finding 3). A routine with
several error sites has several lines [ARC611
`microcode-cm2/trap-table.traps`; ARC61 tape 2, cm-optional
`uc-assembler/beta/minimal/f6101/gen-c-error-interpreter.lisp`]. The
alternate column holds the WTL3164 addresses of the same sites, not a second
set of vectors. In the 6104 table every site but one has the same address in
both layouts; the exception exists only in the alternate layout and has -1
as its primary address, the generator's value for an address it did not
find. Those microwords force a trap, and the host's error
handler finds the error by looking up the saved micro-address (section 8.5)
[ARC61 tape 2, cm-optional `hardware/error/f6101/software-error.lisp`].

### 15.4 The tool chain

The microcode was written in Lisp-based assembly languages, and the tools
survive as compiled Lucid Common Lisp 4.0.1 files for SPARC, built in 1991
[ARC611 `cm-optional/`]:

| Directory | Contents |
|---|---|
| `uc-assembler/beta/f6101` | the microcode assembler: microword field definitions with documentation (`rev-4-uwdefs-ram`), cycle-length computation, entry-point generation, `defucode`, macro expansion |
| `mop/beta/f5300` | nanoinstruction definitions for the Beta chip, SPRINT and the two Weitek FPUs, and higher-level "mop" macros |
| `min-mic/f6102` | the DEF-MIN-MIC microcode macro language: allocation, loop and flag macros, scratch-RAM handling |

These files contain the microword format. The field documentation strings
are readable with `strings`; the field positions and encodings are the
arguments of load-time calls in the compiled code, from which section 8.3's
layout was read [research survey §13]. The CMSS 6.1 base tape 2 carries a
`cm-optional` tree with Lisp source for the microcode and for the minimal
assembler (`uc-assembler/beta/minimal`: the loader, linker and release
writer), together with a second build of the 6104 image. The full
assembler, `min-mic` and `mop` are not among that tree's readable files,
in source or compiled form. The assembler
and its macros are on tape 2 in compiled form all the same, loaded in the
`lisp-paris` and `starlisp` Lisp images of its first file [research survey
§17.1, §18.1], and the 6.1.1 patch tape supplies all three as compiled
files [ARC61 tape 2, cm-optional; ARC611 `extracted/cm-optional`; research
survey §13].

### 15.5 Versions

Microcode versions are numbered like the runtime: a CMOST 6.1 system
reports "microcode version 6104" when a program attaches [UG61 p. 37].
The driver refuses to map the FEBI registers for microcode older than
6100 and keeps, per interface, the microcode version, the address of the
IF-TO-OF-SINGLE routine and a range of micro-addresses within which a
context switch is allowed [ARC611 `sys/cm.c`, `sys/cmioctl.h`]. A
program run under timesharing must be compiled with the same microcode
the timesharing system uses [UG61 p. 38]; `cmattach` and `cmcoldboot`
accept an option selecting the microcode version [UG61 p. 72].

The 6.1.04 image of the CMOST runtime and the build of the same version on
CMSS 6.1 tape 2 agree on the routines cold boot issues (section 16.4):
each has the same dispatch code and properties in both, and the same
microwords apart from one relocation. Three of them,
TEST-MICRO-FOR-STATIC-MSH-ECO, FIND-UC-CHIP-OFFSET-INTERNAL and
IO-WRITE-REGISTER-INTERNAL, start three addresses later in the runtime's
image, and the second's three branch words point three addresses later
with it [ARC611 `microcode-cm2/paris-ucode.mis`,
`microcode-cm2/paris-ucode.cs`; ARC61 tape 2, cm-optional
`macrocode/cm2/paris/f6104/paris-ucode.mis`, `paris-ucode.cs`; research
survey §22, finding 11]. A cold boot written for either image therefore
sends the same words to both.

Microcode is not only loaded at cold boot. IMPs are downloaded into scratch
RAM on demand [IMP p. 6], and CM Fortran's slicewise runtime loads the CMIS
microcode generated for each compiled routine into sequencer memory at run
time, evicting old code in LRU order when space runs out [P818].

---

# Part IV. System software

## 16. The front-end operating environment

### 16.1 CMOST

The CM operating system, CMOST, is a set of components running on UNIX
computers: the front ends, the file-server computers in I/O devices and the
I/O interface computers. In the 1988 account the only change to each
local UNIX is a device driver for the CM hardware on that computer
[OS88 pp. 1, 4]. Policy decisions (allocation, scheduling) are made on
the front ends; some mechanisms are implemented by the sequencer
[OS88 p. 5].

The 6.1 software changes the kernel beyond the driver. For SunOS 4.1.1
and 4.1.2 its driver tree holds a `conf.c` whose device switch adds the
driver's entry points, and a replacement for the kernel's compiled
`kern_exit.o`, and its Sun installation script saves the kernel's own
copies and puts these in their place [ARC611 `sys/sun4-4.1.1/`,
`sys/sun4-4.1.2/`, `install/install-sun4-driver`]. The installation
guide of November 1991 describes the same change by hand: it has the
installer add the driver's entries to `conf.c` and copy a replacement
`kern_exit.o` into the kernel, on a VAX as well as on a Sun [ARC61
tape 1, `installation-guide.txt`].

The driver needs to hear when a process exits. Its exit routine releases
the Nexus lock if the process holds it, and disconnects and deletes the
process's CM state; its comment says that running in the exiting
process's context lets it take the process's resource usage for
accounting. The driver installs the routine as a hook when any CM device,
the generic device `cm` included (section 16.2), is opened while CM
accounting is on [ARC611 `sys/cm.c`, `cm_acct`, `cmopen_helper`]. The
hook is called by `cm_acct.c`'s `ACCT`, a wrapper for the kernel's
process-accounting routine `acct`, whose comment says the wrapper keeps
the driver loadable on Suns [ARC611 `sys/cm_acct.c`].
The symbols of both replacement `kern_exit.o` files name `ACCT`, and not
`acct` [ARC611 `sys/sun4-4.1.1/kern_exit.o`, `sys/sun4-4.1.2/kern_exit.o`,
symbol tables]. *Inference:* the replacement `kern_exit.o` calls the
wrapper at every exit.

CMOST 6.1.1 requires SunOS 4.1.1 or 4.1.2, or VAX ULTRIX 4.2, on the front
end [RN611 p. 3]. Its contents include new CM-2/CM-200 microcode, the
Paris libraries, the slicewise run-time system,
system commands (`cmsa`, `cm-acctd`, `cmacl`, `pracct`, `cmrenice`,
`cmverify`, `cmts-admin`, `coldboot-paris`, `cmcountdown`, `cmts-shutdown`),
user commands (`cmpowerup`, `cmlist`, `cmattach`, `cm-logger`,
`cm-update-config`), NQS, header files including `cmrt.h`, the CM device
driver, the CM file system and auxiliary libraries [RN611 pp. 19-20].

### 16.2 The device driver

The SunOS driver `cm.c` implements open, close, read, write, ioctl, select,
mmap, a segment driver for the mapped registers, probe, attach, reset and an
interrupt handler [ARC611 `sys/cm.c`]. The FEBI interrupts at level 3
[ARC611 `sys/cmreg.h`].

**Device files.** The installation script makes one generic device `cm` for
normal applications (minor 0, also named `cm00`), and for each interface,
units 0 to 3, a direct device `cmiN` (minor 128 + N) and a diagnostic device
`cmxN` (minor 64 + N), all on one major number, 68 by default [ARC611
`sys/MAKEDEV.cm`]. A user other than the superuser may open a diagnostic
device only while no process is using that interface, so that a diagnostic
disturbs neither a user nor the driver's own periodic access to the
sequencer [ARC611 `sys/cm.c`].

**Indirect devices.** A process does not open the hardware directly. It
opens an **indirect** CM device, which at first has no hardware attached but
accepts driver ioctls, then asks the driver to connect it to a real FEBI,
blocking or not, from a list of acceptable interfaces [OS88 p. 6]. The driver
tracks each indirect device with a state word (open, waiting, connected,
exclusive, disconnected, hard error, attaching, booting, blocked, shared,
bequeathed, direct, reading, writing, CM error), the interface it is
connected to, its owner, the time of its last significant event and the
command name; it supports up to 128 sessions [ARC611 `sys/cmioctl.h`].

**ioctls** (group `'c'`) [ARC611 `sys/cmioctl.h`]:

| Purpose | ioctls |
|---|---|
| connection | connect to an interface or a set of interfaces, wait for an interface, disconnect, bequeath exclusive rights |
| mapping | get the register block address |
| control | reset, hard reset, set online/offline, set exclusive/non-exclusive, write the CSR, set a soft interrupt, set the interrupt process |
| status | read Nexus status, get/set Nexus status word, get the host, get the microcode/timesharing information, get microcontroller status register 0, get the configuration, get user and process tables, get/set the sharing mode (free, exclusive, shared) |
| daemon | CM operation request, daemon request and reply (the user-level daemon services requests through the driver) |
| timesharing | suspend, resume, disconnect |
| diagnostics | set and clear diagnostic mode |

**Mapping rules** [ARC611 `sys/cm.c`]:

- Access counts as exclusive through the diagnostic or the direct device,
  or for a process connected to the interface in the non-shared mode.
- A mapping requested with MAP_SHARED, the older interface, is refused
  (EPERM) without exclusive access. With it, the driver's mmap entry maps
  the pages, provided there is an interface (the diagnostic device's, or
  the one the process is connected to) and the offsets lie inside the
  64 KB register block. The two rules for MAP_PRIVATE below, the
  microcode version and the writable offsets, do not apply to it.
- A mapping requested with MAP_PRIVATE requires a process connected to
  an interface running microcode 6100 or later, and must not extend past
  the register block.
- With exclusive access a MAP_PRIVATE mapping may be writable anywhere.
  Without it, a writable mapping is refused if it starts below the FIFO
  register at offset 0x4000; one that starts from there up to 0xFFFF,
  which covers the FIFO page, a reserved area and the EEPROM, may be
  writable [ARC611 `sys/cm.c`, `sys/cmreg.h`].
- To suspend a process, the driver unloads its mapping; the segment
  driver's fault handler then blocks the process on its next access
  until it is resumed. If a CM error is pending for a timeshared process,
  the handler maps substitute pages instead: at offset 0 of the register
  block a page whose CSR and HBUS status register show only their
  CM-exception bits, and at every other offset a blank page. A mapping
  that starts at 0x4000 therefore sees only blank pages.

**Error containment.** On an interface error such as a parity error or bus
timeout, the driver can change the process's page table entries to prevent
further register access, and it can detach an indirect device from the
hardware to force a process off the CM [OS88 p. 6].

**A machine that does not answer.** When the kernel attaches each FEBI at
boot, and whenever the interface is reset later, the SunOS driver
disables and resets the board, sets up its CSR and reads Nexus register
0, the read that gives the front end its host port (section 3.3). Before
the read it writes the CSR with a one in every latched condition except
HBUS dirty, which by the inference of section 10.2 clears them; if an
access error, timeout or parity error is latched after the read, the
read has failed. The driver then prints a warning that the CM may be
powered off or disconnected and records the interface as having no host
port. Its periodic timer skips such an interface, and so does its search
for a free interface to give a waiting process. The reset's comment says
the host port is updated only there, but the code sets it again after
every successful Nexus status read, and other paths make that read: the
Nexus-register request, the routines that read, claim and free
sequencers, and the accesses to R1-R3. If the reset's read succeeds with
R0's channel error set, the driver resets this host's HBUS parity error
in Nexus register 3 [ARC611 `sys/cm.c`, `cmattach`, `cmreset`,
`cm_read_nexstat`, `reset_nexus`, `IdleTimer`, `CheckForResource`].
Run under QEMU with a FEBI stand-in whose CSR read back the ones
written to it, so that the error bits appeared set after every read, the
driver printed the warning for every unit at boot [research survey
§11].

**Unit numbers.** TMC's list of restrictions outstanding in CMSS 6.1.2
reports that UNIX crashes when any FEBI position is left empty. The
bug's title names the case of a system with no FEBI 0, and the
workaround is a jumper change that gives the system a FEBI 0 [BUG612
TMCaa01658]. *Unknown:* what a FEBI position denotes (a jumpered unit,
a kernel `device cm` entry or a slot of the configuration's host list),
and why UNIX crashes; the driver's code was not read for the cause
[research survey §37]. *Inference:* whichever of the three it denotes,
those numbers must run from 0 without a gap.

The unit of a device node is the low six bits of its minor number. The
driver's diagnostic open and its mapping entry refuse a unit only when
it exceeds the number of units the kernel was configured with, not when
it equals it. The open then indexes the per-unit state with the unit
and sets a flag there; the mapping entry, for an exclusive user,
indexes the table of configured boards [ARC611 `sys/cm.c`, `CM_UNIT`,
`cmopen_helper`, `cmmmap`; ARC612 `sys/cm.c` the same; research survey
§37]. *Inference:* a diagnostic node whose unit equals that number
reaches one entry past those tables.

### 16.3 Attaching

The user's guide names two basic methods of access, direct and batch,
batch access going through queues with `qsub` [UG61 p. 35]. With direct
access a program reaches the CM in one of three ways [UG61 p. 36],
which pp. 37-39 describe in turn:

- running a CM program directly, which attaches to any available resource,
  cold boots it, runs and detaches;
- `cmattach program`, which does the same with options choosing the CM,
  sequencer, interface and partition size;
- `cmattach` with no program, which attaches, cold boots, and starts a
  subshell from which programs and CM commands run; exiting the subshell
  detaches.

The attach output reports the CM's name and type (CM-2 or CM-200) and the
interface used, the cold boot, the number of processors and the sequencer,
the microcode version (for example 6104) and whether Paris safety checking is
on [UG61 p. 37]. Options include a partition size (for example `-p16k`
[RN611 p. 11]), a VP-set geometry (`-g`) [UG61 p. 72] and the microcode
version (`-u` and a four-digit number, not allowed when the sequencer runs
timesharing) [UG61 pp. 44, 234]. *Note:* the guide prints the option once
as `-U` [UG61 p. 72]; its section on the option and the manual pages give
`-u` [UG61 pp. 44, 46, 234, 236]. Programs can also attach themselves
through Paris calls such as `CM_attach` and `CM_attach_to`
[UG61 pp. 88-89].

**Choosing the sequencers.** With no option naming them, `cmattach`
attaches the highest-numbered free sequencer on the lowest-numbered free
interface [UG61 pp. 41, 233]. The 6.1.04 code then asks for 512 to
65,536 processors and, the minimum being at most 512, tries single
sequencers only, sequencer 3 first, so on a machine of four 16K
sequencers a plain `cmattach` attaches sequencer 3 alone, 16,384
processors. `-p` takes a decimal number, optionally followed by k or K
(times 1,024) or m or M (times 1,048,576); the guide lists 4,096 to
65,536 and forbids combining it with `-S` [UG61 p. 233]. For those
values the code asks for at least the number, rounded down to a power of
two, and at most 65,536, and tries aligned sets of one, two and four
sequencers, the highest-numbered first: `-p64k`, `-p64K` and `-p65536`
attach the whole 64K machine, and `-p16k` one sequencer. `-S` names the
set: 0, 1, 2, 3, 0-1, 2-3 or 0-3 [UG61 pp. 41-42]. The sequencer count
comes from the configuration's `:sizes` entries alone (section 16.6).
The banner reports the probed processor count, the model, the sequencer
set and the microcode version; for the whole 64K machine its format
gives "Attached to 65536 CM2 processors on sequencers 0-3, microcode
version 6104" [ARC611 `bin.sun4/cmattach`, static analysis; research
survey §52, findings 7-9].
The cold-boot program learns the set from R0, taking the sequencers
whose write ports name its host; when they differ from the attachment's
record it warns and uses the Nexus's set [ARC611
`etc.sun4/coldboot-paris`, static analysis; research survey §52,
finding 13].

In the design OS88 describes in 1988, `cmattach` asks the driver for a
FEBI, then a daemon running a Lisp subprocess sets up the Nexus and
initializes the sequencers; if the requested sequencers are busy it can
retry. The device name is passed to the program in the environment
variable `CMDEVICE`; the program opens it, checks by ioctl that it is
still connected, and maps the FEBI registers [OS88 p. 6]. In the 6.1.04
software the initialization is a compiled program: `cmattach` finds the
cold-boot program in the base system configuration (section 16.6) and
runs it, `coldboot-paris`, as a child process [ARC611
`bin.sun4/cmattach`, strings]. Section 16.4 describes what that program
does.

**The configured memory size at attach.** The CM configuration file
gives each machine's memory per processor (section 16.6). The 6.1.04
attach code, the same in `cmattach`, `coldboot-paris` and the
timesharing daemon `ts-daemon`, uses it in two ways.

- *Selection.* A program attaching with `CM_attach_to` may ask for at
  least, or exactly, 64K, 256K, 1M or 4M bits per processor [UG61
  pp. 91-92; ARC611 `include/attach-fort.h`]. The attach compares the
  request with the configured size, not with a measured one, and passes
  over a machine outside the range. A request that names no size
  accepts 65,536 to 4,194,304 bits [ARC611 `bin.sun4/cmattach`,
  `etc.sun4/coldboot-paris`, `etc.sun4/ts-daemon`, static analysis of
  `_translate_bits_to_want` and `_attach_if_cm_has_desired_features`;
  research survey §29].
- *The record of the attachment.* `cmattach`, the cold-boot program and
  the user's program all open one shared-memory record of the
  attachment. An exclusive attach copies the configured size into it; a
  timeshared attach does not write it [same sources, static analysis of
  `_attach_if_cm_has_desired_features`]. A cold boot that completes
  overwrites the size with the probed one (section 16.4).

What reads the record: the routine of CM:init that sets up the program's
view of the hardware, `_CMI_init_cm_hardware`, takes the physical memory
limit (PML of section 16.4) from it, and the warm boot it then runs uses
that limit for the upper bound of the scratch window (section 5.6),
SPRINT's VP-size register and the memory-size code of SPRINT's
configuration register (section 6.2) [ARC611 `etc.sun4/coldboot-paris`,
static analysis of `_CMI_init_cm_hardware`, `_OCM_warm_boot` and
`__CMI_initialize_sprint_rug`; research survey §29]. `cmattach`'s
banner computes the memory size it reports from the same word [ARC611
`bin.sun4/cmattach`, static analysis of `_print_banner`; research survey
§29].

When a cold boot runs after the attach: `cmattach` cold boots after an
exclusive attach unless given `-n` [UG61 p. 40], and disconnects when
the cold boot fails [ARC611 `bin.sun4/cmattach`, static analysis of
`_main` and `_CM_exec_coldboot_paris`]. CM:init, when it attaches by
itself in exclusive mode, always cold boots, and stops the program when
the cold boot fails [ARC611 `etc.sun4/coldboot-paris`, static analysis
of `_CM_init`; research survey §29].

*Inference,* from this control flow; no run has shown it: after
`cmattach -n` on an exclusive attach, programs run with the configured
size as their memory limit, and the banner reports it. In that case a
configured size other than 64K, 256K or 1M bits reaches the library's
error routine in the warm boot's SPRINT set-up. If the program has set
the library's ignore-errors switch, the routine jumps back to the
program's handler; otherwise, with the library's default abort routine,
which calls `abort()`, the program stops, and with an abort routine
that returns, the set-up goes on with SPRINT's memory code 0 [ARC611
`etc.sun4/coldboot-paris`, static analysis of `_LISP_error`; research
survey §29].

**Restrictions TMC reported for 6.1.2.** TMC's list of restrictions
outstanding in CMSS 6.1.2 names three failures of the cold boot that
involve more than one interface [BUG612 TMCaa01659, TMCaa01724,
TMCaa01725; research survey §37]:

- Concurrent cold boots through several FEBIs of one multiprocessor
  Sun, all cabled to the same CM, can fail or hit an HBUS timeout; the
  workaround serializes them.
- With a Sun 4/600-series front end holding two VBIs (section 3.4),
  `cmattach`'s cold boot fails with various errors; the examples TMC
  quotes report that the attachment to sequencer 0 was lost. The bug's
  title calls it a Nexus locking problem.
- On a CM-2 with two interfaces and two or more sequencers, the cold
  boot fails, reporting that the attachment to sequencer 0 was lost,
  with a Nexus error for an HBUS timeout on the Nexus status and
  control registers.

No workaround is given for the last two, and no cause for the first or
the last. The attach line in the sessions TMC quotes names the machine,
its model and the interface, which agrees with the user's guide's
account of the attach output at the start of this section.

### 16.4 Booting

- **Power-up** initializes the hardware; `cmpowerup` sets the CM clock speed
  from the `:clock-speed` parameter of the CM configuration file
  (section 16.6) [RN611 p. 12; TS87 p. 23].
- **Cold boot** loads microcode into the sequencer's control store,
  initializes system tables, clears processor memory and initializes
  per-processor memory-resident globals [UG61 p. 71; TS87 p. 30]. It happens
  automatically on the first attach, and on demand with `cmcoldboot`, which
  accepts a VP geometry and a microcode version [UG61 pp. 71-72]. The
  program doing it is `coldboot-paris` [ARC611].
- **Warm boot** resets only the sequencer, leaving CM memory intact, so a
  crashed program's memory can still be examined [TS87 p. 30]. A warm boot is
  performed every time a program runs: it does everything a cold boot does
  except clearing memory and reloading microcode [UG61 p. 71]. In C and
  Fortran programs Paris's initialization call, CM:init, performs it
  [PARIS60 p. 286]. The Paris manual lists the effects of the Lisp
  interface's warm boot: it clears the error indicators and the two FIFOs
  of the bus interface, checks user memory for errors without changing it,
  reinitializes certain system areas of CM memory, leaves the random-number
  generator and the lights' display mode alone, and "possibly" loads fresh
  microcode [PARIS60 p. 669]. *Note:* the user's guide says a warm boot
  does not reload microcode. *Unknown:* which macroinstructions a warm boot
  issues, and in what order; no record reads the code that performs it
  (section 22, question 26).

The CM configuration file, `configuration.lisp`, describes the
machines, and the CM base system configuration, `cm-base-system-config`,
names the cold-boot program, the microcode directories for CM-2 and
CM-200 sequencers and the CM configuration file; section 16.6 gives both
formats and what cold boot takes from each.

The CM configuration file gives each machine's memory per
processor in K bits, `:cm-memory-size-k` [ARC61 tape 1, cm-required
`configuration/sample-configuration.lisp`]. `cm-update-config` stores it
multiplied by 1,024, in bits. It refuses a value that is not positive,
with an error that calls the value invalid or missing, and no other
value, so a size other than 64K, 256K or 1M bits passes [ARC611
`etc.sun4/cm-update-config`, static analysis; research survey §29].
Cold boot does not set the machine up from it: the memory size it uses
is 1,024K bits until the probe of step 5 and the probed size after it
(section 10.3). It reads the configured size once, at the very end of a
cold boot that completed. After step 8, and only when neither an HBUS
timeout nor a FEBI error remains, it writes the probed size into the
attachment's shared record (section 16.3) and, if the configured size
differs, prints a warning that gives both in K bits per processor;
nothing else follows from a mismatch. A cold boot that fails at any
earlier point returns without the comparison [ARC611
`etc.sun4/coldboot-paris`, static analysis of `__CMI_cold_boot_hardware`;
research survey §29]. *Inference:* the CMSS 6.1 base tape's copy of the
program, which has no symbol table, makes the same comparison; its code
at that point has the same shape and prints the same warning [ARC61,
the runtime file of tape 1 (its third file), `etc.sun4/coldboot-paris-6104`,
static analysis; research survey §11, §29].

`coldboot-paris`'s hardware cold boot runs in this order [ARC611
`etc.sun4/coldboot-paris`, static analysis; research survey §22]:

1. Initialize the FEBI, check the configuration, and find the attached
   sequencers through the Nexus.
2. Read the microcode image, halt the sequencers, download and verify the
   control store (section 10.3).
3. Start the sequencers and set their microcode state: flippers, 2901
   registers, physical registers, scratch-RAM address and contents,
   address bounds, page mode, I/O select, trap enable and the
   global-output source.
4. Clear the matrix boards' bus parity, initialize the processor chips'
   RUG registers, clear CM memory, and run the processor initialization
   code.
5. Size the machine (lowest and highest chip, then memory per processor),
   set the bounds again, clear memory, and load the machine-wide values
   and the virtual-processor registers.
6. Initialize SPRINT, determine the SPRINT revision and the FPU type
   (section 6.3), test for the CM-200 sequencer change, and reload the
   microcode if the results call for another image or layout.
7. Write the scratch-RAM values and constants, set the SPRINT error mode
   and the processor chips' error register, and set up context, the
   bad-wire bits, the router, the processors' self-addresses and the
   fast-I/O bits.
8. Size the scratch RAM, set up the IMP area and stack, write an
   I/O-system register, clear bus parity again, set up SPRINT for the
   router, find each sequencer's chip offset, set the default dispatch
   cycle, check for hot boards and check CM memory.

Steps 3 to 8 drive the machine with macroinstructions (section 12.1),
apart from the host's own accesses to FEBI, sequencer and Nexus
registers.
[Appendix E](#appendix-e-argument-layouts-of-the-cold-boot-macroinstructions)
gives the argument words of every routine they issue. The paragraphs
below give, step by step, what each part does and the values it passes,
and explain the terms of the list above. Research survey §22 describes a
table of every call with its call site [research survey §22, findings
1-2].

**Names used below.** Memory addresses are processor-memory bit
addresses (section 5.1). A **slice write** is WRITE-SLICE-16-ALWAYS: by
its name and its use, it stores a 16-bit value at one address of every
chip, one bit per processor (section 6.2 uses "slice" the same way).

- **OFF**: the lowest physical chip number of the machine, found in
  step 5.
- **LIM**: the number of chips, found in step 5.
- **RD**: the number of cube dimensions above the chip, the bit length
  of LIM − 1 (12 on a 4,096-chip machine).
- **PML**: the memory per processor in bits; 1,048,576 until step 5
  sizes it.
- **VPS**: the virtual-processor size (section 1.5) the host computes in
  step 5, PML − 1,536 rounded down to a multiple of 16.

The program has these processor-memory locations compiled in [ARC611
`etc.sun4/coldboot-paris`, data initializers]:

- **393**, the temporary bit, through which RUG and SPRINT values pass;
- **432**, a 32-bit scratch field;
- **512**, the router buffer;
- **1,024**, a scratch block;
- **1,536** (0x600), the end of the microcode's scratch area, the limit
  of the 1991 definitions [ARC61 tape 2, cm-optional
  `defs/beta/f6101/constant.lisp`].

**Restarts.** Between steps the host resets the sequencers and starts
them from address 0 without a macroinstruction. Each reset rebuilds
sequencer register 2 (section 10.3) from the program's current machine
size and memory size [ARC611 `etc.sun4/coldboot-paris`, static analysis
of `__CMI_initialize_ucc` and `_CMI_setup_ucc_reg_2`; research survey
§22, finding 3]. A restart is one routine whose flag argument selects
the error masks, diagnostic mode and whether to start. It issues the
driver's reset, sets the sequencer up, register 2 included, issues the
driver's reset again and, unless the flags say otherwise, starts the
sequencer from address 0 with the reset pulse of section 10.3. On a
gang the set-up writes the reset pulse to every attached sequencer at
once, which empties their FIFOs, then register 2 to each attached
sequencer by itself, with its own number as the ID, by narrowing the
write ports as section 3.3 describes, and then the error masks to all of
them [ARC611 `etc.sun4/coldboot-paris`, static analysis of
`__CMI_initialize_ucc` and `_CMI_do_for_each_ucc_writing`; research
survey §52, findings 4 and 5]. Flag bit
0, set only at step 7, writes no register: it makes the run-time
library stop ignoring CM errors. The dispatch-cycle rewrite of step 8
stops the sequencer and starts it from address 0 with the same reset
pulse and RUN, but without the driver's resets or the set-up [ARC611
`etc.sun4/coldboot-paris`, static analysis of
`__CMI_initialize_febi_and_ucc`, `__CMI_initialize_febi`,
`__CMI_start_ucc_from_0` and `_CMI_set_default_dispatch_cycle`;
research survey §47, findings 1, 3 and 9]:

| When | FIFO drained first | Sequencer error reports | Afterwards |
|---|---|---|---|
| step 2, before the download | no | masked | stopped, in diagnostic mode |
| start of step 3 | no | masked | running |
| end of step 4 | yes | masked | running |
| step 5, before the memory probe | yes | masked | running |
| step 5, after the memory probe | yes | masked | running; register 2 now holds the probed memory code |
| step 6, before a reload's download | yes | masked | stopped, in diagnostic mode |
| step 6, after a reload's download | no | masked | running |
| step 7, after the chips' error set-up | yes | enabled; the library stops ignoring CM errors | running |
| step 8, the dispatch-cycle rewrite | yes | unchanged | stopped, then started from 0 with the reset pulse alone |

The FIFO is drained with WAIT-UNTIL-IFIFO-EMPTY, whose answer the host
reads and ignores.

**Step 3: the sequencer's state** [ARC611 `etc.sun4/coldboot-paris`,
static analysis].

- Flippers (section 7.3): FLIP0 and FLIP1 written with 0 by
  WRITE-RUG-IMMEDIATE, source address 0.
- 2901 registers: RESET-2901-REGISTERS. It also clears the mask
  through which the dispatch cycle passes each first word's argument,
  and only a start from address 0 loads the mask again (companion
  [section 4.4](cm2-manual-microcode.md#44-the-fixed-low-addresses-and-the-dispatch-cycle)). Until
  the restart at the end of step 4, every routine therefore finds 0 as
  its first argument, whatever the host passes; see "Arguments in steps
  3 and 4" below.
- Physical registers: SET-PHYSICAL-REGISTERS gives the microcode the
  number of cube dimensions and the chip offset, by its argument names.
  Step 3 passes the constants 12 and 0, not the machine's values.
- Scratch RAM: ZERO-UC-SCRATCH-ADDRESS and ZERO-UC-SCRATCH-RAM.
  *Inference,* from the names: the first zeros the scratch-RAM address
  counter (section 8.2), the second the scratch RAM.
- Bounds (section 5.6): memory bounds 0 to 0x600, scratch bounds 0x600
  to 0xFFFFF.
- Modes: page mode normal, I/O select 0, trap enable on (as passed;
  see "Arguments in steps 3 and 4" below), and global output from the
  CM. The other global-output source, which the stub
  calls `:sr`, is not used.

**Step 4: boards, chips and memory** [same source].

- Bus parity: a LOADI with data 0 to register 2 of each board number
  from 0 to 127, chip select 0x1002 plus 32 times the board number,
  whether or not the board is attached (section 5.8).
- RUG set-up (section 4.3; register names from [BETA pp. 15-18]): a
  slice write of 0 at the temporary bit, then 26 WRITE-RUG-IMMEDIATE from
  it:
  - EMPTY-P 0x1FF;
  - REQUEST, MATCH-BOX, CELL-ADDRESS, FLIP0, FLIP1, MESSAGE-P, STATUS,
    PARITY-ERRORS and HEART 0;
  - the twelve per-dimension registers 3-14 and CUBE-CONTROL 0x3FF;
  - ERROR 6, ROUTER-MODE 0x878 and BAD-WIRE-BITS 0xF00.
- Cube control: WRITE-RUG-IMMEDIATE of 0x252 to CUBE-CONTROL, source
  address 0, which sets its send-dimension and receive-dimension fields to
  18 and its select XOR to 0 [field names: BETA p. 16; ARC61 tape 2,
  cm-optional `paris/hardware/common/f6101/rug-code.lisp`]; then
  EXECUTE-RUG with instruction 0x1F5.
- Memory clear: 16 CLEAR-CM-MEMORY of 65,536 words each, since PML is
  still 1,048,576. Each returns its end address, and a wrong one only
  draws a warning. The RUG set-up is then repeated.
- Flags: a zero slice at address 0, then four load-load-stores that
  clear flags 0-3 (section 4.1) in every processor. A load-load-store
  runs the LOADB, LOADA and STORE of the basic ALU cycle (section 4.2)
  with the addresses, truth tables and flags its arguments give. Here A
  and B are address 0; the sum table passes A, so the store writes the
  zero back; the carry table is 0 and its output goes to the flag being
  cleared; and the condition is flag 7, which reads as 0, inverted, so
  every processor takes part [instruction fields: companion
  [section 3.11](cm2-manual-microcode.md#311-array-fields-and-the-nanoinstruction)].
  The routine's route-cycle flag is 0 in every cold-boot use; what it
  selects is *unknown* beyond its name.
- Memory and router: slices of all ones and then of zeros at addresses
  0-11, with RESET-HEART (source 0) between them; a zero slice at the
  router buffer before and after an EXECUTE-ROUTE with instruction
  0xDFFE; then EXECUTE-LOADA (0, 0).

**Arguments in steps 3 and 4.** The lists above give what the host
passes. From RESET-2901-REGISTERS in step 3 to the restart that ends
step 4, the microcode receives 0 as every first argument (step 3, above;
companion
[section 4.4](cm2-manual-microcode.md#44-the-fixed-low-addresses-and-the-dispatch-cycle)).
The host calls these routines in that order with no restart between
them, and asks for the trap enable only here [ARC611
`etc.sun4/coldboot-paris`, static analysis of
`__CMI_cold_boot_hardware`; research survey §45, finding 4]. Most
routines mask some later words with the same register, and those read
as 0 too. In steps 3 and 4 only two such words occur,
SET-PHYSICAL-REGISTERS' chip offset and the load-load-stores' B
address, and the host passes both as 0; every other later word arrives
as passed [research survey §45, findings 3 and 4]. By the argument
layouts of
[Appendix E](#appendix-e-argument-layouts-of-the-cold-boot-macroinstructions),
the first arguments the host passes as something other than 0 are
these, and each reaches its routine as 0 [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp` and
`common-news-router.lisp`, the routines named; research survey §45,
finding 5]:

- SET-PHYSICAL-REGISTERS: a dimension count of 0, not 12. The routine
  also stores the cube-address length as the count plus 4, so 4, not 16.
- SET-UC-TRAP-ENABLE: 0. On 0 the routine disables traps and skips the
  enable [`common-ucode-uc.lisp`, SET-UC-TRAP-ENABLE]. Cold boot issues
  no other SET-UC-TRAP-ENABLE. What a reset does to the trap enable is
  *unknown*, since the trap logic's PAL equations are open (section 8.5;
  section 22, question 13); unless the later restarts' resets set it,
  traps stay disabled for the rest of cold boot, until a later
  SET-UC-TRAP-ENABLE or a host trap 4 or 5, whose vector words enable
  traps (companion
  [section 4.7](cm2-manual-microcode.md#47-traps)). The program takes
  host trap 5 only while it analyses a CM error [ARC611
  `etc.sun4/coldboot-paris`, static analysis of `__CMI_find_cm_error`].
- WRITE-RUG-IMMEDIATE, EXECUTE-RUG and the slice writes at the temporary
  bit: address 0, not 393.
- The slice writes at addresses 0-11 and at the router buffer: every one
  lands at address 0. So after the slices of ones, address 0 holds ones
  and addresses 1-11 hold 0.
- CLEAR-CM-MEMORY: a word count of 0, not 65,536. The routine takes a
  count of 0 as 65,536, and its start address, from its second word, is
  not masked. So each call clears 65,536 words from the address passed
  and answers that address plus 65,536, the sum the host checks, and no
  warning is printed.
- EXECUTE-ROUTE: buffer address 0, not 512, so the ROUTE reads address
  0.

RESET-HEART receives 0, the source the host passes. It loads dimension
register k (RUG register 3 + k) from address source + k, for k from 0
to 11, so dimension register 0 takes ones and registers 1-11 take 0,
instead of ones in all twelve [`common-news-router.lisp`,
CMI::RESET-HEART]. *Inference,* from the reading of the heart's
decisions in which a dimension register holds each row's valve and
merge bits active low (section 7.2; research survey §40, findings 1
and 2): every row of columns 1-11 then valves and merges.

The restart at the end of step 4 reloads the mask, since its start runs
the setup sequence again; this rests on the strong inference that a
reset followed by RUN begins at address 0 (section 10.3; section 22,
question 25). Step 5 issues SET-PHYSICAL-REGISTERS again. *Inference:* the
Lisp cold boot of the 1991 software issues RESET-2901-REGISTERS before
its set-up calls in the same way and meets the same state [ARC61 tape 2,
cm-optional `boot/beta/f6101/init.lisp`, `cm-init`; research survey
§45, finding 6].

**Step 5: sizing** [same source].

- Chips: for each board in turn, EXECUTE-WRITE of 0x88 to the temporary
  bit of the board's first chip and EXECUTE-READ of it back. The first
  board that answers 0x88 gives OFF. The boards after it answer until
  the first that does not, which fixes LIM, a whole number of boards.
  The reads go without the direct bit, so on a gang the probe finds the
  chips beyond the lowest member's section only if each read returns
  the value read by the sequencer whose section holds the chip, as it
  does when that sequencer answers, the reading of section 3.3, or
  under another rule that yields that value (*inference*); on a gang of
  four 16K sequencers it then finds OFF 0 and LIM 4,096. If the lowest
  member always answered, the probe would end with LIM 1,024 [research
  survey §52, findings 11 and 12].
- The search ends at board 128 at the latest, whose chip-select value
  4096 sets bit 12 and selects register 0 of matrix board 0, its status
  register (section 5.8). On a full 128-board machine, and on any
  partition whose boards answer up to board 127 [research survey §55,
  finding 9], the last probe is aimed at that register: EXECUTE-WRITE
  loads the chip-select value and issues a LOADI of the data, then a
  STORE, with no test of bit 12, and EXECUTE-READ reads the register
  back [ARC61 tape 2, cm-optional
  `paris/hardware/common/f6101/common-ucode-uc.lisp`, EXECUTE-WRITE;
  research survey §55, finding 3]. LIM does not depend on the answer:
  the loop ends after board 128 whatever it reads, so LIM is 4096 − OFF
  [ARC611 `etc.sun4/coldboot-paris`, static analysis of
  `__CMI_find_high_chip_address`; research survey §55, finding 4].
  *Inference:* the LOADI changes nothing on the board. The inference
  rests on the outcome not mattering, not on evidence that the board
  ignores the write. The 1991 matrix-RUG routines write registers 1
  and 2 with LOADI and only read register 0
  [`common-ucode-interface.lisp`], the configuration EEPROM's write
  needs an NVM enable that cold boot's register 2 does not hold
  (section 10.3), and chip 0, which the write would reach if bit 12
  did not keep it from selecting chips, already holds 0x88 at that
  address from the search's earlier probes [research survey §55,
  findings 5-7]. What the board's decode does with a write to register
  0 is not documented. The inference's weakest point is a partial decode that
  aliases register 2 and clears board 0's bus-parity errors, which
  would change nothing cold boot reads, since step 8 clears them again
  [research survey §55, alternatives]. The probe is not the only LOADI
  addressed to register 0. After `cmverify`'s thermal-warning check,
  the LOADIs of routines that do not load the chip-select register are
  addressed to register 0 of the last board the check read, until a
  routine loads the register again, and the verifier's later tests run
  after them (section 5.8; research survey §56, findings 7 and 8).
  There the outcome may matter. The manual page's sample run uses the
  check on a real machine, and every later group reports 0 errors
  [ARC611 `man/CMOST/man8/cmverify.8`]. *Inference:* if that run took
  the same path, the board received those LOADIs and they changed
  nothing the tests check, which fits the inference above and the
  parity-clear alias alike (research survey §56, finding 9).
- Memory per processor: the probe in the tables below.
- Physical registers: SET-PHYSICAL-REGISTERS with OFF and a dimension
  count of 0. The host computes RD only after this call.
- Bounds and clear: the bounds again, the upper scratch bound now
  PML − 1, and memory cleared in 65,536-word pieces.
- Virtual processors (section 1.5): LOAD-VP-RATIO 1; LOAD-VP-FLAG-REGISTERS
  with the flag bases 256 context, 257 test, 258 carry and 259 overflow
  and both increments VPS; LOAD-FOUR-VP-REGISTERS with VPS four times.
- Physical registers again: SET-PHYSICAL-REGISTERS with RD and OFF.

The memory probe runs while sequencer register 2 holds the 1-Mbit memory
code (section 10.3), for all four of its operations. The program sets its
memory size to 1,024K bits before its first reset, every reset builds
register 2 from that size, and only the probe changes it; the next reset
then installs the probed code [ARC611 `etc.sun4/coldboot-paris`, static
analysis]. The 1991 Lisp cold boot likewise binds the memory limit to 1M
and resets before its probe [ARC61 tape 2, cm-optional
`boot/beta/f6101/init.lisp`].

| Order | Operation | Address | Value |
|---:|---|---|---|
| 1 | slice write | 0xE0000 | 0x400 |
| 2 | slice write | 0x60000 | 0x100 |
| 3 | slice write | 0x20000 | 0x40 |
| 4 | EXECUTE-READ on each board's first chip, answers ORed | 0xE0000 | |

| ORed answer | Memory per processor | Memory code from the next reset |
|---|---|---|
| 0x40 | 65,536 bits | 64K |
| 0x100 | 262,144 bits | 256K |
| 0x500 | 262,144 bits; the Lisp cold boot's comment calls this answer "1M and 4M together" (*inference:* 1M-bit and 4M-bit DRAMs, that is boards of 262,144 and 1,048,576 bits per processor, in one machine; section 5.1) | 256K |
| 0x400 | 1,048,576 bits | 1M |
| anything else | 262,144 bits, with a warning | 256K |

The probe works because of how the memory-size code rearranges MADDR
(section 5.3; *inference,* resting on one part of the board wiring
inferred there: that a memory of 2^m bits decodes MADDR lines 0 to
m - 1). Under the 1M code a memory of 262,144 bits per processor
ignores address bits 19 and 9: the writes at 0xE0000 and 0x60000,
which differ only in bit 19, meet, while the one at 0x20000, which differs from them in bit 18,
stays apart, so the read answers 0x100. A memory of 65,536 bits ignores
bits 19, 18, 9 and 8, so all three writes meet and the read answers 0x40.
Ignoring only the address bits above the installed size could not give
the first answer, since the three addresses agree in bits 0-17. Boards of
both larger sizes in one machine answer 0x400 and 0x100, ORed into the
0x500 row; the 256K code then installed suits both (section 5.3, on the
sequencer change that makes it so). From the next reset each memory
decodes its own addresses one to one under the matching code [research
survey §22, finding 4; §23].

Until that reset, cold boot's compiled-in addresses alias on the smaller
memories. With 65,536 bits per processor, 256 and 512 meet 0, 393 meets
137, 432 meets 176, and 1,024 meets 1,536; with 262,144 bits, 512 meets 0
and 1,024 meets 1,536 (*inference,* from the same mapping). *Unknown:*
whether any step before the probe relies on two of these addresses
staying apart; none was checked.

**Step 6: SPRINT, the FPU and the reload** [same source].

SPRINT's registers (section 6.2) are, in the 1991 definitions, ten RUG
registers: 0 VP base, 1 VP size, 2 VP scratch address, 3 status, 4
configuration, 5 pointer, 6 status transposer, 7 RAS/CAS, and 8 and 9 the
low and high halves of the float bus. In register 4, bit 0 enables error
reports, bit 1 the global signal and bit 6 the floating-point exception
signal; bits 8:7 hold the memory size and bit 11 is the even/odd control
[ARC61 tape 2, cm-optional
`defs/beta/f6101/sprint-chip-specification.sbin4`,
`paris/hardware/sprint/f6100/router-delivery.lisp`; research survey §22,
finding 5]. Registers 0 and 1 are section 6.4's base and bounds
registers, VP size being the bounds register [ARC61 tape 2, cm-optional
`paris/hardware/sprint/f6100/aref-aset-uc.lisp`]. *Inference,* from the
names: register 2 is section 6.4's scratch-address register, and register
5 holds the transposer pointers. Section 6.2's
single configuration register is register 4. To read a register, cold boot
moves it into the temporary bit with SPRINT-READ-RUG-TO-MEMORY-INTERNAL
and reads that with EXECUTE-READ-32 at chip OFF + 1, swapping the answer's
halves.

- SPRINT reset: registers 9 down to 0 written with 0, except register 4
  with 0x6006B.
- Configuration: a read-modify-write of register 4 sets bit 11, puts
  the memory size in bits 8:7 (0, 1 and 2 for 65,536, 262,144 and
  1,048,576 bits) and clears bit 0. A second clears bits 0, 1 and 6.
- Device clear: a 32-word clear at 1,024, expected to end at 1,056, and
  one memory-bus write of that block into each SPRINT device: bypass,
  status, transposers A, B and C, and condition. Transposer D is written
  only when the program counts four transposers, which it does not yet
  on the first pass, its count starting at 3.
- SPRINT revision (first pass only): 0xFFFFF written to the pointer
  register and read into the scratch field at 432, compared with
  0xF8000 by two load-load-stores, and the result read with
  READ-SAVED-GLOBAL. A nonzero answer means a version-1 SPRINT with three
  transposers, zero a version-2 SPRINT with four (section 6.2). There is
  no outcome for a machine without SPRINT.
- FPU type (first pass only, section 6.3): two different tests.
  - The WTL3132 test sets the nodes up as WTL3132s: INIT-WTL3132-MODE-REG,
    a one-word clear at 1,024, LOAD-WTL3132-REG-FILE from it, and the
    identity constants, 1.0 and 0 as IEEE singles at 373 and 372, which
    the binary names the floating-point multiply and add identities. It
    passes 1,234,567 and 1,233,567 out through the memory-bus bypass and
    back through the float-bus bypass, compares what returns with what
    was sent by load-load-stores, and reads up to two READ-SAVED-GLOBAL
    answers.
  - The WTL3164 test sets the nodes up as WTL3164s (WTL3164-INITIALIZE
    and the identity constants), stores their mode registers into the
    scratch field, compares them with the expected words 0x48000000,
    0x01000000 and 0x28000000, and reads up to three answers.
- Repeat: SPRINT reset, configuration and device clear again, now
  including transposer D on a four-transposer SPRINT. The VP size
  register gets PML − 1, and a WTL3132 machine gets the WTL3132 set-up
  again. The matching WTL3164 branch tests the WTL3132 flag a second time
  and is never taken, so a WTL3164 machine gets no FPU set-up after the
  repeat [research survey §22, finding 7]. *Unknown:* whether the WTL3164
  set-up done inside the probe survives the repeat (same finding).
- CM-200 test: TEST-MICRO-FOR-STATIC-MSH-ECO, whose 32-bit answer is 0
  when the sequencer has the change of companion section 3.12. Setting
  the environment variable `CM2_UCODE_ONLY` skips it and also forces the
  CM-2 directory in step 2.
- Reload: decided by the second table below.

| WTL3132 test | WTL3164 test | Result | What follows |
|---|---|---|---|
| match | mismatch | WTL3132 | WTL3132 flag set; WTL3132 set-up in the repeat |
| mismatch | match | WTL3164 | WTL3164 flag set |
| match | match | none | neither flag |
| mismatch | mismatch | mixed | neither flag, a mixed-types flag and a warning |

A software switch forces the WTL3164 result. *Unknown:* which row a
machine without FPUs takes (section 22, question 16). "None" needs a node
without an FPU to return the WTL3164 mode words exactly (*inference:*
unlikely, so "none" may be unreachable); "WTL3132" follows if the bypass
round trip comes back intact without an FPU, and gives the machine the
WTL3132 set-up; "mixed" follows otherwise [research survey §22, finding
6].

Step 2 takes the directory and the layout from the program's machine
description, which its symbols call the CM descriptor: the directory
from a CM-200 flag, the layout from an FPU-type field of the attached
sequencers, the alternate layout for WTL3164 (section 10.3). After the
probe, the reload follows this table:

| Loaded in step 2 | CM-200 test agrees with the directory | Probe result | Reload | Layout after step 6 |
|---|---|---|---|---|
| any | no | any | yes, from the other directory | alternate for WTL3164, else primary |
| CM-2 primary | yes | WTL3164 | yes | alternate |
| CM-2 primary | yes | WTL3132, none or mixed | no | primary |
| CM-2 alternate | yes | WTL3164 | no | alternate |
| CM-2 alternate | yes | WTL3132 | yes | primary |
| CM-2 alternate | yes | none or mixed | no | alternate |
| CM-200, either layout | yes | WTL3164 | yes | alternate |
| CM-200, either layout | yes | WTL3132, none or mixed | yes | primary |

A reload drains the FIFO, downloads and verifies the layout the probe's
WTL3164 result selects, restarts, and repeats the SPRINT set-up without
the probes. A reload from the other directory reads `paris-ucode.cs`
from the CM-200 directory when the test found the change, falling back to
the CM-2 directory with a warning when the CM-200 entry is missing
(section 15.1), and from the CM-2 directory otherwise. So a CM-200 cold
boot always downloads twice, and the layout after step 6 is the one the
probe's result selects in every case but one: a CM-2 machine that loaded
the alternate layout from the right directory keeps it when the probe
reports none or mixed. *Inference:* the CM-200 rows are a slip for "a
CM-200 layout of the wrong kind", the form of the CM-2 rows [research
survey §22, finding 8].

**Step 7: scratch RAM, errors, router and self-addresses** [ARC611
`etc.sun4/coldboot-paris`, static analysis].

- Scratch values: CLEAR-UC-SCRATCH-RAM, then 955
  WRITE-TO-UC-SCRATCH-RAM-INTERNAL with constant values, one for each
  scratch-RAM location from 0 to 954; 361 of the values are nonzero
  [research survey §22, finding 9].
- Scratch constants: 13 more writes put this machine's values into
  locations 941-953:
  - 941 OFF; 942 LIM; 943 the number of processors, LIM × 16; 944 PML;
  - 945 RD + 4, the length of a processor's cube address;
  - 946 and 947 the bit lengths of the x and y coordinates of the
    two-dimensional NEWS grid (section 7.3), by the binary's names.
    With PB the bits of the processor count, the host takes an x and a
    y limit from two tables of 17 powers of two indexed by PB, whose
    product is 2^PB, and stores the exponent of each: x is 0, 1, 2, 2,
    2, 3, 3, 4, 4, 4, 5, 6, 6, 6, 7, 7, 7 for PB from 0 to 16 and y is
    PB less x, so 6 and 7 for 8,192 processors [research survey §46];
  - 948 RD; 949 and 950 the two NEWS lengths less 2;
  - 951 and 952 the router's two delivery options, 0 and 1, which the
    binary names "delivery returns time" and "delivery error on
    timeout"; *inference:* whether a delivery reports its time and
    whether a delivery timeout is an error;
  - 953 a flag the binary names the buffer-board flag: 1 when the
    processors-per-sequencer field of sequencer register 2 is 0, meaning
    16K processors (section 10.3).
- Error reporting: SPRINT configuration bits 1 and 6 cleared and bit 0
  set; a zero slice at the temporary bit and the processor chips' ERROR
  register written with 0xE from it; the SPRINT error enable,
  configuration bit 0, set again. The restart that enables the
  sequencer's error reports follows.
- Context (section 1.4): PHYSICAL-SET-CONTEXT and OCMI::SET-CONTEXT.
  *Inference,* from the names: both set the context flag of every
  processor. `OCMI::` is part of the second routine's name in the symbol
  file (section 15.3); *inference,* from Common Lisp syntax: it names the
  Lisp package that defines the routine.
- Bad wires: BAD-WIRE-BITS, a RUG register with one bit per cube
  dimension above the chip, written with ones in bits RD to 11. BETA's
  set-up value enables the bits of the dimensions the machine does not
  have [BETA p. 17]; *inference,* from the name: a set bit marks a
  dimension's wire as unusable. The heart's decision rule, itself an
  inference, supports it: under the rule that fits TMC's decision table
  and its heart diagnostic's bad-wire test, a column whose bit is set
  sends no message on its wire (section 7.2; research survey §40,
  finding 1).
- Router: ROUTER-INIT-CODE.
- Self-addresses: a processor's self-address is its own address in the
  machine's hypercube, its chip's position times 16 plus its position on
  the chip (section 7.1), kept in its memory for programs to read.
  Cold boot computes it with cube swaps and flips, so that each processor
  takes each address bit from its neighbour across that dimension
  (*inference,* from the construction) [ARC61 tape 2, cm-optional
  `boot/beta/f6101/setup-self.lisp`]:
  - the cube self-address, in a 16-bit field at 261 whose low RD + 4 bits
    hold it, built in scratch memory from 1,024 up: constants, one
    PHYSICAL-WRITE-PROCESSOR-N, a flip, a cube swap and a flip for each of
    the RD dimensions above the chip (flipper masks of 0xFF and 0xFF00
    chosen by the bits of the dimension number), and a loop over the four
    bits within the chip;
  - the one-dimensional NEWS address at 278 (section 7.3): the four bits
    within the chip moved, and the other RD bits converted from Gray code
    by PHYSICAL-GRAY-TO-CUBE;
  - the even/odd bit at 396: the parity of the chip's physical number,
    computed as the XOR of the RD self-address bits above the chip,
    inverted when OFF has an odd number of one bits. *Inference:* it
    tells apart the two chips that share a SPRINT node of 32 processors
    (section 6.2), as SPRINT's even/odd control does;
  - the chip-wise self and NEWS addresses at 277 and 294: one bit per
    processor, in which processor j of a chip holds bit j of the chip's
    number (its processors' self-address without the four on-chip bits)
    and bit j of the matching part of its NEWS address. Cold boot makes
    them with SPRINT's transposer and Gray-code conversion (*inference,*
    from the Lisp construction it follows).
- Fast-I/O bits: 16 slice writes of 1 << i at address 464 + i, so that
  at address 464 + i only processor i of each chip holds a 1. The binary
  names the area the fast-I/O scratch bits. The 1991 microcode reserves
  seventeen such bits, sixteen patterns and one "for trashing" [ARC61
  tape 2, cm-optional `defs/beta/f6101/memory.lisp`], and its
  framebuffer and CMIOC transfer loops read the patterns to enable one
  processor of each chip per STORE (sections 11.1, 11.3) [same tape,
  `paris/hardware/io/f6102/fb-ucode-new.lisp`,
  `cmioc-ucode-very-new.lisp`; research survey §58, finding 8].

**Step 8: scratch-RAM size, IMPs and checks** [same source; research
survey §22, finding 10].

- Scratch-RAM size: SET-SCRATCH-RAM-COUNTER 0xFFFFF to every attached
  sequencer at once (the host passes 0xFFFFFF, of which the word keeps
  20 bits); then, for each attached sequencer in turn, the host points
  its read port at that sequencer with the direct bit, issues
  GET-SCRATCH-RAM-COUNTER, which every attached sequencer receives and
  answers with its own counter, and reads one word. The smallest answer
  gives the size: 0x3FFF means 16K words, 0xFFFF 64K words, and anything
  else draws a warning and is taken as 16K [research survey §52,
  findings 6 and 22]. On a gang each member answers every round while
  the host reads one word per round. *Inference:* a read removes a word
  from every member of the gang; otherwise each member would keep the
  answers the host did not read, and the next read, of SPRINT's
  configuration register below, would return a counter [research survey
  §52, finding 23]. The IMP manual and section 8.2 give 16K words; the 1991
  definitions, in a file last changed in April 1990, give 64K words to a
  "REV 5" sequencer, while keeping a default of 16,384 [ARC61 tape 2,
  cm-optional `defs/beta/f6101/constant.lisp`].
- IMP area (section 13): IMP code is stored from scratch-RAM location
  1,083 up, and the IMP control stack takes the top 284 words. One
  IMP-RECEIVE-%IMP-SP, followed by a raw word with the new stack pointer
  (the size less 284), sets the stack. This is the 6.1.04 runtime's
  layout; section 13.4 gives the IMP manual's, which differs, and
  locations 0-954 hold step 7's values.
- I/O system (section 11): IO-WRITE-REGISTER-INTERNAL with backplane mask
  0xFF, I/O board 1, register 0 and value 0x8F00. The Lisp cold boot
  makes the same write, with a comment that names the CMIOCs as its
  target [ARC61 tape 2, cm-optional `boot/beta/f6101/boot.lisp`]; what
  the value sets in a CMIOC is *unknown*. On a machine with a
  framebuffer at I/O board 1 the write reaches the framebuffer's
  register 0, SYSCNTL (section 11.3).
  *Inference:* read with the 1991 framebuffer library's SYSCNTL
  layout, it turns horizontal replication off and clears the video,
  display and overlay enables [research survey §58, finding 24].
- Bus parity again: LOADIs to register 2 of boards OFF/32 up to
  LIM/32 − 1. That is every attached board only when the section starts
  at chip 0, because cold boot passes the number of boards where the
  loop expects the number of the board after the last. *Inference:* a
  slip, since the Lisp cold boot clears every attached board there.
- SPRINT for the router (section 6.4): VP base 0, the temporary bit as
  VP scratch address, VP size PML − 1, pointer 0, configuration bit 11
  set; then CLEAR-TA and CLEAR-TB from a zeroed 32-bit word at the
  temporary bit.
- Chip offset: FIND-UC-CHIP-OFFSET-INTERNAL, with no argument and no
  answer to the host. The microcode finds each sequencer's own lowest
  chip number and keeps it in that sequencer's scratch RAM (section 22,
  question 15) [ARC61 tape 2, cm-optional
  `paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp`]. TMC's
  Lisp boot starts from a guess, the first attached sequencer's number
  times the processors configured for it, or times 8,192 for
  board-over-board systems if that is larger, and rewrites its
  boot-time constants when the measured value differs [ARC61 tape 2,
  cm-optional `boot/beta/f6101/boot.lisp`; research survey §26,
  finding 9]. The guess is not a rule of the hardware.
- IMP stack: set again, as above.
- Dispatch cycle: after draining the FIFO the host stops the sequencer,
  rewrites control-store address 13 so that it jumps to address 15
  instead of 16, and starts it from 0 (companion
  [section 4.4](cm2-manual-microcode.md#44-the-fixed-low-addresses-and-the-dispatch-cycle)).
  It clears RUN in UCSR0 as read, reads address 13's microword back
  through UCCSA and UCCSD, replaces word 1, the literal, with 15,
  toggles the parity bit when the word would otherwise have even
  parity, writes the word back and starts the sequencer with the error
  masks of step 7's restart [research survey §47, findings 1-3]. The
  cycle at 15 blinks the lights while it waits (companion
  [section 4.4](cm2-manual-microcode.md#44-the-fixed-low-addresses-and-the-dispatch-cycle)).
- Hot boards: a hot board is one whose status register reports a thermal
  warning, bit 8 (section 5.8). The check reads UCSR1 (section 10.2) and
  Nexus R3 (section 3.3) on the host, then each attached board's status
  register with EXECUTE-READ at chip select 0x1000 plus 32 times the
  board, through reads without the direct bit, which on a gang the
  sequencer whose section holds the board answers (*inference,* section
  3.3; research survey §52, finding 11). It reads each attached
  sequencer's UCSR1 with the host's Nexus read port pointed at that
  sequencer, direct, and once the last is read writes R0's port fields
  back as they were before the first. It then
  reads R3 through R0's access field and the shadow register, and
  writes R0 back whole as it read it before that access. It
  logs a thermal warning for UCSR1 bits 16 and 17, the sequencer and
  its buffer board, and for R3 bits 12, 13 and 14, transceiver boards 2
  and 1 and the Nexus [ARC611 `etc.sun4/coldboot-paris`, static
  analysis of `__CMI_check_for_hot_boards`, `_CMI_do_for_each_ucc` and
  `_rnr123`; research survey §47, findings 4-7].
- Memory check: a PHYSICAL-MOVE-ALWAYS of PML − 0x601 bits from address
  0x600 onto itself reads the memory above the scratch area. Its last
  address, PML − 2, lies in the block that the scratch window's upper
  bound PML − 1 names, which the bound admits (section 5.6); in cm2's
  model, were the bound exclusive, the move would raise a bounds error
  with the sequencer's errors enabled [research survey §36, finding 7]. READ-RUG
  then loads every chip's ERROR register into the temporary bit, and one
  EXECUTE-READ per chip reads it back: bit 14 reports an uncorrectable
  error, bit 13 a corrected one, and bits 9:4 hold the syndrome
  (section 5.5).

**The 1991 Lisp cold boot.** The Lisp cold boot on tape 2 issues mostly
the same macroinstructions, with these differences [research survey
§22, finding 12]:

- It clears the matrix boards' bus parity four times: in an error reset
  right after the download, in its sequencer set-up for boards 0-127, in
  a second error reset, and at its end. Only the last is skipped on a
  simulator or with the diagnostic microcode, and its comment calls that
  step clearing the boards' error lights. `coldboot-paris` clears twice
  and never skips [ARC61 tape 2, cm-optional `boot/beta/f6101/boot.lisp`,
  `boot/beta/f6101/init.lisp`, `hardware/error/f6101/find-cm-error.lisp`,
  `paris/hardware/common/f6101/common-ucode-interface.lisp`].
- It writes the RUG registers from tables per chip type [ARC61 tape 2,
  cm-optional `paris/hardware/common/f6101/rug-code.lisp`].
- It never issues the CM-200 test, and reloads on any mismatch between
  the configuration it assumed and the one it found instead [ARC61 tape
  2, cm-optional `boot/beta/f6101/boot.lisp`;
  `paris/hardware/random/f6102/hodgepodge.lisp` defines the test].
- It ends with a dispatch-cycle macroinstruction, after rewriting every
  boot-time constant in the control store, where `coldboot-paris` changes
  only address 13 [ARC61 tape 2, cm-optional `boot/beta/f6101/boot.lisp`,
  `paris/hardware/random/f6102/blinking.lisp`].
- It does not wait for ROUTER-INIT-CODE. CM-INIT's last call, on
  hardware, is ROUTER-INIT-CODE, whose host stub writes the routine's
  macroinstruction and returns; CM-BOOT then calls the FEBI and
  sequencer initialization, which resets the sequencer, with no wait
  between [ARC61 tape 2, cm-optional `boot/beta/f6101/init.lisp`,
  `boot/beta/f6101/boot.lisp`,
  `paris/hardware/router/f6102/router-entrypoints.lisp`]. The reset
  empties both FIFOs (section 10.2), and with the RUN that follows it
  starts the sequencer at address 0, ending whatever routine was
  running (companion §4.8, a strong inference). So the routine finishes
  only if it ends before the front end's host code reaches the reset;
  otherwise the tables it writes in processor memory are left partly
  unwritten, the buffer-test and injector masks, which it writes last,
  among them [`paris/hardware/router/f6102/router-uc.lisp`].
  The routine lasts 3,136 ticks, about 112 µs at 7 MHz, in cm2's count
  from the CLK-CNTL tick table, measured from its first word to the
  next routine's; no measurement of a CM-2 is known [research survey
  §63, findings 3-4]. *Inference:* the Sun-4 front ends of the time
  (CY7C601s of 25 and 33 MHz) ended it first by at least 56 µs, if the
  host code takes there the 5,568 to 5,840 instructions it takes under
  cm2's front end [research survey §63, finding 7]. `coldboot-paris`
  makes its restarts before the routine and writes further
  macroinstructions behind it, which wait in the FIFO until the routine
  ends [research survey §63, finding 4].

### 16.5 Batch, accounting and access control

Partitions can be single-user, multi-user (timeshared) or batch, and an
administrator can change their modes by starting and stopping system
processes [TS90 pp. 22-23]. Batch work runs under NQS, with batch queues tied
to partitions and pipe queues feeding them; queues can have hours, limits,
priorities and exclusive use of their sequencers, and can attach and detach
automatically [TS90 pp. 23-24]. The driver checks each opening of a CM
device for writing, by a user other than the superuser, against user and
group access lists and access-denied lists, which only the superuser may
set; when a granted list exists the user must be on one, and a denied
list overrides it [ARC611 `sys/cm.c`]. Sites use the lists to charge
groups for CM time [RN611 pp. 19-20, `cmacl`, `cm-acctd`, `pracct`]. The
driver also enforces connect-time limits for users and groups, set with
`cmcountdown`; a timeshared process accrues connect time only while it is
scheduled on the CM [RN611 pp. 8, 29].

For accounting the driver keeps a record of each attachment: the
process's identity and command name, the attach and detach times, its
time as the active process, how often it was suspended, the sequencers
and interface it used, its UNIX resource usage, and two busy counts. A
timer looks at each interface 100 times a second and counts the ticks in
which the FEBI's HBUS-dirty bit is set, which the record's definition
counts as use of the input FIFO (section 10.2), and, while the accounting
daemon runs, the ticks in which UCSR0 shows the sequencer away from its
idle dispatch state [ARC611 `sys/cm.c`, `include/cmacct.h`]. The record's
busy counts are in ticks of the process's active time: in the sample
record of the daemon's manual page, 3,850 busy ticks of the sequencer
against 80.84 s active give the 47.62% utilization it prints [ARC611
`man/CMOST/man8/cm-acctd.8`].

### 16.6 Configuration files

Two files describe a CM installation to the CMSS 6.1 front-end
software. The *CM configuration file*, `configuration.lisp`, describes
the machines: each CM at a site, its sequencers and their sizes, the
front end cabled to each Nexus port, its FPUs, memory, clock and I/O
devices. The *base system configuration*, `cm-base-system-config`,
describes the software installed on one front end: where its programs,
microcode and configuration file are, and a few switches. Both are text
files that the administrator writes or the installer generates [IG61
pp. 6-8, 14-15; ARC611 `install/install-cm-bss`]. The 6.1.04 programs
do not read `configuration.lisp` itself: `cm-update-config` compiles it
into a binary file, and the library routines linked into `cmattach`,
`coldboot-paris`, `cmlist`, `cmpowerup`, `cmverify` and the timesharing
daemon read that file [ARC611 `etc.sun4/cm-update-config`,
`etc.sun4/coldboot-paris`, static analysis; the other programs' symbol
tables; research survey §35]. This section describes both files as
those programs read them. Citations of the library routines name
`coldboot-paris`; the other programs link the same routines. *Note:*
the installation guide refers the reader to TMC's *CM System
Administrator's Guide*, version 6.1, for the CM configuration file
[IG61 p. 15], and the user's guide sends anyone configuring or managing
a machine to it [UG61 p. 15]. That guide is not among this manual's
sources; no public copy is known [research survey §37]. Other documents
name some of its contents. Its page 13
gives the `:clock-speed` setting and its page 74 the auto-attach
default, both of which RN611 corrects (section 9.1 and below) [RN611
pp. 12-13]; its section 3.13.2 describes NQS pipe queues, which RN611
also corrects [RN611 p. 15]; and its chapter 5 treats accounting and
error-message logging [RN612 p. 5]. *Inference* from those page numbers
alone: the guide treats the CM configuration file within its first
chapters.

**Where the files are.**

- *The base system configuration* is one file per front end. The
  installer writes it as `cm-base-system-config-6104`, executable, in a
  directory it asks for, and, when the software is installed as the
  system default, makes `cm-base-system-config` a symbolic link to it
  [ARC611 `install/install-cm-bss`]. The installation guide
  says the file must be in `/etc` on every front end that runs CM
  software [IG61 p. 7]. The library finds it in three steps [ARC611
  `etc.sun4/coldboot-paris`, static analysis of
  `__CMI_find_base_system_file`; research survey §35]:
  1. If the environment variable `CM_BASE_SYSTEM_CONFIG_FILE` is set,
     it names the file, and a file that cannot be opened stops the
     program with a panic.
  2. Otherwise the name is `cm-base-system-config`, or
     `cm-base-system-config-N` when the program knows a microcode
     version N. `coldboot-paris` sets N to 6104 from its own version
     string; a program run with `CMDEVICE` set takes N from the
     attachment's shared record (section 16.3). When N is known, only
     the suffixed name is tried.
  3. The name is looked up in `/etc`, `/usr/local/etc` and `/usr/etc`,
     in that order. When none holds it, the program prints the reason
     for each directory and stops with a panic.

  `cmattach` puts the path it used into the environment of the
  programs it starts as `CM_BASE_SYSTEM_CONFIG_FILE`, both the
  cold-boot program and the attached shell, so the programs of one
  attachment read one file [ARC611 `etc.sun4/coldboot-paris`,
  `bin.sun4/cmattach`, static analysis of `_CM_exec_coldboot_paris` and
  `_CMI_attach_environment`].
- *The CM configuration file* is where the base configuration's
  `CM-CONFIGURATION-FILE` entry says. The installer asks for its
  directory, offering `/cm/configuration`, and creates no file there.
  The guide tells the administrator to write it from the sample in the
  `cm-required` tree and to keep it as
  `/cm/configuration/configuration.lisp`, where the Lisp bands look for
  it [IG61 pp. 8, 14; ARC611 `install/install-cm-bss`; ARC61 tape 1,
  cm-required `configuration/sample-configuration.lisp`,
  `dfs/site/cm-configuration.dfs`]. One file describes every CM at the
  site. A new front end gets a copy from an existing one, and every
  front end's copy is updated to list it [IG61 p. 14].
- *The compiled file* is `/usr/spool/cm/configuration.bin`, a path
  built into the readers [ARC611 `etc.sun4/coldboot-paris`,
  `bin.sun4/cmlist`, static analysis of `_CMI_load_config_file`].

**The base system configuration's format.** The installation guide
describes the file as `KEY=text` definitions that the run-time system
uses much like environment variables [IG61 p. 7]. The installer writes a
short C-shell script first, then one line per entry, `KEY = value`
except `UCODE=6104` [ARC611 `install/install-cm-bss`]. Run as a
command, the script passes its argument to a program
`cm-config-lookup` in the installed program directory and exits, so
that running the file with a key prints the key's value; its comments
say so [same]. `cm-config-lookup` is on the CMSS 6.1 base tape, not in
the 6.1.1 patch tree. It is a SunOS SPARC program with its symbol table,
whose usage line takes an optional `-u` with a four-digit number and an
optional key, and it links the library's configuration routines, the
search for the base file among them [ARC61, the runtime file of tape 1,
`bin.sun4/cm-config-lookup`, strings and symbol table; research survey
§37]. *Inference:* `-u` names the microcode version whose suffixed file
it reads, as `cmattach`'s `-u` does. Its code was not read. Besides the
installer, the only file of the patch tree that names it is the `cmman`
script, which uses it to read `ONLINE-MANPAGE-DIRS` [ARC611
`bin.sun4/cmman`]. The library reads the
file line by line [ARC611 `etc.sun4/coldboot-paris`, static analysis of
`__CMI_find_base_system_file`; research survey §35]:

- A line matches when it begins, in its first column, with the key
  exactly, in the same case, followed by optional spaces or tabs, `=`,
  and optional spaces or tabs.
- The value runs from there to the first space, tab, `#`, newline or
  the end of the file. A value therefore cannot contain a blank, and
  the rest of the line is ignored.
- The first matching line wins. Every other line, the script header
  included, is skipped.
- Each caller passes a buffer. A value longer than the buffer less two
  characters is cut short without a message.
- A key that no line matches gives an empty value and a "not found"
  result. Each caller decides what that means (table below).

Each row gives what the installer writes [ARC611
`install/install-cm-bss`; IG61 pp. 40-41], which of ARC611's programs
read the key, and what they do when it is missing. Readers marked † were
traced by static analysis [ARC611 `etc.sun4/coldboot-paris`,
`etc.sun4/cm-update-config`, `bin.sun4/cmattach`; research survey §35].
For the others, the column lists the files that contain the key's name
as a word, found by a string search of ARC611's runtime tree
[research survey §35]. That tree is the 6.1.1 patch tape's, which TMC
kept apart from the original release's [TB92 p. 1; II611 pp. 2, 5-7].
The base tape's runtime file, which holds the programs the patch does
not replace, `cm-config-lookup`, `cmcoldboot`, `cmdetach` and
`cmfinger` among them, was not searched [ARC61, the runtime file of
tape 1, its member list; research survey §37].

| Key | Installer writes | Read by | When missing |
|---|---|---|---|
| `CM2-UCODE-DIR`, `CM200-UCODE-DIR` | directory of the CM-2 or CM-200 microcode, symbol file and IMP libraries, ending in `/` | cold boot†, CM:init†; also `cmverify`, `ts-daemon`, the DataVault tools | cold boot: see "What each program takes", below; CM:init tries `UCODE-DIR` in place of a missing CM-2 entry, then panics |
| `COLDBOOT-PROGRAM` | path of `coldboot-paris-6104` | `cmattach`†, CM:init†; also `ts-daemon`, NQS | the cold boot fails with a message naming the key |
| `CM-CONFIGURATION-FILE` | path of `configuration.lisp` | `cm-update-config`†, every reader of the configuration† | `cm-update-config` exits with status 1; the readers use the compiled file as it is |
| `CONFIG-FILE-COMPILER` | path of `cm-update-config` | every reader of the configuration† | *inference:* the automatic recompilation runs a command with no program name, which fails, and the old compiled file is read |
| `ALLOW-AUTO-ATTACH` | nothing | CM:init† | auto-attach is allowed |
| `DO-6-0-ACCOUNTING` | nothing | the accounting log routine† | 6.0-style accounting messages are sent |
| `PARIS-ERROR-MSG-FILE` | nothing | the hard-error report† | a built-in text is printed |
| `TS-DAEMON-NOTIFY-USER` | path of the timesharing daemon's user notifier | `ts-daemon` | *unknown* |
| `NQS-LIB-DIR`, `NQS-QMGR-HELPFILE`, `NQS-USR-DIR` | NQS directories and help file | the NQS programs | *unknown* |
| `ONLINE-MANPAGE-DIRS` | the manual-page directories, separated by `:` | the `cmman` script, through `cm-config-lookup` | *unknown* |
| `UCODE` | the microcode version, `6104` | no lookup found; the word appears only in a message of the cold-boot program | nothing found depends on it |
| `BIN-DIR`, `ETC-DIR`, `INCLUDE-DIR`, `LIBRARY-DIR` | the directories of the user programs, system programs, headers and libraries | no program of the tree | nothing found depends on them |
| `TS-DAEMON` | path of the timesharing daemon, for the script that starts it | no program of the tree | nothing found depends on it |
| `BANDS-DIR` | the directory of the Lisp bands, for the automatic diagnostics | no program of the tree; the base tape's `cmdiag` script, which runs the diagnostics in the band `lisp-paris` of that directory, or else `starlisp` [ARC61, the runtime file of tape 1, `etc.sun4/cmdiag`] | `cmdiag` looks for `lisp-paris` on the `PATH`, and without one mails that it cannot find a band [the same] |
| `IMPASS-MACHINE-TYPE` | the default machine type for the IMP assembler: CM2, CM200 or CM2/CM200 | no program of the tree | nothing found depends on it |

The values that the traced programs test:

- `ALLOW-AUTO-ATTACH` refuses auto-attach only when its value is exactly
  `NO`; any other value, or none, allows it [ARC611
  `etc.sun4/coldboot-paris`, static analysis of `_CM_init`]. RN611
  agrees, and says the capitals are necessary [RN611 pp. 12-13].
  *Note:* the CMSS 6.1 software summary says the opposite: that
  auto-attach is off unless the file sets the key to `YES` [SUM61 p. 6].
  RN611 corrects the same statement in the System Administrator's Guide
  [RN611 p. 13].
- `DO-6-0-ACCOUNTING` turns the old logger's accounting messages off
  only when its value is exactly `NO` [ARC611 `etc.sun4/coldboot-paris`,
  static analysis of `_CMI_log_accounting`; SUM61 p. 31].
- `PARIS-ERROR-MSG-FILE` names a text file that the hard-error report
  copies to the error stream [ARC611 `etc.sun4/coldboot-paris`, static
  analysis of `_CMI_handle_hard_error`].
- The microcode directories are joined to file names directly, so they
  must end in `/`, as the guide says [IG61 p. 40]. Cold boot appends
  `paris-ucode.cs`, and its buffer leaves room for 85 characters of
  `CM2-UCODE-DIR` and 83 of `CM200-UCODE-DIR`. CM:init opens the IMP
  library list, `cmss-imp-library-list`, in the same directory (section
  15.1) [ARC611 `etc.sun4/coldboot-paris`, static analysis of
  `__CMI_cold_boot_hardware` and `_CMI_init_front_end_software`]. Which
  of the two directories cold boot and CM:init use is described under
  "What each program takes", below.

**The CM configuration file as TMC writes it.** TMC's sample is a
Common Lisp source file in package CMI. After an `in-package` form it
sets the variable `*World-Configuration*` to a list, built with `list`,
of one `make-cm-descriptor` form per CM, each with keyword arguments,
the whole inside `eval-when`. A comment block documents the keys [ARC61
tape 1, cm-required `configuration/sample-configuration.lisp`]. The
Lisp bands load the file as Lisp, through the `cm-configuration` file
set of TMC's DFS system-building tool [ARC61 tape 1, cm-required
`dfs/site/cm-configuration.dfs`, `configuration/def-file-set.lisp`;
IG61 p. 8]. In TMC's Lisp, `cm-descriptor` is a structure whose slots
include the top-level keys below, with five spare slots [ARC61 tape 2,
cm-optional `utilities/f6102/cm-configuration.lisp`].

**How `cm-update-config` reads it.** `cm-update-config` does not
evaluate Lisp. It has a reader of its own for a subset of Lisp syntax,
and it looks for a fixed shape [ARC611 `etc.sun4/cm-update-config`,
static analysis of `_yylex`, `_read_token`, `_classify_token`,
`_yyparse`, `_Feval_feature_sexp`, `_snarf_configuration` and
`_parse_one_entry`; research survey §35]. The reader:

- *Characters.* ASCII only: a byte above 0x7F is an error, and so is a
  control character other than tab, newline, form feed and carriage
  return. Those four and the space separate tokens. `;` starts a
  comment that runs to the end of the line; `#|` and `|#` bracket a
  comment, which may nest.
- *Atoms.* Symbols are converted to upper case; `\` escapes one
  character and a stretch between `|` characters is kept as written.
  A keyword keeps its colon as part of its name, so `:name` reads as the
  symbol named `:NAME`. `NIL` and `T` are constants. An integer is
  decimal digits with an optional leading sign, or `#x`, `#o` or `#b`
  (either case) followed by hexadecimal, octal or binary digits. A
  token with a point, such as `8.5`, is a symbol, not a number. Strings
  are in double quotes, with `\` escapes.
- *Lists.* Lists, dotted lists and `'x`, read as `(quote x)`, are
  accepted. Backquote and comma are errors, and so is any `#` syntax
  other than the radixes, the comment and the feature tests.
- *Features.* `#+f form` and `#-f form` test a feature expression made
  of `and`, `or`, `not` and the features `GROKS-MULTIPLE-FEBIS`, `UNIX`,
  `SUN` and `SPARC`. A failed test replaces the form with `NIL` instead
  of dropping it, so in a list it leaves a `NIL` element. A keyword
  feature such as `:sun` never matches, since its name keeps the colon.
  An unknown operator in a feature expression is an error.
- *Errors.* A syntax error is reported with its line and column. An
  error anywhere up to the end of the configuration form, below, ends
  the run with no compiled file written.

The forms:

- The reader takes the file's top-level forms in turn. A form whose
  first element is `eval-when` stands for its third element, the first
  form of its body; later body forms are ignored.
- The first form `(setq *world-configuration* value)` is the
  configuration, and reading stops there. Forms before it are read and
  ignored; forms after it are never read, so they may hold any Lisp,
  as the sample's last form does. A file without it fails with a
  message that the configuration cannot be made out.
- The value is taken as a list of elements in order. An element that
  is not a list, such as the symbol `list` at its head, is skipped, and
  so is a list that does not begin with `make-cm-descriptor`. A quoted
  list of descriptors therefore yields no machines. An element `NIL`
  ends the list, and later elements are dropped without a message.
- Each `make-cm-descriptor` form is checked by itself. One with an odd
  number of arguments, an odd-length property list, a missing or
  non-positive memory size, or a bad I/O device is reported, through
  the standard error stream and the CM log, and left out; the other
  machines are still written, and the run counts as a success.

Keys are looked up in a list of alternating keys and values, the first
match winning, by an exact comparison of names. Since the reader
converts symbols to upper case, keys and keyword values may be written
in any case. A key the program does not look up is ignored without a
message, and a key it looks up but does not find reads as `NIL`. A
number or list where a key should be stops the search at that point,
with a message [static analysis of `_Fgetprop`]. Where a number is
expected, anything else, or nothing, reads as -1, which the range checks
below reject; where a name is expected, nothing reads as the empty
string [static analysis of `_Fget_i_prop`, `_Fget_s_prop`].
*Inference:* a number where a name is expected makes the program read
through a bad pointer.

**Descriptor keys.** These are the arguments of `make-cm-descriptor`.
The meanings are TMC's [sample; IG61 pp. 14-15, 18]; the last column is
what the 6.1.04 compiler does with each [ARC611
`etc.sun4/cm-update-config`, static analysis of `_parse_one_entry`;
research survey §35].

| Key | Value | Meaning | `cm-update-config` |
|---|---|---|---|
| `:name` | quoted symbol, or string | the CM's name | stored, a symbol in upper case; missing gives an empty name. An unquoted symbol or string also works, with a spurious internal message |
| `:pretty-name` | string | a display form of the name | stored |
| `:location` | string | where the CM stands | stored |
| `:physical-size` | string | a description of the size | not read |
| `:uccs` | 1, 2 or 4 | the number of sequencers | not read; the count comes from `:sizes` |
| `:sizes` | quoted list of four integers or `nil` | processors controlled by sequencers 0 to 3, `nil` for an absent sequencer; 512, 4096, 8192 or 16384 | each non-`nil` entry is stored as that sequencer's size; the sequencer count is the position of the last non-`nil` entry plus one |
| `:ucc-version` | integer | sequencer revision; 4 in the sample | stored in each present sequencer's record |
| `:clock-speed` | keyword | the clock crystal in use (below) | coded, below |
| `:clock-delay` | `:30-ns`, `:60-ns`, `:100-ns`, `:none` | clock phase adjustment, used only with rev 2 Nexus boards; the sample says `:none` is right | coded 2, 1, 0, 3; missing or other gives 0, the code of `:100-ns`. *Unknown:* what uses the code; of the C programs read, only the routine that prints a descriptor does |
| `:host-list` | quoted list of four host specifications | the front ends on Nexus ports 0 to 3 (below) | stored |
| `:property-list` | quoted list of alternating keys and values | the properties in the next table | an odd length rejects the machine |

*Note:* the sample's comment lists `:sizes` among the properties, but
its own descriptor gives `:sizes` as an argument of
`make-cm-descriptor`, which is where `cm-update-config` looks [sample].

Property-list keys [same sources]:

| Key | Value | Meaning | `cm-update-config` |
|---|---|---|---|
| `:cm-memory-size-k` | 64, 256 or 1024 | memory per processor in K bits | stored in bits, the value times 1,024; missing or not positive rejects the machine, and no other value is refused (section 16.4) |
| `:fpu-configuration` | `:sprint`, `:wtl3132`, `:wtl3164` | the floating-point hardware: none beyond SPRINT, the 32-bit or the 64-bit Weitek FPU | the sequencers that are present in `:sizes` and listed in `:fpu-uccs` get FPU code 1 for `:wtl3132`, 2 for `:wtl3164`, 4 for `:amd29326`, and 0 for anything else, `:sprint` included |
| `:fpu-uccs` | list of sequencer numbers 0-3 | the sequencers whose processors have the FPU; the sample says the property must have a value, and that a mixed machine lists its Weitek sequencers | without it no sequencer gets an FPU code |
| `:cm200` | `t` | the machine is a CM-200 | sets the CM-200 flag |
| `:cm2` | `t` or `nil` | the machine is a CM-2 | not read |
| `:rev-3-nexus` | `t`, or absent | the Nexus is revision 3 | sets the Nexus version to 3, otherwise 0 |
| `:ucc-cs-size` | 65536 for a CM-2 | the sequencer's control-store size in words | stored in each present sequencer's record |
| `:io-list` | list (below) | the I/O devices | stored, below |

`cm-update-config` also sets the CM-200 flag for a property `:cm3`, and
a board-checkout flag for `:board-checkout-station`, keys the sample
does not document. *Inference:* "CM3" is TMC's internal name for the
CM-200 change; the run-time library keeps the result of cold boot's
probe for the CM-200 sequencer (section 16.4) in a variable named
`__CMI_cm3_p` [static analysis of `__CMI_cold_boot_hardware`].

The programs that take a property's value use it this way:

- The CM-200 flag picks cold boot's first microcode image (below,
  under "What each program takes"), chooses which `cmpowerup` clock
  table applies (below), and makes `cmattach`'s attach message and the
  library's listing of attached users, `_CM_finger_print`, say CM200
  instead of CM2 [ARC611 `etc.sun4/coldboot-paris`,
  `bin.sun4/cmpowerup`, `bin.sun4/cmattach`, static analysis of
  `__CMI_cold_boot_hardware`, `_main` and `_CM_finger_print`].
- The FPU codes select machines for an attach that asks for an FPU
  type. Their OR over the attached sequencers chooses cold boot's
  download layout: the WTL3164 layout when the low two bits are 2. Cold
  boot warns at its end when the probed FPU type differs (section
  16.4) [ARC611 `etc.sun4/coldboot-paris`, static analysis of
  `_desired_fpu` and `__CMI_cold_boot_hardware`].
- The Nexus version decides how the library decodes the port fields of
  Nexus register R0: as 3-bit fields, as section 3.3 gives them for the
  rev 3 Nexus, when the version is 3, and as 4-bit fields otherwise
  [ARC611 `etc.sun4/coldboot-paris`, static analysis of
  `__CMI_get_nexus_ucc_ports`, `__CMI_get_nexus_host_ports` and
  `__CMI_rev_3_nexus_p`]. *Inference:* the 4-bit layout is the rev 2
  Nexus's, and a rev 3 machine configured without `:rev-3-nexus`
  decodes R0 wrongly.
- The board-checkout flag makes cold boot run the board checkout
  station's variant and forces sequencer register 2's size codes
  (section 10.3) [static analysis of `__CMI_cold_boot_hardware`,
  `_CMI_setup_ucc_reg_2`].

**Host specifications.** Position *p* of `:host-list` describes the
front end cabled to Nexus port *p*. TMC's sample defines a host
specification as a host name, a string or symbol, optionally followed
by the FEBI number and a `:disabled` flag; `nil` marks an empty port
[sample]. The installation guide adds that from release 6.1 a Sun or
VAX front end must give the interface number, as `(cmsun 0)`, and that
the old default of interface 0 for a bare name is gone; the name is the
one Lisp's `machine-instance` returns on that host [IG61 p. 14]. The
6.1.04 software behaves accordingly [ARC611 `etc.sun4/cm-update-config`,
`etc.sun4/coldboot-paris`, static analysis of `_parse_one_entry`,
`_CMI_get_cm_by_frontend`, `_CMI_setup_my_cm_info`,
`__CMI_check_for_reasonable_configuration`, `_connect_to_interface`,
`_host_name_match` and `_TK_host_nickname`; research survey §35]:

- `cm-update-config` stores, for each of the four positions, a name in
  lower case and an interface number: the second element of a list, or
  -1 for a bare name or a one-element list. `nil` is stored as the name
  `nil`. Positions after the fourth and the `:disabled` flag are
  ignored.
- To find its machine, a front end attaching to FEBI *i* takes the
  first machine, in file order, that lists a host matching its own name
  with interface number *i*; an attach that names no CM tries the FEBIs
  in turn from 0, passing over all but the one that `cmattach -i`
  requests, if any [UG61 p. 42]. A configured name matches the front
  end's
  name when the two are equal ignoring case, or when one equals the
  other up to a `.` in the longer one, or when the front end's name
  matches, by those two rules, one of the aliases that the host
  database (`gethostbyname`) lists for the configured name. If nothing
  matches, the search is repeated with the front end's name cut at its
  first `.`, and then fails with a message that there is no
  configuration entry for this front end and interface. A bare name,
  with interface number -1, never matches an attach.
- In exclusive mode the cold boot, `cmpowerup` and CM:init check that
  the position where this host and interface are listed equals the host
  port that Nexus register R0 reports (section 3.3). A mismatch stops
  them with an error that gives both.

**I/O devices.** `:io-list` alternates a device keyword, `:cmioc` or
`:framebuffer`, with a list of that device's properties [sample; IG61
pp. 14-15]. `cm-update-config`'s record has room for 16 devices [static
analysis of `_parse_one_entry`]:

- Every device needs `:backplane` from 1 to 8 and `:io-board` from 0 to
  3; any other value rejects the machine. The sample says sequencers sit
  in odd-numbered backplanes and buffer boards, found only in 64K
  machines, in even ones, and that the board number matches the
  device's DIP switches [sample].
- A CMIO controller needs `:bus-id` from 0 to 255, `:station-id` from 0
  to 15, `:bus-speed-code` from 0 to 255 and `:bus-speed-mhz` of at
  least 1; a missing one rejects the machine, and each is stored.
  `:arbitor` sets the controller's bus-arbiter flag, and `:server`
  names its file server. The sample defines the station ID as the
  device part of the I/O bus address and the bus ID as the network part,
  the arbiter as the one controller on a bus that arbitrates it, and
  the bus speed in MHz as a value for diagnostics [sample]. *Unknown:*
  which C program uses the stored CMIO controller values; the only use
  traced is the attach's test for the presence of a device (below)
  [research survey §35]. The framebuffer values' use is below.
- A framebuffer takes `:monitor-id`, `:sony` (the default), `:ntsc` or
  `:custom`, and `:location`. The compiled record stores the type (2
  for a framebuffer), backplane, board ID, monitor type (0 Sony, 1
  NTSC, 2 custom) and location [ARC61 tape 1, runtime file,
  `include/cm/cm_config.h`]. The C/Paris library's initialization
  member defines `setup_fb_config` and refers to the CMFB library's
  table of configured displays, `__CMFB_all_configured_framebuffers`
  [ARC611 `lib.sun4/libparis2-6104.a`, member `init.o`, symbols]; the
  Lisp library fills the same table at attach and warns that the C
  initialization "knows about" its layout [ARC61 tape 2, cm-optional
  `graphics/framebuffer/f6102/configuration.lisp`]. *Inference,* from
  those names and references, the code not having been read: the C
  initialization copies the framebuffer entries into that table, which
  the display menu offers once each board answers (section 11.3)
  [research survey §58, finding 19]. The Lisp library's own check
  refuses an `:io-board` that is not positive and gives `:backplane 5
  :io-board 2` as its example [same file].
- `:dv-list`, `:vmeio-list` and `:hippi-list` are not read. The sample
  says diagnostics use the first two, and the installation guide makes
  `:hippi-list` required for a DataVault in 6.1 [sample; IG61 p. 14].
  The sample's `:vmeio-list` names the VMEIO host computers on a
  controller's bus [sample]. TMC's VMEIO installation guide tells the
  administrator of a new VMEIO to add it to the CM configuration file
  as an I/O device on a particular bus, without giving the syntax, and
  sets the VMEIO board's own bus ID and station ID at each boot with a
  `vioconfig` command in `/etc/rc.local` [VMEIO612 pp. 3, 5-6, 8].
  *Inference:* the entry it asks for is a host name in a controller's
  `:vmeio-list`, and the VMEIO's bus address reaches its board through
  `vioconfig`, not through the configuration file [research survey
  §37].

*Notes:* the sample gives the bus ID a range of 0 to 15, where the
compiler accepts 0 to 255. The guide's example spells `:arbiter`, which
the compiler does not read, so a controller written that way is not the
arbiter; the sample and the compiler spell `:arbitor` [sample; IG61
p. 15; static analysis of `_parse_one_entry`]. The sample's template
writes `:ioboard` once where its own descriptor and the compiler use
`:io-board` [sample]. *Inference,* from the decompiled code:
`cm-update-config` does not bound the number of devices, so a
seventeenth would be written past the machine's record, and a device
repeating an earlier device's backplane and board is merged
irregularly into the earlier record.

**Clock keywords.** `cm-update-config` codes `:clock-speed` as follows:
`:4-mhz` and `:7-mhz` 0, `:5-mhz` and `:8-mhz` 1, `:8.5-mhz` 2,
`:10-mhz` 5, `:10.5-mhz` 6. Any other value, `:external` included, and
a missing key give 0 [static analysis of `_parse_one_entry`]. RN611
gives the supported settings: `:7-MHz` with bus speed code 0xba on a
CM-2, and `:8-MHz` with 0xaa or `:10-MHz` with 0xdd on a CM-200, and
calls any other setting unsupported [RN611 p. 12; RN611T p. 9]. The
CM-200 section of the installation guide changes the
sample's `:cm2 t`, `:4-MHz` and `#xba` to `:cm200 t`, `:10-MHz` and
`#xdd` [IG61 p. 18]. The sample's 4 MHz and RN611's 7 MHz are one code
on a CM-2 (section 9.1).

`cmpowerup` writes the 2-bit clock select of Nexus register R3, bits
16:15 (section 3.3), twice [ARC611 `bin.sun4/cmpowerup`, static analysis
of `_main`, `_CM_powerup`, `_set_clock`, `_print_clock` and
`__CMI_set_rev3_nexus_clock`; research survey §35]. First the library's
power-up writes the whole of R3: 0x7FFF in bits 14:0, which resets and
disables every host's errors (section 3.3), and a select chosen from the
code by the machine's model. Then `cmpowerup` writes the clock field
alone, with the code's low two bits. The table gives both selects for
each keyword. The meanings in parentheses are those of `cmpowerup`'s
clock table, which names selects 0, 1 and 2 as 7, 8 and 8.5 MHz on a
CM-2 and 8, 10 and 10.5 MHz on a CM-200; the last write's select has
the same meanings:

| Keyword | Code | First write, CM-2 | First write, CM-200 | Last write |
|---|---|---|---|---|
| `:4-mhz`, `:7-mhz` | 0 | 0 (7 MHz) | 0 (8 MHz) | 0 |
| `:5-mhz`, `:8-mhz` | 1 | 1 (8 MHz) | 0 (8 MHz) | 1 |
| `:8.5-mhz` | 2 | 2 (8.5 MHz) | 0 (8 MHz) | 2 |
| `:10-mhz` | 5 | 0 (7 MHz) | 1 (10 MHz) | 1 |
| `:10.5-mhz` | 6 | 0 (7 MHz) | 2 (10.5 MHz) | 2 |
| other, or missing | 0 | 0 | 0 | 0 |

Select 3 is the external clock on both models; no keyword gives it, and
`cmpowerup`'s option `-s` takes 7, 8, 8.5 or EXT on a CM-2, and 8, 10,
10.5 or EXT on a CM-200, as selects 0 to 3 for the last write. TMC's
Lisp clock setter maps a CM-200's `:8-mhz`, `:10-mhz` and `:10.5-mhz` to
selects 0, 1 and 2 [ARC611 cm-required
`patch/paris/f6104/nexus-clock-patch.lisp`]. For every setting RN611
supports the two writes agree, except a CM-200 at `:8-MHz`, whose first
write selects 8 MHz and last write 10 MHz. *Inference:* `cmpowerup`
leaves such a machine at 10 MHz. RN611 records a fix to the CM-200
clock setting that takes effect only once the compiled file is rebuilt
[RN611 p. 12]; *inference:* the codes 5 and 6 are that fix.

**The compiled file and when it is rebuilt.** `cm-update-config`
takes `-c` for the source, `-b` for the compiled file, `-f` to force a
rebuild and `-d` for debugging output. The source defaults to
`CM-CONFIGURATION-FILE`, and the program exits with status 1 when the
base configuration lacks that entry, even with `-c`. It creates its
files readable and writable by everyone (mode 0666). It holds an
exclusive lock on the compiled file's name with `.lock` appended, and
returns at once, with status 0, when another run holds it. Without `-f`
it does nothing when the source is older than the compiled file. It
writes the new file under the compiled file's name with `.update`
appended and renames it into place. The file is an 8-byte header, the
magic number 0x12345678 and the time of the run, followed by one record
of 6,088 bytes per machine, in file order, each beginning with a type
word of 1 [ARC611 `etc.sun4/cm-update-config`, static analysis of
`_main` and `_snarf_configuration`; research survey §35]. Every reader
first checks the times: when `configuration.lisp` exists and is newer
than the compiled file, or the compiled file is missing, it prints a
message that it is updating the compiled database and runs
`CONFIG-FILE-COMPILER -f -c CM-CONFIGURATION-FILE` through the shell.
It then reads the compiled file, refusing a wrong magic number and
warning about a size that is not a whole number of records [ARC611
`etc.sun4/coldboot-paris`, static analysis of `_CMI_load_config_file`,
`_TK_file_is_newer` and `_CMI_read_config_file`].
RN611's way to force a rebuild is to delete the compiled file and run
`cmfinger` as root [RN611 p. 12].

**What each program takes from the CM configuration file.** The
programs' code gives the following [ARC611 `etc.sun4/coldboot-paris`,
`bin.sun4/cmattach`, `bin.sun4/cmlist`, `bin.sun4/cmpowerup`, static
analysis; research survey §29, §35]:

- *Attach* (`cmattach`, CM:init's own attach and the timesharing
  daemon) finds the machine by front-end name and interface, or by name
  with `cmattach -C`, which matches a prefix of the name or the pretty
  name in any case [UG61 pp. 42-43; static analysis of
  `_CMI_get_cm_by_cmname`]. It selects by the configured memory size
  (section 16.3), by FPU code, by the presence of a framebuffer or a
  CMIO controller, and by processor count: it adds up `:sizes` from
  sequencer 0 and accepts a count of 1, 2 or 4 sequencers whose total
  lies in the requested range, 512 to 65,536 processors when the
  request names no size [static analysis of `_translate_bits_to_want`,
  `_attach_if_cm_has_desired_features`,
  `_number_of_uccs_to_meet_processor_count`, `_desired_fpu` and
  `_desired_io`]. It tries the sets aligned to their size, the
  highest-numbered first, and only single sequencers when the requested
  minimum is at most 512, so a request that names no size takes the
  highest-numbered free sequencer alone (section 16.3) [static analysis
  of `_acceptable_ucc_access` and `_uccs_have_enough_processors`;
  research survey §52, finding 7]. UG61 documents an option, `-cm`, that chooses the
  model, CM-2 or CM-200 [UG61 p. 43]; *unknown:* what in the
  configuration it is compared with, which the attach routines read
  here do not show. An exclusive attach writes into the shared record the
  sum of the attached sequencers' configured sizes, the configured
  memory size and the last attached sequencer's control-store size. It
  sets `CMNAME` to the machine's configured name in the attached
  shell's environment [static analysis of
  `_attach_if_cm_has_desired_features`, `_CMI_attach_environment`].
- *Cold boot* takes the Nexus port check, the FPU codes and the
  board-checkout flag (above), and the configured size of the last
  attached sequencer as the processors per sequencer; with the number
  of attached sequencers, that size gives sequencer register 2's two
  size fields (section 10.3). It chooses its first microcode image by
  the CM-200 flag: with the flag set, and the environment variable
  `CM2_UCODE_ONLY` unset, it uses `CM200-UCODE-DIR`, or `CM2-UCODE-DIR`
  with a warning when that entry is missing; without the flag it uses
  `CM2-UCODE-DIR`. When the entry it settles on is missing too, the cold
  boot fails with a message naming it. In its sixth step cold boot
  probes for the CM-200 sequencer (section 16.4), and when the probe
  disagrees with the image loaded it loads the other kind from the
  other directory, again falling back to `CM2-UCODE-DIR` with a
  warning. At the end of a completed cold boot it
  compares three probed values with the configuration, the FPU type,
  the memory size and the processor count, and prints a warning for
  each that differs; nothing else follows from a mismatch [static
  analysis of `__CMI_cold_boot_hardware`, `_CMI_setup_ucc_reg_2`].
- *CM:init* takes the board-checkout flag and the processors per
  sequencer in the same way. It chooses its microcode directory by the
  cold-boot probe's result alone, not by the CM-200 flag [static
  analysis of `_CMI_init_cm_hardware`, `_CMI_init_front_end_software`,
  `_mi_name_init` and `_initialize_trap_handler`].
- *`cmpowerup`* takes the clock code and the CM-200 flag (above).
- *`cmlist`* prints every machine, filtered by FPU type, processor
  count, I/O device, front end or name; it does not check this host
  [static analysis of `_main`].
- *`cmverify`* links the same routines: CM:init, the Nexus port check
  and the microcode-directory lookup [ARC611 `etc.sun4/cmverify`, symbol
  table]. *Unknown:* what its tests take from the configuration.

**Unknowns.** What the Lisp bands and diagnostics take from the file,
among them the keys the C programs never read (`:uccs`,
`:physical-size`, `:cm2`, `:dv-list`, `:vmeio-list`, `:hippi-list`),
and what the System Administrator's Guide says of each key (section 22,
question 29). What uses the stored `:clock-delay`, `:ucc-version` and
I/O values, if anything does; the base tape's programs that the 6.1.1
patch did not replace were not searched for them. What
`cm-config-lookup` does beyond printing a key's value.

## 17. Timesharing

A multi-user partition gives each process a virtual CM slightly smaller than
the physical one. The timesharing executive arbitrates memory, switches the
full CM context between processes and swaps processes to disk, preferably a
DataVault at 25 MB/s [TS90 p. 25].

The design described in OS88 [OS88 pp. 8-10]:

- each user gets a fraction of CM memory but all processors when active;
  context switches are rare because parallel work comes in bursts, so the
  quantum can be about a second;
- a scheduling daemon and user processes share a memory structure with
  flags "inside instruction" and "free to run"; a CM instruction sets
  "inside instruction" and only then checks that it is free to run, which
  avoids a race, clearing the flag again and sleeping until the daemon
  signals it if not; it clears the flag when done, and the daemon never
  takes the CM away mid-instruction [OS88 p. 9];
- because errors surface only when results are read, the daemon checks for
  pending CM errors before switching;
- sequencer state is unloaded and reloaded by the daemon; hardware bounds
  registers keep users in their own memory; I/O completes before a switch.

The SunOS driver adds the mechanism [ARC611 `sys/cm.c`,
`sys/cmioctl.h`]. Only the daemon may suspend or resume a process. To
suspend the active process, the driver:

1. sets the suspend request bit of UCSR0 while the process still runs,
   and waits, up to a timeout the daemon gives, until the microcode
   reports suspending with its micro-address inside the range the daemon
   has declared safe; it stops the sequencer once to confirm both and
   restarts it;
2. unmaps the process's registers, so that its next access blocks in the
   fault handler (section 16.2);
3. reads the output FIFO empty into a queue kept for the process;
4. sets the FIFO-loop request bit; the microcode copies the words left in
   the input FIFO to the output FIFO, and the driver reads them into a
   second queue until the microcode reports looping and both FIFOs are
   empty;
5. clears the request bits and waits for the microcode to report idle.

If the timeout of step 1 runs out first, the driver drops the process as
the active one, marks it with a CM error, unmaps its registers so that
its next access meets the error, wakes it, and fails the daemon's request
with a timeout error; the process stays connected.

These steps save only the words in the two FIFOs, in queues the driver
keeps for the process; nothing in `cm.c` saves the sequencer's registers
or the process's CM memory. OS88 gives the sequencer state to the
timesharing daemon in its 1988 design [OS88 p. 10]. The 1991 microcode
has four routines for time sharing. Two, which only the front end may
call, copy a sequencer's scratch RAM into CM memory and back; a
change-log entry of May 1991 records their addition. The other two save
and restore each processor chip's two flipper registers, cube-control
register and four flags as slices [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/time-sharing-uc.lisp`]. The 6.1.04 image
has all four [ARC611 `microcode-cm2/paris-ucode.mis`]. The 6.1.04
timesharing daemon, `ts-daemon`, links Paris library routines named
after all four. Its debugging information gives each process's page
table a sequencer context, a structure of the 64 ALU registers, the Q
register, the shift register, one more word and MADDR, in that order,
beside fields for the swapped-out scratch RAM and its size and a flag
for a chip-state page. The daemon has routines named for reading and
writing the sequencer context and for copying the scratch RAM to and
from memory, and a flag marking a chip-state staging area busy [ARC611
`etc.sun4/ts-daemon`, symbol table, debugging symbols and strings]. The
microcode's register dump, which the host requests through trap vector
7 (section 8.5), sends the same registers to the output FIFO in the same
order: R0-R63, Q, the shift register, the chip-select word, which by the
routine's comment also holds the I/O select and the odd flip-flop, and
MADDR [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`, trap vector 7 and
DUMP-REGISTERS-SUB]. *Inference,* from the matching order: the
context's extra word is that chip-select word. The daemon also has
routines named for setting a process's memory-address bounds and for
switching a process in and out (`MM_set_proc_maddr_bounds`,
`MM_ProcessSwitchIn`, `MM_ProcessSwitchOut`), and links library routines
named for setting the sequencer's memory-address and scratch-RAM bounds
[ARC611 `etc.sun4/ts-daemon`, symbol table]. *Inference,* from those
names, since no source examined shows the calls: when it switches
processes, the daemon saves and restores each process's sequencer
registers, chip-select word, scratch RAM, and chip flags and flipper
settings, and it sets the incoming process's bounds from its own records
rather than saving and restoring them. *Unknown:* whether the
sequencer's stack and its other registers, such as page mode and trap
enable, are saved.

To resume, the driver puts back the saved output words by writing, for
each, the loop-back macroinstruction IF-TO-OF-SINGLE followed by the word,
so that the microcode returns it to the output FIFO; then it writes the
saved input words to the input FIFO. It assumes room for 500 words when
the input FIFO reports empty and for 240 when it only reports ready. The
daemon tells the driver the microcode version, the entry of
IF-TO-OF-SINGLE and the micro-address range in which a switch is safe.
The driver accepts that request from any process connected to the
interface, while it accepts suspend and resume only from the daemon;
*inference:* a user process could change the information the switch
relies on.

The microcode answers through its 3-bit time-sharing register. It loads
1 (idle) or 0 while it waits in the dispatch cycle; 6 (suspending) while
the host empties the output FIFO and, after the host's FIFO-loop request,
while it copies the input FIFO's remaining words to the output FIFO; and
7 (looping) while it waits for the host to release it, after which it
checks that both FIFOs are empty and returns to the dispatch cycle. Bits
1:0 are the reply the host reads, and bit 2 chooses which request bit
branch condition 14 tests [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`; SEQSCH sheet 4]
(companion section 2.10).

User processes reach the daemon over local sockets, with requests addressed
to a memory manager, an I/O manager, a process manager, an administrative
handler and a socket manager [ARC611 `include/timeshare.h`]. `cmps` reports
each timeshared process's CM memory in 1,024-bit pages [UG61 p. 68], and the
daemon's header gives its memory manager a page size of 1,024 [ARC611
`include/timeshare.h`]; *inference:* the two are the same unit. The
timesharing daemon's accounting record (CMTS_ACCT) supports it: it gives a
timeshared process's largest size in pages of 1 Kbit [ARC611
`include/cmacct.h`]. Programs run under timesharing must use the timesharing
system's microcode, and the system cold boots for every program
[UG61 pp. 38, 72]. *Unknown:* what that cold boot does to the state of the
other timeshared programs on the same sequencer. The user's guide does not say,
and the daemon's header names no cold-boot request [UG61 p. 72; ARC611
`include/timeshare.h`]; reading the daemon itself, ARC611
`etc.sun4/ts-daemon`, would settle it. The user's guide, in its chapter on
the Lisp environment, says that in general a *Lisp program keeping to
documented Paris meets no timesharing restrictions [UG61 p. 185].

## 18. Diagnostics

CM software includes a complete diagnostic set [TS90 p. 28]. The
administrator's verifier `cmverify` runs seven groups of tests
[RN611 pp. 30-31]:

- a report of boards signalling thermal warnings, off by default;
- a test of the sequencer's scratch RAM (IMP memory) through the same
  mechanisms Paris and the CM Fortran run-time system use to download and
  run IMPs;
- a timer-trap test, which looks for a failure mode of a sequencer branch
  condition that the diagnostics often miss;
- basic routing at VP ratios from 1 to 256 and varied geometries, with and
  without combining;
- an indirect-addressing test, which uses the Paris instruction
  CM_aset32_shared_2L;
- router verifiers at levels 1 to 4 (level 2 by default; level 4 takes
  hours);
- a final scan of CM memory for single-bit ECC errors.

Its sample output reports the physical processor count, the chip types, the
CM physical memory limit, the FPU type and a calibrated CM clock speed
[RN611 p. 31]. Other diagnostic programs named there include `vbutil`,
`bbutil`, `new-test-nexus`, `test-uc` and `hardware-test-complete`
[RN611 p. 32].

The thermal-warning report is `cmverify`'s option `-H`, and the sample
run of its manual page uses it: on a timeshared 2,048-processor
partition every group reports 0 errors [ARC611
`man/CMOST/man8/cmverify.8`]. The check, `_check_for_hot_boards`,
calls `_CMI_do_for_each_ucc`, `__CMI_read_nexus_reg3` and
`__CMI_read_matrix_board_status_register` [ARC611 `etc.sun4/cmverify`,
static analysis]. In runs of the 6.1.04 software on cm2, at 8,192 and
16,384 processors on one sequencer, each board's status register is
read in turn, at chip select 0x1000 plus 32 times the board, from board
0 to the last; *inference,* from the check's calls and the order of the
runs' output: these reads are the check's. They leave the chip-select
register naming the last board's register 0, to which the LOADIs that
follow are addressed until a routine loads the register again (section
5.8; research survey §56, findings 3 and 5).

`cmverify` measures the clock speed in its routine
`_CMI_calibrate_cm_timer`. The routine reads the front end's time of
day, starts the CM timer, sleeps for 2 seconds, stops the timer and
reads the time of day again. It divides the timer's count by the
elapsed front-end time and rounds the result to the nearest 0.5 MHz
[ARC611 `etc.sun4/cmverify`, static analysis; research survey §54].
The routine is the Paris library's, so every program that attaches
calibrates the same way [ARC611 `lib.sun4/libparis2-6104.a`,
`lib.sun4/libparis.so.6104.0`, strings]. The CM timer is a microcode
routine that runs the performance monitor (section 9.4) in its
real-time counting mode [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/timer-uc.lisp`, `common-macros.lisp`],
so the reported speed is the real-time count rate as the front end's
clock measures it.

The sample run's 7.00 MHz [RN611 p. 31] thus shows that machine's
real-time count advancing 6.75 to 7.25 million times a second, as its
front end's clock measured it. RN611 does not give that machine's
clock, which the Nexus offers at 7, 8 or 8.5 MHz on a CM-2 (section
9.1). Whatever the clock, the reading rules out a count every 500 ns,
about 2 million a second, and a count on every high-speed tick, 28
million or more. *Inference:* if the machine ran at 7 MHz, the reading
fits one count per CM clock period of 4 ticks (section 9.1). The CM
user's guide prints, in a CM Fortran timing example, an unrounded CM
speed of 7.04633 MHz [UG61 p. 104]. The 6.1.04 library prints two
decimals, so another routine printed it, and which one is unknown;
*inference:* if it computed the figure the same way, it is a second
reading of about 7 million counts a second (research survey §54,
addendum).

A front end whose clock is being adjusted while the routine runs reads
a wrong speed. Under QEMU, a calibration made while SunOS 4.1.4 was
running its clock 10% fast reported 6.50 MHz for a 7 MHz count.
*Inference:* the adjustment is SunOS's first resynchronization with
the time-of-day chip after boot, the only one
with anything to correct under QEMU, where the chip keeps the
emulator's virtual time; on a real front end the chip and the clock
drift apart, so any resynchronization can adjust the clock (research
survey §54).

`cmverify` reports the processor chips as Alpha chips only, or as any one or
mix of three kinds; its manual page shows a machine with "Eunuch and Boxer
chips" [ARC611 `etc.sun4/cmverify`, strings; `man/CMOST/man8/cmverify.8`;
RN611 p. 31]. BETA gives the Beta's serial number as 1, bit 0 set [BETA
p. 16], and TMC's software calls the chip that reads serial number 1
"eunuch" [ARC61 tape 2, cm-optional `defs/beta/f6101/router-memory.lisp`];
this manual calls that kind the Beta, and the other two the Boxer and the
Stud. "The Beta chip" still means any CM-2 processor chip, of whichever
kind. The software records the three kinds with the design's name for the
Beta and the makers' names for the others, the VTI "boxer" and the LSI
"stud", and gives the Beta a smaller router than the other two (section
21) [ARC61 tape 2, cm-optional `defs/beta/f6101/constant.lisp`]. Each chip
reports its kind in the 4-bit read-only serial-number field of its RUG
status register: 1 for the Beta, 2 for a Boxer and 4 for a Stud
[`router-memory.lisp`]. *Inference:* the field gives each kind a bit of
its own. The router initialization reads the field from every chip and
tests the values 1, 2 and 4, so that the microcode can adapt router
settings chip by chip; it notes that the distinction that matters is
whether a chip is a Beta [ARC61 tape 2, cm-optional
`paris/hardware/router/f6102/router-uc.lisp`]. The microcode also works
around errata of the Boxer chip, among them a router parity error
reported on the wrong cycle (same source). *Note:*
`constant.lisp` documents a serial-number variable as 0 for the Alpha, 1
the "beta eunuch", 2 Boxer and 3 Stud, which differs from the field's value
for the Stud (research survey §19). *Note:* the same file documents a
chip-version variable, default `:BETA`, whose three kinds are `:EUNUCH`,
`:STUD` and `:BETA`, so TMC's own `:BETA` keyword names a kind other than
the one this manual calls the Beta, *probably* the Boxer, whose seven
router buffers are the count BETA describes [BETA p. 21]; no code in the
tape 2 sources reads the variable, so which chip the keyword means is open
(research survey §72).

The CMSS 6.1 tape 2 holds the diagnostics' Lisp sources and compiled files:
sequencer tests that force traps and parity errors and check the status
registers, component tests of the router's parts (injector, heart, match and
function boxes, ejector, message parity), and a test of the processor chips'
global signal [ARC61 tape 2, cm-optional `diagnostics/`,
`hardware/diagnostics/`]. Their expected values are the evidence for the
trap behavior of section 8.5 and the router behavior of section 7.2
(research survey §16).

`cmverify` is a self-checking program written by TMC to exercise exactly the
hardware an emulator must reproduce, which makes it a natural conformance
test.

## 19. Paris

### 19.1 What Paris is

Paris (PARallel Instruction Set) is the CM-2's lowest-level general
programming interface and the base for the high-level languages. It is a
library of functions, macros and variables with Fortran, C and Lisp bindings
that are functionally identical [TS90 p. 79]. Paris operations are
implemented by the front-end library and the sequencer microcode. The
*Paris Reference Manual* defines every operation, with the virtual-machine
model, data and operation formats, and a dictionary of all instructions
[PARIS60 chs. 2-5, 9].

### 19.2 The virtual machine

[TS90 pp. 79-83]:

- **Virtual processor sets.** A program creates VP sets, one VP per data
  element. A VP set's size is fixed at creation and must be a multiple of the
  number of physical processors. Many VP sets can exist; one is **current**
  and executes instructions.
- **Geometry.** A VP set's NEWS grid organization, 1 to 31 dimensions. The
  geometry can change while the size stays fixed.
- **VP ratio.** VPs per physical processor; Paris spreads a VP set as evenly
  as possible.
- **Fields.** Memory is allocated per VP set in fields: a number of
  consecutive bits at the same address in every VP. **Heap fields** can be
  freed in any order, and the heap is compressed automatically unless a
  program turns that off [PARIS60 p. 47]; **stack fields** must be freed in
  reverse order and are cheaper.
- **Addresses.** Every VP has a send address (for general communication) and
  a NEWS address (its grid coordinates), unique within its VP set.
- **Flags.** Each VP has one-bit flags (carry, overflow, test, context).
  Most instructions are conditional on the context flag; a few, including
  those that change the context flag, are unconditional.

A single global stack pointer lets part of each processor's memory be used
as a stack for compiled languages: push-space allocates stack space by
moving the pointer and checks for overflow, and pop-and-discard frees it
[TS87 p. 23]. Most Paris 6.1 instructions take temporary space on this
stack, a constant amount, an amount proportional to the VP ratio or an
unbounded amount; gets, scans, ranks and some sends can exhaust it
[PARIS60 pp. 706-707]. The field table describing all allocated fields lives
in the user process on the front end, and the sequencer caches some
information about the fields used most recently [OS88 p. 8].

### 19.3 How Paris maps onto the hardware

Each physical processor holds the fields of all its VPs at strided
addresses. Allocating a field, on the stack or on the heap, reserves one
block of the field's length times the current VP ratio and sets the
field's VP increment to its length, so the VPs' copies of a field lie
side by side, one field length apart; a physical field, one copy per
processor, gets an increment of 0 [ARC61 tape 2, cm-optional
`paris/vp/f6001/vp-mechanism.lisp`]. Paris keeps the strides in the
sequencer's increment registers
%I1-%I4 and the VP count in %V, and keeps each VP's flags in memory at
addresses held in the flag base registers, with flag strides for VP
looping [IMP pp. 8, 22]. The 1991 microcode's general VP loop counts down
from the VP-ratio register; for each VP it loads that VP's flags from
memory, runs the body of the instruction, stores the flags back, and adds
each operand's stride and the flag strides to the addresses; at the end it
restores the address registers [ARC61 tape 2, cm-optional
`paris/hardware/mechanisms/f6101/new-vp-uc.lisp`]. The front end
remembers the four strides it last loaded. Its general loader loads all
four every time, but the loaders used by the newer floating-point code
reload only those that changed [same directory, `new-vp.lisp`]. IMPs must
leave the increment registers as they found them, because Paris expects
them preserved from one instruction to the next [IMP p. 22]. Within the body, an
instruction loads the current VP's context bit into a hardware flag and
runs the bit-serial loop [TS90 p. 91; IMP pp. 18-19]. The router's VP
support and the FPU pipeline across VPs reduce the cost of this loop for
communication and floating point [TS90 pp. 94, 96].

### 19.4 The instruction set

Paris operation names carry a type prefix and addressing-mode suffixes; for
example CM_s_add_constant_2_1L is signed add immediate, two-address
[TS90 p. 83]. The groups [TS90 pp. 84-87]:

- VP set, geometry and field management;
- arithmetic (add, subtract, multiply, divide, max, min, floor, ceiling,
  truncate, round, mod, rem, comparisons, abs, negate, signum, power, random,
  shifts, scale), transcendental functions, and compound floating-point
  operations (multiply-add and similar);
- the ten nontrivial bitwise Boolean operations plus not, move,
  move-reversed, swap and latch-leds;
- **send** and **get** through the router, with combining variants for
  overwrite, logical AND/IOR/XOR, signed and unsigned integer add, multiply,
  max and min, floating and complex add and multiply, and floating max and
  min;
- **send-to-news** and **get-from-news** along grid axes;
- **scan**, **global**, **reduce**, **spread** and **multispread** with the
  same combiners;
- front-end transfers: read-from-processor and write-to-processor, and
  whole-array read-news-array and write-news-array.

Signed and unsigned integer arithmetic wraps around: on overflow the
destination keeps the low-order bits of the true result and the overflow
flag is set, and an unsigned operation that does not overflow clears the
flag [PARIS60 p. 34]. *Note:* for a signed operation that does not
overflow, the manual disagrees with itself: its introduction leaves the
flag unchanged [PARIS60 p. 34], while the entry for signed add clears it
[PARIS60 p. 105], and the Paris 6.1 release notes say that every 6.x
integer operation clears it, apart from a few exceptions that the
dictionary entries note [PARIS60 p. 708].

The 6.1 release notes also state limits of the implementation
[PARIS60 pp. 704-705]. A field may be at most 65,535 bits long, so on
machines with 256K or 1M bits per processor a single field cannot take
all the free memory. Most length arguments reach the microcode as their
low 12 bits, which limits addition, subtraction and the bitwise
operations to 4,095-bit operands, a restriction in place since Paris 5.2;
move, swap and the read- and write-processor operations take 16-bit
lengths. Multiplication, division and other operations that use scratch
memory are generally limited to 255 bits.

### 19.5 Floating-point semantics

A Paris floating-point field is described by its address a, a
significand length s and an exponent length e. The significand fills bits
a to a + s - 1, least significant first, with a hidden leading 1 unless
the exponent is all zeros; the exponent, in excess-(2^(e-1) - 1) form,
fills the next e bits; and the sign bit comes last, at a + s + e. With
s = 23 and e = 8 the field is IEEE single precision, and with s = 52 and
e = 11 IEEE double precision [PARIS60 p. 35]. The three releases read
describe the arithmetic as follows.

**Paris 5.1** did not fully implement IEEE floating point: the five IEEE
flags were not supported, denormalized numbers were not supported,
infinities and NaNs were only partly supported, division by zero set the
integer test and overflow flags, floating overflow set the integer
overflow flag, and underflow produced zero silently. The value stored on
overflow depended on the floating-point hardware installed: 0.0, a quiet
NaN, or the IEEE biased result [PRN51 p. 14]. The WTL3132's own
deviations (section 6.3) explain part of this.

**Paris 6.0.** The reference manual describes IEEE formats without
denormalized results, NaNs, other rounding modes or the full set of
exceptions and flags, and adds that rounding is correct "in all cases"
[PARIS60 p. 35].

**Paris 6.1.** The release notes repeat the 5.1 limits for every 6.x
floating-point instruction; on overflow a machine with 64-bit FPAs stores
the IEEE biased result, and other machines 0.0 or a quiet NaN [PARIS60
p. 707]. They also qualify the accuracy. With 64-bit FPAs or with none,
every operation is accurate and, where IEEE defines the result,
compliant. On a CM-2 with 32-bit FPAs, single-precision divide and square
root are not IEEE compliant and single-precision sine and cosine are off
by one or two bits, a permanent restriction of the chip; a program that
needs better can use double precision, or clear a run-time variable named
for the WTL3132 around the call so that Paris leaves the FPA out [PARIS60
p. 702].

*Note:* for those operations the 6.1 notes contradict the 6.0 manual's
correct rounding "in all cases"; the WTL3132 data sheet's divide sequence
gives about 22 bits [WTL3132 p. 41]. *Unknown:* whether Paris uses the
WTL3132's multiply-accumulate, which skips the intermediate rounding
[WTL3132 p. 43].

**Without FPUs.** TMC's source of the bit-serial floating point that
runs when a machine has no FPUs survives on tape 2, and the 6.1.04
image is compiled from it unchanged (research survey §18.2-18.3)
[ARC61 tape 2, cm-optional
`paris/hardware/fp/beta/f6101/beta-float-ops.lisp`]. Its routines take
the significand and exponent lengths as arguments, so one routine
serves single and double precision. Read from that file:

- The multiply and the divide round by adding the first discarded bit
  of the result to the kept bits, with no sticky bit; the comment calls
  it fast rounding. An exact tie therefore rounds up, where IEEE rounds
  it to the even neighbour
  [ARC61 tape 2,
  `beta-float-ops.lisp`, ROUND-RESULT-AND-MOVE-WITH-OVERFLOW-CORRECTION-INTERNAL].
- The add rounds to nearest even: it adds one when the guard bit is set
  and either the last kept bit or the sticky bit is
  [ARC61 tape 2,
  `beta-float-ops.lisp`, ROUND-LARGEST-FIELD]. *Inference:* its alignment, which shifts the
  smaller significand in passes of 1, 2, 4, ... places, leaves one bit
  per pass out of the sticky bit, the bit just above the ones the pass
  scans, so a sum just above a tie can round down. The scan and move
  macros it calls are defined in no recovered source, so how many bits
  the scan covers and which bit the move reads first are a reading of
  their arguments (research survey §66, finding 3)
  [ARC61 tape 2,
  `beta-float-ops.lisp`, UNSIGNED-SHIFT-RIGHT-WITH-STICKY-BIT-COMPUTED].
- The divide tests for zero operands first. A zero dividend leaves the
  zero result in place; a zero divisor clears the result to a zero
  whose sign is the exclusive OR of the operands' signs and sets the
  overflow flag. x / 0 and 0 / 0 therefore give a signed zero, not an
  infinity or a NaN [ARC61 tape 2,
  `beta-float-ops.lisp`, IF-ZERO-OPERANDS-CLEAR-RESULTS-INTERNAL,
  PHYSICAL-FLOAT-DIVIDE].
- An overflowing result becomes an infinity and an underflowing one
  zero [ARC61 tape 2,
  `beta-float-ops.lisp`, SET-TO-INFINITY-IF-OVERFLOW,
  CLEAR-IF-UNDERFLOW-IN-THE-EXPONENT].

*Note:* the multiply's tie rule contradicts the 6.1 notes' sentence
that without FPAs every operation is accurate and, where IEEE defines
the result, compliant, and so, by the inference above, does the add.
The infinity on overflow contradicts the notes' 0.0 or quiet NaN for
machines without 64-bit FPAs [PARIS60 p. 707]. The zeros from a
division by zero and from underflow fit the limits the notes list.

### 19.6 Safety checking and simulators

Paris can run with run-time safety checking on or off. Checking catches
field IDs that are invalid or outside the current VP set and lengths
longer than their fields, and stops the program [UG61 pp. 113-114]. A program
turns it on or off with a Paris instruction, and the `cmsetsafety`
command does the same for programs run from a `cmattach` subshell, where
it starts off [UG61 pp. 114-115]. Setting the environment variable
CM_DEFAULT_SAFETY to on enables checking by default for all CM programs,
batch requests included [UG61 p. 115]; it then overrides `cmsetsafety`,
which also has no effect on a program attached automatically
[RN611 p. 13]. TMC supplied simulators for debugging without CM hardware
[TS87 p. 29], but in Paris 5.1 the C/Paris simulator worked only in
back-compatibility mode, so there was no working C/Paris simulator for the
Sun front end [PRN51 p. 19], and C* did not work with the Paris simulator
in Paris 5.0 to 5.1 [PRN51 p. 16].

## 20. Languages

CMOST supports three data-parallel languages [TS90 p. 31]:

- **CM Fortran** implements the Fortran 90 array features directly
  [TS90 pp. 31, 35]. Its original implementation compiled to Paris (the
  fieldwise model); the slicewise implementation treats each node's FPU as
  the processor, stores numbers in 32-bit words, and compiles through PEAC to
  CMIS microcode loaded at run time [P818]. The User's Guide describes the
  slicewise compiler as optimized for machines with a 64-bit floating-point
  accelerator [UG61 p. 82]. The convolution compiler for
  stencil computations reached 10 GFLOPS by generating register-access
  patterns that run under fixed hand-written microcode loops [TGF pp. 1, 4].
- **C\*** extends C with a parallel data type and shapes [TS90 pp. 31, 43].
- **\*Lisp** extends Common Lisp with parallel variables; it is used for
  symbolic and numeric work [TS90 pp. 31, 49]. *Lisp also has a software
  simulator that runs entirely on the front end [UG61 pp. 83, 158].

The compilers for these languages, except slicewise CM Fortran, emit
direct calls to Paris [UG61 p. 82].

Libraries include the CM Scientific Software Library (CMSSL) [TS90 p. 59]
and visualization software for the framebuffer and X11 [TS90 p. 69]. The
CMSSL IMP library is one of the standard libraries loaded at Paris
initialization [ARC611 `cmss-imp-library-list`].

---

# Part V. Variants, open questions and references

## 21. Variants and revisions

The sources describe several hardware and software variants. An emulator
configuration must name which one it models.

| Dimension | Variants | Source |
|---|---|---|
| Machine | CM-2 (16K, 32K, 64K PEs); CM-2a (4K, 8K PEs); CM-200 (faster clock, separate microcode) | [TS90 p. 12; RN611 pp. 12, 17] |
| CM clock | 7 MHz (CM-2); 8 or 10 MHz (CM-200), with matching bus speed codes; the rev 3 Nexus also offers 8 and 8.5 MHz on a CM-2 and 10.5 MHz on a CM-200, and an external clock (section 9.1) | [RN611 p. 12; ARC611 cm-required `patch/paris/f6104/nexus-clock-patch.lisp`] |
| Microcontroller | an earlier "alpha" microcontroller and the "rev 4" microcontroller described by the surviving assembler; a later sequencer change ("ECO") adds STATIC-FPARG-INSTR, which the loader probes for at boot and, finding it, treats as a CM-200 sequencer (companion section 3.12) | [rev-4-uwdefs; ARC611 `etc.sun4/coldboot-paris`, static analysis and strings] |
| FEBI | Sun VME FEBI Rev 2 (1988); VAXBI "BIBI" Rev 5 (1990); Symbolics FEBI | [ARC611 `sys/cmreg.h`; TS87 pp. 30-31] |
| Nexus | Rev 2 Nexus boards double the refresh overhead to 7% [IMP p. 19], and a comment in TMC's Nexus diagnostic calls a read of their register 3 destructive, so its type check reads register 3 only on a board the configuration gives as rev 3 (the comment is the only source; *unknown:* what the read destroys); the rev 3 Nexus has the registers of section 3.3; a single-channel Nexus has a different register 3 | [IMP p. 19; ARC61 tape 2, cm-optional `hardware/nexus/diagnostics/f6100/test-rev-3-nexus.lisp`, `determine-nexus-type`; `test-s-c-nexus.lisp`] |
| Processor chip | the Beta (5 router buffer rows, 4 injectors, 4 combining rows, 6 match boxes), the VTI "Boxer" and the LSI "Stud" (7, 6, 6 and 15); each chip reports its kind in a read-only status field, 1 for the Beta, and a machine may mix kinds (section 18). *Inference:* the Beta kind is the first silicon of the Beta design, and VTI and LSI are the foundries VLSI Technology and LSI Logic | [ARC61 tape 2, cm-optional `defs/beta/f6101/constant.lisp`, `paris/hardware/router/f6102/router-uc.lisp`; BETA p. 16] |
| SPRINT | transposers A-C; D on later revisions (FPALG plans four, HA88 describes three; section 6.2) | [CMIS pp. 8-9; FPALG p. 5; HA88 p. 11] |
| FPU | none, WTL3132 (single), WTL3164 (double) | [CMIS p. 9] |
| Memory per PE | 64 Kbit, 256 Kbit, 1 Mbit, from 256K-, 1M- and 4M-bit DRAMs (section 5.1), each addressed by its own memory-size code (section 5.3); DRAM pages of 256, 512 and 1,024 consecutive addresses, the first and last IMP's figures (*inference,* section 5.4) | [TS87 p. 24; CMIS p. 7; IMP p. 19; TS90 p. 12; PARIS60 pp. 700-701; section 5.3] |
| MADDR line 18 under the 256K code | address bit 18 or bit 9; TMC's 1991 test accepts either (*inference:* only bit 9 suits a machine with memories of both larger sizes, and the two are versions before and after a sequencer change, section 5.3) | [ARC61 tape 2, cm-optional `diagnostics/microcontroller/f6100/uc-maddr.sbin4`, `boot/beta/f6101/init.lisp`] |
| Front end | Sun-4 (VME, SunOS 4.1.1/4.1.2), including the sun4m Sun 4/600 (SunOS 4.1.2 driver files only), VAX (VAXBI, ULTRIX 4.2), Symbolics 3600 (1987 only) | [TS90 p. 21; RN611 pp. 3, 13; S4MPG pp. 1-2; TS87 p. 28; ARC612 `sys/`] |
| Microcode | version 6104 in CMOST 6.1.1 and 6.1.2, separate CM-2 and CM-200 images; the 6.1.1 microcode fixed CM-200-specific timing problems | [UG61 p. 37; ARC611; ARC612; RN611 p. 17] |

The FEBI header also mentions a status register used only with the CM-1
[ARC611 `sys/cmreg.h`], so the same front-end hardware and driver served
more than one machine generation.

## 22. Open questions

These are the gaps that matter for a faithful emulator, with the most
promising lead for each.

| # | Question | Lead |
|---:|---|---|
| 1 | Microword bits whose purpose is still open: spare bit 124, which the macro ALU-SIMP sets on ALU constants from 64000 to 65534 and which nothing found in the 1987 drawings, the 1991 microcode or the runtime reads (section 8.3); whether later boards use bits 110 and 124, which reach only the parity check on the 1987 board (section 8.3); what STATIC-FPARG-INSTR (bit 89) does on the sequencers that have it, beyond the run-time test that probes for it (companion section 3.12); in the March 1987 microcontroller definition bit 89 stretched the high phase of the clock sent to the CM [DEF5 pp. 8-10] | drawings of a later or a CM-200 sequencer board; the C libraries `libparis.so.6104.0` and `libparis2-6104.a`, whose loader functions match cold boot's by name and were not decompiled (research survey §30, finding 9); the microcode that would use bit 89 under a `:SEQ-CM3` configuration |
| 3 | Beta chip: the specification gives the opcode numbers, the instruction-bit layout of every cycle, the truth-table index order, `bsel`, `cube`, `edge`, READ, the RUG registers and the flipper [BETA], and the 1991 definitions agree with it in the opcodes, field layouts, flag numbers, RUG register map, flipper control bits, ECC code, cube encodings and pinout, while their table of named flipper settings gives seven names other permutations and their RUG field sizes follow the Beta kind's router (5 buffers, 4 injectors, 4 combining buffers) where BETA's comments give 7 and 6 (sections 4.3, 7.3; research survey §19). Still open: whether the chips that ran the 1991 microcode follow revision 139 of January 1987 in every detail, among them how they treat the must-be-0 instruction bits that 73 words of the 1991 microcode set (section 4.3); which ECC check bits are inverted, which BETA's table and its note give differently and the 1991 model takes from the table (section 5.5) | the handwritten Beta chip checkout notebook (research survey §14); the chip diagnostics |
| 4 | Router: the fields, message format, buffer counts, injector order, desperation routing, combining functions and ejector of the CM-2 router are known from the 1991 software; the polarity of empty-p, three of the address checker's actions and the match boxes' numbering from TMC's diagnostics and definitions; how the 1991 backward pass replays each petit cycle's registers from the 1991 software; the heart's decision rule, its forward and backward data paths, the column modes the `cycle` values select and the coverage of message parity are inferred from the 1991 decision table, the outputs TMC's heart diagnostic records and the 1991 schedule, the first three reproducing every recorded value; and the ejector's three ROUTE-clocked latches, the old deliver-p a latch deliver presents and a parity check of the checker's second latch alone are inferred from the 1991 and SPRINT send schedules and TMC's ejector, function-box and message-parity diagnostics (section 7.2; research survey §§40, 40.1, 48, 49). Still open: what the selection table beside the decision table describes; what `xor` does; where deliver-p acts on the ejector's latches, whether a backward ROUTE moves them and whether the route bus needs time after a ROUTE, as a comment in SPRINT's send suggests; whether latch deliver also loads empty-p, as TMC's snarfifier diagnostic says; whether ROUTE loads the request register [BETA p. 15]; the heart's backward entry from the buffers, fan-out and output, and which registers the chips' mapping of replies to processors uses, which the switch tests do not exercise and whose entry and output timing TMC's buffer schedules fix by inference only (research survey §59); whether a backward ROUTE heeds the column modes the previous ROUTE's `cycle` selects, which no 1991 get's replies depend on; which backward use of message-parity codes 1 and 2 the chips follow, where TMC's backward router diagnostic and its 1991 backward microcode disagree and which no 1991 routine exercises; whether CUBE<3> of the parity command does anything to the router, which SPRINT's overwrite send sets as its own post-add bit (research survey §51); the order in which three or more messages for one address combine | the compiled router test generators, message-level simulator and trace checkers on CMSS 6.1 tape 2 (`diagnostics/router/beta/f6102/nrt-*`; `simulate-trace`, whose trace checkers may show which empty-p TMC paired with a petit cycle's requests; `extended-tests`, whose recorded router-register traces a model could be compared with), which hold no gate-level model of the router (research survey §49, finding 8); TMC's backward router, ejector, grant and function-box diagnostics run against a model of the chip; the 1991 send and get run against a model, for the fan-out, the mapping of replies and latch deliver; US 4,984,235 [P235]; `cmverify` router verifiers |
| 6 | Nexus and FEBI details that the software does not show (sections 3.3, 10.2): HBUS and GBUS cycle and acknowledge timing, the unit of the FEBI's time limit and what its asynchronous mode changes; what a read of an empty output FIFO does at the Nexus or the FEBI (section 12.1); which conditions disable the HBUS under disable-HBUS-on-error and what enables it again; whether the CM-exception latch, like the FIFO latches, stays set while the exception lasts; the width of the interrupt acknowledge; the Nexus's logic for a host's read without the direct bit, which by inference returns the word of the sequencer its quarter tag names (section 3.3; research survey §52, finding 16), and which member answers a register read without it; what a disabled GBUS drives; whether the access field written with R0 bit 30 ends as written or clear, where one recovery path of the driver expects the first and only the name of a Nexus diagnostic routine suggests the second; what a write of R3 bit 31 as 1 does with the NVRAM's write enable clear; Nexus R3 bits 30:17 and R2 bits 15:9; what a UCSR2 read returns on a CM-2; whether output-FIFO reads or other sequencer register accesses set HBUS dirty, which by inference follows FIFO use; whether a 32-bit write to HSTAT, UCSR1 or UCSR2, or a 16-bit access to another register, sets the access error; the contents of the Nexus and sequencer EEPROMs, and what sequencer register 3 holds after power-up (section 10.3) | a VMEFEBI or Nexus drawing; the sequencer PAL equations, the QTR PAL's (SEQSCH sheet 34, U177) among them; a dump of a machine's EEPROMs and a read of its sequencers' register 3 |
| 8 | WTL3164 arithmetic details. Weitek's data sheet settles the encodings, the pipeline, the status registers and codes, the IEEE corner cases and the divide timing, and TMC's code, counted cycle by cycle, shows the boards using that timing at its limit (section 6.3; research survey §§57, 62.1). Open: what an enabled overflow delivers, where the Paris release notes and the data sheet disagree about the chip, Paris storing its result untouched (research survey §62.2); whether a NaN operand also raises invalid, on which the data sheet's passages differ; the sign and flags of fast mode's underflowed zero; the value of an out-of-range conversion to integer; what the inexact enable changes; and whether the boards stall the chip in a word without a dynamic part that another such word follows, the code showing that they do not before a dynamic word (research survey §62.1) | TMC's trap handlers; a measurement of the chip's enabled-overflow result; the logic of a board with WTL3164s |
| 9 | Global result path: the chip's global bit, the sequencer's path and the saved-global timing are known, and the 1991 microcode builds scans from hardware that also serves routing and NEWS (sections 7.5, 7.6). Still open: how the chips' global pins, which are also their I/O lines (section 11.1), are joined on the boards; how the sequencer combines its two backplane global lines; the Nexus's combining logic and whether partitioning changes it; how many ticks the global line needs, given 11-tick words before SAVE-GLOBAL in the Paris microcode and 9 in one IMP routine | a Nexus drawing; a processor-board drawing; the SHIFTC PAL equations |
| 10 | I/O controller and framebuffer programming. For the CMIOC, the commands, registers and order of a transfer are unread. For the framebuffer, the 1991 software gives the registers, the register protocol and the transfer loops, in which every chip of the machine drives its I/O pin during a write and only WRITE-BLOCK-A or -B names the wedge (section 11.3). The sequencer drawing shows four A and B lines beside the processor-board selects, by inference the bank lines (section 11.1), and the live library and diagnostics support a stepping rule for START-ADDRESS, WIDTH and OFFSET, a one-deep read pipe and 0xFFFF for a read at an empty slot, each an inference (research survey §67). Still open: which code asserts which bank line and where the gating happens; what IO READY A and B name; when within a word the board drives the lines and when it drops I/O ready during a run; whether the first READ-REG loads register 0x30; the address past the end of video memory; the meaning of the scan-line tags and the special-8 and wide modes; the sync generator's part and horizontal units; the C library's configuration and allocation code (research survey §67, "What remains open") | P105; the PAL equations of SEQSCH sheet 33; a framebuffer drawing; the CMIOC microcode, `vmeio612` sources; TMC's framebuffer diagnostics (ARC61 tape 2, cm-optional `diagnostics/framebuffer/f6102/`) run against a model as an oracle |
| 13 | Sequencer traps: the sources and outputs of the trap logic, the vectors (0 the Nexus error line, by inference the composite error; 3 forced trap, 4-7 front-end), the gating of host and parity traps and the 18-bit trap address are known, and the forced trap's lack of gating is a strong inference (section 8.5; companion section 4.7). Still open: the PAL equations, and with them the priority among simultaneous sources; whether vectors 1 and 2 are ever produced; whether the CM and I/O error masks gate traps; whether every taken trap disables further traps. The March 1987 microcontroller definition put the vectors at hex 100-107, vectors 0-7 numbered as in 1991, in priority order, the composite error first, and had vectors 0 and 3 clear RUN and the trap enable while host traps changed neither [DEF5 p. 18]; whether the 1991 boards keep that rule is open | a PAL fuse map or a later schematic revision; diagnostics that force two errors at once |
| 14 | Sequencer behavior set by PALs other than the trap logic: the ALU's shift ends (a down shift is inferred to fill with 0; the up-shift fill, whether Q rotates and whether Q's end bit feeds the register file's shift end are unknown; the register file does not rotate; in the March 1987 design neither rotates, its shifts having become plain shifts in February 1987 [DEF5 p. 20]), the input FIFO's refill timing (TMC's 1991 test shows the prefetch itself, section 12.1), whether the opcode PAL alters the opcode on a bounds error, what the MADDR PALs drive under memory-size code 3, which the loader never writes, the equations of the page comparison; those of the flag PAL U186, whose outputs leave for the backplane and, by inference, come back through the Nexus as branch conditions 6 and 7, and of the PAL that writes the output FIFO, which TMC's 1991 tests expect to keep a word pushed while the FIFO is full; and those of the bound-check PAL U292, which decodes the load-MADDR field into the checkers' carry and signed-compare inputs, so it sets each bound's edge rule for each load-MADDR code: the 1991 documentation gives the rule for MADDR loads only (question 21) (sections 5.3, 5.4, 5.6, 8.3, 10.2, 10.3; companion sections 2.3, 2.6, 2.8, 2.10, 3.4) | PAL fuse maps; microcode that relies on a shift fill; `cmverify` |
| 15 | Chip selection: the microcode names a chip in the sequencer's chip-select register before a READ or a LOADI (sections 4.3, 5.7), adding a physical chip offset kept in scratch RAM. The register has 13 bits by the sequencer documentation and by the sequencer board's I/O-control sheet, which latches bits 12 and 7:0 in a register and forms bits 11:8 in the CHIPSEL PAL; the block diagram draws 12. The board decodes bits 8:5 into 16 board selects, and its transceiver sheet drives bits 4:0 to the processor boards as a chip address, bits 8:5 as a board address and bit 12 as REG0 (section 5.8). The 1991 host code sets bit 12 to reach a board's own registers, the matrix RUG (section 5.8). Y-bus bits 11:8 enter the CHIPSEL PAL with UC ID and the board configuration, register 2's bits 1:0 and 6:5, which the 1991 loader writes to each sequencer as its number and the processors configured per sequencer (section 10.3); a delayed copy of bits 11:8 enters the QTR PAL, whose output QTR the output FIFO stores with each word and which drives lines towards the Nexus with the oldest word's QTR among its inputs (sections 3.3, 5.8); the drawings do not give either PAL's equations (section 5.8; research survey §52, findings 17, 19 and 21). Still open: how the processor boards decode these lines into each chip's LED-CS pin, which the chip samples as its chip select in READ, LOADI and RUG cycles (section 11.4), and into the matrix RUG; what bits 11:9 select through those PALs; whether some value selects every chip, or none; how the decoding differs between board revisions; and which member of a gang answers the host's read after an I/O register read on a machine whose sections hold 8,192 processors. TMC's framebuffer read routine loads chip select with its argument AND 0xC00, which holds the board's backplane pair in bits 11:10, 0 for backplanes 1 and 2 up to 3 for 7 and 8, a step its comment calls a "semi kludge" for reads on machines with more than one sequencer (section 11.3; research survey §58, finding 4). If QTR follows the chip-select bits above a section's chips, bits 10:9 in such a section (section 5.8), the tag names section 0 or 2 whatever the board's section, so in a gang of several sections the host may read a section that holds no board. The QTR PAL also takes IORD (section 5.8), a lead that it forms an I/O read's tag otherwise, for example from bits 11:10 at every section size, which would name the board's section in every gang that holds it | a processor-board drawing; the equations of the CHIPSEL PAL (SEQSCH sheet 33, U195), whose inputs include CM DRW, a lead for the CM-RW path, and of the QTR PAL (sheet 34, U177); for the I/O read's tag, a record of TMC's display menu from a gang of 8,192-processor sections with a framebuffer outside backplane 1; the microcode that loads the register (`cmis/uc/f6101/mi-read-write.lisp`; `paris/hardware/common/f6101/execute-nano-instr.lisp`, EXECUTE-LOADI; `common-ucode-uc.lisp`, whose slice-reading routines take a 12-bit chip-select field and, by a change-log entry, were adapted to "REV 2 board boundaries"; `memory-test-utils.lisp`; `common-ucode-interface.lisp` and `defs/beta/f6101/matrix-board-specification.sbin4` for the matrix RUG) |
| 16 | The FPU probe on a machine without FPUs: what a node without an FPU returns through SPRINT's bypass round trip and in place of the WTL3164 mode registers, and so whether cold boot reports "none", "WTL3132" or "mixed" (sections 6.3, 16.4) | the SPRINT and processor-board drawings; diagnostics that test a board without an FPU |
| 17 | The memory address mapping's remaining points. The sequencer's rearrangement of MADDR under each memory-size code and SPRINT's row and column are known from TMC's 1991 tests, and the processor board's wiring of MADDR lines to DRAM pins is inferred from them (section 5.3). Still open: that wiring itself; which sequencers put address bit 9 and which bit 18 on MADDR line 18 under the 256K code (section 5.3); whether the page comparison counts address bits above the installed size (section 5.4); whether any step of cold boot before the memory probe relies on two addresses that alias under the 1M code staying apart (section 16.4); how the check-bit RAM parts are organized, where a seminar slide draws three ECC chips per node and the memory tester names two six-bit parts (section 5.1) | a processor-board drawing; the MADDR and NEWPG PAL equations (question 14); a later sequencer revision or an ECO list |
| 18 | Ganged sequencers: that they run the same microcode in lockstep is an inference from the microword documentation (section 3.2). Cold boot's chip-offset routine has each sequencer branch on the data its own section returns, gives both paths one word, and sets SYNC-CNTL, the forced synchronization with the Nexus clock, on both its conditional branches (section 3.2; companion section 3.8). TMC's 1987 software wish list, asking for a path from CM memory into the sequencers, planned that software would keep the data so read identical in every section, so that all take the same path, and wished for a Nexus check of their step [DEF5 p. 24]. The Nexus supplies every sequencer's clocks, and the documentation of its clock setter says that it sets them all (section 3.3). *Inference:* one clock, the realignment that SYNC-CNTL forces, and FIFO conditions taken from the Nexus's composite lines keep a gang in step on paths of equal length (research survey §52, finding 15). Still open: what keeps ganged sequencers in step; what the forced synchronization does; what happens when the sequencers' paths differ in length; which sequencers' output FIFOs branch conditions 6 and 7 cover (section 8.3) | a Nexus drawing; the program of the sequencer's clock state machine, which takes the synchronization control (SEQSCH sheet 20); the 1991 microcode that branches on per-section data (`paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp`) |
| 19 | LOADI's C latch: BETA loads it from memory, CMIS's text with the constant, while CMIS's drawing takes the constant to A alone; this manual follows BETA, as do the comments of TMC's 1991 single-processor routine, and the shipped slice-write IMP needs BETA's version to write one section only, an *inference* (sections 4.3, 14.3; companion sections 3.11, 8.4). Still open: which the chips do | whether anything shipped runs CMIS-SELECT-PROCESSOR or CMIS-SELECT-PROCESSOR-INTERNAL (`cmis/uc/f6101/mi-read-write.lisp`) in normal operation, which would make the product depend on BETA's version. In the 6.1.04 symbol file both have no dispatch code and the properties 0x30000, callable with arguments in registers and inline from an IMP (section 15.3), so only an IMP or a CMIS instruction stream can run them; no file of ARC611's run-time libraries, programs and microcode directories, or of tape 2's cm-optional tree, names them except where they are defined: not the shipped IMP libraries (ARC611 `microcode-cm2/*.ilb`), not the run-time libraries, where only the index and the routine-entry constants of `libcmrts` hold the names, and not the programs (research survey §30, finding 2). Not yet searched for callers: the Lisp images `lisp-paris` and `starlisp` (`archive/bands-sun4/unpacked/`), which hold both names beside the entry symbols they import from the symbol file, so that a name search cannot tell a caller there, and tape 1's run-time libraries, not extracted (research survey §30, finding 2); so the search is for a front-end program, in those files or elsewhere, that issues them; likewise a program that runs the FPU-utilities library's slice-write IMP (ARC611 `microcode-cm2/fpu-utility-imps.ilb`), which runs CMIS-WRITE-CHIP-SLICE-%P3-%A3 (section 14.3), or calls the exported Lisp accessor U-WRITE-SLICE that drives it (tape 2 `imps/f6102/memory-accessors.lisp`); a search of the Lisp error, diagnostic and boot code for callers of U-WRITE-SLICE; the handwritten Beta chip checkout notebook and *CM Chip Tests* (research survey §14); the 1991 chip diagnostics (`diagnostics/chip/f6102/`) |
| 20 | SPRINT's check bits: 2,084 words of the 6.1.04 image write memory while the processor chips run a NOP and SPRINT runs an operation. SPRINT has six check-bit pins for each half of its memory bus, joined to the ECC pins of that half's processor chip, and checks the words it loads; the 1991 code has the chips load words that SPRINT drives, and read the words it stores, in ECC mode. *Inference:* SPRINT drives the chips' check bits for the data it drives (section 5.5; research survey §44, findings 9 and 10). Still open: whether SPRINT, the processor board or the chips put those bits on the check bus | a processor-board drawing; the *SPRINT Chip Specification* (References, Leads to read) |
| 21 | Bounds checks in words that ask for the check without loading MADDR: the checkers compare the ALU output, and the bounds-check bit alone gates their errors on the drawing. The 1,250 dispatch-table words ask for the check while loading nothing, with an ALU output of 0 (section 5.6; companion section 3.10); TMC's MADDR diagnostic loads its bound registers with words that ask for the check, and expects them not to latch against the bounds they replace (section 5.6). Still open: whether the checkers flag the dispatch words' output, so that every dispatch checks address 0 against the windows, which is unobservable with the user window's lower bound at 0 as cold boot, the Lisp boot and the timesharing daemon set it, if that bound is inclusive in those words too; and what a checked bound load compares against. Whether the opcode PAL alters the opcode on a bound error is question 14 | the equations of the error-register PAL EREGA (SEQSCH sheet 22) and of the bound-check PAL U292 (sheet 30, question 14); a run of TMC's MADDR diagnostic on a board, for the bound loads. None of that diagnostic's 2,498 microwords asks for the check while loading nothing [research survey §38] |
| 22 | The 1991 sequencer boards: the board-level account of the sequencer in this manual and its companion comes from the rev 4 drawings of 1987, and TMC's later software records changes since: bit 89, a "REV 5" sequencer with 64K words of scratch RAM, a different MADDR line 18 under the 256K code on some sequencers (*inference*), and a time-sharing register that the documentation loads from the Y-bus and the drawing from the D-bus, where the microcode's use favours the Y-bus, an *inference* (sections 5.3, 8.2, 8.3; research survey §27, finding 5). TMC's 1991 FIFO diagnostics agree with the drawing's FIFO status bits and FIFO reset (section 10.2; research survey §31). Still open: whether the boards that ran the 1991 microcode match the 1987 drawings in everything else; questions 1 and 14 ask about parts | a later sequencer drawing, a CM-200 sequencer drawing or a list of engineering changes; TMC's 1991 sequencer diagnostics (`diagnostics/microcontroller/f6100/`), read for expected values the 1987 drawings do not fit, as the MADDR test shows two versions of line 18 (section 5.3) |
| 23 | Forming the nanoinstruction, and same-word timing. A word's nanoinstruction leaves the board through registered PALs and runs on the array in the next cycle (companion section 2.5). Inferences that the 1991 microcode relies on: a word's nanoinstruction uses the MADDR and the chip select that the word itself loads; the branch-address bus and the counter take LIT<17:0> outside LIT-VERT format 3, the only format in which the documentation names them, and INSTR<11:4> takes microword bits 56-63 in format 0, the one defined format whose documentation does not name the ALU byte; in the formats the documentation names, these are its statements (section 8.3; companion sections 2.5, 3.6). An inference from a PAL's inputs and output names: INSTR<15> takes the odd flip-flop in ROUTE cycles (section 8.4; companion section 3.11). Unknown, and not exercised by the image: whether a word's own change to the odd flip-flop or to the page mode applies to its own nanoinstruction (companion section 2.5) | the program of the clock state machine, which sets the relative edges of the instruction and MADDR PALs (SEQSCH sheet 20); the equations of the trap-mux and instruction PALs (sheets 22, 31); TMC's literal-field diagnostic (`diagnostics/microcontroller/f6100/uc-literal-fields.sbin4`), read for its expected values |
| 24 | Cycle lengths and the time base: the board's clock state machine sets each cycle's length from CLK CNTL, and its program is not on the drawings (section 9.1). Still open: the tick count of each CLK CNTL code, where the microword documentation's table gives ten lengths, its text promises nine and the IMP manual gives 4 to 13 ticks, and TMC's 1991 clock test, part of its performance-monitor diagnostic, expects real-time counts that fit the table's count for nine of the ten codes at one count per 4 ticks, an inference; whether the code the assembler gives a STORE lasts 7 ticks, as the table says, or 8, as the IMP manual counts a write, since by section 9.2's inference a write lasts what its code selects; the interval between refreshes, and the cost of a refresh, 4 or 8 ticks by the IMP manual, where TMC's clock test admits only two to three real-time counts per refresh, 8 to 12 ticks at that rate, an inference from its bounds; the performance monitor's real-time rate, one count per 4 ticks by the documentation, which TMC's clock test fits by the same inference, and 500 ns by the IMP manual, which section 9.1 reads as a slip, an inference, where the calibrated 7.00 MHz of a recorded `cmverify` run rules out 500 ns and a count on every tick whatever the machine's clock, and fits one count per 4 ticks if that machine ran at 7 MHz, also an inference, and the user's guide's 7.04633 MHz [UG61 p. 104], from a routine not identified, agrees (sections 9.1, 9.2, 9.4, 18; companion section 3.8; research survey §§33, 54). The March 1987 microcontroller definition has no CLK CNTL field, only a one-bit stretch of the CM clock [DEF5 pp. 8-10], so it cannot settle the counts | the programs of the clock and performance-monitor state machines (SEQSCH sheets 15, 20); TMC's clock test (`diagnostics/microcontroller/f6100/uc-performance-monitor.sbin4`) states TMC's expectations, not a measurement, so it narrows these conflicts without settling them |
| 25 | Starting and loading: the loader writes four UCCSD words for each control-store address, starts the sequencer with a reset pulse and RUN, then enables the input-FIFO-ready interrupt and gives up after 60 s (section 10.3; companion sections 4.8, 6). Inferences: the board fills words 0-3 of the microword in the order written, the order the March 1987 microcontroller definition states for its 112-bit word [DEF5 p. 19]; reset followed by RUN starts execution at address 0 with an empty stack (strong); the loader waits for that interrupt; writing a one clears a latched CSR condition (section 10.2). Still open: whether each of these holds on the board: the order in which UCCSD writes fill a microword, what the TRAP INST PAL passes at reset, what the loader waits for after RUN, and the CSR's rule for clearing a condition | SEQSCH sheets 7 and 23-25, the writable-control-store path, for the word order; the TRAP INST PAL's equations (sheet 22); a static reading of `coldboot-paris`'s code after RUN; a VME FEBI drawing |
| 26 | Warm boot, which every program run performs: TS87, the user's guide and the Paris manual describe its effects in general terms, and the last two differ on whether it reloads microcode (section 16.4). Still open: which macroinstructions it issues, in what order, and what it reinitializes | the Lisp warm boot on CMSS 6.1 tape 2 (`boot/beta/f6101/lisp-hardware-interface.lisp`, `paris/vp/f6001/boot.lisp`) and Paris's CM:init in the C library (ARC611 `lib.sun4/libparis*`), read by static analysis |
| 27 | Front-panel lights: the chip drives its pin from its Global-latch, one strobe per sequencer latches the lights on the processor boards, the 1991 software defines what they show, and photographs give the strips' layout (section 11.4; research survey §25). Still open: the order of the 32 chips along a board's strip; which backplane fills which subcube, and whether the rear faces are mirrored; how ganged sections number their chips, and so which light shows which chip in a machine of more than one section; the processor board's latch, its clock edge, any inversion and the LED drivers, and with them whether a strobe captures its own STORE's value; what the 11 extra LEDs at the top of each strip show, and whether they are the error LEDs cold boot clears; where the sequencer board's strobe starts | a processor-board drawing (chip reference designators against the strip's lettering, and the latch and drivers); a backplane or cabinet assembly drawing; a field-service manual; a photograph or video of a machine idling just after cold boot, which by the inference of section 11.4 shows four all-dark planes and then one plane for each chip-number bit of the self-addresses, and of one with a board fault, for the extra LEDs |
| 28 | Sequencer register 2 outside cold boot: the run-time library rebuilds register 2 only through `__CMI_initialize_febi_and_ucc`, which cold boot and four other routines call (`__CMI_find_cm_error`, `__CMI_heal_cm_memory`, `_CMI_analyze_cm_error`, `_CMI_get_ucc_state`), and the warm boot does not (section 10.3). Still open: whether those routines run in a normal program, and so whether, after `cmattach -n` on an exclusive attach, a program could write register 2 from the configured memory size rather than the probed one (section 16.3) | the callers of the four routines in the run-time library (ARC611 `etc.sun4/coldboot-paris`, `lib.sun4/libparis*`), read by static analysis |
| 29 | The CM configuration file beyond the C programs: the 6.1.04 C programs' reading of `configuration.lisp` is known (section 16.6). Still open: what the Lisp bands and diagnostics take from it, among them the keys the C programs never read (`:uccs`, `:physical-size`, `:cm2`, `:dv-list`, `:vmeio-list`, `:hippi-list`); whether anything uses the stored `:clock-delay`, `:ucc-version` and I/O values; what the System Administrator's Guide, of which no public copy is known (section 16.6; research survey §37), says of each key; what `cm-config-lookup`, which the base system configuration's script header runs, does beyond printing a key's value | a paper copy of the *CM System Administrator's Guide*, version 6.1, whose page 13 gives `:clock-speed` [RN611 p. 12]; TMC's Lisp configuration code (ARC61 tape 2, cm-optional `utilities/f6102/cm-configuration.lisp`, `diagnostics/manufacturing/f6102/edit-cm-configuration.lisp`) and the diagnostics that read the I/O keys; the timesharing daemon (ARC611 `etc.sun4/ts-daemon`) and `cm-config-lookup` (ARC61, the runtime file of tape 1, `bin.sun4/cm-config-lookup`), read by static analysis; a string search of the base tape's other runtime programs |

Question numbers are stable identifiers that other documents cite: a
closed question's row is removed and its number is not reused.

## References

### Primary documents

- **TS90** — Thinking Machines Corporation, *Connection Machine Model CM-2
  Technical Summary*, version 6.0, November 1990. PDF from
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM5/nov06/ConnectionMachineModelCM-2TechnicalSummary.pdf`
  (SHA-256 `7e6cb1335a4a30544811f6d6d9d9c1f28bfaaf17f684320c9d7ba55490f5a8e6`).
- **TS87** — Thinking Machines Corporation, *Connection Machine Model CM-2
  Technical Summary*, HA87-4, April 1987.
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM2/HA87-4_Connection_Machine_Model_CM-2_Technical_Summary_Apr1987.pdf`
  (SHA-256 `189a71c2d73feb7deedd63176b3d3a75f19230dfb10d3aa36904dd491778c7c6`).
- **CMIS** — Bob Lordi, *CMIS Reference Manual*, version 5.2, Thinking
  Machines Corporation, 2 October 1989 (draft, proprietary); the date and
  version are on its first page.
  `rcsri.org/library/tmc/CMIS-Reference-Manual.pdf`
  (SHA-256 `c0cc0bb0ae00d3ef78c16fd0232365f2d57a3de3b6334a3b1dc6904da75a2fe5`).
- **IMP** — Bob Lordi, *Internal Macroinstruction Procedures (IMPs)
  Reference Manual*, version 5.2, 22 September 1989.
  `rcsri.org/library/tmc/IMP-Reference-Manual.pdf`
  (SHA-256 `38b3c2fff4b9202610ba7b653c23618a5b6ea28bdc705be89a9a9274717f9d8b`).
- **OS88** — Brewster Kahle, William Nesheim, Marshall Isman, *UNIX and the
  Connection Machine Operating System*, TMC OS88-1, 26 August 1988, the
  date on its first page.
  `rcsri.org/library/tmc/Unix-and-The-Connection-Machine-OS.pdf`
  (SHA-256 `094bfcf58c33ae503983c2098eb14f1d99fb3000f6c929fe2440d5ab3e46d20a`).
- **COMM** — Thinking Machines Corporation, *Communications Architecture in
  the Connection Machine*. `rcsri.org/library/tmc/Communications-Architecture-in-the-CM.pdf`
  (SHA-256 `c418c00e78fef77cb2882a44357d6d46a53f3ceadda3a71482413ab54d82873f`).
- **RN611** — Thinking Machines Corporation, *CMOST Version 6.1.1 Release
  Notes*, March 1992.
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM2/CMost_Version_6.1.1_Release_Notes_Mar1992.pdf`
  (SHA-256 `b7c93b51b4c18d20c0d056dfd3af808fbf093a33bc9494fc207df9c4212d5394`).
- **PRN51** — Thinking Machines Corporation, *Paris Release Notes, Version
  5.1*, June 1989.
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM2/Paris_Release_Notes_Version_5.1_Jun1989.pdf`
  (SHA-256 `ddccb63c73211a2d7fad125f89483850bd1c28bb04fa5e4b39b02c8a7f7e3448`).
- **UG61** — Thinking Machines Corporation, *CM User's Guide, Version 6.1*,
  October 1991.
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM2/CM_Users_Guide_Version_6.1_Oct1991.pdf`
  (SHA-256 `0d1b251444a5194e2b9edf7f08ef9d69a74175b1b250613da7f6ff7ae3af1cd4`).
- **IG61** — Thinking Machines Corporation, installation guide for CMSS
  version 6.1, dated November 1, 1991: the text file
  `installation-guide.txt` in the installation component, the first tar
  file, of ARC61 tape 1
  (SHA-256 `8d5345cf1f9bba40a62b87cc474721236764de41ae896bae5718125ced7454be`;
  research survey §35). Cited by the page numbers printed in the file.
  *Note:* it refers twice to its base-configuration appendix as
  appendix C, which is the appendix on tape contents; the base
  configuration is appendix B, pp. 39-41.
- **SUM61** — Thinking Machines Corporation, *CMSS V6.1 System Software
  Summary*, October 25, 1991: the text file `release-notes.text` in the
  same component
  (SHA-256 `36319c1ce73677b3a01bed8a42f4417a2fdd89db09cdfade85980ccca888fdd5`;
  research survey §35). Cited by the page numbers printed in the file.
- **RN611T** — RN611 as plain text, the file `6.1.1-patch-release-notes`
  in ARC611's archive directory `cmss611/extracted/`
  (SHA-256 `b58c21a3658cda199c36d5dd1c684d6d2b7739af09200d2eb809928968ded6ff`;
  research survey §37). Cited by the page numbers printed in the file.
- **RN612** — Thinking Machines Corporation, *Release Notes, CMSS
  Version 6.1.2*: the text file `6.1.2-patch-release-notes` in ARC612's
  `cmss612/extract/`
  (SHA-256 `f81066f3aa76f1edf73d65a5ba9e22cd410671dddd59c835644b25e2e5c31f66`;
  research survey §37). Cited by the page numbers printed in the file.
- **BUG612** — Thinking Machines Corporation, *CMSS Version 6.1.2 Known
  Restrictions Update for August 1992*, for CM-2 and CM-200 systems: the
  text file `cm-runtime-6104/bugupdate/cmss-6.1.2.bugupdate` in ARC612's
  `cmss612/extract/`
  (SHA-256 `5f79f5a6dd77d7e13257cd0bb27fbe8114e4eae60e6bb4dde40f122dfba8ea01`;
  research survey §37). Cited by TMC's bug number.
- **II611** — Thinking Machines Corporation, *Connection Machine System
  Software Release 6.1.1: Installation Instructions for Sun and Vax
  Front Ends*, dated February 1991 on its first page; *inference:*
  written in February 1992 (research survey §37). 14 pp.
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM2/Connection_Machine_System_Software_Rel_6.1.1_Installation_Instructions_Feb1991.pdf`
  (SHA-256 `3ef5b6bc9f15d4e34b5288269600f45dd0cdc2292b6a0bb55bbfa45fad8864db`).
- **VMEIO612** — Thinking Machines Corporation, *Connection Machine
  System Software VMEIO (Sun) System Software Installation Guide*,
  version 6.1.2, October 13, 1992. 10 pp.
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM2/VMEIO_Sun_System_Software_Installation_Guide_V6.1.2_Oct1992.pdf`
  (SHA-256 `bff17dcc0bd5d8d1263243bc17c3074b0726919b64a9115b1d974eeea85f04b9`).
- **TB92** — Thinking Machines Corporation, three technical bulletins
  scanned together: "6.1-022-6.1.1-patch-additional", March 18, 1992
  (p. 1); "2.0-003-comprehensive-install-problems", May 17, 1993
  (pp. 2-3); "M6.1-030-fsserver-bugs", September 2, 1992 (p. 4).
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM2/TMC_Tech_Buletin_1992.pdf`
  (SHA-256 `ee6e16447882a5c1503e8310b0247b9bd8b8faeaac421558505db87899276d8a`).
- **HA88** — David C. Douglas, Brewster A. Kahle, Alex Vasilevsky, *The
  Architecture of the CM-2 Data Processor*, TMC Technical Report HA88-1,
  April 1988, as OS88 cites it [OS88 p. 3]; the report itself carries no
  date. 20 pp.
  `archive.org/download/architectureofcm00davi/architectureofcm00davi.pdf`
  (SHA-256 `27bfdc1f9b0fbe4334c533d7702c389d320643c77c13a2ae03132d3c7a8c5a28`),
  the complete report. PDF page n is printed page n.
- **TGF** — Mark Bromley, Steven Heller, Tim McNerney, Guy L. Steele Jr., *Fortran at Ten Gigaflops: The Connection
  Machine Convolution Compiler*, PLDI 1991
  (SHA-256 `f59641f888226b73684e93d1b4aeafb7ab539d7a4b6283e69a91435ffc98d5dc`).
- **WTL3132** — Weitek, *WTL 3132/WTL 3332/XL-3132 32-Bit Floating Point
  Data Path*, preliminary data, October 1988.
  `bitsavers.trailing-edge.com/components/weitek/dataSheets/WTL-3132_3332_XL-3132_32-Bit_Floating_Point_Data_Path_Oct88.pdf`
  (SHA-256 `0746b586270bd23522d619a1de64dd017d4e6142869562bf9fdcf8184cff55fd`).
- **WTL3164** — Weitek, *3164/3364 64-Bit Floating-Point Data Path
  Units*, data sheet, November 1989, 208 pp.
  `www.cpu-ns32k.net/files/WEITEK_WTL3164.pdf`, linked from the site's
  `Misc.html` (SHA-256
  `e531992be7bb3a5e0457e614a94f7ec9c8d6192a997f5559a77c4e66e812a4e4`).
  PDF page n is printed page n. Research survey §57 maps its chapters.
- **P818** — US Patent 5,274,818, Alexander D. Vasilevsky et al., *System
  and method for compiling a fine-grained array based source program onto a
  course-grained hardware*, Thinking Machines Corporation, filed 3 February
  1992, issued 28 December 1993, 24 pp. Copy from Google's patent images
  (SHA-256 `75fcd663bf1f1e7d6a7e5fba5f00017ad3b0e6430daf30a2458753d8b0b0619d`).
  Cited by column. *Note:* column 7 prints the FPU as "WTL6164", for the
  WTL3164.
- **S4MPG** — Hal L. Stern, *sun4m Architecture Porting Guide*, revision
  2.0, Sun Microsystems, 10 August 1992. From temlib.org
  (SHA-256 `bfbb507299ee6f2deb50c784e0a78c12757721df927e770653e26f93f254f92a`).
- **BRICKNER90** — Ralph G. Brickner, *CMIS Arithmetic and Multiwire NEWS
  for QCD on the Connection Machine*, Los Alamos National Laboratory report
  LA-UR-90-4043, submitted to the Lattice '90 conference, 1990, 7 pp. From
  OSTI, record 6280873
  (SHA-256 `5e0fe5164bd6d0fd6cf0f7fd48f1fc1bf5f05a62c6d35691ca106f5a51f65858`).
  PDF pages. A CMIS user's account of programming the CM-2 in CMIS.
- **HIL85** — W. Daniel Hillis, *The Connection Machine*, PhD thesis,
  MIT, 1985, 157 pp.; MIT DSpace handle 1721.1/14719. It describes the
  CM-1, and MIT Press published it as a book the same year (not compared).
  The copy read is
  `worrydream.com/refs/Hillis_1985_-_The_Connection_Machine.pdf`
  (SHA-256
  `8b41b457198390146790440db0d4bbb3aaf9a9d5bec2ad7ce8a4bbea83f584e0`), a
  scan of an MIT Libraries copy, not compared with DSpace's. The printed
  page equals the PDF page. Research survey §20.

The following sources on the cabinet and its lights are described in
research survey §25, with how each was obtained.

- **TR88** — Lewis W. Tucker and George G. Robertson, "Architecture and
  Applications of the Connection Machine", *IEEE Computer* 21(8), August
  1988.
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM2/Architecture_and_Application_of_the_Connection_Machine_Aug1988.pdf`
  (SHA-256 `d6f0eae18385b3fa62493791ed007f29807f5e1b075a6dc46f2e2b89a1e85ec3`).
  Cited by PDF page; the printed page is the PDF page plus 25.
- **CMSPEC91** — Thinking Machines Corporation, *The Connection Machine
  Supercomputer: Product Specifications*, 2 pp., copyright 1991; it does
  not name the model.
  `archive.org/download/06Kahle001259/06Kahle001259.pdf`
  (SHA-256 `f9ad90cd03ea257a7a4efef155ffdc5427a7b8b2cbf81dd14d48701af60a94dd`).
  PDF pages; page 1 is a photograph of a full machine.
- **THIEL94** — Tamiko Thiel, "The Design of the Connection Machine",
  *Design Issues* 10(1), Spring 1994, pp. 5-18, by the head of packaging
  design at TMC for the CM-1 and CM-2 (THIELWEB).
  `tamikothiel.com/cm/press/TheDesignOfTheConnectionMachine.pdf`
  (SHA-256 `3572cacfaa077a4b507f28acbb8452a608ccb1de67967ec916542ab4e4691859`),
  an image-only scan. Cited by journal page, which is the PDF page plus 2.
- **THIELWEB** — Tamiko Thiel, Connection Machine pages
  `tamikothiel.com/cm/index.html` (SHA-256
  `7e8cde0f13345bcc554666aa7bc80e1a136529b282b8873eaffb86d1a4c24961`) and
  `tamikothiel.com/cm/cm-design.html` (SHA-256
  `7ca701bc1c907cb1aa162bbfbeae8e533dd8b17742971b1f21d667ae4fd079d9`), as
  fetched on 2026-10-23 (UTC).
- **CHIP83** — *Connection Machine Chip, Preliminary Spec Sheet*, a
  specification of an earlier chip with 32 processors of twelve 32-bit
  registers each; it names no author. A printer's cover sheet gives the
  file `ps:<cm.doc>chip-spec.press` and the creation date 20 June 1983
  [CHIP83 p. 45]. `archive.org/download/connectionmachin00unse_0/connectionmachin00unse_0.pdf`
  (SHA-256 `359ac23b486a9f4fe975dd1515a06f5c0fdd07f35d876476fec72f3077dcd1fe`).
  PDF pages.
- **TMCMAIL87** — Thinking Machines Corporation, *The Best of TMC Mail*,
  1987, 184 pp. `archive.org/download/bestoftmcmail00unse_0/bestoftmcmail00unse_0.pdf`
  (SHA-256 `5310cee223809bf1a97256793e7aa1c03d250259cd67f3d274affca955ece6c4`).
  PDF pages.
- **HUDSON** — Trammell Hudson, `trmm.net/CM-2/` (SHA-256
  `77b6a8503d6bc8b7ecb1be5da6fe21435997a62e526d18e36b27389b26d10af8`) and
  `trmm.net/CM-2_references/` (SHA-256
  `8321a862ff4f0d0bcecbf5b0ea955c461f632713f233d10959dee8eafef18027`), as
  fetched on 2026-10-23 (UTC): notes and a light simulator written for
  the CM-2 shown at MoMA, quoting Dan Aronson, who wrote the CM-2's
  light display. A later account.
- **HUDSONPH** — Trammell Hudson's photographs of that machine, Flickr
  user `osr`, album 72157680241484140, cited by photo number; the copies
  read and their hashes are listed in research survey §25's record.

The following photographs and pages, fetched on 2026-10-27 unless an
entry says otherwise, show the cabinet's look, the DataVault and a machine's surroundings;
research survey §53 records what was measured on them. Copyright stays
with their owners: each is kept privately with its download record and
described here only in words.

- **THIELPH** — Thinking Machines' studio photograph of a CM-2 with a
  DataVault and a colour display, from Tamiko Thiel's pages,
  `tamikothiel.com/cm/media/CM2_HD_1024w.gif` (SHA-256
  `f53016eddcf43989a2fd3b01ff0d29f065f63d240c9f6685c809e8f74539f6fa`);
  a sharper copy was posted to the forum of SGIPH as
  `i.imgur.com/lCraIRs.jpg` (SHA-256
  `3d002655b721a90872bcfb414bda1c454e5e5360aa7f18ac0ff6cae4fb3067d0`).
- **THIELBW** — a black-and-white photograph of a lit CM-2 showing its
  Status panel, from the same pages,
  `tamikothiel.com/cm/media/CM2-BW_700w.jpg` (SHA-256
  `bf2f633198e2b8a997e8ad75516b3e565b30f4f14201bbe7e05637469fbe60f7`).
- **SGIPH** — photographs gathered in the forums.sgi.sh thread on
  modelling the CM-2 in Maya, saved from imgur and cited by their imgur
  names: `VAHWDvV` (an unlit machine), `iAWfH9G` (the Computer History
  Museum's catalog photograph, one door slid open), `WTWcUer` (a lit
  front in black and white, the same picture as THIELBW), `IHBKZJy` (a door slid aside, the board
  cage and the bands) and `a2yFC0S` (an opened chassis from the rear,
  on a raised floor); their hashes are in the research record that
  research survey §53 summarizes,
  `historical/notes/front-panel-appearance-2026-10-28.md`.
- **CHMPH** — the Computer History Museum's close-ups of a Connection
  Machine in its collection, catalog X1124.93, whose model, CM-1 or
  CM-2, no source examined names (research survey §60), cited by their
  suffixes: `-02`, the bands and
  channels where four doors meet
  (`images.computerhistory.org/revonline/images/x1124.93p-03-02.jpg`,
  600-pixel rendition, SHA-256
  `716ef965fecce253b4c95eb204bf47e340ee1ae028d4047b94b38fa840e0616d`),
  and `-03`, the LEDs behind a door
  (`.../x1124.93p-03-03.jpg`, SHA-256
  `d2ff59bddf7150bd3bd37a43a566f7dab18295b465ab02043063be1b89c382ba`).
- **MIMMSPH** — a photograph of a lit CM-2 and a DataVault at the Mimms
  Museum of Technology and Art, Wikimedia Commons, 3,840-pixel rendition
  (SHA-256
  `741f22ecdf32d959b6417dfda69a7e23f86395d0069bfcc8be6bc20e4fad3733`).
- **ICMPH** — a photograph of a lit CM-2 beside a period workstation,
  `icm.museum/blog/wp-content/uploads/2025/06/IMG_1139-Large.jpeg`
  (SHA-256
  `90411f93812b5b7660cb926de28f3192255483aedf5f703be21d6e184c0869c5`).
- **MOMA** — the Museum of Modern Art's record of its CM-2, collection
  work 200389, "Steel, plexiglass, and electronics" and 62 x 58 x 57
  inches, as a web search quoted the page on 2026-10-27; the page itself
  refused the download. Second-hand.
- **CM1PH** — the project owner's photographs of the Connection Machine
  CM-1 on exhibit at the Computer History Museum, sixteen HEIC images
  cited by their numbers (2702 to 2720), each with
  its SHA-256 in research survey §60, kept privately with their record.
  They show a CM-1: what they show of the CM-2 is said, with its CM-2
  confirmation, where they are cited.
- **CM1OBS** — the project owner's observation of that machine at the
  museum, given in words: the doors' face looks almost
  like frosted glass, of a material the owner could not name.
- **CM1ACC** — the project owner's account of the CM-1's Status panel,
  given in words on 2026-10-29 from their visit to the machine at the
  Computer History Museum and their close-up photograph of a switch
  (CM1PH 2706): the lamp above each knob shows that the knob has turned
  its quarter of the machine on; and the suggestion, not an
  observation, that each tile has a lamp showing whether its sequencer
  is active (research survey §60, finding 15). It describes the CM-1;
  what it says of the CM-2 is an inference.
- **CM2ACC** — the project owner's statements of 2026-10-29 about the
  CM-2's and the CM-1's doors, with their reading of their own CM-1
  close-ups (CM1PH); what else they rest on is not recorded. The glass
  runs edge to edge in a bezel of about 1/32 to 1/16 inch, the round
  locks sit on the door's side face toward the channel, and the
  channel's grilles lie about an inch behind the glass (research survey
  §60, finding 16).
- **ZKM** — ZKM Karlsruhe's exhibition text on its CM-2, March 2026,
  `zkm.de/en/2026/03/connection-machine-cm-2` (SHA-256
  `3b497f726da5f0bdc2a038b33c3bfc84bc50ca91f31e765d8ac84716b4655555`),
  fetched on 2026-10-23 (UTC).

The following documents on the sequencer, the processor chip, the
floating-point units and related hardware are described in research
survey §14, which also records how each was obtained. Each entry states
how its pages are cited.

- **BETA** — "brewster, danny, george and guy", as the listing's first
  page signs it [BETA p. 2] (*inference:* Brewster Kahle, W. Daniel
  Hillis, George Robertson and Guy L. Steele Jr.), chip specification for
  the Connection Machine chip,
  version Beta, file `>cm>defs>f200>chip-specification.lisp.139`, listing of 19
  January 1987, 36 pp., TMC proprietary.
  `archive.org/download/06Kahle001103/06Kahle001103.pdf` (SHA-256
  `b1e05e1934a25132caa752358555864937943bc873078d258b5acdfaed5d4489`).
  Cited by PDF page; the listing's own page number is the PDF page minus 1.
- **BETA-FEB** — the same file revision, printed 23 February 1987, 100 pp.
  `archive.org/download/chipspecificatio00unse/chipspecificatio00unse.pdf`
  (SHA-256 `7f9d538ad581b56d039446822688b896e0a628da821f5853f40b2e2dc5e0a9c5`).
  The date is legible on PDF page 3. Listing page n is PDF page 2n - 1;
  not compared line by line with BETA.
- **BETA-NB** — Thinking Machines Corporation, notebook labelled "Beta
  Chip Checkout" and "Test Bd 5", 77 pp.: handwritten pages of 1984, a
  printed router listing of March 1987, the Kahle-Hillis CM-1 architecture
  paper, the listing DEF5, and the handwritten log of the Beta chip's
  checkout from December 1986 to May 1987 (pp. 63-77).
  `archive.org/download/06Kahle001793/06Kahle001793.pdf` (SHA-256
  `dc43391f5041d3dd0bfdc0c35b734e378b94a40d34f4af6ab2325c42586ae50e`).
  Cited by PDF page (research survey §24).
- **DEF5** — Mahesh Ganmukhi and Jim Lalone, the micro-instruction
  definition of the Beta machine's microcontroller, file `buc_uw.def5`,
  printed 27 March 1987, with a change log from
  November 1986, five appendices (hardware, software and floating-point
  wish lists; minutes of design reviews of 14 November and 29 December
  1986) and pages 1-27 and 30 of the listing; in BETA-NB. Cited by the
  listing's own page number: page n (1-27) is BETA-NB p. 35 + n, page
  30 is BETA-NB p. 35 (research survey §24).
- **R5SLIDES** — Thinking Machines Corporation, slides of a Release 5
  customer seminar: five CM-2 hardware slides (pp. 1-9) and Dan Aronson,
  *The New Virtual Processor Scheme* (pp. 11-87); undated, 88 pp., only
  odd pages carry content.
  `archive.org/download/thinkingmachines00unse_1/thinkingmachines00unse_1.pdf`
  (SHA-256 `5c907643251a299fdb34baa762c06a5a07a31d9524618b61e03b7902503724c9`).
  Cited by PDF page (research survey §24).
- **SEQSCH** — Thinking Machines Corporation, CM-2 sequencer board
  schematics, rev 4, 44 sheets, TMC proprietary. The title blocks date
  sheets 1-42 from 13 June to 11 July 1987, 37 of them (sheets 6-42)
  11 July, and the block diagram (sheet 43) 25 August 1987, with a plot
  stamp of 10 September 1987; sheet 44 is nearly blank in the scan.
  `archive.org/download/thinkingmachines00unse_0/thinkingmachines00unse_0.pdf`
  (SHA-256 `e6df0ee2f60df9a2fc46ef449ce6529449acf4072e4a3a24afc4b514cc4273e7`).
  Cited by sheet; the sheet number equals the PDF page.
- **IDT410** — Integrated Device Technology, *IDT49C410/A 16-Bit CMOS
  Microprogram Sequencer*, DSC-9014/2, April 1990, in the *1990 IDT Logic
  Data Book*, book PDF pp. 161-173.
  `bitsavers.trailing-edge.com/components/idt/_dataBooks/1990_IDT_Logic_Data_Book.pdf`
  (SHA-256 `d3b867006ff74b4e6af09a204f2e97c818b2b20c37ed20cd82256e5b89d72246`).
  Cited by the page of a 13-page extract (SHA-256
  `d21f724ca1ac13757f2ea579f664b5ab684e83566b4c05d23e6344cc3b4e6d02`):
  extract page = book PDF page - 160, which equals the page number the
  data sheet prints, 5.4-n. The December 1987 edition, in the
  *1988 IDT High Performance CMOS Data Book*, has the same content.
- **IDT402** — Integrated Device Technology, *IDT49C402/A/B 16-Bit CMOS
  Microprocessor Slice*, DSC-9011/2, June 1990, same book, book PDF
  pp. 141-160. Cited by the page of a 20-page extract (SHA-256
  `edbf7bec9d9c4c0fcdd38dc614e3585b53cd7d6356f23b252c4351c2b48f921b`):
  extract page = book PDF page - 140, which equals the page number the
  data sheet prints, 5.3-n.
- **IDT7201** — Integrated Device Technology, *IDT7200/IDT7201A CMOS
  Parallel First-In/First-Out FIFO, 256 x 9-Bit and 512 x 9-Bit*,
  DSC-2000/-, December 1987, in the *1988 IDT High Performance CMOS Data
  Book*, book PDF pp. 430-442.
  `bitsavers.trailing-edge.com/components/idt/_dataBooks/1988_IDT_High_Performance_CMOS_Data_Book.pdf`
  (SHA-256 `e74145ab4a0e7435f1f60c291dc101fd993a64fb4a838afeeae0bc9f9ac3475e`).
  Cited by the page of a 13-page extract (SHA-256
  `e86bf8fc94e9325733ce1b25f4975738d5324d925b4b3b89715fa95a09d5c405`):
  extract page = book PDF page - 429, which equals the page number the
  data sheet prints, 6-n (research survey §24).
- **AM2910** — Advanced Micro Devices, *Am2910A Microprogram Controller*,
  in *Bipolar Microprocessor Logic and Interface Data Book*, 1985, book
  PDF pp. 395-412.
  `bitsavers.trailing-edge.com/components/amd/_dataBooks/1985_AMD_Bipolar_Microprocessor_Logic_and_Interface.pdf`
  (SHA-256 `072434155c56ffd2cce85679722cf2496369bc48dace57632948556b2b8d1796`).
  Cited by the page of an 18-page extract (SHA-256
  `da2d90496e3e3b1a86fe14eec9d61fd3689146a40e9df316db70b020deaa1cab`):
  extract page = book PDF page - 394. The book numbers its pages by
  section, so extract page n is printed as 5-(165 + n).
- **AM2901** — Advanced Micro Devices, *Am2901B/Am2901C Four-Bit Bipolar
  Microprocessor Slice*, same book, book PDF pp. 230-247. Cited by the
  page of an 18-page extract (SHA-256
  `0022e3c2662cde66fc11e141c6c81a03c29fb7d5bebcd7b0c07553794d8a2ca2`):
  extract page = book PDF page - 229, printed in the book as 5-n.
- **NS32580** — National Semiconductor, *NS32580 Floating-Point
  Controller*, preliminary data sheet, 34 pp.
  `www.cpu-ns32k.net/files/NS32580.pdf` (SHA-256
  `78b65d60ec3c5d903eed1815a1f48869afe722e41fb5586952017bc22112d651`).
  PDF pages. The controller drives a WTL3164; section 3.6, pp. 20-23,
  describes the 3164's programming interface.
- **WT3X64** — Weitek, WTL3164/WTL3364 product-update slides (Stanley
  Torban), 29 pp.
  `www.arithmazium.org/classroom/lib/Stanley_Torban_Weitek_Business.pdf`
  (SHA-256 `27431bad5f5086fc0bc473fd2be2cc0c7e8cfe4baa9f69737ce22f1d9753e012`).
  PDF pages.
- **RTR89** — Brewster Kahle, Bradley C. Kuszmaul, W. Daniel Hillis, *The
  Connection Machine Message Router*, draft, April 1989, 19 pp.
  `people.csail.mit.edu/bradley/cm5docs/KahleKuHi89.pdf` (SHA-256
  `60b6faf22de4c8a9bd11823d20e66975a1e25bf0269e911a64dc66701cdca25b`).
  The printed page equals the PDF page. In this draft Figures 6 to 11 are
  captions over blank space, and Figure 3 marks the cube-wire bus as 14
  wires where the text gives 12 dimensions [RTR89 pp. 5, 7-11].
- **FPALG** — Thinking Machines Corporation, `fp-algorithms.text`
  (`>cm>sprint>f0402`), 27 July 1987, 96 pp., TMC proprietary.
  `archive.org/download/alexfpalgorithms00unse/alexfpalgorithms00unse.pdf`
  (SHA-256 `a4cb51d0db8ccfccdfca67effa6b5d2f1eff59c27bb480422fc841ea6a521baa`).
  PDF pages.
- **VAS87** — A. Vasilevsky, *User Manual for the Sprint Chip and Weitek
  Chip*, Thinking Machines Corporation, file
  `>ALEX>sprint>user-manual.text.7`, listing of 27 July 1987, 30 printed
  pages, TMC proprietary.
  `archive.org/download/alexalexsprintus00unse/alexalexsprintus00unse.pdf`
  (SHA-256 `f878c588d456fac802731c1f49551689f807f9efbb259f4dbfcc08f7ae8a9ff0`;
  research survey §37). Cited by the listing's printed page; printed
  page n is PDF page 2n + 1. *Inference:* it is the *Sprint User's
  Manual* that the microword documentation cites, or a draft of it
  (research survey §37). Research survey §44 records the pages read.
- **FEARCH** — Brewster Kahle, *Towards a Front End Architecture*, 5
  November 1987, 12 pp. `archive.org/download/06Kahle001059/06Kahle001059.pdf`
  (SHA-256 `2b96cb5cdf952893ca9110b3b9c0f6dc53d785d918cd7ee426b390f85137ba3f`).
  PDF pages. A proposal, not a description of shipped hardware.
- **STEELE86** — Guy L. Steele Jr., *Hypercube and Pipelining Techniques
  Used in the Connection Machine System for Reduction and Prefix
  Operations*, 7 November 1986, 28 pp., company confidential.
  `archive.org/download/hypercubepipelin00guyl/hypercubepipelin00guyl.pdf`
  (SHA-256 `5c82705c4da5764dfeaeffda9591a81321b8dabc5b40d816b898d5d2ce220024`).
  PDF pages. Two slips: the reduction example lists an array whose
  elements sum to 39 where the text gives 37 (the prefix example below it
  has 4, not 6, in second place and does sum to 37) [STEELE86 p. 3]; and
  Fig. 2 runs its loop l + N - 1 times where the text and the Lisp give
  l + 2N - 1 [STEELE86 pp. 9, 13, 17].
- **PARIS60** — Thinking Machines Corporation, *Paris Reference Manual*,
  version 6.0, February 1991, 762 pp.
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM5/nov06/ParisReferenceManual.pdf`
  (SHA-256 `dd5f2a13e33987c05687027072bf6109df009ff912e4139ef571b36f58b09c45`).
  PDF pages. PDF pages 689-762 are a second document bound in after the
  manual: *Paris Release Notes, Version 6.1*, January 1992. Its numbered
  pages 1-51 are PDF pages 699-749 (page n is PDF page n + 698); PDF
  pages 750-762 are change pages for the reference manual, numbered by
  the manual's pages. This manual cites the notes by PDF page and names
  them as the 6.1 release notes in the text. The copy under
  `/pdf/thinkingMachines/CM2/` stops after 88 pages. The previous
  edition of the reference manual, version 5.0, was printed in February 1989 [PRN51 p. 8]; it
  was not consulted.
- **GDI20** — Thinking Machines Corporation, *Generic Display Interface
  Reference Manual for Paris*, version 2.0, November 1991, 308 pp.
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM2/Generic_Display_Interface_Reference_Manual_for_Paris_Version_2.0_Nov1991.pdf`
  (SHA-256 `3eacee7843c0ec7e273bf1c81280e6a6904cb586835794ed41a6262e85f0d8be`,
  research survey §58). Cited by PDF page; the printed page is the PDF
  page less 12.
- **CSPH** — the Corestore collection's page on its CM-2a and its
  photographs, from the Wayback Machine's copies of
  `corestore.org/cm2a.htm` (SHA-256
  `84111ab586eeb3063eed92407e3715b4c4917b1d5805dfd8983ddc69e6a4a5b8`);
  cited by photograph name: `cm2a-4`, the rear panel (SHA-256
  `7c069718f8f142d698b3895fa2d3db19adc510199656983aa889d74b10d39a63`),
  and `cm2a-5`, the card cage (SHA-256
  `af21df9ba6286f523b4f31af98bfa8b59f2fe3b3b41be849697f1cf75691dc7b`);
  research survey §58. The page's owner identifies the machine as a
  CM-2a (section 11.1). Copyright stays with the owner; described here
  only in words.
- **SS89** — J. A. Sethian and James B. Salem, *Animation of
  Interactive Fluid Flow Visualization Tools on a Data Parallel
  Machine*, The International Journal of Supercomputer Applications
  3(2), 1989, pp. 10-39; Salem was at TMC.
  `cs.lbl.gov/assets/timeline/docs/1989-Interactive-Flow-Visualization-Tools.pdf`
  (SHA-256 `020ca9b652d153ca8a7d9096e5c68a916981d17242ad1aaa0d5f237c74d74d41`,
  research survey §58). Cited by PDF page; the printed page is the PDF
  page plus 9.
- **VMEPH** — five photographs of the TMC VME front-end interface board.
  `bitsavers.trailing-edge.com/pdf/thinkingMachines/CM2/VME_Interface/01.JPG`
  to `05.JPG`; their hashes are in research survey §14. Cited by photo
  number; photo 01 shows the board's address-selection label, photo 05
  the AT28C17 of section 10.2.
- **P627** — US Patent 5,485,627, W. Daniel Hillis, *Partitionable
  massively parallel processing system*, Thinking Machines Corporation,
  1996; a division of P865.
- **P865** — US Patent 5,175,865, W. Daniel Hillis, *Partitioning the
  processors of a massively parallel single array processor into
  subarrays selectively controlled by host computers*, Thinking Machines
  Corporation, 1992.
- **P547** — US Patent 5,148,547, Brewster A. Kahle, David C. Douglas,
  Alex Vasilevsky et al., *Method and apparatus for interfacing bit-serial
  parallel processors to a coprocessor*, Thinking Machines Corporation,
  1992.
- **P105** — US Patent 5,261,105, D. Potter, T. J. Moser, *System for
  transferring blocks of data among diverse units having cycle identifier
  signals to identify different phase of data transfer operations*,
  Thinking Machines Corporation, 1993.
- **P235** — US Patent 4,984,235, W. D. Hillis et al., *Method and
  apparatus for routing message packets and recording the routing
  sequence*, Thinking Machines Corporation, 1991.
  Cited by column; research survey §16 identifies the copy used.
- **AS851** — Texas Instruments, *SN74AS850A, SN74AS851B 1 of 16 Data
  Selectors/Multiplexers with 3-State Outputs*, SDAS154A, December 1983,
  revised January 1990, 11 pp. (SHA-256
  `8a5bec318923395fbe81321c9e2719ac887699091dc05ce6c4e86f4e984fbfa8`,
  research survey §16). PDF pages.
- **AMD88** — Advanced Micro Devices, *32-Bit Microprogrammable Products:
  Am29C300/29300 1988 Data Book*, 691 pp.
  `bitsavers.trailing-edge.com/components/amd/bitslice/1988_AMD_32-Bit_Microprogrammable_Products_Am29C300_29300_Data_Book.pdf`
  (SHA-256 `c125ee9170f7569168cd342506154a3729cd00999c853e293b681731824e0d99`,
  research survey §16). Cited by the book's printed page; the Am29337
  bounds checker is pp. 3-104 to 3-109, PDF pp. 231-236.

The patents are cited by figure or column; research survey §14 and §16
identify the copies used by SHA-256.

### Recovered software

- **ARC611** — `bitsavers.trailing-edge.com/bits/ThinkingMachines/CM2/cmss611.zip`,
  directory `cmss611/extracted/`: CMOST 6.1.1 patch tape contents,
  including `cm-runtime-6104/` (driver source, headers, binaries,
  libraries, microcode), `cm-optional/` (microcode tools) and
  `cm-required/patch/` (the 6.1.04 patches).
  Paths in citations are relative to `cm-runtime-6104/` or `cm-optional/`,
  or name `cm-required` before a path within it.
- **ARC61** — `.../cmss61.zip`: SIMH images of the CMSS 6.1 base tapes.
  Tape 1 holds, among others, the installation scripts, the
  `cm-required` tree and the runtime file, a tar archive of the 6.1.04
  runtime. The first reading's 17 failed reads in that file cost it 512
  bytes each, counted between its headers, which leaves eight members
  short. Record content or the members' structure shows that each
  failed read lost one record at nine of the 14 places where the reading
  failed. At the other five, in `cmchmod` and `qdev`, it shows each
  member's total, and one record at each place rests on an inferred
  split. The other two readings lost all but two of the records the
  first reading lost. Merging the three completes only
  `sys/sun4-4.1/conf.c`, one record of which survives in a single
  reading; the other seven members remain short by 15 records in total
  (research survey §42, finding 7). Every member other than these eight
  is intact and is the same bytes in at least two of the tape's three
  readings. The intact members include programs the 6.1.1 patch does
  not replace, such as `bin.sun4/cm-config-lookup` (research survey §11,
  §29, §37, §41, §42). File 2
  of tape 2 is a tar archive of the `cm-optional` tree, with Lisp sources of the microcode
  assembler and of the Paris microcode and a second build of the 6104 image
  (research survey §13). Citations name the tape and the tree, then the path
  within the tree.
- **ARC612** — `.../cmss612.zip`, directory `cmss612/extract/`: CMOST 6.1.2.
- **SUNOS414** — SunOS 4.1.4 (Solaris 1.1.2) SPARC installation CD, 1994
  (research survey §9); paths are within its sun4m kernel build kit.
- **rev-4-uwdefs** — ARC611
  `cm-optional/uc-assembler/beta/f6101/rev-4-uwdefs-ram.sbin4`, the
  microword field definitions; cited for its documentation strings and for
  the field positions and codes decoded from it (research survey §13).

### Leads to read

- Patents: US 4,598,400 (Hillis, routing message packets); US 4,805,091
  (interconnecting processors in a hyper-dimensional array);
  WO 1988/008652 (routing message packets); US 5,050,069 (simulating
  m-dimensional networks in an n-dimensional network); US 4,827,403
  (virtual processor techniques); US 4,773,038 (simulating additional
  processors in a SIMD array).
- *Connection Machine Parallel Instruction Set* (rcsri.org, bitsavers).
- The *SPRINT Chip Specification*, which CMIS cites for SPRINT's RUG
  registers [CMIS pp. 23, 26], and the *Sprint User's Manual*, which the
  microword documentation cites for the floating-point fields
  [rev-4-uwdefs]; research survey §14 records the search that did not
  find a SPRINT specification. No source read expands the name SPRINT.
  *Inference:* VAS87 is the user's manual, or a draft of it; the parts
  of it that research survey §44 did not read remain a lead.
- *CM System Software: The Next Release*, T. F. Tabloski, August 31,
  1988, archive.org item `cmsystemsoftware00theo`: TMC's proposal for
  CMSS release 6. Its section 2.2 proposes replacing the large
  front-end daemon that loads microcode and attaches with a small
  initialization program, a driver and a library (research survey §37).
- *C\* Programming Guide*, *CM Fortran Programming Guide*, *\*Lisp
  Dictionary*.

---

# Appendices

## Appendix A. Key numbers

| Quantity | Value | Source |
|---|---|---|
| PEs per processor chip | 16 | [TS90 p. 95] |
| PEs per node (SPRINT section) | 32 | [CMIS p. 7] |
| Processor chips in a 64K machine | 4,096 | [TS87 p. 24] |
| Hypercube dimensions between chips | 12 (plus 4 on chip) | [TS90 p. 95; CMIS p. 40] |
| Memory data path per chip | 16 data + 6 ECC bits | [TS90 p. 92] |
| Memory bit-address width | 20 bits | [CMIS p. 7] |
| Memory per PE | 64 Kbit, 256 Kbit, up to 1 Mbit | [TS87 p. 24; CMIS p. 7; TS90 p. 12; PARIS60 pp. 700-701] |
| DRAM row and column | SPRINT's RAS/CAS register splits an address into a row and a column of 8, 9 or 10 bits each for 64 Kbit, 256 Kbit and 1 Mbit per PE, the column the low bits. *Inference:* the DRAMs take that split, which rests on SPRINT driving the DRAM address pins, and the sequencer's path gives the same split under the matching memory-size code, which rests on the inferred board wiring (section 5.3) | [ARC61 tape 2, cm-optional `diagnostics/sprint/f6100/indirect-address-tests.sbin4`, `diagnostics/microcontroller/f6100/uc-maddr.sbin4`] |
| PE flags | 4 (0 CARRY, 1 CONTEXT, 2 TEST, 3 OVERFLOW) + ZERO/SINK (7) | [CMIS p. 8 for the four names and ZERO/SINK; BETA p. 5 for flag 7 reading 0; ARC61 tape 2, cm-optional `defs/beta/f6101/chip-specification.sbin4` for the numbers] |
| ALU | 3 inputs, 2 outputs, two 8-bit truth tables | [TS90 p. 91] |
| Transposer size | 32 x 32 bits | [CMIS p. 8] |
| FPU registers | 32 | [CMIS p. 9] |
| FPU instruction | 9-bit static + 24-bit dynamic | [CMIS p. 9] |
| Sequencer registers | 64 | [IMP p. 11] |
| Sequencer stack | 33 entries | [rev-4-uwdefs; IDT410 p. 3] |
| Input FIFO | 512 words of 32 bits plus one parity bit in the chips, and a prefetched holding register: 513 words in all | [SEQSCH sheet 1; ARC61 tape 2, cm-optional `diagnostics/microcontroller/f6100/uc-fifo.sbin4`] |
| Micro-address width | 18 bits (driver view); 16 bits address the control store | [ARC611 `sys/cm.c`; SEQSCH sheets 23-25] |
| Scratch RAM | 16K words; 64K on a "REV 5" sequencer, which cold boot also accepts (section 16.4) | [IMP p. 21; ARC61 tape 2, cm-optional `defs/beta/f6101/constant.lisp`; RN612 p. 5; ARC611 `etc.sun4/coldboot-paris`] |
| Microword | four 32-bit words | [rev-4-uwdefs] |
| Control store | 64K microwords | [SEQSCH sheet 25] |
| Microcycle | 4 high-speed ticks normally (IMP p. 19: the most common length); one CM clock period, by five TMC sources (section 9.1); 5 to 12 or 14 by CLK CNTL; 8 for writes, page faults, refresh | [rev-4-uwdefs; IMP p. 19; section 9.1] |
| CM clock | 7 MHz (CM-2), 8 or 10 MHz (CM-200) | [RN611 p. 12] |
| Performance counter | 40 bits | [IMP p. 19] |
| FEBI register block | 64 KB, registers decoded over 1 KB windows | [ARC611 `sys/cmreg.h`] |
| Front-end transfer rate | 2.5-3.5 MB/s, no DMA | [OS88 p. 3] |
| Front ends per machine | 1-4 | [TS90 p. 22] |
| Sequencers per machine | up to 4 | [TS87 p. 30] |
| I/O channels | 2-16, one pair per 8K | [TS90 p. 99] |
| CMIO bus | 64 data + 8 parity + 8 control lines, 50 MB/s (64 MB/s in OS88), 16 devices | [TS90 pp. 101-103; OS88 p. 11] |
| Framebuffer | 2,048 x 1,024, 24 or 8 bits per pixel + 4-bit overlay | [TS90 pp. 115-116] |
| Front panel lights | 1 per processor chip (16 physical processors), 4,096 in a 64K machine, red, front and back | [TS90 p. 85; TR88 p. 7; PARIS60 p. 307] |
| Lights per subcube face | 512, two panels of 8 columns by 32 rows, one column per processor board (section 11.4) | [CMSPEC91 p. 1; HUDSON; HUDSONPH 32907926133] |
| Light pitch, vertical | 0.5 in between housings on a board's strip, two LED places per housing about 5 mm apart; *conflicting:* about 13.6 mm, estimated on photographs of lit doors (section 11.4) | [HUDSON; HUDSONPH 33337079670; THIELPH; MIMMSPH] |
| Light pitch, between columns | *inference:* about 20 mm, one card slot; *conflicting:* HUDSON gives 1 in (section 11.4) | [HUDSONPH 32907926133; HUDSON] |
| LED lens | round and domed; *estimate:* about 3 mm across, measured on a photograph (section 11.4; research survey §53) | [CHMPH -03] |
| Light display step | 120,000-count wait set by cold boot, three microwords per count; *inference:* about 51 ms at 7 MHz (section 11.4) | [ARC611 `etc.sun4/coldboot-paris`; ARC61 tape 2, cm-optional `paris/hardware/common/f6101/blinking.lisp`] |
| Cabinet (CM-2) | a cube of about 1.5 m made of eight subcubes; 56 x 56 x 62 in for 16K-64K; *conflicting:* MoMA's record, second-hand, gives 62 x 58 x 57 in | [TR88 p. 7; CMSPEC91 p. 2; MOMA] |
| Cabinet exterior | *estimates* measured on photographs: plinth about 0.13 m tall, set back about 0.1 m; band between the levels about 0.11 m; channel between the columns about 0.12 m; doors about 0.65 x 0.67 m; the lights' grid about 0.055 m off each door's centre toward the channel (section 11.4; research survey §53) | [MIMMSPH; THIELPH; THIELBW] |
| DataVault | a curved cabinet about three quarters of the CM-2's height; *estimates:* 1.13 m tall (THIELPH) and 1.19 m (MIMMSPH), *conflicting* (section 11.2; research survey §53) | [TS90 p. vii, Fig. 11 p. 98; THIELPH; MIMMSPH] |
| Cabinet (CM-2a, 4K and 8K) | a single cube [THIELWEB]; *inference:* 26 x 26 x 43 in, CMSPEC91's size for 4K and 8K systems, which it gives without naming the model | [THIELWEB; CMSPEC91 p. 2; TS90 p. 12] |

## Appendix B. Where each topic is documented

| Topic | Best sources |
|---|---|
| Overview, organization, front ends, sections | TS87 chs. 2, 5; TS90 chs. 1-2, 10 |
| Bit-serial processor, nanoinstructions | BETA; TS90 §10.2; CMIS §2.2, §4.1; HA88; ARC611 `mop/beta` |
| Memory, pages, refresh, bounds | CMIS §2.1; IMP §6.5; rev-4-uwdefs; PARIS60 pp. 700-701 (the 6.1 release notes); SEQSCH sheets 20, 29, 43 |
| SPRINT and FPU | CMIS §2.3-2.4, §4.4-4.5; HA88; P547; WTL3132; WTL3164, with NS32580 and WT3X64; FPALG; TGF §4 |
| Router, NEWS, scans | TS90 §10.4-10.6; COMM; RTR89; STEELE86; CMIS §4.6 |
| Sequencer microarchitecture | the companion [The CM-2 Microcode](cm2-manual-microcode.md); SEQSCH; rev-4-uwdefs; IDT410; IDT402; TGF §4.3; IMP §4 |
| Macroinstructions, IMPs | IMP |
| CMIS | CMIS |
| Front-end interface | OS88; ARC611 `sys/`; VMEPH |
| Attach, boot, utilities | UG61 chs. 2-3; RN611; BUG612 |
| Configuration files | IG61 §7, §11 and appendix B; RN611 pp. 12-13; ARC61 tape 1, cm-required `configuration/sample-configuration.lisp`; research survey §35, §37 |
| Timesharing | OS88; TS90 §2.4; ARC611 `sys/cm.c`, `include/timeshare.h` |
| Paris | PARIS60; TS90 ch. 9; PRN51 |
| I/O, DataVault, framebuffer | TS90 chs. 11-14; TS87 ch. 8; GDI20; CSPH; SS89; SEQSCH sheets 2, 33, 40-42; ARC61 tape 2, cm-optional `graphics/framebuffer/f6102/`, `paris/hardware/io/f6102/`, `diagnostics/framebuffer/f6102/` |
| Front panel lights, cabinet | PARIS60 pp. 307, 591; BETA pp. 8, 29; DEF5 p. 12; TR88 p. 7; CMSPEC91; THIEL94; the photographs THIELPH, THIELBW, SGIPH, CHMPH, MIMMSPH, ICMPH, CM1PH; CM1OBS; CM1ACC; research survey §§25, 53, 60 |

How each fact is corroborated, and how much weight it bears, is in the
[evidence map](evidence-map.md).

## Appendix C. Layout of the recovered runtime

The `cm-runtime-6104` tree in ARC611 mirrors a front end's CM software
installation [ARC611]:

| Directory | Contents |
|---|---|
| `bin.sun4/` | user commands: `cmattach`, `cmpowerup`, `cmlist`, `cmcp`, `cmdd`, `cmtar`, DataVault copy tools |
| `etc.sun4/` | system programs: `coldboot-paris`, `cmverify`, `ts-daemon`, `cmts-admin`, accounting and logging daemons, DataVault utilities, `fsserver` |
| `include/` | `paris.h`, `cmrt.h`, `cmtypes.h`, `impctl.h`, `cmioctl.h`, timesharing and checkpoint headers |
| `lib.sun4/` | `libparis` (shared and static), `libparis2`, Fortran Paris library, CM Fortran run-time libraries for CM2 and CM200, checkpoint, front-end and file-system libraries |
| `microcode-cm2/`, `microcode-cm200/` | microcode images, symbol files, IMP libraries, trap tables |
| `sys/` | SunOS driver source, headers, kernel configuration for SunOS 4.1.1 and 4.1.2, `MAKEDEV` fragment |
| `man/` | manual pages |
| `nqsbin.sun4/`, `nqslib.sun4/` | NQS batch system |
| `microvax/` | DataVault file server programs |
| `install/` | installation scripts |

## Appendix D. Glossary

- **ALU/route cycle** — LOADA, LOADB, STORE followed by ROUTE; the unit of
  router work within a petit cycle.
- **Bank** — 4K PEs sharing an I/O controller's 256-bit path.
- **Beta chip** — the CM-2 processor chip (16 PEs and a router node). As a
  chip kind, the Beta is the kind whose serial number is 1, beside the
  Boxer and the Stud (section 18).
- **Bypass register** — SPRINT's untransposed 32-bit register.
- **C latch** — PE latch holding the original memory value, written back when
  the PE is deselected.
- **CMIOC** — CM I/O controller.
- **CMIS** — Connection Machine Instruction Set; low-level macroinstructions
  for the hardware.
- **CMOST** — the CM operating system software.
- **Cold boot / warm boot** — full initialization including microcode load
  and memory clear / sequencer reset only.
- **Combining** — merging router messages addressed to the same processor.
- **Context flag** — the flag that decides whether a PE's results are kept.
- **Cube swap** — direct exchange of data across hypercube dimensions.
- **DataVault** — CM disk storage system.
- **Dispatch code** — the 12-bit number in bits 31:20 of a
  macroinstruction's first FIFO word that selects the microcode routine.
- **Dynamic / static FPU instruction** — the 24-bit and 9-bit halves of a
  Weitek instruction.
- **FEBI** — Front-End Bus Interface.
- **Field** — consecutive bits at the same address in every (virtual)
  processor.
- **Fieldwise / slicewise** — a value stored down one PE's bits / in one
  32-bit memory word.
- **Flipper** — the on-chip permutation circuit for the low four cube
  dimensions and NEWS moves within a chip.
- **GBUS** — the bus between the Nexus and each sequencer.
- **Geometry** — the NEWS grid shape of a VP set.
- **HBUS** — the bus between the FEBI and the Nexus.
- **IFIFO / OFIFO** — the sequencer's input and output FIFOs.
- **IMP** — Internal Macroinstruction Procedure; a macroinstruction sequence
  run inside the sequencer.
- **llsr** — an ALU/route cycle of the 1991 router microcode: a LOADB, a
  LOADA, a STORE and a ROUTE, at least four microinstructions; the llsr
  of cycle c is the one whose ROUTE carries `cycle` c (section 7.2).
- **Macroinstruction** — a call from the front end to a microcode routine.
- **MADDR** — the sequencer's memory-address register.
- **Microinstruction** — one word of sequencer microcode.
- **Nanoinstruction** — the per-cycle instruction broadcast to the
  processor chips, SPRINT and FPU.
- **NEWS** — nearest-neighbor grid communication (north, east, west, south).
- **Nexus** — crossbar between front ends and sequencers; it also supplies
  the sequencers' clocks.
- **Node** — two processor chips, memory, SPRINT and FPU (32 PEs); CMIS's
  "SPRINT section".
- **Page fault** — a DRAM access to a new row, which lengthens the cycle.
- **Paris** — PARallel Instruction Set, the CM-2's low-level programming
  library.
- **Partition** — the set of sequencer sections a user is attached to.
- **Petit cycle** — one round of router operation.
- **PEAC** — the slicewise CM Fortran assembly language.
- **RUG** — a register block reached by special nanoinstructions, in both
  the Beta chip and SPRINT (in SPRINT, ten registers, among them the
  configuration register).
- **Scratch RAM** — the sequencer's data memory, 16K words by the IMP
  manual, 64K words on the sequencer the 1991 definitions call rev 5.
- **Sequencer** — the microprogrammed controller of a sequencer section; the
  "microcontroller" or "UCC".
- **SPRINT** — the floating-point interface chip with transposers.
- **Transposer** — a 32 x 32 bit array converting between fieldwise and
  slicewise data.
- **VP, VP set, VP ratio** — virtual processor, a set of them for one data
  set, and virtual processors per physical processor.
- **WCS** — writable control store.

## Appendix E. Argument layouts of the cold-boot macroinstructions

The routines `coldboot-paris` issues after the download (section 16.4)
send these words through the input FIFO. The first word of every routine
holds the routine's dispatch code in bits 31:20, the value the symbol
file gives the routine (section 15.3), and its first argument, or 0, in
bits 19:0. A further word is in one of two formats [ARC61 tape 1,
cm-required `hardware/vmefebi/f6100/vmefebi-code.lisp`; companion
[section 7](cm2-manual-microcode.md#7-dispatch-codes)]:

- **12/20**: a 12-bit field in bits 31:20 and a 20-bit field in bits
  19:0;
- **16/16**: two 16-bit fields, in bits 31:16 and 15:0.

The table gives the further words' fields as high : low, and a value
split across a 16/16 word as bits 31:16 : bits 15:0. "Raw" words are
32-bit words that the host writes after the routine's own words. The
layouts are those of TMC's generated host stubs, and `coldboot-paris`
writes the same words, field for field [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-entrypoints.lisp`,
`paris/hardware/sprint/f6100/sprint-entrypoints.lisp`,
`paris/hardware/integer/f6101/integer-entrypoints.lisp`,
`paris/hardware/mechanisms/f6101/mechanisms-entrypoints.lisp`,
`paris/hardware/news-scan/f6100/news-scan-entrypoints.lisp`,
`paris/hardware/random/f6102/random-entrypoints.lisp`,
`paris/hardware/router/f6102/router-entrypoints.lisp`,
`paris/hardware/io/f6102/io-entrypoints.lisp`,
`imps/f6102/imps-entrypoints.lisp`; ARC611 `etc.sun4/coldboot-paris`,
static analysis; research survey §22, finding 1]. Field names follow the
stubs' argument names. Section 16.4 gives the values cold boot passes.

| Routines | Word 1, bits 19:0 | Formats of further words | Further words, high : low | What comes back |
|---|---|---|---|---|
| CLEAR-CM-MEMORY | word count | 12/20 | 0 : start address | one 32-bit word, the end address (count plus start) |
| CLEAR-TA, CLEAR-TB | address of a zeroed 32-bit word | none | | nothing |
| CLEAR-UC-SCRATCH-RAM, FB-READ-BYPASS, FB-READ-BYPASS-R1, FB-WRITE-BYPASS, FB-WRITE-BYPASS-R1, FIND-UC-CHIP-OFFSET-INTERNAL, INIT-WTL3132-MODE-REG, OCMI::SET-CONTEXT, PHYSICAL-SET-CONTEXT, RESET-2901-REGISTERS, ROUTER-INIT-CODE, WTL3164-INITIALIZE, ZERO-UC-SCRATCH-ADDRESS, ZERO-UC-SCRATCH-RAM | 0 | none | | nothing |
| EXECUTE-LOADA | source address | 16/16 | 0 : instruction | nothing |
| EXECUTE-LOADI | source address | 16/16 | data : chip select | nothing |
| EXECUTE-READ | source address | 16/16 | 0 : chip select | one word, of which the stub returns bits 15:0 |
| EXECUTE-READ-32 | source address | 16/16 | 0 : chip select | one 32-bit word, read as two halves |
| EXECUTE-ROUTE | buffer address | 16/16 | instruction : odd, which the stub sets to instruction bit 15 | nothing |
| EXECUTE-RUG | source or destination address | 16/16 | instruction : write enable, which the stub sets to 1 when the instruction's RUG operation is 1 or 3 | nothing |
| EXECUTE-WRITE | destination address | 16/16 | data : chip select | nothing |
| GET-SCRATCH-RAM-COUNTER | 0 | none | | one word, of which the stub returns bits 15:0, the scratch-RAM counter |
| IMP-RECEIVE-%IMP-SP | 0 | one raw word | the IMP stack pointer (section 13.4) | nothing |
| INITIALIZE-IDENTITY-VARIABLES-INTERNAL | memory address of the identity constant | 16/16 | value bits 31:16 : bits 15:0 | nothing |
| IO-WRITE-REGISTER-INTERNAL | backplane mask × 4 + I/O board | 16/16 | register : value | nothing |
| LOAD-FOUR-VP-REGISTERS | destination increment | 16/16, 16/16 | source-2 increment : source-1 increment; 0 : source-3 increment | nothing |
| LOAD-VP-FLAG-REGISTERS | context-flag base | five 12/20 | 0 : context increment; 0 : overflow-flag base; 0 : test-flag base; 0 : carry-flag base; 0 : other increment | nothing |
| LOAD-VP-RATIO | virtual-processor ratio | none | | nothing |
| LOAD-WTL3132-REG-FILE | address of the data to load | none | | nothing |
| MB-READ-BYPASS, PHYSICAL-STORE-CONTEXT, SET-FIRST-PROC-ON-CHIP, WTL3164-STORE-MODE-REGISTERS | destination address | none | | nothing |
| MB-WRITE-BYPASS, MB-WRITE-CONDITION, MB-WRITE-STATUS, MB-WRITE-TA, MB-WRITE-TB, MB-WRITE-TC, MB-WRITE-TD, PHYSICAL-LOAD-CONTEXT, PHYSICAL-LOAD-CONTEXT-ALWAYS, RESET-HEART | source address | none | | nothing |
| PHYSICAL-CUBE-SWAP-INTERNAL, PHYSICAL-GRAY-TO-CUBE, PHYSICAL-LOGNOT, PHYSICAL-LOGXOR-ALWAYS | destination address | 12/20 | length : source address | nothing |
| PHYSICAL-EXECUTE-LOAD-LOAD-STORE | A address | 12/20, 16/16, 16/16 | route-cycle flag : B address; LOADA instruction : LOADB instruction; 0 : STORE instruction | nothing |
| PHYSICAL-FLIP-INTERNAL | destination address | 12/20, 16/16 | length : source address; FLIP1 mask : FLIP0 mask | nothing |
| PHYSICAL-LOAD-CONSTANT-16 | destination address | 12/20 | length : 16-bit value | nothing |
| PHYSICAL-MOVE, PHYSICAL-MOVE-ALWAYS | destination address | 12/20, 12/20 | 0 : source address; 0 : length | nothing |
| PHYSICAL-MOVE-CONSTANT-ALWAYS | destination address | 16/16 | the two halves of a constant, the stub's low half in bits 31:16; *unknown* which half the microcode takes as high | nothing |
| PHYSICAL-MOVE-CONSTANT-ZERO-ALWAYS | destination address | 12/20 | 0 : length | nothing |
| PHYSICAL-TRANSPOSE-DATA-IN-MEMORY-TA | destination address | 12/20 | 0 : source address | nothing |
| PHYSICAL-WRITE-PROCESSOR-N | processor address | 12/20, 12/20, then raw words | 0 : destination address; 0 : length; then the data, one raw word for a length of up to 32 bits | nothing |
| READ-RUG | destination address | 16/16 | 0 : register number × 16 | nothing |
| READ-SAVED-GLOBAL | 0 | none | | one word; the stub returns whether bits 15:0 are nonzero |
| SET-PHYSICAL-REGISTERS | router dimensions, the number of cube dimensions above the chip | 12/20 | 0 : chip offset | nothing |
| SET-SCRATCH-RAM-COUNTER | counter value | none | | nothing |
| SET-UC-GLOBAL-OUT | source of global output: 0 the CM, 1 the source the stub calls `:sr` | none | | nothing |
| SET-UC-IO-SELECT | I/O select value | none | | nothing |
| SET-UC-MADDR-BOUNDS, SET-UC-SCRATCH-BOUNDS | 0 | 16/16, 16/16 | lower bound bits 31:16 : bits 15:0; upper bound bits 31:16 : bits 15:0 | nothing |
| SET-UC-PAGE-MODE | 0 normal, 1 always fault, 2 never fault | none | | nothing |
| SET-UC-TRAP-ENABLE | 1 enable, 0 disable | none | | nothing |
| SPRINT-READ-RUG-TO-MEMORY-INTERNAL | destination address | 12/20 | 0 : read instruction, SPRINT register × 2 + 1 | nothing; the value lands in memory |
| SPRINT-WRITE-RUG-INTERNAL | write instruction, SPRINT register × 2 | 16/16 | value bits 31:16 : bits 15:0 | nothing |
| TEST-MICRO-FOR-STATIC-MSH-ECO | 0 | none | | one 32-bit word, 0 when the sequencer has the change of companion section 3.12 |
| UNSIGNED-WRITE-SLICE-32-ALWAYS-INTERNAL | memory address | 16/16 | value bits 31:16 : bits 15:0 | nothing |
| WAIT-UNTIL-IFIFO-EMPTY | 0 | none | | one word, of which the stub returns bits 15:0; cold boot ignores it |
| WRITE-RUG-IMMEDIATE | source address | 16/16 | register number × 16 : data | nothing |
| WRITE-SLICE-16-ALWAYS | memory address | 16/16 | zero-first flag : 16-bit data | nothing |
| WRITE-TO-UC-SCRATCH-RAM-INTERNAL | scratch-RAM location | 16/16 | value bits 31:16 : bits 15:0 | nothing |

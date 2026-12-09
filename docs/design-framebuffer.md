# Framebuffer and I/O system design

The CM-2's framebuffer is a board in one of a backplane's two I/O slots.
It holds 2,048 × 1,024 pixels in three 8-bit colour buffers and a 4-bit
overlay, receives whole blocks of 8 × 4 pixels from the 256 processor
chips of one half of its backplane over their I/O pins, and drives a
monitor through 256-entry colour tables (manual §11.3). Thinking
Machines' microcode reaches it through the microword's I/O controls,
which read and write the board's registers and move blocks, and TMC's
display libraries put the demos' pictures on it: CMFB, the Generic
Display Interface, \*Render and \*Graphics (research survey §58). This
document specifies how cm2 models the I/O system and the board, and how
the picture reaches the host. The I/O system is an array part present on
every machine. It decodes the I/O controls and the I/O select register,
which the bundle carries as it carries chip select; it models the
register bus, which a register read releases and a selected board
drives; and it holds at most one framebuffer. The board's model covers
what TMC's software observes: its registers, its scratch memory, the
transfer engine that steps through video memory, block transfers through
the chips' I/O pins, word transfers through a register port, and a
vertical-sync bit computed from its section's clock. The key idea is
that the board is one more part behind the one nanoinstruction
interface, and the only thing it adds to the chips is a per-chip I/O
line that block commands set and LOADA reads: a bundle that does not
command the board steps exactly as it does on a machine without one, so
every fast path keeps its coverage. The colour tables and the scan-out
pointer are observation-only state, which a renderer turns into a
picture only when an observer asks for one: inspection, `-G` and the
front-panel viewer.

Decisions every reader must know:

- **The I/O bus is modeled on every machine** (decision D33). The I/O
  part is present and modeled in every configuration, with no board
  (`io none`) or with one framebuffer (`io framebuffer:B:I`). A register
  read that no board answers reads 0xFFFF, on a present backplane or an
  absent one (sections 6.2, 6.3). The board's storage, about 8.1 MiB,
  exists only on a machine whose configuration names a board
  (section 5.7).
- **The I/O ready line reads 1 on every machine** (decision D34). Branch
  condition 4 is true, condition 11 false and UCSR0 bit 15 set; no slot
  raises `io-absent`, a retired stop (section 6.11).
- **The I/O select register is a bundle member**, as chip select is: the
  I/O part reads the select from the bundle and from nothing else
  (sections 5.2, 6.2).
- **A register read is a read of the section's instruction bus.**
  READ-REG releases the bus, the selected board drives it, and RDATA
  receives the word as it receives a READ's. The array admits no action
  that reads INSTR, and no second bus read, in a cycle that reads the
  bus, a rule it derives from what each action declares it reads, so a
  register read never shares its word with an operation that would read
  the board's word as its instruction. The rule that such a cycle
  samples the bus, and reads 0xFFFF where nothing drives it, lives in
  the one function that settles the bus, which both of the array's
  steps call (sections 6.1, 6.3; invariant F7).
- **The chips' I/O pins are per-chip array state**, which block commands
  set and LOADA reads. A LOADA therefore stays a bundle of the chips
  alone, and fusion and active skipping keep their coverage on a machine
  with a board (sections 5.3, 6.14; invariant F2).
- **The transfers take the one-pass step.** The I/O part's block
  commands and register writes give no rows, declare no bus and read no
  lanes, so the step bus by bus would call none of the part's rows,
  drive or resolve hooks, and the array's one-pass step takes them
  (decision D36; section 6.14). A full 8-bit frame is estimated at 0.14
  to 0.46 s of host time at 8,192 processors. On a machine of more than
  one backplane the library also swaps each backplane's data into the
  board's over the cube wires, words that take the one-pass step beside
  their cube bus, and those swaps dominate: about 2.9 to 3.6 s a frame
  at 65,536 processors (section 12.1).
- **The vertical-sync bit is a pure function of the board section's
  clock.** No raster state exists, and idle skipping stays exact
  (section 6.10; invariant F3).
- **The colour tables and the scan-out pointer are observation-only
  state**, fields of the board's state that only the renderer reads, in
  a file with no step hook; a differential test checks that no result
  depends on them (section 5.5; design §1.2; invariant F6).
- **The cheaper scope reaches the goal:** registers, transfers and
  scan-out, but no sync-generator timing, no error, NVM or diagnostic
  registers, and eight-plane block transfers only. Each case outside it
  is a modeled stop that names the case (section 1.5).
- **The configuration accepts every backplane the machine has.** Which
  gangs' hosts receive a register's value follows from the quarter tag
  of TMC's chip select. The gang of the board's section alone always
  receives it, and TMC's operating system requires a program that uses
  the board to be attached to that section (section 6.3; [OS88
  pp. 6-7]).
- **The picture reaches the host on the front panel's channel**, the
  project owner's choice (decision Q1, section 16.2). The panel sends
  the picture's changed tiles of 32 × 32 RGB pixels on the channel that
  carries the lights, at its version 3, the front panel page's version 2
  with the tiles; the viewer's page draws them, and `-G` writes the
  exact final picture to a file (sections 7.5, 7.6). The shared memory
  segment of `design-panel.md` §15.1, option B, and `-G` alone are
  rejected alternatives (section 15.7).
- **Every reading this document takes from the sources is listed with
  its evidence** (section 5.8), and a guest-controlled value reaches the
  board's memory only as an index the size of its structure
  (invariant F4).

## 1. Context

### 1.1 The problem

TMC's graphical demos run on the full-system route as far as their
display menu. C\* 6.0.3's `julia.cs` and `life.cs`, linked with the
Graphics 2.0 library, attach, cold boot, and then ask for the name of an
X display (research survey §58). The menu offers a framebuffer only if
the guest's CM configuration file lists one and the board answers a
presence test; otherwise it goes to the X prompt (research survey §58,
findings 7, 18, 19). The goal is that TMC's demos and libraries
(`julia.cs` and `life.cs` with the Graphics 2.0 library, \*Render,
\*Graphics) find a framebuffer in the display menu and draw on it, and
that the picture is shown on the host.

A model without an I/O system cannot get there, for three reasons:

- Its I/O controls act on nothing, so a register read leaves RDATA as
  it was, and the presence test compares the value it wrote with
  whatever RDATA last held.
- Its I/O ready line has no source, and every LOADA of TMC's transfer
  loops tests the line (research survey §58, finding 8).
- No state receives what the processors send, nothing drives their I/O
  pins, and nothing turns video memory into a picture.

### 1.2 Where it sits

The framebuffer sits in an I/O slot of one backplane and receives data
from that backplane's processors over 256 I/O lines; processors elsewhere
first send their data to those processors through the router (manual
§11.3). The front end reaches the board only through microcoded routines,
never through a SunOS device (research survey §58, finding 22). In cm2:

- **The I/O system is the array part `CM2_ARRAY_PART_IO`**, an entry of
  the parts' closed enumeration (`design-array.md` §7.2). It owns the
  bundle fields `io_cntl` and `io_select`, reads `instr` in its decode
  and the MADDR lines in its receive, through `array_step_maddr()`
  (decision D35), and reaches its own section only.
- **The sequencer** forms the bundle, the I/O select register among its
  members (`design-microword.md` §5.2), and answers branch conditions 4
  and 11 and UCSR0 bit 15 from the ready line (`design-sequencer.md`
  §§5.4, 6.4).
- **The chips** load their I/O latch from their I/O line in a LOADA
  (`design-array.md` §§5.3, 6.3) and load the line's level from the I/O
  part in a block command's cycle (section 5.3).
- **The machine's inspection layer** serves the picture to observers
  outside the machine (decision D24; `design-panel.md` §§5.3, 7.2), and
  **the front-panel viewer** shows it (section 7.5).
- **The launcher's guest configuration generator** lists the board in
  the guest's CM configuration file (`design-frontend.md` §6.9).

The felink route, the vme-remote protocol and the guest network are
unchanged: the picture never crosses them, and the X path that the guest
network serves needs no board (research survey §58, finding 21;
`design-frontend.md` §6.14).

### 1.3 Terms

- **Backplane:** one of the eight backplanes of a full cabinet, numbered
  1 to 8 as TMC's configuration file numbers them. Sequencers sit in the
  odd-numbered backplanes and buffer boards in the even ones (manual
  §16.6). A backplane holds 8,192 processors on 512 chips, 16 processor
  boards of 32 chips.
- **Own and buffered backplane:** sequencer u drives backplane 2u + 1,
  its own, and, in a section of 16,384 processors, backplane 2u + 2
  through a buffer board (inference `io-select-decode`, section 5.8).
- **Board, framebuffer:** the framebuffer module (manual §11.3). cm2
  models no CMIO controller, so "the board" always means the
  framebuffer.
- **I/O board number:** the number set in the board's DIP switches, 1 to
  3, which the configuration file calls `:io-board` (manual §16.6).
- **I/O select:** the sequencer's I/O select register. Its bits 9:2 are
  a backplane mask, bit k + 1 naming backplane k, and its bits 1:0 an
  I/O board number, 0 naming no board (research survey §58, finding 4).
- **The board answers** an I/O command when the command is issued in the
  board's section and that section's I/O select names the board's
  backplane and its I/O board number (section 6.2). Only a command the
  board answers reads or changes the board.
- **Register command, block command:** IO-CNTL codes 1 (READ-REG) and 2
  (WRITE-REG), and codes 3 to 6 (READ-BLOCK-A, WRITE-BLOCK-A,
  READ-BLOCK-B, WRITE-BLOCK-B). Code 7 is reserved (companion §3.11).
- **Bank:** one of a backplane's two halves of 4,096 processors on 256
  chips, A on processor boards 0 to 7 and B on boards 8 to 15. TMC's
  software calls it a wedge (manual §11.1, an inference there).
- **I/O line:** a chip's I/O pin as the backplane connects it, the pin
  that is also the chip's global pin (manual §11.1).
- **Block, superword:** video memory is 1,024 lines of 2,048 pixels in
  blocks of 8 × 4 pixels, 256 blocks to a row of blocks and 65,536 in
  all. A superword is one block's eight planes of one buffer: 256 bits,
  one per I/O line of a bank (research survey §58, finding 8).
- **Quarter block, half block:** one 8-pixel row of a block, and two
  rows of it. The transfer engine counts its address in quarter blocks;
  the serial port moves a half block of one plane (section 6.5).
- **Serial port:** the register VMEM-PORT, which reads or writes 16
  pixels of one plane (research survey §58, finding 8).
- **Scratch memory:** the board's memory of 16-bit words, which the
  register SCRATCH-PORT reaches at the address AUTOINC holds (research
  survey §58, finding 10).
- **Readback register:** register 0x30, INSTR-READBACK, whose value a
  register read drives onto the bus (section 6.3).
- **Raster:** the vertical-sync signal that STATUS bit 6 shows, as a
  function of the board section's count of clocked bundles
  (section 6.10).
- **Scan-line table:** a table in scratch memory with two words per
  displayed line, the line's first block and a tag (research survey §58,
  finding 11).
- **Display state:** the colour tables and the scan-line table's
  address, the board's observation-only fields (section 5.5).
- **Picture:** the RGB image that a monitor attached to the board would
  show, as the renderer computes it (section 6.12).
- **Tile:** a square of 32 × 32 pixels of the picture, the unit in which
  the front panel compares and sends it (section 7.5).
- **Generation:** a count of the write commands the board has answered
  and of restores, which tells an observer whether the picture may have
  changed (section 5.6).
- **Gang:** sequencers that one front end drives together through the
  Nexus, in lockstep (`design-partitions.md`).

### 1.4 What it builds on

- **The array's parts** (`design-array.md` §7.2): decode, drive,
  receive, commit and value hooks; the reach rules; the one-pass step,
  which takes every bundle in which the step bus by bus would call no
  part's rows, drive or resolve hook (decision D36; `design-array.md`
  §6.12, invariant I20); the owner test, which keeps a bundle with an
  acting part out of fusion and the audits (`design-array.md` §§6.14,
  6.17); the per-chip source fields that serve inference detectors
  (`design-array.md` §5.3).
- **The instruction bus and the read-data pipeline** (`design-array.md`
  §§6.1, 6.8, 6.10): a READ in which nothing drives a section's bus reads
  0xFFFF (`undriven-bus-ones`), and a READ's word reaches RDATA two
  cycles after the READ (`read-data-timing`). Both steps settle a
  section's bus through one function, `settle_instr_bus()`
  (`design-array.md` §6.12).
- **The I/O latch and Cube-In** (`design-array.md` §§5.3, 6.9): LOADA
  loads the latch from the pin, and a cube transfer with write dimension
  29 copies it into a processor's Cube-In latch. With no device the pin
  reads 0 (`io-pin-released`).
- **The bundle's generation from the field table** (design §4.1;
  `design-microword.md` §5.2), with provenance bits for values that may
  rest on a contested reading of their word (`design-microword.md` §6.5).
- **The decode's purity** (decision D35; `design-array.md` §6.18): a
  part's decode sees the MADDR lines as 0 and its configuration as the
  copy the array froze at creation, and a part that needs the lines reads
  them in the step through `array_step_maddr()`.
- **The Nexus's read arbitration** (`design-partitions.md` §6.3,
  invariant M8): which member of a gang answers the host's POP, by the
  quarter tag stored with the oldest output word.
- **The state schema** (decision D27; `design-state-schema.md`) and the
  parts' saved forms in snapshots (decision D28; `design-array.md` §7.8).
- **The inference registry and its one recorder** (decision D7;
  `design-array.md` §7.4), and the rule for observation-only state
  (design §1.2).
- **The front panel's inspection handle and observer hook**, which `-G`
  uses too, and **its outbox, channel and viewer** (decision D24;
  `design-panel.md` §§5.3, 5.4, 6.3, 6.4, 6.8, 6.10, 7.2).
- **The guest configuration generator** (`design-frontend.md` §6.9).

### 1.5 Scope, and the cheaper scope

This document models what TMC's 1991 software observes of the board, and
no more:

- the register protocol over IO-CNTL and the I/O select, on every
  machine;
- the registers the library uses (research survey §58, finding 6), the
  readback echo and the presence test;
- scratch memory through AUTOINC and SCRATCH-PORT;
- the transfer engine's stepping through video memory, superword writes
  and reads through the chips' I/O lines with the read's one-deep pipe,
  and the serial port;
- STATUS: the vertical-sync bit from the board section's count of
  bundles, and constant idle, error-free values in the other bits;
- LUT-GO and LOAD-START-POINTER as observation-only state, and scan-out
  to a picture;
- the always-ready line.

That is a cheaper scope than the whole board, registers, transfers and
scan-out without the sync generator's timing, and it reaches the goal.
What it leaves out, and why:

| Left out | Reason | What a guest that uses it meets |
|---|---|---|
| The sync generator's timing: CRTC registers 16 to 26, its reset code, the horizontal values | TMC's software only waits for vertical sync, whose period the raster fixes; the part and its units are unknown (research survey §67, finding 10) | writes are accepted and change nothing |
| Error, NVM and diagnostic registers 0x03, 0x08, 0x09, 0x0C and 0x0D, and XFERCNTL bit 12 | the library names them and uses none (research survey §58, finding 6) | the modeled stop `part-unmodeled` |
| Reads of registers other than STATUS, the readback register and the two ports | no source says what such a read returns | the modeled stop |
| Plane groups other than eight planes ending at plane 7 | only machines of fewer than 4,096 processors send four or two planes, and cm2 configures none (research survey §67, finding 6) | the modeled stop |
| Wide transfer mode, SYSCNTL bit 0 | the live library never sets it (research survey §67, finding 10) | the modeled stop, at a superword access |
| A board that drops I/O ready; transfer-pending and LUT-GO-pending timing | no source says when; a board that is always ready runs TMC's loops at the time their clock fields set (research survey §67, finding 8) | the line and the status bits read ready |
| Genlock, special-8 and the meaning of the NTSC replication rule | unexplained by any source found (research survey §67, finding 10) | ignored by scan-out, a labelled reading |
| More than one I/O board, and CMIO controllers | TMC's demos need one framebuffer; the configuration reserves a list form for several (design §9.4) | refused by the configuration's parser |

A still cheaper scope, superword writes without reads and no serial
port, is not taken (section 15.10). The read path adds the read pipe and
one entry of the chips' decode (section 6.7) to what the write path
needs; the library's READ-ALWAYS and `cmdisplay2tiff` use it; and it lets
one guest program check the whole transfer path by writing a pattern and
reading it back (section 11.5). The serial port carries WRITE-PIXEL,
READ-PIXEL and the cursor (research survey §58, finding 8), and costs one
access function.

### 1.6 What the sources leave open

Research survey §67's closing list and its review notes name the
inferences this design must carry. Each has an entry in section 5.8, or
the table says why it needs none:

| Open point | Reading taken | Entry |
|---|---|---|
| Bank gating: which processors' lines a block command reaches (research survey §67, findings 1, 2) | the A forms reach bank A of the board's backplane and the B forms bank B, and the board treats both alike | `io-block-lines` |
| Where within the word the board drives the lines (§67, finding 3) | a READ-BLOCK's levels hold until the section's next block command | `io-block-lines` |
| The stepping rule (§67, finding 5) | every WIDTH-th access adds OFFSET and every other access its own step, the one reading that fits the library's three cases | `fb-stepping` |
| The address past the end of video memory (§67, finding 5) | it wraps modulo 2^18 quarter blocks | `fb-address-wrap` |
| The plane mapping (§67, finding 6) | board b feeds plane b in the eight-plane group ending at plane 7 | `fb-plane-map` |
| The one-deep read pipe (§67, finding 3) | each READ-BLOCK drives the superword that the previous one fetched | `fb-read-pipe` |
| 0xFFFF for an empty slot on a present backplane, while an absent backplane reads garbage (§67, finding 7) | 0xFFFF in both cases: the garbage has no value a source gives | `undriven-bus-ones`, widened (decision D33) |
| Which member of a gang answers the host after an I/O register read, whose chip select holds the board's backplane pair in bits 11:10 (§58, finding 4) | the quarter tag of the push, the chip-select bits above the section's chips, and the gang's lowest member for a tag outside the gang (section 6.3) | `nexus-read-arbitration` (`design-partitions.md` §6.3) |
| RDATA timing and the copy into 0x30 (§67, finding 7; §58, finding 5) | a READ's two cycles; a register read loads 0x30 | `read-data-timing`; `fb-readback-copy` |
| An always-ready board (§67, finding 8) | the line reads 1 on every machine | `io-ready-always` (decision D34) |
| The Nexus combining ready across a gang (§67, finding 8) | moot: every sequencer's ready is 1 | none (section 6.11) |
| The CRTC's vertical values counting lines (§67, finding 10) | the sync pulse is 3 of a frame's 1,061 lines | `fb-status` |
| The CM-200 using the same protocol (§67, finding 12) | none: the configuration refuses the `cm-200` model (design §9.4), so no machine reaches the question | none |

The scan-out readings, the scan-line tags, zoom, the overlay and the
colour tables' layout, shape only the picture. They are labelled readings
of observation-only state, not registry entries (section 5.8).

## 2. Requirements

### 2.1 Functional

| # | Requirement |
|---|---|
| R1 | A configuration names its I/O system: `io none`, or `io framebuffer:B:I` for one framebuffer at backplane B with I/O board number I. The parser accepts every backplane the machine has and refuses any other, and a number outside 1 to 3 (section 5.1). |
| R2 | On every machine, IO-CNTL and the I/O select act as section 6 says: a register read releases its section's bus and reads 0xFFFF where no board answers; writes and block commands that no board answers change nothing. |
| R3 | The I/O ready line reads 1 on every machine: condition 4 true, condition 11 false, UCSR0 bit 15 set. |
| R4 | TMC's presence test finds a configured board from every gang whose host receives its section's word, the gang of the board's own section among them (section 6.3), and no board where none is configured (research survey §58, finding 7), so the display menu offers the configured board there and nothing else. |
| R5 | The board's registers, scratch memory, transfer engine, superword transfers in both directions, serial port and STATUS behave as section 6 says, so that the CMFB library's writes and reads, at both banks and from every backplane of the machine through the board's own, place and return the data that TMC's own diagnostics expect (research survey §67, finding 4). |
| R6 | Every guest action the model does not cover is a modeled stop naming the I/O system and the case. No guest action causes host undefined behaviour, a host crash, or an access outside memory the emulator owns. |
| R7 | The picture, as the board's state would show it on its monitor, is available to observers outside the machine through inspection and written to a file by `-G`, and the front-panel viewer shows it live, within about two panel frames of the check that finds it changed. |
| R8 | The guest's CM configuration file lists the configured board, so that TMC's libraries find it (research survey §58, finding 19). |
| R9 | Snapshots carry the board's state, and a restore resumes it bit for bit. |

### 2.2 Non-functional

- **Bit-exactness.** Every engine pair the project compares, with fast
  paths on and off, agrees on every result and on the board's state
  (section 11.7).
- **No cost without I/O work.** A bundle whose IO-CNTL is NOP takes the
  path it takes on a machine without the I/O part, on every engine; a
  LOADA's read of the I/O lines is its one added cost; and a machine
  without a board allocates, saves, compares, digests and restores no
  board state (sections 5.7, 12.1).
- **Memory.** The board's storage is about 8.1 MiB of host memory,
  allocated and charged to the budget only on a machine whose
  configuration names a board, and a board adds about 8.5 MB to a
  snapshot (section 5.7).
- **Determinism.** Nothing here reads host time; the raster counts
  bundles (decision D8).
- **Portability.** Plain C17 with no platform API (section 13).
- **Readability.** One table each for the registers, the configuration
  values and the readings, so that what a register or a value does is
  stated in one place (docs/style.md, readability standard).

### 2.3 Non-goals

- A CMIO controller, the CMIO bus, the DataVault, VMEIO and HIPPI.
- The board's diagnostic, error and stage registers, and its NVM.
- Timing that only a monitor needs: horizontal sync, blanking, the pixel
  clock.
- Exact overlay brightness: TS90 gives the overlay's brighter-than-white
  and darker-than-black values only as about 10% (manual §11.3), and the
  renderer draws white and black (section 6.12).
- A framebuffer on the X path: the guest network's X server is a
  separate route, which needs no board.
- Transfers faster than the one-pass step and the board's per-chip
  calls allow, and vertical-sync polls faster than the step bus by bus
  allows a register read on a machine with a board. Section 12.4 gives
  the remedies a measurement could call for (risk table, section 16.1).
- Faster backplane swaps. On a machine of more than one backplane TMC's
  library moves each backplane's data into the board's over the cube
  wires, words that keep the array's step bus by bus; their cost is the
  array's, not the I/O system's (section 12.1).

## 3. Design overview

### 3.1 The core idea

Four observations shape the design.

First, a board is an array part. It changes state only in bundles that
carry an I/O command; it reads the bundle's fields and the chips' state
before the step; and it gives the chips values through the value hook.
Everything the array guarantees for parts, the two-phase step, the reach
rules, the funnel for indices and the derivation of marks, then holds for
the board, which needs no mechanism of its own for any of them.

Second, a register read uses a bus the array resolves for the chips.
A READ makes a selected chip drive its section's instruction
bus and reads 0xFFFF when nothing does; a READ-REG makes a selected board
drive the same bus. One extension, an action flag that says the cycle
reads the bus, lets the read-data pipeline record a register's value as
it records a chip's word, with the same latency and the same 0xFFFF for
nothing. That 0xFFFF is exactly what TMC's presence tests and its
gang-wide vertical-sync wait need from an empty slot (research survey
§67, finding 7). Modeling that bus on every machine, with a board or
without one, makes the I/O system one model rather than two (decision
D33).

Third, the board's data path is the chips' I/O pin, which a LOADA
latches in a word after the block command that made the board drive it
(research survey §67, finding 3). If the pin's level lived in the
board's state, every LOADA on every machine would read a part's value,
pay a value-hook call for every chip, and fail the owner test, which
fusion and active skipping keep. The level lives in the chips' own state
instead, one I/O line per chip, which only a block command's cycle sets:
a READ-BLOCK from the board's value hook, a WRITE-BLOCK to released. A
LOADA reads it as it reads any element of its chip, and a bundle without
an I/O command never involves the board.

Fourth, the picture is not a result. The colour tables and the scan-out
pointer reach no register a program can read, so they are
observation-only state, which only the renderer reads, and the renderer
runs only when an observer asks for a picture.

### 3.2 Diagram

```text
  sequencer u: microword --> section record u of the bundle
     io_cntl (IO-CNTL)  io_select (I/O select 9:0)  maddr  instr
        |
        v
  [array step], section u's cycle
        |
        |  decode: the I/O part's slot (command, bank, select, value);
        |          the bus-read rule; the chips' read or write I/O-line
        |          entry for block commands
        |
        +-- READ-REG -----> bus read: the sequencer releases the bus;
        |                   the board, if selected, drives its readback
        |                   register; nothing drives -> 0xFFFF
        |                   --> read-data pipeline --> RDATA, 2 cycles on
        |
        +-- WRITE-REG ----> the board's register table --> registers,
        |                   scratch, serial port, LUT-GO, start pointer
        |
        +-- READ-BLOCK ---> chips of the named bank of the board's
        |                   backplane: I/O line <- the fetched superword
        |                   (value hook); the board fetches the next one
        |
        +-- WRITE-BLOCK --> the board: each bank chip's level (global
        |                   latch, Global-Enable) --> one block of video
        |                   memory
        |
        +-- LOADA --------> chips alone: I/O latch <- I/O line
        |
        v
  [I/O part]  io_state (schema): the board's backplane and number
              fb_board (schema), only with a board: registers, transfer
              address, scratch memory, video memory, colour tables,
              scan-out pointer
                           |
                           | between steps, inspection only
                           v
              fb_render() in fb_picture.c --> picture: RGB pixels
                           |
                    +------+-------------------+
                    v                          v
        panel: changed tiles after      -G: a PPM file at the
        frames                           run's end
                    |
                    v
        viewer: tile table --> event streams --> page: canvas card
```

### 3.3 Data flow

Follow TMC's library from the display menu to the screen on a machine of
8,192 processors with `io framebuffer:1:2`.

*Presence.* CMFB available-displays tests the configured board (research
survey §58, finding 7). Its write routine loads the I/O select with mask
bit 2, for backplane 1, and board number 2, loads MADDR with 0x30, and
issues WRITE-REG with a walking one on INSTR. The I/O part's decode reads
IO-CNTL 2 and INSTR. Section 0's receive reads the register number from
the MADDR lines, finds that the select names backplane 1, which section
0's sequencer drives, and the board's number, so the board answers: the
register table's entry for 0x30 stores the value in the readback
register. The library then writes 0xFFFF at select 0, which names no
board. Its read routine loads the select again, loads chip select with
the argument's bits 11:10, the board's backplane pair, here 0, waits
until the output FIFO can take a word, loads MADDR with 0x30 and issues
READ-REG. The part's action declares a bus read, so the sequencer does
not drive the bus; the board drives the readback register's value, the
read-data pipeline records the word, and two cycles later RDATA holds
it. After nine empty words the routine loads MADDR with 0x30 again and
issues a second READ-REG, which drives the same value; it pushes RDATA
to the output FIFO, and the library sees its value echoed and offers the
board in the menu.

*Initialization.* INITIALIZE-DISPLAY writes SYSCNTL with video off,
programs the sync generator, whose writes the board accepts and ignores,
writes a scan-line table into scratch memory through AUTOINC and
SCRATCH-PORT and its address to LOAD-START-POINTER, writes the colour
tables into scratch memory and touches LUT-GO, which copies them into the
display state, and clears every buffer with superword writes (research
survey §58, findings 10-13).

*A superword write.* The library writes XFERCNTL, WIDTH, OFFSET and
START-ADDRESS and touches SET-XFER-GO, which sets the transfer address
to four times START-ADDRESS. In each pair of the write loop a STORE
leaves each chip's data bit in its global latch, and the next word
carries a LOADA and WRITE-BLOCK-A. The board answers: it reads, for each
of the 256 chips of bank A of backplane 1, the chip's level, its global
latch where Global-Enable is set, writes the 256 bits into the eight
planes of one block of the buffer XFERCNTL names, and steps its address.
The chips' write entry releases every line of the section, with no call
to the I/O part.

*A frame.* `julia.cs` writes each frame into the spare buffer and swaps
buffers at a retrace: FB-UPDATE-HARDWARE polls STATUS until bit 6 reads
low, writes LOAD-START-POINTER, polls until bit 6 reads high, and writes
SYSCNTL (research survey §58, finding 11). Each STATUS read gives 0x003F,
with bit 6 set while the raster, computed from section 0's count of
clocked bundles, is in vertical sync.

*The screen.* The front panel offers frames at its own rate. At every
eighth frame it asks for the board's generation, and when the generation
differs from the one it last rendered, it asks the inspection handle for
the picture. The handle drains the array; the renderer walks the
scan-line table the display state points at, maps each pixel through the
colour tables, and fills 1,280 × 1,024 RGB pixels. The panel compares
the picture with what the viewer has, tile by tile, and after each frame
sends up to 640 changed tiles of 32 × 32 RGB pixels, so a whole picture
reaches the viewer in about two frames. The viewer keeps the latest
version of each tile and writes it to every event stream, and the page
draws the tiles into a canvas (section 7.5; `design-panel.md` §§6.3,
6.8, 6.10).

### 3.4 Where the pieces live

```text
include/cm2/
  config.h             cm2_io_config_t in the machine's configuration
  inspect.h            cm2_picture_t and the picture's inspection
                       functions (section 7.4)
src/io/
  io.h                 the machine's interface: io_part_params_t,
                       io_part_create(), io_part_free(), io_part_ops
  io_impl.h            the part's and the board's types, and the
                       functions the files of src/io/ share
  io.c                 the part's creation and step hooks: decode, the
                       select, drive, receive, commit, discard, the
                       value hook; its ops table
  fb.c                 the board: the register table, the transfer
                       engine, superword and serial accesses, scratch
                       memory, the pending command
  io_state.c           the snapshot hooks; no step hook (section 7.2)
  fb_picture.h,        the renderer and the picture's two readers; no
  fb_picture.c         step hook (sections 5.5, 7.4)
  io.schema            fb_regs, fb_board, io_state (section 5.4)
src/array/
  decode tables        the chips' I/O-line entries; LOADA's I/O latch
                       from the I/O line (section 7.2)
  decode               the bus-read rule, from reads_bus and reads_instr
                       (section 6.1)
src/sprint/, src/net/  reads_instr in SPRINT's and the router's actions
src/core/
  config.c             the io key (section 7.1)
  machine.c            creates the I/O part from the configuration
  inspect.c            the picture's inspection functions
src/seq/               the ready line, the I/O select's provenance bit
                       and the io-ready-always mark (section 7.3)
src/panel/
  panel.c, channel.c   tiles after frames; channel version 3
                       (`design-panel.md` §§5.4, 6.3)
tools/panel/
  lib/cm2panel/channel.rb   tile validation
  lib/cm2panel/server.rb    the tile table and its events
  web/picture.js            the page's picture card
tools/frontend/lib/cm2fe/
  guest_config.rb      the io entry: the :io-list property (section 7.8)
tests/
  test_io.c, test_fb.c, test_fb_picture.c, nano/io-*.cm2t,
  the panel's and the viewer's picture tests (`design-panel.md` §11)
```

## 4. Invariants

**F1. One funnel changes the board.**
- *Statement.* Every change to the I/O part's state is made by its
  commit hook, from the one pending command its receive hook computed
  from the bundle and the state before the step, or by its restore hook
  on a fresh machine.
- *Why it holds.* `io_state_t`, `fb_board_t` and `fb_pending_t` are
  written only by the receive and the commit, in `src/io/io.c` and
  `src/io/fb.c`, and by the restore hook in `src/io/io_state.c`, and the
  array calls the hooks only through the part table. Between bundles the
  part's self is reached only through `array_part_settled()` and
  `array_part_settled_at()` (`design-array.md` §7.8), which hand it out
  `const`, and the picture's readers in `src/io/fb_picture.c` take the
  board `const`.
- *What would violate it.* An inspection helper that writes a register;
  a hook of the part called outside the step and the snapshot hooks.
- *How it is checked.* The include check
  (`tests/check-frontend-includes.rb`), which reads the compiler's
  dependency files, admits `src/io/io.h` only in `src/io/`,
  `src/core/machine.c`, the test runner `src/array/testrun.c`, the
  generator (`src/array/generator.c`, and `cm2-bench` through
  `src/array/generator.h`) and the tests; `src/io/io_impl.h`,
  `src/io/io_context.h` and the schema's generated headers only in
  `src/io/` and the tests; and `src/io/fb_picture.h` only in
  `src/io/fb_picture.c`, `src/core/inspect.c`, `cm2-bench` and the
  tests. The import check (`tests/check-imports.rb`) lets no object of
  the library but inspection's reference the picture's functions, and
  the compiler's `const` checks the rest.

**F2. A bundle without an I/O command never involves the I/O part.**
- *Statement.* In a bundle whose clocked sections' records all hold
  IO-CNTL NOP, the I/O part's slot does not act, no chip action reads the
  I/O part's values, and the step takes the path it takes on a machine
  without the part: one-pass, fused, parallel, an idle copy or an audited
  repeat.
- *Why it holds.* The part's decode acts only on IO-CNTL codes 1 to 6;
  the chips' I/O-line entries are selected by IO-CNTL's block codes
  alone; a LOADA reads the I/O line, an element of its chip, not a
  part's value. The owner test (`design-array.md` §6.14) and the
  one-pass admission (`design-array.md` §6.12), which read only the
  cycle's slots and declarations, therefore give such a bundle the same
  answer with or without the part.
- *What would violate it.* The I/O line kept in the part's state; a
  decode that acts on a nonzero I/O select alone; a LOADA entry that
  declares the part among its value parts.
- *How it is checked.* A unit test runs `array_cycle_chips_only()` and
  `array_chips_alone()` over every opcode and field combination with
  IO-CNTL 0, on machines with `io none`, with `io framebuffer:1:2` and
  without the I/O part, and requires equal answers. The same test takes
  the I/O commands to the one pass: with IO-CNTL 2 to 6 on every machine,
  and with IO-CNTL 1 on a machine without a board, `array_chips_alone()`
  must give the answer it gives the same cycle with IO-CNTL 0; with
  IO-CNTL 1 on a machine with a board it must refuse; and the owner test
  must refuse every cycle with IO-CNTL 1 to 6 where the part is modeled.
  The engine-pair suites run with a board, with `array-chips-alone` on
  and off (section 11.4).

**F3. The raster is a pure function of the board section's clock.**
- *Statement.* STATUS bit 6, read in a bundle before which c bundles
  have clocked the board's section, is 1 exactly when c mod F < S, with
  F = 116,666 and S = 329 (section 6.10).
- *Why it holds.* No raster state exists. The receive computes the bit
  from `array_step_section_clock()` and the two constants
  `FB_RASTER_FRAME` and `FB_RASTER_SYNC`. Idle skipping advances section
  clocks in closed form (`design-array.md` §6.15), so a skipped stretch
  gives the bit a stepped one gives.
- *What would violate it.* A stored raster counter; a reading of modeled
  time, which the array does not see (decision D3), or of host time.
- *How it is checked.* A unit test of the bit at the frame's and the
  pulse's boundaries; a differential test of a vertical-sync wait with
  `array-idle-skip` on and off; the build's allowlist of host-time
  readings (decision D24).

**F4. Every guest-controlled index has the size of its structure.**
- *Statement.* The transfer address is 18 bits and video memory has 2^18
  quarter blocks; AUTOINC is 16 bits and scratch memory has 2^16 words; a
  register number indexes the register table only below 128; a chip's
  line is its index within its section modulo 256; the renderer reduces a
  scan-line table's address and a line's block address modulo the size
  of the structure they index where it forms them.
- *Why it holds.* Each index is formed by a mask or a modulo where it is
  computed (decision D12), and the schema's kinds bound the stored
  fields (u18, u16, u4).
- *What would violate it.* A 32-bit transfer address; a sum used before
  its mask.
- *How it is checked.* The random command generator and the fuzzed
  restore, under UBSan and ASan (sections 11.4, 11.6).

**F5. The board's state is canonical.**
- *Statement.* Every field holds a value below its width: an 18-bit
  address, overlay pixels below 16, 16-bit registers, booleans 0 or 1.
- *Why it holds.* The commit masks what it stores: an overlay byte is
  the low four bits of the levels or of the serial port's bits, and the
  address goes through `fb_step()`, which masks it. A restore admits
  nothing else, by the schema's generated checks (decision D27).
- *What would violate it.* A commit that stores all eight planes into the
  overlay; an address stored before its mask.
- *How it is checked.* The canonical-state test of section 11.2; the
  engine-pair comparison through the generated `differs`, after random
  command streams that write the overlay through both paths; the restore
  fuzzer (section 11.4).

**F6. No result reads the display state.**
- *Statement.* No sense output, register, cost or stop depends on the
  colour tables or the scan-out pointer.
- *Why it holds.* The board reaches a bus or a line through three paths
  only: the readback register a READ-REG drives, the fetched superword a
  READ-BLOCK drives, and the register table's read entries, which load
  the readback register (sections 6.3, 6.4, 6.7). None of them names a
  display field: no register read returns the colour tables or the start
  pointer, and register 0x06 has no read (section 6.4). The display
  fields are written by the commit's LUT-GO and LOAD-START-POINTER
  effects and read only by the renderer, in `src/io/fb_picture.c`, whose
  header the include check admits only in inspection, `cm2-bench`'s
  `io-render` and the tests, and whose functions the import check lets
  only inspection reference among the library's objects,
  and, with the rest of the board, by the snapshot hooks in
  `src/io/io_state.c`; neither file defines a step hook (section 5.5).
  That no step function reads the fields rests on that structure and on
  review, not on a type, and the test below catches any path that breaks
  it.
- *What would violate it.* A step hook that reads a display field; a
  read entry for register 0x06; a renderer call from a hook.
- *How it is checked.* A differential test runs one random command
  stream on two boards whose display states differ, by a LUT-GO and a
  LOAD-START-POINTER from different scratch words that are then
  overwritten, and requires every result and every other field of the
  state to agree, which fails for any path by which the display state
  reaches a result; and the import check.

**F7. At most one driver per section bus in a register read.**
- *Statement.* In a section whose cycle reads the bus, at most one
  driver drives it.
- *Why it holds.* The configuration admits at most one board, and the
  board drives only its own section's bus. Every action that can make
  something drive the bus, a READ's and a READ-REG's, declares
  `reads_bus`, and the array's bus-read rule admits one such action per
  cycle (section 6.1), so no READ shares a READ-REG's cycle. A READ's
  selection names one chip or one matrix board, and a READ-REG's select
  names at most one I/O board. The sequencer does not drive the bus in a
  cycle that reads it.
- *What would violate it.* A second board; an action that drives the
  instruction bus without declaring `reads_bus`; dropping the bus-read
  rule's clause against a second bus read.
- *How it is checked.* The resolver fails the array on a second driver
  (`design-array.md` §6.1) in every test; the bus-read rule's tests
  (section 11.2); the configuration's tests.

**F8. The picture is a pure function of the state.**
- *Statement.* The picture is a function of the board's state alone,
  its display fields among it, and rendering changes nothing.
- *Why it holds.* The renderer takes the board by `const` pointer, reads
  nothing else, and writes only the caller's buffers.
- *What would violate it.* A renderer that caches into the part's state.
- *How it is checked.* Rendering twice gives the same bytes; the state
  digest is the same before and after rendering; the picture after a
  restore equals the picture before the snapshot (sections 11.2, 11.4).

**F9. The engines agree on the board.**
- *Statement.* Every engine pair the project compares agrees on every
  result and on the board's state (section 11.7).
- *Why it holds.* The board's model is one code path shared by every
  engine. What it takes from the chips, a chip's global latch and
  Global-Enable, and what the chips take from it, the I/O line, are
  chip elements, which every engine pair compares.
- *What would violate it.* An engine that keeps the I/O line outside the
  item tables, or a fast path that skips an I/O-line entry.
- *How it is checked.* The differential suites of section 11.4.

**F10. Sections are machines.**
- *Statement.* The board belongs to the section that holds its backplane.
  A bundle that does not clock that section changes nothing on the board,
  and the board's raster counts only that section's bundles.
- *Why it holds.* The part's reach is its own section; its receive acts
  on the board only in the board's section; the raster takes that
  section's clock.
- *What would violate it.* A receive that acts on the board from another
  section's cycle.
- *How it is checked.* The sections-as-machines comparison of
  `design-array.md` (invariant I14), with a board in section 0 and in
  section 1 of a two-section machine.

**F11. The ready line has one value.**
- *Statement.* Condition 4 is true, condition 11 false and UCSR0 bit 15
  set, in every state of every machine.
- *Why it holds.* The sequencer reads a constant; no state holds ready.
- *What would violate it.* A ready value that depends on the board or on
  a transfer.
- *How it is checked.* The sequencer's unit tests over random states,
  and the gang test of section 11.5.

## 5. Data model

### 5.1 The configuration

The configuration's `io` key (design §9.4) names the machine's I/O
system: `none`, or `framebuffer:B:I`, one framebuffer at backplane B with
I/O board number I. Backplane B belongs to section u = ⌊(B − 1) / 2⌋ and
is that section's own backplane when B is odd and its buffered backplane
when B is even. The parser accepts I from 1 to 3, and every B the
machine has:

| `processors`, `sequencers` | Section size | Backplanes the machine has |
|---|---|---|
| 8192, 1 | 8,192 | 1 |
| 16384, 1 | 16,384 | 1, 2 |
| 16384, 2 | 8,192 | 1, 3 |
| 32768, 2 | 16,384 | 1 to 4 |
| 32768, 4 | 8,192 | 1, 3, 5, 7 |
| 65536, 4 | 16,384 | 1 to 8 |

The machine has backplane B when section u exists and B is odd or
section u has 16,384 processors, which agrees with the backplane masks
TMC's library expects for each machine size [`superword-io.lisp`,
FIND-HARDWARE-DESCRIPTION]. On a machine of several sections, which
gangs' hosts receive the board's register values depends on its
backplane; section 6.3 gives the rule, under which the gang of the
board's section alone receives them at every backplane. I = 0 is
refused: the libraries take the all-zero select for "no board", the Lisp
library refuses an `:io-board` that is not positive, and the model's
decode lets number 0 name no board (research survey §58, finding 19;
§67, finding 11).

```c
/*
 * The machine's I/O system, from the configuration's io key: no board,
 * or one framebuffer in backplane 1 to 8 (TMC's cabinet numbering, the
 * sequencers in the odd backplanes) with I/O board number 1 to 3.
 */
typedef struct cm2_io_config {
	bool		framebuffer;	/* one board is installed */
	uint8_t		backplane;	/* 1..8 when framebuffer, else 0 */
	uint8_t		board_id;	/* 1..3 when framebuffer, else 0 */
} cm2_io_config_t;
```

At creation the part derives from it and from the machine's sizes the
board's section u, its half h = (B − 1) mod 2 and the chips per section
C. The raster's two lengths are constants, since the configuration
accepts only the 7 MHz clock (design §9.4):

```c
/*
 * The raster at the 7 MHz clock, the only one the configuration accepts
 * (inference fb-status): a frame is a sixtieth of the clock's periods,
 * and its sync pulse 3 lines of the 1,061 a frame holds.
 */
#define	FB_RASTER_FRAME	116666u	/* bundles a frame: 7,000,000 / 60 */
#define	FB_RASTER_SYNC	329u	/* bundles of sync: 3 x 116,666 / 1,061 */
```

Both quotients are rounded down. On an engine-test machine the machine
line's `io` key takes the same values, and a line without it has no I/O
system (section 7.7).

### 5.2 The bundle's I/O fields

The I/O part reads four fields of each section record:

| Bundle field | Width | Owner; other readers | Idle | Meaning and source |
|---|---|---|---|---|
| `io_cntl` | 3 | I/O system; chips, for the I/O-line entries | 0, NOP | IO-CNTL-SF [companion §3.11] |
| `io_select` | 10 | I/O system | 0, no board | the I/O select register's bits 9:0 in effect for this bundle, after the issuing word's own load [SEQSCH sheet 33; research survey §67, finding 1] |
| `maddr` | 20 | memory; I/O system | — | in a register command, the register [companion §2.8]; the decode sees it as 0, and the receive reads the lines through `array_step_maddr()` (decision D35) |
| `instr` | 16 | chips; SPRINT, the router and the I/O system | — | in WRITE-REG, the value |

`io_select` is the one field of the bundle this document defines. Its
line in the field table, `research/microword-fields.txt`, follows
`io_cntl`'s, so the generated structures place the member there; it is
one line in the file and wrapped here:

```text
member cycle io_select 10 view cite=SEQSCH:sheet33 the I/O select register's
    bits 9:0 in effect for this bundle, after the issuing word's own load:
    the backplane mask in bits 9:2, bit k + 1 for backplane k, and the I/O
    board number in bits 1:0; read by the I/O system alone
```

The sequencer computes the view member `io_select` with its own next
state, as it computes chip select's: the register after the word's load
from the Y bus, YBUS-DEST-SEL 7 (`design-sequencer.md` §§5.1, 6.2). The
`loads` view member holds `CM2_PROVENANCE_IO_SELECT` for a word that
loads the register, and the `provenance` member, five bits wide, holds
it as bit 4, `IO-SELECT`, which the step driver records as
`io-select-same-word` in a cycle in which the I/O part acts
(section 5.8; `design-microword.md` §§5.2, 6.5). `seq_marks` holds
`IO-READY-ALWAYS` as bit 29 (section 6.11).

The member is a `cycle` member, not a second `select` member. Its value
means the same thing in every section, a set of backplanes and a board
number, and each section applies it to the backplanes its own sequencer
drives, as each section applies MADDR to its own memory
(`design-array.md` §5.1). The hardware decodes the mask in each
sequencer's IO SEL PAL, with that sequencer's ID [SEQSCH sheet 33]; a
bundle carrying each sequencer's decoded board selects would hold
different values in the records of a gang in every bundle after a
framebuffer access, since the register keeps its value, and the array
would decode each section of the gang apart from then on. The raw bits
are equal across a gang that loads them from one word of the input FIFO,
which TMC's routines do before every access.

The register keeps its value across a host reset, as chip select does
(`src/seq/state.schema`: `reset.host=keep`), so the members of a gang
formed without a cold boot can hold different selects. Their records
then differ in `io_select`, and the array decodes their sections apart,
each against its own select, which is what each sequencer's own register
does on the hardware. The first framebuffer routine the gang runs loads
every member's register from one word, after which the records agree
again; the design adds nothing for the interval, whose only cost is a
decode per section.

### 5.3 The chips' I/O lines

Each chip holds one element for its I/O line (`design-array.md` §5.3):

| Element | Width | Loaded by | Read by | Source |
|---|---|---|---|---|
| I/O line | 2: released, low or high; 3 is outside the element's bound | the I/O-line entries, in a block command's cycle: a READ-BLOCK's from the I/O part's value for the chip, a WRITE-BLOCK's released | LOADA: the I/O latch | research survey §67, findings 1-3 (inference `io-block-lines`) |

```c
/* A chip's I/O line, as the last block command of its section left it. */
typedef enum array_io_line {
	ARRAY_IO_LINE_RELEASED,	/* no board drives it; a LOADA latches 0 */
	ARRAY_IO_LINE_LOW,	/* a board drives 0 */
	ARRAY_IO_LINE_HIGH	/* a board drives 1 */
} array_io_line_t;
```

The chips' decode table for IO-CNTL has two I/O-line entries
(section 7.2). The read entry, selected by codes 3 and 5, READ-BLOCK,
declares the I/O part among its value parts and loads every chip of
each clocked section with `array_step_part_value()`'s answer for the
value kind `ARRAY_VALUE_IO_LINE` (`design-array.md` §7.2;
`design-router.md` §7.1). The write entry, selected by codes 4 and 6,
WRITE-BLOCK, loads every line released and reads no value. In a write
every chip drives its own pin, the global pin that is also its I/O pin,
and the board takes the levels [BETA pp. 7-9; manual §11.1] (research
survey §58, finding 8), so the board drives no line (`io-block-lines`),
and a value read there would answer released for every chip at the
cost of a hook call each. On an
engine-test machine without the I/O part the read entry's answer is 0,
released, as for every absent part, so every line stays released from
power-up with no rule of its own.

The line is the level the I/O system leaves on the chip's pin, not a
latch of the chip. Its power-up value, released, is what a line holds
while no board drives it, not a power-up content of the chip, so the
line has no written bit and a LOADA's read of it records no
`power-up-zero` (`design-array.md` §§5.3, 6.4). Without that rule every
LOADA on every machine would read an unwritten item, record the entry
and, under the strict switch, stop.

A LOADA loads the I/O latch with 1 where the chip's line is high and 0
otherwise, from the line before the step, as every load reads the state
before the step. The I/O latch's source field (`design-array.md` §5.3)
means "the I/O latch holds a value a LOADA took from a line no board
drove", which each LOADA sets or clears; a read of the latched value with
the field set records `io-pin-released`, as on a machine without a board.
A value a board drove carries no record at its reading: the readings it
rests on are recorded when the board drives it (section 5.8).

### 5.4 The board's state

`src/io/io.schema` declares the board's state under decision D27. Video
memory is held block-major: block b holds pixels 32b to 32b + 31, row y of
the block at 8y to 8y + 7, so a superword is 32 consecutive pixels and a
half block 16:

```c
#define	FB_SCRATCH_WORDS	65536u		/* AUTOINC's range */
#define	FB_PIXELS		2097152u	/* 2,048 x 1,024 */
#define	FB_BLOCKS		65536u		/* of 8 x 4 pixels */
#define	FB_QUARTERS		262144u		/* 2^18 quarter blocks */
#define	FB_REGISTERS		128u		/* register numbers below it */
#define	FB_LUT_BYTES		777u		/* 3 x 256 + 9 */

/* The pixel at x < 2,048, y < 1,024 of video memory. */
static inline uint32_t
fb_pixel_index(uint32_t x, uint32_t y)
{
	return (32 * (256 * (y >> 2) + (x >> 3)) + 8 * (y & 3) + (x & 7));
}
```

```text
output src/io/io_state_types_gen.h src/io/io_state_gen.h src/io/io_state_gen.c
include io/io_context.h
context io_context_t

owner fb_regs
	means The board's registers and its transfer engine's position.
reset power_up
field syscntl u16 role=canonical reset.power_up=0
	means SYSCNTL, register 0x00: display control
field xfercntl u16 role=canonical reset.power_up=0
	means XFERCNTL, register 0x01: transfer kind, direction, buffer, planes
field offset u16 role=canonical reset.power_up=0
	means OFFSET, register 0x02: the step at a row's end, in quarter blocks
field width u16 role=canonical reset.power_up=0
	means WIDTH, register 0x04: the accesses in a row, 0 for 65,536
field start u16 role=canonical reset.power_up=0
	means START-ADDRESS, register 0x05: the first block of a transfer
field autoinc u16 role=canonical reset.power_up=0
	means AUTOINC, register 0x20: the scratch word of the next port access
field readback u16 role=canonical reset.power_up=0
	means INSTR-READBACK, register 0x30: the word a register read drives
field address u18 role=canonical reset.power_up=0
	means the transfer address, in quarter blocks
field left u16 role=canonical reset.power_up=0
	means the accesses left in the row, less one
field past_end bool role=canonical reset.power_up=0
	means a step since SET-XFER-GO carried past the end of video memory
field fetched u8 count=32 role=canonical reset.power_up=0
	means the superword the last READ-BLOCK fetched: line l in bit l mod 8
	means of byte l / 8

owner fb_board restore
	means One framebuffer: its registers, scratch memory, video memory and
	means display state.
reset power_up
field regs owner:fb_regs role=canonical reset.power_up=nested
	means the registers and the transfer engine
field scratch u16 count=FB_SCRATCH_WORDS role=canonical reset.power_up=0
	means scratch memory, by AUTOINC address
field red u8 count=FB_PIXELS role=canonical reset.power_up=0
	means the red buffer, block-major
field green u8 count=FB_PIXELS role=canonical reset.power_up=0
	means the green buffer, block-major
field blue u8 count=FB_PIXELS role=canonical reset.power_up=0
	means the blue buffer, block-major
field overlay u4 count=FB_PIXELS role=canonical reset.power_up=0
	means the overlay buffer, block-major
field lut u8 count=FB_LUT_BYTES role=canonical reset.power_up=0
	means observation-only: the colour tables LUT-GO loaded, red 0-255,
	means green 256-511, blue 512-767, then the overlay colours' reds
	means 768-770, greens 771-773 and blues 774-776
field display_start u16 role=canonical reset.power_up=0
	means observation-only: LOAD-START-POINTER, the scratch address of the
	means scan-line table shown

owner io_state restore
	means The machine's I/O system: the board's position.
reset power_up
field backplane u4 ctype=uint8_t role=parameter max=8
	means the board's backplane, 1 to 8, or 0 without a board
field board_id u2 ctype=uint8_t role=parameter
	means the board's I/O board number, 1 to 3, or 0 without a board
```

The part holds `io_state_t` in its own struct and the board through a
pointer, allocated only when the configuration names a board
(section 5.6), so a machine without a board holds no board storage at
all. The two owners are public and each has its generated whole-owner
restore (`design-state-schema.md` §6.3). The registers' fields follow
the library's names and layouts (research survey §58, findings 6, 8,
11):

```c
/* XFERCNTL, register 0x01. */
#define	FB_XFER_DIAG_STAGE	0x1000u	/* bit 12: diagnoses the stage register */
#define	FB_XFER_SUPERWORD	0x0800u	/* bit 11; clear for the serial path */
#define	FB_XFER_WRITE		0x0400u	/* bit 10: the direction */
#define	FB_XFER_HALF		0x0200u	/* bit 9: the serial path's low bit */
#define	FB_XFER_BUFFER(x)	(((x) >> 6) & 3u)	/* 0 red, 1 green, 2 blue, 3 overlay */
#define	FB_XFER_PLANE(x)	(((x) >> 3) & 7u)	/* a serial plane; a last plane */
#define	FB_XFER_PLANES(x)	((x) & 7u)	/* 5, 6, 7: two, four, eight */

/* SYSCNTL, register 0x00. */
#define	FB_SYS_WIDE		0x0001u	/* bit 0: wide transfer mode */
#define	FB_SYS_OVERLAY		0x0002u	/* bit 1: overlay enable */
#define	FB_SYS_VIDEO		0x0008u	/* bit 3: video enable */
#define	FB_SYS_DISPLAY		0x0010u	/* bit 4: display enable */
#define	FB_SYS_NTSC		0x0020u	/* bit 5 */
#define	FB_SYS_FACTOR(x)	(((x) >> 8) & 0x7fu)	/* bits 14:8 */
#define	FB_SYS_NO_REPLICATION	0x8000u	/* bit 15 */
```

Bits 2 (genlock) and 7 (special-8) of SYSCNTL are stored and read by
nothing (reading V1).

### 5.5 The display state

The colour tables and the scan-line table's address are observation-only
state (design §1.2): canonical, saved, compared and digested like the
rest of the board, but read by no step function, register read, cost or
stop. They are the fields `lut` and `display_start` of `fb_board`
(section 5.4), which the board's commit writes for LUT-GO and
LOAD-START-POINTER (section 6.9) and which only the renderer reads.

Two files of `src/io/` read the board whole, and neither defines a step
hook. `src/io/fb_picture.c` holds the renderer and the picture's two
readers of section 7.4. The include check admits its header only there,
in `src/core/inspect.c`, in `cm2-bench` (for `io-render`) and in the
tests, and the import check lets no object of the library but
inspection's reference its functions, so no step function can call
them.
`src/io/io_state.c` holds the part's snapshot hooks, which save,
compare and restore the board through its generated whole-owner
functions (section 7.2). The step hooks live in `src/io/io.c` and the
board's model in `src/io/fb.c`, whose only use of the display fields is
the commit's two writes:

```c
/*
 * The picture board would put on the monitor, for inspection and the
 * tests: width and height and every pixel's colour. picture->rgb must
 * point to CM2_PICTURE_MAX_BYTES bytes; a null pointer is
 * CM2_ERR_INVALID. Allocates nothing and reads nothing but *board.
 */
cm2_status_t	 fb_render(const fb_board_t *board, cm2_picture_t *picture,
		    cm2_error_t *error);
```

`src/io/fb.c` could read the display fields, since they are members of
the struct it writes; it does not, and the independence test of
invariant F6 fails if any result comes to depend on them. Section 15.8
weighs the private owner that would make such a read impossible.

### 5.6 The part's self and the pending command

A step gives the board at most one command: the board answers only in its
own section, and a section's cycle carries one I/O command. The receive
computes the board's next state as a pending command, small enough to
copy, and the commit applies it, so the state before the step stays
whole until the commit and a discard drops nothing but the pending
command:

```c
/* What a board command changes beyond the registers. */
typedef enum fb_effect {
	FB_EFFECT_NONE,
	FB_EFFECT_SUPERWORD,	/* 32 pixels of one buffer */
	FB_EFFECT_SERIAL,	/* one plane of 16 pixels */
	FB_EFFECT_SCRATCH,	/* one scratch word */
	FB_EFFECT_LUT_GO,	/* the colour tables, from scratch memory */
	FB_EFFECT_START		/* the scan-out pointer */
} fb_effect_t;

/*
 * The board's next state after the one command a step gives it,
 * computed by the receive from the state before the step and applied by
 * the commit. valid is false between steps.
 */
typedef struct fb_pending {
	bool		valid;
	bool		write;		/* WRITE-REG or WRITE-BLOCK */
	fb_regs_t	regs;		/* the registers after the command */
	fb_effect_t	effect;
	fb_buffer_t	buffer;		/* red, green, blue, overlay: 0 to 3 */
	uint8_t		plane;		/* FB_EFFECT_SERIAL */
	uint32_t	pixel;		/* the pixel effects' first pixel */
	uint16_t	index;		/* the scratch word, or LUT-GO's first */
	uint16_t	word;		/* the serial, scratch or start value */
	uint8_t		pixels[32];	/* FB_EFFECT_SUPERWORD */
} fb_pending_t;

/* The I/O part's self, which the machine creates and owns. */
typedef struct io_part {
	cm2_io_config_t	 config;
	uint32_t	 section;	/* the board's section */
	uint32_t	 half;		/* 0: its own backplane; 1: buffered */
	uint32_t	 section_chips;	/* C: 512 or 1,024 */
	io_state_t	 state;		/* schema state: the board's position */
	fb_board_t	*board;		/* schema state; NULL without a board */
	fb_pending_t	 pending;
	uint64_t	 generation;	/* write commands applied; not state */
	cm2_budget_t	*budget;	/* charged at creation */
	size_t		 charged;	/* bytes to release at free */
} io_part_t;
```

The commit applies the pending command when `valid` is set and then
clears `valid`. The array calls the commit once for each clocked
section, and only the board's section computes a pending command, so
the board changes at most once a step whatever the number of sections.

The generation counts the write commands, WRITE-REG and WRITE-BLOCK,
whose effects the commit has applied, and a restore advances it once.
It is not machine state: no snapshot saves it, no comparison reads it,
and two machines in the same state may hold different generations. Only
the picture's generation reader reads it, for observers that want to
know whether to render again (section 7.4). Read commands are left out
because none of them changes what the renderer reads: a read changes the
readback register, AUTOINC, the transfer position or the fetched
superword (section 6.12). A write that changes nothing the renderer
reads, such as a write to OFFSET, still counts, which costs an observer
one render and never hides a change. The command's direction alone
decides, so no list of registers has to be kept in step with the
renderer.

### 5.7 Memory and the saved form

| Item | Host bytes | Present |
|---|---|---|
| Colour buffers, three of 2,097,152 one-byte pixels | 6,291,456 | with a board |
| Overlay buffer, one byte per pixel | 2,097,152 | with a board |
| Scratch memory, 65,536 words | 131,072 | with a board |
| Registers, transfer state, fetched superword, display state | under 1 KiB | with a board |
| The part's struct, with `io_state_t` and the pending command | under 200 | always |
| I/O lines, one per-chip register in each engine | 1 KiB at 8,192 processors, 8 KiB at 65,536 | always |

`io_part_create()` allocates the board's storage, about 8.1 MiB, zeroed,
only when the configuration names a board, and charges it to the budget
then (design §2.4); a machine without a board allocates and charges the
part's struct alone. The part's saved form is `io_state`'s form
followed, on a machine with a board, by `fb_board`'s; its layout lists
both owners on every machine, so the snapshot layout digest does not
depend on the configuration, while a machine without a board writes,
compares, digests and restores two bytes of parameters and nothing more.
A restore parses `io_state` first, whose parameters must equal the
machine's (decision D10), so the parse knows whether a board's form
follows. The generated restore of `fb_board` copies the board into a
heap copy, parses into it and assigns it back (`design-state-schema.md`
§6.3), which touches about 16 MiB, on a machine with a board only.

The saved form writes each `uN` element in ⌈N/8⌉ bytes
(`design-state-schema.md` §5.2), so a board's fields take 8,520,511
bytes of a snapshot, about 8.5 MB, and `io_state`'s two. The I/O lines
travel in the array's canonical walk, which omits elements that hold 0
(`design-array.md` §7.8), so released lines cost nothing.

### 5.8 Readings

**Inferences.** Every inference this document owns, with its evidence and
when it is recorded. The board records through the array's recorder,
`array_record()` on its step (`design-array.md` §7.4), with no chip, in
the board's section; the sequencer and the step driver record their own
as section 7.3 says.

| Inference | Statement | Evidence | Recorded when |
|---|---|---|---|
| `io-select-decode` | Section u's sequencer drives at most two backplanes: its own, 2u + 1, and, when its section has 16,384 processors, 2u + 2, which holds the section's chips 512 to 1,023 and which it reaches through its buffer board. Bit k + 1 of the I/O select names backplane k, and bits 1:0 hold an I/O board number, 0 naming no board. A board answers a command when its section's select names its backplane and its number. The model takes u, the section's number, for the sequencer ID the select is decoded with, as `chip-select-decode` does for chip select. | The IO SEL PAL takes Y-bus bits 9:0, the board's UC ID and the select's load, and makes the own and the buffered board selects, which leave on the own and the buffered connector [SEQSCH sheets 33, 40, 41]; the mask's layout follows that PAL by TMC's comment [`io-microcode.lisp`, COMBINE-BACKPLANE-MASK-AND-IO-BOARD]; sequencers sit in odd backplanes and buffer boards in even ones [manual §16.6]; the library's masks per machine size [`superword-io.lisp`, FIND-HARDWARE-DESCRIPTION]; the buffered connector carries the section's second global line (`section-halves`); the all-zero select is the libraries' "no board" (research survey §67, findings 1, 7, 11). | the board answers a command; a register read that no board answers executes on a machine with a board |
| `io-select-same-word` | An I/O command issued by a word that loads the I/O select goes to the select that word loads. | The IOCNTL PAL registers the command lines on the microcode clock, and the IO SEL PAL is a registered PAL [SEQSCH sheet 33], as the chip-select register is for a READ in the word that loads it (`chip-select-same-word`, `design-microword.md` §6.5). None of the 6.1.04 CM-2 image's 100 words that load the I/O select carries an I/O command (research survey §70, finding 5), so TMC's microcode does not rest on it. | marked by `CM2_PROVENANCE_IO_SELECT` in a word that loads the register; recorded by the step driver in a cycle in which the I/O part acts |
| `io-register-bus` | A register command addresses the register the MADDR lines' value names, which the receive reads through `array_step_maddr()`. WRITE-REG takes its own word's INSTR. READ-REG makes the selected board drive its section's instruction bus in the READ-REG's own word, and the word reaches RDATA as a READ's word does (`read-data-timing`). | The microcode puts the register number in MADDR and the value on INSTR in the WRITE-REG word, and holds it one word more [`old-ucmacros.lisp`, LOAD-IO-REGISTER-NUMBER; `fb-ucode-new.lisp`, FB-IO-WRITE-INNER]; MADDR addresses I/O registers [companion §2.8]; the CMIOC and the framebuffer routines take RDATA two words after a READ-REG (research survey §58, finding 5; §67, finding 7). | the board answers a register command |
| `fb-readback-copy` | A READ-REG of register R drives the readback register's value and then loads the readback register with R's value. A WRITE-REG loads the readback register only at 0x30 (*choice*: no source says whether a write elsewhere reaches it, and TMC's code reads the readback register only after its own write to 0x30 or a READ-REG). | The read routine issues READ-REG at the register, waits nine words, issues READ-REG at 0x30 and takes RDATA after that (research survey §58, finding 5, an inference there); the library names 0x30 the register that echoes the last value written and tests presence through it [`constants.lisp`; `low-level.lisp`, TEST-READBACK-IO-MASK] (research survey §67, finding 7). | the board answers a READ-REG |
| `io-block-lines` | The A forms of READ-BLOCK and WRITE-BLOCK reach bank A of the board's backplane, chips 0 to 255 of the backplane, and the B forms bank B; the board treats both forms alike. In a WRITE-BLOCK the board reads each bank chip's level: its global latch where Global-Enable is set, 1 where it is clear; it drives no line, so every chip's line is released. In a READ-BLOCK the board drives each bank chip's line with the superword's bit for the chip's line l, its index within the backplane modulo 256; the levels hold until the section's next block command; every other chip's line is released. | The sequencer's PAL decodes the I/O controls into READ IO A and B and LOAD IO A and B, which leave beside the processor-board selects [SEQSCH sheets 33, 40-42]; one bank of a backplane transfers at a time under a bank switch [TS90 p. 102]; the wedge bit is self-address bit 12, A where it is 0 [`old-ucmacros.lisp`]; every read primes either bank with the A form (research survey §67, findings 1, 2); the chip's global pin is its I/O pin, and the STORE before each WRITE-BLOCK puts the data bit there, every chip of the machine driving its own pin in a write [BETA pp. 7-9; manual §11.1] (research survey §58, finding 8); LOADA k comes in the word after READ-BLOCK k + 1 (research survey §67, finding 3). | the board answers a block command; an unanswered one records nothing, since no board takes part and a LOADA of a released line records `io-pin-released` |
| `fb-read-pipe` | Each READ-BLOCK the board answers drives the superword the previous one fetched, 0 after SET-XFER-GO, and fetches the superword at the transfer address. | Every read primes the pipe with one more READ-BLOCK, which TMC's routines call a bogus read to fill the pipe, and LOADA k latches superword k after READ-BLOCK k + 1 [`fb-ucode-new.lisp`; `superdiags.lisp`] (research survey §67, finding 3). | the board answers a READ-BLOCK |
| `fb-stepping` | The transfer address counts quarter blocks. SET-XFER-GO sets it to 4 × START-ADDRESS, plus 2 when XFERCNTL bit 9 is set. Each superword access advances it by 4 and each serial access by 2, but every WIDTH-th access since SET-XFER-GO advances it by OFFSET instead. WIDTH and OFFSET are read when used, WIDTH 0 meaning 65,536, and no register write but SET-XFER-GO restarts the count. | The reading reproduces the live library's superword tile, serial tile and WRITE-PIXEL cases, and the two alternative readings tried each fail one of them (research survey §67, finding 5). | the board answers an access |
| `fb-address-wrap` | An address step past the end of video memory wraps modulo 2^18 quarter blocks. | No live software goes there (research survey §67, finding 5). | an access made after a step since SET-XFER-GO wrapped |
| `fb-plane-map` | XFERCNTL's eight-plane group ending at plane 7 is planes 0 to 7, and in a superword access board b of the bank, chips 32b to 32b + 31 of it, feeds plane b, chip 8y + x of the board pixel (x, y) of the block. | TMC's oracle maps chip k of board b to pixel (k mod 8, (k div 8) mod 4) and plane b [`verifiers.lisp`, FIND-X-Y-Z-VALUE]; the live software writes 7 as the last plane of an eight-plane group (research survey §58, finding 8; §67, finding 6). | the board answers a superword access |
| `fb-overlay-planes` | The overlay buffer has planes 0 to 3; a write to planes 4 to 7 changes nothing and a read of them gives 0. | The overlay is 4 bits deep [TS90 p. 115], 28 planes in all [TS87 p. 36]; INITIALIZE-DISPLAY clears the overlay with superword writes, and no source says what they do to planes 4 to 7 (research survey §58, findings 2, 13). | an access to the overlay buffer reaches planes 4 to 7 |
| `fb-status` | STATUS reads 0x003F with bit 6 set during vertical sync: bits 0 to 5 hold the idle, error-free values (NVM not busy, no MADDR or instruction error, no LUT-GO or transfer pending, no thermal warning), and bits 15:11 read 0. The raster repeats every 116,666 bundles of the board's section, a sixtieth of the 7 MHz clock's periods, and is in sync for the first 329 of them, 3 lines of a frame of 1,061, whatever the sync generator's registers hold. The board raises no I/O error. | The bit layout [`constants.lisp`] and the library's waits on bits 3 and 6 (research survey §58, findings 6, 11, 12); the high-resolution monitor's 60 Hz [TS87 p. 37]; the Sony values' frame of 1,061 lines with a sync pulse of 3, if the CRTC's vertical values count lines (research survey §67, finding 10, an inference there). | the board answers a READ-REG of STATUS |
| `fb-scratch-size` | Scratch memory holds 65,536 words, one for each AUTOINC value. | The library uses addresses below 0x2800: state words 0 to 24, the colour tables at 0x400 to 0x708 and scan-line tables at 4,096 and 8,192 (research survey §58, finding 10); no source gives the size. | a port access or a LUT-GO reaches a word at 0x2800 or above |
| `fb-lut-go` | LUT-GO leaves AUTOINC and scratch memory unchanged. | LOAD-LUTS sets AUTOINC to 0x400, touches LUT-GO and waits for STATUS bit 3 (research survey §58, finding 12); no source says what LUT-GO does to AUTOINC. | the board answers a LUT-GO |
| `fb-power-up` | The board powers up with every register, scratch word and pixel 0. | No source gives the board's power-up contents; TMC's library initializes what it uses (research survey §58, findings 10, 13). | the board answers a command |
| `io-ready-always` | The I/O ready line that branch conditions 4 and 11 and UCSR0 bit 15 show reads 1 on every machine. UCSR0 bit 15 is taken to be the sequencer's LOCAL IO READY, the AND of its two ready inputs (*inference*). | TMC's I/O microcode tests ready only in order to wait, and a board that is always ready runs its loops at the time their clock fields set (research survey §67, finding 8); no 1991 routine tests ready outside the I/O and framebuffer routines (`design-sequencer.md` §6.4); the SunOS driver names UCSR0 bit 15 only in the bit names it prints the register with [ARC611 `sys/cm.c`, the bit-name string for UCSR0]; sheet 4's LOCAL IO READY appears to reach the host-readable bus as bit 15, a lead research survey §67, finding 8, records and does not decode. | marked in `seq_marks` bit 29 by a word that tests condition 4 or 11 under an instruction that uses the test; carried as a host provenance bit by every UCSR0 read, for the FEBI to record (section 7.3) |

**Entries this design widens.** Two entries of `design-array.md` §16.2
take register reads and the board's lines in:

- `undriven-bus-ones`: a section's instruction bus that nothing drives
  in a READ *or a register read* reads 0xFFFF, on a present backplane or
  an absent one. Evidence added: TMC's framebuffer presence test, its
  CMIOC presence test and its vertical-sync wait across a gang each work
  only if a register read that no board answers gives 0xFFFF; TMC's
  comment says that a read selecting a missing buffer board meets an
  unterminated bus and returns garbage with RDATA parity errors, a value
  no source gives, which the model reads as 0xFFFF too (research survey
  §67, finding 7; decision D33). Recorded when a read-data sample takes
  a word from a READ or a register read during which nothing drove the
  section's bus.
- `io-pin-released`: a LOADA whose chip's I/O line *no board drives*
  loads 0 into the I/O latch. Recorded when the latched value is read
  (status bit 2, write dimension 29), with the source field of section
  5.3 deciding whether a board drove it.

`read-data-timing` applies to every bus read as it is stated for a READ.

**Over-records** (decision D7). A recorder records on the use its
declarations state, so the record may name an entry no result needed:

- `io-select-decode`, at a register read that no board answers, also
  where no reading of the decode would make the board answer;
- the entries recorded when the board answers a command of a kind
  (`io-register-bus`, `fb-readback-copy`, `io-block-lines`,
  `fb-read-pipe`, `fb-stepping`, `fb-plane-map`, `fb-lut-go`,
  `fb-power-up`), also where no later result
  depends on what the reading decided, such as `fb-read-pipe` for the
  priming READ-BLOCK whose lines no LOADA latches, or `fb-power-up` when
  everything the command reads was written since power-up;
- `maddr-same-word` and `alu-byte-every-format`, which the step driver
  records in every cycle in which the I/O part acts and the record's
  provenance holds the bit, also in commands that use neither MADDR nor
  INSTR (`design-microword.md` §6.5);
- `io-select-same-word`, also when the select the word loads names what
  the select before it named.

**Readings of the display state.** Scan-out reads only observation-only
state, so its readings are labelled here and enter no registry
(design §1.2, decision D7):

- **V1, enables.** The picture is black unless SYSCNTL bits 3 (video
  enable) and 4 (display enable) are both set; bits 2 (genlock) and 7
  (special-8) change nothing [`constants.lisp`].
- **V2, size.** 640 × 512 pixels when SYSCNTL bit 5 (NTSC) is set,
  1,280 × 1,024 otherwise, the library's sizes [`low-level.lisp`,
  MONITOR-ID-WIDTH, MONITOR-ID-HEIGHT].
- **V3, horizontal replication.** Each pixel of video memory shows f
  times across. On the high-resolution monitor f is 1 when bit 15 is
  set and (bits 14:8) + 1 otherwise, inverting the library's rule that
  writes zoom z as z << 8 and zoom 0 as 0x8000; in NTSC mode, with v the
  value of bits 14:8, f is ⌊(v − 8) / 9⌋ + 1 for v of 8 or more and 1
  below, inverting the library's rule min(8 + 9z, 127), which TMC's
  comment calls weird [`low-level.lisp`, MAKE-SYSCNTL-WORD]. In NTSC
  mode bit 15 is not read, the renderer's choice: no source says what
  it does on that monitor.
- **V4, lines.** Displayed line j takes the scan-line entry at scratch
  words start + 2j and start + 2j + 1, the block address and the tag,
  each address modulo 65,536. In NTSC mode a line j below 486 takes
  entry ⌊j / 2⌋ of the even field, at start, for even j, and of the odd
  field, at start + 486, for odd j; lines 486 to 511 are black
  [`slag.lisp`, SETUP-SLAG-TEMP-ARRAY; research survey §58, finding 11].
- **V5, tags.** Bits 9:0 of a tag name the line's buffer, 0x3F0 red,
  0x3A0 green, 0x350 blue and 0 all three for 24-bit colour, and bits
  11:10 the row within the block; a line whose tag holds another value
  in bits 9:0 is black [`slag.lisp`].
- **V6, a line's run.** Pixel s of a line, counted in video memory's
  pixels, lies in block (A + ⌊s / 8⌋) mod 65,536, at the tag's row and
  column s mod 8, A being the entry's block address; a run past the end
  of a row of blocks continues into the next block address.
- **V7, colour.** In 8-bit mode the tagged buffer's value v shows as
  red table[v], green table[v] and blue table[v]; in 24-bit mode each
  buffer's value indexes its own table [TS90 pp. 116-117].
- **V8, overlay.** With SYSCNTL bit 1 set, an overlay value whose low
  two bits k are not 0 shows overlay colour k, whose red, green and blue
  are table bytes 767 + k, 770 + k and 773 + k; otherwise bit 2 shows
  white and bit 3 black, for TS90's about 10% brighter than white and
  darker than black [TS90 p. 117]. The order among the three cases is
  the renderer's choice.
- **V9, tables.** LUT-GO copies the low bytes of 777 scratch words from
  AUTOINC on: 256 red, 256 green and 256 blue entries, then the overlay's
  three reds, three greens and three blues, the library's layout at
  0x400 to 0x708 [`constants.lisp`; research survey §58, findings 10,
  12]. LOAD-START-POINTER's value is the shown table's scratch address
  (research survey §58, finding 11).

## 6. Algorithms and behavior

In the pseudocode of this section, / and mod are integer division and
remainder, and `record` names the inferences the step records
(section 5.8).

### 6.1 Decode

The I/O part's decode hook runs once for each decoded cycle, without the
section (`design-array.md` §5.2). It sees `io_cntl`, `io_select` and
`instr`, the MADDR lines as 0 and its frozen configuration (decision
D35), and turns them into the part's slot and its action:

```c
/* An I/O command, as the part's decode reads IO-CNTL. */
typedef enum io_command {
	IO_COMMAND_NONE,	/* IO-CNTL 0: the part does not act */
	IO_COMMAND_READ_REG,	/* 1 */
	IO_COMMAND_WRITE_REG,	/* 2 */
	IO_COMMAND_READ_BLOCK,	/* 3 (bank A) and 5 (bank B) */
	IO_COMMAND_WRITE_BLOCK	/* 4 (bank A) and 6 (bank B) */
} io_command_t;

/* The I/O part's slot in a decoded cycle. */
typedef struct io_cycle {
	io_command_t	command;
	uint8_t		bank;		/* block commands: 0 for A, 1 for B */
	uint16_t	select;		/* io_select: the I/O select's bits 9:0 */
	uint16_t	value;		/* WRITE-REG: INSTR */
} io_cycle_t;
```

```text
io_decode(config, fields, slot):
    if fields.io_cntl == 0: the slot does not act; return
    if fields.io_cntl == 7: decode-time stop part-unmodeled,
        "reserved IO-CNTL code 7"
    fill the slot: command, bank (codes 3 and 4 bank A, 5 and 6 bank B),
        select, value = fields.instr
    the action: not node-local; no rows; no memory read; for READ-REG,
        reads the bus (reads_bus); for WRITE-REG, reads INSTR
        (reads_instr); for WRITE-BLOCK, reads the chips' global latch
        and Global-Enable; when config names a board, may raise
        part-unmodeled and, for READ-REG, may drive the instruction bus
```

Code 7 is reserved (companion §3.11); a stop that is a fact of the
fields alone is raised by the decode for every section of the cycle
(`design-array.md` §5.2). The register a command addresses is not part
of the slot: the receive reads it from the MADDR lines through
`array_step_maddr()` where the board answers (section 6.3). A machine
without a board declares no stop and no driver for any I/O action, since
nothing in its I/O system can stop or drive.

The action declares only what the part does, and two of its absences
decide the step a bundle takes (section 6.14). It declares no memory
read, since no receive of the part reads the lanes: a memory read among
its reads would make `array_part_reads_lanes()` true for the part and
keep off the one-pass step every bundle with an I/O command in which
some clocked section's chips drive or write a lane, a strobing STORE's
among them (`design-array.md` §§5.2, 6.12). It
declares the instruction bus only on a machine with a board, so a
WRITE-REG, a block command and, on a machine without a board, a
READ-REG declare no bus. The decode sees no section, so on a machine of
several sections a READ-REG declares the bus in the sections that hold
no board too, and stays on the step bus by bus there, although the one
pass would give the same result: the declaration errs only toward the
reference step.

**The bus-read rule.** A register read releases the section's
instruction bus, and the board's word replaces the INSTR the sequencer
would have driven. Any action that takes a value from INSTR in that
cycle would read a word the bus does not carry, and a second bus read
would share the bus. The array therefore admits, in a cycle with an
action that declares `reads_bus`, no other action that declares
`reads_bus` and none that reads INSTR: the chips' opcodes whose INSTR
row reads a bit, and the part actions that declare `reads_instr`. A
cycle that breaks the rule is the decode-time stop `bus-read-conflict`
(`design-array.md` §§5.2, 9.2). The rule is the array's and reads
declarations, so a part whose action declares `reads_instr` falls under
it with no change here. Among the I/O part's actions only WRITE-REG
declares `reads_instr`, for the value it writes; READ-REG takes nothing
from INSTR, and the block commands read neither field. An ISOP beside a
CM opcode is SPRINT's decode-time stop `part-unmodeled`, which precedes
`bus-read-conflict`, so an ISOP beside a READ stops as SPRINT's
`part-unmodeled` rather than by the rule.

A WRITE-REG therefore needs no case of its own. Beside a READ it reads
INSTR in a cycle that reads the bus, which the rule stops; beside any
other operation, the board and the other readers read the same word,
the sequencer's INSTR, which the model gives both. A READ-REG beside a
READ is two bus reads, which the rule stops too.

The rules stop no word of the 6.1.04 CM-2 image. Over every word of
it, in both layouts: none of the 115 words that issue READ-REG or
WRITE-REG carries a CM or SPRINT opcode; none of the 98 words that
issue READ carries a SPRINT opcode or an I/O command; and no word
carries IO-CNTL 7 (research survey §70, findings 2, 4 and 6). The
counts read the CM and SPRINT opcodes in every format, the FPU formats
4 and 5 among them, since neither field depends on the format
(`research/microword-fields.txt`). A READ word's FPU fields are not
counted, and the rule does not read them: SPRINT's FPU work takes its
instruction from `fp_instr` and declares no `reads_instr`. The CM-200
image and TMC's diagnostic microcode were not counted. The 405 words
that issue a block command, which declare neither `reads_bus` nor
`reads_instr`, pair it with LOADA in 186, STORE in 180, LOADB in 8 and
NOP in 31 (finding 3).

The chips' decode selects the read entry for IO-CNTL codes 3 and 5 and
the write entry for codes 4 and 6 (section 5.3). On an engine-test
machine without the part, the part's fields act on nothing and both
entries release every line.

### 6.2 The select

Each section's sequencer drives its own backplane and, in a section of
16,384 processors, the backplane behind its buffer board; its IO SEL PAL
decodes the select with the sequencer's ID [SEQSCH sheet 33]. The model
takes the section's number for that ID, as `chip-select-decode` does
(`design-array.md` §16.2), and applies the select per section, in the
part's hooks, which run on ranges inside one section:

```c
/*
 * The select bit that names backplane b: bit b + 1. Bits 1:0 hold the I/O
 * board number.
 */
#define	IO_SELECT_BACKPLANE(b)	(1u << ((b) + 1))
#define	IO_SELECT_BOARD(s)	((s) & 3u)

/*
 * A backplane holds 512 chips, 8,192 processors, in two banks of 256
 * chips: bank A first, on processor boards 0 to 7, then bank B.
 */
#define	IO_BACKPLANE_CHIPS	512
#define	IO_BANK_CHIPS		256

/*
 * Whether the board answers a command in section: the board is in this
 * section, the section's select names its backplane, and bits 1:0 hold
 * its number, which is never 0.
 */
static bool
io_board_answers(const io_part_t *io, uint32_t section, uint16_t select)
{
	if (io->board == NULL || section != io->section)
		return (false);
	return ((select & IO_SELECT_BACKPLANE(io->config.backplane)) != 0 &&
	    IO_SELECT_BOARD(select) == io->config.board_id);
}
```

A section reads only the bits of the backplanes its own sequencer
drives, as each sequencer's PAL does, so the bits of other sections'
backplanes change nothing there. A select that names both backplanes of
a section of 16,384 processors makes the board answer as a select that
names its backplane alone does: what the select decides is whether the
board answers, and the board drives only its own section's bus. A
select whose board number is 0 names no board (inference
`io-select-decode`). A select that names the backplane behind a buffer
board the section lacks, in a section of 8,192 processors, names nothing
that answers: a register read reads 0xFFFF, as every register read that
no board answers does (decision D33).

### 6.3 Register commands

A register command reaches a register when the board answers it; the
register table (section 6.4) says what it does there. Let `first` be the
first chip of the board's backplane, u · C + `IO_BACKPLANE_CHIPS` · h,
where C is a section's chips and h is 1 for the backplane behind a
buffer board and 0 otherwise; the board's drive of the instruction bus
is kept at that chip, as a board's drive is kept at its first chip
(`src/array/part.h`, the drive slot).

```text
WRITE-REG, receive in clocked section u:
    if not io_board_answers(u, select): return       # nothing listens
    reg = array_step_maddr(step)
    record io-select-decode, io-register-bus, fb-power-up
    entry = fb_register(reg)
    if entry.write is STOP: stop part-unmodeled, naming the register
    pending = the write's effect (section 6.4)

READ-REG, drive of the instruction bus for a range in clocked section u:
    if io_board_answers(u, select) and the range holds first:
        mine.value[first] = the readback register, as it stands before
            the step; mine.driven[first] = 0xFFFF   # the whole bus

READ-REG, receive in clocked section u:
    if not io_board_answers(u, select):
        if the machine has a board: record io-select-decode
        return                                     # the bus reads 0xFFFF
    reg = array_step_maddr(step)
    record io-select-decode, io-register-bus, fb-readback-copy,
        fb-power-up
    entry = fb_register(reg)
    if entry.read is STOP: stop part-unmodeled, naming the register
    pending.regs.readback = the read's value (section 6.4)
```

The drive writes one entry, in the one call whose range holds `first`,
so the bus is driven whole and once however the section is split into
ranges. The accesses of sections 6.6 to 6.8 record their own entries.

In every section whose cycle reads the bus the sequencer does not drive
it: the bus carries the board's word or nothing. Which sections sample
the bus, and what an undriven bus reads, is decided in
`settle_instr_bus()`, the one function that settles a section's
instruction bus, which the step bus by bus and the one-pass step both
call (`design-array.md` §§6.1, 6.12). It takes a section whose cycle
declares `reads_bus`, by `array_cycle_reads_bus()`, as it takes a
READ's: the bus carries its one driver's word, or 0xFFFF with none,
and the read-data pipeline records the bundle as a bus read, driven or
undriven (`design-array.md` §§5.6, 6.10). `resolve_instr()` only gathers
the drivers from the slots on the step bus by bus, and holds no part of
the rule, so a READ-REG that takes the one pass, on a machine without a
board, reads 0xFFFF there as it would bus by bus (`design-array.md`
invariant I20). Two cycles later the word is in RDATA
(`read-data-timing`); a word nobody drove reads 0xFFFF and records
`undriven-bus-ones` when a sample takes it. A register read that stops
discards the step whole, as every stop does, so its section's bus,
pipeline and the board are as they were.

The board drives the readback register's value before the read, and the
read loads the readback register with the value of the register it
names (`fb-readback-copy`). TMC's read routine therefore gets register
R's value from its second READ-REG, the one at 0x30, which drives the
value the first one loaded; a READ-REG at 0x30 itself loads the readback
register with its own value and changes nothing.

**Which gang's host receives the value.** In a gang every member
executes the read routine, and the board answers in its own section
alone; every other member's bus is undriven and its RDATA reads 0xFFFF.
The routine pushes RDATA to the output FIFO, and the host's POP takes
the word of one member. Without the direct bit, that member is the one
the oldest word's quarter tag names when the tag names a member of the
gang, and otherwise the gang's lowest member; with the direct bit it is
the member the read port names (`design-partitions.md` §§6.1, 6.3;
reading `nexus-read-arbitration`). The tag is chip-select bits above the
section's chips, taken when the word is pushed (invariant M8), and TMC's
routine pushes under a chip select of its argument AND 0xC00, which
holds the board's backplane pair in bits 11:10: the board's section
number u, since backplanes 2u + 1 and 2u + 2 are section u's, and 0
elsewhere (research survey §58, finding 4, TMC's "semi kludge"; the
listing of research survey §67). So:

- in sections of 16,384 processors the tag takes bits 11:10 and is u,
  and every gang that holds the board's section receives the board's
  word;
- in sections of 8,192 processors the tag takes bits 10:9 and is
  2 · (u mod 2), and a gang receives the board's word when that tag is u,
  or when the tag names no member of the gang and u is the gang's lowest
  member.

For a single sequencer, the pairs {0, 1} and {2, 3} and all four,
partitions of the sizes manual §3.2 lists, without the direct bit (the
rule above gives every other gang):

| Machine | Board's backplane, section | Gangs whose host receives the board's word |
|---|---|---|
| 8192/1, 16384/1 | any, 0 | {0} |
| 32768/2, 65536/4 | 2u + 1 or 2u + 2, u | every gang that holds u |
| 16384/2 | 1, 0 | {0}, {0, 1} |
| 16384/2 | 3, 1 | {1} |
| 32768/4 | 1, 0 | {0}, {0, 1}, {0, 1, 2, 3} |
| 32768/4 | 3, 1 | {1} |
| 32768/4 | 5, 2 | {2}, {2, 3} |
| 32768/4 | 7, 3 | {3} |

On every machine the gang of the board's section alone receives the
board's word. TMC's operating system requires a program that uses the
board to be attached to the section that holds it, and allocates the
board as it allocates sequencers and processors [OS88 pp. 6-7]; it does
not say whether a gang of several sections finds the board, which is
where the tag decides. A gang that does not receive the board's word
finds no board in TMC's presence test, and its display menu omits the
board; the user documentation gives the table. Writes, block commands
and the vertical-sync wait do not depend on the tag: every member issues
them, and only the board's section acts (section 6.13). The QTR PAL also
takes IORD among its inputs [SEQSCH sheet 34; manual §5.8], a lead that
it forms the tag of an I/O read differently, for example from bits 11:10
at every section size, which would let every gang that holds the board
receive its word; the model keeps one tag rule until the PAL's equations
say otherwise (section 16.2).

### 6.4 The register table

One table says what the board does at each register. Its rows are the
registers the library uses (research survey §58, finding 6), by their
MADDR value:

| Register | Name | WRITE-REG | READ-REG loads the readback register with |
|---|---|---|---|
| 0x00 | SYSCNTL | stores the value | stop |
| 0x01 | XFERCNTL | stores the value | stop |
| 0x02 | OFFSET | stores the value | stop |
| 0x04 | WIDTH | stores the value | stop |
| 0x05 | START-ADDRESS | stores the value | stop |
| 0x06 | LOAD-START-POINTER | sets the display state's start pointer (section 6.9) | stop |
| 0x0A | SET-XFER-GO | starts a transfer (section 6.5); the value is ignored | stop |
| 0x0B | LUT-GO | loads the colour tables (section 6.9); the value is ignored | stop |
| 0x0E | CRTC-DATA | accepted; changes nothing | stop |
| 0x0F | STATUS | stop | the status word (section 6.10) |
| 0x1E | CRTC-ADDR | accepted; changes nothing | stop |
| 0x20 | AUTOINC | stores the value | stop |
| 0x30 | INSTR-READBACK | stores the value | its own value |
| 0x57 | VMEM-PORT | a serial write (section 6.8) | a serial read (section 6.8) |
| 0x60 | SCRATCH-PORT | writes scratch word AUTOINC; AUTOINC advances by 1 (section 6.9) | scratch word AUTOINC; AUTOINC advances by 1 |
| any other | — | stop | stop |

"Stop" is the modeled stop `part-unmodeled`, naming the I/O system, the
command and the register. The table covers every value of the twenty
MADDR lines, so no register number goes unhandled:

```c
/* The registers a write stores, each a field of fb_regs_t. */
typedef enum fb_store {
	FB_STORE_SYSCNTL,
	FB_STORE_XFERCNTL,
	FB_STORE_OFFSET,
	FB_STORE_WIDTH,
	FB_STORE_START,
	FB_STORE_AUTOINC,
	FB_STORE_READBACK
} fb_store_t;

typedef enum fb_write {
	FB_WRITE_STOP,		/* outside the board's model */
	FB_WRITE_STORE,		/* the value replaces a register */
	FB_WRITE_START,		/* LOAD-START-POINTER */
	FB_WRITE_GO,		/* SET-XFER-GO */
	FB_WRITE_LUT_GO,
	FB_WRITE_IGNORE,	/* the sync generator's registers */
	FB_WRITE_VMEM,		/* the serial port */
	FB_WRITE_SCRATCH	/* the scratch port */
} fb_write_t;

typedef enum fb_read {
	FB_READ_STOP,		/* outside the board's model */
	FB_READ_STATUS,
	FB_READ_READBACK,
	FB_READ_VMEM,
	FB_READ_SCRATCH
} fb_read_t;

/* What the board does at one register, in the library's terms. */
typedef struct fb_register {
	const char	*name;		/* the library's name; NULL for none */
	fb_write_t	 write;
	fb_read_t	 read;
	fb_store_t	 store;		/* FB_WRITE_STORE only */
} fb_register_t;

/*
 * Indexed by register number. A number the initializer does not name is
 * all zero: no name, and a write and a read that stop.
 */
static const fb_register_t fb_registers[FB_REGISTERS] = {
	[0x00] = { "SYSCNTL", FB_WRITE_STORE, FB_READ_STOP,
	    FB_STORE_SYSCNTL },
	[0x0f] = { "STATUS", FB_WRITE_STOP, FB_READ_STATUS, 0 },
	[0x57] = { "VMEM-PORT", FB_WRITE_VMEM, FB_READ_VMEM, 0 },
	/* ... one line per row of the table above */
};

/* The register MADDR names; every number above the table stops. */
static const fb_register_t *
fb_register(uint32_t reg)
{
	static const fb_register_t none;

	return (reg < FB_REGISTERS ? &fb_registers[reg] : &none);
}
```

Every write and read kind is handled by one `switch` over its enumeration,
which the compiler checks for completeness (`-Wswitch-enum`), and every
stored register by one `switch` over `fb_store_t`. A row added to the
table is the whole change for a plain register.

Cold boot's broadcast write, WRITE-REG at register 0 with the value
0x8F00 under backplane mask 0xFF and board number 1 (manual §16.4;
research survey §58, finding 24), reaches a board whose number is 1, and
stores 0x8F00 in SYSCNTL: video and display off, replication off. A board
of another number does not hear it.

### 6.5 The transfer engine

The transfer engine keeps an address in quarter blocks, the count of
accesses left in the row, and whether a step has wrapped
(`fb-stepping`, `fb-address-wrap`):

```c
/*
 * SET-XFER-GO: the transfer starts at START-ADDRESS's first row, or its
 * second half block on the serial path when XFERCNTL bit 9 is set.
 */
static void
fb_go(fb_regs_t *regs)
{
	regs->address = ((uint32_t)regs->start << 2) |
	    ((regs->xfercntl & FB_XFER_HALF) != 0 ? 2u : 0u);
	regs->left = (uint16_t)(regs->width - 1);	/* WIDTH 0: 65,536 */
	regs->past_end = false;
	bzero(regs->fetched, sizeof(regs->fetched));
}

/*
 * After an access: every WIDTH-th access since SET-XFER-GO adds OFFSET,
 * every other access its own step, 4 for a superword and 2 for a serial
 * access. WIDTH and OFFSET are read as they stand when used. The
 * address wraps modulo 2^18 quarter blocks, and the wrap is remembered
 * until the next SET-XFER-GO.
 */
static void
fb_step(fb_regs_t *regs, uint32_t step)
{
	uint32_t next;

	if (regs->left == 0) {
		next = regs->address + regs->offset;
		regs->left = (uint16_t)(regs->width - 1);
	} else {
		next = regs->address + step;
		regs->left--;
	}
	if (next >= FB_QUARTERS)
		regs->past_end = true;
	regs->address = next & (FB_QUARTERS - 1);
}
```

A superword access reaches block ⌊address / 4⌋ and a serial access half
block ⌊address / 2⌋, so an OFFSET that is not a multiple of the step
still lands on a whole block or half block. Rewriting XFERCNTL, WIDTH,
OFFSET or START-ADDRESS restarts nothing: a START-ADDRESS written during
a transfer takes effect at the next SET-XFER-GO, and WIDTH and OFFSET at
the next row end.
The library's three cases, checked in section 6.13, are research survey
§67 finding 5's checks.

An access made while `past_end` is set records `fb-address-wrap`. A
transfer that ends exactly at the end of video memory steps past it
after its last access and records nothing, since no access uses the
wrapped address; INITIALIZE-DISPLAY's clear of all 65,536 blocks is such
a transfer.

### 6.6 Superword writes

A superword access is a block command the board answers. It checks
XFERCNTL against what the board's model covers, and stops with
`part-unmodeled`, naming the case, unless:

- XFERCNTL bit 11 is set (a superword transfer) and bit 10 matches the
  command (set for WRITE-BLOCK, clear for READ-BLOCK);
- bit 12, the diagnostic stage, is clear;
- the plane count is eight (0b111) and the last plane 7
  (`fb-plane-map`);
- SYSCNTL bit 0, wide transfer mode, is clear.

A WRITE-BLOCK then reads, for each of the `IO_BANK_CHIPS` chips of the
named bank of the board's backplane, the chip's level in the state
before the step, and writes those 256 bits into one block of the buffer
XFERCNTL names:

```text
write_block(io, cycle, step):
    first = io.section * C + IO_BACKPLANE_CHIPS * io.half
        + IO_BANK_CHIPS * cycle.bank
    pixels[0..31] = 0
    for l in 0 .. IO_BANK_CHIPS - 1:         # l = 32b + 8y + x
        c = first + l
        level = not GlobalEnable(c) or GlobalLatch(c)   # before the step
        pixels[l mod 32] |= level << (l / 32)            # plane b
    if the buffer is the overlay:
        pixels[i] &= 0xF for each i; record fb-overlay-planes
    if past_end: record fb-address-wrap
    pending: the superword effect at pixel 32 * (address / 4), buffer
        FB_XFER_BUFFER(xfercntl), pixels
    fb_step(&pending.regs, 4)
    record io-block-lines, fb-plane-map, fb-stepping, fb-power-up,
        io-select-decode
```

The receive reads each chip's global latch and Global-Enable through
`array_step_read()` (`design-array.md` §7.2), which serves its own
section's chips; the part's action is not node-local, so the cycle runs
on the serial path. The global latch holds the NOR over the chip's
processors of condition and carry, 1 when none asserts the pin
(`design-array.md` §5.3): in TMC's write loop one processor per chip
carries the inverse of its data bit, so the latch holds the data bit
itself (research survey §58, finding 8). Where Global-Enable is clear
the chip does not drive the pin, which reads 1 (`io-block-lines`). The
board reads the latch the chip's last STORE left, which is the value
TMC's loop puts on the pin in the word before each WRITE-BLOCK; a
WRITE-BLOCK does not change the global lines the sequencer samples,
which stay those of STOREs and ROUTEs (`design-array.md` §6.10).

In the same cycle the chips' write entry releases every chip's line,
with no value read, since in a write the chips drive their pins and the
board drives none (`io-block-lines`; research survey §58, finding 8).

### 6.7 Superword reads and the pipe

A READ-BLOCK the board answers passes the checks of section 6.6, with bit
10 clear, and then does two things, both from the state before the
step:

- **It drives the superword it fetched before.** Each chip of the named
  bank of the board's backplane loads, through the chips' read entry,
  its line's bit of the fetched superword; every other chip of every
  clocked section loads a released line.
- **It fetches the next superword** from block address / 4 of the
  buffer XFERCNTL names into the pending registers' `fetched`, and steps
  the address by 4.

```text
read_block(io, cycle, step):
    if past_end: record fb-address-wrap
    block = address / 4
    for b in 0 .. 7, y in 0 .. 3:            # byte 4b + y: plane b, row y
        byte = 0
        for x in 0 .. 7:
            byte |= ((pixel(buffer, 32 * block + 8y + x) >> b) & 1) << x
        pending.regs.fetched[4b + y] = byte
    if the buffer is the overlay: record fb-overlay-planes
    fb_step(&pending.regs, 4)
    record io-block-lines, fb-read-pipe, fb-plane-map, fb-stepping,
        fb-power-up, io-select-decode
```

The overlay's pixels hold four bits, so its planes 4 to 7 read 0 with no
further rule. The value hook gives each chip its line, from the state
before the step, since the receive writes only the pending command:

```c
/*
 * The I/O line a chip loads in a READ-BLOCK's cycle, the only cycle whose
 * chips' entry reads it: where the board answers, a chip of the named
 * bank of the board's backplane loads its line's bit of the superword
 * the board fetched before this step; every other chip's line is
 * released.
 */
static uint16_t
io_value(const void *self, array_step_t *step, array_part_value_t what,
    uint32_t chip, uint32_t arg)
{
	const io_part_t *io = self;
	const io_cycle_t *cycle = io_slot(array_step_cycle(step));
	uint32_t section, rel, line;
	const uint8_t *fetched;

	if (what != ARRAY_VALUE_IO_LINE ||
	    cycle->command != IO_COMMAND_READ_BLOCK) {
		/* Only the chips' read entry reads the I/O system's values. */
		array_fail(step, "an I/O system value of kind %d in command %d",
		    (int)what, (int)cycle->command);
		return (ARRAY_IO_LINE_RELEASED);
	}
	section = chip / io->section_chips;
	rel = chip % io->section_chips;
	if (!io_board_answers(io, section, cycle->select) ||
	    rel / IO_BACKPLANE_CHIPS != io->half ||
	    (rel / IO_BANK_CHIPS) % 2 != cycle->bank)
		return (ARRAY_IO_LINE_RELEASED);
	line = rel % IO_BANK_CHIPS;	/* the chip's place in its bank */
	fetched = io->board->regs.fetched;	/* non-NULL: the board answers */
	return (((fetched[line / 8] >> (line % 8)) & 1) != 0 ?
	    ARRAY_IO_LINE_HIGH : ARRAY_IO_LINE_LOW);
}
```

Line l = 32b + 8y + x lies in byte l / 8 = 4b + y and bit l mod 8 = x, so
the line and the fetch agree on the plane mapping by construction.

The pipe follows from "drive what was fetched, then fetch". In TMC's read
loop the priming READ-BLOCK fetches superword 1 and drives the 0 that
SET-XFER-GO left; READ-BLOCK k + 1 drives superword k and fetches
superword k + 1; and LOADA k, in the word after READ-BLOCK k + 1, latches
superword k from the lines, which hold until the next block command
(research survey §67, finding 3). The STORE that shares the next
READ-BLOCK's word moves the latch into Cube-In before that READ-BLOCK's
lines exist, since every load reads the state before the step. The
superword fetched by the last READ-BLOCK of a tile is never driven; the
next tile's SET-XFER-GO discards it.

### 6.8 The serial port

A register command at VMEM-PORT the board answers is a serial access. It
stops with `part-unmodeled`, naming the case, unless XFERCNTL bit 11 is
clear (the serial path), bit 10 matches the command (set for WRITE-REG)
and bit 12 is clear. Then:

```text
serial(io, write, value):
    if past_end: record fb-address-wrap
    h = address / 2                          # the half block
    index = 32 * (h / 2) + 16 * (h mod 2)    # its 16 pixels, block-major
    plane = FB_XFER_PLANE(xfercntl); buffer = FB_XFER_BUFFER(xfercntl)
    if the buffer is the overlay and plane >= 4: record fb-overlay-planes
    write: pending: the serial effect, plane, buffer, index, value
           (dropped for the overlay's planes 4 to 7)
    read:  pending.regs.readback = sum over i < 16 of
           ((pixel(buffer, index + i) >> plane) & 1) << i
    fb_step(&pending.regs, 2)
    record fb-stepping, fb-power-up
```

Word bit i holds pixel index + i: bits 0 to 7 the half block's first row
and bits 8 to 15 its second, which is the library's layout, bit x mod 8
for even rows and 8 + x mod 8 for odd ones, at half-block address
512 ⌊y / 4⌋ + 2 ⌊x / 8⌋ + (⌊y / 2⌋ mod 2) (research survey §58, finding
8). In block-major video memory that half block's pixels are consecutive
(section 5.4).

### 6.9 Scratch memory, LUT-GO and the start pointer

- **SCRATCH-PORT.** A write stores its value in scratch word AUTOINC and
  a read loads the readback register with that word; either advances
  AUTOINC by 1 modulo 65,536. A word at 0x2800 or above records
  `fb-scratch-size`.
- **LUT-GO** records `fb-lut-go`, and `fb-scratch-size` if any of the 777
  words it reads, (AUTOINC + e) mod 65,536 for e below 777, is at 0x2800
  or above. The commit copies the low byte of each of those words into
  the board's `lut` field, entry e from word (AUTOINC + e) mod 65,536,
  from scratch memory and AUTOINC as they stand before the step, since
  the command changes neither (reading V9). STATUS bit 3 reads 1 at once
  (`fb-status`), so LOAD-LUTS's wait ends at its first poll.
- **LOAD-START-POINTER.** The commit stores the value in the board's
  `display_start` field. The board switches tables at a vertical retrace
  on the hardware (research survey §58, finding 2); the picture is
  rendered between steps from the state as it stands, so the switch's
  timing is not modeled.

The commit applies the pending registers first and then the one effect,
so an effect that reads scratch memory reads it as the command found it.

### 6.10 STATUS and the raster

A READ-REG of STATUS the board answers loads the readback register with

```text
status(c) = 0x003F | (c mod F < S ? 0x0040 : 0)
```

where c is `array_step_section_clock()`, the bundles that clocked the
board's section before this one, F is `FB_RASTER_FRAME`, 116,666, and S
is `FB_RASTER_SYNC`, 329 (section 5.1; `fb-status`): F is a sixtieth of
the 7 MHz clock's periods, ⌊7,000,000 / 60⌋, and S is 3 lines of a frame
of 1,061, ⌊3F / 1,061⌋. Bits 0 to 5 read 1: NVM not busy (the bit is
active low), no MADDR error, no instruction error, LUT-GO not pending,
transfer not pending, no thermal warning. Bits 15:11 (refresh) read 0.

The raster counts bundles because the array reads nothing but bundles
(decision D3): modeled time is the cost model's (decision D9), and a
raster in ticks would need the cost model's time inside the array step.
A frame of F bundles is a frame of F CM clock periods only for bundles
of four ticks, one CM clock each (manual §9.1). TMC's
vertical-sync poll runs about 37 words and 155 ticks per poll, 4.19
ticks a word (research survey §67, finding 9), so in the poll a frame
lasts about 17.5 ms of modeled time against the monitor's 16.7 ms, and
about 3,153 polls (*estimated* from those counts). The shipped 6.1.04
image's waits give up after 61,439 polls and the 1991 source's after
12,287 (research survey §67, finding 9), so the raster passes either. In
loops of longer words a frame lasts longer in modeled time; no software
measures the frame.

S makes the pulse 3 of a frame's 1,061 lines, the Sony values' vertical
sync width and total if the CRTC's vertical values count lines (research
survey §67, finding 10). Bit 6 reads 1 during the pulse:
FB-UPDATE-HARDWARE waits for the bit to read low, writes the table
pointer, and waits for it to read high before it writes SYSCNTL
(research survey §58, finding 11), which is the order a pulse that marks
the retrace calls for. The pulse lasts 329 bundles, about nine polls, so
a poll cannot miss it.

### 6.11 The ready line

Decision D34 makes the I/O ready line read 1 on every machine
(`io-ready-always`):

- branch condition 4, I/O ready, is true, and condition 11, IFOR and
  not I/O ready, is false (`design-sequencer.md` §6.4);
- UCSR0 bit 15 reads 1 (`design-sequencer.md` §5.4). The bit is taken
  to be the sequencer's LOCAL IO READY, the AND of its two ready inputs,
  which sheet 4 of the sequencer drawing appears to route to the
  host-readable bus as GBD<15> (*inference*, part of `io-ready-always`;
  a lead research survey §67, finding 8, records and does not decode);
- no slot raises `io-absent`: it stays in the sequencer's stop list as
  a retired entry, with its value 5 and its name, so no other stop ever
  takes them (`design-sequencer.md` §9; decision D26);
- a word that tests condition 4 or 11, under an instruction that uses
  the test, marks `io-ready-always` in `seq_marks` bit 29
  (`design-sequencer.md` §6.13), and every UCSR0 read carries the entry
  as a host provenance bit, which the FEBI records through
  `cm2_array_record_inference()`, replacing the case "the I/O ready line
  without an I/O system" of `seq-host-registers`.

TMC's loops test ready in the word that carries the operation and loop
in a word of their own while it is false (research survey §67, finding
8); with ready always 1 they fall through, and run at the time their
clock fields set. The condition the microcode tests is the Nexus's ready
signal, and each sequencer sends the Nexus the AND of its own two ready
inputs (manual §11.1); how the Nexus combines the sequencers' signals is
unknown (research survey §67, finding 8). Every combination of signals
that are all 1 is 1, so no result depends on it, and it enters no
registry. `design-partitions.md` §§5.3 and 6.4 take a gang's ready line
from this section.

### 6.12 Scan-out

The renderer computes the picture from the board's state alone, its
display fields among it (invariant F8), with the readings V1 to V9 of
section 5.8. Below, `lut` is the board's 777 table bytes (reading V9):

```text
render(board, picture):
    s = board.regs.syscntl
    (width, height) = s & FB_SYS_NTSC ? (640, 512) : (1280, 1024)    V2
    every pixel black
    if not (s & FB_SYS_VIDEO and s & FB_SYS_DISPLAY): return         V1
    f = replication(s)                                               V3
    for j in 0 .. height - 1:
        e = entry_address(board.display_start, j, s)                 V4
        tag = e is none ? none : scratch[(e + 1) mod 65,536]
        buffer = tag is none ? none : tag_buffer(tag & 0x3FF)        V5
        if buffer is none: continue            # the line stays black
        A = scratch[e]; r = (tag >> 10) & 3
        for x in 0 .. width - 1:
            sx = x / f
            p = 32 * ((A + sx / 8) mod 65,536) + 8 r + sx mod 8      V6
            if buffer is all three:                                  V7
                colour = (lut[red[p]], lut[256 + green[p]],
                    lut[512 + blue[p]])
            else:
                v = the buffer's pixel p
                colour = (lut[v], lut[256 + v], lut[512 + v])
            o = overlay[p]
            if s & FB_SYS_OVERLAY and o != 0:                        V8
                colour = o & 3 != 0 ? overlay colour o & 3
                    : (o & 4 != 0 ? white : black)
            rgb[j][x] = colour
```

Overlay colour k is (lut[767 + k], lut[770 + k], lut[773 + k])
(reading V8). Every index is reduced where it is formed: e and e + 1
modulo 65,536, the block modulo 65,536, the pixel below FB_PIXELS, the
table entries below 256 because pixels are bytes, and the overlay
colours below 777 because k is at most 3 (invariant F4). The renderer
fills every member of the picture, so two renders of one state give the
same bytes, allocates nothing, and returns an error only for a picture
structure its contract refuses (section 7.4).

### 6.13 Worked examples

**The presence test** on 8,192 processors with `io framebuffer:1:2`. The
select for backplane 1 and board 2 is 0x006: bit 2 for backplane 1 and
number 2 in bits 1:0. After popping their arguments, TMC's write
routine issues four words and its read routine eighteen, counting one
word for its wait on the output FIFO, each word one bundle (research
survey §58, finding 5; the listing of research survey §67):

| Bundle | Word | Section 0 |
|---|---|---|
| j | load the I/O select with 0x006 | the part does not act |
| j + 1 | load MADDR with 0x30 | the part does not act |
| j + 2 | WRITE-REG, INSTR 0x0001 | the board answers; readback ← 0x0001 |
| j + 3 | INSTR 0x0001 held, IO-CNTL NOP | the part does not act |
| j + 4 to j + 7 | the same four words with select 0 and INSTR 0xFFFF | the board does not answer |
| k | load the I/O select with 0x006 | the part does not act |
| k + 1 | load chip select with the argument AND 0xC00, here 0 | the part does not act |
| k + 2 | wait until the output FIFO can take a word: one word, since it can | the part does not act |
| k + 3 | load MADDR with the register, 0x30 | the part does not act |
| k + 4 | READ-REG | the board drives 0x0001; readback ← 0x0001; pipeline: driven 0x0001 |
| k + 5 to k + 13 | nine empty words | — |
| k + 14 | load MADDR with 0x30 | the part does not act |
| k + 15 | READ-REG | the board drives 0x0001 |
| k + 16 | an empty word | — |
| k + 17 | RDATA to the output FIFO | RDATA holds bundle k + 15's word, 0x0001 |

The library compares 0x0001 with what it wrote and finds the board. With
`io none` both READ-REGs leave the bus undriven, RDATA reads 0xFFFF, the
sample records `undriven-bus-ones`, and the library, which never writes
0xFFFF in the test, finds no board.

**The stepping rule**, the library's three cases (research survey §67,
finding 5):

1. A superword tile 64 blocks wide at START-ADDRESS 0x100: WIDTH 64,
   OFFSET 4 (257 − 64) = 772. SET-XFER-GO sets the address to 1,024 and
   `left` to 63. Accesses 1 to 63 advance it by 4 to 1,276; access 64
   uses 1,276, block 0x13F, the row's last, and advances it by OFFSET to
   2,048, block 0x200, the first block of the next row of the tile.
2. The serial tile of the same size: WIDTH 128, OFFSET 2 (513 − 128) =
   770. From 1,024, 127 steps of 2 reach 1,278, the last half block of
   the row, and OFFSET then reaches 2,048, half block 1,024, the next
   row's first; the half blocks of a block alternate, the library's
   zigzag.
3. WRITE-PIXEL: WIDTH 1, OFFSET 0. `left` is 0 after SET-XFER-GO, so
   every access adds OFFSET, 0, and every access reaches one half block.

**The vertical-sync wait on a gang** of two sections of 16,384
processors, the board at backplane 1 in section 0. Both sequencers load
the select 0x006 and chip select bits 11:10 = 0. At READ-REG STATUS,
section 0's board answers and loads its readback register with 0x003F,
or 0x007F during sync; section 1's sequencer drives backplanes 3 and 4,
neither named and both present, so its bus is undriven. At READ-REG 0x30
section 0's RDATA receives the status and section 1's 0xFFFF, bit 6 set.
FB-GLOBAL-OR-BITS loads each sequencer's shift register with the
complement of its STATUS AND 0x40 and ORs them over the global line: the
OR is section 0's complement alone, and its complement is the board's
bit, as TMC's comment intends (research survey §67, finding 7).

### 6.14 Concurrency, sharding and the fast paths

The machine runs on the emulation thread, and observers run between
steps on the same thread (decision D24), so nothing here is shared
between threads. Within a step:

- **Serial path.** Every I/O action declares itself not node-local, so a
  bundle with an I/O command runs on the serial path; its receives see
  the state before the step, as on every path (`design-array.md` §6.1).
- **The parallel path** runs bundles without I/O commands exactly as on
  a machine without the part. A LOADA on a shard reads its own chips' I/O
  lines, which only those chips' entries write, so no shard reads
  another's.
- **The one-pass step** takes every bundle in which the step bus by bus
  would call no part's rows, drive or resolve hook (decision D36;
  `design-array.md` §6.12). With the I/O slot accepting its model, which
  it does on every machine (decision D33), the I/O part's actions give
  no rows, declare no memory read, and declare a bus only for a READ-REG
  on a machine with a board (section 6.1). The one pass therefore takes
  WRITE-REG and the block commands on every machine, and READ-REG on a
  machine without a board, wherever the bundle's other actions allow it:
  the part's receive runs before the chips' pass, the read entry's value
  reads run in the chips' receive, which both steps share, and the bus a
  READ-REG reads settles through `settle_instr_bus()` on both steps
  (section 6.3). A READ-REG on a machine with a board may drive the
  instruction bus and keeps the step bus by bus (`design-array.md`
  §16.3, item 7). A LOADA is admitted as on a machine without the part
  (invariant F2), and the packed engine's LOADA kernels compute the I/O
  latch from the I/O lines' per-chip register, four chips to a word
  (section 7.2).
- **Fusion** keeps the owner test, which refuses every bundle with an I/O
  command, since the part's slot acts (`design-array.md` §6.14), and
  admits a LOADA as on a machine without the part.
- **Idle skipping.** The part keeps no work in flight: its idle hook
  reports idle, it has no settle hook, and the raster is derived from the
  section's clock (invariant F3).
- **Active skipping.** A period whose bundles carry an I/O command fails
  the owner test, so the audit refuses it (`design-array.md` §6.17). The
  I/O line is a per-chip element, which the audit compares under its
  kind's rule like the chips' other elements (decision D32), so a period
  of LOADAs that latch unchanged lines can be quiet.
- **Run-ahead.** RDATA is a sense output of the bundles issued before
  it, and the ready line is a constant, so the board feeds the
  sequencer's next words only through the read-data pipeline, which
  run-ahead serves as it does for the chips (decisions D3, D17). On a
  machine with a board every I/O action declares the stop
  `part-unmodeled`, so every bundle with an I/O command is marked
  `may_stop`, and the sequencer drains the array through it at the end
  of the slot that issued it (`design-sequencer.md` §6.14, the `may_stop`
  bound): TMC's transfer loops run in lockstep at their I/O words and
  ahead between them. On a machine without a board the I/O actions
  declare no stop, so a bundle with an I/O command is queued and batched
  like any other.

## 7. Interfaces

### 7.1 Configuration

The configuration's `io` key (design §9.4; `design-febi.md` §14.1 owns
the format) takes:

```text
io-value    = "none" / "framebuffer:" backplane ":" board
backplane   = "1" / "2" / "3" / "4" / "5" / "6" / "7" / "8"
board       = "1" / "2" / "3"
```

The default is `none`, whose canonical text design §9.4 defines, so a
configuration that names no board keeps its hash. The parser refuses,
with a diagnostic naming the key and the value:

- a value of another form, a comma-separated list among them, the form
  design §9.4 reserves for several I/O boards;
- a backplane the machine lacks, by the rule of section 5.1, naming the
  backplanes it has (`io: backplane 2 is not in a machine of 8192
  processors and 1 sequencer; it has backplane 1`);
- board number 0: the libraries take the all-zero select for "no board",
  and the Lisp library refuses it.

Every backplane the machine has is accepted. Which gangs find the board
follows from its section (section 6.3), and the user documentation that
lists the `io` values gives section 6.3's table.

`cm2-emu config` prints the value in its canonical form, which the
launcher's generator reads (section 7.8). The configuration is machine
identity (design §1.3): a snapshot or recording names it through the
configuration hash, and the state's parameters `backplane` and
`board_id` must equal the machine's on restore, else `CM2_ERR_MISMATCH`
(`design-state-schema.md` §5.2).

### 7.2 The array side

**The part.** The machine creates the I/O part from the configuration in
every machine it builds, and the array admits it modeled or, on the
engine-test machines alone, absent; `array_check_part_state()` refuses
it unmodeled in every machine, since every build has the model:

```c
/* What the machine gives the I/O part at creation. */
typedef struct io_part_params {
	cm2_io_config_t	 io;		/* checked by the configuration */
	uint32_t	 sections;	/* 1, 2 or 4 */
	uint32_t	 section_chips;	/* chips per section: 512 or 1,024 */
	cm2_budget_t	*budget;	/* charged for the part's memory */
} io_part_params_t;

/*
 * Make the I/O part at power-up: every register, scratch word and
 * pixel 0, every line released. With a board, the backplane must be one
 * the machine has, else CM2_ERR_INVALID. Charges the part's bytes, and
 * with a board its storage, to the host-memory level first:
 * CM2_ERR_BUDGET when the budget refuses, CM2_ERR_NOMEM when an
 * allocation fails, and nothing is left held.
 */
cm2_status_t	 io_part_create(const io_part_params_t *params,
		    io_part_t **out, cm2_error_t *error);

/* Free the part and release its charge; NULL is allowed. */
void		 io_part_free(io_part_t *io);

/* The part's hooks, for the machine's table of part operations. */
extern const cm2_array_part_ops_t io_part_ops;
```

`io_part_ops` has the reach `CM2_ARRAY_REACH_OWN_SECTION`; the step
hooks `decode`, `drive` (the instruction bus), `receive`, `commit`,
`discard`, `idle` (always idle) and `value` (the I/O line), in
`src/io/io.c`; and the snapshot hooks `encode`, `differs`, `restore`,
`layout` and `max_bytes`, in `src/io/io_state.c`. Each snapshot hook
calls `io_state`'s generated function and then, on a machine with a
board, `fb_board`'s; `layout` writes both owners' lines on every
machine, since it takes no part (section 5.7). The state digest hashes
what `encode` writes. The decode's configuration is the copy the array
froze at creation (decision D35; `design-array.md` invariant I19). The
part has no `issue`, `rows`, `resolve` or `settle` hook: it narrows no
error, takes no per-node rows, resolves no pins and keeps no work in
flight.

**The action.** The decode fills one `array_action_t` for an acting
slot (section 6.1):

| Member | READ-REG | WRITE-REG | READ-BLOCK, WRITE-BLOCK |
|---|---|---|---|
| `use` | observable | internal | observable |
| `stops` | `part-unmodeled` with a board, else none | as READ-REG | as READ-REG |
| `may_drive` | `ARRAY_BUS_INSTR` with a board, else nothing | nothing | nothing |
| `reads_bus` | true | false | false |
| `reads_instr` | false | true: the value it writes | false |
| `reads` | nothing | nothing | READ-BLOCK nothing; WRITE-BLOCK the chips' global latch and Global-Enable |
| `node_local`, `node_rows` | false | false | false |

No action declares memory among its `reads`, so the lane gate,
`array_part_reads_lanes()`, refuses the part the lanes and lets the
one-pass admission take its bundles (section 6.1; `design-array.md`
§§5.2, 6.12). WRITE-BLOCK's reads are the items its receive takes
through `array_step_read()` from the state before the step, which the
step driver's `power-up-zero` record covers like any other read
(`design-array.md` §6.4).

Two members of `array_action_t` serve the register commands
(`design-array.md` §5.2). `reads_bus` declares a bus read, and the
chips' READ entry sets it too; `reads_instr` declares that a part's
work takes a value from INSTR, and the router's and SPRINT's actions
set it where theirs do:

```c
	/*
	 * The section's sequencer releases its instruction bus in this
	 * cycle: the bus carries its one driver's word, or 0xFFFF with
	 * none, and the read-data pipeline records the word. The chips'
	 * READ entry and the I/O system's register read declare it.
	 */
	bool			 reads_bus;
	/*
	 * Part actions only: the part's work takes a value from the
	 * bundle's INSTR field. What the chips read of INSTR is the INSTR
	 * table's row for the opcode, instr_read_bits().
	 */
	bool			 reads_instr;
```

One predicate, `array_cycle_reads_bus()`, true when some action of a
section's cycle declares `reads_bus`, decides in `settle_instr_bus()`,
which both steps call, which sections sample their instruction bus, and
so which bundles the pipeline records as bus reads (`ARRAY_READ_DRIVEN`
or `ARRAY_READ_UNDRIVEN`; section 6.3). The bus-read rule (section 6.1)
admits, beside the action that declares `reads_bus`, no second bus read
and no action that reads INSTR, so a READ and a READ-REG never share a
cycle, and each section has at most one bus read and at most one
driver (invariant F7). The array's decode applies the rule from the
cycle's declarations and raises the decode-time stop
`bus-read-conflict` (`design-array.md` §§5.2, 9.2). A bus read writes
the read-data pipeline, so its cycle is never idle; the idle test needs
no term for it, since the chips read the bus only under READ and every
acting part action declares a use (`design-array.md` §§6.15, 7.2).

**The chips.** The chips hold the per-chip element of section 5.3,
`io-line` in the item table, of width 2, canonical. The array's item
writer refuses 3, as it refuses a `cond-source` past its last value, so
a restore or a test program's `init` cannot leave a line in no state.
The decode tables include `ARRAY_TABLE_IO`, indexed by IO-CNTL: codes 3
and 5 select the read entry, which declares the I/O part in
`value_parts` and writes `io-line` from its values; codes 4 and 6 the
write entry, which writes `io-line` released and declares no value part;
and the other codes no entry, so the cycles of the chips alone pay
for the table only the NULL check of its slot in each of the decode's
walks over its tables, once a bundle whatever the machine's size. One
member of
`array_action_t`, `io_load`, set in this table alone, says what an
entry loads into the lines: nothing, each chip's value, or released.
Both engines take the load from it, and a load makes the cycle active;
the line has no written bit, so no entry declares it among its
`writes`. Neither entry drives
a bus, so neither keeps a bundle off the one-pass step by the value
condition (`design-array.md` §6.12). With the part absent,
`array_step_part_value()` returns 0, released, so every line stays
released; with it modeled, each entry shares its cycle with the part's
block command, whose action keeps the cycle on the serial path. In the
packed engine both entries run in the section receive that both steps
end in, after the opcode's step function and beside the cube latch: the
read entry writes each chip's line of the next line array from its
value read, chip by chip, and the write entry writes the section's
words of the next line array released, a word at a time. The step
functions read the current arrays and write the next ones, so a LOADA
in the same cycle reads the lines before the step, and neither the
one-pass STORE nor the LOADA kernel writes a line (`design-array.md`
§§6.3, 6.18). The LOADA entry reads `io-line` and writes the I/O latch
and its source field `io-from-pin`, which holds "the line was released"
(section 5.3). Both engines keep the line beside the other per-chip
registers; the packed engine's LOADA computes the latch and the source
field word by word from it, four chips to a word:

```c
	/* io-line lanes hold 0 (released), 1 (low) or 2 (high). */
	io_latch[w] = (line[w] >> 1) & PACKED_LANE_ONES;
	io_from_pin[w] = ~(line[w] | (line[w] >> 1)) & PACKED_LANE_ONES;
```

**The bundle's fields.** `bundle_fields.c` gives the I/O system as the
owner of `io_cntl` and `io_select` and as a reader of `maddr` and
`instr`. The chips' I/O table reads `io_cntl` too, and the list need not
say so: an entry of that table acts only where IO-CNTL is 3 to 6, where
the I/O part's slot, modeled, acts and owns the cycle; on an
engine-test machine without the part the entries only release lines,
which the audit compares like every per-chip element. The step driver
records `maddr-same-word` and `alu-byte-every-format` for the I/O part
as for any reader (`design-array.md` §5.2). The list counts the part as
reading both fields in every cycle where its slot acts, so the records
may exceed what a command uses: a block command reads neither field,
and READ-REG no INSTR. `alu-byte-every-format` can never come from it,
since that provenance bit is set only in formats 0 and 6, LIT-32 and
FP-NULL, and IO-CNTL exists only in formats 2 and 3
(`research/microword-fields.txt`). The bus-read rule does not read the
list: it reads `reads_bus` and `reads_instr` (section 6.1). The select
register keeps its value after an access, so `io_select` is an operand
field: it never makes the I/O system an owner of a cycle, and the
owner test (invariant F2) sees the part only where IO-CNTL makes its
slot act.

**The value hook's reads.** `io_value()` reads the I/O part's slot from
its range's decoded cycle through `array_step_cycle()`, beside the
part's state and the chip's index. The cycle is a fact of the bundle,
the same for every chip of the section, so the read keeps the hook a
function of the state before the step and the bundle.

### 7.3 The sequencer and the microword

- **The field table** holds the member line of section 5.2. The core
  computes `io_select` in its datapath view from its I/O select register,
  bits 9:0, after the word's own load from the Y bus (YBUS-DEST-SEL 7,
  which takes Y<15:0>, `design-sequencer.md` §6.2), as it computes
  `chip_select`.
- **The provenance.** The `provenance` member's bit list holds
  `IO-SELECT`, which formation sets for a word that loads the I/O select
  register; the step driver records `io-select-same-word` in a cycle in
  which the I/O part acts and the bit is set (`design-microword.md`
  §6.5). The test-program name `provenance-io-select` follows from the
  bit list.
- **The ready line** (decision D34). The condition table of
  `design-sequencer.md` §6.4 gives condition 4 as true and condition 11
  as false, UCSR0 bit 15 reads 1, the bit taken to be the sequencer's
  LOCAL IO READY by inference (section 6.11; `design-sequencer.md` §5.4),
  and `io-absent` is a retired entry of the stop list, which no slot
  raises and whose value 5 and name no other stop takes
  (`design-sequencer.md` §9; decision D26). A word that tests condition 4
  or 11 under an instruction that uses the test sets `seq_marks` bit 29,
  `io-ready-always`, in the one place the core evaluates the condition.
- **Host reads.** A UCSR0 read carries a host provenance bit,
  `IO_READY`, in `prov.reply`, and the FEBI records `io-ready-always`
  through `cm2_array_record_inference()` when it applies the read, as it
  records `nexus-signal-path` for every UCSR0 read
  (`design-sequencer.md` §6.13). None of `HOST_VALUE`'s cases is the I/O
  ready line.

The cost model is unchanged: a word with an I/O command costs what its
clock field says (`design-timing.md`), and no I/O action stalls the
sequencer, since the board is always ready.

### 7.4 Inspection

`include/cm2/inspect.h` declares the picture and its two functions:

```c
/* The largest picture: the high-resolution monitor's. */
#define	CM2_PICTURE_MAX_WIDTH	1280
#define	CM2_PICTURE_MAX_HEIGHT	1024
#define	CM2_PICTURE_MAX_PIXELS	\
	(CM2_PICTURE_MAX_WIDTH * CM2_PICTURE_MAX_HEIGHT)
#define	CM2_PICTURE_MAX_BYTES	(CM2_PICTURE_MAX_PIXELS * 3)

/*
 * What a framebuffer's monitor would show. The red, green and blue of
 * pixel (x, y) are the three bytes of rgb[] from 3 * (y * width + x).
 * The caller owns rgb[].
 */
typedef struct cm2_picture {
	uint32_t	 width;		/* 1,280, or 640 in NTSC mode */
	uint32_t	 height;	/* 1,024, or 512 */
	uint8_t		*rgb;		/* CM2_PICTURE_MAX_BYTES */
} cm2_picture_t;

/*
 * Observe the array, executing every queued bundle, and set *generation
 * to a count that changes whenever the board answers a write command and
 * whenever the machine is restored: two equal counts on one machine
 * mean the same picture. Records nothing and changes no result. A
 * machine without a framebuffer fails with CM2_ERR_INVALID, as does a
 * handle on no machine. A drain that fails leaves the array failed and
 * returns its status, which the run's own next step reports as well; an
 * array already stopped is read as it stands.
 */
cm2_status_t	cm2_inspect_picture_generation(cm2_inspection_t *inspection,
		    uint64_t *generation, cm2_error_t *error);

/*
 * Observe the array, executing every queued bundle, and render the
 * picture into *picture, every member filled. Records nothing, changes
 * no result and allocates nothing. Fails as above, and with
 * CM2_ERR_INVALID when picture->rgb is NULL.
 */
cm2_status_t	cm2_inspect_picture(cm2_inspection_t *inspection,
		    cm2_picture_t *picture, cm2_error_t *error);
```

`src/core/inspect.c` implements both through the draining accessor and
`array_part_settled_at()`, which hands the I/O part out `const`, and the
two readers of `src/io/fb_picture.h`, which the include check admits
only there, in the renderer's own file, in `cm2-bench` and in the
tests, and whose functions the import check lets only inspection's
object reference among the library's:

```c
/*
 * The picture's generation: the write commands the board has answered
 * and the restores; 0 without a board.
 */
uint64_t	 io_picture_generation(const struct io_part *io);

/*
 * fb_render() on the part's board, under cm2_inspect_picture()'s
 * contract; CM2_ERR_INVALID without a board.
 */
cm2_status_t	 io_picture_render(const struct io_part *io,
		    cm2_picture_t *picture, cm2_error_t *error);
```

The generation counts the write commands the board answers and the
restores, by the rule of section 5.6, which keeps no list of registers.

### 7.5 The front panel

The picture travels on the front panel's channel as the tiles of
32 × 32 RGB pixels that changed, the project owner's choice (decision
Q1, section 16.2). `design-panel.md` specifies that view in full: the
channel's version 3, version 2 with HELLO's `flags` bit 1 for a machine
with a framebuffer and the RGB-TILE message (its §§5.4, 8); `model.json`
format 6, format 5 with `framebuffer` (§§5.5, 8); the picture step after
each frame due (§6.3); the send buffer of 4 MiB on a machine with a
framebuffer (§6.4); the viewer's tile table and `tile` events (§§6.8,
7.6); the page's card over the view's corner, `picture.js` (§6.10;
`design-panel-page.md` §6.8); and their failures, trust boundaries,
tests and costs (§§9.1, 10, 11, 12).

What the view rests on in this design, and what it gives R7:

- **The inspection functions** of section 7.4. The panel reads the
  generation every eighth frame due, about 7.5 times a second, and
  renders the picture only when the generation has changed, so a
  vertical-sync wait, which answers no write command, renders nothing
  (sections 5.6, 15.9). A function that fails ends the picture for the
  run, and the run's own next step reports the array's failure.
- **The picture's two sizes**, 1,280 × 1,024 and 640 × 512, both whole
  numbers of tiles (section 7.4).
- **The latency of R7.** The panel sends at most 640 tiles a frame, so
  a whole picture of 1,280 tiles is in the socket two frames after the
  check that finds it changed, and nothing in the emulator waits for the
  viewer: a tile enters only an empty outbox and otherwise waits for a
  later frame.
- **The end of a run** sends no tile: the page keeps what it has, and
  `-G` gives the exact final picture (section 7.6).

### 7.6 Commands and flags

One letter, `-G`, in the commands that run a route:

```text
cm2-launcher run ... [-G picture] ...
cm2-launcher restore ... [-G picture] ...
cm2-launcher replay [-Rv] [-G picture] [-P port] [-c config] recording
        [snapshot]
cm2-emu serve ... [-G picture] ...
cm2-emu replay [-FRv] [-G picture] [-P fd] ... recording [snapshot]
```

| Flag | Meaning |
|---|---|
| `-G picture` | when the run ends, write the framebuffer's picture to this file as a binary PPM: the header `P6`, the width, the height and `255`, each followed by one line feed, then the pixels' red, green and blue bytes, rows top to bottom. The file must not exist when the command starts, which `cm2-emu` checks with `lstat` before it builds anything; it creates the file at the end with `O_CREAT`, `O_EXCL`, `O_NOFOLLOW` and `O_CLOEXEC`, mode 0600, and if a write or the close then fails, it unlinks the path it created. A machine without a framebuffer refuses the flag before it builds anything |

`cm2-emu` checks the flag against the configuration it builds from: the
given one for `serve`, and for `serve -r` and `replay` the one the
snapshot or recording carries, which it reads first. The launcher
passes the flag through with the path made absolute, as it passes `-o`.
At the observer's `ended` call `cm2-emu` renders the picture into memory
through the handle, which neither blocks nor writes a file; after the
route has finished it writes the file, before it reports `end`
(`design-panel.md` §6.5, steps 2 and 4). A picture that cannot be
rendered, because the array has failed, or a file that cannot be
created or written makes the exit status 1, and standard error names
the reason and the path. A file that `cm2-emu` created and could not
finish is unlinked, so no partial picture is left under the name; if
the unlink fails too, standard error says that the partial file
remains.

### 7.7 Test programs

The machine line of a test program (`design-array.md` §5.8) takes `io`,
with the configuration's values; a line without it has no I/O system. A
framebuffer needs whole backplanes: the line's sections must hold 8,192
or 16,384 processors, and the backplane must be one the line's machine
has, by the rule of section 5.1. Bundles take `io-select`, the member's
name, beside `io-cntl`, and the names `provenance-io-select` and
`seq-marks-io-ready-always` follow from the members' bit lists. No init
or expect target reaches the board's state: a program drives the board
with register and block commands and observes it as the guest does,
through RDATA, the I/O latch and Cube-In, so a test program checks the
board through the same funnel as TMC's code. The unit tests reach the
state directly (section 11.2). The random program generator gives
machines with a board IO-CNTL codes, selects that name the board and
others, and register numbers from the register table.

### 7.8 The guest's configuration

The launcher's generator (`design-frontend.md` §6.9) translates `io`:

| Value | In the guest's `configuration.lisp` |
|---|---|
| `none` | no `:io-list` property |
| `framebuffer:B:I` | `:io-list (:framebuffer (:backplane B :io-board I :location "cm2emu" :monitor-id :sony))`, after the keys the table gives before it, in the sample's order (manual §16.6) |

`:monitor-id :sony`, the default, is written out so that the library
programs the high-resolution timing whatever the default; `:location`
is a fixed string, which the display menu shows (*labelled choice:* no
setting fixes it). A golden test pins the file for a configuration with a
board, as for every test configuration.

### 7.9 Other subsystems

Each subsystem's design document states its share of this design:

| Subsystem | What its document states |
|---|---|
| architecture (`design.md`) | decisions D33, with the bus-read rule, and D34; the observation-only display state (§1.2); the `src/io/` row of the source layout (§3); the I/O system among the clocked parts |
| array (`design-array.md`) | the I/O system modeled in every configuration (§7.2's states and `array_check_part_state()`); `reads_bus` and `array_cycle_reads_bus()` in the resolver, the pipeline and the idle test (§§5.2, 5.6, 6.1, 6.10, 6.15); `reads_instr` and the bus-read rule with its decode-time stop `bus-read-conflict`, reason 14 (§§5.2, 7.2, 9.2); the `io-line` element and `ARRAY_TABLE_IO`, whose entries run in the packed engine's section receive (§§5.2, 5.3, 6.3); LOADA's row (§6.3); the value hook's reads (§7.2); the bundle field table's rows for `io_cntl` and `io_select`; the engine-test machine's `io` key and `io-select` field (§5.8); the widened entries `undriven-bus-ones` and `io-pin-released` (§16.2) |
| SPRINT (`design-sprint-fpu.md`) | `reads_instr` in the actions of the operations that have an INSTR layout, and in no NOP, settle-only or FPU-only action (§§6.1, 7.3) |
| router (`design-router.md`) | `reads_instr` in every router action (§6.4) |
| sequencer (`design-sequencer.md`) | conditions 4 and 11 and UCSR0 bit 15, the bit taken to be LOCAL IO READY by inference; `io-absent` retired; `seq_marks` bit 29; `prov.reply`'s `IO_READY`; `io_select` in the view (§§5.4, 5.8, 6.4, 6.13, 6.15, 7.2) |
| microword (`design-microword.md`) | the member `io_select` and the provenance bit `IO-SELECT` (§§5.2, 6.5) |
| partitions (`design-partitions.md`) | the ready line is 1 in every member (§§5.3, 6.4); a gang's register reads answered on the board's section's bus alone, the others reading 0xFFFF; which gangs' hosts receive the board's word, by the quarter tag of TMC's chip select, with IORD among the QTR PAL's inputs as a lead (§6.3; this document's section 6.3) |
| panel (`design-panel.md`) | the picture's view, the project owner's choice of §15.1's option A for it: the channel's version 3, which is version 2 with HELLO's `flags` bit 1 and the RGB-TILE message (§§5.4, 8); `model.json` format 6, which is format 5 with its `framebuffer` (§§5.5, 8); the picture step (§6.3); the send buffer on a machine with a framebuffer (§6.4); the viewer's tile table and `tile` events (§§6.8, 7.6); `picture.js` (§6.10); `panel_identity_t.framebuffer` and `panel_open()`'s contract (§7.3); versions (§8); failures (§9.1); the picture's trust boundary (§10); tests (§11); costs, the budget and `io-picture-step` (§12); the choice (§§6.13, 15.1, 16.2) |
| snapshot (`design-snapshot.md`) | nothing of its own: the I/O part's form rides in the array root through the part table, and the layout digest follows from it |
| state schema (`design-state-schema.md`) | the owners `fb_regs`, `fb_board` and `io_state`, generated, in its table of owners (§5.1); `src/io/io.schema` in `STATE_SCHEMAS` and among the owners' schema files (§§7.3, 7.4) |
| front end (`design-frontend.md`) | the generator's `io` entry (§6.9); the framebuffer beside the X route (§6.14); `-G` in the synopses and flag tables (§7.1) and among the letters (§7.3) |
| FEBI (`design-febi.md`) | the key table's `io` values (§14.1); the record of `io-ready-always` at every UCSR0 read (§16.1) |
| timing (`design-timing.md`) | a non-goal only: no I/O action stalls a word, and the raster counts bundles (§2.3) |
| core | the configuration's `io` key; the machine creates the I/O part; the inspection functions |

## 8. Compatibility and migration

- **Configurations.** `io none` is the default and keeps its canonical
  text, so every existing configuration, and every hash, recording
  header and sealed guest image that names one, is unchanged. A
  configuration with a board is a different machine, with its own hash.
- **Behaviour on every machine.** Five results differ from a model
  without an I/O system, on a machine without a board too (decisions
  D33, D34):
  - a UCSR0 read returns bit 15 set, where that model returns it clear,
    and carries the host provenance bit `IO_READY`, which the FEBI
    records as `io-ready-always` (section 7.3);
  - a test of the I/O ready line finds it ready, where that model stops
    with `io-absent`;
  - a register read makes RDATA read 0xFFFF two cycles later, where that
    model leaves RDATA as it was;
  - IO-CNTL 7 stops with `part-unmodeled`, where that model's I/O fields
    act on nothing;
  - the bus-read rule stops a cycle that reads the bus beside a second
    bus read or an action that reads INSTR, where that model ran it: a
    READ beside a SPRINT operation with an INSTR layout, a WRITE-REG or
    a READ-REG, and a READ-REG beside a CM opcode other than NOP or
    beside such a SPRINT operation (section 6.1).

  TMC's software executes none of the last four without a configured
  board, and no word of the 6.1.04 CM-2 image breaks the last two rules
  (research survey §70, findings 2, 4 and 6): cold boot tests no ready
  line (`design-sequencer.md` §6.4), and the display libraries test only
  boards the guest's configuration file lists (research survey §58,
  findings 7, 19). Cold boot's broadcast WRITE-REG, which every machine
  executes, reaches no board on a machine without one and records no
  inference there, since its word carries no provenance bit (section
  11.3 pins this). The first result is different: cold boot's host
  program reads UCSR0 (research survey §47, findings 1 and 8), so every
  run that cold-boots meets it.
- **Recordings.** Replay compares every field of every reply
  (`design-frontend.md` §7.1), so a recording made by a build without
  the I/O system diverges at the first reply that one of the five
  results changes. In a run that cold-booted, that is its first UCSR0
  read, whose data holds bit 15 clear in the recording and set in the
  replay. Replay reports it as any divergence, naming the record, the
  field `data` and both values, and exits 1. Such a recording is
  recorded again with a build that has the I/O system; nothing converts
  it, since a reply holds what the machine that made it answered. A
  recording whose run read no UCSR0 and met none of the other four
  results replays unchanged.
- **Stop codes.** The sequencer's reason 5, `io-absent`, keeps its entry
  as a retired stop that no slot raises (`design-sequencer.md` §9;
  decision D26), so a record that holds that code names nothing else by
  it.
- **Snapshots.** The I/O part's saved form joins the array root on every
  machine, which changes the snapshot layout digest, and a build reads
  exactly the snapshots of its own digest (decision D28). A snapshot of a
  machine without a board carries two more bytes, the I/O state's
  parameters; one with a board carries the board's 8,520,511 bytes too,
  about 8.5 MB (section 5.7). Snapshots of other builds are refused by
  digest, as for every layout change.
- **The bundle.** One member, `io_select`, and one provenance bit join
  the bundle, which is generated from the field table (design §4.1); the
  trace format writes bundles from the members, so a trace shows the
  field where it is not 0, and a trace without it reads it as 0.
- **Test programs.** A machine line without `io` has no I/O system, so
  a program's IO-CNTL codes, code 7 among them, act on nothing there.
  The bus-read rule is the array's and holds on every machine, so an
  existing program that puts a READ beside a SPRINT operation with an
  INSTR layout stops where it ran before; that is the one change for
  test programs. The seed `tests/fuzz/corpus/testprog/sprint-names.cm2t`
  does so in its second bundle, and its READ line becomes a NOP line,
  which keeps what the seed exercises, SPRINT's field names. A random
  stream that draws such a cycle stops in every engine alike, so the
  engine pairs compare it as they compare any stop.
- **The panel's channel** carries version 3 and `model.json` format 6
  on every machine, the page's version 2 and format 5 with the picture's
  additions (`design-panel.md` §§5.4, 5.5, 8). `cm2-emu`, the
  viewer and the page ship together, and each refuses another version,
  so no compatibility promise reaches beyond matching versions
  (`design-panel.md` §8).
- **The guest's configuration.** The generator writes `:io-list` only
  for a board, so images built for `io none` keep their hash. An image
  for a configuration with a board is built for that configuration, as
  for any other configuration (`design-frontend.md` invariant I7).
- **Commands.** `-G` is an addition; a command line without it means
  what it meant.

## 9. Failure handling, diagnostics and debuggability

### 9.1 Failures

| Failure | Kind | Detected by | State left | What the user sees |
|---|---|---|---|---|
| `io` value malformed, a backplane the machine lacks (section 5.1), board number 0 or a list | invalid input | the configuration's parser | nothing built | `io: ...` naming the value and, for a backplane, the backplanes the machine has; `cm2-emu` exits 1 |
| `io` on a test program's machine line with sections that are not whole backplanes | invalid input | the test-program parser | nothing built | the line, the key and the rule |
| IO-CNTL 7 | guest action outside the model | the I/O part's decode, at issue | the array as after the previous bundle | the modeled stop `part-unmodeled`, naming the I/O system and the case: `io: reserved IO-CNTL code 7` |
| a cycle that reads the bus beside a second bus read or an action that reads INSTR: a register read beside a CM operation other than NOP, beside a READ or beside a SPRINT operation with an INSTR layout; a READ beside such a SPRINT operation or a WRITE-REG | guest action outside the model | the array's decode, at issue (the bus-read rule, section 6.1) | as above | the modeled stop `bus-read-conflict`, naming the action that reads the bus and the other one, for example `bus-read-conflict: READ-REG beside the chips' LOADA` |
| a register the table does not cover, a read of a write-only register, a write of STATUS | guest action outside the model | the receive, through the register table | as above | `part-unmodeled`: `io: WRITE-REG of register 0x0c` (with the library's name where it has one) |
| a transfer XFERCNTL does not allow: wrong path or direction, the diagnostic stage, a plane group other than eight planes ending at 7, wide transfer mode | guest action outside the model | the superword or serial access | as above | `part-unmodeled`: `io: superword WRITE-BLOCK with XFERCNTL 0x0c1e: planes 0 to 3` |
| strict mode and a recorded inference | the strict switch | `array_record()` | as above | `strict-inference`, naming the inference |
| the budget refuses the part's memory, or an allocation fails | resource exhaustion | `io_part_create()` | no machine | `CM2_ERR_BUDGET` or `CM2_ERR_NOMEM` from machine creation, with the byte count |
| a snapshot whose I/O state is malformed: a pixel or field past its kind, a backplane or board number that differs from the configuration's | invalid input | the generated restores of `io_state` and `fb_board` | no machine | the restore's diagnostic naming the owner, field and index; `CM2_ERR_MISMATCH` for a parameter |
| a restored `io-line` of 3 | invalid input | the array's item writer | no machine | `machine chip N io-line: 3 is not a line state` |
| a part hook that drives undeclared, a second driver on a bus, a value read under an undeclared action | internal error | the resolver, `array_step_part_value()`, `array_fail()` | the array failed | `CM2_ERR_INTERNAL` naming the bundle, the part and the check |
| the panel's picture fails: its two pictures cannot be allocated, a picture function fails in the picture step, a tile message or event is malformed | resource exhaustion; internal error | the panel, the viewer and the page, as `design-panel.md` §9.1 lists | the panel without the picture, or the viewer ended, or one tile not drawn; the lights and the run go on | as `design-panel.md` §9.1 lists; a picture function's failure is the array's, which the run's next step reports |
| `-G` on a machine without a board | invalid input | `cm2-emu`, before it builds the machine | nothing built | `-G: the machine has no framebuffer`; exit 1 |
| `-G` names a path that exists, or the file cannot be created or written | external failure | `cm2-emu`'s `lstat` at start; the exclusive create, a write or the close at the end | nothing at start; at the end the file `cm2-emu` created is unlinked | the path and the system error, and, if the unlink fails, that a partial file remains; exit 1 |
| the array failed before the end, so no picture renders | internal error | `cm2_inspect_picture()` | no file | `-G: no picture: ...` with the array's failure; exit 1 |

Every modeled stop discards its step whole (`design-array.md` §6.1), so
the board, its pending command, the chips' lines and the read-data
pipeline are as the previous bundle left them, and the stop record names
the bundle's cycle, the reason, the action and the case. Nothing here
needs cleanup beyond what the step's discard and the machine's
destruction do: the pending command is a value, dropped by
`discard`, and the board's memory is the part's, freed with it.

The modeled stops are the cheaper scope's edges (section 1.5). Each names
what the guest asked for, so a program that reaches one shows which
piece of the board it needs.

### 9.2 Diagnostics

- **Stops** name the command, the register by number and by the
  library's name, and XFERCNTL or SYSCNTL as a number with the case that
  failed.
- **Traces** (`cm2-nano -v`, `design-array.md` §5.9) show `io-cntl` and
  `io-select` on each bundle that carries them, and RDATA's word, driven
  or undriven, in the pipeline lines.
- **The inference record** shows which readings of the board a run rests
  on (section 5.8).
- **The state** is inspectable through snapshots: the generated layout
  names every field, and `differs` names the first field and index two
  machines differ in, which the engine-pair suites print.
- **The picture** is available at any delivery point through the
  inspection functions, at the end through `-G`, and live in the panel.

## 10. Security

The board is a device model inside the emulator, and its security is in
proportion to the project's posture: a guest may draw anything and slow
the run down, but no guest action may reach host memory the emulator
does not own, cause undefined behaviour or crash the host (design §2.4).

### 10.1 Trust boundaries

| Boundary | Input that crosses it | Defense |
|---|---|---|
| guest microcode, IMPs and front-end programs to the I/O part | IO-CNTL, the I/O select, MADDR, INSTR, the chips' levels | the decode's stop for code 7 and the array's bus-read rule; the register table's total function over the MADDR value; every index formed with its mask (invariant F4); every unsupported case a modeled stop |
| a configuration file to the machine | the `io` value | the grammar of section 7.1 and the backplane rule; nothing derived from it is used before the parser accepts it |
| a snapshot to the machine | the I/O state, the board's state with its display fields, the I/O lines | the schema's generated element checks, its parameter checks, and the array's item writer (section 9.1) |
| the picture to the panel's viewer and page | RGB-TILE messages and `tile` events, whose bytes are guest data | colours only: the viewer's validator, the tile table bounded by one picture, and the page's fixed bounds and canvas (`design-panel.md` §10.1, the boundary "the guest to the framebuffer's picture") |
| the user to `cm2-emu` | the `-G` path | the user's own path; created exclusively, without following a symbolic link, mode 0600, and unlinked if it cannot be finished |

### 10.2 Bounds and limits

- **Indices.** The transfer address is 18 bits against 2^18 quarter
  blocks; AUTOINC 16 bits against 65,536 scratch words; a register number
  indexes the table only below 128; a LUT entry is a byte against 256
  entries; the renderer reduces every scratch address and block address
  modulo the structure's size where it forms it (section 6.12). None of
  these needs a check that can fail: the index rule's first and second
  means apply (design §2.4).
- **Work per bundle.** A board command touches at most 256 chips, 32
  pixels, 16 pixels, one scratch word or 777 table bytes, so a step's
  cost is bounded whatever the registers hold. WIDTH 0 means 65,536
  accesses per row, which is a count, not a loop.
- **Recursion.** None: no structure the guest controls is walked
  recursively; the renderer walks the scan-line table line by line, one
  entry per line.
- **Memory.** The I/O part's state is allocated once, at creation, at a
  fixed size, and charged to the budget; no guest action allocates.
  The panel's two pictures, the viewer's tile table and the page's
  canvas are bounded by the largest picture.

### 10.3 Information flow and residual risks

- The picture is guest output. It reaches the `-G` file and the panel's
  page, as the console does, and nothing reads it as anything but
  pixels. A guest can draw misleading text on it; that is the device's
  purpose.
- A guest can poll STATUS in a loop and keep the board busy, so that
  the panel renders up to 7.5 times a second and sends a whole picture
  at each check (section 12); both cost host time, never correctness. A
  viewer that falls behind fills the channel's send buffer; frames are
  then dropped and tiles wait until it drains, and nothing in the
  emulator waits (`design-panel.md` §6.3).
- The panel's tile messages carry guest bytes, as the lights' duties
  and running bits do; the viewer's validator and the page's colour-only
  use bound what they can do (`design-panel.md` §§5.4, 10.1).
- A crafted snapshot can hold any board state the schema admits; such
  state behaves as a guest that wrote it would.
- Between a failed write of the `-G` file and its unlink, another
  process of the same user could replace the path, and `cm2-emu` would
  then unlink the replacement. The path is the user's own choice in the
  user's own directory, so the design accepts the window rather than add
  a check that would only narrow it.

## 11. Verification and testing

### 11.1 Map of requirements and invariants

| Item | Tests |
|---|---|
| R1 | configuration parser tests: every machine size against every backplane and board number; the canonical text; `cm2-emu config` output (11.2) |
| R2, F7 | register protocol tests on machines with and without a board; the decode stop for code 7; the bus-read rule's tests; the driver count (11.2) |
| R3, F11 | the sequencer's condition and UCSR0 tests; the mark and the host provenance bit (11.2) |
| R4, R8 | the presence-test program (11.3); the gang tests (11.2); the generator's golden file; guest scenarios G1, G2 and G9 (11.5) |
| R5, F4, F5 | the board's unit tests (11.2); the pinned tests (11.3); the differential suites (11.4); guest scenarios G3 to G7 |
| R6 | the stop cases of section 9.1, one test each; the random command generator under ASan and UBSan (11.4, 11.6) |
| R7, F8 | the renderer's tests; `-G` (11.2); the panel's, the viewer's and the page's picture tests (`design-panel.md` §§11.2, 11.5, F13); guest scenarios G3 and G4 (11.5) |
| R9 | snapshot round trips mid-transfer; the restore fuzzer (11.4) |
| F1 | the import check; the include check; the `const` interfaces |
| F2 | the owner-test equality and admission tests (11.2, 11.4) |
| F3 | the raster's boundary tests; the idle-skip differential (11.2, 11.4) |
| F6 | the display-state independence test (11.4); the import check |
| F9 | the engine pairs with a board, fast paths toggled (11.4) |
| F10 | the sections-as-machines comparison (11.4) |

### 11.2 Unit tests

**`tests/test_io.c`, the I/O part:**

- Decode: IO-CNTL 0 leaves the slot idle on every machine; codes 1 to 6
  fill it with the command, the bank and the fields; code 7 is a
  decode-time stop in every section; with `io none` no I/O action
  declares a stop or a driver; on every machine no I/O action declares a
  memory read or rows, READ-REG alone declares `reads_bus`, WRITE-REG
  alone declares `reads_instr`, and only READ-REG on a machine with a
  board declares a bus; codes 3 and 5 select the chips' read entry and
  codes 4 and 6 the write entry, which declares no value part.
- The one-pass admission: with a board, a WRITE-REG, each block command
  and a READ-REG run under the hook-observation spies of
  `design-array.md` §11.2, which see no rows, drive or resolve call in
  the bundles the admission takes, and a drive call in a READ-REG's;
  without a board a READ-REG takes the one pass and its section's
  pipeline records an undriven bus read of 0xFFFF, as on the step bus by
  bus with `array-chips-alone` off.
- The bus-read rule, in the array's decode: a READ-REG stops with
  `bus-read-conflict` beside each CM opcode whose INSTR row reads a bit,
  beside a READ and beside each SPRINT operation with an INSTR layout,
  and does not stop beside CM NOP, SPRINT's NOP or a word with FPU
  fields only, with `sprint-lazy` on and off; a WRITE-REG stops beside a READ
  and nowhere else; a block command beside LOADA, LOADB or STORE does
  not stop. The array's test of the rule decodes every part's operations
  and takes readership from the declarations, so an action added to a
  part is covered with no edit here (`design-array.md` §11.2).
- Select: for each machine size and each backplane it has, the selects
  that name the board (its mask bit with its number) and those that do
  not (number 0, another number, another backplane's bit, bits of other
  sections only); a select naming both the board's backplane and its
  partner makes the board answer as its own bit does; a select naming
  backplane 2u + 2 in a section of 8,192 processors makes a register read
  give 0xFFFF and a register write or block command change nothing.
- Register reads: the readback register's value on the bus in the
  READ-REG's own bundle, driven at the board's first chip, once however
  the section is split into ranges; RDATA two bundles later; 0xFFFF and
  `undriven-bus-ones` with no board, at the sample and not at the read;
  the read loads the readback register with the named register's value,
  which the receive reads from the MADDR lines (`fb-readback-copy`); a
  stopped read leaves bus, pipeline and board unchanged.
- The ready line: condition 4 true and condition 11 false in random
  states of every machine; UCSR0 bit 15 set; `seq_marks` bit 29 set
  exactly by a word that tests condition 4 or 11 under an instruction
  that uses the test, and not under JZ, JMAP, RFCT, RPCT, LDCT, CONT or
  a trapped word; a UCSR0 read records `io-ready-always` through the
  FEBI.
- The part's hooks: `idle` true always; a discard after a stop drops the
  pending command; the commit applies a pending command once and clears
  it, whatever the number of clocked sections; the drive writes the
  instruction bus whole or not at all; every action the decode declares
  covers what the hooks do (the array's declaration checks run in every
  test); a machine without a board allocates no board and writes two
  bytes of saved form.

**The gangs** (the partitions suite, `design-partitions.md` §11): for
each machine of several sections and each backplane it has, every gang
of section 6.3's table and every other gang of the sizes manual §3.2
lists runs TMC's read routine of section 6.13 against the board's
readback register; the host's POP receives the board's word exactly in
the gangs the rule of section 6.3 names, and 0xFFFF in the others, and
the write routine and the vertical-sync wait act in every gang that holds
the board's section.

**`tests/test_fb.c`, the board, and `tests/test_fb_transfer.c`, its
transfers** (the transfer engine, superword writes and reads, the serial
port):

- The register table is total: every value of the twenty MADDR lines
  maps to an entry, numbers from 128 up and unnamed numbers to the stop;
  each named row does what section 6.4 says, one test per row.
- The transfer engine: section 6.13's three cases, step by step; WIDTH 0
  as 65,536; WIDTH and OFFSET read when used; a START-ADDRESS written
  during a transfer taking effect only at the next SET-XFER-GO; XFERCNTL
  bit 9; the wrap at 2^18 and `past_end` set by the step that wraps,
  `fb-address-wrap` recorded at the next access and not at a transfer
  that ends exactly at the end of video memory.
- Superword writes: a chip pattern per bank and backplane lands at the
  pixels and planes of `fb-plane-map`; Global-Enable clear gives 1; the
  overlay keeps planes 0 to 3; every XFERCNTL and SYSCNTL case of section
  6.6 stops.
- Superword reads: the pipe (the priming read drives 0; read k + 1
  drives superword k); the lines of the named bank and only those; the
  levels holding across non-block bundles until the next block command;
  the overlay's planes 4 to 7 read 0.
- The serial port: the half-block address formula and the word's bit
  layout against the library's (research survey §58, finding 8); reads
  and writes of each plane and buffer; overlay planes 4 to 7.
- Scratch memory, LUT-GO and the start pointer: AUTOINC advancing and
  wrapping; LUT-GO copying 777 low bytes from AUTOINC with wrap into
  `lut`; LOAD-START-POINTER storing `display_start`; `fb-scratch-size` at
  0x2800 and above; STATUS bit 3 reading 1 at once.
- STATUS and the raster: 0x003F and 0x007F; bit 6 at c mod F = S − 1, S,
  F − 1 and 0, with F and S the two constants of section 5.1.
- Canonical state: after every operation of a random stream the fields
  hold values within their kinds (invariant F5).

**`tests/test_fb_picture.c`, the renderer:**

- Each reading V1 to V9 on a constructed board: enables, both sizes,
  replication in both modes, the NTSC fields, each tag and an unknown
  one, a run crossing a row of blocks, 8-bit and 24-bit colour, the three
  overlay cases.
- Colours: on an 8-bit line each pixel's colour is the colour table's
  three entries for its buffer's value; on a 24-bit line each component
  is its table's entry for that buffer's value; an overlay pixel takes
  its overlay colour, white or black; a black line and a blank screen
  are black.
- Bounds: random boards and scan-line tables, including addresses near
  65,535, render without a fault under ASan and UBSan, and every pixel
  written is inside width × height.
- Rendering twice gives the same bytes in every member, and leaves the
  state's digest unchanged (invariant F8).

**The configuration and `-G`** (`tests/test_config.c`, the front end's
command tests): the `io` grammar and the backplane rule, every backplane
each machine has accepted. For `-G`: refused without a board and for a
path that exists; the PPM's header and bytes; a write that fails,
under a file-size limit below the picture's size with SIGXFSZ ignored,
leaves no file under the path.

**The panel's picture** is tested with the panel (`design-panel.md`
§§11.2, 11.5): the RGB-TILE's encoding, HELLO's flag, the picture step
against a stand-in inspection whose generation and picture the test
sets, the send buffer, the viewer's validator and tile table, the wire
agreement with tiles, and the page's checks in `picture.js`.

### 11.3 Pinned tests

Each pins a behaviour taken from a historical source, and cites it:

| Behaviour | Test | Source |
|---|---|---|
| the presence test's walking one and its failure without a board | the test program `tests/array/io-presence.cm2t`, which runs the routine's sequence of section 6.13 with and without a board | research survey §58, finding 7; §67, finding 7 |
| the three stepping cases | `test_fb_transfer.c`, as in section 6.13 | research survey §67, finding 5 |
| the plane mapping against TMC's oracle | for every chip of a bank, the pixel and plane FIND-X-Y-Z-VALUE gives | `verifiers.lisp`, research survey §67, finding 6 |
| the serial word's bit layout and half-block address | `test_fb_transfer.c` | research survey §58, finding 8 |
| the register numbers and the STATUS bits | `test_fb.c`, the table's names | `constants.lisp`, research survey §58, finding 6 |
| cold boot's broadcast write | a test program issuing WRITE-REG at register 0 with 0x8F00 under mask 0xFF and number 1, to boards numbered 1 and 2 | manual §16.4; research survey §58, finding 24 |
| cold boot's I/O word carries no provenance bit | cold boot of the 6.1.04 CM-2 image with `io none`: every bundle that carries an IO-CNTL code, the broadcast WRITE-REG's, has `provenance` 0, so the step driver records no inference through the I/O part; skipped, with a message, when `CM2_RUNTIME_DIR` is unset. A failure means cold boot rests on a reading through the I/O part on every machine, which section 8 excludes, and reopens the design rather than the test | manual §16.4; research survey §58, finding 24; §70, finding 5 |
| the scan-line tags and rows | `test_fb_picture.c` | `slag.lisp`, research survey §58, finding 11 |
| the read routine's chip select, the argument AND 0xC00, and so which gangs receive the board's word | the gang tests of section 11.2, whose routine is the listing's sequence of words | research survey §58, finding 4; the listing of research survey §67 |
| TMC's I/O and READ words decode without a stop | every word of the 6.1.04 CM-2 image, in both layouts, that carries an IO-CNTL code or issues READ decodes without a decode-time stop, neither code 7 nor `bus-read-conflict`, and the test's counts of register commands, block commands by CM opcode, loads of the I/O select and READ words equal the record's; skipped, with a message, when `CM2_RUNTIME_DIR` is unset | research survey §70, findings 2 to 6 |

### 11.4 Differential and property tests

- **Engine pairs with a board.** The random program generator gives
  machines of 8,192 processors with the board at backplane 1, of 16,384
  in one section at backplanes 1 and 2, of 16,384 in two sections at
  backplane 3, of 32,768 in two sections with the board in each section,
  and of 32,768 in four sections at backplanes 5 and 7, programs that
  mix block and register commands with the chips' operations, cycles
  that break the bus-read rule among them, and TMC's write and read loops
  and its vertical-sync poll. Every engine pair the project compares
  (reference and packed, one pass and bus by bus, fused and unfused,
  sharded and single-thread, idle skipping and stepping, quiet repeats
  and stepping, run-ahead and lockstep) must agree bit for bit on every
  result and on the whole state, the I/O part's through its `differs`
  hook. The suites run with every fast path of the registry off in turn and all off, as
  the project's suites do, so a fast path added to the registry is
  covered with no edit here.
- **F2, the owner test and the admission.** For every opcode and field
  combination with IO-CNTL 0, `array_cycle_chips_only()` and
  `array_chips_alone()` give the same answers with `io none`, with a
  board and without the part; an LLS run with a board fuses and takes the
  one-pass step exactly as it does without one (the path counters show
  it). With IO-CNTL 2 to 6, and 1 without a board, `array_chips_alone()`
  gives the answer of the same cycle with IO-CNTL 0 wherever the decode
  raises no stop, and with 1 on a machine with a board it refuses; TMC's write loop with a board takes
  every bundle on the one pass, and its poll's READ-REGs take the step bus
  by bus (the path counters show it).
- **F3 under idle skipping.** A vertical-sync wait whose loop the
  sequencer skips as idle in places, run with `array-idle-skip` and
  `seq-idle-skip` on and off, reads the same STATUS values at the same
  bundles.
- **F6, the display state.** Two boards that differ only in their
  display states, by LUT-GO and LOAD-START-POINTER from different
  scratch words later overwritten, run one random command stream, which
  writes neither LUT-GO nor LOAD-START-POINTER since either would make
  the two display states equal, and agree on every result and on every
  field but `lut` and `display_start`, which still differ at the end.
- **The generation.** After every step of a random stream, an unchanged
  generation means an unchanged picture.
- **F10, sections as machines.** A two-section machine with the board in
  section 0, then in section 1, runs a stream that clocks the sections
  apart; each section's results equal those of a one-section machine
  running that section's bundles (`design-array.md` invariant I14).
- **Snapshots.** Save and restore at a rest point of a transfer chosen
  so that the pipe holds a fetched superword, `past_end` is set and
  lines are driven, over a picture that is not uniform; the continued
  run equals the uninterrupted one bit for bit, the picture before the
  save equals the picture after the restore, and the generation advances
  once.
- **Restore fuzzing.** The snapshot fuzz target's seeds include machines
  with a board and without one, and mutations of the I/O state's bytes
  must give a diagnostic or a valid machine, never a fault.

### 11.5 Guest scenarios

Each runs the full-system route with the console harness
(`design-frontend.md` §11) on a guest image for its configuration.
Pictures are pinned through recordings: a scenario's run is recorded
once, the recording replays with `-G`, and the picture's SHA-256 is the
expectation, which only a reviewed change of the board's model changes.

| # | Scenario | Machine | Expectation |
|---|---|---|---|
| G1 | `julia.cs` reaches its display menu | `io none`, 8,192 processors | the menu offers no framebuffer and asks for the name of an X display, as the full-system runs record (research survey §58) |
| G2 | `julia.cs` reaches its display menu | `io framebuffer:1:2`, 8,192 | the menu lists the framebuffer; choosing it attaches and initializes the board without a stop |
| G3 | `julia.cs` draws frames | as G2 | the replayed picture's digest; the picture is not uniform |
| G4 | `life.cs` draws frames | as G2 | as G3 |
| G5 | a guest program writes patterns with CMFB's superword writes and reads them back with read-always, in 8-bit, 24-bit and overlay buffers, at both banks | `io framebuffer:1:2` at 8,192; `io framebuffer:2:1` at 16,384 | the program prints its own pass line; the picture's digest |
| G6 | the same program through WRITE-PIXEL and READ-PIXEL | as G5 | as G5 |
| G7 | double buffering with vertical-sync waits on a gang | `io framebuffer:1:2` at 32,768 processors in two sections | the waits end; the swaps show in the picture |
| G8 | a paired snapshot during G3, restored | as G2 | the restored run's picture at the recording's end equals the uninterrupted run's |
| G9 | `julia.cs` reaches its display menu on a gang | `io framebuffer:3:1` at 16,384 processors in two sections | attached to sequencer 1 alone, the menu lists the framebuffer; attached to both sequencers, it does not (section 6.3) |

The guest programs of G5 and G6 are built inside the guest from source
in our own words (CLAUDE.md, the language rules for guest programs), and
compare what they read with what they wrote, so they check the transfer
path end to end without trusting the host's view.

### 11.6 Sanitizers

`make check-asan` and `make check-ubsan` run the whole suite, the
board's, the renderer's and the restore's tests among them: the design
touches a parser, machine-state layout, snapshots and bit-level code,
which the project's rules list for both. `make check-tsan` runs the
sharded suites with a board, since the I/O line is a per-chip element
that LOADA reads on the parallel path.

### 11.7 The bit-exactness obligations

- Every engine pair agrees with a board at every observable boundary:
  replies, sense outputs, RDATA, the I/O latch, modeled time, stops, the
  inference record and the whole state (invariant F9).
- No fast path is defined for the board: its model is one code path on
  every engine, so the obligation reduces to the chips' elements it reads
  and writes, which every engine pair compares.
- The packed engine's LOADA from `io-line` equals the reference engine's
  per-chip load, in every lane.
- Idle skipping and quiet repeats leave STATUS's raster bit as stepping
  does, because the bit is derived from the section clock.
- The renderer is not an engine pair; its output is pinned by its unit
  tests and the guest scenarios' digests.

## 12. Performance

### 12.1 Cost model

*Bundles without an I/O command* pay one more read per LOADA: the packed
engine's LOADA computes the I/O latch and its source field from the line
array, one 64-bit word per four chips, rather than storing constants;
that is 128 words at 8,192 processors and 1,024 at 65,536, beside the
plane rows a LOADA writes, 128 to 1,024 words each. The two fields'
stores, as constants, take 4.7% of a bundle at 65,536 processors
(*measured*, host measurements §21); the read adds one load a word to
their two stores a word, *estimated* at up to half their cost again,
so under 2.5% of a LOADA at 65,536 and under 3 ns at 8,192. Nothing
else changes for them. Should `array-lls` show more than the budget of
section 12.2, `design-array.md` §15 gives the remedy, a constant fill
where no board can drive a line.

*Bundles with an I/O command* take the one-pass step wherever the step
bus by bus would call no rows, drive or resolve hook (decision D36;
section 6.14), and the I/O part adds its own work to whichever step
runs:

| Bundle | Step | The I/O system's work |
|---|---|---|
| LOADA with WRITE-BLOCK | one pass | 512 reads through `array_step_read()`, the global latch and Global-Enable of the bank's 256 chips; 32 pixels written; the write entry releases every line, with no value read |
| STORE with READ-BLOCK | one pass | the value hook for every chip of each clocked section, 512 at 8,192 processors and 4,096 at 65,536; 32 pixels read |
| WRITE-REG | one pass | one register |
| READ-REG | one pass without a board; bus by bus with one | one register, and with a board its drive of the bus |
| a STORE of TMC's loops, which strobes the lights | one pass (`design-panel.md` §6.1) | none; the lights' receive costs the strobe |

The figures, per bundle on one thread of the primary host (Apple M4
Max, Apple clang 21, `-O2 -g`):

- **A bundle the one pass takes**, about 280 to 320 ns at 8,192
  processors and 1.37 to 1.62 µs at 65,536 in four sections:
  `array-context` and `array-lls` with the one-pass STORE (*measured*,
  host measurements §§23, 23.1).
- **A step bus by bus**, about 17 µs more than the one pass at 8,192
  processors and 137 to 141 µs more at 65,536: a STORE that strobes, in
  which the step calls no part's hook (*measured*, host measurements
  §25; with the lanes' fill 16.5 to 17.3 µs and 131.5 to 136.3 µs,
  host measurements §28.1). A READ-REG on a machine with a board adds one hook, the board's
  drive of a register, and is assumed to cost the same; `io-status-poll`
  checks the assumption (section 12.3). A bundle that latches on the
  cube wires adds the resolution of every chip's cube pins, and *the
  backplane swaps* below state the cost assumed for it.
- **A strobe**, about 0.19 µs at the 512 lights of 8,192 processors and
  1.55 to 2 µs at 4,096: a scratch kernel's fold, scaled, and the budget
  N3 (`design-panel.md` §12.3; *estimated* above 1.55 µs).
- **A validated call**, an accessor's or a value hook's, 5 to 20 ns:
  *estimated* from an out-of-line call through a validator and a few
  dozen instructions, which no measurement isolates; the chip-by-chip
  paths' 16 to 35 ns a chip (host measurements §6) bound it from above.
- **A write of the line array**, one 64-bit word per four chips, about
  0.15 µs at 8,192 processors and 1.3 µs at 65,536, at the 1.1 to
  1.3 ns a word that `design-array.md` §12.1 gives a plane's word
  (*estimated*).

A superword of TMC's write loop is two bundles: a STORE that strobes the
lights and puts the data bit on the pins, then the LOADA with
WRITE-BLOCK (research survey §58, finding 8):

| Part of a write superword | 8,192 processors | 65,536 processors |
|---|---|---|
| two one-pass bundles | 0.56 to 0.64 µs | 2.74 to 3.24 µs |
| the strobe | 0.19 µs | 1.55 to 2 µs |
| the board's 512 reads and 32 pixels | 2.6 to 10.3 µs | 2.6 to 10.3 µs |
| the released lines | 0.15 µs | 1.3 µs |
| the superword | 3.5 to 11.3 µs | 8.2 to 16.8 µs |

A superword of the read loop is a STORE with READ-BLOCK and a LOADA,
with the same bundles, strobe and line writes; in place of the board's
reads come the value hook's calls, 2.6 to 10.3 µs at 8,192 processors
and 20.5 to 82 µs at 65,536, so 3.5 to 11.3 µs and 26 to 89 µs a
superword. Every bundle with an I/O command is marked `may_stop` on a
machine with a board, so the sequencer drains the array through it at
the end of its slot (section 6.14), which costs about what lockstep
costs over run-ahead: 1 to 4% of a slot (`seq-runahead-depth`, host
measurements §20, *measured*). The sequencer's interpretation of each
word lies outside these figures, about a tenth of a microsecond a word
at 8,192 processors by `seq-slot`'s whole slots of 342 to 423 ns
(host measurements §20; *estimated*). TMC's loops give the counts
(research survey §§58, 67). A machine of one backplane runs the transfer
loop alone; a larger one also runs the library's backplane swaps,
counted below:

| Workload | Bundles of the transfer loop | At 8,192 processors | At 65,536: the transfer loop alone | At 65,536 with the swaps |
|---|---|---|---|---|
| a full 1,280 × 1,024 8-bit frame | 81,920: 40,960 write superwords | 0.14 to 0.46 s | 0.34 to 0.69 s | about 2.9 to 3.6 s |
| the same in 24-bit colour | 245,760 | 0.43 to 1.4 s | 1.0 to 2.1 s | about 9 to 11 s |
| INITIALIZE-DISPLAY's clear of four buffers | 524,288 | 0.92 to 3.0 s | 2.1 to 4.4 s | the swaps not counted |
| a full 8-bit frame read back | 81,920: 40,960 read superwords | 0.14 to 0.46 s | 1.1 to 3.6 s | about 3.7 to 6.5 s |
| one vertical-sync wait, at most a frame of polls | about 116,660: 3,153 polls of 37 words, two of them READ-REGs | up to 0.13 to 0.15 s | up to 0.9 to 1.1 s | no swap |

All the rows are *estimated*, from the figures above and the counted
commands; the wait's other 35 words a poll are taken at a one-pass
bundle's cost or an idle NOP's, 176 to 320 ns at 8,192 processors and
0.43 to 1.62 µs at 65,536 (host measurements §§23, 23.1).

*The backplane swaps.* Only processors of the board's backplane reach
its pins, so on a machine of more than one backplane the library moves
each tile's planes between that backplane and the others in CM memory,
around a transfer of the board's backplane for each backplane of the
machine (research survey §67, finding 4). A tile holds one pixel a
processor, so a full picture is 80 tiles at 16,384 processors, 40 at
32,768 and 20 at 65,536. At 65,536 each tile takes 7 swaps of its 8
planes when the board is at backplane 1, and up to 3 more on another
backplane [`superword-io.lisp`, BACKPLANE-SWAPPING-AND-WRITING-STUFF
and BACKPLANE-SWAPPING-AND-READING-STUFF]. A swap moves each bit with
16 rounds of four words: a STORE that sends and latches on the cube
wires, then three RUGs, of which one sends and latches and two only
send [`swapping-ucode.lisp`,
EXECUTE-SWAP-OVER-WIRES-INTERNAL]. The two words that latch take the
one-pass step beside their cube bus, as every bundle that latches does
unless a send that loads R meets a section that drives or writes the
memory lanes (decision D36; `design-array.md` §6.12). No opcode both
loads R and drives a lane, LOADB and RUG-NEWS being the two that load
R (`design-array.md` §6.3), so where every section runs the same swap
word, as the routine issues it to the whole machine (an inference from
its words), the swap's words all take the one pass. A send-only word with no
latch in its bundle sends nothing, since the decode clears an unheard
send (`design-array.md` §6.9), and takes the one pass alone. With the
board at backplane 1, a full 8-bit picture therefore costs 20,480
bundles that latch at 16,384 processors, 30,720 at 32,768 and 35,840 at
65,536, each a one-pass step beside its cube bus, and about as many
one-pass bundles that only send.

Host measurements §29 measures a bundle that latches on the cube wires
on both steps at 65,536 processors: a cube swap's NOP (`cube-swap`)
152 to 156 µs on the step bus by bus and 87 to 89 µs on the one-pass
step beside its cube bus, a NEWS STORE (`news-shift`) 218 to 219 µs
and 95 to 98 µs (Apple M4 Max, Apple clang 21.0.0, `-O2 -g`,
`cm2-bench -r 5`, one shard, medians of five, `design-array.md`
§12.1). A full 8-bit picture's swaps then take about 3.1 to 3.5 s at
65,536, against 5.4 to 7.8 s for the same bundles on the step bus by
bus, and their send-only bundles add under 0.1 s. A 24-bit picture
takes three times the swaps, and a board outside backplane 1 up to 3/7
more. The swaps dominate every transfer on a machine of more than one
backplane. The figures are *estimated* from the routines' words and
those costs, and scenario G7 times the swaps at 32,768 processors
(section 12.3).

The board's 512 reads are most of a write superword at 8,192
processors, the value hook's calls most of a read superword at 65,536,
and the register reads bus by bus most of a wait at either size;
section 12.4 gives the remedy for each, should a benchmark call for it,
and says why the swaps have none here. The modeled time of the same
work is the cost model's: 16 ticks per superword in the write loop and
19 in the read loop (research survey §67, finding 9), so a full 8-bit
frame takes about 23 ms of modeled time.

*The picture* on the panel (section 7.5; `design-panel.md` §§6.3,
12). At a check that finds the generation
changed, the render visits every pixel once, about 1.3 million at 1,280
× 1,024, each a block address, up to three table lookups and an overlay
test: *estimated* 3 to 5 ms on the primary host. The comparison of
`current` with `sent` reads at most 7.9 MB: *estimated* under 1 ms, at
memory bandwidth. Each tile sent costs a copy into the outbox and one
`send()`: *estimated* 2 to 5 µs, from the few microseconds
`design-panel.md` §15.1 gives a frame's send of 4 KiB. The count of
messages sets that cost more than their bytes do, since a copy of 3 KiB
takes a fraction of a microsecond at memory bandwidth (*estimated*). The
bytes:

| What the panel sends | Messages | Bytes | At 640 tiles a frame |
|---|---|---|---|
| a whole picture: after a swap of buffers, a change of size, or a LUT-GO that changes every tile | 1,280 RGB-TILEs | 3,962,880 | two frames, 118.9 MB/s while it goes |
| one changed tile | 1 | 3,096 | one message |

At most one whole picture goes out per check, 7.5 checks a second, so
the channel carries at most 29.7 MB/s. TMC's demos double-buffer: they
draw into the buffer not shown, which changes no tile, and swap at a
retrace, which changes the whole picture once per drawn frame. On the
emulation thread a check that finds a change costs *estimated* 4 to
6 ms, a whole picture's sends 2.6 to 6.4 ms more over two frames, and a
check that finds none a generation read. While a demo draws, the
generation changes between any two checks, so the panel renders 7.5
times a second, 3% to 4.5% of the emulation thread, and sends a whole
picture at each swap. At the frame times of the table above, a frame
and its wait, there are up to about seven swaps a second at 8,192
processors, and under one in 14 s at 65,536, where the backplane swaps
dominate. The sends then add up to 4.5 points at 8,192 processors and
next to nothing at 65,536: *estimated* 3% to 9% of the emulation thread
at 8,192 processors and 3% to 4.5% at 65,536, against the budget of 10%
(section 12.2). The interval between checks, every eighth frame, is the
one constant that trades the picture's latency for that share. Indexed
tiles of one byte a pixel would cut the bytes to about a third and leave
the count of messages, and so most of the sends' cost, as it is;
section 15.14 weighs them. The viewer validates and base64-encodes each
message once, at most 38,400 tiles a second in a burst; its drain rate
is *unmeasured* (`design-panel.md` §12.4 measures it), and a viewer
slower than a burst holds the rest in the 4 MiB send buffer; frames are
then dropped and tiles wait until it drains (`design-panel.md` §§6.3,
6.4).

*Memory:* the board's 8.1 MiB in the machine, on a machine with a board;
outside it, the panel's two pictures, 7.9 MB, the viewer's tile table,
at most 5.2 MB, and the page's canvas, 5.2 MB (`design-panel.md` §5.8).

*Snapshots:* about 8.5 MB more with a board, written and hashed once per
snapshot.

*Build time:* four source files and one schema file of three owners; the
generated code walks the large arrays in loops.

### 12.2 Budgets

- **No regression without I/O work.** The I/O line's read adds at most
  2% to `array-lls` and `array-lils` at 8,192 and 65,536 processors on
  the primary host, measured against a build without it in one session.
- **A frame at 8,192 processors.** A full 8-bit frame of `julia.cs`'s
  write loop within 3 s of host time on the primary host. A miss calls
  for the first remedy of section 12.4.
- **The panel's picture** has its budget in `design-panel.md` §12.3: at
  most 10% of the emulation thread while TMC's demos draw (G3, G4), and
  nothing while the picture stays the same.

### 12.3 Benchmarks

`cm2-bench` has four workloads for the I/O system, run on the primary
host (Apple M4 Max) with the compiler, flags, load and baseline recorded
in `docs/host-measurements.md`:

- `io-superword`: TMC's write-loop pairs, a STORE that strobes the
  lights and a LOADA with WRITE-BLOCK, and its read-loop pairs, a STORE
  with READ-BLOCK and a LOADA, at 8,192 and 65,536 processors, with
  `array-chips-alone` on and off. The baseline is `array-lls` at the same
  size, whose pairs have no I/O command and no strobe; the difference is
  the strobe, the board's calls and the line writes of section 12.1's
  table.
- `io-status-poll`: TMC's 37-word vertical-sync poll, with its two
  READ-REGs, on a machine with a board and on one without, whose
  READ-REGs take the one pass; the difference is what the step bus by
  bus costs a poll.
- `io-render`: the renderer on a full high-resolution picture with 8-bit
  and 24-bit tags.
- `io-picture-step`: the panel's picture step on a whole changed
  picture, which `design-panel.md` §12.4 specifies beside the viewer's
  drain rate.

The guest scenarios G3 and G7, timed from their recordings' replay, give
the frame and wait times of section 12.1's table at 8,192 and 32,768
processors, the backplane swaps included at 32,768.

### 12.4 Remedies, should a benchmark call for one

Each of the three costs that dominate the transfer loop in section
12.1's table has a remedy that keeps the one-pass step's definition and
every result. None is
part of the design until its benchmark shows the cost matters, since
each adds an interface to the array for a gain that only an estimate
supports.

- **A bulk read of a bank's global levels**, for the write loop, which
  `io-superword` decides. The board's 512 calls of `array_step_read()`
  become one call per item for the bank's 256 chips, each giving one bit
  a chip in four 64-bit words, from which the receive computes the 256
  levels a word at a time. Its contract is that of 256 calls of
  `array_step_read()`, through the same validator, applied once to the
  range: the same reach, the same state before the step and the same
  `power-up-zero` record. It would take a write superword at 8,192
  processors from 3.5 to 11.3 µs to about 1 µs (*estimated*: the
  calls' 2.6 to 10.3 µs leave).
- **A bulk form of the value hook**, for the read loop, which
  `io-superword` decides at 65,536 processors. A part gives the values
  of a range's chips in one call, and the chips' read entry writes the
  range's lines from them; its contract is that of one value call per
  chip of the range, in chip order. The I/O part answers a range outside
  the board's bank with every line released, and the bank's 256 chips
  from the fetched superword. It would take a read superword at 65,536
  processors from 26 to 89 µs to about 6 to 7 µs (*estimated*: the
  calls' 20.5 to 82 µs leave).
- **A part's drive of the instruction bus in one pass**, for the
  vertical-sync wait, which `io-status-poll` decides: the remedy
  `design-array.md` §16.3, item 7, gives for a READ of a board's
  register, a one-pass step that calls a part's drive hook for the
  instruction bus alone and settles its word beside the chips' through
  `settle_instr_bus()`, with the check of declared drivers for that bus.
  It would take a wait of a frame's polls at 65,536 processors from 0.9
  to 1.1 s to about 0.06 to 0.19 s (*estimated*: two one-pass bundles a
  poll in place of two steps bus by bus).

Each bulk form is checked as the one-pass step is: the engine pairs run
the per-chip form and the bulk form on the same streams and compare
every result and the state, and the bulk form has its own off switch
in the fast-path registry, whose reference is the per-chip form.

The backplane swaps of section 12.1 have no remedy here. Their cost is
the cube bus of every bundle that latches on the cube wires, which the
array runs beside its one-pass step (decision D36) for every program,
not only the framebuffer library, so a cheaper path for those bundles,
such as the packed cube bus that `design-router.md` §15 weighs, is the
array's to weigh, against its own benchmarks.

## 13. Portability

The design uses no platform API. The board, the renderer and the
inspection functions are plain C17 over the machine's own memory; the
PPM writer uses `open(2)` and `write(2)` with the flags of section 7.6,
which macOS and Linux share; the panel's tiles use the channel's socket
code, behind the platform layer (`design-panel.md` §13). The send
buffer's size is the one difference between hosts: macOS grants the
4 MiB the panel asks for and Linux caps it at `net.core.wmem_max`, and
the panel keeps what it is granted, so a smaller buffer costs redraw time
and nothing else (`design-panel.md` §§6.4, 13). The viewer's base64 is
Ruby's core `Array#pack("m0")`, and the page's drawing is the standard
canvas 2D API, so neither adds a library. Nothing depends on byte order:
the schema's encodings, the channel's little-endian fields and the PPM's
byte stream are each written field by field.

## 14. Dependencies

No dependency is added. The board's state uses the state schema and its
generator; the picture travels on the front panel's channel and is drawn
with the browser's canvas; the file is a PPM, which needs no encoder
library, where PNG would need deflate. Section 15.12 weighs compressed
tiles, the one place a codec library could enter.

## 15. Alternatives considered

### 15.1 The I/O line in the board's state

The board would keep each chip's driven level, and LOADA would read it
through the I/O part's value hook, as LOADA reads flag 6 from the
router. It is the shortest path to a working read, and it loses on
cost: every LOADA on every machine would declare the I/O part among its
value parts and call its value hook for every chip, and would fail the
owner test where the part is modeled, which is every machine (decision
D33), so LLS and LILS would lose fusion and active skipping, and every
LOADA would pay a hook call per chip on the one-pass step. Keeping the
line in the chips' state makes the board invisible to a bundle without
an I/O command (invariant F2), at the price of one per-chip element.

### 15.2 Decoded board selects in the bundle

Each sequencer's IO SEL PAL decodes the select with its own ID [SEQSCH
sheet 33], so the bundle could carry each section's decoded result
(whether the board on its own or its buffered backplane answers) instead
of the raw bits. The register keeps its value across words, so after
the first framebuffer access every bundle of a gang would hold different
records in its sections, and the array would decode each section of the
gang apart from then on, for the rest of the run. The raw bits are equal
across a gang that loads them from one input-FIFO word, which TMC's
routines do, and each section applies them to the backplanes its own
sequencer drives, as it applies MADDR to its own memory.

### 15.3 A raster in modeled time

The vertical-sync bit could follow modeled time, 60 frames per modeled
second, which is what a monitor sees. The array reads nothing but
bundles (decision D3), and modeled time is the cost model's (decisions
D9, D17), so the board would need a path from the cost model into the
array step, which run-ahead and the period advance would have to honour
too. Counting the board section's bundles keeps the raster a pure
function of the section clock the array keeps (invariant F3); the frame it
gives in TMC's poll loop is about 17.5 ms against the monitor's 16.7
(section 6.10), and no software measures it.

### 15.4 A board that is ready only when idle

The board could drop I/O ready during a transfer or a LUT-GO and
raise STATUS's pending bits, as a real board may have. No source says
when or for how long (research survey §67, finding 8), so any timing
would be invented; it would add state that idle skipping and the
gang's ready combination must honour; and TMC's loops, which only wait,
behave the same with an always-ready board. Decision D34 takes the
always-ready line.

### 15.5 Garbage, or a stop, for every unanswered register read

The model could stop at every register read that no board answers,
the strictest reading of TMC's warning about unterminated buses. It
would break the three uses that need 0xFFFF on a present backplane: the
framebuffer's presence test without a board, the CMIOC presence count,
and the gang's vertical-sync wait (research survey §67, finding 7). It
could also stop only in the one case the warning names, a backplane the
machine lacks. That case has no value a source gives, no TMC routine
issues it on a machine whose guest configuration file cm2 writes, and a
stop would be a second rule beside 0xFFFF for one undriven bus. The
model reads 0xFFFF in every case (decision D33).

### 15.6 A separate RDATA path for the board

The board could load RDATA itself, beside the read-data pipeline. That
would be a second definition of when and how a read's word reaches the
sequencer, with its own latency and its own undriven case. Making the
register read a bus read gives the board the pipeline's latency, its
canonical form, its audit and its recording rules with one action flag.

### 15.7 The picture's transport

| Option | How it works | Why it loses or wins |
|---|---|---|
| tiles on the panel's channel (chosen) | the panel renders at most 7.5 times a second when the board changed, and sends up to 640 changed tiles of 32 × 32 RGB pixels a frame on the socket that carries the lights; the viewer keeps the latest tile of each place and streams them to the page | no added process, platform mechanism or library; one message type; the outbox, the message bound and the viewer's validation stay as they are; a whole picture is in the socket two frames after the check that finds it changed (section 7.5) |
| indexed tiles beside RGB tiles | section 15.14 | section 15.14 |
| the shared segment of `design-panel.md` §15.1, option B | the emulation thread writes the picture into a segment with per-buffer sequence counts, passed to the viewer by descriptor; a C reader uploads tiles to a WebGL texture | full frames at 30 frames a second; but a second channel beside the socket that carries the lights, to secure and to keep in step with it: a descriptor to pass, a writable mapping to keep one way, a C component in the viewer, a platform addition, and a memory-ordering argument across processes with no sanitizer to check it (`design-panel.md` §15.1), for frames that TMC's demos produce a few times a second at most on cm2 (section 12.1) |
| whole pictures on the channel | 3.9 MB per picture through the outbox | an outbox, a message bound and a viewer buffer a thousand times larger, and most of each picture unchanged |
| compressed tiles | a codec's bytes in place of the tiles' raw bytes | section 15.12 |
| a page or process of its own | a second viewer for the picture | a second spawn, port, token and lifetime for the launcher to manage, for what the panel's page can show |
| `-G` alone | the picture written to a file at the end of the run | the simplest, but it drops the live view R7 asks for; `-G` stays beside the tiles as the exact final picture and the guest scenarios' oracle |
| the picture on the room's display in the 3D scene | a texture from the picture on the monitor model of `design-panel.md` §5.7 | 1,280 × 1,024 pixels on a small screen in a room are not legible; a 2D card over the view is |

Option B of `design-panel.md` §15.1 pays for frames at 30 a second. The
cost model of section 12.1 shows that cm2 draws a framebuffer frame in
seconds, so the tiles carry every change soon after it is made with no
second channel, and the project owner chose them, with `-G` beside them
(decision Q1, section 16.2).

### 15.8 A private owner for the display state

The colour tables and the start pointer could be a private owner,
`fb_display`, in a file of its own whose state the board's code could
not name, so that no step function could read them by construction. It
costs a second schema file, a second owner in the saved form and its
digest, functions the commit must call to change the private state, and
a private header the import check must keep out of the step's files, so
the guarantee would still rest on that check. The board's fields, with
the renderer in a file without a step hook and invariant F6's
independence test, give the assurance that matters: any result that
comes to depend on the display state fails the test. The simpler option
is taken (section 5.5).

### 15.9 A generation that counts every command

The generation could count every command the board answers. That count
changes whenever the picture can change, as the write count does, but
it also changes at every STATUS poll, so each vertical-sync wait would
make the panel render 7.5 times a second with nothing to show. The
count of write commands changes whenever the picture can change too,
since no read command changes what the renderer reads, and it follows
from the command's direction alone (section 5.6).

### 15.10 The cheaper and the fuller scopes

A write-only board without the serial port would reach the demos'
pictures; section 1.5 says why the design takes the read path and the
serial port too. A fuller board, with the sync generator's timing, the
error and NVM registers, the busy bits and wide transfers, has no
source for most of what it would do and no software that observes it.

### 15.11 Bulk forms from the start

The two bulk forms of section 12.4 could be part of the design from the
start: the board would read a bank's global levels in two calls, and
the read entry would take a range's lines in one. Under the one-pass
step they are the larger share of a superword's estimated cost, a write
superword's at 8,192 processors and a read superword's at 65,536
(section 12.1). Each adds an interface to the array, a contract that
must equal the per-chip form's, an off switch and a differential suite,
and the per-chip forms meet the frame budget by the estimate, a full
8-bit frame in 0.14 to 0.46 s of the 3 s allowed at 8,192 processors
(section 12.2). The design keeps the per-chip forms, which the array
already has, and `io-superword` decides whether a bulk form is worth
its interface. The write entry that releases every line without a value
read is a different case and is in the design (section 5.3): it removes
a hook call per chip from every write superword and adds nothing, since
a board drives no line in a write.

### 15.12 Compressed tiles (WebP, HEIC, PNG)

The tiles could travel in a codec's format, which the page decodes
natively. That loses on every count that matters here:

- **The bytes are nearly free.** The channel is a local socket pair and
  the event stream a connection on 127.0.0.1, so a byte costs a copy,
  not a link's time; the rate the panel sends at is a budget chosen for
  the emulation thread, not a link's limit.
- **The frame rate is the machine's.** cm2 draws a whole frame in
  seconds (section 12.1), so the tiles already carry every change soon
  after it is made.
- **The encoding would run on the emulation thread**, per tile, where
  every millisecond is taken from the run; a lossless codec's encoder
  costs about what PNG's does [WEBPLL], far more than a copy.
- **A lossy codec breaks exact comparison**: the page could not
  show the picture `-G` writes, and the tile comparison would compare
  something other than what the viewer holds.
- **HEIC needs libraries the project avoids**: libheif is LGPL, and its
  default HEVC encoder, x265, is GPL [LIBHEIF]; HEVC is also covered by
  patent pools (*recalled*, not checked).

If the bytes come to matter, what comes first is in place or cheap:
only changed tiles travel (section 7.5), and indexed tiles would take
one byte a pixel in 8-bit colour (section 15.14). The next step would
be HTTP's gzip content coding on the event stream,
flushed after each event, from Ruby's standard `zlib`, which loads with
`--disable-gems` as the viewer runs (*checked* with Homebrew Ruby 4.0.7
on the primary host, 2026-10-30) and which the browser inflates by
itself, with no change to the channel or the emulator.

### 15.13 Boards only where every gang finds them

On the two machines whose sections hold 8,192 processors, the
configuration could accept only the backplanes from which every gang
that holds the board's section receives its register values:
backplane 1. That refuses what TMC's operating system allows, a board
allocated with the section it belongs to [OS88 pp. 6-7], and it adds a
parser rule, a diagnostic and a test-program restriction for a
limitation the user documentation states in one table (section 6.3).
The configuration accepts every backplane the machine has (section
5.1).

### 15.14 Indexed tiles

In 8-bit colour every pixel's colour is the colour table's entry for
its byte, so a tile could carry its 1,024 bytes and a palette message
the table's 768 colours, which the page would apply. A whole 8-bit
picture would be a palette and 1,280 indexed tiles, 1,342,224 bytes in
place of 3,962,880, and a LUT-GO alone one palette message in place of
every tile that shows a changed entry. It costs two more message types;
a kind per tile, since a tile with a 24-bit, overlay or black pixel
stays RGB; a renderer that also gives indices and a flag per tile; a
palette in the viewer's table and in each event stream's catch-up; and
a recolouring path in the page. The gain is small where cm2 spends its
time. The sends cost per message more than per byte, and an indexed
picture is as many messages as an RGB one (section 12.1); the bytes
travel on a local socket (section 15.12). Only a program that animates
the colour table without drawing would see a difference, a whole
picture per check in place of one message, and by the estimate that
stays within the panel's budget: 5% to 9% of the emulation thread at
7.5 checks a second (section 12.1). The design sends RGB tiles only.
`io-picture-step`, and a guest that animates the colour table, would
show whether indexed tiles pay for their mechanism.

## 16. Risks and open questions

### 16.1 Risks

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| the board's per-chip calls, the register reads bus by bus or the backplane swaps cost more than estimated: a frame is estimated at 0.14 to 0.46 s at 8,192 processors and about 2.9 to 3.6 s at 65,536 with the swaps, and a frame's vertical-sync polls at up to 1.1 s at 65,536 (section 12.1) | medium | medium: the demos draw slowly, most on large machines | the default machine is 8,192 processors, one backplane and no swaps; `io-superword` and `io-status-poll` measure the transfer loop's costs, `cube-swap` a bundle that latches on the cube wires and G7 the swaps at 32,768 processors; section 12.4's remedies, each decided by its benchmark; a cheaper path for the swaps' latching bundles, beyond the one-pass step they take, is the array's (section 12.4) |
| the bank gating reading is wrong, so that pictures from some backplanes land in the wrong place | low | medium | `io-block-lines` is recorded at every block command; TMC's oracle pins the mapping within a bank; G5 at both banks |
| a user attaches a gang that does not receive the board's register values, on a machine of 8,192-processor sections, and the display menu omits the board (section 6.3) | medium on those two machines; none elsewhere | low: the gang of the board's own section finds it | section 6.3's table in the user documentation; G9 pins the behaviour; the QTR PAL's equations would settle the tag's reading, which IORD among the PAL's inputs puts in doubt (section 16.2) |
| the stepping rule differs in a case the library does not use | low | low: only programs outside TMC's library reach it | `fb-stepping` is recorded at every access |
| the always-ready line hides a timing a program depends on | low | low | `io-ready-always` is recorded where a word tests the line |
| the raster's frame in bundles makes a program that counts polls behave differently | low | low | TMC's waits pass with margin (section 6.10); `fb-status` is recorded at every STATUS read |
| the 0xFFFF reading is wrong for an empty slot | low | medium: the presence tests and the gang's wait | the reading is the only one under which all three uses work (research survey §67, finding 7); `undriven-bus-ones` is recorded at every sample that takes such a word |
| the picture differs from a real monitor in overlay brightness or NTSC detail | medium | low: the picture is observation-only | the readings V1 to V9 are labelled |
| the panel's renders and sends slow the emulation while a demo draws: estimated at up to 9% of the emulation thread at 8,192 processors, near the budget's edge (section 12.1) | medium | low | at most 7.5 renders a second; measured by `io-render` and `io-picture-step` against the 10% budget (section 12.2; `design-panel.md` §12.3); the interval between checks is one constant |
| the viewer drains a whole picture's burst more slowly than it arrives, so the lights' frames are dropped while the picture streams | medium | low: the lights skip frames for a moment; nothing waits | the 4 MiB send buffer holds a whole picture with room for 55 frames; the viewer's drain rate is measured (`design-panel.md` §12.4) |

### 16.2 Open questions

No question of choice is open. The project owner decided the one this
design raised, and the design follows the decision:

- **Q1, the picture's transport**, the project owner's choice among
  three options: the tiles on the panel's channel with `-G`, the shared
  segment with `-G`, or `-G` alone. The picture reaches the host as the
  changed tiles of 32 × 32 RGB pixels on the front panel's channel,
  with `-G` beside them writing the exact final picture (sections 7.5,
  7.6). The tiles add no mechanism beyond one message type, and their
  rate matches what cm2 produces (sections 12.1, 15.7). The shared
  segment of `design-panel.md` §15.1, option B, would add a second
  channel to secure and keep in step with the lights' socket, and `-G`
  alone would drop the live view R7 asks for (section 15.7).

**Questions of evidence**, each with the reading taken and what would
settle it:

- **The quarter tag of an I/O register read**
  (`nexus-read-arbitration`): taken as the chip-select bits above the
  section's chips, as for a READ, so on sections of 8,192 processors
  only some gangs receive a board's register values (section 6.3). The
  QTR PAL takes IORD among its inputs [SEQSCH sheet 34; manual §5.8], a
  lead that it forms an I/O read's tag differently, for example from
  bits 11:10 at every section size, under which every gang that holds
  the board's section would receive them. Settled by the QTR PAL's
  equations (manual question 15), or by a record of TMC's display menu
  from a gang of 8,192-processor sections with a board outside
  backplane 1.
- **Bank gating** (`io-block-lines`): taken as the A forms reaching bank
  A of the board's backplane. Settled by the framebuffer board's
  drawings, or a TMC diagnostic that drives bank B with the A form and
  checks the result.
- **Where in the word the board drives the lines**: taken as levels that
  hold until the section's next block command. Settled by the board's
  drawings or timing notes.
- **Stepping past the end of video memory** (`fb-address-wrap`): taken
  as a wrap. Settled by the board's address counter's width in its
  drawings.
- **The overlay's planes 4 to 7** (`fb-overlay-planes`): taken as
  absent. Settled by the board's memory organization.
- **The CRTC's vertical units** (`fb-status`): taken as lines. Settled
  by the sync generator's data sheet, once the part is identified.
- **Scratch memory's size** (`fb-scratch-size`): taken as 65,536 words.
  Settled by the board's drawings or a diagnostic's memory test.
- **The CM-200's board**: no reading is taken, since the configuration
  refuses the `cm-200` model (design §9.4). The 6.1.04 CM-200 image's
  framebuffer routines differ from the CM-2 image's only in 33 STOREs of
  6 ticks instead of 7 (research survey §67, finding 12), which suggests
  the same board; the design that admits the CM-200 decides it, from
  CM-200 documentation of its framebuffer.

The Nexus's combination of ready across a gang needs no answer: every
sequencer's ready is 1, and every combination of ones is 1 (section
6.11).

## 17. References

cm2's own documents:

- `docs/research-survey.md` §58, *The CM-2 framebuffer: the hardware the
  documents describe, the 1991 software that drives it, and what a model
  would need*, checked 2026-10-28 to 2026-10-29; findings 2, 4 to 8, 10
  to 13, 18, 19, 21, 22, 24.
- `docs/research-survey.md` §67, *The framebuffer's bank lines, transfer
  stepping, read pipe and I/O ready, from TMC's diagnostics, its
  microcode and the sequencer drawing*, checked 2026-10-29; findings 1 to
  12, its listing of the 6.1.04 images' framebuffer routines and its
  closing list.
- `docs/research-survey.md` §70, *The I/O controls across the 6.1.04
  CM-2 image: register commands, block-command pairings and loads of the
  I/O select*, checked 2026-10-30; findings 1 to 6.
- `docs/cm2-manual.md` §§3.2, 5.8, 11.1, 11.3, 16.4, 16.6 and questions
  10 and 15; and `docs/cm2-manual-microcode.md` (the companion) §§2.3,
  2.8, 2.11, 3.11.
- `docs/design.md` §§1.2, 1.3, 2.4, 3, 4.1, 9.4 and decisions D2, D3,
  D7 to D10, D12, D17, D22, D24, D26 to D28, D32 to D36.
- `docs/design-array.md` §§5.1 to 5.3, 5.6, 5.8, 5.9, 6.1, 6.3, 6.4, 6.8
  to 6.10, 6.12 to 6.15, 6.17, 6.18, 7.2, 7.4, 7.8, 9.2, 11.2, 12.1,
  15, 16.2, 16.3 (item 7) and invariants I14, I19, I20;
  `docs/design-router.md` §§6.4, 7.1, 12.4; `docs/design-sprint-fpu.md`
  §§6.1, 7.3, 7.5.
- `docs/design-sequencer.md` §§5.1, 5.4, 5.8, 6.2, 6.4, 6.13 to 6.15,
  7.2; `docs/design-microword.md` §§5.2, 6.5; `docs/design-partitions.md`
  §§5.3, 6.1, 6.3, 6.4, 6.6, 11 and invariant M8; `docs/design-panel.md`
  §§5.3 to 5.5, 5.7, 6.1, 6.3 to 6.5, 6.8, 6.10, 6.13, 7.2, 7.3, 7.6, 8,
  9.1, 10, 11, 12, 13, 15.1; `docs/design-snapshot.md` §5;
  `docs/design-state-schema.md` §§5.1, 5.2, 6.3, 7.3, 7.4;
  `docs/design-frontend.md` §§6.9, 6.14, 7.1, 11 and invariant I7;
  `docs/design-febi.md` §14.1; `docs/design-timing.md`.
- `docs/host-measurements.md` §6, the array engines in `cm2-bench`,
  measured 2026-10-23; §8, resolving the cube wires, measured
  2026-10-25; §20, active skipping's gain, for `seq-slot` and
  `seq-runahead-depth`; §21, where the packed engine's host time goes,
  for LOADA's constant stores; §§23 and 23.1, the one-pass STORE, for a
  one-pass bundle's and an idle NOP's cost; §25, the one-pass rule, for
  a strobe's step bus by bus and `router-llsr`, measured 2026-10-30;
  §26, what a stream socket pair's send buffer holds, measured
  2026-10-30.
- `research/microword-fields.txt`, the field table of the microword
  decoder: the formats that carry IO-CNTL, CM-OP-SF, SPRINT-OP-SF and
  the ALU-BYTE field.

Historical sources, by the identifiers of the manual's references;
archive paths are relative to `historical/archive/`, with `x-optional/`
for `cmss61-zip/x-optional/`, the cm-optional tree of ARC61 tape 2, and
SHA-256 hashes in research survey §§58 and 67:

- SEQSCH, Thinking Machines Corporation, CM-2 sequencer board
  schematics, rev 4, 1987: sheets 33 (the IO SEL and IOCNTL PALs), 34
  (the QTR PAL) and 40 to 42 (the connectors).
- OS88, Brewster Kahle, William Nesheim, Marshall Isman, *UNIX and the
  Connection Machine Operating System*, TMC OS88-1, 26 August 1988,
  pp. 6 to 7 (a framebuffer allocated with the sequencers and processors
  of its section); SHA-256 in the manual's references.
- TS90, Thinking Machines Corporation, *Connection Machine Model CM-2
  Technical Summary*, version 6.0, November 1990, pp. 102, 115 to 117;
  TS87, the same title, HA87-4, April 1987, pp. 36 to 37.
- BETA, the chip specification for the Connection Machine chip, version
  Beta, listing of 19 January 1987, pp. 7 to 9.
- GDI20, *Generic Display Interface Reference Manual for Paris*, version
  2.0, November 1991, pp. 21 to 22, 177.
- `x-optional/graphics/framebuffer/f6102/`: `constants.lisp` (register
  numbers, STATUS, SYSCNTL and XFERCNTL layouts, the colour tables'
  addresses), `low-level.lisp` (COMPUTE-IO-MASK, MAKE-SYSCNTL-WORD,
  MONITOR-ID-WIDTH, MONITOR-ID-HEIGHT, TEST-READBACK-IO-MASK),
  `superword-io.lisp` (FIND-HARDWARE-DESCRIPTION,
  BACKPLANE-SWAPPING-AND-WRITING-STUFF,
  BACKPLANE-SWAPPING-AND-READING-STUFF), `slag.lisp`
  (SETUP-SLAG-TEMP-ARRAY and the tags), `configuration.lisp`
  (FB-CONFIG-VALID-P), `attach.lisp`, `initialization.lisp`.
- `x-optional/paris/hardware/io/f6102/`: `fb-ucode-new.lisp`
  (FB-IO-WRITE-INNER, FB-GLOBAL-OR-BITS, the read and write loops),
  `old-ucmacros.lisp` (LOAD-IO-REGISTER-NUMBER,
  LOAD-BACKPLANE-MASK-AND-IO-BOARD, LOAD-CHIP-SELECT-FOR-IO-READ),
  `io-microcode.lisp` (COMBINE-BACKPLANE-MASK-AND-IO-BOARD and its
  chip-select form), `swapping-ucode.lisp`
  (EXECUTE-SWAP-OVER-WIRES-INTERNAL; SHA-256
  `d27c9f58e14e72ca7cb09c2a0d269a886707eb4a1e08850fc09d96612957236b`,
  which the survey sections do not list).
- `x-optional/diagnostics/framebuffer/f6102/`: `verifiers.lisp`
  (FIND-X-Y-Z-VALUE), `superdiags.lisp`.
- `x-optional/viz/generic-display/f2004/menu.lisp`
  (GET-AVAILABLE-DISPLAYS, PROMPT-CREATE-DISPLAY-MENU).
- ARC611 `microcode-cm2/paris-ucode.cs` and `microcode-cm200/paris-ucode.cs`,
  the 6.1.04 images, through research survey §67's listings; ARC611
  `sys/cm.c`, the bit-name string for UCSR0.
- C\* 6.0.3's `julia.cs` and `life.cs`, `tmc-more/cstar603.zip` member
  `cstar603/burst/00006`.

Other sources:

- LIBHEIF, strukturag, *libheif* README, `https://github.com/strukturag/libheif`,
  fetched 2026-10-30: the library under the GNU Lesser General Public
  License, x265 (GPL) its default HEIC encoder.
- WEBPLL, Google, *Lossless and Transparency Encoding in WebP*,
  `https://developers.google.com/speed/webp/docs/webp_lossless_alpha_study`,
  last updated 2017-08-01, fetched 2026-10-30: WebP lossless encoding
  and decoding at speeds similar to PNG's.
- socket(7), the Linux man-pages project,
  `https://man7.org/linux/man-pages/man7/socket.7.html`, fetched
  2026-10-30, `SO_SNDBUF`: the request capped by
  `/proc/sys/net/core/wmem_max`, doubled for the kernel's bookkeeping
  and read back doubled.

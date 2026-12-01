# The CM-2 Microcode: A Companion to the Reference Manual

This document is the microcode chapter of
[The Connection Machine CM-2: A Reference Manual](cm2-manual.md). It
explains how the CM-2 sequencer runs microcode. It covers the hardware the
microcode controls, the 128-bit microword field by field, how control
passes from one microinstruction to the next, how a call from the front end
reaches a microcode routine, and how the microcode is loaded. It ends with
an account of how the microword layout was recovered and how sure each part
of it is.

The main manual's chapter 8 gives an overview of the sequencer and points
here for detail. This document is the full reference for the microword.

It is written for a reader who knows what a CPU, a register, memory and an
instruction are, and nothing about this machine. Section 1 introduces the
ideas the rest depends on, and section 9 is a glossary.

## Conventions

- **Citations** use the reference keys of the main manual's
  [References](cm2-manual.md#references). As there, **[TS90 p. 91]** names a
  PDF page of the scan used. The sequencer schematics are cited by sheet,
  **[SEQSCH sheet 21]**, and a sheet number equals its PDF page. The chip
  data sheets are cited by the pages of the extracts described in the
  References entries. The research record is cited by section, as **research
  survey §13**.
- **Labels.** *Inference:* marks a conclusion of ours that no source
  states. *Unknown:* marks something no source settles. *Note:*, as in
  the main manual, marks a remark about a source: a disagreement within
  one source or between sources, a slip in a source, or a limit on what
  it covers; section 8.4 lists the disagreements. *Observation:*
  marks a count taken from the decoded microcode image for this document,
  with the tools and image of research survey §13. The image holds two
  address maps over one pool of microwords: the **primary layout**, the
  assembler's build for the WTL3132 floating-point chip, loaded on
  machines without a WTL3164, and the **alternate layout**, its build for
  the WTL3164, loaded on machines with one (section 5). Counts are for the
  primary layout unless stated. The tools are `research/ucdecode.rb` and
  the field table `research/microword-fields.txt`. Research survey §15
  records an observation, with its method and the alternate layout's
  figures, so that it can be re-measured, unless the observation cites
  another survey section, which then records it; section 8.3 indexes
  those of §15.
- **Machine identity.** The sequencer described is the CM-2's "rev 4"
  microcontroller, as documented by the CMOST 6.1 microcode assembler
  [rev-4-uwdefs] and drawn in the 1987 board schematics [SEQSCH]. The
  processor chip is the Beta chip [BETA]. The microcode image is CMOST
  6.1.04 `microcode-cm2/paris-ucode.cs` (SHA-256 `d7186c7e...`, research
  survey §13). The CM-200 sequencer and its microcode are not covered.
- **Proprietary material.** This document contains no listing of
  Thinking Machines microcode and no decoded dump of real microwords.
  What it says about the image is of two kinds: aggregate counts, and
  functional descriptions, in our own words, of the fixed low addresses,
  the dispatch cycle and the trap vectors, with a few single-word
  examples that name the routine they come from. The research survey
  records the image addresses its findings rest on. Every example microword is
  **synthetic**: built for illustration, labelled as such, and not taken
  from the image. Field names, mnemonics, bit positions and code values
  are the assembler's; they are facts about the format.
- **Numbers** are decimal unless written `0x...`. A bit range is written
  high to low, as in LIT<17:0>. Microword bits are numbered 0 to 127.

## Contents

1. [The big picture](#1-the-big-picture)
2. [The sequencer hardware](#2-the-sequencer-hardware)
3. [The 128-bit microword](#3-the-128-bit-microword)
4. [Sequencing](#4-sequencing)
5. [Two control-store layouts](#5-two-control-store-layouts)
6. [Loading the control store](#6-loading-the-control-store)
7. [Dispatch codes](#7-dispatch-codes)
8. [How the layout was recovered, and how sure we are](#8-how-the-layout-was-recovered-and-how-sure-we-are)
9. [Glossary](#9-glossary)

---

## 1. The big picture

### 1.1 From a program to a broadcast

The CM-2's parallel processors hold data but no program. A conventional
computer, the **front end**, runs the user's program and sends each
parallel operation as a command to the **sequencer** of its part of the
machine. The sequencer is a small microprogrammed computer. It reads
commands from an **input FIFO**, runs microcode to carry them out, and in
every one of its cycles broadcasts one **nanoinstruction** and one memory
address to all the processor chips it controls [TS90 pp. 89-90; IMP
pp. 5-6]. Results return to the front end through an **output FIFO**
[OS88 p. 4].

```text
  front end                     sequencer (one per section)           array
 +-------------+  FIFO words  +------------------------------+    +-------------+
 | program     | -----------> | input FIFO                   |    | processor   |
 | Paris       |  FEBI and    |   -> microcode routine,      |    | chips,      |
 | library     |  Nexus       |      one microword per cycle | -> | SPRINT,     |
 |             | <----------- | output FIFO <- results       |    | FPU         |
 +-------------+              +------------------------------+    +-------------+
                                     every cycle: one nanoinstruction,
                                     one memory address, write enables, ...
```

The front end reaches the sequencer through a bus interface board, the
FEBI, and a switch, the Nexus (manual chapter 3 and section 10.1).

**The processors.** A processor chip holds 16 processors [TS90 p. 91].
Each has its own memory of single bits, addressed by the memory address
the sequencer broadcasts, and a one-bit ALU with three inputs and two
outputs. Two inputs are bits read from memory, called A and B; the third
is a **flag**, one of a few one-bit registers in the processor [TS87
p. 24; CMIS pp. 7-8]. Each output, the sum and the carry, is defined by an
8-bit **truth table** that the nanoinstruction supplies: the three input
bits form an index from 0 to 7, and the table bit at that index is the
output, so any function of three bits takes one step [BETA pp. 4-5]. A
**condition latch**, loaded from a flag, decides for each processor
whether a store takes effect. Where it holds 1, the sum is written to
memory and the carry to a flag; where it holds 0, the store writes the
bit loaded from operand A instead, and no flag changes [BETA pp. 4, 8].
That is how one broadcast instruction acts on only some processors. An
operation on a 32-bit number takes one such step per bit, which is why
the processors are called **bit-serial** (manual chapter 4).

Groups of processor chips also share a floating-point interface chip,
**SPRINT**, and a floating-point unit (FPU) [HA88 pp. 2-3; CMIS p. 7].
The sequencer drives them with fields of their own (section 3.6; manual
chapter 6).

### 1.2 Four levels of instructions

Four kinds of instruction are involved, each carried out by the level
below it [TS90 pp. 89-90, 93; IMP pp. 5-7]:

| Level | Form | Carried out by |
|---|---|---|
| Paris operation | a library call in the user's program | the Paris library on the front end, which writes macroinstructions |
| Macroinstruction | 32-bit FIFO words: a 12-bit dispatch code and a 20-bit argument, then more argument words (section 7) | a microcode routine in the sequencer |
| Microinstruction | one 128-bit word of the sequencer's control store (section 3) | the sequencer hardware, one per cycle |
| Nanoinstruction | a 3-bit opcode and 16 instruction bits plus a parity bit for the processor chips, plus opcode and instruction fields for the floating-point chips (section 3.11) | every processor chip, SPRINT chip and FPU of the section |

The dispatch code's position and width come from the host loader (the
front-end program that loads the microcode and starts the machine), which
issues macroinstructions this way [ARC611 `etc.sun4/coldboot-paris`,
static analysis], and from the symbol file, which gives each callable
routine its code [ARC611 `microcode-cm2/paris-ucode.mis`] (manual
section 12.1). IMPs and CMIS are layers of macroinstructions (manual
chapters 13 and 14).

### 1.3 What microcode is

A microprogrammed machine keeps its control program, the microcode, in a
fast memory called the **control store**. Each word of it is a
**microinstruction**. In every cycle a **sequencer** chooses the address
of the next microinstruction, the control store delivers that word, and
the word is held in a **pipeline register** while it executes. The bits of
the word are divided into **fields**, and each field drives one piece of
hardware directly: the operation of an ALU, the source of a bus, a
condition to test, the next address.

```text
           +-------------------+
   +-----> |   control store   |
   |       +---------+---------+
   |                 | the word at the chosen address
   |       +---------v---------+
   |       | pipeline register |----> fields drive the ALU, the buses,
   |       +---------+---------+      the memory address, the broadcast
   |                 | sequencing fields and a tested condition
   |       +---------v---------+
   +-------|     sequencer     |
  next     +-------------------+
  address
```

The CM-2's microword is wide and **horizontal**: most of its fields are
independent, so one microinstruction can at the same time compute in the
ALU, move a word between registers, test a condition and branch, load the
memory address and broadcast a nanoinstruction to the array. One account
calls the sequencer a set of specialized functional units driven by "a
very wide instruction word" [TGF p. 4].

### 1.4 One bit-serial add, from top to bottom

Take a Paris operation that adds one 32-bit field into another in every
processor. The Paris library writes a macroinstruction to the input FIFO:
a word whose top 12 bits select the add routine, followed by argument
words. The sequencer's dispatch loop reads the code and calls the routine
through a table (section 4). The routine's inner loop then issues, for
each bit, three nanoinstructions [CMIS p. 16; manual section 4.2]:

1. **LOADB** reads the bit of the second operand, latches the processor's
   condition flag and latches the sum truth table;
2. **LOADA** reads the bit of the first operand, reads the carry flag and
   latches the carry truth table;
3. **STORE** writes the sum bit back to the first operand and the carry to
   the carry flag.

Each of the three is one microinstruction. The same microinstructions use
the sequencer's ALU to step the two memory addresses and use its loop
counter to count the bits. Section 3.13 builds this loop from synthetic
microwords and shows how long each bit takes.

---

## 2. The sequencer hardware

The sequencer is built from standard bit-slice parts and custom logic on
one board. The microword documentation describes the "rev 4"
microcontroller and mentions an earlier "alpha" one [rev-4-uwdefs]; the
44 schematic sheets of the rev 4 board survive [SEQSCH] (research survey
§14).

Some conventions for reading this section:

- Names in capitals joined by hyphens, such as SEQ-I or BR-CNTL, are
  fields of the microword. Section 3 defines each of them; here they only
  name what drives a part.
- Names in capitals with spaces, such as BR BUS<17:0> or CC L, are
  **nets**: the named wires of the schematics. A trailing H or L tells
  whether the signal is active high or active low. A **constant net** is
  one tied to a fixed level, through a pull-up to the supply or to
  ground, so it never changes.
- A signal is **registered** when it passes through a clocked register
  (flip-flop), so that it changes only at a clock edge.
- A **PAL** (programmable array logic) is a small programmable logic chip.
  The board uses many; its drawings name each PAL's inputs and outputs but
  not the logic programmed into it.
- UCCSA and UCCSD are the host's control-store address and data
  registers (section 6).

Its parts:

| Part | What it is | Source |
|---|---|---|
| Control store | writable memory of 65,536 microwords of 128 bits, eight 64K x 16 static RAM modules; the host loads all of them at cold boot | [rev-4-uwdefs; ARC611 `etc.sun4/coldboot-paris`, static analysis; SEQSCH sheet 25] |
| Pipeline register | holds the microword being executed | [SEQSCH sheet 27] |
| Microprogram sequencer | an IDT49C410A, a 16-bit version of the AMD 2910, plus a PAL for two more address bits, which the control store ignores | [SEQSCH sheets 21, 23-25; IDT410] |
| Condition multiplexer | selects one of 16 conditions for the sequencer to test | [SEQSCH sheet 21] |
| Branch-address bus | carries a branch address from the microword's literal, the dispatch register or the trap logic | [SEQSCH sheets 21-22] |
| ALU | two IDT49C402A 16-bit slices forming a 32-bit ALU with 64 registers and a Q register | [rev-4-uwdefs; IDT402; SEQSCH sheet 10] |
| D-bus and Y-bus | the ALU's input bus and output bus | [rev-4-uwdefs; SEQSCH sheets 12, 19] |
| MADDR and bound registers | the 20-bit memory address broadcast to the array, and two Am29337 bounds checkers, each with a lower and an upper limit register, that check it | [rev-4-uwdefs; SEQSCH sheets 29-30; AMD88 pp. 3-104 to 3-107] |
| Scratch RAM | 16K words of sequencer data memory with its own address counter | [IMP p. 21; rev-4-uwdefs; SEQSCH sheet 13] |
| Input and output FIFOs | the queues to and from the front end | [rev-4-uwdefs; SEQSCH sheets 1-3] |
| Trap and error logic | forces a branch to a trap vector on errors and requests | [SEQSCH sheet 22] |
| Nanoinstruction logic | builds the instruction broadcast to the array | [rev-4-uwdefs; SEQSCH sheet 31] |

### 2.1 Block diagrams

The control path chooses the next microinstruction:

```text
   host, through the FEBI
   (UCCSA, UCCSD)
          |
          v
 +----------------------+
 | control store        |<--------------------------------------------+
 | 64K x 128-bit words  |                                             |
 +----------+-----------+                                             |
            | the word at the micro-address                           |
            v                                                         |
 +----------------------+                                             |
 | pipeline register    |----> all other fields (data path, array)    |
 +--+-------+-------+---+                                             |
    |       |       |                                                 |
    | SEQ-I | BR-CNTL, INVT-BR                                        |
    |       |       | LIT<17:0>, BR-BUS-SRC-SEL                       |
    |       v       v                                                 |
    |  +---------+ +---------------------------------+                |
    |  |condition| | branch-address bus BR BUS<17:0> |                |
    |  |  mux    | | from the literal, the dispatch  |                |
    |  |16 inputs| | register or a trap vector       |                |
    |  +----+----+ +--------+--------------------+---+                |
    |       | CCEN          | bits 15:0          | bits 17:16         |
    v       v               v                    v                    |
 +-----------------------------------+    +---------------+           |
 | IDT49C410A: micro-PC, 33-word     |    | BANKSW PAL:   |           |
 | stack, register/counter           |    | bits 17:16    |           |
 +-----------------+-----------------+    +-------+-------+           |
                   | UA<15:0>                     | UA<17:16>         |
                   +------------------------------|-------------------+
                     micro-address UA<15:0>       v
                                          host's control-store
                                          address register only
```

The data path computes addresses and moves data:

```text
  D-bus sources (DBUS-SRC-SEL):
  input FIFO, literal, MADDR,
  read data, scratch RAM, shift      +---------------------+
  register, op/FP, diagnostics, ---->| ALU                 |-- ALU output --+--> MADDR
  performance monitor           D-bus| 2 x IDT49C402A      |                |
       |                             | 64 registers, Q     |                |
       |                             +---------------------+                v
       |                                                           +----------------+
       +------------------------ bypass -------------------------->| Y-bus select   |
                                                                   | (YBUS-SRC-SEL) |
                                                                   +-------+--------+
                                                                           | Y-bus
                     +-----------------------------+-----------------------+
                     v                             v
       Y-bus destinations (YBUS-DEST-SEL):   nanoinstruction and FP instruction
       output FIFO, dispatch register,       (XORed with the microword's
       scratch-RAM counter, shift register,  literals when ARG-INSTR or
       chip and I/O select, time-sharing     FPARG-INSTR is set)
       register, performance monitor
```

MADDR is loaded from the ALU output, not from the Y-bus: the Y-bus
multiplexer chooses between the ALU output and the ALU's D input, and the
MADDR registers take the ALU output directly; the ALU's output net,
XMADDR<31:0>, is named on the ALU sheet [SEQSCH sheets 10, 12, 29]. One
microword can therefore load MADDR with an ALU result while the bypass
carries a D-bus value onto the Y-bus. *Observation:* 2,623 of the 19,489
microwords of the primary layout that load MADDR take the Y-bus from the
bypass.

### 2.2 The microprogram sequencer

The sequencer chip is an IDT49C410A [SEQSCH sheet 21], a CMOS part
compatible with the AMD Am2910 microprogram controller but with 16-bit
addresses [IDT410 p. 1]. The Am2910A itself has 12-bit addresses and a
nine-word stack, and the same 16 instructions [AM2910].

**State** [IDT410 pp. 1, 3, 5]:

- a 16-bit **micro-PC** register. Every cycle it is loaded with the
  address just issued plus one, so it holds the address of the word
  after the current one. The increment happens because the chip's
  carry-in is held high [IDT410 p. 3]; on the CM-2 board it is tied to
  a pull-up [SEQSCH sheet 21].
- a **stack** of 33 words of 16 bits. Its pointer addresses the last word
  written, so the top can be read without a pop.
- a 16-bit **register/counter**, loaded from the D input and counted
  down by the loop instructions.

**Next address.** Each cycle the chip issues one of four addresses: the
micro-PC, its D input, the register/counter or the top of the stack
[IDT410 pp. 1, 3]. On the CM-2 the D input is the branch-address bus
BR BUS<15:0> [SEQSCH sheet 21].

**Stack edges.** Instruction 0 empties the stack. The FULL output is
asserted once 33 more pushes than pops have occurred. A push onto a full
stack overwrites the top entry and the pointer does not wrap. A pop from
an empty stack leaves the pointer at empty and may put unknown data on
the address output [IDT410 pp. 3, 5; AM2910 p. 3]. On the CM-2, FULL
drives the STACK FULL signal [SEQSCH sheet 21], and stack full is one of
the conditions the error logic latches [SEQSCH sheet 22].

**Counter rule.** A loop whose counter was loaded with N runs N + 1 times
[IDT410 p. 3]. The chip also has an input, RLD, that loads the register
from D whatever the instruction [IDT410 pp. 2, 3]. The CM-2 ties RLD
(pin 17) to a pull-up, which holds it inactive, so only instructions load
the register [SEQSCH sheet 21; IDT410 p. 2; research survey §16].

**Condition test.** The 2910 family tests a condition input CC qualified by
an enable CCEN: a test **fails** only when CCEN is low and CC is high, and
**passes** otherwise [IDT410 pp. 2, 8]. On the CM-2 the selected condition
(section 2.3) drives the CCEN pin (pin 15), and the CC pin (pin 16) is tied
to a pull-up, so it is high; a test therefore passes exactly when the
condition multiplexer holds CCEN high [SEQSCH sheet 21; IDT410 p. 2;
research survey §16]. At the microword level the result is the documented
rule: the test passes when the selected condition, inverted if INVT-BR is
set, is true; code 0 is constant false, so it never passes uninverted and
always passes inverted [rev-4-uwdefs, BR CNTL].

**Instructions.** The 4-bit field SEQ-I selects one of 16 instructions
[rev-4-uwdefs; IDT410 p. 6]. "Continue" means: issue the micro-PC, that
is, go to the next word. "Push" pushes the micro-PC, the address of the
next word. D is the branch-address bus, R the register/counter.

| Code | Mnemonic | Test passes | Test fails |
|---:|---|---|---|
| 0 | JZ | go to address 0 and empty the stack (no test) | |
| 1 | CJS | push; go to D (subroutine call) | continue |
| 2 | JMAP | go to D (no test) | |
| 3 | CJP | go to D | continue |
| 4 | PUSH | push; load R from D; continue | push; continue |
| 5 | JSRP | push; go to D | push; go to R |
| 6 | CJV | go to D | continue |
| 7 | JRP | go to D | go to R |
| 8 | RFCT | no test. R not 0: go to the top of the stack and decrement R. R = 0: pop and continue | |
| 9 | RPCT | no test. R not 0: go to D and decrement R. R = 0: continue | |
| 10 | CRTN | go to the top of the stack and pop (return) | continue |
| 11 | CJPP | go to D and pop | continue |
| 12 | LDCT | load R from D; continue (no test) | |
| 13 | LOOP | pop; continue | go to the top of the stack |
| 14 | CONT | continue (no test) | |
| 15 | TWB | R = 0: pop, continue. R not 0: pop, continue, decrement R | R = 0: pop, go to D. R not 0: go to the top of the stack, decrement R |

The chip also has three enable outputs, PL, MAP and VECT, meant to select
which external source drives D: a pipeline register, a mapping PROM or an
interrupt vector. Exactly one is asserted for each instruction, whatever
the condition; JMAP asserts MAP, CJV asserts VECT and the others assert
PL [IDT410 pp. 2, 5-6]. On the CM-2 all three are drawn unconnected
[SEQSCH sheet 21]. The source of D is chosen instead by the microword
(BR-BUS-SRC-SEL, section 3.7) and by the trap logic (section 4.7).
*Inference:* JMAP therefore acts as an unconditional jump to the
branch-address bus, and CJV as a conditional jump identical to CJP; the
assembler documents JMAP as its unconditional jump [rev-4-uwdefs, SEQ I].

Every state change happens on the rising clock edge [IDT410 p. 2]. The
chip's address output can be floated by an output enable, so that a
writable control store can be loaded [IDT410 p. 3]; on the CM-2 that
enable comes from the RUN signal [SEQSCH sheet 21]. *Inference:* when the
host stops the sequencer, the host's control-store address takes over the
address lines (section 6). The commercial 49C410A runs at a 35 ns
minimum clock period [IDT410 p. 11].

*Observation:* the primary layout uses the instructions in these numbers
of words: CONT 39,838, CJP 6,467, CJS 3,419, JMAP 2,766, CRTN 2,609,
RFCT 1,936, PUSH 1,927, RPCT 1,044, LDCT 783, LOOP 13, JSRP 4, TWB 4,
JRP 1 and JZ 1; CJPP and CJV never occur. The alternate layout uses CJPP
in 3 words, and neither layout uses CJV. The one JZ is at address 3,
which holds the microcode version as a literal and is never executed
(section 4.4).

### 2.3 Branch conditions

BR-CNTL (4 bits) selects the condition and INVT-BR inverts it
[rev-4-uwdefs]. The selector drives a 74AS851 one-of-16 multiplexer whose
inputs, in code order, are the nets listed below [SEQSCH sheet 21]. The
order matches the documented codes one for one (research survey §14).
The multiplexer has two 3-state outputs, Y, the selected input, and W,
its complement, each with its own enable, GY active low and GW active
high [AS851 pp. 1-2]. On the board Y and W are tied together onto the
condition net, and the pipeline bit from INVT-BR drives both enables, so
exactly one output drives it: Y when INVT-BR is clear, W when it is set
[SEQSCH sheet 21]. The inversion is this choice of output; there is no
separate inverter. The multiplexer's select latch is transparent, and its
master output control, G, is tied active, so GY and GW alone choose
which output drives [AS851 p. 1; SEQSCH sheet 21].

| Code | Mnemonic | Net on the schematic | Meaning |
|---:|---|---|---|
| 0 | NOP | a ground net | constant false |
| 1 | SAVED-GLOBAL | SAVED GLOBAL | the latched global-result bit (saved by ENC-FLD-A code 3) |
| 2 | SR31 | SR<31> | shift register bit 31 |
| 3 | SR0 | SR<0> | shift register bit 0 |
| 4 | IO-READY | IO READY | I/O ready |
| 5 | IFOR | IFOR | input FIFO holds a word |
| 6 | NOT-OFIR | OFIR | the Nexus's output-FIFO half-full signal (below) |
| 7 | OF-EMPTY | OF EMPTY | the Nexus's output-FIFO empty signal (below) |
| 8 | ADDR-ZERO | YADDR ZERO | ALU result zero (latched, below) |
| 9 | ADDR-CO | YADDR CO | ALU carry out (latched) |
| 10 | ADDR-NEG | YADDR NEG | ALU result bit 31 (latched) |
| 11 | IFOR-AND-NOT-IO-READY | -IFOR NIOR | input FIFO holds a word and I/O is not ready |
| 12 | RAM31 | YRAM31 | ALU shifter end bit 31 (latched) |
| 13 | RAM0 | YRAM0 | ALU shifter end bit 0 (latched) |
| 14 | TS-HOST-TO-MICRO | TIME SHARE | time-sharing request from the host: UCSR0 bit 29 or 30, as the time-sharing register selects (section 2.10) |
| 15 | (reserved) | a pull-up net | constant true by the drawing; documented as reserved |

[Mnemonics from rev-4-uwdefs; nets from SEQSCH sheet 21.]

**Condition 4** is also a line returned to the board. U124, the register
clocked by the constant clock (section 3.8), turns the backplane input
NEXUS IO READY into the net IO READY, the multiplexer's input 4, and
registers the inputs IO READY A and IO READY B, whose AND leaves for the
Nexus as UC IO READY [SEQSCH sheets 2, 21, 40, 42]. Condition 4 thus
tests the Nexus's I/O ready, not the sequencer's own I/O inputs (manual
section 11.1) [research survey §67, finding 8]. The net of condition 11,
-IFOR NIOR, has not been traced to its sources.

**Conditions 6 and 7** are lines returned to the board, not the
output-FIFO chips' own flags. The four output chips' half-full and empty
flags, OFHF B<3:0> and OFEF B<3:0> [SEQSCH sheet 3], go only to a flag
PAL, U186, whose equations are not drawn; a design review of December
1986 records that each FIFO's flags ("4 each") are combined because the
parts are asynchronous [DEF5 p. 30]. The PAL's outputs LOCAL OFIR and
LOCAL OFOR are registered and leave on the backplane connector as UC
OFIR and GBUS OFOR. Two backplane inputs, NEXUS OFIR and NEXUS OF EMPTY,
are inverted into NEX OFHF and NEX OF EMPTY, and the same register turns
these into OFIR and OF EMPTY, the multiplexer's inputs 6 and 7 [SEQSCH
sheets 2, 21, 38, 42]. All four NEX nets of sheet 38, these two and
NEX IF EMPTY and NEX IFHF, are made the same way, by inverting a
backplane input named for the Nexus. The host reads the registered OFIR and OF EMPTY as UCSR0 bits 24 and 23
[SEQSCH sheet 4], which the March 1987 microcontroller definition calls
the composite output-FIFO half-full and empty signals of all the
sequencers [DEF5 p. 16]. A 7201A drives its half-full output once it
holds more than 256 of its 512 words [IDT7201 pp. 4, 8].

The drawing fixes the conditions' sense. Input 6 is OFIR, U124's register
of NEX OFHF, and input 7 is OF EMPTY, its register of NEX OF EMPTY
[SEQSCH sheets 2, 21, 38]. Not inverted, condition 6 is true when the
Nexus reports the output FIFO half full, and condition 7 when it reports
it empty.

TMC's 1991 branch tests give the threshold in the diagnostics' set-up
[ARC61 tape 2, cm-optional `diagnostics/microcontroller/f6100/uc-fifo.sbin4`,
static analysis; `diagnostics/ucode/beta/f6101/diagnostic-ucode.lisp`]:

- One test pushes all ones when the branch named OFIR is taken and zeros
  otherwise, 513 times with no host read. It expects 257 words of ones,
  then 256 of zeros.
- The other pushes ones when OF-EMPTY is taken, and expects ones only for
  the first push.

So condition 6 is true from 257 words in the output FIFO, the count at
which a 7201A raises its half-full flag, and condition 7 only with no word
(research survey §31, finding 5).

The assembler gives a name and its NOT- form the same code, one of them
with INVT-BR set. The 6.1.04 image shows the rule on three names.
WAIT-FOR-OFIFO-TIMING's source tests `not-of-full`, `not-addr-zero` and
`t`, and its words test codes 6, 8 and 0 with INVT-BR set; its wait loop
branches to itself on code 6 not inverted [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`; ARC611
`microcode-cm2/paris-ucode.cs`]. *Inference:* by the same rule the name
OFIR is code 6 inverted, which makes the test above a measurement of
condition 6.

The code's names NOT-OFIR, OF-FULL, OF-HF and OF-HALF-FULL, and the
microcode's one-word wait loops, have the same half-full sense; the loops
branch to themselves on the condition and then write the output FIFO
[rev-4-uwdefs; ARC61 tape 2, cm-optional
`paris/hardware/io/f6102/cmioc-ucode-very-new.lisp`,
`paris/hardware/random/f6102/beta-query-uc.lisp`,
`diagnostics/ucode/beta/f6101/basic-ucode.lisp`]. The documentation's
table labels code 6 OFIR [rev-4-uwdefs; DEF5 p. 3]: the name of the net at
input 6, not a ready sense. A design review of November 1986 agreed to use
the output FIFO's half-full flag where OFIR, which it glosses as not full,
had been [DEF5 p. 27]. *Inference:* that decision changed what the OFIR
signals mean without renaming them. On the rev 4 drawing, too, the status
bit the software reads as output half full, UCSR0 bit 20, is the PAL
output LOCAL OFIR [SEQSCH sheet 4; manual section 10.2]. By the 1991
software the condition had the half-full sense.

*Inference:* the Nexus combines the sequencers' lines, as the 1987
definition's word "composite" says; the 1987 hardware wish list likewise
asks for each board's FIFO ready bits in place of "just the composite
ready bit" received from the Nexus [DEF5 p. 21]. *Unknown:* the PAL's and
the Nexus's logic, and so:

- how the Nexus combines the lines;
- the threshold the conditions see outside the tested set-up;
- which sequencers' FIFOs they cover when several are ganged (research
  survey §24).

**Latched ALU status.** The ALU's zero, carry, negative and shifter-end
outputs reach the multiplexer through a register clocked by the microcode
clock, as the YADDR and YRAM nets [SEQSCH sheet 21]. The register (an F374)
has no enable and loads on every microcode clock, so conditions 8 to 10, 12
and 13 test the ALU status of the microinstruction immediately before, never
an older one, and not the ALU result of the word doing the test. The status
comes from the ALU's F output, not from Y: the two slices' open-drain zero
outputs are wired together, the sign is the upper slice's bit 15 and the
carry its carry out [SEQSCH sheet 10]. The microcode relies on the one-word
delay: the routine that enables traps runs the ALU in one word and branches
on ADDR-ZERO in the next [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`]. So does
PROCESSOR-TO-MASK-AND-CHIP: one word computes the low four bits of a
processor number, and the next loads that value minus 1 into the dispatch
register while it skips a loop on ADDR-ZERO, a test that is right only if
it sees the four bits, not the decremented value [ARC61 tape 2,
cm-optional `cmis/uc/f6101/mi-read-write.lisp`; research survey §30,
finding 1].

*Observation:* in the conditional instructions of the primary layout the
most common selections are code 0 inverted (an unconditional transfer,
9,938 words) and code 8 (2,204 words). Codes 11, 12 and 15 never occur
in a conditional instruction.

### 2.4 The two high micro-address bits

The **micro-address**, UA<17:0>, is 18 bits wide in the view of the
SunOS device driver, which reads the current micro-address as the low 18
bits of the control-store address register [ARC611 `sys/cm.c`]. The
IDT49C410A supplies bits 15:0. Bits 17:16 come from BANKSW, a registered
PAL clocked by the microcode clock, whose inputs are SEQ I<3:0> (taken
after the trap logic, so a substituted instruction counts), BR BUS<17:16>
and RUN, and whose outputs are a registered and a combinational copy of
UA<17:16> [SEQSCH sheet 21]. The PAL's equations are not on the
drawings.

**Bits 17:16 do not address the control store.** The address buffers
carry UA<15:0> only, the store is eight IDT7M624 static RAM modules of
64K x 16 bits, 65,536 words of 128 bits, and its chip select does not use
UA<17:16> [SEQSCH sheets 7, 23-25]. The two bits reach only the host's
control-store address register, where the driver sees them [SEQSCH sheet
7]. The sample machine configuration gives the control-store size as
65,536 [ARC61 tape 1, cm-required
`configuration/sample-configuration.lisp`], and the loader fills
addresses 0-65,535 (section 6). The block diagram labels BANKSW "Page
Reg." and draws 18 address bits into a 64K x 128 store [SEQSCH sheet 43].
*Inference:* BANKSW is a bank or page register for a deeper control store
that this board does not fit; its state is visible to the host but has no
effect on which word is fetched. A trap drives the two bits to ones, and
a literal branch loads them from the literal (section 4.7).

The dispatch register drives its side of BR BUS<17:16> from a ground net,
so it always supplies 0 there [SEQSCH sheet 21]. No branch target in the
image exceeds 16 bits [research survey §13].

### 2.5 The pipeline register and the cycle

The pipeline register latches all 128 microword bits. Its inputs are the
nets RWCS<0> to RWCS<127>, one per microword bit, and its outputs carry
the field names [SEQSCH sheet 27]. This is the arrangement the 2910
family assumes: the chip has no pipeline register of its own, and its
examples place one at the control-store output [IDT410 p. 5].

In each cycle the pipeline register holds the word being executed. That
word's sequencing fields and the tested condition decide the next
address; the control store reads the word there, and the pipeline
register captures it at the clock edge that ends the cycle. *Inference:*
a branch decided by a word takes effect at the very next word, with no
delay slot, as in the data sheet's examples [IDT410 p. 5].

A parity checker watches the pipeline register and reports bad microword
parity to the trap logic [SEQSCH sheets 22, 28]. The microword has odd
parity (section 3.12).

The nanoinstruction bits and the memory address leave the board through
registered PALs: the instruction PALs are clocked by UC CLKK and can be held
[SEQSCH sheet 31], and the MADDR PALs by STATE CLKD [SEQSCH sheet 29]. Both
come from the clock FPLS, whose program, and so the relative timing of the
two edges, is not on the drawings [SEQSCH sheet 20]. The MADDR PALs load the
ALU output under a load signal that a registered PAL decodes from the word's
LD-MADDR field [SEQSCH sheets 29, 30]. A word's nanoinstruction runs on the
array in the cycle after the word's own, alongside the next word's sequencer
work: the instruction leaves through the registered PALs, and the clock
logic acts on a word's CLK-CNTL code one cycle late (below, and section
3.8) [SEQSCH sheets 20, 27, 31]. A patch written for the CM-200 describes
the same pipeline [ARC611 cm-required
`patch/paris/f6104/ucode-timing-patch.lisp`]; ARC611's CM-2 image carries
its changes too (research survey §18.3). *Inference (strong):* the
address the word loads into MADDR reaches the array in that same cycle,
together with the nanoinstruction. The microcode relies on this pairing:
*Observation:* the front-end routines that make a single memory access from
an address taken from the FIFO (`EXECUTE-READ`, `EXECUTE-LOADI`) load MADDR
in the same microword that issues the access, and 10,164 microwords of the
primary layout load MADDR while issuing a LOADA, LOADB or STORE.

The chip-select register raises the same question. In the image, 25 words
load it while issuing a READ and 19 while issuing a STORE (research survey
§21, finding 6), and the slice-reading routine `EXECUTE-READ-32` loads the
next chip's number in the word of its second READ and returns the two
chips' words as one slice [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`]. *Inference,* from
that use: a word's chip-select load also reaches the array with its own
nanoinstruction. *Unknown:* whether a word's own change to the odd
flip-flop or to the page mode (section 3.9) applies to its own
nanoinstruction. The image does not depend on either: none of the 302
words that change the odd flip-flop or the 9 that set a page mode issues
an operation (research survey §21, findings 5, 11). Manual section 22,
question 23, collects these readings.

The length of a cycle is set by CLK-CNTL, in ticks of a high-speed clock
(section 3.8). The board registers the field a second time before the
clock logic, so a word's code sets the length of the next cycle, the one
in which its nanoinstruction runs on the array [SEQSCH sheets 20, 27].
The Nexus supplies the high-speed clock and the low-speed clock, which is
the CM clock, and 4 high-speed ticks make one CM clock period (manual
section 9.1).

### 2.6 The ALU

The ALU is two IDT49C402A slices [rev-4-uwdefs; SEQSCH sheet 10]. Each
slice is the functional equivalent of four AMD 2901 four-bit slices and
a carry lookahead unit [IDT402 p. 1], so the pair is a 32-bit 2901-style
ALU.

- **Registers.** A 64-word register file, read through two ports A and B
  addressed by the 6-bit fields DP-A and DP-B; results are written to the
  B address [IDT402 pp. 5-6; rev-4-uwdefs]. The IMP manual calls the
  registers %R0 to %R63 [IMP p. 11].
- **Q register.** A 32-bit working register that can be an operand, a
  destination, or shifted together with a result [IDT402 p. 8].
- **Instruction.** Ten bits: a source pair (3 bits), a function (3 bits)
  and a destination (4 bits). With the tenth bit high the destination
  codes (8-15) are the 2901's own; with it low they are eight added ones
  (codes 0-7). Codes 0 and 1 load the register file from the D input and
  Q from F; 2 and 3 load Q from D and the register file from F; 5 loads
  only the register file from D, and 7 only Q. Codes 1 and 3 put the A
  port on the ALU output. Codes 4 and 6 shift Q down or up and write
  nothing else [IDT402 pp. 1, 8]. The microword's DP fields hold exactly
  these bits (section 3.4).
- **Status.** Zero, carry out, sign (bit 31) and the bits shifted out at
  either end of the register file (RAM0, RAM31) feed the branch
  conditions through a register (section 2.3).
- **Shift ends.** The bits shifted in at the ends of the register file and
  of Q come from a PAL (SFTALU). Its one dedicated input is the
  shift-direction bit of the destination code. It drives the register
  file's end bits from output-only pins, and Q's end bits from I/O pins
  whose levels also feed back into its logic [SEQSCH sheet 10]. So the
  register file cannot rotate, and no shift preserves the sign, since the
  PAL sees neither register-file end bit nor the sign. *Inference:* a down
  shift fills with 0, since the microcode halves values with it.
  *Unknown:* the fill of an up shift, whether Q rotates, and whether Q's
  end bit enters the register file's shift end; the feedback allows both,
  and the PAL's equations are not on the drawing. The March 1987
  microcontroller definition settles rotation for its own design: a
  design review of November 1986 planned an end-around rotate of the
  register file, but from late February 1987 both the register-file and
  the Q shifts are plain shifts, not rotates [DEF5 pp. 20, 27]. It gives
  no fill value, and whether the 1991 boards kept plain shifts is not
  stated.

The commercial 49C402A has a 31 ns minimum clock period [IDT402 p. 14].

### 2.7 The buses

- **D-bus.** The ALU's external input. DBUS-SRC-SEL picks one of 16
  sources (section 3.5) [rev-4-uwdefs]. Some sources come in two forms,
  the second with the 16-bit halves exchanged; the schematics have a
  sheet of word swappers between the D-bus and the ALU input
  [SEQSCH sheet 11].
- **Y-bus.** YBUS-SRC-SEL chooses the ALU output or the bypass, which is
  the ALU's D input [SEQSCH sheet 12]. YBUS-DEST-SEL picks at most one
  register to load from it (section 3.5). The Y-bus also feeds the
  nanoinstruction XOR (section 3.11). The documentation notes that the
  instruction register is not a Y-bus destination: a word that only
  wants to pass a value to the nanoinstruction names no destination
  [rev-4-uwdefs, YBUS DEST SEL].
- **Branch-address bus.** BR BUS<17:0> feeds the sequencer's D input and
  the bank PAL. It is driven from the literal LIT<17:0>, from the
  dispatch register, or, during a trap, with a trap vector in its low
  bits [SEQSCH sheets 21-22]. The dispatch register is a pair of
  AM29823A bus registers that load Y-bus bits 15:0 (YBUS-DEST-SEL
  code 5) and drive the bus when the word selects them; their side of
  BR BUS<17:16> is tied to ground, so they supply 0 there [SEQSCH
  sheet 21].

### 2.8 Memory address and bounds

**MADDR** is the 20-bit bit address broadcast to the array with each
nanoinstruction [CMIS p. 7; rev-4-uwdefs]. LD-MADDR code 3 loads it from
the ALU output (section 2.1) [rev-4-uwdefs; SEQSCH sheets 10, 12, 29].
The documentation says to load MADDR only in a word that also issues a
CM operation, or when MADDR addresses an I/O register [rev-4-uwdefs, LD
MADDR].

**Page faults.** Beside the MADDR registers, two combinational new-page
PALs compare bits 19:8 of the address being loaded with the address
MADDR holds, each also taking the 2-bit memory-size code (PM COMP), and
drive one output per address bit (PMDEQ<19:8>). A third, registered PAL
combines the twelve with the page mode into a new-page signal; it does
not take the code [SEQSCH sheet 29].
That signal is an input of the clock state machine that times each
sequencer cycle [SEQSCH sheet 20], and the block diagram calls the
comparison "DRAM Page Compare" and feeds it the memory size [SEQSCH
sheet 43]. ENC-FLD-A sets the page mode: normal, always fault or never
fault (section 3.9). A page fault lengthens a memory cycle to 8 ticks
[IMP p. 19]. The memory-size code rearranges the address on its way into
MADDR (manual section 5.3); *inference:* the new-page PALs compare each
address bit the code places on a row line with the line that holds it,
so a page is 256, 512 or 1,024 consecutive addresses (manual section
5.4).

**Bounds.** Four 16-bit bound registers hold the lower and upper limits of
two windows of memory, one for virtual-processor or user data and one for
scratch memory [rev-4-uwdefs]. A memory address is legal if it lies in
either window; the scratch window lies above the user window, so an
address is an error if it is below the user window, between the two
windows, or above the scratch window [rev-4-uwdefs, LD MADDR]. On the
board the registers are the limit registers of two Am29337 16-bit bounds
checkers, one per window [SEQSCH sheet 30]. Both take XMADDR<19:4>, the
ALU output that MADDR loads, on their data inputs. Their limit registers
load from those inputs on the state clock, under enables that a PAL,
U292, decodes from LD-MADDR, and their comparators test the data input
as it is [SEQSCH sheet 30; AMD88 pp. 3-104 to 3-107]. Whether each
limit is inclusive or exclusive is set by a checker's two carry inputs
[AMD88 p. 3-109], and the two checkers share those inputs, with the
signed-compare input, which are outputs of U292 [SEQSCH sheet 30], whose
equations are not drawn. The documentation states the rule for an
address loaded into MADDR: every bound is inclusive, so a bound admits
all 16 addresses of its block [rev-4-uwdefs, LD MADDR], where the March
1987 design made the upper bound exclusive [DEF5 p. 7] (manual section
5.6). The bound registers therefore load from the ALU output, and the
check applies to the address being loaded into MADDR in that microword.
The user window's lower comparison gives the low error and the scratch
window's upper comparison the high error. An OR gate combines the other
two comparisons, each true while the address is on the window's side of
the bound, into the complement of the middle error, so the middle error
is set when the address is above the user window and below the scratch
window. Each error thus comes from its own comparisons; with the windows
in order they give the documented rule, and with the windows out of
order, as while a program reloads them, an address inside one window
can still set one (an inference from the drawing). The error register
latches the three only when the microword's BOUND-CHK, active low on
the board, asks for the check [SEQSCH sheets 22, 30] (section 3.10).
Words that ask for the check without loading MADDR are manual section
22, question 21. The opcode PAL also receives the three errors, without BOUND-CHK
[SEQSCH sheet 32]; *unknown:* whether a bound error changes the opcode
sent to the array.

### 2.9 Scratch RAM

The scratch RAM holds 16K words [IMP p. 21], or 64K on a "REV 5"
sequencer (manual section 16.4), and is addressed by its own counter
[TGF p. 4; rev-4-uwdefs]:

- the counter is loaded from the Y-bus (YBUS-DEST-SEL code 6), read on
  the D-bus (DBUS-SRC-SEL code 7), and incremented or decremented without
  the ALU by ENC-FLD-A codes 9 and 10;
- the data are read on the D-bus (codes 8 and 9, plain or halves
  exchanged), and SRAM-W writes the addressed word;
- the scratch RAM has parity, generated and checked with the Y-bus
  [SEQSCH sheet 14], and ENC-FLD-B code 7 forces a parity error for
  testing.

Reloading the counter costs an ALU cycle [TGF p. 4]. *Inference:* the
data written by SRAM-W come from the Y-bus, the only bus the
documentation names as a write path for the sequencer's registers.

TMC's 1991 scratch-memory diagnostics expect the following [ARC61 tape
2, cm-optional
`diagnostics/microcontroller/f6100/uc-scratch-memory.sbin4`, static
analysis; research survey §33, findings 5-7]:

- The counter is 14 bits wide on a 16K board and 16 on a 64K board. The
  bits above its width read 0, and the host tells the boards apart by
  loading all ones and reading bits 15:14 back.
- INC and DEC change the counter by exactly one. The tests skip the
  steps past either end, so the value after a wrap is *unknown*.
- A DEC from 0 latches status register 1 bit 13 (underflow) and an INC
  from all ones latches bit 12 (overflow), each alone. They latch even
  with the sequencer error masked, and the host sees each at a
  breakpoint on the next word.
- A word that writes the scratch RAM and increments the counter writes
  at the counter's value before the step. The range test's fill loop
  depends on it: it writes and increments in one repeated word, and only
  that reading covers the range it then checks. *Inference:* a decrement
  or a counter load in a writing word behaves the same way. No test
  exercises it.
- A read with ENC-FLD-B code 7 latches status bit 15 (scratch parity).
  A plain read of the same word after the errors are cleared latches
  nothing, so forcing the error on a read leaves the stored word good.
- D-bus code 9 returns the word and code 8 returns it with its halves
  exchanged.

### 2.10 The FIFOs and the time-sharing handshake

**Input FIFO.** Four 7201A FIFO chips of 512 x 9 bits side by side form
it: 512 words of 32 data bits plus one parity bit, carried by the ninth
bit of one chip; the other three ninth bits are tied to a constant
[SEQSCH sheet 1]. The host writes it through the FEBI's FIFO register
(manual section 10.2). Microcode reads the word at the head on the D-bus
in one of three forms: as is, with its halves exchanged, or as bits 31:20
alone, placed in bits 11:0 (DBUS-SRC-SEL codes 1, 0 and 2)
[rev-4-uwdefs]. ENC-FLD-A code 1 pops the input FIFO [rev-4-uwdefs].
Reading the head word on the D-bus does not remove it; only the pop does.
The FIFO chips' read strobe comes only from a PAL, U140, whose inputs
are the chips' empty flags, NEX IF EMPTY (the inverted backplane input
NEXUS IF EMPTY, sheet 38), ENC FLDA<3:0>, the input parity error, Nexus
I/O ready and reset; it has no input from the D-bus source selection.
The same PAL drives IFOR, condition 5, the status net LOCAL IF EMPTY and
the backplane line GBUS IF EMPTY. The D-bus reads the head word from
registers clocked by that same strobe [SEQSCH sheets 1, 38, 42].
The head word is a prefetched holding register. TMC's 1991 FIFO test
writes one word to a sequencer whose microcode pops nothing and expects
the chips to read empty, so the word has left them. It then expects the
chips to read full only after 513 words [ARC61 tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-fifo.sbin4`, static analysis;
research survey §31, finding 2]. The register is four F374s clocked by
the read strobe, with no clear pin [SEQSCH sheet 1]. *Inference:* it is
refilled when it is empty and the FIFO is not, and after each pop, and
condition 5 says it is full. The block diagram draws FIFO, register,
D-bus in that order [SEQSCH sheet 43]. The chips allow nothing else: a
7201A drives its outputs only while its read strobe is active, and every
read advances its read pointer, so a word read again without being
removed must come from a register [IDT7201 pp. 4, 10]. The dispatch cycle
depends on the read not popping: it reads the head word repeatedly while
it waits and pops it in a later word (section 4.4). The host library
treats an empty input FIFO as 510 free words, two fewer than the chips
hold; whether the empty flag it reads counts the holding register is
*unknown* (manual section 12.1).

A 7201A ignores a write while it is full and a read while it is empty,
and a reset leaves it empty, with its full and half-full flags inactive
[IDT7201 pp. 4, 10]. Nothing on the board refuses or records a write the
chips ignore (manual sections 10.2 and 12.1):

- the board acknowledges a host write whatever the FIFO holds: the GBUS
  decode PAL U219 makes the acknowledge from the register select, the
  GBUS clock and a delay tap alone [SEQSCH sheets 7, 8];
- the chips' full and half-full flags enter only the flag PAL U186,
  which is combinational with flags as its only inputs; its outputs
  include LOCAL IF FULL and LOCAL IFHF, which the host reads as UCSR0
  bits 16 and 17, and the backplane line GBUS IFIR [SEQSCH sheets 2, 4];
- the chips' empty flags enter only U140, which has no write-strobe input
  [SEQSCH sheet 1];
- no full line leaves the board [SEQSCH sheet 42].

*Inference:* a host write to a full input FIFO completes without error,
and its word is lost (research survey §31, finding 3).

TMC's 1991 FIFO test reads UCSR0 bits 16, 17 and 18 as the chips' full,
half-full and empty states: half full from 257 words in the chips, full at
512, and empty while the holding register holds the only word [ARC61
tape 2, cm-optional `diagnostics/microcontroller/f6100/uc-fifo.sbin4`].
Bit 18 is U140's LOCAL IF EMPTY, whose equations are not drawn, so that
reading rests on the test. UCSR0 bit 1 resets both FIFOs through the
board's reset nets [SEQSCH sheets 1, 3, 4] (manual section 10.2).
*Inference:* the reset leaves U140 marking the holding register empty, and
the register keeps its last word.

**Output FIFO.** Microcode writes it from the Y-bus as a low half, a high
half or a whole word (YBUS-DEST-SEL codes 1-3). A whole-word write pushes
a word; a half write pushes once the other half has been written
[rev-4-uwdefs]. On the board the Y-bus reaches the four 7201A chips
through four registers, two for each 16-bit half, loaded by separate
strobes for the upper and the lower half. The chips' write strobe comes
from a registered PAL, U216, whose inputs are the two half-load strobes,
the chips' full flags and reset, and which also makes the output-FIFO
full flag the host reads as UCSR0 bit 19 and a signal named LOW WORD
STATUS [SEQSCH sheets 3, 4]. *Inference:* the registers keep a half
written alone until the other half arrives, as the push rule requires.
The two registers of the upper half also latch a 2-bit value, QTR, from
the QTR PAL, which the chips keep in the ninth bits of two of the four
and return with the word; the ninth bit of a third chip holds the word's
parity, and the fourth is tied off. The QTR PAL takes the oldest word's
QTR back and drives two lines named MEM QTR to the backplane beside the
lines that go to the Nexus (manual sections 3.3, 5.8) [SEQSCH sheets 3,
34, 42; research survey §52, findings 18 and 19].

TMC's 1991 diagnostics expect a word pushed while the chips hold 512 to be
kept and read after the 512 before it: four tests push 513 words and
check the last [ARC61 tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-fifo.sbin4`, static analysis;
research survey §31, finding 4].

*Inference:* U216 withholds the chips' write while they are full and
issues it when the host's read frees a word, the registers holding the
word meanwhile. A second push while one is held reloads the registers,
whose load enables U216 does not gate, and replaces the held word. No test
makes that second push, and no test controls whether the 513th push lands
before the host's first read.

Conditions 6 and 7 are the half-full and empty lines that the Nexus
returns, not the chips' own flags (section 2.3). The host reads the output
FIFO through the same FEBI register it writes the input FIFO with (manual
section 10.2).

**Time sharing.** The time-sharing register is a 3-bit register that the
microcode loads with YBUS-DEST-SEL code 9 to signal the host by a
software protocol; the host sees it in microcontroller status register
0, UCSR0 [rev-4-uwdefs]. The documentation says it loads from the Y-bus;
on the board it loads from D-bus bits 2:0 [SEQSCH sheet 4]. Of the 23
words of the 6.1.04 image that load it, 17 put the same bits on both
buses, a literal that the ALU passes from the D-bus to the Y-bus. The
other six do not: in the word that each dispatch cycle's wait falls
through to, and in the same place in the timer loop, the D-bus carries
the input FIFO's head word while the ALU puts 0 on the Y-bus (section
4.4). The source writes those six as zero onto the Y-bus and names no
D-bus source, and the comments on two of them call the load clearing
the "in-dispatch" bit [research survey §27, finding 5; ARC61 tape 2,
cm-optional `paris/hardware/common/f6101/common-ucode-uc.lisp`]. Loaded
from the D-bus, the register would take the low three bits of the
macroinstruction's argument instead of 0. *Inference:* the boards that
ran the 1991 microcode load the register from the Y-bus. The March
1987 microcontroller definition has no time-sharing register: its
Y-bus destination 9 is a two-bit configuration register, and UCSR0 bits
28:27 and 30:29 hold Nexus dimension enables and the sequencer's ID
[DEF5 pp. 6, 16]. *Inference:* the register was added after March 1987
and before the board was drawn. The
driver names a 2-bit microcontroller-to-host state in UCSR0 bits 28:27,
with 1 idle, 2 suspending and 3 looping, and a 2-bit
host-to-microcontroller request in bits 30:29, with bit 29 suspend and
bit 30 FIFO loop [ARC611 `sys/cm.c`]. The register's bits 1:0 are the
state the host reads, and its bit 2 selects which request bit condition
14 tests: bit 29 when 0, bit 30 when 1 [SEQSCH sheet 4; ARC61 tape 2,
cm-optional `paris/hardware/common/f6101/common-ucode-uc.lisp`, the
comments where the dispatch cycles and the FIFO-drain handler load it].
The microcode uses four values:

| Value | State the host reads | Condition 14 tests | Where |
|---:|---|---|---|
| 0 | 0 | bit 29 (suspend) | a dispatch cycle that has a word |
| 1 | 1, idle | bit 29 | a dispatch cycle waiting for a word |
| 6 | 2, suspending | bit 30 (FIFO loop) | the context-switch handler, first part |
| 7 | 3, looping | bit 30 | the context-switch handler, second part |

The context-switch handler runs when the host sets the suspend request.
It loads 6 and waits while the host empties the output FIFO. After the
host's FIFO-loop request it copies the input FIFO's remaining words to
the output FIFO, still in state 6. It then loads 7 and waits for the host
to clear the request; finally it checks that both FIFOs are empty, loads
1 and returns to the dispatch cycle [`common-ucode-uc.lisp`].

*Observation:* the diagnostic dispatch cycle, the one the image selects
by default (section 4.4), writes 1 while it waits for a macroinstruction
and 0 once one arrives. *Unknown:* what the Nexus does with the
time-sharing lines that cross to it [SEQSCH sheet 42].

### 2.11 Other sequencer state

All from [rev-4-uwdefs] unless noted:

- **Shift register (SR).** 32 bits, loaded from the Y-bus and read on the
  D-bus; ENC-FLD-B code 1 shifts it. Its end bits are conditions 2 and 3,
  and bit 0 can drive the global output (ENC-FLD-B code 4). On the board
  it is five registered PALs that shift toward bit 0, and the global bit
  returned by the Nexus enters at bit 31 [SEQSCH sheet 16]. TMC's 1991
  test expects one shift to move bits 31:1 into bits 30:0. It does not
  check what enters at bit 31. The one test that would check it never
  runs its loop, because its end test is inverted [ARC61 tape 2,
  cm-optional `diagnostics/microcontroller/f6100/uc-shift-register.sbin4`,
  static analysis; research survey §33, findings 2 and 4]. *Inference:*
  loading SR, selecting it as the global output and shifting 32 times
  leaves every sequencer of a gang with the OR of all their shift
  registers; the 1991 microcode relies on it to check that ganged
  sequencers agree [ARC61 tape 2, cm-optional
  `paris/hardware/common/f6101/common-ucode-uc.lisp`] (manual section
  7.6).
- **Global result.** ENC-FLD-A code 3 latches the global bit returned by
  the Nexus, condition 1 tests the latched value, and ENC-FLD-B codes 3
  and 4 choose what the sequencer sends to the Nexus, the array's global
  or SR bit 0 [SEQSCH sheets 8, 16, 42; the decodes SAVE GBL and
  GLOBAL MUX CNTL, sheet 19] (manual section 7.6). The host
  reads the latched bit in UCSR0 bit 25 and the bit the Nexus returns in
  bit 26. With the shift register selected as the global source, TMC's
  1991 test expects both bits to follow SR bit 0 through all 32
  positions, for a sequencer that is alone in its group (*inference*)
  [`uc-shift-register.sbin4`; research survey §33, finding 3]. The
  microcode samples the global in the second word after a
  STORE or ROUTE and lengthens the word between with CLK-CNTL
  GLOBAL-TICK, 11 ticks (section 3.8); one IMP routine uses 9 (manual
  section 7.6). *Inference:* the latched value is valid for a branch in
  the next word.
- **Performance monitor.** A 40-bit counter loaded from the Y-bus and read
  on the D-bus in two parts; PERF-MON selects what it counts
  (section 3.8; manual section 9.4) [SEQSCH sheet 15].
- **Odd flip-flop.** Marks alternate cycles. ENC-FLD-A resets or toggles
  it; WE-CNTL can use it to write alternate memory halves, and in ROUTE
  cycles it supplies nanoinstruction bit 15 (*inference:* PMODE code OP6
  read as ROUTE; section 3.11).
- **Chip select and I/O select registers.** Loaded from the Y-bus; they
  select processor chips, boards and I/O devices. The chip-select source on
  the D-bus carries the 13-bit chip select in bits 12:0 and also reports
  board status and the CLK-CNTL, REF-CNTL and SYNC-CNTL values of the
  current cycle in bits 31:26. On the board, a 9-bit register latches bits
  12 and 7:0 from the Y-bus, and a registered PAL, the CHIPSEL PAL, forms
  bits 11:8 from Y-bus bits 11:8, UC ID, the board configuration and a
  signal named CM DRW; bits 8:5 are decoded into 16 board selects [SEQSCH
  sheet 33]. The transceiver sheet drives bit 12 to the processor boards on
  a line named REG0 [SEQSCH sheet 36]. The block diagram draws the register
  12 bits wide and omits bit 12 [SEQSCH sheet 43] (manual section 5.8).
- **Diagnostics register.** Readable on the D-bus; it reflects write
  enables, cube controls, page and refresh state and counter modes.
- **Op and FP register.** Readable on the D-bus.
- **Read-data register (RDATA).** Latches the instruction bus and is
  readable on the D-bus [SEQSCH sheet 31]. In a READ cycle a selected
  processor chip drives its instruction pins with the data it reads from
  memory [BETA p. 8], and the microcode takes that data from RDATA (manual
  section 5.7). On the D-bus RDATA is zero-extended to 32 bits, and
  RDATA-SWAP is zero-extended before its halves are exchanged
  [rev-4-uwdefs]. The 1991 routines that read a slice issue two READs and
  take the first word from RDATA and the second from RDATA-SWAP.
  CMIS-READ-PROC-INTERNAL, CMIS-READ-CHIP-SLICE and EXECUTE-READ-32 read the
  two chips of a pair; EXECUTE-READ and EXECUTE-READ-DIRECT read the same
  chip twice. When they take the words differs [ARC61 tape 2, cm-optional
  `cmis/uc/f6101/mi-read-write.lisp`;
  `paris/hardware/common/f6101/common-ucode-uc.lisp`; research survey §19,
  finding 12]:
  - CMIS-READ-PROC-INTERNAL issues READ, loads the next chip select, issues
    the second READ in the word that takes the first word, waits one word
    and takes the second: two words after each READ.
  - CMIS-READ-CHIP-SLICE and the three read macroinstruction routines
    (EXECUTE-READ, EXECUTE-READ-32, EXECUTE-READ-DIRECT) put one word
    without a CM operation between the READs and take each word three words
    after its READ. Comments in the three macroinstruction routines, dated
    May 1991, say the data is latched "on 3rd cycle after read", and
    EXECUTE-READ calls its second READ of the same address a "required nop,
    read word again".

  In the sequencers whose section holds no selected chip, the CMIS routines'
  comments say the 32-bit value assembled from RDATA and RDATA-SWAP is all
  ones. *Inference:* a section whose chips do not drive the instruction bus
  reads 0xFFFF. The same value serves TMC's I/O software. Suppose an I/O
  register read reaches an empty slot, so that no board answers. TMC's
  I/O presence tests and its vertical-sync wait all work only if such a
  read gives 0xFFFF; no other value suits all three (manual section
  11.3, an inference from that software). TMC's CMIOC microcode also
  takes a register's value from RDATA two words after the READ-REG
  [research survey §67, finding 7].

  The timing is not settled. Both patterns work if a READ's word reaches
  RDATA two words after the READ and stays there until the next READ's word
  replaces it. EXECUTE-READ argues against the second half of that: it
  issues a second READ of the same chip so that RDATA-SWAP gets the
  duplicate, which a register that kept its word would not need. The May
  1991 comment fits a two-word latency if it counts the READ's own cycle, or
  if it gives the word in which the routine copies the data rather than the
  one in which RDATA latches it. *Unknown:* the latency from a READ to
  RDATA, and whether RDATA keeps its word across cycles that are not READs.
  *Unknown:* whether the May 1991 change was made for the CM-200, whose
  microcode image the same sources build (research survey §16.4, finding
  42); if so, the two patterns may describe different machines.
- **Front-panel lights.** ENC-FLD-A code 2 latches the lights (manual
  section 11.4).

### 2.12 What the sequencer drives into the array

Every cycle the sequencer drives the processor boards with
[rev-4-uwdefs; SEQSCH sheets 29, 31, 32]:

- the 3-bit CM opcode for the processor chips and the 3-bit SPRINT opcode
  for the floating-point interface chips (OP, section 3.11);
- the 16-bit nanoinstruction INSTR<15:0> and its parity bit INSTR<16>
  (section 3.11);
- the floating-point instruction FP INSTR<23:0> and the strobes LD STAT
  and STALL for the FPU (section 3.6);
- MADDR<19:0>, the write enables WE HI and WE LO, the cube send and latch
  controls, the I/O controls and the light-latch strobe;
- from the chip-select register, a 5-bit chip address, a 4-bit board
  address, the REG0 line and a parity line over the chip address and REG0
  [SEQSCH sheet 36] (manual section 5.8).

The cube controls and the write enables come from one PAL whose inputs
include the literal's cube-control bits, LIT-VERT, WE-CNTL and the odd
flip-flop [SEQSCH sheet 29]. The cube and I/O controls act only in words
whose LIT-VERT includes their fields: the documentation of the literal
says both are NOP in the formats that give those bits to other fields
[rev-4-uwdefs] (section 3.6). *Inference:* they are NOP in FP-NULL too.
The documentation's wording, NOP wherever the literal does not specify
the field, covers that format, but its list of formats leaves it out;
no word of the recovered images uses FP-NULL (research survey §21,
finding 11).

---

## 3. The 128-bit microword

### 3.1 Bit numbering and storage

A microinstruction is 128 bits, defined as four 32-bit words. Bit b of
the microword is bit (b mod 32) of word (b div 32) [rev-4-uwdefs; ARC61
tape 2, cm-optional `uc-assembler/beta/minimal/f6101/minimum-assembler.lisp`].
In the control-store image each microword is eight little-endian 16-bit
halfwords, so word w is halfword 2w (its bits 15:0) followed by halfword
2w + 1 (its bits 31:16); the loader sends words 0, 1, 2, 3 to the control
store in that order (section 6) [research survey §13; manual
section 15.2].

The field positions were read from the assembler's compiled field
definitions [rev-4-uwdefs; research survey §13]. The board drawings bear
them out where they have been compared: the pipeline register takes in
the latched bits as the nets RWCS<0> to RWCS<127> and puts out nets named
for the fields, and the bits checked against it sit at the assembler's
positions, with the one difference of bit 89 (section 3.12) [SEQSCH
sheet 27]. Section 8.1 says which bits the records compare.

### 3.2 The bit map

```text
Word 0 (microword bits 31-0; bit b is bit b-0 of this word)
    31  30  29  28  27  26  25  24  23  22  21  20  19  18  17  16
  [  YBUS-DEST   ][   DBUS-SRC   ][YS][         DP-B         ][DP>
    15  14  13  12  11  10   9   8   7   6   5   4   3   2   1   0
  <       DP-A       ][CN][   DP-DEST    ][  DP-ALU  ][  DP-SRC  ]

Word 1 (microword bits 63-32; bit b is bit b-32 of this word)
    63  62  61  60  59  58  57  56  55  54  53  52  51  50  49  48
  [  LIT: the 32-bit literal, divided by LIT-VERT (section 3.6)  >
    47  46  45  44  43  42  41  40  39  38  37  36  35  34  33  32
  <  LIT: the 32-bit literal, divided by LIT-VERT (section 3.6)  ]

Word 2 (microword bits 95-64; bit b is bit b-64 of this word)
    95  94  93  92  91  90  89  88  87  86  85  84  83  82  81  80
  [   BR-CNTL    ][IB][FA][SF][P ][  SPRINT  ][  CM-OP   ][  WE  ]
    79  78  77  76  75  74  73  72  71  70  69  68  67  66  65  64
  [    PMODE     ][     FLAG     ][SW][BK][ LD-MADDR ][ LIT-VERT ]

Word 3 (microword bits 127-96; bit b is bit b-96 of this word)
   127 126 125 124 123 122 121 120 119 118 117 116 115 114 113 112
  [spare 9-7 ][s6][s5][ PERF-MON ][s4][s3][SY][RF][   CLK-CNTL   ]
   111 110 109 108 107 106 105 104 103 102 101 100  99  98  97  96
  [s2][s1][AI][BC][  ENC-B   ][    ENC-A     ][BB][    SEQ-I     ]
```

Abbreviations: YS YBUS-SRC-SEL; CN DP-CN; DP-SRC DP-SOURCE; DP-DEST
DP-DESTINATION; WE WE-CNTL; SPRINT and CM-OP the two halves of OP; P
ODD-PARITY; SF STATIC-FPARG-INSTR; FA FPARG-INSTR; IB INVT-BR; BK
BREAKPOINT; SW SRAM-W; BB BR-BUS-SRC-SEL; ENC-A and ENC-B ENC-FLD-A and
ENC-FLD-B; BC BOUND-CHK; AI ARG-INSTR; RF REF-CNTL; SY SYNC-CNTL; s1 to
s9 the spare bits WCS-SP-1 to WCS-SP-9.

The fields tile all 128 bits. They overlap only where the definitions
declare subfields (CM-OP and SPRINT within OP, single-bit names for some
nanoinstruction bits) or literal overlays [rev-4-uwdefs; research survey
§13].

### 3.3 Field summary

Every field, with the section that describes its codes. "Default" is the
value the assembler uses when a microinstruction does not name the field
[rev-4-uwdefs]; a microword of all defaults is example S1 in section 3.13.
The assembler overrides some defaults as it finishes a microword: it sets
BOUND-CHK to no check in a word with LD-MADDR 0, which loads neither MADDR
nor a bound register, and it computes CLK-CNTL, marking the word with
WCS-SP-1, for a word that issues a processor-chip or SPRINT operation and
whose source does not name CLK-CNTL (sections 3.8, 3.10, 3.12).

| Field | Bits | Width | Default | Purpose | Section |
|---|---|---:|---|---|---|
| DP-SOURCE | 0-2 | 3 | ZA | ALU source pair | 3.4 |
| DP-ALU | 3-5 | 3 | AND | ALU function | 3.4 |
| DP-DESTINATION | 6-9 | 4 | NOP | ALU destination and shift | 3.4 |
| DP-CN | 10 | 1 | 0 | ALU carry in | 3.4 |
| DP-A | 11-16 | 6 | 0 | register read on port A | 3.4 |
| DP-B | 17-22 | 6 | 0 | register read on port B and written | 3.4 |
| YBUS-SRC-SEL | 23 | 1 | ALU | Y-bus from the ALU or the bypass | 3.5 |
| DBUS-SRC-SEL | 24-27 | 4 | IFIFO | D-bus source | 3.5 |
| YBUS-DEST-SEL | 28-31 | 4 | NOP | Y-bus destination | 3.5 |
| LIT | 32-63 | 32 | 0 | literal, divided by LIT-VERT | 3.6 |
| LIT-VERT | 64-66 | 3 | 0 | how LIT is divided | 3.6 |
| LD-MADDR | 67-69 | 3 | NOP | load MADDR or a bound register | 3.10 |
| BREAKPOINT | 70 | 1 | 0 | stop until the host continues | 3.12 |
| SRAM-W | 71 | 1 | READ | scratch-RAM write | 3.10 |
| FLAG | 72-75 | 4 | 0 | nanoinstruction bits 3:0 | 3.11 |
| PMODE | 76-79 | 4 | 0 | nanoinstruction bits 15:12 | 3.11 |
| WE-CNTL | 80-81 | 2 | NOP | memory write enables | 3.11 |
| OP | 82-87 | 6 | 0 | CM opcode (82-84) and SPRINT opcode (85-87) | 3.11 |
| ODD-PARITY | 88 | 1 | (computed) | makes the microword's parity odd | 3.12 |
| STATIC-FPARG-INSTR | 89 | 1 | 0 | FP static bits from the Y-bus; a later sequencer change | 3.11, 3.12 |
| FPARG-INSTR | 90 | 1 | 0 | XOR the FP field with the Y-bus | 3.11 |
| INVT-BR | 91 | 1 | 0 | invert the branch condition | 3.7 |
| BR-CNTL | 92-95 | 4 | NOP | branch condition | 3.7 |
| SEQ-I | 96-99 | 4 | CONT | sequencer instruction | 3.7 |
| BR-BUS-SRC-SEL | 100 | 1 | NA-TA | branch address from the literal or the dispatch register | 3.7 |
| ENC-FLD-A | 101-104 | 4 | NOP | encoded control A | 3.9 |
| ENC-FLD-B | 105-107 | 3 | NOP | encoded control B | 3.9 |
| BOUND-CHK | 108 | 1 | CHECK-BOUNDS | MADDR bounds check; the assembler sets NO-BOUNDS in every word with LD-MADDR 0 | 3.10 |
| ARG-INSTR | 109 | 1 | 0 | XOR FLAG, ALU and PMODE with the Y-bus | 3.11 |
| WCS-SP-1, WCS-SP-2 | 110, 111 | 1 + 1 | 0 | spare; the assembler marks computed cycle lengths with WCS-SP-1 | 3.12 |
| CLK-CNTL | 112-115 | 4 | 4 ticks | length of the next cycle | 3.8 |
| REF-CNTL | 116 | 1 | refresh allowed | refresh after this cycle | 3.8 |
| SYNC-CNTL | 117 | 1 | no | synchronize with the Nexus clock | 3.8 |
| WCS-SP-3, WCS-SP-4 | 118, 119 | 1 + 1 | 0 | spare | 3.12 |
| PERF-MON | 120-122 | 3 | NIL | performance-monitor mode | 3.8 |
| WCS-SP-5 to WCS-SP-9 | 123-127 | 5 x 1 | 0 | spare; ALU-SIMP sets WCS-SP-6 on some constants | 3.12 |

### 3.4 ALU fields

The ALU fields are the IDT49C402A's instruction bits [rev-4-uwdefs;
IDT402 pp. 7-8]; codes 8-15 of the destination and all of the source and
function codes are those of the AMD 2901 [AM2901 pp. 5-7]. R and S are the two ALU operands; A and B are the
registers addressed by DP-A and DP-B; D is the D-bus; F is the ALU
result.

**DP-SOURCE** (bits 0-2), the operand pair (R, S):

| Code | Mnemonic | R | S |
|---:|---|---|---|
| 0 | AQ | A | Q |
| 1 | AB | A | B |
| 2 | ZQ | 0 | Q |
| 3 | ZB | 0 | B |
| 4 | ZA | 0 | A |
| 5 | DA | D | A |
| 6 | DQ | D | Q |
| 7 | DZ | D | 0 |

**DP-ALU** (bits 3-5), the function. DP-CN (bit 10) is the carry in, so
code 0 with DP-CN set computes R + S + 1:

| Code | Mnemonic | F |
|---:|---|---|
| 0 | ADD | R + S + carry in |
| 1 | SUBR | S - R (S + not R + carry in) |
| 2 | SUBS | R - S (R + not S + carry in) |
| 3 | OR | R or S |
| 4 | AND | R and S |
| 5 | NOTRS | (not R) and S |
| 6 | EXOR | R xor S |
| 7 | EXNOR | R xnor S |

The subtraction forms are the 2901's: with carry in 0 they give the
difference minus one, with carry in 1 the true difference [IDT402 p. 8].

**DP-DESTINATION** (bits 6-9) decides what is written and what appears on
the ALU output (Y). "Down" shifts toward bit 0, "up" toward bit 31 [IDT402
p. 8; rev-4-uwdefs]. What enters at the ends of a shift is set by a PAL on
the ALU sheet: the register file does not rotate and no shift preserves the
sign (section 2.6) [SEQSCH sheet 10]. *Inference:* a down shift fills with
0. *Unknown:* the fill of an up shift, and whether Q rotates or feeds the
register file's shift end. In the March 1987 design neither the register
file nor Q rotates [DEF5 p. 20].

| Code | Mnemonic | Register B gets | Q gets | ALU output |
|---:|---|---|---|---|
| 0 | DFF | D | F | F |
| 1 | DFA | D | F | A (see below) |
| 2 | FDF | F | D | F |
| 3 | FDA | F | D | A |
| 4 | XQDF | (unchanged) | Q shifted down | F |
| 5 | DXF | D | (unchanged) | F |
| 6 | XQUF | (unchanged) | Q shifted up | F |
| 7 | XDF | (unchanged) | D | F |
| 8 | QREG | (unchanged) | F | F |
| 9 | NOP | (unchanged) | (unchanged) | F |
| 10 | RAMA | F | (unchanged) | A |
| 11 | RAMF | F | (unchanged) | F |
| 12 | RAMQD | F shifted down | Q shifted down | F |
| 13 | RAMD | F shifted down | (unchanged) | F |
| 14 | RAMQU | F shifted up | Q shifted up | F |
| 15 | RAMU | F shifted up | (unchanged) | F |

Codes 8-15 are the eight 2901 destinations, selected with the slice's tenth
instruction bit high; codes 0-7 are the 49C402's additions [IDT402 p. 8].
Code 1 puts the A port on the ALU output, as the data sheet says; the
assembler's documentation, which describes code 1 exactly like code 0 with F
on the output, is wrong [IDT402 p. 8; rev-4-uwdefs]; the March 1987
microcontroller definition's destination table has the same slip [DEF5
pp. 4-5]. The microcode source
uses code 1 in one bit-reversal algorithm, written once for Paris and once
for CMIS, and needs Y = A there: in the microinstruction that uses it, Q
receives Q + 1, a register receives 0 from the D-bus, and the Y-bus carries
a register read on the A port, which the same microinstruction's LOADI loads
into the processor chips' A latch through ARG-INSTR [ARC61 tape 2,
cm-optional `paris/hardware/random/f6102/bit-reversal-ucode.lisp`,
`cmis/uc/f6101/mi-fft.lisp`; research survey §16, finding 46]. With F on the
output the LOADI would load Q + 1 and the algorithm would fail.
*Observation:* the image uses code 1 in 2 words.

RAMA is the post-increment idiom of 2901 microcode: with DP-A = DP-B,
ZA and ADD with carry in, the register is incremented while the ALU
output, and so MADDR, receives its old value (example S2,
section 3.13).

**DP-A** (bits 11-16) and **DP-B** (bits 17-22) address the register
file; B is also the register written [rev-4-uwdefs; IDT402 pp. 5-6].

### 3.5 Bus fields

**DBUS-SRC-SEL** (bits 24-27), the D-bus source [rev-4-uwdefs]:

| Code | Mnemonic | Source |
|---:|---|---|
| 0 | IFIFO-SWAP | input FIFO head word, 16-bit halves exchanged |
| 1 | IFIFO | input FIFO head word |
| 2 | IFIFO-UPPER | input FIFO bits 31:20, as a 12-bit value in bits 11:0 |
| 3 | MADDR-REGISTER | MADDR |
| 4 | CHIP-SEL | chip select (bits 12:0), I/O select, board status, and the cycle's CLK-CNTL, REF-CNTL and SYNC-CNTL in bits 31:26 |
| 5 | RDATA-SWAP | read-data register, halves exchanged |
| 6 | RDATA | read-data register |
| 7 | SCRATCH-RAM-ADDR | scratch-RAM address counter |
| 8 | SCRATCH-RAM-SWAP | scratch-RAM data, halves exchanged |
| 9 | SCRATCH-RAM | scratch-RAM data |
| 10 | SR | shift register |
| 11 | LIT | the literal: 32, 20 or 16 bits, zero-extended, by LIT-VERT |
| 12 | OP | op and FP register |
| 13 | DIAGNOSTICS | diagnostics register |
| 14 | PM-LOW | performance monitor bits 31:0 |
| 15 | PM-HI | performance monitor bits 39:32 |

The literal source requires LIT-VERT 0, 1 or 2, the formats that hold a
plain literal [rev-4-uwdefs; research survey §13]. The literal sheet of
the schematics is titled "literal mux and zero extend" [SEQSCH
sheet 17].

**YBUS-SRC-SEL** (bit 23): code 0 takes the Y-bus from the ALU output,
code 1 from the ALU bypass buffer [rev-4-uwdefs], which carries the ALU's
D input [SEQSCH sheet 12]. *Observation:* the routine that copies the
input FIFO to the output FIFO forever, `IF-TO-OF-FOREVER`, moves each
word through the bypass in one microword, from the input FIFO on the
D-bus to the output FIFO as the Y-bus destination.

**YBUS-DEST-SEL** (bits 28-31), the register loaded from the Y-bus
[rev-4-uwdefs]:

| Code | Mnemonic | Destination |
|---:|---|---|
| 0 | NOP | none |
| 1 | OFIFO-LO | output FIFO bits 15:0; pushes if the high half is already written |
| 2 | OFIFO-HI | output FIFO bits 31:16; pushes if the low half is already written |
| 3 | OFIFO | output FIFO, whole word; pushes |
| 4 | CHIP-SEL | chip select register |
| 5 | DISPATCH | dispatch register |
| 6 | COUNTER | scratch-RAM address counter |
| 7 | IO-SEL | I/O select register |
| 8 | SR | shift register |
| 9 | TIME-SHARE | time-sharing register |
| 10-13 | | reserved |
| 14 | PM-LOW | performance monitor bits 31:0 |
| 15 | PM-HI | performance monitor bits 39:32 |

The documentation restricts the use of the performance-monitor
destinations [rev-4-uwdefs]. MADDR and the bound registers are not Y-bus
destinations; LD-MADDR loads them (section 3.10).

### 3.6 The literal and its overlays

Bits 32-63 hold a 32-bit literal, LIT<31:0>, with LIT<k> at microword bit
32 + k. The 3-bit field LIT-VERT (bits 64-66) says how the literal is
divided [rev-4-uwdefs; TGF p. 4]:

```text
                31-24      23-21     20    19-18    17-16           15-0           LIT bit
                63-56      55-53     52    51-50    49-48          47-32           microword bit
            +-----------+---------+------+--------+--------+--------------------+
LIT-VERT 0  |                          32-bit literal                           |
            +-----------+---------+------+--------+--------+--------------------+
LIT-VERT 1  |    ALU    |  CUBE   |  0   |            20-bit literal            |
            +-----------+---------+------+--------+--------+--------------------+
LIT-VERT 2  |    ALU    |  CUBE   |      IO       |   0    |   16-bit literal   |
            +-----------+---------+------+--------+--------+--------------------+
LIT-VERT 3  |    ALU    |  CUBE   |      IO       |    next address (NA-SF)     |
            +-----------+---------+------+--------+--------+--------------------+
      or    |    ALU    |  CUBE   |      IO       |        |  count (COUNT-SF)  |
            +-----------+---------+------+--------+--------+--------------------+
LIT-VERT 4  |    ALU    |  CUBE   |  0   |           FP static field            |
            +-----------+---------+------+--------+--------+--------------------+
LIT-VERT 5  |    ALU    |                   FP dynamic field                    |
            +-----------+---------+------+--------+--------+--------------------+
LIT-VERT 6  |    ALU    |                (no FP field: FP null)                 |
            +-----------+---------+------+--------+--------+--------------------+
```

| LIT-VERT | Mnemonic | Subfields |
|---:|---|---|
| 0 | LIT-32 | a 32-bit literal |
| 1 | LIT-20 | ALU-SF <31:24>, CUBE-CNTL-SF <23:21>, LIT-20-SF <19:0>; bit 20 is 0 |
| 2 | LIT-16 | ALU-SF, CUBE-CNTL-SF, IO-CNTL-SF <20:18>, LIT-16-SF <15:0>; bits 17:16 are 0 |
| 3 | NA | ALU-SF, CUBE-CNTL-SF, IO-CNTL-SF, and the next address NA-SF <17:0> or the iteration count COUNT-SF <15:0> |
| 4 | FP-STATIC | ALU-SF, CUBE-CNTL-SF, FP-S-SF <19:0>; bit 20 is 0 |
| 5 | FP-DYNAMIC | ALU-SF, FP-D-SF <23:0> |
| 6 | FP-NULL | ALU-SF only |
| 7 | | not defined |

[rev-4-uwdefs; research survey §13]

- **ALU-SF** is the 8-bit nanoinstruction field INSTR<11:4>, normally a
  truth table (section 3.11). The assembler documents it in every format
  but LIT-32; the hardware appears to take it in LIT-32 too (below).
- **CUBE-CNTL-SF** drives the hypercube send and latch controls; its
  codes are in section 3.11. In LIT-32 and FP-DYNAMIC, which give its
  bits to other fields, the controls are NOP [rev-4-uwdefs]. FP-NULL,
  which the LIT field's list of the literal's formats (its items 2.1 to
  2.7) leaves out, although LIT-VERT's codes define it, has no documented
  cube field. *Inference:* the controls are NOP there too, since the
  documentation makes them NOP wherever the literal does not specify the
  field. No word of the recovered images uses FP-NULL (research survey
  §21, findings 9 and 11).
- **IO-CNTL-SF** drives the I/O board controls (section 3.11). In
  LIT-32, LIT-20, FP-STATIC and FP-DYNAMIC the controls are NOP
  [rev-4-uwdefs], and in FP-NULL by the same inference as the cube
  controls.
- **NA-SF** is the next address, put on the branch-address bus through
  the next-address/trap-address (NA/TA) buffer; **COUNT-SF** is a loop
  count for the sequencer's counter, loaded through the same path
  [rev-4-uwdefs]. The assembler documents both in format 3 only; the
  hardware appears to take them in every format (below).
- **FP-S-SF** is the floating-point static field, latched on the
  processor boards; LIT-VERT 4 asserts LD STAT. **FP-D-SF** is the
  dynamic floating-point instruction of this cycle, which the FPUs run
  with the static part last latched [rev-4-uwdefs; TGF p. 4]. Whenever
  LIT-VERT is not 5 the sequencer asserts STALL, telling the boards that
  no dynamic FP instruction is valid in this cycle [rev-4-uwdefs]. The
  convolution-compiler paper says only that the FPUs do nothing in a cycle
  that latches the static part [TGF p. 4].

Because the next address and the dynamic FP instruction share the
literal, a microword cannot both branch to an arbitrary address and issue
a dynamic FP instruction [TGF p. 4].

**The branch address in other formats.** The trap-mux PALs that drive
BR BUS<17:4> take the literal bits LIT<17:4> and the branch-source
controls, but not LIT-VERT; a multiplexer drives BR BUS<3:0> from LIT<3:0>
except during a trap [SEQSCH sheet 22]. In the primary layout, 101 branch
words (0.9%) branch while LIT-VERT selects the 20-bit or 32-bit literal,
all within 15 routines, and every target, in the literal's low 16 bits,
lies inside the branching routine [research survey §13]. The microcode
source asks for this: its shuffle routines combine a LIT-VERT value
without a next address and a next-address label in one microinstruction
[ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/shuffle-and-transpose-uc.lisp`]. TMC's
linker treats the bits the same way: among the assembled modules held in
TMC's `lisp-paris` Lisp image, all 198 branch words with LIT-VERT 0 or 1
outside the diagnostics carry a linker fixup on bits 32-49, where the
linker writes a resolved label (research survey §18.4). The 198 count
module words once each and the 101 reachable words of one layout; the
two counts are not reconciled word by word. The counter loads from the
same bus, and the image loads it from the literal in LIT-32 and LIT-20
words too: 29 of the 55 LDCT words that load it through the NA/TA buffer
(research survey §21, finding 3).
*Inference:* the branch-address bus takes LIT<17:0> whatever LIT-VERT
selects, and the microcode and TMC's linker rely on it; the schematic
supports this but the PAL equations are not shown.

**The truth-table byte in LIT-32.** The documentation's equation for
INSTR<11:4> combines ALU-SF, the Y-bus and ARG-INSTR and has no LIT-VERT
term [rev-4-uwdefs]. In the image, 33 LOADI words in LIT-32 have
ARG-INSTR clear, so their 16-bit immediate comes from the microword
alone, and in 28 of them bits 56-63 are nonzero and are the immediate's
only source of bits 11:4 (research survey §21, finding 2). For the 20 of
them in the slicewise flip routine, the source names the whole
instruction as one constant and leaves LIT-VERT at its default, 0 [ARC61
tape 2, cm-optional `paris/hardware/random/f6102/transpose.lisp`].
*Inference:* INSTR<11:4> takes bits 56-63 whatever LIT-VERT selects, and
those routines rely on it.

LIT-VERT values seen in the image are all defined ones [research survey
§13].

### 3.7 Sequencing fields

- **SEQ-I** (bits 96-99) is the sequencer instruction; its 16 codes are
  in the table of section 2.2 [rev-4-uwdefs; IDT410 p. 6]. It also feeds
  the bank PAL for the two high micro-address bits (section 2.4).
- **BR-CNTL** (bits 92-95) selects the branch condition and **INVT-BR**
  (bit 91) inverts it (section 2.3). The assembler also accepts NIL,
  INHIBIT-BRANCH and NOT-T for BR-CNTL code 0, and T and INVERT for
  INVT-BR set [rev-4-uwdefs]: the source writes a condition and its
  sense as Lisp booleans.
- **BR-BUS-SRC-SEL** (bit 100) selects the branch-address bus source:
  code 0, NA-TA, the next-address/trap-address buffer, which carries the
  literal or, during a trap, a trap vector; code 1, DISPATCH, the
  dispatch register [rev-4-uwdefs]. "A trap forces the NA/TA buffer"
  [rev-4-uwdefs].

SEQ-I and BR-BUS-SRC-SEL do not go straight from the pipeline register to
the sequencer. They pass through the TRAP INST PAL, which can replace
them during a trap (pipeline nets XSEQ I<3:0> and XBR BSR CS in, SEQ I<3:0>
and BR BSR CS out) [SEQSCH sheets 22, 27]; section 4.7 describes traps.

### 3.8 Cycle length, refresh, synchronization and the performance monitor

**CLK-CNTL** (bits 112-115) gives a cycle length in high-speed clock
ticks [rev-4-uwdefs]. The pipeline register latches the field and a
second register latches it again before the clock logic, so the clock
logic acts on a word's code one microcode clock later: the code sets the
length of the next sequencer cycle, the one in which the word's
nanoinstruction runs on the array [SEQSCH sheets 20, 27]. A 1991 patch
describes it the same way: it lengthens "the CM part" of one word so that
the next word's sequencer work, a scratch-RAM read through the ALU to the
counter, fits on a CM-200 [ARC611 cm-required
`patch/paris/f6104/ucode-timing-patch.lisp`]. The codes:

| Code | 0 | 4 | 5 | 7 | 8 | 10 | 12 | 13 | 14 | 15 |
|---|---|---|---|---|---|---|---|---|---|---|
| Ticks | 4 | 6 | 5 | 7 | 8 | 12 | 10 | 9 | 14 | 11 |

Code 0 is the default; code 15 is also named GLOBAL-TICK, and the
microcode uses it for the word between a STORE or ROUTE and the
SAVE-GLOBAL that samples the global two words later [ARC61 tape 2,
cm-optional `paris/hardware/common/f6101/execute-nano-instr.lisp`]
(section 2.11); codes 1, 2, 3, 6, 9 and 11 are not defined. The image
uses only defined codes [research survey §13]. The tick count of each
code is in the program of the board's clock FPLS, which is not on the
drawings [SEQSCH sheet 20]; the counts above are the documentation's.
*Note:* the documentation string promises nine cycle lengths, while its
table defines the ten above; it also says the field absorbs an extension
field, UW XTND CLOCK, of earlier sequencer revisions [rev-4-uwdefs]. The
March 1987 microcontroller definition has that field: a single bit, 89,
that stretches the high phase of the clock sent to the CM and leaves the
sequencer's own clock alone. Its microword ends at bit 111, so it has no
CLK-CNTL, REF-CNTL, SYNC-CNTL or three-bit PERF-MON, only a one-bit
performance-monitor increment at bit 90 [DEF5 pp. 8-10]. It gives no
cycle lengths, so it cannot settle the counts above.

The assembler computes each word's CLK-CNTL from its CM and SPRINT
opcodes and a few instruction bits [ARC611
`uc-assembler/beta/f6101/compute-length-of-cycle`; research survey §13]:

- with no SPRINT operation, NOP, LOADA, LOADB and LOADI get 4 ticks, STORE
  7, READ 14 and ROUTE 9;
- RUG gets 4 or 7 ticks, depending on ARG-INSTR and on nanoinstruction
  bits 0 and 2;
- some SPRINT operations raise a word to 7 or 8 ticks, and some
  combinations of CM and SPRINT operation have no length in the rule;
- the four parameters for "fast" CM and SPRINT stores and RUG operations
  are all 7.

In RUG cycles nanoinstruction bit 0 is the read/write bit and bit 2 the
NEWS bit [BETA p. 7]; *inference:* that is why the rule tests them.

**When the rule applies** [ARC611
`cm-optional/uc-assembler/beta/f6101/cm-asm.sbin4`, ASM-PHASE-2; ARC61
tape 2, cm-optional `uc-assembler/beta/minimal/f6101/link-paris.lisp`;
research survey §16, finding 42]:

- The assembler computes a length only for a word whose OP field, the CM and
  SPRINT opcodes together, is not 0, and stores it only if the source does
  not name CLK-CNTL. It then sets WCS-SP-1 to mark the length as computed
  (section 3.12), and sets REF-CNTL when the rule forbids a refresh. A
  combination of operations with no length in the rule is an assembly error,
  except in diagnostics.
- A word with OP 0, issuing neither a CM nor a SPRINT operation, keeps the
  default, 4 ticks, unless its source names CLK-CNTL.
- After both layouts are linked, a pass over all microwords gives code 4
  (6 ticks) to every word with code 0 whose cube control (LIT-VERT 1-4)
  has one group send and the other latch, codes 2 and 3, and
  inverts its parity bit to match. It runs for both the CM-2 and the
  CM-200 and does not look at WCS-SP-1.
- For the CM-200 only, an earlier pass gives code 4 (6 ticks) to every
  word with WCS-SP-1 set, CLK-CNTL 7, a write enable and a STORE, RUG or
  SPRINT SOP operation; the parity is unchanged, since 7 to 4 flips two
  bits.

*Observation* [research survey §16, finding 42]: of the 59,288 reachable
words of the primary layout outside addresses 50-1,299, 1,842 (3.1%)
differ from the plain rule (the computed length, or 4 ticks for opcode
0): 384 changed by the cube-wire pass and 1,458 whose source names
CLK-CNTL. Every reachable word with WCS-SP-1 set carries the computed
length or the pass's 6 ticks, in both layouts (manual section 9.1).

**REF-CNTL** (bit 116): code 0 lets a memory refresh follow this cycle,
code 1 forbids it [rev-4-uwdefs]. The assembler forbids refresh after a
CM STORE, READ or ROUTE and after a SPRINT RUG or ISOP [ARC611
`uc-assembler/beta/f6101/compute-length-of-cycle`; research survey §13].
Refresh cycles cost time (manual section 9.2). The refresh request reaches
the board as a signal named NEXUS REFRESH and passes through two
flip-flops into the clock state machine; on that path a jumper, labelled
to disable matrix refresh when connected, and an LED share one line
[SEQSCH sheet 20].

**SYNC-CNTL** (bit 117): code 1 forces synchronization with the Nexus
clock [rev-4-uwdefs].

Beside the microcode clock and the state clocks, the clock state machine
puts out a refresh signal, a FIFO clock, a trap clock and a constant
clock, CONST CLK, which two gates buffer as CONST CLKA and CONST CLKB
[SEQSCH sheet 20]. The constant clock clocks the PALs that capture error
conditions, the logic behind host status register 0, the latches of
host trap requests, and the register that latches the FIFO and I/O ready
flags (U124) [SEQSCH sheets 2, 4, 22]. *Inference,* from the name and
those loads: it keeps a fixed period when CLK-CNTL stretches a cycle.

**PERF-MON** (bits 120-122) sets the performance monitor's mode
[rev-4-uwdefs]:

| Code | Mnemonic | Meaning |
|---:|---|---|
| 0 | NIL | no change (default) |
| 1 | STICKY-COUNT-REAL-TIME | count real time until told otherwise |
| 2 | INCREMENT-COUNTER | count this microcycle |
| 3 | STICKY-INCREMENT-COUNTER | count every microcycle until told otherwise |
| 4 | COUNT-PAGE-FAULTS | count a page fault in this cycle |
| 5 | STICKY-COUNT-PAGE-FAULTS | count page faults until told otherwise |
| 6 | STICKY-COUNT-REFRESH | count refreshes until told otherwise |
| 7 | CLEAR-STICKY-MODE | leave the sticky mode |

The monitor is a 40-bit counter, loaded from the Y-bus and read on the
D-bus [rev-4-uwdefs]; in real-time mode it counts once every 4 high-speed
ticks (manual section 9.1). On the board it is five 8-bit counter chips
with a clock of their own, PM CLK [SEQSCH sheet 15]:

- A registered PAL turns the PERF-MON code, the new-page and refresh
  signals and SYNC-CNTL into the counting modes (real time, every
  microcycle, page faults, refreshes) and a count enable.
- PM CLK comes from a second 82S105B, labelled the PM clock state
  machine. It runs on the high-speed clock, and its inputs are the
  registered CLK-CNTL code, the refresh and sync controls, run,
  breakpoint and continue, the real-time mode, the trap and new-page
  signals, the microcode clock and the Nexus low-speed clock. It does
  not take the constant clock.

TMC's 1991 performance-monitor diagnostics expect the following [ARC61
tape 2, cm-optional
`diagnostics/microcontroller/f6100/uc-performance-monitor.sbin4`, static
analysis; research survey §33, findings 8-11]:

- **Counting.** A word with code 2 adds exactly one, with carry from the
  low 32 bits into the high 8, and all ones wraps to 0. No test reads a
  status bit after the wrap. The high part reads with bits 15:8 zero.
  Words without a PERF-MON code count nothing while no sticky mode is
  set.
- **Clearing.** ENC-FLD-A code 15, CLEAR-PERFORMANCE-MONITOR, leaves 0
  in all 40 bits. *Unknown:* whether it also ends a sticky mode. Every
  diagnostic routine that sets a mode ends it with code 7.
- **Page faults.** In sticky page-fault mode the count rises by one for
  each MADDR load that opens a new row in normal page mode: 2,000 loads
  that alternate between MADDR 0x400 and 0 count exactly 2,000. They
  count none in "fault never", and some in "fault always" when one
  address is loaded repeatedly.
- **Real time and cycle length.** The clock test runs 4 × 1000 words of
  the CLK-CNTL code named N ticks, for each N from 4 to 11 and for 14,
  and expects about N × 1000 counts. *Inference, strong:* TMC expected
  one real-time count per 4 high-speed ticks, the documentation's rate,
  together with the documentation's tick count for each of those nine
  codes. The test's code names are the table's, so this is TMC
  restating the table, not measuring it.
- **Refresh.** The same test accepts the real-time count only within
  2R − 16 to 3R + 16 counts above N × 1000, where R is the number of
  refreshes counted over an equal run. *Inference:* at the rate above,
  each refresh adds 8 to 12 ticks of real time.

The state machine's program is not on the drawing, so the drawings do
not say how often PM CLK fires in each mode. They cannot settle the
real-time rate, which the IMP manual states differently (manual section
9.1). TMC's 1991 clock test's counts fit the microword documentation's
rate, by the inference above. *Inference:* one count per period of the
Nexus low-speed clock, 4 high-speed ticks.

### 3.9 Encoded control fields A and B

Two encoded fields carry controls that are never needed together
[rev-4-uwdefs].

**ENC-FLD-A** (bits 101-104):

| Code | Mnemonic | Action |
|---:|---|---|
| 0 | NOP | none |
| 1 | POP-IFIFO | pop the input FIFO |
| 2 | LATCH-LED | latch the front-panel lights |
| 3 | SAVE-GLOBAL | latch the global-result bit |
| 4 | TRAP-ENABLE | enable traps |
| 5 | TRAP-DISABLE | disable traps |
| 6 | PAGE-MODE-NORMAL | normal page mode (also named PAGE-MODE) |
| 7 | PAGE-MODE-FAULT-ALWAYS | treat every access as a page fault |
| 8 | PAGE-MODE-FAULT-NEVER | treat no access as a page fault (also named NOT-PAGE-MODE) |
| 9 | INC-COUNTER | increment the scratch-RAM address counter |
| 10 | DEC-COUNTER | decrement the scratch-RAM address counter |
| 11 | RESET-ODD | reset the odd flip-flop |
| 12 | TOGGLE-ODD | toggle the odd flip-flop |
| 13 | FORCE-TRAP | force a microcontroller trap (also named TRAP) |
| 14 | CM-PARITY-ERROR | force a parity error on the CM instruction |
| 15 | CLEAR-PERFORMANCE-MONITOR | clear the performance monitor |

On the board, ENC FLDA<3:0> goes to the PAL that makes the input FIFO's
read strobe and to the trap PAL [SEQSCH sheets 1, 22].

**ENC-FLD-B** (bits 105-107):

| Code | Mnemonic | Action |
|---:|---|---|
| 0 | NOP | none |
| 1 | SHIFT | shift the shift register |
| 2 | MATRIX-PARITY-ERROR | force a parity error on the processor-board buffers |
| 3 | GLOBAL-OUT-CM | global output from the processors |
| 4 | GLOBAL-OUT-SR | global output from the shift register |
| 5 | CM-RW | read or write CM memory directly, as scratch memory |
| 6 | OFIFO-PARITY-ERROR | force an output-FIFO parity error |
| 7 | IFIFO-PARITY-ERROR | force a scratch-RAM and input-FIFO parity error |

### 3.10 Memory-address and scratch fields

**LD-MADDR** (bits 67-69) loads MADDR or a bound register from the ALU
output (section 2.8) [rev-4-uwdefs; SEQSCH sheets 10, 12, 29]:

| Code | Mnemonic | Loads |
|---:|---|---|
| 0 | NOP | nothing |
| 1 | LOWER-BOUND | lower bound of the VP/user window |
| 2 | UPPER-BOUND | upper bound of the VP/user window |
| 3 | MADDR | MADDR |
| 4 | LOWER-BOUND-SCRATCH | lower bound of the scratch window |
| 5 | UPPER-BOUND-SCRATCH | upper bound of the scratch window |
| 6, 7 | | reserved |

The bound registers, like MADDR, take the ALU output: they are the limit
registers of the two bounds checkers, whose data inputs are XMADDR<19:4>
(section 2.8) [SEQSCH sheet 30].

**BOUND-CHK** (bit 108): code 0 checks the address being loaded into
MADDR, bits 19:4, against the bound registers; code 1 does not
[rev-4-uwdefs; SEQSCH sheet 30]. Code 0 is the field's default and is
named CHECK-BOUNDS or T; code 1 is named NO-BOUNDS, OVERRIDE-BOUNDS or NIL
[rev-4-uwdefs]. On the board the bit is the active-low net BNDCHK L,
which gates the bound errors into the error register [SEQSCH sheets 22,
27].

**The assembler's rule.** As it finishes each microword, the assembler
reads LD-MADDR and, if it is 0, sets BOUND-CHK to 1 whatever the source
said; a word that loads MADDR or a bound register keeps the default
unless its source asks for no check [ARC611
`cm-optional/uc-assembler/beta/f6101/cm-asm.sbin4`, ASM-PHASE-2; research
survey §16, finding 41]. Under the rule, then, a word asks for the check
only when it loads an address, the value the comparators test.

*Observation:* code 1 is set in 66.3% of the words (alternate 67.3%).
Outside addresses 50-1,299, all 40,069 words of the primary layout with
LD-MADDR 0 hold code 1, as the rule requires. The 4 words that load a
bound register also hold code 1, because their source asks for it; 19,236
of the 19,489 words that load MADDR (98.7%) hold code 0. The alternate
layout follows the same rule. Of the 253 words that load MADDR with code
1 [research survey §16, finding 41], 34 load an I/O register number into
MADDR through a macro that turns checking off, and 86 are LOADA or LOADB
words with a don't-care address, for which the ALU passes 0 to MADDR
(*inference:* the memory-operand macros ask for no check there). The
remaining 133 are what is left over; *inference:* they ask for no check
in their source, as every source checked does, for example the
light-blinking routine [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/blinking.lisp`]. All 1,250 words at 50-1,299,
the dispatch table and its fill (section 4.5), hold code 0: the linker
builds them from two templates that hold the default, and the assembler's
rule never sees them. They load nothing, and their default ALU
instruction puts 0 on the ALU output (research survey §21, finding 7).
*Unknown:* whether the checkers flag the ALU output of a word that asks
for the check without loading an address. The drawing gates their errors
with BOUND-CHK alone (section 2.8), so if they do, every dispatch checks
address 0 against the windows (manual section 22, question 21).

**SRAM-W** (bit 71): code 0 reads the scratch RAM (or does nothing), code
1 writes it [rev-4-uwdefs].

### 3.11 Array fields and the nanoinstruction

**OP** (bits 82-87) holds two opcodes [rev-4-uwdefs]. The CM opcode,
CM-OP-SF (bits 82-84), goes to the processor chips; its numbering is the
one the Beta chip specification gives its three OP pins [BETA p. 7]:

| Code | Mnemonic | Cycle |
|---:|---|---|
| 0 | NOP | no operation |
| 1 | LOADA | load A: memory into the A and C latches, carry table |
| 2 | LOADB | load B: memory into the B latch, sum table, condition |
| 3 | STORE | store: result to memory and flag |
| 4 | READ | the selected chips return memory data |
| 5 | LOADI | load immediate (the assembler also calls it WRITE) |
| 6 | ROUTE | one router cycle |
| 7 | RUG | a move between latches and the chip's register block (also DEBUG) |

The SPRINT opcode, SPRINT-OP-SF (bits 85-87), goes to the floating-point
interface chips: 0 NOP, 1 SOP, 2 LBL, 3 LBH, 4 RUG, 5 ISOP; 6 and 7 are
not defined [rev-4-uwdefs]. Manual sections 6.2 and 14.4 describe SPRINT.

**Forming INSTR<15:0>.** The nanoinstruction is 16 bits plus a parity
bit. The 16 bits come from three microword literals, each optionally
combined with the Y-bus, and the board adds the parity bit
[rev-4-uwdefs]:

```text
  microword literal                   Y-bus bits       nanoinstruction
  FLAG<3:0>    (bits 72-75)  --XOR--  Y<3:0>    -->    INSTR<3:0>
  ALU-SF<7:0>  (bits 56-63)  --XOR--  Y<11:4>   -->    INSTR<11:4>
  PMODE<2:0>   (bits 76-78)  --XOR--  Y<14:12>  -->    INSTR<14:12>
  PMODE<3>     (bit 79)      --XOR--  Y<15>     -->    INSTR<15>
                                   (ROUTE: the odd flip-flop instead)
  parity of INSTR<15:0>  ----------------------------->  INSTR<16>

  The XOR applies only when ARG-INSTR (bit 109) is set; otherwise each
  literal passes unchanged.
```

- With **ARG-INSTR** set, each literal is XORed with the Y-bus bits at
  the same positions. The documentation gives the equations with XOR;
  the field's one-line summary says "Or" [rev-4-uwdefs]. The March 1987
  microcontroller definition has the same equations, with XOR defined in
  its legend, and no "Or" summary; one of its wish lists asks for a
  multiplexer under ARG-INSTR that passes either the PMODE literal or
  its XOR with an argument [DEF5 pp. 2, 7, 23]. *Inference (strong):*
  the equations are right and the summary is a later, loose addition.
  Both are TMC texts and the 1987 one is the earlier, so this explains
  the disagreement but does not settle it.
- **INSTR<15>** comes from the odd flip-flop whenever the documentation's
  condition "OP6" holds, whatever ARG-INSTR says [rev-4-uwdefs].
  *Inference,* supported by three sources but stated by none: OP6 means
  CM opcode 6, ROUTE. In ROUTE, bit 15 is the ODD field rather than PMODE
  [BETA p. 7]; the PAL that forms INSTR<15:12>, INSTR C, takes the odd
  flip-flop (ODD FLAG L) and the CM opcode (XOP<2:0>) as inputs and has
  an output named ROUTEOP L [SEQSCH sheet 31], its equations not drawn;
  and the March 1987 definition's table of CM opcodes gives 6 as ROUTE,
  with bit 15 the ODD flag [DEF5 p. 11]. ODD chooses the memory pins the
  router uses (below) [BETA pp. 7, 9]. The 1987 definition's own
  equation differs: it takes the odd flip-flop only when ARG-INSTR is
  also set and OP6 holds, and PMODE<3> alone when ARG-INSTR is clear
  [DEF5 p. 7]. The 1991 ROUTE words almost never set ARG-INSTR (research
  survey §21, finding 9), so under that form their bit 15 would almost
  never be the odd flip-flop. *Inference:* the equation changed after March 1987,
  and the 1991 microcode needs the documentation's form.
- **INSTR<16>** is even parity over INSTR<15:0> on every cycle but NOP
  [BETA p. 7]; parity generators on the sequencer board produce it, and
  ENC-FLD-A code 14 forces it wrong for testing [SEQSCH sheet 31;
  rev-4-uwdefs].

The XOR is how one routine serves many operations: the front end passes a
truth table or flag number as an argument, the microcode puts it on the
Y-bus, and a zero literal lets it through unchanged. CMIS instructions
take their LOADA, LOADB and STORE images as inline arguments in this way
[CMIS p. 14]. *Observation:* ARG-INSTR is set in 992 words of the primary
layout and 928 of the alternate.

**What the 16 instruction bits mean** to the Beta chip depends on the cycle
[BETA p. 7]. The 0 entries below are the bits BETA marks "must be 0". LOADI
and ROUTE use all 16 bits, NOP's bits are don't-care, and in a READ the
instruction pins are high-impedance, since a selected chip drives them [BETA
pp. 7-8]:

| Cycle | I3:0 (FLAG) | I11:4 (ALU-SF) | I14:12 (PMODE<2:0>) | I15 (PMODE<3>) |
|---|---|---|---|---|
| LOADA | I2:0 FLAGR, the flag read as the ALU's third input; I3 BSEL | ALUC, the carry truth table | 0 | PMODE |
| LOADB | I2:0 COND, the flag read into the condition latch; I3 INV, invert it | ALUS, the sum truth table | 0 | PMODE |
| STORE | I2:0 FLAGW, the flag written; I3 0 | I6:4 0; I7 EDGE; I11:8 CUBE | 0 | PMODE |
| READ | the chip drives the instruction pins | | | |
| LOADI | data, I15:0 | | | |
| ROUTE | CYCLE<3:0> | I5:4 CYCLE<5:4>; I7:6 CHECK; I11:8 XOR | SNARF | ODD |
| RUG | I0 read or write; I1 A or C latch; I2 NEWS; I3 0 | I8:4 register number; I11:9 0 | 0 | PMODE |

So the microword's ALU-SF is a truth table only in LOADA and LOADB. In a
STORE it carries EDGE and CUBE, in a ROUTE parts of CYCLE, CHECK and XOR,
and in a RUG the register number.

*Note:* the 1991 microcode does not keep the must-be-0 rule. In 73 literal
words of the 6.1.04 image (ARG-INSTR clear), 9 LOADA, 14 LOADB, 42 STORE and
8 RUG words, bits marked 0 are set: I13 or I14:13 in all of them, with I4 in
36 of the STOREs and I11:10 in the RUGs. Every one of the 73 also issues the
SPRINT operation SOP and asserts both write enables (research survey §19,
finding 1). *Inference:* the SPRINT chips take their controls from the same
16 instruction bits, and the bits set are SOP controls that the Beta cycle
of the word does not use. TMC's SOP, ISOP and SPRINT-RUG macros name the
FLAG, ALU and PMODE fields among their constants [ARC611
`mop/beta/f5300/sprint-macros`]; the 1991 macros that put a LOADA, LOADB or
STORE and an SOP in one word check the two instructions' fields for
collisions [ARC611 `mop/beta/f5300/combined-sprint-beta-macros`]; and 9,703
of the 9,746 words of the primary layout that issue SOP with CM opcode 0
carry instruction bits (research survey §19, finding 2). *Unknown:* whether
the Beta chips ignore bits marked 0.

The cycles do this [BETA pp. 4, 7-9]:

- **LOADA** latches the carry table, reads flag FLAGR into the F latch,
  and loads the A and C latches from memory. With BSEL set it also loads
  the B latch, from one of two buses: from the router's data bus when the
  Which-Dims-Send field of the chip's Cube-Control RUG register holds 19,
  the value used for routing, and otherwise from the cube-in latches,
  which hold bits received over the cube wires [BETA pp. 7, 16, 23].
- **LOADB** latches the sum table, loads the condition latch with flag
  COND XORed with INV, and loads the B latch from memory.
- **STORE**: where the condition latch is 1, the carry output is written to
  flag FLAGW and the sum output, permuted by the "flipper", is driven to
  memory; where it is 0, the C latch is written back and no flag changes.
  The chip latches as its global signal the NOR, over its 16 processors, of
  the carry output ANDed with the condition latch; the cycle text on p. 8
  shortens this to the NOR of the carries, and the status-register entry on
  p. 16 and the 1991 chip test include the condition [research survey §16].
  EDGE loads the chip's edge latch, and CUBE, XORed with a RUG register, its
  cube-select latch.
- **READ** changes no state; a selected chip drives its instruction pins
  with the unpermuted data read from memory.
- **LOADI** loads the C latch from memory and the A latch from the
  instruction pins, forces the sum table to pass A through, and sets the
  condition latch from the chip-select pin. *Inference:* processor i of
  a chip takes instruction bit i, so a LOADI and a STORE write a 16-bit
  pattern from the sequencer into the 16 processors of the selected
  chips. The 1991 routines that select one processor need that order:
  they pass a LOADI a single 1 at the processor's place within its chip,
  and the CMIS manual says the result sets that processor's context flag
  alone [ARC61 tape 2, cm-optional `cmis/uc/f6101/mi-read-write.lisp`;
  CMIS p. 20; research survey §30, finding 1]. No file of ARC611's
  run-time libraries, programs and microcode directories, or of tape 2's
  cm-optional tree, names them except where they are defined (research
  survey §30, finding 2). The CMIS manual's text puts the constant in
  the C latch as well [CMIS pp. 8, 19]; this document follows BETA
  (section 8.4).
- **ROUTE** performs one router cycle. ODD selects a half of the memory
  pins for each direction: with ODD 1, the RBP latch, which feeds the
  router, loads from pins 8-15, and pins 0-7 are driven from the RBO
  latch, which holds the router's output; with ODD 0 the two halves swap.
  A ROUTE always runs in parity mode [BETA pp. 8-9].
- **RUG** moves data between the A or C latch and the chip's register block
  ("the Rug"); further variants serve NEWS and the cube wires. The RUG
  registers, the flipper and the parity and ECC rules are specified on BETA
  pp. 15-18, 19-20 and 21-22. In the cycle definitions RUG-R-A reads a
  register into the A latch and drives memory from C, and RUG-R-C the
  reverse [BETA p. 9]. The sequence notes slip twice: they say RUG-R-A loads
  the C latch [BETA p. 12], and they recommend LOADI with RUG-W-A for a
  move, a pair that writes a RUG register and not memory [BETA p. 13];
  *inference:* RUG-R-A is meant, the sequence the same notes give for
  copying memory [BETA p. 12]. Combinations of the three operation bits
  other than the six named variants are reserved [BETA p. 10]. The 6.1.04
  image nevertheless issues one of them, write with the A latch and NEWS
  set, in 58 literal words, none of which asserts a write enable or issues a
  SPRINT operation; no literal word issues RUG-CUBE (research survey §19,
  finding 3).
- **PMODE**, in the cycles that have it, runs the memory access in parity
  mode instead of ECC mode. The RUG status register's Parity-p bit does
  the same for every cycle and is the only control in READ and LOADI,
  which have no PMODE bit; ROUTE always runs in parity mode [BETA pp. 7-9,
  16]. BETA's parity section names only Parity-p and ROUTE [BETA p. 21]
  (section 8.4).

**Truth tables.** Each table is 8 bits, indexed by 4A + 2B + F, where A
and B are the memory bits and F the flag: table bit n is the output for
index n [BETA pp. 4-5]. The specification's own example gives A AND B as
binary 11000000. Some tables follow from the rule:

| Function | Table |
|---|---|
| A | 0xF0 |
| B | 0xCC |
| F | 0xAA |
| A AND B | 0xC0 |
| A XOR B XOR F (sum of an add) | 0x96 |
| majority of A, B, F (carry of an add) | 0xE8 |
| constant 0 / 1 | 0x00 / 0xFF |

The 3-bit flag fields address eight flags: four general read/write flags,
Flag0 to Flag3, and four special ones. Two of the special flags are marked
not writable, with the effect of a write undefined, one strobes a request
latch when written and returns a grant signal when read, and one, Zero,
reads as 0 and ignores writes. By number: 0 to 3 are the general flags, 4
and 5 are the reserved ones, 6 is the router's request/grant flag, Com-E,
and 7 is Zero [BETA p. 5]. The 1991 software writes flags 4 and 5 all the
same, and no read of either is known (manual section 4.1). The 1991
definitions use the same numbering and name the general flags: 0 carry, 1
context, 2 test and 3 overflow, with 7 called zero or sink [ARC61 tape 2,
cm-optional `defs/beta/f6101/chip-specification.sbin4`; research survey
§16]. So the four CMIS flags TEST, OVERFLOW, CARRY and CONTEXT are flags 2,
3, 0 and 1, and its ZERO or SINK is flag 7 (manual section 4.1).

**Floating-point instruction.** The FP field of the literal (FP-S-SF with
LIT-VERT 4, FP-D-SF with LIT-VERT 5) is XORed with Y-bus bits 23:0 when
**FPARG-INSTR** (bit 90) is set, and **STATIC-FPARG-INSTR** (bit 89) makes
the FP static bits 8:0 come from "the top" of the Y-bus [rev-4-uwdefs].
The floating-point register and multiplexer have their own sheet
[SEQSCH sheet 32].

**WE-CNTL** (bits 80-81) drives the memory write enables WE HI and WE LO
[rev-4-uwdefs]:

| Code | Mnemonic | Write enables |
|---:|---|---|
| 0 | NOP | neither |
| 1 | HI-LO | both halves |
| 2 | LO-ON-ODD | WE HI on even cycles and WE LO on odd cycles, by the odd flip-flop |
| 3 | | not defined |

*Observation:* 3,943 of the 3,945 STORE words of the primary layout set code
1, and 294 of the 298 ROUTE words code 2; the 2,084 words with CM opcode 0
that set code 1 all issue a SPRINT operation, SOP, ISOP or SPRINT RUG
(research survey §19, finding 5). *Inference:* WE LO enables memory pins 0-7
and WE HI pins 8-15 of every chip, the halves a ROUTE's ODD bit chooses
between [BETA p. 9] (manual section 4.3).

**CUBE-CNTL-SF** (LIT<23:21>, bits 53-55, with LIT-VERT 1-4) drives the
hypercube wires [rev-4-uwdefs]:

| Code | Mnemonic | Action |
|---:|---|---|
| 0 | NOP | none |
| 1 | SENDREVEN | the even chips send |
| 2 | SENDREVEN-LATCHRODD | even chips send, odd chips latch |
| 3 | SENDRODD-LATCHREVEN | odd chips send, even chips latch |
| 4 | SENDRODD | the odd chips send |
| 5 | SENDREVEN-LATCHREVEN | even chips send and latch |
| 6 | SENDRODD-LATCHRODD | odd chips send and latch |
| 7 | LATCHRBOTH | all chips latch |

The Beta chip's SENDR and LATCHR pins act independently of the cycle
except in ROUTE and the RUG cube and NEWS cycles [BETA p. 7]; their use
is specified on BETA pp. 23-25. Each chip has one of each, so even and
odd name groups of chips; *inference:* the chips with even and odd
address parity (manual section 7.1). The NEWS microcode sends each bit
slice as a loop of send-and-latch words under code 2, a send-only word
under code 1, the same loop under code 3 and a send-only word under code
4, and each chip
computes its own wires so that neighbours along an axis meet on one
(manual section 7.1) [research survey §30, findings 3, 4].
*Observation:* in the 6.1.04 image codes 1 to 4 each occur in 49 to 56
routines; codes 5 and 6 only in SENDR-LATCHR-SELF, a diagnostic
macroinstruction documented as making a chip send to itself; and code 7
only in framebuffer and I/O reads [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-news-router.lisp`; research survey
§30, finding 7].

**IO-CNTL-SF** (LIT<20:18>, bits 50-52, with LIT-VERT 2-3) drives the I/O
boards: 0 none, 1 read an I/O board register, 2 write one, 3 read block
A, 4 write block A, 5 read block B, 6 write block B; 7 is reserved
[rev-4-uwdefs].

### 3.12 Parity, breakpoint and spare bits

**ODD-PARITY** (bit 88) makes the parity of the whole 128-bit word odd
[rev-4-uwdefs]. Every one of the 79,031 microwords in the image's pool
has odd parity [research survey §6]. Tools that patch a microword fix the
bit: the linker after writing a resolved address into the literal
[ARC61 tape 2, cm-optional `uc-assembler/beta/minimal/f6101/cm-link.lisp`],
and the host loader after rewriting address 13 [ARC611
`etc.sun4/coldboot-paris`, static analysis]. The board checks the parity
of the pipeline register and reports a bad microword to the trap logic
[SEQSCH sheets 22, 28].

**BREAKPOINT** (bit 70) holds the sequencer until the host sets the
"continue" bit, bit 5 of UCSR0 [rev-4-uwdefs]. *Observation:* no word of
the image sets it.

**Spare bits.** The assembler defines nine spares, WCS-SP-1 to WCS-SP-9,
and documents them as unused [rev-4-uwdefs]. In the image [research
survey §13]:

- **WCS-SP-1, bit 110**, is set in 24,099 of the 60,812 words of the primary
  layout: in 13,295 of the 14,040 words that issue a processor-chip opcode,
  in 10,804 of the 11,239 that issue only a SPRINT opcode, and in no other
  word. It is the assembler's mark of a computed cycle length. ASM-PHASE-2
  sets it on exactly the words whose CLK-CNTL it filled in from the
  cycle-length rule: those with a nonzero OP whose source does not name
  CLK-CNTL (section 3.8). The CM-200 post-link pass that shortens writes
  from 7 to 6 ticks changes only words that carry it [ARC611
  `cm-optional/uc-assembler/beta/f6101/cm-asm.sbin4`; research survey §16].
  Diagnostic microcode also sets it by hand [ARC61 tape 2, cm-optional
  `diagnostics/ucode/beta/f6101/uc-alu-function-ucode.lisp`]. On the
  1987 board the bit is latched as WCS SP<1> [SEQSCH sheet 27] and reaches
  only the control-store parity tree [SEQSCH sheet 28], and the spare line
  to the processor boards, UCMATSP<1>, is driven from a constant [SEQSCH
  sheets 35, 36]; a visual pass over every sheet found no other use
  [research survey §16]. *Inference:* the sequencer ignores the bit.
  *Unknown:* whether a later board reads it.
- **WCS-SP-3, -4 and -5, bits 118, 119 and 123**, are set in 18 words,
  three in each of the six dispatch cycles (section 4.4): spare 3 on the
  word that loads the dispatch register, spare 4 on the word that calls
  through it, and spare 5 on a later word of the cycle. The microcode
  source marks those words with the spares [ARC61 tape 2, cm-optional
  `paris/hardware/common/f6101/common-ucode-uc.lisp`]. *Inference:* they
  are triggers for test equipment. The March 1987 microcontroller
  definition's hardware wish list asks for such a bit, a "mark" bit in
  the microword as a hardware trigger for testing and for the
  performance monitor [DEF5 p. 21]. TMC's software calls other spares
  triggers: its control-store utilities set and clear triggers 0 to 2 on
  three spare bits, and 40 clock-loop routines of its diagnostic
  microcode, scope loops for the clock system, are documented as
  triggering on WCS-SP-9 [ARC61 tape 2, cm-optional
  `hardware/sequencer/f5301/control-store-utilities.sbin4`,
  `diagnostics/ucode/beta/f6101/uc-loopback-ucode.lisp`; research survey
  §30, finding 11].
- **WCS-SP-6, bit 124**, is set in 25 words, exactly the 25 whose 20-bit
  literal is 0xFF00. The min-mic expander of ALU-SIMP sets it, with a 20-bit
  literal, whenever an ALU constant lies from 64000 to 65534 [ARC611
  `cm-optional/min-mic/f6102/macros.sbin4`; research survey §16]. 64000 is
  the base of the system's scratch area in processor memory in the
  definitions of December 1988, so the window is the scratch addresses
  below 65535 [ARC61 tape 2, cm-optional
  `defs/beta/f6101/lc-constant.lisp`]. *Note:* the April 1990 definitions
  start that area at 65,536 by default and keep a second microcode
  scratch area below 1,536, the bound the 6.1.04 cold boot sets (manual
  section 16.4) [ARC61 tape 2, cm-optional `defs/beta/f6101/constant.lisp`].
  None of the 25 words is an address:
  24 load a flipper setting that happens to equal 0xFF00 into the processor
  chips, and one loads 0xFF00 into a register, by their source. Apart from
  the field definitions and this expander, no recovered file names the bit,
  the assembler's last phase and the post-link passes do not test it, and on
  the 1987 board it reaches only the parity tree [SEQSCH sheets 27, 28;
  research survey §16]. *Inference:* the bit marks a literal that looks like
  a scratch address so that some consumer can tell the two apart. Yet
  nothing found reads it: not the microcode, whose views of microword
  fields on the D-bus cannot carry it, nor the code of the C and Lisp
  runtimes that handles microwords, which loads, verifies and prints
  whole words, and patches fields and recomputes parity [research survey
  §30, findings 8-10]. *Unknown:*
  whether a later board reads it.
- **WCS-SP-9, bit 127**, is set in one word, in the
  light-blinking routine `BLINK-LIGHTS-WITH-SYNCH`, whose source sets it
  once [ARC61 tape 2, cm-optional
  `paris/hardware/common/f6101/blinking.lisp`; ARC611
  `microcode-cm2/paris-ucode.mis`]. It is the spare the clock-loop
  diagnostics trigger on (above).
- *Observation:* WCS-SP-2, -7 and -8 are set in no word.

**Bit 89.** The 1991 assembler defines bit 89 as STATIC-FPARG-INSTR
[rev-4-uwdefs], but the 1987 board latches it as a spare, WCS SP<0>
[SEQSCH sheet 27], and the February 1989 field list still calls it a spare
[ARC61 tape 2, cm-optional `hardware/beta/f5300/ucc-defs`]. The function is
a later engineering change (ECO) to the sequencer, and the microcode tests
for it at run time. In the source, the test routine
TEST-MICRO-FOR-STATIC-MSH-ECO has two microinstructions, both with the bit
set: the first loads the FP static field, and the second subtracts the
expected value from the D-bus source OP and writes the difference to the
output FIFO. *Observation:* they are the image's only 2 words with the bit.
The host routine `test-micro-for-static-eco` reports the ECO present when
the FIFO word is zero, as the test routine's source comment says; its
documentation string states the opposite and is wrong [ARC61 tape 2,
cm-optional `paris/hardware/random/f6102/hodgepodge-uc.lisp` and
`hodgepodge.lisp`; research survey §16]. The host routine's comment ties the
feature to CM3 machines, and CMIS uses the bit only in its :SEQ-CM3
configuration [ARC61 tape 2, cm-optional
`cmis/uc/f6101/assemble-ucode.lisp`]. *Inference:* the ECO was made between
1989 and 1991. ARC611's `coldboot-paris` runs the test after loading
microcode and, when the result disagrees with what it loaded, reloads from
the CM-200 microcode directory after a positive result and from the CM-2
directory after a negative one; its warning calls a machine that passes the
test one with a CM200 sequencer [ARC611 `etc.sun4/coldboot-paris`, static analysis
and strings; research survey §16]. *Inference:* "CM3" is TMC's name for the
CM-200, and the ECO is present on CM-200 sequencers and absent from CM-2
ones.

### 3.13 Synthetic examples

The words below are **synthetic**: built for this document from the
field definitions, decoded back with the research tools to check them,
and not taken from the image. Each is written as its four 32-bit words,
word 3 first. Fields not mentioned hold their defaults (section 3.3).

The words show the fields alone; they are not what the assembler would emit
for the same source. The assembler finishes every word with two rules of its
own [ARC611 `cm-optional/uc-assembler/beta/f6101/cm-asm.sbin4`,
ASM-PHASE-2]. It sets BOUND-CHK to NO-BOUNDS in a word with LD-MADDR 0
(section 3.10), so it would emit S1 and S3 with bit 108 set. In a word
with a nonzero OP whose source does not name CLK-CNTL, it writes the
computed cycle length and sets WCS-SP-1 (sections 3.8 and 3.12), so it would
emit S2 and S4 with bit 110 set. Either change also flips ODD-PARITY.

**S1. All field defaults.** `0000000e 01000000 00000000 01000264`

Word 0 is 0x01000264: DP-SOURCE ZA (4), DP-ALU AND (4), DP-DESTINATION
NOP (9), DBUS-SRC-SEL IFIFO (1). Word 3 is SEQ-I CONT (14). These fields
contribute eight 1 bits, so ODD-PARITY, bit 24 of word 2, is set to make
the total odd. The word does nothing and continues. The assembler would
emit it with NO-BOUNDS set and ODD-PARITY clear:
`0000100e 00000000 00000000 01000264`.

**S2. LOADB with post-increment.**
`0000000e 01080019 96000000 01228e84`

- ALU: DP-SOURCE ZA, DP-ALU ADD, DP-CN 1, DP-A = DP-B = 17,
  DP-DESTINATION RAMA. Register 17 becomes R17 + 1, and the ALU output
  carries the old R17.
- LD-MADDR 3 loads MADDR with that old value.
- LIT-VERT 1, ALU-SF 0x96 (the sum table of an add), CM-OP LOADB, FLAG 0
  (condition flag 0, not inverted). The nanoinstruction is
  INSTR<15:0> = 0x0960, whose parity bit INSTR<16> is 0.
- SEQ-I CONT; ODD-PARITY set.

**S3. Wait for the input FIFO**, at an arbitrary address L.
`00000003 5p000003 0000LLLL 01000264`, where LLLL is L in hexadecimal
and p is 8 or 9 (below).

SEQ-I CJP, BR-CNTL 5 (input FIFO holds a word), INVT-BR 1, LIT-VERT 3,
NA-SF L. While the FIFO is empty the inverted condition is true, the
test passes and the word jumps to itself; once a word arrives it
continues. The fields other than NA-SF and ODD-PARITY have twelve 1
bits, so ODD-PARITY, bit 24 of word 2, is set (p = 9) exactly when L
has an even number of 1 bits, and clear (p = 8) when it has an odd
number.

**S4. LOADA without increment.**
`0000000e 01040019 e8000000 0100825c`

DP-SOURCE ZA, DP-ALU OR, DP-A 16, DP-DESTINATION NOP: the ALU output is
R16, and LD-MADDR 3 puts it in MADDR. LIT-VERT 1, ALU-SF 0xE8 (the carry
table of an add), CM-OP LOADA, FLAG 0 (read flag 0, BSEL 0).

**A synthetic bit-serial add loop.** R16 holds the address of the low bit of
operand A, R17 that of operand B, and the operands are n bits long. The
carry flag is flag 0, and the condition is the context flag, flag 1 (section
3.11). The loop occupies four consecutive words starting at an arbitrary
address L.

| Address | Sequencer | ALU and MADDR | Nanoinstruction | Ticks |
|---|---|---|---|---:|
| L | PUSH with the test forced to pass (BR-CNTL 0, INVT-BR 1); LIT-VERT 3, COUNT-SF n - 1 | | NOP | 4 |
| L + 1 | CONT | as S2: MADDR gets R17, R17 + 1 | LOADB, FLAG = the condition flag, ALU-SF 0x96 | 4 |
| L + 2 | CONT | as S4: MADDR gets R16 | LOADA, FLAG = the carry flag, ALU-SF 0xE8 | 4 |
| L + 3 | RFCT | MADDR gets R16, R16 + 1 | STORE, FLAG = the carry flag, ALU-SF 0 (EDGE and CUBE 0), WE-CNTL 1 | 7 |

The PUSH puts L + 1 on the stack and loads the counter with n - 1. At
L + 3, RFCT jumps back to the top of the stack and decrements the
counter while it is not 0, and pops and continues when it is, so by the
counter rule the body runs n times (section 2.2). Each pass costs 4 + 4 +
7 = 15 ticks. The STORE writes back to the A address, so a processor
whose condition is false rewrites the A bit it read and keeps its state
(manual section 4.2).

**How long a bit takes.** A tick is one period of the sequencer's
high-speed clock (section 3.8). The assembler's cycle-length rule gives
LOADA and LOADB 4 ticks and a STORE 7 [ARC611
`uc-assembler/beta/f6101/compute-length-of-cycle`; research survey §13],
and the image mostly follows it. *Observation:* among the words that
issue no SPRINT operation, 3,727 of the 3,851 LOADA words last 4 ticks
(60 last 8 and 64 last 10), 3,474 of the 3,781 LOADB words last 4 (263
last 6 and 44 last 8), and 3,502 of the 3,903 STORE words last 7 (127
last 4, 208 last 6, 2 last 8 and 64 last 11). The 15 ticks of a pass
assume that no access opens a new DRAM page; a page fault lengthens the
cycle (section 2.8). Manual section
[9.1](cm2-manual.md#91-clocks) converts ticks to time and compares the
result with the published cost of a bit-serial add.

---

## 4. Sequencing

This section shows how the fields of section 3 make control flow: plain
sequences, jumps, calls and loops; computed branches; the dispatch loop
that turns FIFO words into routine calls; traps; and the start after a
reset.

### 4.1 Straight lines, jumps, calls and returns

- **Continue.** CONT issues the micro-PC, so the next word is the one
  after. Most words do this (section 2.2).
- **Jump.** A word jumps to an address in its literal by selecting
  LIT-VERT 3, putting the address in NA-SF and leaving BR-BUS-SRC-SEL at
  0. JMAP jumps unconditionally; CJP jumps if its test passes, and with
  BR-CNTL 0 and INVT-BR set its test always passes. The dispatch-table
  entries are JMAP words (section 4.5).
- **Call and return.** CJS pushes the address of the next word and
  jumps; CRTN pops that address and returns to it. Both are conditional,
  so "call if" and "return if" cost no extra word.
- **Stack depth.** Calls, PUSH-based loops and LOOP share the one 33-word
  stack (section 2.2). A push onto a full stack overwrites the top entry
  [IDT410 p. 5], and the board latches stack full as an error [SEQSCH
  sheets 21-22]. *Inference:* the microcode keeps calls and loops nested
  no deeper than 33 entries.

### 4.2 Loops

The register/counter and the stack give three kinds of loop [IDT410
pp. 5-8]:

- **Counted loop over a block.** PUSH (or LDCT followed by a PUSH)
  stores the address of the loop's first word and loads the counter; the
  last word of the body is RFCT, which jumps back to the stored address
  while the counter is not 0 and otherwise pops and falls out. The
  synthetic add loop of section 3.13 is this kind.
- **Counted loop on one target.** RPCT jumps to the address on the
  branch-address bus while the counter is not 0. A word that names its
  own address repeats itself.
- **Loop until a condition.** LOOP ends a loop whose start is on the
  stack: it pops and falls out when its test passes and jumps back
  otherwise. TWB combines both ends: it leaves when the condition passes
  or the counter runs out, whichever comes first.

A loop count of N gives N + 1 passes (section 2.2). The counter is loaded
from the branch-address bus [IDT410 pp. 5-8]: from COUNT-SF in the
literal (LIT-VERT 3), or from the dispatch register when the word
selects it [SEQSCH sheet 21], which is how a count computed at run time
reaches the counter. The microcode source does this in 90 places, an
LDCT or PUSH that names the dispatch register [ARC61 tape 2,
cm-optional, the Paris, CMIS and IMP microcode]. *Observation:* in the
6.1.04 image 2,369 words of the primary layout (2,812 of the alternate)
load the counter from the dispatch register, in 1,655 routines (2,000).
For 1,041 (995) of those loads the nearest earlier load of the register
in the same routine, followed in a straight line, is a register minus
1, and for 16 (16) a scratch-RAM word minus 1; *inference:* those are
counts N for N + 1 passes [research survey §71, findings 2 and 4].

### 4.3 Computed branches: the dispatch register

The microword's literal holds only fixed addresses. A branch to an
address computed at run time goes through the **dispatch register**: a
word loads it from the Y-bus (YBUS-DEST-SEL code 5), and a later word
sets BR-BUS-SRC-SEL to 1 so that the register, not the literal, drives
the branch-address bus [rev-4-uwdefs; SEQSCH sheet 21]. Any sequencer
instruction that takes its address from D can then use it: a jump, a
call, or a counter load.

*Observation:* in the reachable code of the primary layout 2,196 transfers
take their target from the dispatch register (2,482 in the alternate
layout), and 5 take it from the counter register through JSRP or JRP;
the decoder counts these because their targets exist only at run time
(research survey §13 describes the method).

*Observation:* over every mapped word of the 6.1.04 image, the uses are
these, for the primary layout with the alternate's counts in brackets
[research survey §71, findings 1-3]:

- **Starting a front-end macroinstruction.** Only the six dispatch
  cycles load the register from input-FIFO bits 31:20, and their six
  calls through it are the words WCS-SP-4 marks (sections 3.12, 4.4).
- **IMP steps.** EXECUTE-IMP's 16 calls, and 2,231 (2,492) closing
  jumps at the ends of IMP and CMIS routines, each in a word that loads
  the next step's entry: the fast return of manual section 13.2.
- **Calls through computed addresses.** IMP-CALL-PARIS calls the older
  routine an IMP step names; PHYSICAL-CALL-16-BIT-ADDRESS, a front-end
  macroinstruction, calls the address in its first FIFO word's
  argument; SPRINT-SEND-DRIVER calls addresses held in two registers.
- **Jump tables and computed jumps.** 5 (8) jump tables index from a
  literal base, and a few CMIS routines jump to literal-loaded
  continuations or into unrolled code; the alternate layout's stencil
  routines add 29 such transfers.
- **Loop counts.** 2,369 (2,812) counter loads (section 4.2).

No word in the trap vectors, the fixed low addresses or the dispatch
table uses the register. So a trace of every branch through the
dispatch register sees far more than one entry per macroinstruction.
*Inference*, for a run: the six WCS-SP-4 calls alone give exactly one
entry per front-end macroinstruction, since each first FIFO word is
taken by one of them and no other word loads the register from the
input FIFO's code field; this rests on the decoded words, not on a
trace [research survey §71, finding 5]. These counts cover unreachable
words too, and are not reconciled with the reachable-code counts above.

### 4.4 The fixed low addresses and the dispatch cycle

The symbol file names a routine `MACROINSTRUCTION-DISPATCH-12-20` at
addresses 0-19 [ARC611 `microcode-cm2/paris-ucode.mis`]. The name
describes the mechanism: dispatch on bits 31:20 of the FIFO word. In the
decoded image these addresses do the following [research survey §13; the
microcode source is ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`]:

- address 0 does nothing; 1 loads 0xFFFF into register 63; 2 jumps to a
  setup sequence at 6-12, which ends in a loop instruction; 3 holds the
  microcode version as an inert literal;
- address 13 jumps to one of 14-19;
- addresses 14-19 each jump to one variant of the **dispatch cycle**.

The six variants are routines of their own; the symbol file names them
and gives them the dispatch codes 51-56 [ARC611
`microcode-cm2/paris-ucode.mis`]. On entry each one pops the sequencer
stack and sets the page mode to normal; each then runs the wait, call
and return steps described below. They differ as follows
[`common-ucode-uc.lisp`]:

| Reached from | What the variant adds |
|---:|---|
| 14 | on entry it zeroes the register that marks the idle timer as running, which is also the high half of the 64-bit idle total of row 19 |
| 15 | as 14, and each pass of the wait loop that finds no word calls a routine that blinks the front-panel lights |
| 16 | nothing; it leaves the idle-timer register as it is. The symbol file names it the diagnostic cycle |
| 17 | as 14, and after each routine returns it calls the register check described below |
| 18 | as 15 and 17 together, with a different blinking routine, and a check of register 0 before the full check |
| 19 | on entry it marks the idle timer as running by setting bit 9 of that register; while it waits it reads the performance counter before and after the wait and adds the difference to a 64-bit idle total |

Every variant forces a synchronization with the Nexus clock (SYNC-CNTL)
on each pass of its wait loop. The register check copies each register
in turn to register 0, shifts it out through the shift register onto
the global path and back, and forces a trap if the value that returns
differs; the source places it among routines that check the
synchronization of configurations with more than one sequencer
[`common-ucode-uc.lisp`].

In the image address 13 jumps to 16, so the sequencer runs the
diagnostic cycle [research survey §13]. The host loader can rewrite
address 13 to reach 14-18 instead (section 6).

Each variant works the same way; the diagnostic cycle, functionally
[research survey §13]:

1. **Wait.** A two-word loop runs until a word arrives. One word calls a
   routine, `HANDLE-FIFO-DRAIN`, when the host's time-sharing request is
   set (condition 14). The other loads the dispatch register with
   input-FIFO bits 31:20 (D-bus source IFIFO-UPPER, the ALU passing D
   through, Y-bus destination DISPATCH) and jumps back while the input
   FIFO is empty. The dispatch register is loaded on every pass, so when
   a word arrives it already holds that word's dispatch code.
2. **Call.** Two words later a call, unconditional by BR-CNTL 0 inverted,
   takes its address from the dispatch register (BR-BUS-SRC-SEL 1), and
   the same word pops the input FIFO. *Observation:* the same word also
   masks the FIFO word with register 40, which the setup loads with
   0xFFFFF, and writes the result to register 1, so the routine finds the
   20-bit argument of the first FIFO word in register 1. Register 1 is
   the IMP model's %A1 (manual section 13.3), so every front-end
   macroinstruction overwrites %A1; manual section 13.5 gives what that
   means for running an IMP.
3. **Return.** When the routine returns, the cycle jumps back to its
   wait loop.

**The argument mask.** Register 40 is the source's MASK-20-BIT. The
first word of the setup sequence that a start runs before its first
dispatch cycle loads it with 0xFFFFF; in the source that word carries
the label DISPATCH-CYCLE, although it belongs to no dispatch cycle
[ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`,
MACROINSTRUCTION-DISPATCH-12-20]. Each dispatch cycle reads the mask in
its call word, `(AND MASK-20-bit IFIFO)` into register 1, and none
loads it [same file, DIAG-DISPATCH-CYCLE-12-20 and the other cycles].
The routine RESET-2901-REGISTERS clears registers 0 to 63 and Q, one
word each, and then reloads only register 63 (0xFFFF, the source's
MASK-FFFF) and register 62 (the source's global sink pointer) [same
file, RESET-2901-REGISTERS]. *Observation:* in both layouts, outside the
setup sequence and RESET-2901-REGISTERS only three IMP routines, which
load the IMP register %R40, write register 40 [research survey §45,
finding 1]. So after RESET-2901-REGISTERS the call word writes 0 to
register 1 whatever bits 19:0 of the first FIFO word hold, and every
routine finds 0 as its first argument until register 40 is loaded
again: by a start from address 0, which runs the setup sequence, or by
one of the three IMP routines. IMP-RECEIVE-%R40, for one, takes the
whole second word into the register (manual section 13.5). Cold boot
issues none of the three, so in cold boot the mask returns only with a
start. Later words are masked only where a
routine masks them: most routines AND some of their later words with
register 40 too, which then read as 0 as well, while words a routine
reads unmasked arrive whole. The source masks a later word explicitly
in WRITE-RUG [`common-ucode-uc.lisp`], in the B address of
PHYSICAL-EXECUTE-LOAD-LOAD-STORE [same directory,
`execute-nano-instr.lisp`] and in COPY-ECC-TO-PARITY-1 [same directory,
`memory-test-utils.lisp`]; in the decoded image 559 routines of the
primary layout and 499 of the alternate mask an input-FIFO word other
than through a dispatch cycle [research survey §45, finding 3]. Cold boot
runs in this state from step 3 to the end of step 4 (manual section
16.4).

*Observation:* the timer loop also dispatches through the dispatch
register. Every variant writes 1 to the time-sharing register before it
waits and 0 once a word arrives; the driver calls state 1 idle, and the
source's comments call it the "in-dispatch" bit (section 2.10). The 0
comes from the Y-bus, in the word the wait falls through to: there the
ALU computes 0 while the D-bus carries the head word that has just
arrived [research survey §27, finding 5].

### 4.5 The dispatch table

The **dispatch table** fills addresses 50-1,299, 1,250 words, one per
code in that range [ARC61 tape 2, cm-optional
`defs/beta/f6101/lc-constant.lisp`; research survey §16, finding 39];
the codes in use run from 51 to 1,155 [research survey §13]. Each entry
for a code in use is a jump: *observation:* a JMAP
with the target in NA-SF. The entries are one template that differs only
in its next-address field and its parity bit [research survey §13].

- The entry for a code jumps to the first address of the routine with
  that code, in the layout loaded (section 5). The primary layout has
  1,064 such jumps, the alternate 998.
- Where the layout lacks the routine, the entry forces a trap instead: 5
  entries in the primary layout, 71 in the alternate.
- The 36 slots between 51 and 1,155 that no routine claims also trap,
  as do address 50 and addresses 1,156-1,299, the rest of the table.

[research survey §13]. *Observation:* a trap entry is a CONT word with
ENC-FLD-A 13, FORCE-TRAP. The same word fills address 50 and addresses
1,156-1,299 in both layouts. The words between the fixed low addresses
(section 4.4) and the dispatch table are unused.

So a macroinstruction reaches its routine in two transfers: the call
through the dispatch register to the table entry, and the entry's jump to
the routine. The call's return address is the dispatch cycle's, so the
routine's final return goes straight back to the dispatch cycle.

The symbol file's first routine is `IF-TO-OF-FOREVER`, which starts
right after the dispatch table, and an "initial code location" entry is
an empty range at the same address [ARC611
`microcode-cm2/paris-ucode.mis`]. *Inference:* the
entry marks where routine code begins, after the fixed low addresses and
the dispatch table, not where execution starts.

The microcode source defines IF-TO-OF-FOREVER as a copy loop: a wait
until the input FIFO holds a word, then one microword that reads the
head word onto the D-bus, passes it through the bypass to the output
FIFO as a whole word, pops the input FIFO and jumps back to the wait
[ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`]. *Observation:* the
routine's two decoded words have those fields in both layouts, and
the routine has a dispatch code of its own as well as trap vector 6
(section 4.7) [research survey §28, finding 3]. The loop never tests for
room in the output FIFO; section 2.10 says what is known of a write to a
full one.

### 4.6 From a FIFO word to a routine

A worked example: a host loader command that issues one LOADI. Its first
FIFO word carries the routine's dispatch code in bits 31:20 and a memory
address in bits 19:0 [ARC611 `etc.sun4/coldboot-paris`, static analysis];
the symbol file gives the code and the routine's first address (section
7). Below, C stands for the code, between 51 and 1,155, and R for the
routine's first address; the memory address 0x01234 is made up.

```text
  host writes C * 2^20 + 0x01234 to the FIFO register
     bits 31:20 = C (dispatch code)     bits 19:0 = 0x01234 (argument)

  dispatch cycle, wait loop:  dispatch register <- IFIFO bits 31:20 = C
                              input FIFO no longer empty: fall through
  dispatch cycle, call word:  call through the dispatch register -> C
                              pop the input FIFO; register 1 <- 0x01234
  address C (table entry):    JMAP R
  R (the LOADI routine):      waits for the second FIFO word
  R + 1:                      chip select <- that word (not popped)
  R + 2:                      pops it, MADDR <- 0x01234, issues the
                              LOADI with the word's data, returns
  dispatch cycle:             back to the wait loop
```

The host follows the first word with one word packing two 16-bit arguments,
the chip select in bits 15:0 and the data in bits 31:16 [ARC61 tape 2,
cm-optional `paris/hardware/common/f6101/common-entrypoints.lisp` and
`execute-nano-instr.lisp`; research survey §16]. The routine is three
microwords [ARC611 `microcode-cm2/paris-ucode.mis`]. The first waits until
that word is in the input FIFO. The second copies it to the chip-select
register without popping it (reading the FIFO head does not pop it, section
2.10). The third pops it, swaps its halves and XORs it into the
nanoinstruction through ARG-INSTR, so the LOADI carries the data; the same
word loads MADDR from register 1, issues the LOADI and returns to the
dispatch cycle [`execute-nano-instr.lisp`]. Manual section 12.1 gives the
general argument convention. Sections 3.11 and 2.5 explain what the LOADI
does in the array and how its address reaches it.

### 4.7 Traps

A **trap** forces the sequencer to a fixed address, a **trap vector**,
instead of the next address the microword asked for. The microcode
source places eight vectors at 0xFFF0-0xFFF7 [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`; research survey §13],
and the sequencer diagnostics show what raises each one and what gates it
[ARC61 tape 2, cm-optional `diagnostics/ucode/beta/f6101/basic-ucode.lisp`
and `diagnostics/microcontroller/f6100/uc-traps.sbin4`; research survey
§16]:

| Vector | Address | Raised by | Gated by the trap enable and the error mask | Code there |
|---:|---|---|---|---|
| 0 | 0xFFF0 | the Nexus's error line NEXUS ERROR: microword and scratch-RAM parity errors; *inference:* the Nexus composite error, so every other error of status register 1 as well | yes, for the two parity errors | loops on itself |
| 1, 2 | 0xFFF1, 0xFFF2 | reserved | | loop on themselves |
| 3 | 0xFFF3 | the microword's forced trap, ENC-FLD-A FORCE-TRAP (section 3.9) | no (*inference, strong*) | loops on itself |
| 4 | 0xFFF4 | host request 4 | no | an idle loop with traps enabled |
| 5 | 0xFFF5 | host request 5 | no | resumes dispatch through the diagnostic cycle |
| 6 | 0xFFF6 | host request 6 | no | jumps to the FIFO loop-back routine `IF-TO-OF-FOREVER` |
| 7 | 0xFFF7 | host request 7 | no | jumps to the register-dump routine |

- **Host traps.** The host requests trap n, 4 to 7, by writing n to
  UCSR0 bits 12:10, a write-only field (section 6). The diagnostic forces
  each of the four with the sequencer error mask (UCSR0 bit 6) set and
  clear, and with traps enabled and disabled, and expects every one to be
  taken.
- **Parity traps.** A forced microword parity error and a forced
  scratch-RAM parity error each leave the sequencer at 0xFFF0, but only
  with the mask clear and traps enabled; with the mask set or after
  ENC-FLD-A TRAP-DISABLE the diagnostic expects no trap.
- **The forced trap.** After FORCE-TRAP the diagnostic expects the
  sequencer at 0xFFF3, and it expects the trap taken in all three
  configurations it tries: mask clear and traps enabled, mask set, and
  traps disabled. Its documentation string says the opposite, that the
  mask or the disable stops it. *Inference (strong):* FORCE-TRAP is not
  gated, and the string was copied from the parity test.

**The trap address** has 18 bits. A trap sets micro-address bits 17:4 to
ones and bits 3:0 to the vector number: the host-trap diagnostic sets a
breakpoint at 0x3FFF0 + n and reads that address back from the saved
micro-address. The control store ignores bits 17:16 (section 2.4), so
the word fetched is the one at 0xFFF0 + n. The next literal branch
reloads bits 17:16 from the literal: after a forced trap, the vector-3
word's jump to itself leaves the micro-address at 0xFFF3, not 0x3FFF3
[`uc-traps.sbin4`; research survey §16].

Where the diagnostic's breakpoint lands follows from how the host writes
the control store. The diagnostic sets the breakpoint with a utility that
stops the sequencer, writes the address to UCCSA, reads the microword
through UCCSD, sets BREAKPOINT and the parity bit to match, and writes the
word back, with no mask on the address [ARC61 tape 2, cm-optional
`hardware/sequencer/f5301/control-store-utilities.sbin4`,
`control-store.sbin4`, static analysis]. The address register drives all
18 micro-address lines from the host's data bus [SEQSCH sheet 7].
*Inference:* the store again uses only bits 15:0, so the breakpoint is set
in the word at 0xFFF0 + n, the one the trap fetches.

**What the host learns.** Each of the three errors the diagnostics test with
the error mask clear, the forced trap, a microword parity error and a
scratch-RAM parity error, sets its own bit of status register 1, the summary
bit 0 and bit 31, and the bits stay set until the host clears the errors
[`uc-traps.sbin4`; manual section 8.5]. The register definitions name bit 31
the Nexus composite error [ARC61 tape 2, cm-optional
`hardware/beta/f5300/ucc-defs.sbin4`], and on the board it is the net NEXUS
EXPTN [SEQSCH sheet 5]. Vector 0's source is the TRAP PAL input NEXUS ERROR
[SEQSCH sheet 22], a separate line from the Nexus; the two lines end on
neighbouring terminator packs, U54 and U55 [SEQSCH sheet 38]. *Inference:*
NEXUS ERROR also carries the composite error, so every error that sets bit
31 raises vector 0; and every other error sets bits 0 and 31 as well. The
sequencer also saves the micro-address and the microword of the faulting
word; the host reads them with UCSR0 bit 9 set. The host's error handler
reports a trap inside the dispatch table as an undefined function and looks
any other address up in the trap table (manual section 15.3) [ARC61 tape 2,
cm-optional `hardware/error/f6101/ucc-error.lisp` and `software-error.lisp`;
research survey §16]. *Observation:* the two trap table entries checked hold
words that issue FORCE-TRAP.

Addresses 0xFFF8-0xFFFF, the end of the control store, re-enable traps and
jump to 0 [research survey §13]. *Observation:* the words at 0xFFF0-0xFFF3
do not enable traps, those at 0xFFF4 and 0xFFF5 do, and the targets of
vectors 6 and 7 are as listed. *Inference:* taking an error or forced
trap, vector 0 or 3, disables further traps, and the front-end handlers
re-enable them. Whether a host trap disables traps too is
*unknown*: the March 1987 design says it does not (see the end of this
section), and no diagnostic takes two traps in a row.

Cold boot asks for traps once, with SET-UC-TRAP-ENABLE, after
RESET-2901-REGISTERS has cleared the argument mask (section 4.4). The
routine therefore receives 0, and on 0 it disables traps and skips the
enable [ARC61 tape 2, cm-optional
`paris/hardware/common/f6101/common-ucode-uc.lisp`, SET-UC-TRAP-ENABLE;
research survey §45, findings 4 and 5]. What a reset does to the trap
enable is *unknown*, since the TRAP PAL's equations are not drawn
(below). Unless the later restarts' resets set it, cold boot ends with
traps disabled, and they stay so until a SET-UC-TRAP-ENABLE with a
nonzero argument or a host trap 4 or 5 (manual section 16.4).
*Inference:* the Lisp cold boot's `cm-init` issues the
same two routines in the same order and ends the same way [ARC61 tape 2,
cm-optional `boot/beta/f6101/init.lisp`; research survey §45, finding
6].

**The mechanism** is on one schematic sheet, sheet 22, with its inputs
and outputs traced to others [SEQSCH sheets 4, 5, 8, 19, 22, 32;
research survey §16]:

- **Trap sources.** The TRAP PAL, a registered PAL with its own clock,
  takes the Nexus's error line (NEXUS ERROR; *inference:* the composite
  error), the host's 3-bit trap
  request HM TRAP<2:0>, the microword's ENC FLDA<3:0> (which carries trap
  enable, trap disable and force trap, section 3.9), the host's error
  reset (UCSR0 bit 2), bad microword parity, the forced-trap decode
  FORCE UCT and the sequencer error mask (UCSR0 bit 6). The host request
  is held in a register written from UCSR0 bits 12:10 and synchronized
  before the PAL; bit 12 also goes round the Nexus.
- **Error collection.** Three error-register PALs latch I/O errors, the
  three bound errors, read-data parity, sync errors, scratch-RAM parity,
  scratch-RAM overflow and underflow (from the scratch-RAM address
  counter of sheet 13), bad microword parity, CM errors, input-FIFO
  parity, stack full and forced traps. An error PAL combines them under
  the CM, I/O and microcontroller error masks into two signals: UC ERROR,
  sent to the Nexus, and LOCAL ERR, which the host reads as status
  register 1 bit 0. Neither reaches the TRAP PAL directly; the drawing
  has no such path. *Inference:* a latched error traps by the round trip
  through the Nexus, out as UC ERROR and back as NEXUS ERROR, so one
  sequencer's error can trap every sequencer the Nexus serves.
- **Outputs.** The TRAP PAL registers a 3-bit vector number TRAP VECT<2:0>,
  a trap-enable status that nothing else on the board uses, the select PL
  OE, and CLR HM TRAP, which clears the host-request register. *Inference:*
  the host's request is consumed when its trap is taken. A design review
  of December 1986 says as much of its own design: the signal that puts
  the vector on the branch bus also clears the trap bits the host sets
  [DEF5 p. 30]. Two combinational
  outputs signal a trap to the rest of the board: COMP ERR OUT becomes the
  host-visible exception GBUS EXPTN, and COMP TRAP goes to the clock and
  performance-monitor state machines, the sync state machine and the RUN
  logic.
- **Vector.** With PL OE in one state the branch-address bus carries the
  literal; in the other, a multiplexer puts 0 followed by TRAP VECT<2:0>
  on BR BUS<3:0>, and the two trap-mux PALs drive BR BUS<17:4>, with ones
  as the 0x3FFF0 + n address shows.
- **Instruction.** The TRAP INST PAL passes or replaces the microword's
  sequencer instruction and branch-source select on their way to the
  sequencer and the bank register; its only other input is PL OE.

So a trap does not use the 2910-style vector mechanism: the chip's VECT
enable output, meant to select an external vector onto D, is drawn
unconnected (section 2.2). A trap reaches the sequencer the way an ordinary
branch does, through the D input, with the trap logic supplying both the
address and the instruction. There is no separate priority encoder: one
registered PAL sees every trap source and holds the vector, the bus select
and the request clear. *Inference:* a trap is decided in one cycle and
imposed on the next, and the substituted instruction is a jump that takes
the branch-address bus. *Inference:* a forced trap takes vector 3 although
it also raises the composite error, either because the PAL prefers it or
because the composite error, returning through the Nexus, arrives after the
trap has disabled traps. *Unknown:* the PAL equations, and with them the
priority among trap sources; whether vectors 1 and 2 are ever produced; and
whether the CM and I/O error masks (UCSR0 bits 7 and 8) gate traps or only
the status (manual section 22, question 13).

**The March 1987 design.** TMC's microcontroller definition of March 1987
describes an earlier form of the same scheme [DEF5 p. 18]:

- Eight vectors, at hex 100-107, numbered as in 1991 and listed in
  priority order: the Nexus composite error (0) first, two reserved
  vectors, the microcode trap (3), then the host traps (4-7).
- A trap is an unconditional jump that saves no return address.
- Vectors 0 and 3 clear RUN and the trap enable and save the error
  state; host traps change neither and save nothing.
- The host, finding RUN clear, examines the saved state and sets RUN, so
  that the trap routine runs, which may be a jump to itself; it then
  sends the sequencer elsewhere with a host trap. The microcode
  re-enables traps on leaving the routine, or the host does with the
  error reset.

The design review of December 1986 adds three points on microword parity
errors [DEF5 p. 30]:

- a parity error in one of four sequencers traps all four, the faulty
  one an instruction sooner than the others;
- software will not use the parity-error trap to signal errors that the
  software itself detects: a separate microcode trap code in ENC-FLD-A
  is provided for that;
- the error handler should, on a real parity error, find the failed bit
  by reading the good word from the control stores of the other three.

Against the 1991 evidence:

- The vector numbering agrees, and the 1991 words at vectors 0 and 3 loop
  on themselves, the jump-to-self routine.
- The host-trap rule fits the observation that, of the eight vector
  words, only those at 4 and 5 enable traps: a host that finds a
  sequencer stopped by an error trap sends it on with a host trap, and
  traps must come back on there. For the 1987 design it also answers the
  question left open above, whether a host trap disables traps: it does
  not.
- The 1987 priority puts the composite error above the microcode trap,
  so in that design a forced trap that also raised the composite error
  would go to vector 0, where the 1991 diagnostic expects vector 3.
  *Inference:* either the priority changed, or the composite error
  returns through the Nexus after the trap has been taken, the second
  explanation above.

*Unknown:* whether vectors 0 and 3 still clear RUN on the 1991 boards.
After a forced trap the 1991 diagnostic reads the micro-address while
the vector-3 word's jump to itself runs (research survey §16, finding
5); whether it sets RUN first is not recorded.

### 4.8 Starting from address 0

The host loader starts the sequencer with a routine named for starting it
from 0: it pulses RESET in UCSR0 and then sets RUN [ARC611
`etc.sun4/coldboot-paris`, static analysis] (manual section 10.3). Address 0
is the start of the dispatch routine (section 4.4). *Inference (strong),*
argued below: a reset followed by RUN begins execution at address 0. The
2910 family's JZ instruction goes to 0 and empties the stack [IDT410 p. 6].

The pipeline-register sheet supports this [SEQSCH sheet 27]:

- The register that holds the sequencer-instruction bits, XSEQ I<3:0>,
  is a clearable type (AS874) whose clear input is RESET B L. Reset
  therefore sets SEQ-I to 0, JZ. The same chip holds the branch-source
  select, XBR BSR CS (BR-BUS-SRC-SEL), and reset clears it too.
- Reset also clears the registers of LD-MADDR, LIT-VERT, ENC-FLD-A,
  ENC-FLD-B, CLK-CNTL, REF-CNTL, SYNC-CNTL, spares 3 and 4, WE-CNTL, OP,
  SRAM-W and BREAKPOINT (RESET B L), and of YBUS-DEST-SEL and
  DBUS-SRC-SEL (RESET A L). The registers of the other fields, among them
  BR-CNTL, the literal, FLAG, PMODE and the ALU fields, have no clear.
- Reset clears VAL UW PE as well. Its input is tied high, so it reads 0
  until the first clock after reset, and it is an input of the PAL that
  records bad microword parity [SEQSCH sheets 22, 27]. *Inference:* it
  keeps the parity check from flagging the cleared word.

The cleared instruction reaches the sequencer through the TRAP INST PAL
(section 4.7), whose only inputs are the instruction, the branch-source
select and the trap logic's PL OE [SEQSCH sheet 22]. *Inference
(strong):* with no trap pending the PAL passes the instruction through,
so reset followed by RUN starts at address 0 with an empty stack. It
stays an inference because the PAL's equations are not drawn.

---

## 5. Two control-store layouts

The image file `paris-ucode.cs` holds one pool of compiled microwords and
two maps from control-store addresses to pool entries [ARC611; research
survey §6] (manual section 15.2):

```text
  paris-ucode.cs (all little-endian)
  +------------------------------------------------------------+
  | 65,536 | primary map: 65,536 pool indices (0xFFFFFFFF: none) |
  +------------------------------------------------------------+
  | 65,536 | alternate map: 65,536 pool indices                 |
  +------------------------------------------------------------+
  | 632,248 | halfwords: 79,031 microwords of 8 halfwords each  |
  +------------------------------------------------------------+
```

| | Primary layout | Alternate layout |
|---|---|---|
| built by the linker as | the WTL3132 control store | the WTL3164 control store |
| used after cold boot when the FPU probe reports | WTL3132; neither type, unless the alternate layout was loaded first and kept (manual section 16.4) | WTL3164; neither type, when the alternate layout was loaded first and kept |
| addresses in use | 60,812 | 63,342 |
| pool words used | 0-60,811 | 45,123 shared with the primary, plus 60,812-79,030 |
| words reachable from the roots, the dispatch codes and the routine entries | 60,373 | 62,746 |

[ARC611 `etc.sun4/coldboot-paris`, static analysis; ARC61 tape 2,
cm-optional `uc-assembler/beta/minimal/f6101/write-microcode.lisp`, the
symbol file's format comment; research survey §6, §13, §16]

The linker links the primary layout first, then the alternate, and builds
a dispatch table for each [ARC61 tape 2, cm-optional
`uc-assembler/beta/minimal/f6101/link-paris.lisp`; research survey §16].
The assembler writes the file this way: one pool and two maps, written
without transformation [ARC61 tape 2, cm-optional
`uc-assembler/beta/minimal/f6101/cs.lisp`, `write-microcode.lisp`]. Both
layouts therefore share one microword format, the one of section 3.

The layouts agree except in two address ranges [research survey §6, §13;
manual section 15.2]:

- **50-1,299**, the dispatch table and its fill. Each layout's table
  points at that layout's routine addresses, and traps for routines the
  layout lacks (section 4.5).
- **A range in the upper part of the store**, which holds only
  floating-point and transposer routines in the symbol file. Routines that
  need a WTL3164 exist only in the alternate layout, routines written for
  the WTL3132 only in the primary one, and routines common to both mostly
  sit at the same addresses.

The symbol file gives each routine two sets of addresses, one per layout,
with zeros where the routine is absent (manual section 15.3).

---

## 6. Loading the control store

The front end loads the control store at cold boot through two FEBI
registers, the control-store address register UCCSA and the data register
UCCSD [ARC611 `sys/cmreg.h`] (manual sections 10.2 and 10.3, which give
the register values in full). The host loader `coldboot-paris` does it
[ARC611 `etc.sun4/coldboot-paris`, static analysis; observed in a run
under QEMU, research survey §11]:

1. **Choose the layout.** The alternate layout when the loader's
   description of the machine gives it WTL3164 FPUs, the primary layout
   otherwise. A later FPU probe can cause a reload, and every reload
   downloads the alternate layout for a WTL3164 result and the primary
   layout for any other; manual section 16.4 gives the rule.
2. **Stop the sequencer.** It pulses RESET with the error masks set in
   UCSR0 and leaves the sequencer stopped in diagnostic mode while it
   downloads.
3. **Write every address.** For each address from 0 to 65,535 it writes
   the address to UCCSA, then the four 32-bit words of the microword to
   UCCSD, words 0 to 3 in file order. An address the layout does not use
   gets four zero words. After each microword it checks for a bus error.
4. **Verify.** In the observed run the loader then reads every address
   back: after an address is written to UCCSA, four reads of UCCSD return
   the four words [research survey §11].
5. **Start.** It pulses RESET again and sets RUN with the wanted error
   masks (section 4.8).

*Inference:* the board assembles the four UCCSD writes into words 0-3 of
the addressed microword in the order received (manual section 10.3). The
March 1987 microcontroller definition states that order for its 112-bit
microword: after the address, four writes load bits 31:0, 63:32, 95:64
and 111:96, reads return them in the same order, and the host writes the
address again before the next microword [DEF5 p. 19]. It is a TMC
statement about an earlier, narrower word, not about the 1987 board's
write path, which leaves the order for 128 bits inferred. An
all-zero microword has even parity. *Inference:* an unused address would
fail the board's parity check if the sequencer ever reached it, so a
stray branch into an unused address raises a microword parity error
rather than executing silently, and traps to vector 0 when traps are
enabled and the error mask is clear (section 4.7).

**Choosing the dispatch cycle.** Before restarting the sequencer the
loader can rewrite the microword at address 13, which jumps to the chosen
dispatch cycle. It replaces word 1, the literal holding the next address,
with one of 14-18, for the loader's dispatch-cycle numbers 0, 1, 3, 5 and
6, and toggles the parity bit, word 2 bit 24, when the new word needs it
[ARC611 `etc.sun4/coldboot-paris`, static analysis; research survey §13].
Address 19, the timer loop, is not among the choices.

**Sequencer registers through the same window.** UCSR0 bits 14:13 form a
register-mode field. With it set to 1 the UCCSA window reaches sequencer
register 2, the configuration register (sequencer ID, machine size,
processors per sequencer, memory per processor, and the enable and write
bits of the sequencer's EEPROM); with 2 it reaches register 3, the
interface to that EEPROM, a 2K x 8 part [ARC611 `etc.sun4/coldboot-paris`,
static analysis; ARC61 tape 2, cm-optional `hardware/beta/f5300/ucc-defs`,
field names; SEQSCH sheet 6] (manual section 10.3).

**Front-end traps.** UCSR0 bits 12:10 request a front-end trap; the
loader accepts trap numbers 4-7 only and writes the number there together
with RUN [ARC611 `etc.sun4/coldboot-paris`, static analysis]. A request
for trap n sends the sequencer to vector n whatever the trap enable and
the error mask (section 4.7).

**The micro-address.** The driver reads the low 18 bits of UCCSA as the
current micro-address (section 2.4) when it suspends a process [ARC611
`sys/cm.c`], and it keeps a range of micro-addresses within which a
context switch is allowed (manual section 15.5).

---

## 7. Dispatch codes

The first FIFO word of a front-end macroinstruction has this form
[ARC611 `etc.sun4/coldboot-paris`, static analysis; manual section 12.1]:

```text
   31             20 19                                 0
  +-----------------+------------------------------------+
  |  dispatch code  |  argument, often a memory address  |
  |    (12 bits)    |             (20 bits)              |
  +-----------------+------------------------------------+
```

Further arguments follow as whole words, read by the routine itself.

**The code is the table address.** The dispatch cycle loads the 12-bit
code into the dispatch register and calls through it, so the code is the
control-store address of the routine's dispatch-table entry (section 4.4).
The entry of every coded routine in the layout loaded jumps to its first
address [research survey §13]. The codes in use run from 51 to 1,155,
inside the table at 50-1,299 (section 4.5). *Inference:* nothing in the
dispatch path checks the code. A code below 50 would call into the fixed
low addresses or the unused words above them, and a code above 1,299
would call into the middle of routine code; codes 50 and 1,156-1,299 reach the
table's trap entries.

**Which code selects which routine.** The symbol file is the reference.
It is a text file with one entry per routine: the routine's name, its
properties word, its dispatch code (0 for none), and four addresses in
each layout, the IMP inline entry, the entry after the input-FIFO pops
and the routine's first and last address (manual section 15.3). Two
copies survive:

| Copy | Path | SHA-256 |
|---|---|---|
| CMOST 6.1.1 patch tape, the one this document describes | ARC611 `microcode-cm2/paris-ucode.mis` | `92db8e6286ebc2009ff2a470c3bd4abdd14f2d2e35fa60deecdb2532e0cc607e` |
| CMSS 6.1 base tape 2, a second build of the same version | ARC61 tape 2, file 2, `macrocode/cm2/paris/f6104/paris-ucode.mis` | `d3808ed97ccacd9ad06b01fc567ad1d73b3ea19e6000df3e2746749ad44d438a` |

[research survey §13]. The research tool `research/csimage.rb`, given the
image and the symbol file, reports the dispatch codes from the reader's
own copy, and `research/ucdecode.rb` checks that each code's table entry
reaches its routine (`docs/research-methods.md` §4).

Structural facts from the symbol file: it has 5,751 entries; 1,069 have
a dispatch code, from 51 to 1,155 [research survey §13; manual section
12.1]. *Observation:* no two entries share a code, and the other 4,682
entries have none. They include routines with only inline entry points,
which the front end cannot call through the dispatch path (manual
section 12.2), among them all the CMIS routines, and markers such as the
trap vectors and the initial code location (manual section 15.3). The
six dispatch cycles have codes of their own, 51-56 (section 4.4).

*Observation:* the IMP inline entries, through which IMPs call the CMIS
routines (manual sections 13.5, 14.1), depend on the copy and on the
layout. For 572 routines, all named CMIS-FPU-*, the two layouts of one
copy give different entries. Every CMIS routine present in a layout has
its entry 3 higher in the 6.1.1 copy than in the tape 2 copy [research
survey §28, finding 4].

**How calls are shaped.** The host loader's own calls show the range of
shapes [ARC611 `etc.sun4/coldboot-paris`, static analysis] (manual
section 12.1): some are a single word, after which the host reads an
answer from the output FIFO; others send the code with a memory address
and then a word packing two 16-bit arguments (section 4.6).

**The argument convention.** TMC's generated host stubs list every FIFO
word a call writes [ARC61 tape 2, cm-optional
`uc-assembler/beta/minimal/f6101/make-lisp-macrocode-function.lisp` and
the `*-entrypoints.lisp` files; research survey §16]:

- **Word 1** carries the dispatch code in bits 31:20 and the first
  argument, or 0 if there is none, in bits 19:0. The dispatch cycle
  leaves those low 20 bits in register 1.
- **Each later word** is a 20-bit argument in bits 19:0; a 20-bit
  argument with a 12-bit one, typically a length, in bits 31:20; two
  16-bit arguments, the first in bits 15:0; or a raw 32-bit constant. The
  routine's source declares the split: arguments are 20 bits by default,
  one declared 12 bits wide rides in the high bits of the word before it,
  and one declared 16 bits wide makes a 16/16 pair. Field addresses are
  20-bit bit addresses in processor memory [ARC61 tape 2, cm-optional
  `defs/beta/f6101/lc-constant.lisp`].
- **The routine's prologue**, from its first address to its entry after
  the input-FIFO pops, pops the words into registers of its own choosing.
  Some routines read further words in their body, such as a 32-bit
  constant that the host caller writes after the call.

Which arguments a given routine takes is found from the symbol file,
which gives its code and addresses, and from its stub; this document
does not list them.

**Paris calls.** A Paris call is not one macroinstruction. It may send
none, one or several, often a cached set-up load before the operation.
On a machine with WTL3164s the one floating-point call traced,
`CM_f_add_2_1L` in single or double precision, sends EXECUTE-IMP with an
IMP, and 402 entry points can reach EXECUTE-IMP. The 6.1.1 C library
has a function of its own for 1,026 of the 1,069 routines with a code, which
issues that routine once (manual section 12.5; research survey §71,
findings 6-10).

---

## 8. How the layout was recovered, and how sure we are

### 8.1 Method

No document states the microword layout as a table of bit positions; it
was reconstructed and then checked [research survey §13]:

1. **The assembler's definitions.** The microcode assembler survives as
   compiled Lisp. Each field is defined by one load-time call that gives
   its name, first bit, width, default, documentation and codes. A
   research tool, `research/lfasl.rb`, reads these calls out of the
   compiled file as data, without running it [rev-4-uwdefs; research
   survey §13]; [research-methods section
   4](research-methods.md#4-the-microcode-image) describes the tools. The
   documentation strings explain the fields; the arguments give the
   positions.
2. **Checks against the image.** The layout must explain the 6.1.04
   image: every field holds a defined code, LIT-VERT is always defined,
   every branch target from NA-SF is a used address, the cycle lengths
   agree with the assembler's timing rule far more often than chance, and
   the dispatch path from address 0 leads through the dispatch register
   on input-FIFO bits 31:20. The layout passes all five, and each of
   seven bit-permuted layouts fails the code check and the branch-target
   check [research survey §13].
3. **Sources.** The CMSS 6.1 tape 2 holds the Lisp source of much of the
   assembler and of the microcode; its dispatch code, its trap vectors,
   its use of the spare bits and its linker's parity handling agree with
   the decoded image [research survey §13].
4. **Hardware documents.** In the 1987 schematics the pipeline register
   takes in one net per control-store bit and puts out nets named for the
   fields [SEQSCH sheet 27]. The records compare selected bits with the
   assembler's positions: the CM opcode at bits 82-84 and spares 1 and 6
   at bits 110 and 124 agree, and bit 89, STATIC-FPARG-INSTR to the
   assembler, is a spare on the drawing [research survey §15, findings 3,
   8, 13; §16, finding 36]. No record holds a bit-by-bit comparison of the
   whole register with the field table. The schematics also show how
   the conditions, the branch-address bus, the dispatch register, the
   traps and MADDR are wired [SEQSCH sheets 1-2, 10, 12, 21-22, 29, 31].
   The chip data sheets give the sequencer and ALU semantics [IDT410;
   IDT402], and the Beta chip specification gives the nanoinstruction
   formats and truth-table order [BETA] (research survey §14).

### 8.2 Confidence by topic

"Established" means a primary source states it, or two independent
sources agree on it. The [evidence map](evidence-map.md) grades the same
facts more finely, by how many independent kinds of evidence support
them.

| Topic | Status | Basis |
|---|---|---|
| Field positions and widths | established | assembler definitions, image checks, pipeline-register sheet |
| Codes of each field | established | assembler definitions; the image uses only defined codes |
| ALU source, function and destination | established | [rev-4-uwdefs; IDT402 p. 8]; code 1 also from the source of the two words that use it (sections 3.4, 8.4) |
| Sequencer instructions and stack and counter rules | established | [IDT410 pp. 3-8; SEQSCH sheet 21] |
| Condition codes and their nets | established | [rev-4-uwdefs; SEQSCH sheet 21] |
| Conditions 6 and 7 are the half-full and empty lines the Nexus returns | established for the sense: the returned lines are inverted and registered into multiplexer inputs 6 and 7; condition 6 turns on at 257 words in TMC's 1991 branch test (with the inference that the name OFIR is code 6 inverted), the chips' own half-full count; how the Nexus combines several sequencers' lines is not drawn | [SEQSCH sheets 2, 3, 4, 21, 38, 42; IDT7201 pp. 4, 8; DEF5 pp. 16, 21, 27, 30; ARC61 tape 2, cm-optional `diagnostics/microcontroller/f6100/uc-fifo.sbin4`] (section 2.3) |
| Test passes when CCEN is held high | established | CC tied high and RLD held inactive [SEQSCH sheet 21; IDT410 p. 2] |
| Conditions 8-10, 12 and 13 test the previous word's ALU status | established | the status register loads on every microcode clock [SEQSCH sheet 21] |
| Literal overlays | established | [rev-4-uwdefs]; image checks |
| Branch bus takes LIT<17:0> in every format | inference, supported | trap-mux PALs without LIT-VERT [SEQSCH sheet 22]; image; source; TMC's linker (section 3.6) |
| INSTR<11:4> takes bits 56-63 in every format | inference, supported | equation without LIT-VERT [rev-4-uwdefs]; LOADI words in LIT-32 and their source (section 3.6) |
| Cube and I/O controls are NOP outside their formats | established for the formats the documentation names; an inference for FP-NULL, which no recovered word uses | [rev-4-uwdefs]; research survey §21, finding 11 (sections 2.12, 3.6) |
| MADDR loaded from the ALU output | established | [SEQSCH sheets 10, 12, 29] |
| A word's nanoinstruction uses the MADDR it loads | inference (strong) | registered outputs; routines that make one access (section 2.5) |
| Micro-address bits 17:16 do not address the 64K-word store; a trap sets them and a literal branch reloads them | established | [SEQSCH sheets 7, 23-25]; trap diagnostics (sections 2.4, 4.7); BANKSW equations unknown |
| Nanoinstruction formation | established | [rev-4-uwdefs; SEQSCH sheet 31] |
| INSTR<15> from the odd flip-flop in ROUTE ("OP6" read as opcode 6) | inference, supported | [BETA p. 7; SEQSCH sheet 31; DEF5 p. 11]; equations not drawn; the March 1987 equation also required ARG-INSTR [DEF5 p. 7] (section 3.11) |
| CM opcode numbering | established | [rev-4-uwdefs; BETA p. 7] |
| Nanoinstruction field meanings | established for the Beta chip of January 1987; the 1991 definitions agree wherever compared | [BETA p. 7]; research survey §16 |
| Truth-table index order | established | [BETA pp. 4-5] |
| Cycle-length rule and its exceptions | established | [ARC611 `compute-length-of-cycle`, `cm-asm`]; the exceptions name CLK-CNTL in their source or are changed by a post-link pass (section 3.8) |
| Ticks per CM clock period: 4 | established | manual section 9.1 |
| Dispatch path, table and cycles | established | image, source and symbol file [research survey §13] |
| Trap signals and vector multiplexer | established | [SEQSCH sheet 22] |
| Vector sources; vector n fetched from 0xFFF0 + n, seen by the host as 0x3FFF0 + n | established | trap diagnostics (section 4.7) |
| Gating of host, parity and forced traps | established; the forced trap's by strong inference | trap diagnostics (section 4.7) |
| Trap priorities; gating by the CM and I/O masks | unknown | PAL equations; the March 1987 design lists the composite error first [DEF5 p. 18], an earlier design (section 4.7) |
| Start at address 0 after reset | inference (strong) | loader routine name; dispatch routine at 0; reset clears SEQ-I to JZ [SEQSCH sheet 27]; TRAP INST PAL equations not drawn (section 4.8) |
| Spare bits 110 and 124 | who sets them established; no reader of bit 124 found in the 1991 microcode or runtime; both reach only the parity tree on the 1987 board; later boards unknown | section 3.12; research survey §30 |
| BOUND-CHK rule | established | the assembler's last phase (section 3.10) |
| Bit 89 | established: a later sequencer change, tested at run time | section 3.12 |
| Flag numbers | established for the eight flag addresses and flags 4-7 [BETA p. 5]; which of flags 0-3 is CARRY, CONTEXT, TEST and OVERFLOW rests on the 1991 definitions alone (section 3.11), and CMIS names the four without numbers [CMIS p. 8] | [BETA p. 5]; the 1991 definitions; [CMIS p. 8] |

### 8.3 Observations made for this document

Every *Observation* in this document is a count or check made on the
6.1.04 image (`microcode-cm2`, SHA-256 `d7186c7e...`) and its symbol
file with the tools of research survey §13. Research survey §15 records
those that cite no other survey section in its numbered list
"Observations made for the microcode chapter", with the method and the
alternate layout's figures; the same section's findings are numbered
separately. This index gives, for each
observation, the sections that use it. An observation that cites
another survey section, such as the dispatch register's uses in
sections 4.2 and 4.3 (§71), is recorded there and is not listed here:

| Survey §15 observation | Topic | Used in |
|---:|---|---|
| 1 | cycle lengths of LOADA, LOADB and STORE words | 3.13 |
| 2 | sequencer instructions used | 2.2 |
| 3 | conditions in the instructions that test one | 2.3 |
| 4 | MADDR loads: through the bypass, and in words with a memory access | 2.1, 2.5 |
| 5 | single-access routines load MADDR in the access word | 2.5 |
| 6 | BOUND-CHK codes (survey §15 finding 7) | 3.10 |
| 7 | ALU destination code 1 (survey §15 finding 2) | 3.4, 8.4 |
| 8 | ARG-INSTR | 3.11 |
| 9 | write enables of STORE words | 3.11 |
| 10 | spare bits and bit 89 | 3.12 |
| 11 | the FIFO loop-back routine uses the bypass | 3.5 |
| 12 | the six dispatch cycles | 4.4 |
| 13 | the dispatch call word | 4.4 |
| 14 | the time-sharing state the diagnostic cycle reports | 2.10, 4.4 |
| 15 | dispatch-table entries and fill | 4.5 |
| 16 | transfers whose destination exists only at run time | 4.3 |
| 17 | trap vectors | 4.7 |
| 18 | dispatch codes in the symbol file | 7 |

### 8.4 Where the sources disagree

- **ALU destination code 1 (DFA).** The data sheet puts the A port on the
  ALU output [IDT402 p. 8]; the assembler's documentation describes code
  1 like code 0, with F on the output [rev-4-uwdefs], as does the March
  1987 microcontroller definition [DEF5 pp. 4-5]. The source of the two
  words that use the code needs the A port on the output, so the
  documentation is wrong (section 3.4).
- **Bit 89.** A spare, WCS SP<0>, on the 1987 board [SEQSCH sheet
  27] and in the February 1989 field list; STATIC-FPARG-INSTR in the 1991
  assembler [rev-4-uwdefs]. The function is a later sequencer change
  that the microcode tests for (section 3.12).
- **The bit 89 test's result.** The test routine's documentation string
  says the opposite of its source comment and of its host caller about
  which result means the change is present; the string is wrong (section
  3.12).
- **The forced trap's gating.** The diagnostic's documentation string
  says the error mask or the trap disable stops a forced trap; its code
  expects the trap in every case (section 4.7).
- **The chip's global signal.** BETA's STORE description gives the NOR of
  the carry outputs; its status-register entry and the 1991 chip test
  include the condition latch (section 3.11).
- **LOADI's C latch.** Loaded from memory in the chip specification
  [BETA pp. 8, 12]; loaded with the constant, like A, in the CMIS
  manual's text [CMIS pp. 8, 19], whose drawing takes Load I to the A
  latch only [CMIS p. 12] (section 3.11; manual section 4.3).
- **Parity mode.** The cycle definitions run a cycle in parity mode when
  its PMODE bit or the RUG's Parity-p bit is set [BETA pp. 7-9]; the
  parity section names Parity-p and ROUTE only [BETA p. 21] (section
  3.11). The Beta chip's checkout log notes, as a possible chip problem,
  a route cycle that gets a parity error in ECC mode and works in parity
  mode [BETA-NB p. 64], where BETA has ROUTE always in parity mode; the
  log does not say whether the test or the chip was at fault (manual
  section 4.3).
- **RUG-R-A.** The cycle definition loads the A latch from the register
  [BETA p. 9]; a sequence note says the C latch [BETA p. 12], and another
  names RUG-W-A where RUG-R-A fits [BETA p. 13] (section 3.11).
- **Condition 6.** Labelled OFIR, a ready flag by its naming, in the
  documentation's table and in the March 1987 definition's [rev-4-uwdefs;
  DEF5 p. 3]; named for the full sense by its mnemonics [rev-4-uwdefs].
  The label is the name of the net at multiplexer input 6, which the board
  registers from the Nexus's returned line NEX OFHF, the line the 1987
  definition calls the composite half-full signal [SEQSCH sheets 2, 4, 21,
  38, 42; DEF5 p. 16]. TMC's 1991 branch test makes the condition true
  from 257 output words (section 2.3). A design review of November 1986
  agreed to use the half-full flag where OFIR had been [DEF5 p. 27];
  *inference:* that decision kept the old label.
- **ARG-INSTR.** Summarized as "Or" with the Y-bus, defined by equations
  as XOR [rev-4-uwdefs]. The March 1987 definition has the XOR equations
  and no summary [DEF5 pp. 2, 7], which explains the disagreement as a
  later, loose summary but, as an earlier TMC text, does not settle it
  (section 3.11).
- **Time-sharing register.** A 3-bit register loaded from the Y-bus in
  the microword documentation, a 2-bit state field in the driver
  [rev-4-uwdefs; ARC611 `sys/cm.c`]. On the board the register loads
  from the D-bus; its bits 1:0 are the state and bit 2 selects which
  request bit condition 14 tests [SEQSCH sheet 4] (section 2.10). The
  March 1987 definition has no such register [DEF5 pp. 6, 16]. The
  microcode's use favours the Y-bus: six of the image's 23 loads put 0
  on the Y-bus while the D-bus carries the input FIFO's head word
  [research survey §27, finding 5].
- **CLK-CNTL lengths.** The field's documentation string promises nine
  cycle lengths; its table defines ten [rev-4-uwdefs] (section 3.8). The
  March 1987 definition has no CLK-CNTL field [DEF5 pp. 8-10], so it
  cannot settle them.
- **Real-time count rate.** The microword documentation gives one count
  every 4 high-speed ticks, 125 ns [rev-4-uwdefs]; the IMP manual gives
  500 ns on an 8 MHz machine, and overflow figures that fit neither rate
  [IMP pp. 19-20] (section 3.8; manual section 9.1).

### 8.5 Open questions

The manual's list of open questions is [section 22](cm2-manual.md#22-open-questions).
Those about the microcode, with what this document adds:

- **Question 1, microword bits.** Bit 110 is the assembler's mark of a
  computed cycle length, bit 124 is set by the ALU-SIMP macro on
  constants from 64000 to 65534, and bit 89 is a later sequencer change
  (section 3.12); nothing found in the 1991 microcode or runtime reads
  bit 124. Open: whether later boards use bits 110 and 124, which reach
  only the parity tree on the 1987 board.
- **Question 3, the Beta chip.** The formats, the opcode numbers, the
  flag numbers and the truth-table order are in BETA, and the 1991
  definitions agree (section 3.11). Open: whether the chips that ran the
  1991 microcode follow revision 139 of the specification in every
  field.
- **Question 13, traps.** The sources, the vectors, the 18-bit trap address
  and the gating of host and parity traps are known, and the forced trap's
  lack of gating is a strong inference (section 4.7). Open: the TRAP, TRAP
  INST, trap-mux and BANKSW PAL equations, and with them the priority among
  sources, whether vectors 1 and 2 are produced, and whether the CM and I/O
  masks gate traps. The March 1987 design lists the composite error first
  and has host traps leave the trap enable alone [DEF5 p. 18]; whether
  the 1991 boards keep those rules, and so whether every taken trap
  disables traps, is open (section 4.7).
- **Question 14, other PALs.** The up-shift fill and a possible Q rotate or
  Q-to-register link (sections 2.6, 3.4), the input FIFO's refill timing
  (section 2.10; TMC's 1991 test shows the prefetch itself), whether a
  bound error changes the opcode (section 2.8), the MADDR PALs under code
  3 and the new-page equations (manual sections 5.3, 5.4) wait on PAL
  equations; so do the flag PAL behind conditions 6 and 7 (section 2.3),
  the output FIFO's write PAL, which TMC's 1991 tests expect to keep a
  word pushed while the FIFO is full (section 2.10), and the bound-check
  PAL U292, which sets each bound's edge rule for each LD-MADDR code; the
  1991 documentation gives the rule for MADDR loads only (section 2.8;
  manual section 5.6). In the March 1987 design neither the register
  file nor Q rotates [DEF5 p. 20]; the fill is not given there.
- **Question 18, ganged sequencers.** SYNC-CNTL forces synchronization
  with the Nexus clock (section 3.8). TMC's 1987 software wish list
  planned that software would keep the data the sequencers read from CM
  memory identical in every section, so that all take the same path
  [DEF5 p. 24]. Open: what keeps ganged sequencers in step when their own
  data sends them down different paths, and which sequencers' output
  FIFOs conditions 6 and 7 cover (section 2.3).
- **Question 19, LOADI's C latch.** This document follows BETA, which
  loads C from memory (sections 3.11, 8.4). The comments of
  CMIS-SELECT-PROCESSOR-INTERNAL, a routine that selects one processor,
  count on it (manual section 4.3), and no file of ARC611's run-time
  libraries, programs and microcode directories, or of tape 2's
  cm-optional tree, names it or CMIS-SELECT-PROCESSOR except where they
  are defined (research survey §30, finding 2). Open: what the chips do.
- **Question 21, bounds checks in words that do not load MADDR.** The
  dispatch-table words ask for the check with an ALU output of 0 (section
  3.10), and TMC's MADDR diagnostic loads its bound registers with words
  that ask for it (manual section 5.6). Open: whether the checkers flag
  the dispatch words' output, and what a checked bound load compares
  against.
- **Question 22, the 1991 boards.** Bit 89 is a known departure from the
  1987 drawings, and the time-sharing register's bus differs between the
  documentation and the drawing (sections 2.10, 3.12); *inference,* from
  the image's six loads that tell the buses apart, the 1991 boards load
  it from the Y-bus (section 2.10). Open: whether the
  boards match the drawings in everything else.
- **Question 23, formation and same-word timing.** The MADDR and
  chip-select readings, the branch-address bus outside format 3 and the
  ALU byte in format 0, and INSTR<15> in ROUTE are inferences (sections
  2.5, 3.6, 3.11).
  Open: whether a word's own change to the odd flip-flop or the page mode
  applies to its own nanoinstruction.
- **Question 24, cycle lengths.** The CLK-CNTL tick counts are the
  documentation's (section 3.8). TMC's 1991 clock test expects about
  N × 1000 real-time counts for 4,000 words of each of nine codes named
  N ticks, and two to three counts for each refresh. *Inference:* that
  is the documentation's count for those codes at one real-time count
  per 4 ticks, and 8 to 12 ticks per refresh (section 3.8; research
  survey §33). The test states TMC's expectation, not a measurement.
  Open: the counts the clock state machine gives, the length of a memory
  write, the refresh interval, whether a refresh costs 8 ticks on every
  Nexus revision, and the real-time rate.
- **Question 25, starting and loading.** The start at address 0 is a
  strong inference and the UCCSD word order an inference (sections 4.8,
  6); the March 1987 definition states that order for its 112-bit word
  [DEF5 p. 19]. Open: the TRAP INST PAL's equations and the board's word
  order.
- **Same-word conflicts and unit edges** (no manual question). No word of
  the image or of TMC's diagnostic microcode loads the scratch counter and
  steps it, loads the shift register and shifts it, or loads the
  performance monitor and clears it (research survey §32, §33). Open:
  which action of each pair wins; what enters SR bit 31; the counter's
  value after a step past either end; whether a monitor overflow latches
  anything; and whether CLEAR-PERFORMANCE-MONITOR ends a sticky mode.

A smaller question this document leaves open: what the Nexus does with
the time-sharing lines (section 2.10).

---

## 9. Glossary

- **ALU-SF** — the 8-bit literal field that becomes nanoinstruction bits
  11:4: a truth table in LOADA and LOADB.
- **ARG-INSTR** — the microword bit that XORs the nanoinstruction
  literals with the Y-bus.
- **Bank register** — the two micro-address bits 17:16 kept by the
  BANKSW PAL; a trap sets them and a literal branch reloads them, but they
  do not address the control store. *Inference:* meant for a deeper
  store than the board fits.
- **Branch-address bus (BR BUS)** — the 18-bit bus that supplies branch
  addresses to the sequencer: from the literal, the dispatch register or
  a trap vector.
- **Bypass** — the Y-bus source that passes the D-bus around the ALU.
- **CCEN, CC** — the 2910's condition enable and condition inputs; the
  CM-2 drives CCEN with the selected condition.
- **CMIS** — the Connection Machine Instruction Set: macroinstructions,
  callable from IMPs, that drive the processor chips, SPRINT, the FPU and
  the cube wires directly (manual chapter 14).
- **Condition latch** — the per-processor latch, loaded from a flag by
  LOADB, that decides whether a STORE takes effect in that processor.
- **Condition multiplexer** — the 16-input selector driven by BR-CNTL.
- **Constant net** — a net tied to a fixed level, so it never changes.
- **Control store** — the sequencer's writable microinstruction memory.
- **D-bus** — the ALU's external input bus.
- **Dispatch code** — the 12-bit number in bits 31:20 of a
  macroinstruction's first FIFO word; it is also the address of the
  routine's dispatch-table entry.
- **Dispatch cycle** — the microcode loop that waits for a FIFO word and
  calls the routine its dispatch code selects.
- **Dispatch register** — the register, loaded from the Y-bus, that can
  drive the branch-address bus; used for every computed branch.
- **Dispatch table** — addresses 50-1,299, one entry per dispatch code:
  a jump for each code whose routine is in the layout loaded, a trap
  otherwise.
- **ENC-FLD-A, ENC-FLD-B** — encoded control fields for actions that are
  never needed in the same word.
- **FEBI** — the Front-End Bus Interface, the board in the front end
  through which the host reaches the sequencer's FIFOs and registers
  (manual section 10.1).
- **Flag** — a one-bit register in a processor; one is the ALU's third
  input, and the carry is written to one. Flags 0-3 are carry, context,
  test and overflow (section 3.11).
- **Horizontal microcode** — microcode whose words have many independent
  fields, each driving hardware directly.
- **IDT49C402A** — the 16-bit ALU slice; two form the sequencer's ALU.
- **IDT49C410A** — the 16-bit 2910-compatible microprogram sequencer
  chip.
- **IMP** — an Internal Macroinstruction Procedure: a sequence of
  macroinstruction calls stored in the scratch RAM and run by a microcode
  routine (manual chapter 13).
- **INSTR<16:0>** — the nanoinstruction: 16 bits plus a parity bit.
- **LIT, LIT-VERT** — the 32-bit microword literal and the selector that
  divides it into subfields.
- **MADDR** — the 20-bit memory address broadcast to the array.
- **Micro-address (UA<17:0>)** — the 18-bit address of the microword the
  control store delivers next: 16 bits from the IDT49C410A, which address
  the 64K-word store, and 2 from the BANKSW PAL, which the host sees but
  the store ignores.
- **Micro-PC** — the IDT49C410A's microprogram counter: a 16-bit
  register that holds the address after the one just issued.
- **Microcontroller, UCC** — other names for the sequencer: the CMIS and
  IMP manuals say microcontroller, the driver says UCC.
- **Microinstruction, microword** — one 128-bit word of the control
  store, executed in one cycle.
- **NA/TA buffer** — the next-address/trap-address path onto the
  branch-address bus.
- **NA-SF, COUNT-SF** — the next-address and loop-count subfields of the
  literal (LIT-VERT 3).
- **Nanoinstruction** — the instruction broadcast to the processor chips
  in each cycle: a 3-bit opcode and 16 instruction bits plus a parity
  bit.
- **Net** — a named wire on the schematics; a trailing H or L gives its
  active level.
- **NEWS** — grid communication between neighbouring processors (north,
  east, west, south); between chips it uses the cube wires (manual
  section 7.3).
- **Nexus** — the programmable switch that connects front ends to
  sequencer sections (manual section 3.3).
- **Odd flip-flop** — sequencer state that alternates between cycles;
  used for half-memory writes and, if OP6 is ROUTE (an inference;
  section 3.11), ROUTE's bit 15.
- **PAL** — programmable array logic: a small programmable logic chip.
  The drawings give each PAL's pins but not its programmed equations.
- **Paris** — the front-end library of parallel operations that user
  programs call; it issues macroinstructions (manual chapter 19).
- **Pipeline register** — the register holding the microword being
  executed.
- **Register/counter (R)** — the 2910's loop counter, also a branch
  address for JSRP and JRP.
- **Registered** — passed through a clocked register, so it changes only
  at a clock edge.
- **RUG** — the processor chip's block of registers, and the
  nanoinstruction that reaches it.
- **SPRINT** — the floating-point interface chip shared by a group of
  processor chips; it moves operands between the bit-serial memory and
  the FPU (manual chapter 6).
- **Synthetic microword** — an example word built for this document, not
  taken from TMC microcode.
- **Tick** — one period of the sequencer's high-speed clock; a normal
  microcycle is 4 ticks.
- **Trap, trap vector** — a forced branch to one of the addresses
  0xFFF0-0xFFF7 on an error, a forced trap or a host request; the host
  sees the micro-address as 0x3FFF0 + n.
- **Truth table** — the 8-bit encoding of a three-input Boolean function
  used by the processor ALU, indexed by 4A + 2B + F.
- **UCSR0** — microcontroller status register 0: the host-visible
  register with the run, reset and trap-request controls and the
  time-sharing state (manual section 10.2).
- **Y-bus** — the bus after the ALU, from which most sequencer registers
  are loaded.

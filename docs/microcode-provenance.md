# Microcode provenance

This document tells where the CM-2 microcode that cm2 studies comes from.
It covers the archives that hold it, the surviving pieces of what built
it, and how Thinking Machines' own assembler, run inside an emulator,
rebuilds all three shipped CM-2 control-store images from those pieces,
byte for byte. It is written for a developer new to the project and
reads as one story. It records no measurements of its own. The
measurements, with their dates, hosts, methods and tool versions, are in
the [research survey](research-survey.md), and the procedures are in
[research methods](research-methods.md). What the microcode does is
explained in the [microcode companion](cm2-manual-microcode.md) of the
reference manual, and how well each fact about the machine is supported
in the [evidence map](evidence-map.md).

## Conventions

- **Citations.** [survey §18.2] names a section of the research survey,
  [methods §4.4] one of research methods, [manual §15.2] one of the
  reference manual, [cm2-manual.md](cm2-manual.md), and [companion §5] one
  of its microcode companion. "The records" means the dated sections of
  the research survey. Every number here is taken from the section cited
  with it.
- **Archives** are named by the survey's keys [survey §1]. ARC61 is
  Bitsavers' `cmss61.zip`, ARC611 is `cmss611.zip` and ARC612 is
  `cmss612.zip`. As in survey §16 and §18, a "tape 1" path is relative to
  the `cm-required` tree of CMSS 6.1 tape 1, and a "tape 2" path to the
  `cm-optional` tree in file 2 of tape 2; both tapes are in ARC61.
- **TMC** is Thinking Machines Corporation, which built the CM-2 and its
  software.
- **Labels**, as in the manual. *Inference:* marks a conclusion that no
  source states. *Unknown:* marks something that no source settles.
- **Proprietary material.** Nothing here is text from TMC, from Sun, or
  from Lucid, whose Lisp system TMC's tools run in (section 2.6). File,
  routine, patch and field names appear only as identifiers. Which
  dispatch code selects which routine is recorded in the symbol file,
  `paris-ucode.mis`, and is not repeated here [companion §7].
- **Terms.** Section 2 explains the terms the rest of the document uses;
  section 2.6 covers TMC's software and its build.

## Contents

1. [In brief](#1-in-brief)
2. [What the microcode is](#2-what-the-microcode-is)
3. [Where it came from](#3-where-it-came-from)
4. [The pieces assembled](#4-the-pieces-assembled)
5. [How the rebuild is done](#5-how-the-rebuild-is-done)
6. [The accounting](#6-the-accounting)
7. [What is missing or unexplained](#7-what-is-missing-or-unexplained)
8. [What the rebuild is used for](#8-what-the-rebuild-is-used-for)
9. [How to reproduce it](#9-how-to-reproduce-it)

---

## 1. In brief

- **The sources are incomplete.** The surviving microcode sources cover
  every module of the image but five. A module is one assembled
  microcode routine (section 2.5). The five come from one file, TMC's
  WTL3164 functions file, which is one of six files in a directory that
  survives only in compiled form [survey §18.2, §18.5].
- **TMC's compiled files fill the gap.** A compiled microcode file holds
  the words TMC's assembler produced when the file was compiled
  [survey §18.1].
- **TMC's own tools rebuild all three images.** TMC's assembler and
  linker survive loaded in a saved Lisp image, the `lisp-paris` band.
  Run inside that band under QEMU, they rebuild all three shipped CM-2
  control stores byte for byte [survey §18.2, §18.3]:
  - the image on tape 2, from the sources and the six compiled WTL3164
    files, with no patches;
  - ARC611's image, from the same inputs with its patches 1-16;
  - ARC612's image, from the same inputs with its patches 1-21.
- **Every difference has a named cause.** Each word that differs between
  one image and the next comes from a named patch [survey §18.3].
- **The assembler checks cm2's field table.** Each word of the tape 2
  image, decoded with cm2's field table and assembled again by TMC's
  assembler, comes back bit for bit, except the words of the dispatch
  tables (section 2.4) [survey §18.4].

## 2. What the microcode is

### 2.1 Microcode and the control store

The CM-2's processors hold data but no program. A front-end computer
sends each parallel operation as a command, a **macroinstruction**, to a
**sequencer**. The sequencer is a small microprogrammed computer that
carries out each command by broadcasting instructions to the processor
chips [companion §1.1].

The sequencer's control program is its **microcode**. It is kept in a
fast memory, the **control store**, whose words are 128-bit
**microwords**. Each microword is divided into **fields**, and each field
drives one piece of hardware directly [companion §1.3, §3]. The control
store has 65,536 addresses [companion §6]. The microcode is not built
into the machine: the front end loads it into the control store at cold
boot [companion §6].

User programs call **Paris**, a library on the front end, which writes
the macroinstructions that microcode routines carry out
[companion §1.2]. The image files are named after it.

### 2.2 The image and its two layouts

The control-store image is the file `paris-ucode.cs`. It holds one
**pool** of compiled microwords and two **address maps**. Each map gives,
for each of the 65,536 control-store addresses, the index of a pool word,
or marks the address unused [survey §6; manual §15.2; companion §5].

The two maps are two **layouts** of the control store, built from one
pool:

- the **primary layout** is the linker's build for the WTL3132
  floating-point chip, and is loaded on machines without a WTL3164;
- the **alternate layout** is its build for the WTL3164, and is loaded on
  machines with WTL3164 FPUs [survey §16.4 finding 39; companion §5].

Routines that need a WTL3164 exist only in the alternate layout, and
routines for the WTL3132 only in the primary one. Routines common to both
mostly sit at the same addresses [survey §13]. In ARC611's image the pool
holds 79,031 microwords. The primary layout uses 60,812 addresses and the
alternate 63,342, and the maps differ only in the dispatch table, 50-1,299,
and in a block of floating-point and transposer routines in the upper part
of the store [survey §6]. The host loader, `coldboot-paris`, chooses a
layout and writes it into the control store word by word [companion §6].

### 2.3 The companion files

TMC's image writers write three more files beside the image:

| File | What it holds | Described in |
|---|---|---|
| `paris-ucode.mis` | the **symbol file**. For each routine it gives the name, the **properties word** (flags and counts that describe how the routine is called and takes its arguments), the dispatch code (0 if none) and four addresses in each layout. Its 5,751 entries also include markers, such as the trap vectors | [manual §15.3; companion §7; survey §6, §16.4 finding 39] |
| `paris-64-ucode.s` | assembler source that defines one constant for each of the 4,392 routines that the properties word marks callable inline from an IMP and the alternate (WTL3164) layout holds, holding the routine's IMP inline entry in that layout; the CM Fortran run time links it, and the Paris libraries do not use it | [manual §12.1; survey §3.3, §71 finding 12] |
| `trap-table.traps` | the **trap table**: one line for each microword that raises an error, with its address in each layout and the index of its error message | [manual §15.3; survey §16.4 finding 40] |

The same directories hold IMP libraries (`*.ilb`), procedures that are
downloaded into the sequencer's scratch RAM on demand [manual §13.6,
§15.5]. They are not part of the control-store image and are not covered
here.

### 2.4 Dispatch codes and the dispatch tables

The first word of a macroinstruction carries a 12-bit **dispatch code**.
The sequencer calls through the code, so the code is the control-store
address of the routine's entry in the **dispatch table**
[companion §4.4, §7]. In each layout, addresses 51-1,155 hold the table,
one word per dispatch code. The entry for a code jumps to its routine's
first address in that layout; an entry whose routine is absent from the
layout, or that no routine claims, forces a trap. The same trap word
fills address 50 and addresses 1,156-1,299 [companion §4.5].

The linker builds the whole range 50-1,299 of each layout as one
dispatch-table module, from two template words, without passing it
through the assembler [survey §16.4 finding 41]. This matters in
section 8.1. The symbol file is the reference for which code selects
which routine [companion §7].

The variants of the **dispatch cycle**, the loop that waits for a
macroinstruction and calls its routine through the dispatch register,
are routines of their own [companion §4.4]. Patch 20 of ARC612 changes
routines that, by their names, belong to the cycle (section 6.2).

### 2.5 How an image is built

TMC's tool chain builds an image in three steps:

1. **Assemble.** The assembler turns each microcode routine into a
   **module**. A module carries its words, its **entry specification**,
   its **public labels** and its **fixups** [survey §18.1]:
   - the entry specification describes how the routine is called: its
     argument list and argument registers, and the properties word of
     the symbol file [survey §18.2, §18.5];
   - the public labels are the module's exported names, the ones other
     modules can refer to;
   - the fixups mark the places where the linker writes an address once
     it knows where each module lies [survey §13, §18.4].
2. **Link.** The linker places the modules in both layouts, primary
   first, and builds a dispatch table for each. It then runs post-link
   passes over the shared pool. One of these passes lengthens the cycle
   of certain words [survey §16.4 finding 42; companion §5].
3. **Write.** The image writers write `paris-ucode.cs` and its three
   companion files [survey §16.4 findings 39, 40; §18.2].

Where this document says routine, it means a module. The records count
1,379 Paris modules [survey §18.1] and 5,751 symbol-file entries
[survey §6]. They do not relate the two counts.

### 2.6 TMC's software and its build

TMC's microcode tools are Lisp programs, and the rest of the story
depends on how TMC built and shipped Lisp software. These terms recur:

| Term | Meaning |
|---|---|
| **Lucid** | The Lisp system TMC's tools run in. Its banner names it Sun Common Lisp 4.0.1 of 6 July 1990, but its compiler and fasl loader are Lucid's, and the records and this document call it Lucid Common Lisp 4.0.1 [survey §17, §17.1, §17.3; methods §4.2]. |
| **fasl** | A compiled Lisp file. It holds SPARC machine code and the constants that code uses, written by Lucid's compiler. TMC's fasls carry the suffix `.sbin4` [survey §17.1; methods §4.2]. |
| **band** | A saved Lisp image: a SunOS SPARC executable holding Lucid with TMC's software already loaded. The word is the one TMC's installation guide uses [survey §17.1]. |
| **file set** | A group of TMC's files that the build loads as a unit. The microcode is 19 file sets [survey §18.2]. In ARC611 and ARC612 each patch set is a file set too, whose file `def-file-set.lisp` gives the loading order [survey §18.3]. |
| **build description** | Tape 1 `lcmw/6-1/`: the description of the band's build, which lists its file sets in loading order [survey §18.2]. |
| **release database** | The build description's record of which version of each file set the build uses [survey §18.2]. |
| **CMSS, CMOST** | CMSS 6.1 is the base release of TMC's CM system software [survey §11]. CMOST is the CM operating system [manual §16.1]; CMOST 6.1.1 and 6.1.2 carry runtime version 6104 [manual §15.1], the version of the image on CMSS 6.1 tape 2 [companion §7]. |
| **version** | Runtime and microcode versions are four-digit numbers such as 6104 [manual §15.5]. TMC's directories carry such a number after an `f`, as in `f6101` or `f6104`. The image on tape 2 lies in a directory `f6104`, and this document calls it the **tape 2 f6104 image**. ARC611's image has the same runtime version, 6104; following the survey, this document calls it the **6.1.04 image** [survey §13]. |
| **patch** | A Lisp file that, when loaded, redefines microcode routines or front-end Lisp. A **patch set** is the patches of one release, loaded in order [survey §18.3]. |
| **patch number** | A patch's position in its patch set, not counting the patch tracker and the relink step. It matches TMC's patch level: the band reports Paris patch level 7 [survey §18.3]. |
| **patch tracker** | The file loaded first from each patch set. The records do not describe what it does [survey §18.1, §18.3]. |
| **relink step** | The file loaded last from the ARC611 and ARC612 patch sets. The records do not describe what it does beyond its name [survey §18.3]. |
| **corpus check** | A run of `lfasl.rb check`, cm2's fasl reader, over every fasl unpacked into the local archive, to test the reader [survey §16.10, §17.6; methods §4.2]. |

---

## 3. Where it came from

### 3.1 The archives

Three Bitsavers archives hold the material. Each is a ZIP file of tape
images read from TMC's distribution tapes, together with the reading
logs, and for two of them an extracted file tree [survey §3.1].

| Key | Archive | What it is | Bytes | SHA-256 |
|---|---|---|---:|---|
| ARC61 | `cmss61.zip` | the CMSS 6.1 base tapes, tape 1 and tape 2 | 296,751,809 | `ddf21d8b1671fbb4735a88f1bc3411e9cf019be00808cd6e8247e8c63ea7739a` |
| ARC611 | `cmss611.zip` | CMOST 6.1.1, runtime version 6104 | 60,615,199 | `85ca0e104342fcacda988acad8a2625997ddd231223b2534671c715cee9553f1` |
| ARC612 | `cmss612.zip` | the CMOST 6.1.2 tape, the same runtime version | 124,283,886 | `bdd2e67f227938a89426c84011eb501a4f78b9e453b062d85f43b3b9af71ab54` |

[survey §1, §11, §12, §18; manual §15.1]

All three archives are kept in the private `historical/` repository,
under `historical/archive/`, and nowhere else in cm2's tree.

### 3.2 ARC61: the CMSS 6.1 base tapes

ARC61 holds raw images of both tapes. Each tape was read three times, and
each reading is kept with its log. Tape 2 also comes as a `burst/`
directory of numbered files [ARC61 `cmss61/tape2/burst/`], which the
survey lists as burst files without describing them [survey §3.1].
*Inference:* they are tape 2's files, split out one per tape file. The
survey's measurements use the `.tap` image instead [survey §13, §17.1].

The images are in the SIMH tape format. Each record in the format is
stored with its length before and after it, and a record of length 0 is
a tape mark. Wherever the read failed, these images hold the length word
0xFFFF twice with no data between, which the reading's log counts as one
record [survey §11, §41].

**Tape 1** is the `cm-required` part of the release. The survey uses the
first of its three readings, `cmss61/tape1/cmss61tape1.tap`
[survey §11]. It holds, among much else:

- a sample machine configuration [survey §11];
- the band's build description, `lcmw/6-1/`, with its release database
  [survey §18.2];
- the first Paris patch set, `patch/paris/f6104/` [survey §18.1].

Tape 1's third file is a tar archive of the runtime, and `tar` reports it
damaged [survey §11]. The first reading's 17 failed reads in it cost
it 512 bytes each, counted between its headers. With a block of zeros
for each failed read, all 1,361 headers sit where they belong, and eight
members are short [survey §41]. Record content or the members'
structure shows that each failed read lost one record at nine of the 14
places where the reading failed. At the other five, in `cmchmod` and
`qdev`, it shows each member's total, and one record at each place rests
on an inferred split. The tape's other two readings lost all but two of
the records the first reading lost, so merging the three completes only
`sys/sun4-4.1/conf.c` and leaves seven members short [survey §42].

**Tape 2** (`cmss61/tape2/cmss61tape2.tap`, SHA-256
`9beec4b19c29be36d0326e47988fb95ef7326b7772b2b5b5a831cc9b85d27e90`) is the
`cm-optional` part [survey §13]. It holds two files that matter here:

- **File 1**, `bands.sun4`, is a tar of four compressed Lisp images
  [survey §17.1]. Section 4.3 describes them.
- **File 2** is a tar of the `cm-optional` tree, with Lisp sources and
  compiled files (SHA-256
  `8fa76f7d011acf60dfc20f20ccb32106bf3779c0360e29fd032cd57fa2fa05da`).
  Among them are the microcode sources and a build of the 6104 image
  [survey §13]. `tar` extracts all 1,910 members the archive lists, then
  stops with a damaged-archive error [survey §13]. One extracted
  compiled file, `utilities/f6102/cm-types.sbin4`, is damaged: from
  offset 0x400, inside its last definition, it holds a path name
  followed by NUL bytes, and it has no trailer [survey §17.6].

### 3.3 ARC611: CMOST 6.1.1, runtime 6104

ARC611 holds a tape image (`cmss611.tap`), a tar file (`cmss611.tar`),
a read log and an `extracted/` tree [survey §3.1]. The read log reports
no errors in file 0, and "more than 10 sequential errors" in file 2
[survey §3.1]. The tree holds [survey §3.2, §18.3]:

- `cm-runtime-6104/microcode-cm2/` and `microcode-cm200/`: the shipped
  images and their companion files, one set for each machine type;
- `cm-runtime-6104/etc.sun4/coldboot-paris`: the host loader;
- `cm-runtime-6104/sys/`: the SunOS device driver;
- `cm-optional/uc-assembler/beta/f6101/`, `mop/beta/f5300/` and
  `min-mic/f6102/`: the assembler and its macro layers, as compiled files
  only;
- `cm-required/patch/paris/f6104/`: the second Paris patch set
  (section 4.4).

### 3.4 ARC612

ARC612 holds a tape image, a tar file, a second tape image, logs and an
`extract/` tree [survey §3.1]. Its runtime version is also 6104. Its
`paris-ucode.cs` has the same size as ARC611's, and its `paris-ucode.mis`
differs by 7 bytes [survey §3.3]. Its `cm-required/patch/paris/f6104/`
holds the third Paris patch set (section 4.4). It has no `cm-optional`
tree, and its tape has read errors [survey §18.2].

### 3.5 The three shipped images

| Image | Path | File date | `paris-ucode.cs` SHA-256 | Pool words |
|---|---|---|---|---:|
| tape 2 f6104 image | tape 2 `macrocode/cm2/paris/f6104/paris-ucode.cs` | 1991-09-24 | `c08be7521c057f4c230775fca6e2580650f98ad6a97f97973d2cbd2df30e1150` | 79,028 |
| ARC611 6.1.04 image | ARC611 `cmss611/extracted/cm-runtime-6104/microcode-cm2/paris-ucode.cs` | 1992-01-21 | `d7186c7e333c176e61382ae0431af16fef73bf252ef54a3bb4ddd92df8f2e12e` | 79,031 |
| ARC612 | ARC612 `cmss612/extract/cm-runtime-6104/microcode-cm2/paris-ucode.cs` | 1992-06-24 | `b0df6adb8184a078e10fb5d2068dfcf01f7cfecaea2edb40ae210c87c42f4947` | not recorded |

[survey §6, §13, §18, §18.2]

The companion files that the survey hashes are listed below:

- the tape 2 f6104 image's `paris-ucode.mis`
  (`d3808ed97ccacd9ad06b01fc567ad1d73b3ea19e6000df3e2746749ad44d438a`)
  and `paris-64-ucode.s`
  (`c4d8595aa52b6afb0d72f70393339fd92758ad341ee2427d866a42203e0289bb`)
  [survey §18];
- ARC611's `paris-ucode.mis`
  (`92db8e6286ebc2009ff2a470c3bd4abdd14f2d2e35fa60deecdb2532e0cc607e`)
  and `trap-table.traps`
  (`33bff946657bfce5e8e2b8024342c9d6a17ed98501abf4aabe50f84ac4011fda`)
  [survey §13, §16].

The ARC611 image is the one the manual and its companion describe
[companion, Conventions]. ARC611 also ships a CM-200 image,
`microcode-cm200/paris-ucode.cs`
(`48541701b7ffda65a8a4f29215f401d374cd2d066e8caaf8fa4609e797cb33a3`)
[survey §16]. The records do not rebuild it (section 7).

A fourth control store, never shipped as a file, also matters: the one
held in the `lisp-paris` band. Written out, it has SHA-256
`9fa6d4e82d0911de4e861ebf4be5a57b666f026856781755b18b678cda7caff0`
[survey §18.1].

---

## 4. The pieces assembled

### 4.1 The microcode sources

TMC wrote its microcode in Lisp-based assembly languages, as Lisp source
files [manual §15.4]. Tape 2's `cm-optional` tree holds those sources:

- the microcode under `paris/hardware/` and `cmis/uc/`;
- the minimal assembler under `uc-assembler/beta/minimal/f6101/`. It
  includes the linker (`cm-link.lisp`, `link-paris.lisp`), the image
  writer (`write-microcode.lisp`), the assembler's model of the control
  store (`cs.lisp`) and its field addressing (`minimum-assembler.lisp`)
  [survey §13, §16].

The microcode is 19 file sets of the band's build description, which
lies on tape 1 under `lcmw/6-1/`. Each file set is loaded at the version
the release database names (section 2.6) [survey §18.2].

Lucid records which file defined each module. By that record, 124 source
files that survive on tape 2 define 1,666 of the band's 1,675 modules.
The other nine come from four files that have no source on either tape
[survey §18.2]:

- the WTL3164 functions file, which defines the five WTL3164 routines;
- three of the tape 1 patches (section 4.4).

### 4.2 TMC's compiled files (fasls)

TMC's fasls (section 2.6) were written by Lucid Common Lisp 4.0.1 for
SPARC [survey §17.1]. The local archive holds 962 `.sbin4` files
unpacked from the archives. Every one names the same fasl version, 4.001
of 900702, and the same compiler version, 4.0.1 [survey §17.1].

**What a fasl of a microcode file holds.** TMC defines a microcode
routine with the form `DEFUCODE`, which assembles the routine when Lisp
macroexpands it. Macroexpansion happens when the file is compiled, so a
compiled microcode file holds the words that TMC assembled at that time.
Loading the file's `.lisp` source instead assembles the words again,
with the assembler and macros of the Lisp that loads it [survey §18.1].
A fasl can therefore stand in for a lost source, at the level of the
words it produced.

A fasl is SPARC code that runs when loaded. It is never loaded on the
host, and is loaded into a Lisp only inside an emulator
[methods §1, §4.2]. On the host, cm2's fasl reader `research/lfasl.rb`
reads fasls as data (section 4.6).

### 4.3 The `lisp-paris` band

Tape 2's file 1, `bands.sun4`, holds four bands (section 2.6), each a
statically linked SunOS SPARC executable [survey §17.1]. This story uses
one of them:

| Band | File date | Compressed SHA-256 | Expanded SHA-256 |
|---|---|---|---|
| `lisp-paris` | 1991-11-05 | `56face656547913a9091d26ec91da8c627daa255d35e8486cdaa356eb6624acb` | `8415911825fe22ca70bfd655f7042249975edd7fdfa19939c403a9881c731941` |

[survey §17.1]

Its banner and version strings identify Sun Common Lisp 4.0.1 of 6 July
1990, with fasl writer version 4.001; this is the Lucid release that
wrote TMC's fasls (section 2.6) [survey §17.1]. The band holds:

- Paris, the CM interface and the diagnostics [survey §17.1];
- Lucid's compiler and fasl writer [survey §17.1];
- TMC's microcode assembler, linker and image writers [survey §17.1,
  §18];
- the 62 microword field structures that Lucid built when TMC's
  field-definition file was loaded [survey §17.5];
- every Paris microcode file set as assembled modules: 1,379 modules, of
  77,531 words before linking, plus 296 diagnostic modules
  [survey §18.1];
- Lucid's record of which file defined each module [survey §18.2].

At start-up the band loads TMC's patch tracker and patches 1-7 from
tape 1. Relinking its modules unchanged and writing the image reproduces
the band's own control store byte for byte [survey §18.1]. The bands
hold no licence key, host check or authorization prompt that a search
finds, and none appears when two of them run [survey §17.1].

### 4.4 The patch sets

TMC shipped fixes as patches, in three patch sets. Section 2.6 explains
patches, patch numbers, the patch tracker and the relink step.

| Set | Location | Contents | Patches |
|---|---|---|---|
| tape 1 | tape 1 `patch/paris/f6104/` | the patch tracker and patches 1-7, as fasls; three of the seven have no source on the tape | 1-7 |
| ARC611 | `cmss611/extracted/cm-required/patch/paris/f6104/` | 37 files: a newer patch tracker, patches 1-16 as source and fasl, the relink step | 1-16 |
| ARC612 | `cmss612/extract/cm-required/patch/paris/f6104/` | 48 files: ARC611's tracker, patches and relink step; changed versions of patches 15 (`rank-patch`) and 16 (`send-to-shared-queue-patch`); patches 17-21; an object file for patch 11, `cvpm-patch.o` | 1-21 |

[survey §18.1, §18.3]

ARC611's patches 1-7 are the tape's: their fasls are byte-identical to
the ones the band loads. ARC611 also supplies the sources that the tape
lacks for three of them: `ts-ucode-patch.lisp`,
`sprint-delivery-setup-patch.lisp` and `fb-ucode-patch.lisp`. ARC612's
copies of these three sources are byte-identical to ARC611's
[survey §18.3]. In ARC611 and ARC612, the file `def-file-set.lisp` gives
the patches' loading order (ARC611 SHA-256
`636e7fa88ad81ee128230b983bec900d6a61a93b79d6ff75f8c17f9f0d54e349`,
ARC612 `1fccf7beb47f6b6ffcb2719fe8f162f4e81507d20114ad2536b226e0a3034399`)
[survey §18.3].

### 4.5 The environment: Lucid, SunOS and QEMU

The band is a SunOS 4 SPARC program, so it runs only inside an emulated
SunOS machine [methods §1]:

- **Lucid Common Lisp.** The Lisp is the band itself: Lucid's runtime,
  compiler and loader are part of the image [survey §17.1].
- **SunOS 4.1.4**, installed as methods §6.1 describes, running on QEMU's
  model of the SPARCserver 600MP [survey §17; methods §6.3].
- **QEMU 11.1.2**, built from its release tarball (SHA-256
  `731b5681e4bb18be313231579b8efd0296c5b015fa36dc533874b639ba838016`)
  with these patches [survey §17]:
  - the `cm2-qemu` patches 0001 (VME) and 0002 (MXCC), at commit 1008103
    of the archived patch-set repository, cm2-qemu-patches;
  - one further local patch, `0003-fsr-rd.patch` (SHA-256
    `2ef7ea0f9b7f28e10752038916a3d8e19035d66db5fd4e827bd1dc4187cf9694`),
    kept in `historical/scripts/lucid-qemu/`.

The local patch is needed because the band's C library and Lucid's
runtime encode the SPARC instruction STFSR with a nonzero `rd` field,
while QEMU accepts STFSR and LDFSR only with `rd` 0. The SPARC V8
architecture manual gives the two instructions an `rd` field their
descriptions never use, and says that unused fields are ignored. The
patch therefore makes QEMU accept any `rd` for these two instructions on
32-bit SPARC [survey §17.4]. *Unknown:* whether the SuperSPARC chip
itself ignores the field [survey §17.4].
The cm2-qemu fork carries the same change as its commit 9, so
the launcher's QEMU runs the band without the local patch.

### 4.6 cm2's own tools

These tools are in the tree, under `research/` [methods §4]:

| Tool | Role in this story |
|---|---|
| `research/csimage.rb` | measures the structure of a `paris-ucode.cs` image (its pool, maps and parity) and relates it to its symbol file [methods §4.1; survey §6] |
| `research/lfasl.rb` | reads Lucid fasls as data. Its `fields` command extracts the microword field definitions from TMC's compiled field-definition file, and its `check` command, run over the whole archive, is the corpus check (section 2.6) [methods §4.2; survey §13, §16.10, §17.6] |
| `research/microword-fields.txt` | cm2's **field table**: every microword field's position, width and codes, in our own words, each with its source [methods §4.3; survey §13, §16.9] |
| `research/ucdecode.rb` | decodes microwords with the field table, and checks an image against plan gate G1, whose criteria test that a field layout explains the image. The rebuild's host-side scripts load it as a library [methods §4.3; survey §13, §18] |
| `research/qemu/` | runs SunOS under QEMU: install, boot, console and monitor helpers [methods §6] |

The scripts that do the rebuild itself, with the guest's outputs,
QEMU's local patch and a scratch reader of Lucid heap images, are kept in
the `historical/` repository rather than cm2's tree; section 9 lists them.

---

## 5. How the rebuild is done

### 5.1 The guest and its isolation

TMC's assembler, linker and image writers run inside the `lisp-paris`
band, in the SunOS guest of section 4.5 [survey §18]. The guest is set
up to keep historical code away from the host [survey §18;
methods §4.4]:

- **A throwaway disk.** The guest runs on a throwaway overlay of its
  system disk. The ARC612 runs use a fresh overlay of their own
  [survey §18, §18.3].
- **No network.** The guest has no network connection [survey §18].
- **CD images in.** Archive files reach the guest on ISO 9660 CD images
  made on the host [methods §6.2]. The tape 1 and tape 2 trees go in as
  two ustar archives, `cmreq.tar`
  (`fa731d4acadbf827551ff7c7f89812a7f987712e78b7b5806697c70a56fad4db`)
  and `cmopt.tar`
  (`fc7954c17870fe0e5220c8ad1fe52883872f1f468687ade91b8897f1c1c01c53`),
  which share one CD image with the bands
  (`976a731055e0e812e1b9ca86f76076642266e78488b84b5be4f9452c03d3de8e`).
  The ARC611 and ARC612 patch trees are extracted on the host as data,
  inventoried by SHA-256, and go in on two further CD images
  (`850cab394e38cf73de7e86852143c44a9db808c55c0d8e67f4e40337d705b8bc`,
  `795248a95c545a8f640efbeb1327a3ebd6abfd7982b1da8e5c0e8fcacb604b94`)
  [survey §18].
- **A raw disk out.** Results come back on a second raw disk that the
  guest writes with `tar`. The host reads them as data [methods §4.4].

### 5.2 The source run and the fasl run

The rebuild loads the 19 microcode file sets of the band's build
description, in that description's order and at the versions its
release database names. It then links and writes the image
[survey §18.2]. Two runs differ in which form of each file they load:

- the **source run** loads a file's `.lisp` source where it survives,
  and TMC's fasl where it does not;
- the **fasl run** prefers TMC's fasls throughout [survey §18.2].

Each run then loads the patch tracker and tape 1's patches 1-7, the
fasls the band itself loads, and repeats the comparison and the link
[survey §18.2].

In the source run, 343 files come from source. The six files of
`paris/hardware/wtl3164/f6101/` come from TMC's fasls, because their
source does not survive. One source file fails to load and two entries
are missed, with no module lost (section 7). In the fasl run, 349 files
come from fasls, and one, which has no fasl, comes from source
[survey §18.2].

Two comparisons judge the result:

- **Module by module.** Each re-created module is compared with the
  module of the same name already in the band. The test is that the two
  have the same words. TMC's own module-equality predicate also compares
  the entry specification and the order of the public labels, so a
  module assembled from source can fail it even when every word is equal
  [survey §18.2].
- **Byte by byte.** The written image is compared with a shipped image
  [methods §4.4].

The results [survey §18.2]:

- All 1,379 modules are re-created. Before the patches, 1,375 have the
  same words as the band's and 4 differ. After the patches, all 1,379
  match.
- **Without the patches, the rebuilt `paris-ucode.cs` is byte-identical
  to the tape 2 image**, in both runs: both address maps and all 79,028
  pool words. Its `paris-64-ucode.s` is identical, and its trap table
  differs only in the date line. Its `.mis` is identical from the fasl
  run; for the source run see section 6.4.
- With the patches, the rebuild is byte-identical to the band's own
  control store.

### 5.3 The patch runs

Both runs are repeated with ARC611's patch set loaded after the 19 file
sets: its patch tracker, patches 1-16 and the relink step, in that
order. The source run loads the patches' `.lisp` files and the fasl run
their `.sbin4` files. Every patch loads without error [survey §18.3].

- After patches 1-7, loaded from ARC611's sources, all 1,379 modules have
  the same words as the band's. The four that the patches change are
  also equal to TMC's modules by TMC's own predicate.
- **After patches 1-16, the image is byte-identical to ARC611's
  `paris-ucode.cs`**, in both runs. In the fasl run the `.mis` and the
  `.s` are identical too. In the source run the `.s` is identical and
  the `.mis` differs only in properties words (section 6.4). The trap
  table differs only in the date line.

Both runs are repeated once more in a fresh guest overlay, with ARC612's
patch set loaded in its own order [survey §18.3]:

- after patches 1-16 the image equals ARC611's;
- **after patches 1-21 the image is byte-identical to ARC612's
  `paris-ucode.cs`**, in both runs, with the same pattern for the other
  three files.

---

## 6. The accounting

### 6.1 From tape 2 to ARC611 to ARC612

From the tape 2 image on, each control store is the one before it plus
a set of patches. The file dates put them in order:

```text
19 file sets (tape 2 sources, TMC's fasls for the six WTL3164 files)
  |
  v   link and write
tape 2 f6104 image ........................ 1991-09-24, 79,028 pool words
  |
  |   + tape 1 patches 1-7 (patches 2, 3 and 6 change four modules)
  v
the lisp-paris band's control store ....... band dated 1991-11-05
  |
  |   + ARC611 patches 8-16 (patches 9, 12 and 13 change 82 pool words)
  v
ARC611 6.1.04 image ....................... 1992-01-21, 79,031 pool words
  |
  |   + ARC612 patches 17-21 (patch 20 changes 26 words)
  v
ARC612 image .............................. 1992-06-24
```

[survey §17.1, §18, §18.2, §18.3, §18.5]

ARC612's versions of patches 15 and 16 change only front-end Lisp, so
its patches 1-16 give the same image as ARC611's [survey §18.3]. The
survey's summary: all three shipped control stores rebuild exactly from
the tape 2 sources, with TMC's fasls for the six WTL3164 files. The
tape 2 image needs those alone, ARC611 6.1.04 adds its patches 1-16,
and ARC612 its patches 1-21, with nothing left over [survey §18.3].

### 6.2 The patches that change words

| Set | Patch | What it changes |
|---|---|---|
| tape 1 | 2, 3 and 6 | four modules: WRITE-BETA-CHIP-STATE-TO-MEMORY-SLICEWISE, which patch 2 re-creates; SPRINT-DELIVERY-SETUP, from 194 words to 197; FB-UPDATE-HARDWARE; and FB-WAIT-UNTIL-STATUS |
| ARC611 | 13, `ucode-timing-patch` (dated 26 Nov 1991) | 73 pool words: CLK-CNTL 0 to 5, from 4 to 5 ticks. The words lie in the IMP stack read and write routines; the CMIS chip-slice read, write and send routines; the physical NEWS routines; the CMIS NEWS, select-processor and read-processor routines; and three stencil-load routines of the alternate layout |
| ARC611 | 12, `sram-maddr-patch` | 7 pool words: CLK-CNTL 0 to 5 in three CMIS map routines. In 3 of the 7, WCS-SP-1 also changes from 1 to 0, with parity |
| ARC611 | 9, `send-to-queue-patch` | 2 pool words, words 29 and 33 of SPRINT-QUEUE-INDEX-PROCESSOR: DP-SOURCE, DP-ALU, DP-B, LD-MADDR, BOUND-CHK and parity |
| ARC612 | 20, `ts-timing-patch` | 26 words, at the same addresses in both layouts, in seven routines that, by their names, belong to the dispatch cycle (section 2.4), which the survey calls the dispatch loop: HANDLE-FIFO-DRAIN, which empties the FIFOs for a context switch; START-NEW-TIMER-DISPATCH-LOOP; and the five DISPATCH-CYCLE-12-20 variants. 22 words change CLK-CNTL from 0 to 5. In four of the variants, one word takes its D-bus operand from the input FIFO instead of a 16-bit literal |

[survey §16, §18.2, §18.3, §18.5]

Notes on the table:

- The tape patches that define modules are `ts-ucode-patch` (one
  module), `sprint-delivery-setup-patch` (one) and `fb-ucode-patch` (two)
  [survey §18.2]. Survey §18.5 names patches 2, 3 and 6 as patches that
  change modules. *Inference:* the three names are patches 2, 3 and 6, in
  that order, by their names and by the files §18.5 lists for them
  (`time-sharing-uc`, `sprint-router` and `fb-ucode-new`); the records
  do not pair them explicitly.
- The 82 pool words of ARC611's three patches are 79 words in the
  primary layout, and those 79 plus 3 alternate-only words in the
  alternate layout [survey §18.3].
- `ucode-timing-patch` states that it lengthens cycles for the CM-200,
  yet ARC611's CM-2 image carries its changes too [survey §18.3,
  §16.3 finding 28].
- WCS-SP-1 is the assembler's mark of a cycle length it computed itself
  [survey §16.4 findings 42-43]. The three words that lose it in
  `sram-maddr-patch` had a computed length before the patch and a length
  the patch names after it [survey §18.3].
- The field names are those of the assembler and of cm2's field table.
  Their meanings are in companion §3. IMPs and CMIS, named in the routine
  groups, are layers of macroinstructions [companion §1.2], and NEWS is
  the processors' grid communication [manual §7.3].

### 6.3 The patches that change no word

- **Tape 1:** *Inference:* patches 1, 4, 5 and 7 change no word. Lucid's
  record attributes 1,666 of the band's modules to 124 files whose
  source survives on tape 2, and the other 9 to four files with no
  source on either tape, three of them tape 1 patches (section 4.1)
  [survey §18.2]. Patches 1, 4, 5 and 7 are neither: they are not on
  tape 2, and the tape lacks source only for the other three
  [survey §18.3]. So by that record
  they define no module of the band. The inference rests on two
  assumptions the records do not check: that the record names the last
  file to define each module, and that a patch that defines no module
  changes no word. The second would fail for a patch that changed the
  linker, a post-link pass or a macro.
- **ARC611:** the six of patches 8-16 other than 9, 12 and 13 change no
  word of the Paris image [survey §18.3].
- **ARC612:** patches 17-19 and 21 change no word of the Paris image.
  Its changed versions of patches 15 and 16 change only front-end Lisp
  [survey §18.3].

### 6.4 The symbol file's properties words

Every run reproduces the image exactly. The fasl runs also reproduce the
symbol file exactly. The source runs leave one residue in the symbol
file [survey §18.2, §18.3]:

| Source run against | Entries that differ |
|---|---:|
| the tape 2 `.mis` | 710 of 5,751 |
| ARC611's `.mis` | 707 |
| ARC612's `.mis` | 700 |

Every difference is in the properties word alone, the first number of
an entry. The source run gives 0x10000 (bit 16, callable with register
arguments) where the shipped file has 0x2000. The microwords are the
same [survey §18.2; manual §15.3].

The counts fit together [survey §18.2]:

- The tape 2 file has 715 entries with 0x2000. The 5 that the source run
  keeps are the five WTL3164 routines, which it loads from TMC's fasls.
- ARC611's file has 712 entries with 0x2000, all among the tape 2 file's
  715. The three of those 715 that it lacks have 0x10000 in ARC611, and
  TMC's own patch fasls reproduce that:
  - PHYSICAL-NEWS-INTERNAL and -ALWAYS-INTERNAL, which ARC611's later
    patches re-create;
  - WRITE-BETA-CHIP-STATE-TO-MEMORY-SLICEWISE, which patch 2 re-creates
    and which has 0x10000 in the band too.

*Inference* (the survey's): TMC's later macro layer, the one in the
band, gives new modules 0x10000, where the layer the f6101 fasls were
compiled with gave 0x2000. The 0x2000 entries reflect the older default,
not a deliberate setting [survey §18.2]. If it holds, it answers the
question survey §16.4 finding 39 left open: why 668 of the 1,069
routines with a dispatch code carry 0x2000.

*Inference* (not checked in the records): ARC612's symbol file differs
from ARC611's by 7 bytes [survey §3.3], read here as a difference in
file size. The source run's residue shrinks by 7 entries from ARC611 to
ARC612, and patch 20 redefines seven routines [survey §18.3]. Both
figures fit those seven routines taking 0x10000 in ARC612's build, as
other re-created routines do, if the file writes the properties word in
decimal: 0x2000 is 8192, four digits, and 0x10000 is 65536, five.

---

## 7. What is missing or unexplained

- **Six files with no source.** The six files of
  `paris/hardware/wtl3164/f6101/` survive only as TMC's fasls. One of
  them, the WTL3164 functions file, defines the five WTL3164 routines;
  by Lucid's record the other five define no module [survey §18.2]. No
  source for them is among the readable files of tape 2 or of ARC611's
  tape archive, and ARC612 has no `cm-optional` tree [survey §18.2].
  *Unknown:* whether the sources were on the unreadable parts of tape 2
  file 2, of ARC611's tape (whose file 2 has read errors) or of
  ARC612's tape. Survey §18.5 gives the five routines a
  word-level reconstruction (section 8.4); TMC's macro-level source is
  not recovered.
- **Read errors.** The damage recorded in the archives, from section 3:
  - SIMH failed-read markers in ARC61's tape images [survey §11, §41];
  - tape 1's runtime file, eight of whose members lost records in the
    first reading and seven in all three [survey §11, §41, §42];
  - tape 2 file 2, which ends with a damaged-archive error after its
    1,910 listed members [survey §13];
  - `utilities/f6102/cm-types.sbin4`, damaged inside its last
    definition [survey §17.6];
  - ARC611's tape, whose read log reports more than 10 sequential errors
    in file 2 [survey §3.1];
  - ARC612's tape [survey §18.2].

  None of the damage stops a rebuild: all 1,379 Paris modules are
  re-created and all three images rebuild exactly [survey §18.2,
  §18.3]. *Unknown:* what else the unreadable parts held.
- **A file that fails to load.**
  `mechanisms/f6101/cube-x-y-translations.lisp` fails to load in the
  source run. Two entries named with an explicit `.lisp` suffix are
  missed; the survey calls them twuffle entries, a name it does not
  explain. No module goes missing as a result [survey §18.2]. The records
  do not give the cause of the failure.
- **What the rebuild covers.** The records rebuild the CM-2 images and
  the 1,379 Paris modules. They do not rebuild ARC611's CM-200 image or
  the band's 296 diagnostic modules [survey §18.1, §18.2, §18.4].
- **Two counts not reconciled.** Survey §13 counts 101 primary and 197
  alternate branch words outside the next-address format, counting
  reachable words of the image in each layout. Survey §18.4 counts 198
  such words in the band's modules, counting each module word once. The
  records do not reconcile the two counts word by word [survey §18.4].
- **Compiler versions.** 388 of the 962 archived fasls give their
  compiler's date as 6 July 1990, the band's, and 574 give dates in
  1991. *Unknown:* whether those 1991 compilers differ from the band's
  in more than the date [survey §17.1].
- **Unchecked fasls.** The fasl reader has not been run on the 59 fasls
  left inside ARC611's ZIP or the 50 inside ARC612's [survey §17.6].
- **Assembler rules not fully read.** Survey §16.4 finding 48 lists
  assembler questions left open: the form behind 86 LOADA and LOADB words
  with a don't-care address, three 5-tick counter loads, and a full check
  of 449 named-length words. The rebuild reproduces these words without
  explaining them.

---

## 8. What the rebuild is used for

### 8.1 The field-table round trip

The rebuild shows that TMC's tools, given the surviving inputs, produce
the shipped images. The same tools can also check cm2's own reading of
the microword. In this **round trip**, every word of the tape 2 image is
decoded with cm2's field table into the assembler's per-word form,
naming fields that cover every nonzero bit and leaving parity to the
assembler. The band assembles the forms, and the results are compared
with the image bit for bit. The decoding uses only cm2's table and
decoder, never the band's field definitions [survey §18.4].

| Layout | Words equal | Outside the dispatch table |
|---|---:|---:|
| primary (WTL3132) | 59,559 of 60,809 | 59,559 of 59,559 |
| alternate (WTL3164) | 62,089 of 63,339 | 62,089 of 62,089 |

[survey §18.4]

- **The 2,500 words that differ** are exactly the two dispatch-table
  modules, addresses 50-1,299 of each layout (section 2.4). They are
  also exactly the words with LD-MADDR 0 and BOUND-CHK 0. The assembler
  forces BOUND-CHK to 1 whenever LD-MADDR is 0, and the linker builds
  the dispatch words without the assembler, so the assembler cannot
  express them. The field table states that rule [survey §18.4,
  §16.4 finding 41].
- **Code names.** A second pass, writing every value by the table's code
  name, gives the same result. One word for each of the table's 190 code
  names gives the table's value for every name. Six of those words
  differ, each by an assembler rule the table states [survey §18.4].
- **Random words.** Of 20,000 random words (seed 20261022), 12,395 come
  back bit-identical. 3,207 have REF-CNTL forced to 1, which is exactly
  the words where the table's refresh rule forbids refresh and the input
  had REF-CNTL 0. 4,398 are
  refused, which is exactly the words for which the table's cycle rule
  gives no length. So every bit position is encoded as the table says,
  including bits the image never sets [survey §18.4].

What this establishes, and what it does not [survey §18.4]:

- TMC's assembler and the table agree on the name, position, width and
  code names of every field the table defines, and on every bit. The
  table covers the image completely. TMC defines 62 fields and the table
  57; the table leaves out WORD0-WORD3 and the composite field DP-I.
- The agreement is partly circular. The table's fields cite TMC's own
  field definitions, and its refresh and cycle rules cite TMC's
  cycle-length code, which the assembler also uses. So the round trip
  validates cm2's transcription and decoder. The same holds for the
  comparison of `lfasl.rb fields` with the 62 field structures in the
  band [survey §17.5].
- It does not establish what the hardware does with any bit, what the
  code values mean beyond their names, or the overlay conditions; the
  assembler places a field under any literal format without checking.
  It says nothing about the CM-200 or other microcode versions.

### 8.2 The assembler as an oracle

Methods §4.4 makes the band's assembler a standing oracle. Two kinds of
question can be put to it, inside the guest of section 5.1:

- **Rebuilds:** does this source give this image?
- **Round trips:** does the assembler encode these fields the way the
  field table says?

[methods §4.4]

### 8.3 Corroboration of the next-address reading

The literal of a microword (bits 32-63) is divided in one of several
formats, which the LIT-VERT field selects [companion §3.6]. The field
table defines the next-address field, NA-SF (bits 32-49), only under
format 3. A **branch word** here is one whose sequencer instruction can
take the branch-address bus and whose branch source is not the dispatch
register. In the band's non-diagnostic modules, all 198 branch words
with LIT-VERT 0 or 1 carry a linker fixup on bits 32-49. TMC's tools
therefore treat those bits as the next address in those formats too
[survey §18.4].

This corroborates an inference drawn from three sources: the image and
the shuffle routines' source [survey §13, criterion 3], and the
sequencer's trap-mux PALs, which take LIT<17:4> but not LIT-VERT
[survey §14, sheet 22]. The inference is that the branch-address bus
takes the literal's low bits whatever LIT-VERT selects
[companion §3.6]. It remains an inference about the hardware: the
fixups show what TMC's tools assume, not what the board does.

### 8.4 Source for the routines that have none

For the five WTL3164 routines, survey §18.5 generates per-word source
with cm2's field table from the band's dump of their modules, whose
words are first checked against the tape 2 image. The generated file
decodes each word with the table, puts a label at every internal branch
target and gives a symbolic next address at every fixup. Some parts it
copies from TMC's modules instead of reconstructing them: the fixup
sites and their targets, the public labels and their order, each entry
specification with its argument list and argument registers, and the
properties word 0x2000 [survey §18.5].

Assembled in the band, the file reproduces all 1,853 words of the five
routines (274, 469, 274, 336 and 500), and the modules are equal to
TMC's by TMC's own predicate after linking. Linked in place of TMC's
modules, it gives an image byte-identical to the band's own relink.
With TMC's unpatched fasls loaded for the three files whose modules
patches 2, 3 and 6 change, the image is byte-identical to the tape 2
image [survey §18.5]. This is a word-level reconstruction, not TMC's
macro-level source. Being derived from TMC's microcode, it is kept in
the `historical/` repository, as
`historical/lucid-asm/roundtrip/showcase-wtl3164.lisp`, whose header
states that it is a reconstruction and not TMC's source.

### 8.5 The image cm2 describes

The manual's companion describes ARC611's 6.1.04 image
[companion, Conventions]. Survey §19 counts words of the same image for
the array design [survey §19.1]. The rebuild shows what that image is
made of, word by word: the tape 2 f6104 sources, TMC's fasls for the six
WTL3164 files, and the 6.1.1 patch set 1-16 [survey §18.3].

---

## 9. How to reproduce it

Methods §4.4 describes the procedure, and methods §6 the SunOS guest it
runs in. A reproduction needs the following.

**Inputs:**

- the three archives and the `lisp-paris` band, identified by SHA-256
  in sections 3.1 and 4.3;
- the SunOS 4.1.4 CD and the PROM image that methods §6.1 names.

**Tools in the tree:**

- `research/qemu/` installs SunOS 4.1.4 [methods §6.1] and boots the
  600MP model on an overlay [methods §6.3]. Files go in on CD images and
  come out on a raw disk [methods §6.2, §4.4].
- `research/microword-fields.txt` and `research/ucdecode.rb` decode the
  words for a round trip [methods §4.3].
- `research/lfasl.rb` and `research/csimage.rb` read fasls and images on
  the host [methods §4.1, §4.2].
- `research/test-lfasl.rb` and `research/test-ucdecode.rb` test the
  reader and the decoder; run them after any change to the tools or the
  table [methods §4].

**Tools outside the tree:**

- the `cm2-qemu` fork of QEMU (branch `master`), a separate repository
  [methods §6];
- the local patch `0003-fsr-rd.patch`, kept in
  `historical/scripts/lucid-qemu/` [survey §17], which the cm2-qemu
  fork carries as its commit 9.

**Not in cm2's own tree, stated plainly.** The scripts that do the
rebuild are kept in the `historical/` repository, not in cm2's tree:

- the guest scripts that load the file sets and patches, link, and write
  the images [methods §4.4];
- the host-side scripts that generate assembler forms from the field
  table, compare images word by word and field by field, and drive the
  guest [survey §18];
- the scratch reader of Lucid heap images, used to read the bands' fasl
  loader, in `historical/scripts/lucid-heap/` [survey §17, §17.2].

The SIMH tape-image splitter that separates the tapes' files
[survey §11] is not among the kept scripts.

The guest and host-side scripts are kept there with every guest output
and transcript, because they carry TMC microcode and names [survey §18;
methods §4.4]. A cm2 checkout without the historical repository lacks them, and a
reproduction then means writing them again from methods §4.4 and the
descriptions in survey §18.

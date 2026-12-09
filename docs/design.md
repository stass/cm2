# cm2 architecture

cm2 is a software model of the Thinking Machines CM-2 that runs Thinking
Machines' own microcode and front-end software on a modern host. This
document is the architecture: the goals, the constraints, the decomposition
into subsystems, the interfaces between them, and the decisions that bind
more than one subsystem. How the machine itself works, with sources, is in
[cm2-manual.md](cm2-manual.md); this document cites it as "manual §n". The
staged roadmap is [plan.md](plan.md).

Each major subsystem gets its own design document before it is implemented
(section 14 lists them). Where this document and a subsystem document
disagree, the decision recorded here wins until one of them is edited.

## 1. Goals

### 1.1 What cm2 runs

cm2 runs three kinds of control program, each through the layer the real
machine used:

| Level | Control program | Enters the model at |
|---|---|---|
| Nanoinstruction | cm2 test programs | the nanoinstruction interface (section 4) |
| Microcode | Thinking Machines microcode images, driven by native tools or tests that push macroinstructions | the FEBI register block (section 9) |
| Front-end software | unmodified Thinking Machines SunOS executables: the system tools (`coldboot-paris`, `cmattach`, `cmverify`) and user programs | the FEBI register block, through the front-end environment (section 10) |

The levels stack: front-end software drives the FEBI, the FEBI feeds the
sequencer, the sequencer drives the array through the nanoinstruction
interface. Nothing below a level knows which level is in control.

### 1.2 Correctness

**Bit-exactness is the correctness criterion.** Two engines that claim to
model the same thing must agree bit for bit at their comparison boundary
(section 12). A behavior taken from a historical source is pinned by a test
that cites the source; a behavior without a source is labelled an inference
where it is introduced.

**Modeled time is part of the machine state.** Guests can read time: the
sequencer's performance monitor is readable by microcode and sent to the
front end (manual §9.4); `cmverify` calibrates the clock (manual §18); SunOS
programs read clocks; FIFO fullness and bus timeouts depend on how fast each
side runs. So time cannot be an optional layer that leaves results alone.
cm2 has one deterministic cost model, always on, that assigns every step a
modeled duration (section 11). Refining the cost model is a change to the
machine definition, versioned like any other; runs agree bit for bit only
when they use the same cost model, and every fast path charges exactly the
time its reference path charges.

**Gaps in the sources stay visible.** The model distinguishes two kinds of
gap:

- A gap in *control* (a reserved microword code, an unmodeled register, an
  operation whose effect is unknown) raises a **modeled stop**: the machine
  halts with a diagnostic naming the case.
- A gap in *data* (the exact rounding of a documented operation, which bits
  an address decoder ignores) is filled by a documented choice labelled as
  an inference, so programs run. A strict switch turns every such choice
  into a modeled stop, to find out whether a program depends on one.

A control gap can be closed by an inference too, when a design document
argues for one from evidence (`design-array.md` §16.2's
`rug-reserved-no-op`: RUG operation 6, which the chip specification
reserves and the microcode issues, does nothing but latch CS). It is
then labelled like a data inference and falls under the same strict
switch.
Every run records which labelled inferences it exercised, so a result that
depends on one says so.

**Results and observation-only state.** A run's *results* are what the
guest, the front end and the run's record can observe: replies and their
completion times, sense outputs, register and memory contents, modeled
time, stops and the end of the run, and the inference record.
*Observation-only state* is machine state that none of these reads: no
sense output, register, cost or stop depends on it. The front-panel
lights (`design-panel.md`) and the framebuffer's display state, its
colour tables and scan-out pointer (`design-framebuffer.md`), are its
instances. It is canonical state, bit-exact like the rest, but no result
rests on the readings of the sources it is built from, so they are
labelled in its design document instead of entering the registry
(decision D7). That no result reads the lights holds by construction:
the array's item reads refuse them to the step functions and to every
holder of a view, and only restricted functions, which the build's
import check limits to inspection, snapshots, test programs and traces,
serve them (`design-array.md` §7.1). The display state is two fields of
the board's state, which the board's model writes and does not read;
the renderer that reads them sits in a file without a step hook, which
the import check confines to inspection and the tests, and a
differential test that varies the two fields and compares every result
catches any other reader (`design-framebuffer.md` §5.5, invariant F6).

Inferences are entries of one core registry, as fast paths are: each has
a name, its owning design document, its statement and its evidence. A
machine's record holds, for each inference, the first cycle that
exercised it, written only through one function that keeps the minimum,
so the record does not depend on the order in which work is done. The
strict switch is a machine parameter; each subsystem checks it before
the work that rests on an inference and raises its own modeled stop
naming the inference (`design-array.md` §7.4). Whichever subsystem
raises a stop, the machine keeps it in one stop record, whose code names
that subsystem and its own reason (decision D26).

The user-mode front end (section 10.4) follows SunOS semantics instead: an
unknown system call or ioctl gets the error number SunOS or the driver
returned, not a stop.

### 1.3 Machine identity

A configuration names the machine it models (section 9.4): model (CM-2,
CM-2a, CM-200), clock, processor count, sequencer count, memory per
processor, the processor chips' kind, the SPRINT revision, the FPU
population, the I/O boards, and the revisions of the microcontroller,
Nexus and FEBI.

Inputs are identified by content:

- Proprietary files loaded by cm2 itself (microcode images, IMP libraries)
  are identified by SHA-256 against a table of known files. cm2 loads
  them as a real CM-2 would, whatever they are: an unknown file, or a known
  file that contradicts the configuration or its partner (a CM-200 image
  on a CM-2, a symbol file from another build), draws a warning that names
  the file, its hash and the contradiction, and the run goes on. The strict
  switch (D7) turns these warnings into refusals, for runs that must rest
  on the checked builds. Such a file is read into memory once, within a
  size limit, and the loader parses the very bytes that were hashed, so a
  file changed between identification and loading cannot slip past the
  table. A symbol file given for the front panel's names meets its
  partner, the microcode the guest loads, only during the run, where a
  contradiction puts a caveat beside the names instead (decision D37).
- The FEBI EEPROM's initial contents, a maintenance log, are a file of
  the same kind: the machine is constructed with its 2,048 bytes and their
  SHA-256 digest, from one bounded read, so the constructor holds the
  bytes that were hashed. Machine identity, recordings, replay and
  snapshots name that initial digest. An explicitly absent input selects
  the inferred empty log, whose zero bytes have a digest of their own
  (`design-febi.md` §5.5).
- The front end's identity belongs to the program that runs the front
  end, not to the machine's configuration, which describes the CM-2 alone
  (decision D30). For the full-system route it follows from the
  `cm2-launcher`'s configuration, whose `frontend.` keys hold the front
  end's settings (`design-frontend.md` §5.7), and it is the launcher's
  QEMU argument vector, which fixes the machine type, the CPU model and
  count, memory size, clock options (the instruction-counting rate among
  them), the forwarding device and the firmware's NVRAM script, when the
  firmware needs one, with each input file it names (the QEMU binary,
  built from a recorded patch revision, the firmware image and the base
  guest disk image) replaced by its hash; run-local paths and per-run
  options (the run directory, its sockets, logs and disk overlay, the
  guest clock's start, the optional guest network) are kept out of it, so
  the identity names no host path (`design-frontend.md` §7.4). The
  launcher records it in each run's result file and in each paired
  snapshot. For the user-mode route it is its CPU level and the hash of
  its lower tree.
- Microcode the guest loads through the FEBI never passes through cm2 as a
  file, so cm2 hashes the **control-store contents**, all of them, when the
  sequencer is started and whenever identity is requested, and identifies
  the build and its layout from that hash. An unknown hash is reported
  with a warning when the sequencer is started and the run continues (a
  refusal under the strict switch), as for files cm2 loads itself. A
  layout that does not match the configured FPU population is reported
  (manual §10.3: the loader picks the layout from the FPU it detects).
- The guest's own CM configuration files (clock speed, bus speed code,
  microcode directories) are generated from the cm2 configuration, so the
  guest and the model cannot disagree about the machine. One generator
  makes them, in `cm2-launcher`'s library, and it reads the
  configuration as `cm2-emu config` prints it. For the full-system
  route it writes them into the guest disk image when the image is built
  and records their hash in the image's manifest, and the launcher
  refuses an image whose recorded hash differs from that of the files the
  running configuration generates, so a change to a key the files do not
  depend on leaves the image usable (`design-frontend.md` §6.9). The
  user-mode route, if it is built, takes its guest's files from the same
  generator.
- User programs the user-mode route loads are recorded by hash, not checked
  against a table; in the full-system route they are part of the guest's
  disk.

An input file that contradicts the configuration draws a warning, as
above, and is refused under the strict switch. Snapshots, recordings and
test expectations record the configuration and input hashes they
describe, and a mismatch between them and the running machine fails by
default; replay refuses, before the first access, a recording whose
initial FEBI EEPROM digest is not that of its input (`design-febi.md`
§5.5). The configuration hash they record is the SHA-256 of the
configuration's canonical text: each key the configuration holds, in the
key table's order, as its name, a space, its value and a line feed,
rendered by one function from the parsed configuration, so comments,
spacing, the order of a file's lines and the form that gave the
configuration, a file or `-s` flags, do not change it
(`design-snapshot.md` §5.7; `design-frontend.md` invariant I15).
Recordings and machine snapshots carry that text beside its hash, so
replay and a restore build the machine they name with no configuration
given; their readers parse the text as untrusted input with the same
parser and refuse it unless it re-renders to itself and has the stored
hash (`design-frontend.md` §5.3; `design-snapshot.md` §5.4).

### 1.4 Non-goals

- Emulating a Sun workstation inside cm2. When the front end needs a whole
  workstation, QEMU provides it as a separate process (section 10.3).
- Electrical behavior: power sequencing, the front-panel lights' drive
  circuits (the lights are modeled as the latches the sequencer's strobe
  sets, `design-panel.md`), board-level faults other than those the guest
  can provoke through documented error-injection controls.
- The VAXBI and Symbolics front ends.
- The CM-5.
- Reimplementing Thinking Machines software. cm2 runs the original microcode
  and front-end software; it does not port either. The one exception is a
  small native microcode loader for tests and tools, written from the image
  format and loading procedure as measured and documented in our own words
  (manual §10.3, §15.2). The original `coldboot-paris` cross-checks it.

## 2. Constraints

### 2.1 License, language, build and tools

- **License.** cm2's own code and documents are under the BSD 2-Clause
  license (`LICENSE`); source files carry an SPDX identifier
  (`BSD-2-Clause`). Vendored code keeps its own license. The vme-remote
  protocol's specification, cm2-qemu's `docs/interop/vme-remote.rst`, is
  GPL-2.0-or-later, the license QEMU gives a file that names no other,
  so that QEMU can carry it as its own documentation (section 10.3); it
  lives only in the cm2-qemu repository, and cm2's tree has no GPL file.
  cm2's code implements the protocol and does not derive from the text:
  no code or table is generated from it.
- **C17.** No hand-written C++ anywhere in the tree. Public headers under
  `include/cm2/` are strict C11 and includable from C++.
- **Scripts** are POSIX `sh` (no bash extensions) or Ruby 3.2 or later with
  only its standard library; a script that parses data, keeps structured
  state or talks to a socket is Ruby. Python is used only with a reason
  stated in the script's header, such as a library with no Ruby or C
  equivalent. One scripting language besides `sh` keeps the tools readable
  by one set of conventions. Code that runs in a browser, the front-panel
  viewer's page, is JavaScript, the one language a browser runs; the
  project owner agreed to Ruby, JavaScript and three.js for that view, and
  the page loads only vendored libraries and nothing from another host
  (`design-panel.md` §3.4).
- **Guest programs.** The language rules of this section cover what runs
  on the host. A program that runs inside the emulated machine, on the
  guest SunOS or on the CM through it, may be in any language the guest
  can build and run (K&R C for SunOS's `cc`, CM Fortran, *Lisp, the
  SunOS shell). It is built inside the guest only, never on the host, and
  its source is ASCII.
- **Make** builds everything; `make check` runs the suite, and the sanitizer
  targets (`check-asan`, `check-ubsan`, `check-tsan`, `check-lsan`,
  `check-msan`) rebuild with the corresponding sanitizer.
- **Compilers.** Apple clang builds the emulator. Sanitizer builds, fuzz
  builds and the SPARC test programs use Homebrew LLVM, because Apple clang
  ships no leak detection on macOS, no libFuzzer runtime and no SPARC
  target.
- **Subprocesses** are started with an argument vector, never through a
  shell: from C with `posix_spawn` (the compiler, the reference SPARC
  emulator in the historical-host test harness, the state schema
  generator's awklog), and from Ruby with the array form of
  `Process.spawn` (`cm2-launcher`'s `cm2-emu`, the patched QEMU of
  the full-system front end, `qemu-img` and the front-panel viewer).
- **Generated C** (microword decoder tables, the bundle layout, truth-table
  kernels, the state schema's structs and functions) comes from C
  generator programs in the tree; the state schema's generator checks its
  tables with Datalog rules that the vendored awklog evaluates
  (`design-state-schema.md` §6.1). Its output is readable ASCII C without
  undefined behavior, committed in the tree at the paths the build
  compiles it from (for the microword generator, `include/cm2/` and
  `src/seq/`; for the state schema's, beside each schema file);
  `make check` regenerates it and fails on any difference (decision D23).
- Source files are ASCII-only.
- Apple Silicon macOS is the primary host; Linux on x86-64 is a supported
  port. Platform APIs (virtual-memory reservation, threads, NEON, cycle
  counters, `openat2`) live behind `src/platform/`.

### 2.2 Dependencies

| Dependency | Purpose | License | How it is used |
|---|---|---|---|
| Berkeley SoftFloat 3e | arithmetic primitives for the Weitek FPU models and the SPARC FPU | BSD-3-Clause | vendored under `third_party/softfloat/`, built as `libsoftfloat.a` with thread-local state and round to odd (`-DSOFTFLOAT_ROUND_ODD`), which every program that links `libcm2.a` links too; each device model has one wrapper that is its only caller and that, around every operation, sets every control the result depends on (the rounding mode and the tininess rule), clears the flags and reads them after, so no SoftFloat state carries between calls, wrappers or device models sharing a thread; with cm2's local patches, listed with their reasons in `third_party/softfloat/PATCHES.txt`, each removing undefined behavior without changing a result |
| Berkeley TestFloat 3e | test vectors and reference results for the floating-point models | BSD-3-Clause | vendored under `third_party/testfloat/`, tests only; `make check` runs its `testsoftfloat` on every half-, single-, double- and 80-bit extended-precision function of the SoftFloat build (all but quadruple precision), and the FPU models' arithmetic tests use its `slowfloat` as the IEEE oracle, a bit-by-bit reference that shares no code with SoftFloat (`design-fpu.md` §11.2) |
| FreeBSD SHA-256 (`sys/crypto/sha2`) | SHA-256 for input identity (section 1.3), with the ARMv8 SHA-2 instructions as a fast path | BSD-2-Clause | vendored unmodified under `third_party/freebsd-sha2/`; cm2's glue headers in `third_party/freebsd-sha2-cm2/` supply the FreeBSD headers macOS lacks and build `sha256c.c` twice, portable and instruction-based, the latter chosen per hash through the fast-path registry (section 12.1) instead of FreeBSD's ifunc |
| QEMU, patched (`qemu-system-sparc`, `qemu-img`) | the full-system front end: the SPARCserver 600MP model with a VME bus, the 600MP's VME interface and a forwarding VME slave added (section 10.3); `qemu-img` makes disk overlays and seals guest images | GPL-2.0 | built from its own repository, outside cm2's tree, and run as separate processes, which the `cm2-launcher` starts; QEMU talks to `cm2-emu` only through the forwarding protocol, and the launcher drives its QMP monitor on a private socket pair in a run that takes or restores a paired snapshot (`design-snapshot.md` §6.8); the project owner agreed to this copyleft dependency |
| libslirp | QEMU's user-mode network, which the full-system front end's optional guest network gives the guest's Ethernet, so guest programs reach an X server on the host (`design-frontend.md` §6.14) | BSD-3-Clause, with files under MIT | linked into the patched QEMU, whose build in its own repository requires it; installed from Homebrew or the distribution; cm2 never links it |
| OpenBIOS (QEMU's bundled `openbios-sparc32`) | firmware for the QEMU machine in the front end's backup configuration; `cm2-launcher`'s NVRAM script adds the 600MP's `vme` node and the boot disk alias to its device tree (section 10.3) | GPL-2.0 | runs inside QEMU, unmodified |
| OpenBIOS, patched (`openbios-sparc32`) | firmware for the QEMU machine in the front end's primary configuration, with the 600MP's `vme` node and a SCSI probe fix, run with no NVRAM script; the launcher tells the two configurations apart by the firmware's known-file entry (section 10.3) | GPL-2.0 | patched and built in the QEMU patch repository, which records each binary's source revision and patches; runs inside QEMU |
| three.js r186 | WebGL rendering of the cabinet, its lights and the machine room around them in the front-panel viewer's page, and the bloom pass of its examples for the lights' glow (`design-panel.md`) | MIT | vendored unmodified under `third_party/threejs/`: `three.module.js` and `three.core.js` from the release's `build/`, its `LICENSE`, and four modules of `examples/jsm/` at their release paths (`postprocessing/UnrealBloomPass.js`, `postprocessing/Pass.js`, `shaders/CopyShader.js`, `shaders/LuminosityHighPassShader.js`), whose import of the bare name `three` the page resolves with one inline import map that the content security policy allows by its hash; the viewer checks the served files' SHA-256 against `SHA256SUMS`, holds them in memory and serves them to the local page; nothing is fetched at run time |
| Ruby's `openssl` extension, with the OpenSSL library it links | HMAC-SHA-256 under the per-user key and the comparison of tags in constant time, in the `cm2-launcher` (`design-frontend.md` §14); the key's random bytes come from `SecureRandom`, which reads the operating system's generator | the extension BSD-2-Clause or Ruby License; OpenSSL Apache-2.0 | part of Ruby's standard library, loaded with `require "openssl"`; nothing is vendored or built, and no gem is installed |
| awklog | the Datalog engine, in POSIX awk, that evaluates the state schema generator's rules: the fields each consumer covers and every integrity constraint (`design-state-schema.md` §5.8) | BSD-2-Clause | the engine and its license vendored unmodified under `third_party/awklog/` (`awklog.awk`, `LICENSE`) at commit `c0e57ed`, which has warnings as errors, headless constraints and typed sorting; `tools/gen/state-gen` runs `awk -f awklog.awk` as a subprocess through `posix_spawnp()` with an argument vector and a fixed environment, only in `make generate` and `make check`, never in a build or at run time |

The vendored copies are the authors' releases, or for awklog a pinned
commit, unchanged except for SoftFloat's local patches
(`third_party/softfloat/PATCHES.txt`); the build
files and glue headers beside them are cm2's own, and the distributions'
makefiles are never run.

| Dependency | Version | Fetched from | SHA-256 |
|---|---|---|---|
| SoftFloat | Release 3e | `http://www.jhauser.us/arithmetic/SoftFloat-3e.zip` | `21130ce885d35c1fe73fc1e1bf2244178167e05c6747cad5f450cc991714c746` |
| TestFloat | Release 3e | `http://www.jhauser.us/arithmetic/TestFloat-3e.zip` | `6d4bdf0096b48a653aa59fc203a9e5fe18b5a58d7a1b715107c7146776a0aad6` |
| FreeBSD `sha224.h` | `release/15.1.0` (commit `96841ea08dcfa84b954a32dc5ae1a26c28966cf4`) | `https://cgit.freebsd.org/src/plain/sys/crypto/sha2/` | `9f9fa89d056addadd23576d915c1c3a99bf72b64f6e00f259addc669fbcd3d80` |
| FreeBSD `sha256.h` | same | same | `10f3fd28a59056ad4701c58570d55cd4de4dcebfbaa490c154b7005f8e16dabe` |
| FreeBSD `sha256c.c` | same | same | `9eed9976f45476f7dd0dd452861416ff1f45b2a7035909171dc6fef836ba9b61` |
| FreeBSD `sha256c_impl.h` | same | same | `9b252700a607753fc42b6a360c1dc248a521ad6b9fc5d6b1e51c51a4958bfffb` |
| FreeBSD `sha256c_arm64.c` | same | same | `57b25dd9ea4e83d6729093a4badcfdb08f4bae69d1dc1dbaab91cbaa537949fd` |
| three.js `three.module.js` | r186 (tag of 2026-09-24) | `https://raw.githubusercontent.com/mrdoob/three.js/r186/build/` | `9052042d676cb0fdc1ddfefe193053f34b7ac0513a616fdac4535d49987812ea` |
| three.js `three.core.js` | same | same | `9edde002b066a9a05676a6127f67735b62baf399bdea529f2f7e31657da769e6` |
| three.js `LICENSE` | same | `https://raw.githubusercontent.com/mrdoob/three.js/r186/` | `8b378ebe60e2fe500158cb0ac71cb5e8b7d92953c2abcc63a0eb90499653b5bc` |
| three.js `UnrealBloomPass.js` | same | `https://raw.githubusercontent.com/mrdoob/three.js/r186/examples/jsm/postprocessing/` | `ba8f2fcadfa6588384c9473498f974d81d120f02f0e63a0e59c265202a006b5a` |
| three.js `Pass.js` | same | same | `444b409c235ead986893c472e720da1b779a56985c7d10b279c7944b52bd61c5` |
| three.js `CopyShader.js` | same | `https://raw.githubusercontent.com/mrdoob/three.js/r186/examples/jsm/shaders/` | `a33057d5ac91c43304c186ac0e8816e62bb2ed471d3a00ff3018dfd5c0389718` |
| three.js `LuminosityHighPassShader.js` | same | same | `5044f780b6e6cf863947f64c36fe1587132f7fbe395ada863cd1e5f0388dcf1e` |
| awklog `awklog.awk` | commit `c0e57ed8eb476a7aa4f61de815227fc278254c81` (2026-10-24) | the author's repository, `github.com/stass/awklog` | `fd5b76e6b6b4b1ec7fe03b9c561c8f7e90f8476f97fdc77382c28f9cedb5b52c` |
| awklog `LICENSE` | same | same | `a610ac668d08ff9440e8b09b001e849f6959eb7a40314faebe2d0674e9678c82` |

Development tools, never linked:

| Tool | Use | License |
|---|---|---|
| Homebrew LLVM (clang, lld, libFuzzer) | fuzz builds; building SPARC test programs | Apache-2.0 with LLVM exception |
| `qemu-system-sparc` | reference SPARC CPU for differential tests of the user-mode front end's CPU, if that route is built, run as a subprocess in the historical-host test harness | GPL-2.0 |
| Ghidra, radare2 | static analysis of the recovered executables during research | Apache-2.0, LGPL-3.0 |
| Ruby (Homebrew, 3.2 or later) | the research, book and front-end scripts (section 2.1), and at run time the `cm2-launcher` of the full-system front end and the front-panel viewer that `-P` starts (`design-panel.md`). `make check` requires it: it runs the separation check, the research tools' tests (`research/test-ucdecode.rb` among them) and, as the oracle of the decoder's differential test, the field table's research reader (`design-microword.md` §11.4) | Ruby License or BSD-2-Clause |
| ImageMagick (`magick`), poppler (`pdfinfo`, `pdftoppm`) | rendering crops of the user's historical documents into a local build of the book (`tools/book/build-book.rb`); a build without them renders no crops and says so, while the tool's own tests need them | ImageMagick License; GPL-2.0-only or GPL-3.0-only |
| a sparc64 cross compiler (GCC and binutils), fcode-utils, xsltproc | building the patched firmware in cm2-qemu, inside OpenBIOS's builder container, pinned by digest and run with docker and colima (Apache-2.0 and MIT) (`design-frontend.md` §6.13, decision M17); users never need them | GPL-3.0-or-later, GPL-3.0-or-later, GPL-2.0, MIT |

The full-system front end needs at run time the Ruby above, for the
`cm2-launcher` (`design-frontend.md` §14), and so does the front-panel
view (`-P`), for its viewer (`design-panel.md` §14).

The Thinking Machines files cm2 consumes are not dependencies. They are
proprietary inputs the user supplies by path (section 2.3).

### 2.3 Historical material

Historical material is every file we did not write that cm2 is built or
researched from, and everything derived from such files; the vendored
dependencies of section 2.2 are not historical material. It includes
Thinking Machines manuals, microcode, libraries, executables, headers,
driver source and tape images, the Sun materials the full-system front end
needs (SunOS installation media and the guest disk images built from them),
the boot PROM images research used, Lucid's Lisp, data sheets and papers,
and the artifacts derived from them: disassembly listings, decompiler
output, research notes and transcripts, fuzz corpora seeded from real
images, and traces, snapshots and golden outputs that contain Thinking
Machines code or data. What is worth keeping lives in the private
`historical/` repository, a repository of its own that is checked out
beside cm2, never inside it, and nowhere in cm2's tracked tree; cm2 does
not refer to it as a submodule. A path written `historical/...` names a
file in that repository, and a gitignored `.research` symbolic link to
the checkout makes the `.research/...` paths of the research records
resolve. Temporary copies and outputs (`build/`, `$TMPDIR`, a local
document index) may hold the material; they are gitignored or outside
the tree, and nothing in them is committed to cm2. The separate
repository keeps the material versioned without letting it into cm2's
own tree, which stays an independent implementation that is published
without it.

cm2's own tree holds facts about this material in our own words, its
hashes, and code that reads its formats. No code builds in a path into
`historical/`: the emulator and its tools read the material only through
paths given at run time and identify each file by content, and tests that
need it are skipped, with a message, when their path variable is unset.
`make check` runs `check-separation`, which checks three parts of the
separation mechanically:
that no file cm2 tracks, symbolic links and files of a few bytes aside,
has the content of a file in the historical checkout that
`CM2_HISTORICAL_DIR` names, or else the one the gitignored `.research`
link points at, that cm2's index has no submodule and no path under
`historical/` or `.research`, and that no code (C sources and headers,
make files and scripts outside `docs/` and `third_party/`) names
`historical/` or `.research` outside a comment. Without
either only the other two parts run, unless
`CM2_REQUIRE_HISTORICAL=1` makes the missing checkout an error.

Behavior learned from Thinking Machines software (the image format, the
loading procedure, register usage) is first written up as facts in the
manual, with citations, and code is written from that write-up. This keeps
cm2's code an independent implementation of documented behavior rather than
a translation of Thinking Machines code.

### 2.4 Untrusted input and guest actions

Every external input is untrusted: configuration files, microcode
images, symbol files, IMP libraries, FEBI EEPROM images, trap tables,
a.out executables, snapshots, traces, test programs, guest disk images,
the full-system front end's protocol messages, and what a guest leaves
for the host: its console output and the archives it writes to an
exchange disk; and the HTTP requests that reach the front-panel viewer's
port. Every parser in cm2 bounds-checks, never recurses on
input-controlled depth, and fails with a diagnostic. Code that parses
input for the machine or touches the machine is C in `cm2-emu`: the
configuration, the files the machine loads, its snapshots and
recordings, felink frames and the control channel's requests. The
full-system front end's orchestration is Ruby, in the `cm2-launcher` and
its tools (decision D30). They hold no machine state, and what they
produce reaches the machine only through `cm2-emu`'s own parsers. They
parse what reaches QEMU, the guest or the user: launcher configurations,
image manifests, session files, paired snapshots' headers, qcow2
headers, QMP messages, `cm2-emu`'s reports, the front-panel viewer's URL
line, the guest's console output and the archives it writes to an
exchange disk. They keep the same rules, with property tests in place of
fuzz targets: the console harness only matches patterns and never
executes or opens what the guest prints, and the exchange-disk reader is
a strict funnel that creates every path itself, inside its destination
(`design-frontend.md` §3.4, §10; decision M9 there). The front-panel
viewer is a Ruby tool of the same kind: it parses only requests from the
local host, through one bounded request reader, holds no machine state,
and has no path into `cm2-emu`, which never reads from it; the launcher
starts it and reads from it one line, its URL, which it checks by a
fixed form; like any local tool it runs with the user's rights, by the
project owner's choice (`design-panel.md` §§6.9, 10). The QEMU half of a
paired snapshot is parsed by QEMU, not by cm2's parsers, so the snapshot
rule below lets QEMU load only snapshots the same user took.

Every guest action is untrusted too: a SunOS program, a microcode image, an
IMP or a test program can ask the machine to do anything. No guest action
may cause host undefined behavior, a host crash, or an access outside memory
the emulator owns. Guest misbehavior becomes a modeled machine condition (a
CM exception, a sequencer error, a FIFO timeout, a SunOS signal or error
number) or a modeled stop.

**Index rule.** Every guest-derived index is reduced where it is formed,
by one of three means:

1. the structure covers the field's whole range (the control store holds
   the 65,536 words that UA<15:0>, the only micro-address bits wired to
   it, can name, so no micro-address can miss it; companion §2.4);
2. the index is masked to a power-of-two size, with the aliasing documented
   (the MADDR lines that address CM memory, section 5.2);
3. the index goes through the one checked accessor of its structure, which
   implements the device's documented full, empty or overflow behavior as a
   machine condition (the 33-entry microsequencer stack, the FIFOs, the
   scratch-RAM counter, the EEPROM, router buffers, the SunOS descriptor and
   signal tables, the SPARC window pointer restored from a signal context).

In the full-system front end, guest SPARC code runs inside QEMU, and what
reaches cm2 is forwarding-protocol messages: the accesses of the front-end
contract (section 10.2). Each message, posted writes included, is parsed as
untrusted input and reaches the FEBI model only through its register
accessors. In the user-mode front end, guest SPARC
memory accesses are a special case of the third rule: every load and store
goes through the front end's address translation, which maps only memory
the emulator allocated for that guest process (section 10.4). Fuzz targets
assert the rule: random guest actions and random protocol messages produce
only modeled conditions under the sanitizers.

**Resource rule.** Every guest-growable resource (memory, processes,
descriptors, pipe buffers, file sizes, scratch disk, microcycles executed
(`design-sequencer.md` §6.12), the user-mode front end's guest
instructions, trace size) is drawn from one accounted budget per machine,
configured with limits. A configuration whose CM memory exceeds the host
memory budget is rejected when the machine is created. A snapshot's size
follows from what those limits and the guest disk's virtual size bound,
so it draws on no allowance of its own (`design-snapshot.md` §5.1).

A full-system front-end session can last for days, so its budget bounds
what accumulates, not how long it runs. No protocol message can make the
machine run far, because the contract bounds each access's stamp and
completion and cm2 checks both (section 10.2). Microcycles executed and
the recording's bytes are drawn from the budget as for any run, and
exhausting either is a modeled stop. The limits are the run's policy,
not the machine's description, so they come from the program that runs
the machine (`cm2-emu serve -M`, `design-frontend.md` §7.1), not
from the configuration. An interactive run may leave the microcycle
limit unset, since the user ends the session; batch runs and tests set
one (`design-frontend.md` §6.5). Resources the
budget never releases, such as these two, are totals, and a snapshot
saves their use, so a restored run stops where the saved one would have;
resources it charges while held, such as host memory, are levels, which
the restored machine's construction charges again
(`design-snapshot.md` §5.1).

**Snapshot rule.** A snapshot is taken only when the machine has been
advanced to the front end's time (section 11.2), every guest process is at
an instruction boundary, and no bundle is queued; the state of every
pending event is saved with it, the FEBI holding the one kind there is, an
accepted EEPROM write. A stopped machine is not saved. With the
full-system front end, the `cm2-launcher` pairs the machine's snapshot
with a QEMU snapshot taken when QEMU is paused at the same delivery point
(section 10.2), has sent the machine nothing since, posted writes
included, and has not resumed the guest before the launcher has read
QEMU's half. The paired snapshot's header records the hash of every part,
so a mismatched pair fails to restore, and names the base disk image by
hash, so no part holds a path.

QEMU's state loader is not hardened against hostile files, so QEMU reads
only snapshots the same user took. The paired snapshot's header records
the run's front-end identity (section 1.3, which pins the QEMU binary,
the firmware and the base disk image by hash) and the length and hash of
each part (the machine's snapshot, QEMU's migration stream and the system
disk's overlay), and it ends in a tag: an HMAC-SHA-256 (RFC 2104) over
the rest of the header. When a snapshot is taken, the launcher hashes
the parts while they are still in the run's private directories
(section 10.3), then computes the tag. To restore, it checks the tag
before it believes any field of the header, then copies each part into
the restoring run's private directories, hashing the bytes as it copies,
and starts `cm2-emu` and QEMU on those copies only if every hash
matches; `cm2-emu` parses its part as it parses any snapshot. The
pinned inputs are checked by hash and opened by path, as at any launch.
The key is per user: the launcher creates it in the user's state
directory, owned by and accessible only to that user, when a run that
can take a paired snapshot starts, or a guest image is sealed, and no
key exists; a restore never creates it. Hosts that share the user's
home directory share it. Taking or restoring a
paired snapshot fails with a diagnostic if the key is unreadable or
others can read or write it, restoring fails if it is missing, and no
option skips the check. Each use of the key tags its bytes after a label
of its own, so a tag made for one purpose never verifies for another,
and the launcher compares tags in constant time. A pair from another
user, or one altered since it was taken, therefore never reaches QEMU;
only code already running as that user, which can read the key, could
forge one. Replaying a paired snapshot's machine half (`cm2-launcher replay`)
starts no QEMU, so it checks the header's structure and the half's hash
against damage but not the tag, and `cm2-emu` parses the half as any
untrusted snapshot (`design-snapshot.md` §6.7). `design-snapshot.md`
specifies the formats, the pairing,
where the key lives, how it is created and the labels. Guest disk images
reach QEMU's qcow2 parser, which is no more hardened, so the launcher
boots only an image whose manifest carries a tag under the same key,
written when the image is sealed, and it checks the key as above
(`design-frontend.md` §5.4; decision M7 there).

With the user-mode front end, a snapshot holds that front end's state by
content: the scratch overlay and the emulator's tree of filesystem nodes
(section 10.5), so open files and current directories survive the round
trip even if they were unlinked, renamed or removed. The read-only lower
tree is identified by a hash over its names, types, modes, link targets and
file contents, and restoring onto a different tree fails like any input
mismatch (section 1.3). A snapshot is restored by building a new
machine from the configuration it names (the caller's, validated like any
configuration and matched by its hash) and then applying the saved state
only through the checked accessors of this section, so every index rule
and resource limit applies to restored state, including state no guest
action sets directly (latch planes, in-flight router messages, kernel
objects, modeled time). Snapshots
store no host paths; restored lower-tree nodes are resolved again from the
virtual filesystem's root. Sizes are checked before anything is
allocated.

## 3. Structure

```text
  unmodified SunOS executables            native tools and tests
  (coldboot-paris, cmattach, ...)         (cm2-emu, cm2-dis, harness)
            |                                       |
   front end, chosen at plan gate FE:               |
   SunOS 4.1 and the real driver in a               |
   patched QEMU, reached through [felink];          |
   or [sunos], the user-mode SPARC/SunOS layer      |
            |  FEBI register accesses               |  register reads/writes
            +--------------> [frontend] <-----------+
                    the front-end contract's one entry point
                                   |
                                [febi] FEBI register block, Nexus
                                   |  HBUS: FIFO words, control store, status
                         [seq] sequencer: microword interpreter
                                   |
                     nanoinstruction interface: one cycle bundle per microcycle
                                   |
        +--------------------------+---------------------------+
        |                          |                           |
  [array] processor chips    [sprint] SPRINT chips       [net] router, cube
  and memory                 [fpu] Weitek FPUs           wires, NEWS
        |                          |                           |
        +---------- sense outputs: global bit, read data, -----+
                    router and FPU status, error conditions
```

Everything in the diagram below the front end is `cm2-emu`, the
emulator's C program. The full-system front end's QEMU and
`cm2-emu` are separate processes, which the Ruby `cm2-launcher`
starts and connects; the launcher is outside the machine and holds no
machine state (decision D30).

| Subsystem | Directory | Models | Manual |
|---|---|---|---|
| core | `src/core/` | machine object, configuration, assets, scheduler, cost model, errors, resource budget | — |
| array | `src/array/` | processor chips (Beta) with their flippers, memory with its check bits, the front-panel lights, the step that the other array-side parts plug into | §4, §5, §11.4 |
| sprint, fpu | `src/sprint/`, `src/fpu/` | SPRINT interface chips, WTL3132 and WTL3164 FPUs | §6 |
| net | `src/net/` | router, cube wires, NEWS | §7 |
| io | `src/io/` | the I/O system: the bundle's I/O fields and the chips' I/O lines, an array-side part; the framebuffer's registers, transfer engine and video memory, and the picture it scans out, for inspection and the front panel (`design-framebuffer.md`) | §11.1, §11.3 |
| seq | `src/seq/` | sequencer (microcontroller) and its control store; the microword decoder and the formation of each section's bundle record (`design-microword.md`) | §8, §9 |
| febi | `src/febi/` | FEBI register block, HBUS, Nexus | §3.3, §10 |
| frontend | `src/frontend/` | the front-end contract: the one entry point for front-end accesses and yields (time order and bounds, the bus timer, delivery, posting, the end of a run), recording and replay | §16 |
| felink | `src/felink/` | the machine's side of the forwarding protocol, the vme-remote protocol (cm2-qemu's `docs/interop/vme-remote.rst`): the codec, and the session that serves one client on an inherited descriptor, with its control channel to the program that runs the machine, the machine's snapshot at a requested delivery point and the resuming of a restored stream at its HELLO (`design-frontend.md` §6.5; `design-snapshot.md`) | §10, §16 |
| launcher | `tools/frontend/` (Ruby) | the `cm2-launcher` command, outside the machine: it reads the launcher configuration, starts QEMU, `cm2-emu` and the front-panel viewer and connects them; images, sessions, the guest clock, the guest's generated configuration files, the per-user key, QMP and paired snapshots; the image builder, the console harness and the exchange disk (`design-frontend.md` §3.4) | §16 |
| sunos | `src/sunos/` | SPARC user-mode CPU, SunOS 4.1 processes and system calls, virtual filesystem, `/dev/cm` (user-mode front end) | §16, §17 |
| load | `src/load/` | parsers for `.cs`, `.mis`, `.ilb`, trap tables, `paris-64-ucode.s`, configuration; a.out for the user-mode route (§10.4) | §15 |
| snap, trace | `src/snap/`, `src/trace/` | the snapshot container: header, sections, digests (the root table is the machine's, in `src/core/`; `design-snapshot.md`); tracing, monitor | — |
| panel | `src/panel/`, `tools/panel/` | observers of a run: frames of the front-panel lights and samples of the run's statistics and microcode, written to an inherited descriptor, and pacing to host time; the viewer process (Ruby server, three.js page), which the launcher starts, and its one-way channel (`design-panel.md`, `design-panel-page.md`) | §11.4 |
| platform | `src/platform/` | VM reservation, threads, SIMD, timers; for the felink session and the panel, sockets that raise no SIGPIPE and the check that an inherited descriptor is a stream socket | — |

`make install` puts the native tools in `PREFIX/bin` and the Ruby
tools, in the tree's own layout, in `PREFIX/libexec/cm2`, so that an
installed copy finds its files as the tree does and needs no
environment variable; `design-frontend.md` §7.7 gives the layout and
how the installed tools find `cm2-emu` and the shipped configurations.

A `cm2_machine_t` owns all state, so several machines can run in one
process; differential tests run two side by side. No global mutable
variable holds machine, tool or test state. Two kinds of process-wide
state exist, and neither can make one machine affect another:

- SoftFloat's controls and flags are thread-local, and each FPU
  wrapper sets every control a result depends on, the rounding mode and
  the tininess rule, and clears the flags before every operation and
  reads them after, so nothing carries between calls, and results do
  not depend on which device model last ran on a shard's thread
  (section 2.2).
- Facts about the host that cannot change while the process runs are
  computed once and cached; the only one is the set of fast paths the CPU
  can run (`src/core/fastpath.c`), asked of the OS on first use. The cache
  is an atomic written with the same value by whichever thread fills it.

**Two-phase clocking.** Every clocked component (the sequencer, the array
side, the FEBI) computes its next state from the current state of the
machine, and all components commit their next states in a separate phase.
The array side's parts (processor chips and memory, SPRINT, the FPUs, the
router and the cube wires, the I/O system) share the memory bus and the
cube wires within a cycle, so together they are one clocked component,
whose step has phases of its own (decision D22; `design-array.md` §6.1).
The order in which components are called within a microcycle therefore
cannot change simulated concurrency: two components that exchange values
in one cycle each see the other's value from before the cycle. No value
crosses from one component to another within a microcycle: every sense
output has a latency of at least one cycle (section 4.2), and a path the
sources show to be combinational across chips is modeled inside one
component. Run-ahead (section 4.2) is consistent with this, because the
sequencer's next state depends on the array only through sense outputs,
which are functions of bundles issued in earlier cycles. A host access
takes no part in a microcycle's computation: the cost model's access cut
places it between two microcycles (section 11.2), and the FEBI prepares it
from committed state and commits it with no microcycle in between, so host
and microcode operations are totally ordered (`design-febi.md` §6.1;
`design-timing.md` §6.6).

Every clocked component also reports its **quiescence horizon**: how many
cycles its next state will equal its current state, apart from counters
that advance in closed form. A component that is busy reports zero; one
that waits for an outside event reports the cycles until one of its own
counters crosses a threshold that changes its behavior, or infinity. Idle
skipping (section 8.3) relies on this report, so a new component takes part
in it by construction.

## 4. The nanoinstruction interface

### 4.1 One funnel

Every change to the array, SPRINT, FPU and network state is caused by a
**cycle bundle** passing through the nanoinstruction interface. The
microword interpreter and cm2 test programs are the producers of bundles;
a sequencer reset reaches the array side only through the reset word,
which the sequencer executes in its first slot after the reset and which
issues the idle bundle (section 4.2). Nothing else writes that state.
There is therefore one definition of what the hardware does, and every
control source inherits it.

A cycle bundle is everything the sequencer drives toward the array side in
one microcycle (manual §8.3, §8.4). Its layout is **generated from the
microword field table** (section 8.2): every value a `member` line of the
table declares, copied from a field or formed from the sequencer's
registers, becomes a bundle member, so the bundle cannot silently omit
one (`design-microword.md` §5.2). Among them are the CM opcode and
INSTR<15:0> after the "ARG INSTR" merge with the Y-bus, the twenty MADDR
lines, the SPRINT opcode, the FPU instruction and stall control, the cube
and I/O literals, the write-enable control, the chip-select register,
the I/O select register, the global-output source, the
forced-parity-error controls, and the
cycle-length, refresh and synchronization controls with the new-page
signal (read only by the cost model). Each record also carries
inference masks, kept apart from the values the hardware drives: its
provenance, with which the readers of its values record the inferences
those values rest on, and the inferences its word's own condition or
execution implies, formation's and the sequencer's, which the array
records when it executes the bundle (decision D7).
In a machine of several sections each sequencer drives its own section,
from its own datapath as well as its microword, so the bundle carries the
array-facing fields once per section (`design-array.md` §5.1). Beside
the records it carries the mask of the sections it clocks, which no
field declares: its producer sets it from what it drives, the sections
whose sequencers execute the slot or a test program's mask
(`design-partitions.md` §5.5).

The bundle carries raw fields as the sequencer formed them. Each consumer
decodes the fields it owns in exactly one place (the array decodes INSTR for
the processor chips, SPRINT decodes its opcode), so a corrected bit layout
is a one-place change.

### 4.2 Sense outputs and synchronization

The array side reports back to the sequencer through **sense outputs**: the
global result bit, which carries router status during a ROUTE, read data
from the selected chip, SPRINT and FPU status, and error conditions
(manual §7.6, §7.2, §5.7, §6.2).

The premise is that the sequencer's control flow depends on the array only
through these outputs. The sequencer computes addresses, loop counts and
the next bundle from its own registers; it learns something about the array
only when a microword samples a sense output, for example by latching the
global result ("save global") and later branching on the latched value
(manual §7.6).

**Rule: every sense output is a pure function of the bundle sequence issued
before it.** The sequencer may therefore run ahead of the array, queueing
bundles, until it executes a microword that samples a sense output. At that
point the array executes every bundle issued in earlier cycles, and the
sample is taken; each output's latency is modeled inside the array, and
counts the bundles that clock the output's section, all of them in a
machine of one section (`design-partitions.md` §6.11). Because the
sampled value depends only on the bundle prefix, the result is the same
however far ahead the sequencer ran and however the array divided its
work.

**One way to observe the array.** The array side is an opaque type whose
only exported read is one accessor, which first has the array execute
every bundle issued in earlier cycles. Everything outside the array side
that reads array-side state goes through it: a microword's sense sample, a FEBI
register whose value depends on the array (including conditions latched
while their report is masked), the native API's inspection calls, trace
sinks, the monitor, snapshots. No list of synchronization points has to be
kept: whatever observes the array drains the queue, so no observation
depends on how far the sequencer ran ahead. A trace sink observes from
its attachment to its detachment, and both drain the queue, so every
bundle reaches the sink attached when it was issued
(`design-array.md` invariant I17). Actions that only write
outside the array side, such as input-FIFO writes, leave the queue alone.
The machine's inference record, which the array owns and writes as
bundles execute, is the one other thing read out of the array, and its
reader, `cm2_array_inferences()`, refuses while a bundle is queued, so
every read of it too comes after a drain. Host work records into it
through the array's recorder, which drains the queue first, so its
entries too follow the bundles issued before them (`design-array.md`
§§7.1, 7.4, invariant I16).

**The array reads nothing but bundles.** Sequencer- and FEBI-side state that
changes what the array side does enters the bundle stream; the array side
never reads it directly. A sequencer reset, for example, forms no bundle
at the write that sets it: it reaches the array side as the reset word,
which the sequencer executes in its first slot after the reset is
released and which issues the idle bundle, costed by the cost model like
any other (`design-sequencer.md` §6.5). A FEBI write therefore never
needs to drain the queue to stay ordered with the bundles before it.

**Errors are sense outputs too.** An error raised on the array side (a
forced parity error, a SPRINT bounds or VP error, a floating-point exception
reported through SPRINT) can trap or halt the sequencer without any
microword asking for it. The array side marks every bundle that can raise an
error when the bundle is issued, from the actions it selects and a
conservative summary of array state; a mark may be set for a bundle that
raises nothing, is never clear for one that does, and steers only where work
runs, so nothing observable depends on it (`design-array.md` §7.3). Whether
an error reaches the sequencer is decided in the cycle the error would take
effect, not when its bundle is issued. Each cycle latches the error lines of
the bundle three before it, the latency `design-array.md` §6.10 chooses
(below), so an error line is pending while one of a section's last three
bundles asserted it. Before a cycle computes, the sequencer looks at those
three bundles' marks; when one is set, the array first executes up to the
cycle, and the sequencer inspects the three bundles' error lines, which
records nothing, and samples them, a sense output of that cycle, only when
one was asserted. Neither step consults the UCSR0 masks or the trap enable:
status register 1 latches every error the array raises, whatever the masks,
which gate only whether it traps, so every raised error changes state the
host can read (`design-sequencer.md` §6.14). A bundle that asserts an error
is always marked, so which cycles sample depends on the bundle stream alone,
and no result depends on run-ahead, which changes only which cycles inspect.
Array-side enables, such as the SPRINT error mode, are part of whether the
array raises the error. The latency from the error to its effect on the
sequencer is not documented; `design-array.md` §6.10 chooses it and labels
the choice an inference.

Errors depend on data, so every marked bundle ends run-ahead at its
inspection. `design-sequencer.md` measures how often that happens in
floating-point code (§12, `cm2-bench seq-runahead-depth`).
`design-sprint-fpu.md` §6.11 narrows SPRINT's marks with per-block
summaries of the conditions its configuration arms, so a SPRINT bundle
is marked only when it can detect an armed condition or writes the
enables, and floating-point code on clean memory keeps running ahead.

**Modeled time depends only on bundles and the sequencer.** Each
microcycle's cost is a function of the bundle sequence and sequencer-side
state. A cost that depended on array data would be reported as a sense
output, like an error; the cost model has none (section 11.3). Router
delivery times reach the sequencer only through sense outputs, the global
result among them (section 7).

The latency between issuing a bundle and its effect on each sense output
is part of the bundle-sequence semantics, specified per output in
`design-array.md` §6.10, not a property of how the emulator schedules
work.

### 4.3 Test programs

cm2 test programs are a project-specific text format of cycle bundles and
expected results, used to test the array side without a sequencer. They are
labelled as cm2's own format everywhere; they are not a historical encoding.
Test programs name nanoinstruction fields symbolically, so a correction to
the bit layout of INSTR (section 5.3) changes the field table, not the
tests.

## 5. Processor array

### 5.1 Memory layout

Memory is stored **address-major**: one row per bit address, each row
holding that bit for every physical processor in the machine, processor p at
bit p of the row (manual §5.1, §5.2).

- A nanoinstruction with a sequencer-supplied address acts on one bit
  address in every processor, so it touches one contiguous row.
- A node's 32-bit memory word at address a (the slice SPRINT reads and
  writes) is the 32 consecutive row bits of that node's processors, a single
  aligned 32-bit load or store.
- SPRINT indirect addressing supplies a separate address per node (manual
  §6.4). Such transfers are per-node gathers and scatters through the same
  row accessor.
- A machine of P processors and M bits per processor occupies M rows of P/8
  bytes, up to 8 GiB for 64K processors with 1 Mbit each. Rows are reserved
  as virtual address space and committed on first write. Storing an all-zero
  row into an uncommitted row leaves it uncommitted (it already reads as
  zero), so the memory clear in every cold boot does not commit the whole
  machine.

Which chip of a node supplies which half of the node's 32-bit word is
established by the 1991 slice routines (manual §5.2). Each chip also keeps
six check bits per address, stored as `design-array.md` §5.5 describes and
reserved and committed like the rows.

### 5.2 Address reduction

Memory addresses are 20 bits wide (manual §5.1). The sequencer drives
them to the processor boards on twenty MADDR lines, and the memory-size
code of sequencer register 2 decides which address bit each line
carries: the board's MADDR PALs rearrange the address when MADDR is
loaded (manual §5.3; `design-sequencer.md` §6.7). The bundle carries the
twenty lines as the boards receive them. The one row accessor decodes
them as the boards' wiring does: a memory of 2^m bits per processor
decodes lines 0 to m − 1, so the accessor masks the lines with 2^m − 1
(sizes are powers of two), and no line pattern can reach outside the
allocated rows. *Inference:* that a memory decodes exactly those lines
is the manual's reading of the wiring, rated strong (manual §5.3). Under
the code that matches the installed size a memory therefore decodes the
address modulo its size, and under the 1-Mbit code, which cold boot's
memory probe runs under, the smaller memories alias as the hardware's
do, so the probe sizes every memory as the hardware does (manual §16.4).
A result that uses a row whose lines above the installed size were set
records the inference `memory-address-alias`, since it rests on the
memory ignoring those lines. SPRINT's per-node indirect addresses reach
the memory through the same wiring table (`design-array.md` §5.5).
Sequencer bounds checking (manual §5.6) is separate: it is a modeled
machine condition raised by the sequencer, not a memory-safety
mechanism.

### 5.3 Processor state

Each processor has latches A, B and C, the flag latch F, the condition
latch COND, the router latch R and a cube-in latch, and flags TEST,
OVERFLOW, CARRY and CONTEXT, plus the ZERO/SINK pseudo-flag (manual §4.1;
BETA pp. 5-6). Each of these is stored as a plane with the same layout as
a memory row. The nanoinstruction semantics (manual §4.2, §4.3) are
specified in `design-array.md` §6.3 with their sources. The Beta chip
specification gives the bit layout of INSTR for every cycle [BETA p. 7]
and the meaning of its fields [BETA pp. 7-11; manual §4.3]. Among them
is `bsel`: a LOADA with `bsel` set also loads the B latch, from the
router's data bus when the Which-Dims-Send field of the Cube-Control RUG
register holds 19, and from the cube-in latches otherwise [BETA pp. 7,
16, 23]. Every 3-bit flag field selects one of eight flags, numbered as
the 1991 chip definitions number them: 0 CARRY, 1 CONTEXT, 2 TEST, 3
OVERFLOW, 4 and 5 reserved, 6 the router's request/grant flag (Com-E) and
7 ZERO/SINK (manual §4.1; BETA p. 5 gives four general and four special
flags). Whether the chips that ran the 1991 microcode follow the
specification in every detail is manual §22 item 3.

### 5.4 Two engines

- The **scalar reference engine** processes one processor at a time with the
  most direct code possible. It is the definition the other engine is tested
  against.
- The **packed engine** processes 64 processors per machine word (128 with
  NEON). A truth table T, LOADA's carry table or LOADB's sum table, has
  bits t0..t7, and bit n is the output for index n = 4A + 2B + F, with A
  the high index bit, B the middle and the flag F the low; A AND B is
  binary 11000000 [BETA pp. 4-5; manual §4.3]. Each bit t is expanded to a
  constant plane (all ones if t is set, else all zeros), and the result is
  `sel(A, sel(B, sel(F, t7, t6), sel(F, t5, t4)),
  sel(B, sel(F, t3, t2), sel(F, t1, t0)))`
  where `sel(m, x, y) = (m & x) | (~m & y)`. That is seven bitwise selects
  per word, identical for all 256 tables, without branches.

Processor counts are multiples of 32 (one node). The packed engine keeps
bits beyond the processor count at zero by masking stores, so padding
never holds stray values.

The packed engine takes a bundle in one pass, the chips' drives, lanes
and receive together, when the general step, which resolves the buses
one by one and stays the reference, would call no rows or drive hook:
no part gives per-node rows or declares a bus. The chips' pass also
needs that no drive of the chips on the buses it folds reads a part's
values. The cube pins, which only the chips drive and the cube wires
resolve, are not folded: in a bundle that latches, or whose chips drive
them, the one pass runs them through the function the general step
runs every bus with, before any receive. A part's receive, or a chip's
send of R loaded in the same cycle, reads the resolved lanes only where
no clocked section drives or writes a memory lane. Every lane then
carries the stored word, which both steps take from one function: the
general step overlays the drivers on it, and the one pass calls it
before the cube pins and the receives, as SPRINT's loads from memory
beside a NOP and the router's llsr LOADB need. The other owners'
receives then run as in the general step (decision D36;
`design-array.md` §6.12).

### 5.5 Sharding and fused kernels

For large machines the packed engine divides the processors into contiguous
shards of whole nodes, one per worker thread. Every shard applies the same
ordered bundle sequence to its own processors.

**Every bundle is a shard barrier unless it meets the eligibility
conditions of `design-array.md` §6.13, among them that its decoded actions
prove it node-local and unable to stop.** A barrier means: workers finish
all earlier bundles, one thread performs the bundle, and workers resume.
Each entry of the decoder's tables is an action that declares what it can
do: the stops and errors it can raise, the buses it drives, and whether its
effect stays within each node (for example, a LOADA with no cube or NEWS
transfer touches only each processor's own memory and latches). A bundle's
locality and whether it may stop are derived from the actions it selects,
not kept in a list maintained by hand, and a part that does more than its
actions declare makes the array fail (`design-array.md` §5.2, §7.3).
Consecutive eligible bundles run as one batch with one barrier, and the
shards' outputs combine by reductions that do not depend on order, so
results are independent of the number of threads, and a bundle whose
locality is unknown is simply slower (`design-array.md` §6.13).

A **fused kernel** runs a batch of eligible bundles that matches a
pattern (for example the LOADA/LOADB/STORE loop of a k-bit add) with the
loops interchanged: for each word of its shard it applies every bundle of
the batch, through the same step functions as unfused execution, before
it moves to the next word. It therefore computes everything the unfused
path does, needs no admission conditions beyond eligibility, the
pattern and one predicate, that in its bundles the step calls the hooks
of no owner but the chips and the memory port, since a loop over words
runs only their step functions,
and is defined as equal to the bundle-by-bundle execution it replaces
(`design-array.md` §6.14).

## 6. SPRINT and the FPUs

Each node has one SPRINT chip and an optional FPU (manual §6).

- **SPRINT** holds transposers A-C, plus D on later SPRINT revisions (32 x
  32 bits each, with pointers), the bypass register, the conditionalization
  register, the status transposer, the configuration ("RUG") register, and
  the indirect-addressing base, bounds and scratch registers. SPRINT opcodes
  in the bundle drive it. The SPRINT revision is part of the configuration;
  cold boot probes it (manual §6.2).
- **FPU models**: WTL3132 and WTL3164, one type for every node, chosen by
  the configuration's FPU key, or none; mixed populations stay reserved
  (section 9.4). The WTL3132 model follows its
  data sheet: denormals flushed to zero, NaN and infinity operands not
  detected, round to nearest only, and multiply-accumulate without rounding
  between the multiply and the add (manual §6.3). Where the data sheet gives
  only an error bound (the exact multiply-accumulate intermediate) or leaves
  a result undefined (NaN operands), the model returns a documented choice
  labelled as an inference (section 1.2). The WTL3164 model follows
  Weitek's data sheet for the part, as TMC's boards wire it: every code
  word decodes through one table of the sheet's instruction listing, and
  an encoding the listing does not give is reserved and makes only its
  transfer (`design-fpu.md` §6.2; research survey §57).
- **One part.** SPRINT and its node's FPU are one array part: the float
  bus and the status lines run between those two chips only, so they are
  internal to it (`design-sprint-fpu.md` §3.1). The part runs the FPU
  models, which `design-fpu.md` specifies, through one interface
  (`design-fpu.md` §7.1).
- Each FPU model calls SoftFloat only through its wrapper, which applies the
  device's documented deviations from IEEE behavior, so each deviation is an
  explicit, tested piece of code rather than an accident of host arithmetic.
- **Host floating-point fast path.** A fast path runs a class of FPU
  operations on the host's IEEE arithmetic (NEON). An operation joins
  the class only where the host result equals the SoftFloat path's by
  construction. The path is defined as equal to the SoftFloat path,
  which stays the reference; it has an off switch and is differentially
  tested against it (section 12.1). `design-fpu.md` §6.4 names
  the class as a *domain*: normal operands and a finite result of at
  least 2^-125 in magnitude, for the WTL3132's adds, subtracts and plain
  products and the WTL3164's single-precision add and multiply under
  round to nearest. Every lane outside it takes the SoftFloat path, among
  them every behavior the model labels, such as the Weitek's NaN and
  underflow results. Three host questions are settled by construction:
  - *Flags.* AArch64's exception flags (FPSR) accumulate across the lanes
    of a vector operation, while each node's FPU keeps its own; inside
    the domain each lane's flags follow from its value, so the path never
    reads the flag register.
  - *Controls.* The rounding and flush-to-zero controls (FPCR) and the
    flags (FPSR) are per thread, and shard 0 runs on the caller's thread.
    One platform wrapper is therefore the only way into the path: it
    saves the host's controls and flags, writes a fully defined control
    word (round to nearest, traps off, every flush, default-NaN and
    alternate mode off), and restores the host's on every exit, so no
    FPU operation changes the embedding program's floating-point
    environment.
  - *Tininess.* The primary host detects tininess before rounding under
    its default controls and after rounding with FPCR.AH set, and FZ and
    FIZ flush (host measurements §9). The domain excludes every lane in
    which tininess or flushing could matter, so neither the host's rule
    nor SoftFloat's, which detects after rounding by default
    (`third_party/softfloat/source/8086-SSE/specialize.h`, line 48), can
    change a result the path computes.

  The SoftFloat path's NaN rules and tininess detection are not the
  Weitek parts'. No SoftFloat specialization returns either part's NaNs.
  The WTL3132 never produces a NaN from arithmetic, its diadic "ALU only"
  functions and fabs clamp NaN operands to infinity, and other NaN
  operands are undefined [WTL3132 pp. 14, 43]. The WTL3164 returns the
  default NaN 0x7FFFFFFF (0x7FFFFFFFFFFFFFFF in double precision)
  [WTL3164 pp. 159, 161]. The wrappers therefore produce the Weitek NaN
  results themselves and never pass SoftFloat's through. The WTL3164
  judges tininess after rounding [WTL3164 p. 161], as SoftFloat can be
  told to; the WTL3132 flushes results "in the range 0 < x < 2^-126"
  without saying whether x is rounded [WTL3132 p. 43].
  `design-fpu.md` records the open points as labelled inferences,
  and the fast path's domain excludes every lane they decide.

SPRINT and FPU data are stored as arrays indexed by node. The FPU's
control (its latches, the instructions in flight, the WTL3132's mode,
the WTL3164's code register and which classes of FPU state have been
written, since the FPU has no per-node write enable) is driven alike in
every node of a section by that section's sequencer, so it is kept once
per 1,024-processor block and computed once per range (`design-fpu.md`
§3.1). For the WTL3132 that equality holds by the hardware's
construction. The WTL3164 keeps its timing settings (multiplier
latency, I/O mode, FPEX timing) in status registers each node loads
from its own float bus, and loads its code register from the bus too,
so the model holds the timing to cold boot's setting and the code
register to one word per section: a status load that would select
another timing, or a code register load whose bytes differ between
nodes, stops as `part-unmodeled` (`design-fpu.md` §6.2). Every word
that can decode to such a load is declared as one that may stop, so it
runs on the serial path, whose range is the whole section, and the
check sees every node (section 5.5); narrowing that declaration would
let a shard check only its own nodes. Its bypass
setting, rounding mode, enables and controls are node data. Every SPRINT
action is node-local: the transposer cube swap moves data between nodes
through the processor chips' cube wires, not through SPRINT (manual
§§6.2, 7.4; `design-sprint-fpu.md` §6.3), so SPRINT bundles shard like
any node-local bundle, except an ISOP, whose per-node rows the array
cannot know before the step (section 5.5). FPU work shards like the
array's: a 64K machine has 2,048 FPUs, so a machine-wide operation on
one thread would be 2,048 SoftFloat calls. The FPU models run per node
within the array's shards, with results independent of the shard count.

## 7. Communication

All communication hardware is driven by bundles, like the rest of the
array side (manual §7).

- **Cube wires, the flipper and NEWS.** The hardware moves bits along the
  twelve inter-chip dimensions and the four on-chip dimensions (manual §7.1,
  §7.3). The STORE fields `cube` and `edge` and the RUG-CUBE and RUG-NEWS
  operations are the controls for these moves; the Beta chip specification
  defines them and the flipper [BETA pp. 19-20, 23-25; manual §4.3].
  The microword's CUBE-CNTL field drives four signals, send and latch for
  the even and for the odd chips (manual §7.1). *Inference:* they reach
  the chips' SendR and LatchR pins, which let a chip drive and latch its
  cube wires [BETA p. 23], as their names suggest; no drawing shows the
  path (inference `cube-cntl-pins`, `design-router.md` §6.2), and the
  even and odd groups are themselves an inference (`design-array.md`
  §6.9). The flipper and the chip side of these
  controls belong to the processor-chip model (`design-array.md` §6.5,
  §6.9); the wires, their topology and NEWS belong to `design-router.md`.
- **Router.** One router node per chip. Its knowledge comes in two levels:
  - The **ROUTE interface and message format** are known from the 1991
    router microcode and diagnostics (manual §7.2; research survey §16,
    findings 9-12). Known are the bit positions of the ROUTE fields
    `cycle`, `check`, `xor`, `snarf` and `odd`; the values of `check` and
    `snarf`; which half of the memory word `odd` picks; the schedule of
    `cycle` and `xor` values the microcode issues in each petit cycle, in
    which `cycle` 2d + 1 makes the heart column for dimension d decide,
    61 makes every column decide and 62 is idle, and `xor` names
    dimension k at cycles 2k and 2k + 13; the meanings of STORE's
    message-parity codes, but for the direction of two of them; and the
    order in which a message's bits enter and leave the processors (a
    present bit, the relative cube address low bit first, two bank bits,
    four processor bits, the data and a parity bit). So are each chip
    kind's buffer counts, the injection order, the per-row enables of
    desperation routing, the combining functions and the ejector. Plan
    gate G3 checks them against `cmverify`'s router tests.
  - The **router's internals** are inferred in part. The heart's
    decision rule fits TMC's decision table and its heart tester's
    expectations, and a forward and a backward data path, with the
    column modes that the `cycle` values select, reproduce every output
    the heart tester records for its switch tests (`design-router.md`
    §§6.7-6.9; research survey §§40, 40.1). TMC's testers' comments give
    the polarity of empty-p and three of the address checker's actions,
    and the 1991 backward code shows which registers its backward pass
    replays (`design-router.md` §§6.9, 6.10). No source settles the rest
    of the address checker, among it whether latch deliver also loads
    empty-p as a tester's comment says; how a get's reply fans out and
    which registers map replies to processors; the order in which three
    or more messages for one address combine; the parity units' latches,
    what a check compares and what the message parity covers; which
    direction message-parity codes 1 and 2 act on, where TMC's testers
    and its 1991 backward code disagree and no 1991 routine tells them
    apart; where deliver-p acts on the ejector's stages; or what `xor`
    does (manual §7.2, §22 item 4). These decide which message survives
    when overwrite combining keeps one, when delivered bits reach
    memory, and where a get's replies go. cm2 fixes a
    deterministic rule for each, labelled as an inference, until a
    source pins it; TMC's router verifier expects two runs of one send to
    leave the same router state at every petit cycle (manual §7.2), which
    such a rule meets. The ejector is three stages per combining row
    that only ROUTE moves, inferred from TMC's send schedules and
    testers, which put a delivered bit in the processors five llsrs
    after it leaves the heart; where deliver-p gates them, and that a
    backward ROUTE moves them too, are inferences, and every forward
    read of the route bus records them (`design-router.md` §6.12).
  The hardware delivers messages into the right virtual-processor region of
  memory (manual §7.2), so that addressing is part of the router model.
  During a ROUTE each chip's global pin reports whether any of its router
  buffers holds a message, and the router microcode tests through the
  global result that every buffer is empty (manual §7.2; research survey
  §16, findings 11, 13). *Inference:* the global result is the OR of the
  chips' pins across the machine (manual §7.6).
- **Global result.** Each processor contributes one bit, and the result
  is a sense output; that it is the OR across the machine is the
  inference above (manual §7.6). The chips' global pins and each section's
  lines belong to the processor-chip model (`design-array.md` §6.10); how
  a sequencer combines its section's lines and the global it takes back
  belong to `design-sequencer.md` (§6.10), and the Nexus's OR over the
  sequencers of a gang to `design-partitions.md` (§6.6). No FEBI or
  Nexus register reads the global.

## 8. Sequencer

### 8.1 Microcontroller model

The sequencer model follows the rev-4 microcontroller described by the
surviving microcode assembler (manual §8.2, §8.3): a 2910-compatible
microsequencer (IDT49C410A, a 16-bit sequencer with a 33-entry stack;
the board's BANKSW PAL supplies micro-address bits 17:16, which do not
address the 64K-word control store, section 8.2), a 32-bit
2901-compatible ALU built from two IDT49C402A slices with 64 registers and Q,
the D-bus and Y-bus with their source and destination selects, MADDR and the
two bounds windows, the 16K-word scratch RAM and its address counter, the
shift register, the dispatch register, the sixteen branch conditions, the
literal overlays, nanoinstruction formation, the input and output FIFOs, the
performance monitor, and the encoded control fields. Full-stack and similar
behaviors follow the parts' data sheets where those are available, and are
labelled inferences otherwise.

### 8.2 Control store and decoding

The control store holds 65,536 raw 128-bit microwords. The board
addresses it with UA<15:0> only: UA<17:16>, which the host sees in the
control-store address register, come from a page register that does not
reach the store (companion §2.4). The fetch index is therefore 16 bits
wide and cannot leave the store. The loader fills addresses 0-65,535 and
writes zeros to unused ones (manual §10.3); a fetched word with even
parity violates the microword's odd-parity field and is a machine
condition, not a crash.

Every write to the control store, whether from the FEBI or from a snapshot
restore, goes through one function that stores the raw word and its
predecoded form together, so the predecoded copy cannot go stale. The
content hash used for identity (section 1.3) is computed from the raw words
of the whole control store when it is needed, so it does not depend on the
order of the writes.

The decoder is generated from a **field table**,
`research/microword-fields.txt`: field name, bit position, width, value
meanings, the literal formats in which each field is present, and the
bundle members formed from the fields (section 4.1). The table is the
product of the microcode archaeology, with every field's position cited
to its evidence; it comes from the assembler's field definitions, and
research survey §13, §18.4 and §21 check it against the recovered
images. The research reader and the C generator both read it
([`design-microword.md`](design-microword.md)). One table serves both
control-store layouts: the assembler compiles one pool of microwords in
one format, and the layouts are two address maps over that pool (manual
§15.2).

A field is present under the values of the selector LIT-VERT for which
the hardware gives its bits that meaning, and decodes to zero under the
others. The branch-address bus, the sequencer's counter and INSTR<11:4>
take their literal bits whatever LIT-VERT selects, so the next address,
the count and the truth-table byte are present in every word; these are
labelled inferences, and the microcode relies on them (companion §3.6;
research survey §13, §21). The cube and I/O controls are NOP in the
formats without them. A field value the sources do not define, a set
reserved bit, or a word that breaks a documented constraint between
fields (such as the literal on the D-bus under a LIT-VERT value that
leaves no plain literal) marks the word, which raises a modeled stop if
executed. Each word's CLK-CNTL field gives the length of the cycle in
which its bundle executes (companion §2.5); the assembler's cycle-length
rule and its other derived-field rules are not part of the machine
(manual §9.1; research survey §18.4).

### 8.3 The microcode is the only sequencer

The sequencer always interprets the loaded microcode, one microword at a
time. There is no native reimplementation of microcode routines.

This is a deliberate choice. Replacing a routine with native code would
have to reproduce everything the front end can observe while it runs: the
micro-PC (which the driver reads), the timing of FIFO pops and pushes, the
performance monitor and modeled time. It would also have to track which
routine occupies which control-store addresses after the guest rewrites
them. And it would reimplement Thinking Machines code. The estimate in
section 13 suggests the array side, not microword interpretation, dominates
the cost, so speed comes from elsewhere:

- the predecoded control store (section 8.2);
- **idle skipping**: once the bundle queue is drained, if every clocked
  component, the sequencer included, reports a nonzero quiescence horizon
  (section 3), the emulator skips to the earliest horizon or the next
  event, whichever comes first. This is the case, for example, when the
  sequencer waits on an empty input FIFO or a full output FIFO with the
  array idle, in a loop of up to 32 words whose state repeats but for
  counters, the counted wait of the blinking display included
  (`design-sequencer.md` §6.9). Counters advance in closed form, and the
  skipped cycles, including refresh, are charged exactly;
- **active skipping**: a loop of up to 32 words whose bundles are active
  but leave the array as they find it, the blinking display's address
  scan over rows that hold zero included, is applied period by period
  after the array has audited one period of it as quiet; each further
  period is evaluated with the reference computation, and a copy whose
  MADDR lines differ is applied only when the array's row match finds
  its row holding what the observed row held (decision D32;
  `design-sequencer.md` §6.17, `design-array.md` §6.17);
- run-ahead batching (section 4.2) and fused array kernels (section 5.5).

Plan gate G4 revisits this choice only if measurements show the interpreter
is the bottleneck.

### 8.4 Errors and traps

Bounds violations, parity-error injection, forced traps and FIFO errors are
modeled as the sequencer conditions the microword documentation defines
(manual §8.3): status bits in status register 1 (UCSR1, manual §8.5),
with the error masks in UCSR0 (manual §10.2), traps through the trap
vectors, CM exceptions reported to the FEBI.

## 9. Front-end interface

### 9.1 FEBI register block

The FEBI model implements the Sun VME FEBI register block (manual §10.2):
the CSR, interrupt vector, HBUS data and status, Nexus status and shadow,
the microcontroller status registers UCSR0 and UCSR1 (UCSR2 is used only
with the CM-1), the control-store address and data registers, the HBUS
no-op register and the microcontroller FIFO, each repeated over a 1 KB
window, and the EEPROM at offset 0x8000: 2,048 bytes, one in the low 8
bits of each word from 0x8000 to 0x9FFC, in a window of 8,192 words
(manual §10.2; research survey §16, finding 22). That offsets 0xA000 to
0xFFFC alias the device, its decoder ignoring the offset's high bits, is
the manual's inference (manual §10.2), and no source says what the high
24 bits of an EEPROM word read. `design-febi.md` owns both as registered
inferences (section 1.2): an access that rests on one records it, and
stops in strict mode. Reserved ranges read as the hardware returns them
where known, and otherwise raise a modeled stop.

The control-store data register works in both directions: after an address
is written to UCCSA, four writes to UCCSD load a microword and four reads
return it (manual §10.3). *Inference:* the four writes fill words 0-3 of the
microword in the order written, the order the March 1987 microcontroller
definition states for its 112-bit word (manual §10.3).

A front-end write to a full input FIFO completes like any other, and its
word is lost. The sequencer board acknowledges every FIFO access whatever
the FIFOs hold, the chips ignore a write while full, nothing records the
lost word, and no full line leaves the board (manual §10.2, §12.1;
research survey §31). That the FEBI then completes the transfer normally
is an inference `design-febi.md` records (`febi-ififo-full`). The host
library never overfills the FIFO (manual §12.1), so only misbehaving
guests reach this path. *Inference:* a front-end read of an empty output
FIFO waits until a word arrives, and raises the FEBI's timeout condition
if none arrives within the timeout. The driver's read path suggests it
(manual §12.1), and `design-febi.md` records the evidence for the choice
(`febi-fifo-wait`).

A front end whose bus has a timer bounds every access by it: the 600MP's
VME master ends any cycle 204.8 us after it starts, whatever slave is
addressed (`design-frontend.md` §5.2). The contract's entry point gives
each access of such a stream that deadline (section 10.2). An access the
FEBI has not ended by the deadline completes there with a timeout, and
`design-febi.md` defines what the aborted cycle leaves in the FEBI's
state. The native API's stream has no bus timer (section 9.3), and replay
uses the timer of the stream it replays.

When a full-system session ends, by a modeled stop or by either side
failing, the FEBI stays on the bus with its CM side disconnected: the FEBI
model computes, when the session starts, the values its registers read in
that state, and the forwarding slave answers from them for the rest of the
QEMU process (`design-frontend.md` §6.4). `design-febi.md` defines the
values.

The FEBI has one implementation and three possible clients: the
full-system front end through the forwarding protocol, the user-mode front
end whose guests reach it through their mapped window, and the native API.
All three reach it through the front-end contract's one entry point
(section 10.2).

### 9.2 Nexus

The Nexus model connects up to four front ends, the FEBI units of the one
modeled front end, to the sequencer sections. R0's write ports group the
sequencers into partitions, every host operation acts on one whole group,
and the members of a gang stay in step, with equal FIFO lines and a
pending output word on all or none, or the machine stops
(`design-partitions.md`). A POP without the direct bit answers from the
member that holds the data: the output FIFO keeps beside each word a
quarter tag, the two chip-select bits that name a section, and the rule
of `design-partitions.md` §6.3 picks the member by the tag of the
lowest member's oldest word. That is an inference from the sequencer
board's drawing; cold boot's sizing of a ganged machine needs each
probe read to return the holder's value, and the tag is the drawn path
that can select the holder's word. A register read without the direct
bit answers from the lowest member, by the same rule.
`design-febi.md` specifies one unit's registers and the Nexus for one
sequencer, which a group of one is by construction.
*Inference:* ganged sequencers execute the same microcode in lockstep
(manual §3.2), so every section of a ganged partition steps in the same
cycle; `design-partitions.md` §6.8 records the evidence. Their data can
differ, though, and so can what they drive. Each section has its own
read-data register, and the 1991 slice-read routines leave the selected
chip's word in one sequencer's register and all ones in the others before
combining them through the shift registers (`design-array.md` §6.8), so the
model keeps sequencer data per section. Each sequencer drives its own
section, from its own datapath as well as its microword: the 1991 software
keeps a chip offset per sequencer, which some routines add to chip select
so that each section addresses its own chip in the same word, and its
time-sharing copy passes each sequencer's own scratch-RAM words to its own
section through INSTR. The bundle therefore carries every array-facing
field once per section, and each section executes its own record; sections
whose records agree in every field but chip select and the inference masks
share one decoding, and each section's chip select is reduced to what it
addresses in that section alone (`design-array.md` §5.1, §5.2, §6.1). The
lockstep inference covers the timing, not the control flow: cold boot's
chip-offset probe has each sequencer branch on its own section's read data
between synchronizing branches, and the router's backward pass loops on a
count each sequencer reads from its own section. Sequencers on different
paths keep executing one word each per slot, each section on its own
record, and a gang whose paths would leave it out of step, its FIFO lines
unequal or a pending output word on some members only, stops
(`design-partitions.md` §6.7). Independent partitions share the slot and so
one clock, by the project owner's decision (`design-partitions.md` §6.8),
and several front ends are FEBI units in the one front end's access stream
(`design-partitions.md` §6.13).

### 9.3 Native API

`include/cm2/` exposes a C API for tools and tests: create a machine from
a configuration, load assets by path (identifying each by its hash,
section 1.3), read and write the registers of a named FEBI unit, issue
macroinstructions by name (the `.mis` file maps names to dispatch codes,
manual §12.1), run and step, inspect state, save and restore snapshots,
and attach trace sinks. Its register calls are a front end of their own:
each enters the contract's entry point (section 10.2) stamped with the
machine's current time, in a stream with no quantum, no bus timer and
posting off, so a native access is checked and recorded like any other
(`design-frontend.md` §5.1). The native microcode loader
(`cm2-emu boot`) uses this API to put a microcode image into the
control store through the same FEBI registers `coldboot-paris` uses.

### 9.4 Configuration

A configuration is a text file of `key value` lines naming the machine
(section 1.3), including the SPRINT revision, the FPU type of each node
group (a uniform population or a mixed one), and the I/O boards. The parser
accepts only known keys and values, rejects duplicates, and checks
cross-field consistency (for example that the processor count is a valid
size for the model and sequencer count). Small processor counts are
accepted only by the engine-test harness; a configuration that runs
microcode must describe a machine that existed. The first supported machine
is a CM-2 at 7 MHz with one sequencer, 8K processors and no FPU; WTL3132
configurations follow, and WTL3164 configurations are scheduled with the
breadth items (plan, "Target machines").

The file is ASCII text of at most 64 KB and lines of at most 256 bytes.
`#` starts a comment; every other non-blank line is a key and one value,
separated by spaces or tabs. There are no defaults, so a configuration
always names its machine: every key appears exactly once. Numbers are
decimal, without sign or leading zeros. The configuration describes the
CM-2 and its FEBI boards and nothing about the front end that drives
them: whatever program drives the FEBI, the machine is the same.
`cm2-emu` takes it as a file (`-c`) or as `-s key=value` flags, one per
key, never both; the flags go through the file's per-entry rules, so
both forms give the same configuration, canonical text and hash
(`design-frontend.md` §5.7, invariant I15). The full-system front end's
own settings are the `frontend.` keys of `cm2-launcher`'s
configuration, a file in this syntax whose `machine.` keys hold this
configuration's settings, which the launcher passes to `cm2-emu` as
flags (decision D30; `design-frontend.md` §5.7).

| Key | Values | First machine | Source |
|---|---|---|---|
| `model` | `cm-2`; `cm-2a` and `cm-200` are recognized and rejected as unsupported | `cm-2` | manual §21 |
| `clock-hz` | CM clock in Hz: 7000000 for a CM-2 | 7000000 | manual §9.1 |
| `processors`, `sequencers` | a machine the CM-2 was built as: 8192/1, 16384/1, 16384/2, 32768/2, 32768/4 or 65536/4; sequencer x drives section x (`design-partitions.md` §5.1) | 8192, 1 | manual §3.2 |
| `memory-bits` | memory per processor in bits: 65536, 262144 or 1048576 (section 5.2) | 65536 (placeholder) | manual §2.2, §5.1, §5.3 |
| `chip` | the processor chips' kind: `beta`, `boxer` or `stud` in every chip | `beta` (placeholder) | manual §18, §21; `design-array.md` §7.7 |
| `sprint` | `version-1` (transposers A to C) or `version-2` (A to D), the chip versions cold boot records; there is no value for a machine without SPRINT, since every node has a SPRINT chip, with or without an FPU [CMIS pp. 7, 9] | `version-1` (placeholder) | manual §3.1, §6.2 |
| `fpu` | `none`, `wtl3132` or `wtl3164` in every node | `none` | manual §6.2, §6.3 |
| `io` | `none`, or `framebuffer:B:I`: one framebuffer at backplane B, 1 to 8, any backplane the machine has (`design-framebuffer.md` §5.1), with I/O board number I, 1 to 3 (`design-framebuffer.md` §7.1) | `none` | manual §§11.3, 16.6 |
| `microcontroller` | `rev-4` | `rev-4` | manual §21 |
| `nexus` | `rev-3`, the revision whose registers manual §3.3 gives and the Nexus model implements; `rev-2` and `single-channel` are recognized and rejected as unsupported: a rev 2 board doubles the refresh overhead, and a diagnostic's comment calls a read of its register 3 destructive without saying what it destroys; a single-channel Nexus has a register 3 whose layout is not recovered | `rev-3` | manual §3.3, §21; research survey §16, findings 18, 27 |
| `febi` | `sun-vme-rev-2` | `sun-vme-rev-2` | manual §21 |
| `febi-units` | FEBI boards in the front end, 1 to 4; unit u is cabled to Nexus host port u (`design-partitions.md` §5.1) | 1 | the driver's configuration entry defines units 0 to 3 [ARC611 `sys/cm.config.sun4`] |
| `febi-vme-base` | the VME A24 address of unit 0, a multiple of 65536, each further unit 65536 above the last, with every unit's block inside A24 space (`design-partitions.md` §6.13); the driver's entry uses 8388608 (0x800000) | 8388608 | ARC611 `sys/cm.config.sun4` (section 10.3) |
| `febi-vme-am` | the address modifier the boards decode: 61 (0x3D, A24 supervisor data) | 61 | research survey §10; `design-frontend.md` decision Q4 |

A placeholder holds the place of a first-machine value that no source
fixes; the plan's research track, in its item on the first target
machine's variant, replaces it.

Later variants extend the table without changing the format: a new value
for an existing key (`cm-200`, an I/O board), or a new key. Three value forms
are reserved for that and rejected until specified: a mixed FPU population
is a comma-separated list of FPU types with node ranges as the value of
`fpu`, a mixed chip population is a comma-separated list of kinds with
chip ranges as the value of `chip`, and several I/O boards are a
comma-separated list as the value of `io`. `design-febi.md` §14.1 owns
the format and the key table, which this table summarizes; each
subsystem's design defines the values of its keys.

## 10. Front-end environment

### 10.1 Why the front end is emulated

The CM-2 runs nothing by itself: a front-end workstation drives it through
the FEBI (manual §10). The Thinking Machines software that survives (the
system tools `coldboot-paris`, `cmattach` and `cmverify`, the Paris runtime,
and every compiled program) consists of SunOS 4.1 executables for SPARC
front ends [ARC611]. Running them is worth more than replacing them:

- `coldboot-paris` encodes how a real machine is brought up, including steps
  no manual describes, so running it exercises the emulated hardware the
  way the hardware was exercised.
- `cmverify`, the system's own hardware verifier (manual §18), is a
  conformance suite cm2 does not have to write.
- The control store `coldboot-paris` leaves must equal what
  `cm2-emu boot` loads (section 12.1), which cross-checks cm2's
  native loader.
- Thinking Machines programs exist only as SunOS executables.

A native front end would reimplement Thinking Machines software (section
1.4), and would encode cm2's own reading of the protocol on both sides of
it.

### 10.2 Two routes and one contract

The front end can run in one of two ways. cm2 takes the full-system route,
as plan gate FE decided: a SunOS 4.1.4 kernel with the driver built in
probes and resets the FEBI over the VME bus of a patched SPARCserver 600MP
model, and a guest program opens `/dev/cm` and maps the FEBI's registers
(research survey §10). The user-mode route is the fallback:

- **Full-system** (section 10.3): SunOS 4.1 itself,
  with the Thinking Machines driver built into its kernel, runs on a sun4m
  machine emulated by a patched QEMU and reaches cm2's FEBI model over a
  modeled VME bus. The real kernel and the real driver run, so cm2
  reimplements neither.
- **User-mode** (sections 10.4 and 10.5), the fallback: cm2 emulates a SunOS
  process environment itself, with `/dev/cm` at the driver's user
  interface.

The full-system route needs what the user-mode route does not: SunOS 4.1
installation media, a proprietary input the user supplies (section 2.3); a
SunOS release that both boots in QEMU's model and accepts the driver; and a
model of the machine's VME interface. SunOS installs and boots on the 600MP
model itself, under QEMU's bundled firmware with an NVRAM script, with no
Sun PROM (research survey §12).

**The front-end contract.** Both routes give cm2 the same six things, and
the rest of cm2 depends only on them, never on the route. cm2 implements
the contract once, as one entry point that both routes, replay and the
native API call, and it records the stream there (`design-frontend.md`):

1. **Accesses.** A stream of FEBI register accesses (reads, writes,
   interrupt acknowledgments and bus resets), each stamped with the
   modeled time at which it happens. Times never decrease: an access
   stamped earlier than the completion time of the access before it
   (below) is a protocol error, which ends the run. No access is stamped
   more than one quantum after the last delivery point either, so no
   access can make the model run far ahead; the budget bounds a session as
   a whole (section 2.4). cm2's reply to each synchronous access carries
   the modeled time at which the access completed: its stamp, or later if
   it stalled, and, where the front end's bus has a timer, never later
   than one bus timeout after its stamp, when the timer ends it (section
   9.1). The front end makes no
   later access, and reaches no delivery point, before that time. It lets
   the guest run on meanwhile only where the front-end hardware it models
   does: the 600MP's one-deep write buffer accepts a write and lets the
   processor continue (section 10.3; decision Q1 of `design-frontend.md`).
   cm2 enforces this through the ordering rule, so front-end time is never
   behind machine time at a delivery point, whatever the front end does,
   and a stall costs the guest what it cost on the modeled hardware.
2. **Yields.** A running guest yields exactly one quantum of modeled time
   after the last delivery point, unless a synchronous access comes first,
   so it meets a delivery point at least once per quantum (section 11.2).
3. **Delivery points.** Machine events (interrupt requests, wake-ups) reach
   the guest at the first delivery point at or after their time. Every
   synchronous access and every yield is a delivery point; a synchronous
   access is one at its completion time.

   A write to the input FIFO returns nothing the guest reads, so a front
   end may *post* it: send it without waiting for a reply. A posted write
   is not a delivery point. Posting is allowed within a credit that cm2
   grants in each synchronous reply. The FEBI model computes the credit:
   the FIFO's free space while the FEBI is in its accepting state, the one
   state in which a FIFO write does nothing but enqueue its word
   (`design-febi.md` §6.5 defines it), and zero in every other state; with
   several FEBI units, the least of the units' credits
   (`design-partitions.md` §6.13). The front
   end is the FIFO's only producer, so the free space can only grow until
   the next synchronous access; a posted write within the credit therefore
   fits and completes at its stamp, as it would synchronously. A FIFO write
   beyond the credit is sent synchronously, and a posted write beyond it is
   a protocol error. The machine can still leave the accepting state on its
   own after granting the credit (a sequencer error, for instance). cm2
   applies every posted write at its stamp, in the state the machine is in
   then; if a synchronous write there would have lost its word or faulted,
   the run ends in a modeled stop that names posting, and a rerun with a credit
   of zero reproduces it synchronously. Posting therefore never silently
   changes a result: a credit of zero is its off switch, in the fast-path
   registry (section 12.1), whose differential tests compare posted and
   synchronous runs.
4. **Identity.** The front end has an identity of its own, which the
   program that runs it records beside each run's results and in each
   paired snapshot, where a mismatch fails like any other (section 1.3);
   the front end also names its version in the stream, in HELLO's version
   string, which the recording keeps. The machine's configuration does not
   describe the front end (decision D30).
5. **Snapshots.** The front end can pause at a delivery point, with the
   machine advanced to its time, and save and restore its state together
   with cm2's (section 2.4).
6. **Recording.** cm2 records the access stream with its whole replies:
   the values returned, the completion times and the credits. A recorded
   stream replays into cm2 through the same entry point, with the
   recorded stream's quantum and bus timer and without the front end, and
   replay is the comparison boundary for front-end runs (section 11.1): a
   replay whose reply differs from the recording in any field has
   diverged at that access.

### 10.3 Full-system route

- **Machine.** QEMU's model of the SPARCserver 600MP (Sun 4/600), a sun4m
  multiprocessor with both SBus and VMEbus [S4MPG pp. 1-2].
  The 600MP was a CM-2 front end: the CMOST 6.1.1 release notes disable one
  FEBI diagnostic "on Sun 4/600 systems" because of the VMEbus timeouts it
  causes there [RN611 p. 13]. QEMU's model has no VME interface. The
  patches add a VME bus and the 600MP's interface on it, following Sun's
  *Sun-4M System Architecture* specification (950-1373-01, rev. 50, 19 July
  1991): the processor's VME address spaces (§3.2.1, §9.5) and the VME
  control, interrupt-vector and fault registers (§5.6); and Sun's
  *SPARCsystem 600MP VMEbus Implementation Guide* (800-6738-11, August
  1992): the master port's write buffer and bus timer, the interrupt
  handler and the PROM's `vme` node. The slave port and I/O cache, through
  which VME masters reach memory, are not modeled (`design-frontend.md`
  §2.3). SunOS 4.1.4 does not boot on the model without that interface,
  whose fault registers it initializes early in boot, nor without MXCC
  stream registers that report ready; the patches add both (research
  survey §10). The launcher names the CPU, QEMU's `TI-SuperSparc-II`, the
  model's default and the one SunOS 4.1.4 was measured on, and runs it
  at 64 ns per instruction, a Sun-4/330-class rate (`design-frontend.md`
  §5.7; decision D31).
- **Firmware.** During autoconfiguration SunOS records the PROM node named
  `vme`, and configuring any VME device dereferences that record, so the
  firmware's device tree needs the node a real 4/600 PROM has, under
  `/iommu` with two register sets, VME control registers and
  interrupt-vector registers [NetBSD `sys/arch/sparc/dev/vme_machdep.c`,
  `vmeattach_iommu`]. QEMU's OpenBIOS lacks it, and its SCSI probe counts
  absent targets as disks, which leaves no `disk` alias (research survey
  §12). The front end has two firmware configurations
  (`design-frontend.md` §6.13). The primary is the OpenBIOS source of the
  pinned QEMU release with two patches, built in cm2-qemu, which create the node and fix the probe. The backup is the
  OpenBIOS that the release bundles, unmodified, with the node and the
  alias added by the firmware's NVRAM script (`nvramrc`). The launcher
  passes the script exactly when the firmware's known-file entry says the
  firmware lacks the node, so either runs with no other change.
- **Installing the driver.** SunOS's own compiler and kernel build kit
  build the driver into a sun4m kernel, as the driver's installation files
  direct: the driver source, a configuration entry, and replacement kernel
  files (`conf.c`, `kern_exit.o`) for SunOS 4.1.1 and 4.1.2, with sun4m
  files only for 4.1.2 [ARC612 `sys/`]. The configuration entry exists only
  for sun4. *Inference:* the FEBI's VME address and interrupt level on a
  600MP are those of the sun4 entry (A24 space at 0x800000 plus 0x10000 per
  unit, priority 3) [ARC611 `sys/cm.config.sun4`]. With that entry the
  kernel finds the units in supervisor VME space at 0xFF800000 plus
  0x10000 per unit, which the 600MP decodes as A24 space (Sun-4M
  specification §9.5). 4.1.4 uses the driver's 4.1.2 character major, 105,
  for audio, so the driver takes major 110 (research survey §10).
- **Which SunOS.** CMOST 6.1.1 names SunOS 4.1.1 and 4.1.2 [RN611 p. 3];
  SunOS 4.1.4 is the release reported to boot in QEMU. Sun's stock sun4m
  `kern_exit.o`, the file the driver replaces, is byte-identical in 4.1.2
  and 4.1.4, and of the headers it is compiled against, `user.h` has the
  same size in both and `proc.h` differs only by one flag under `SUNDBE`
  (research survey §9). With its `conf.c` additions merged by hand into
  4.1.4's `conf.c`, the driver's 4.1.2 kernel files build a 4.1.4 kernel
  in which the driver probes, attaches, opens and maps the FEBI (research
  survey §10). The 4.1.4 medium is the CD dump identified by hash there;
  another circulating image of that CD is damaged.
- **Forwarding.** The QEMU side knows nothing about the CM-2. A generic
  forwarding VME slave passes every bus cycle in its window, each
  acknowledgment of an interrupt level it requests (on sun4m, a read of the
  VME interrupt-vector register runs the acknowledge cycle, §5.6.2) and
  each bus reset to cm2, and asserts the interrupt levels cm2's replies
  carry; cm2 owns the FEBI model. It waits for each reply holding QEMU's
  global lock, so a message and its reply are indivisible: nothing else in
  QEMU runs until the reply is applied, and the virtual clock cannot move
  meanwhile. The console and the monitor wait for the reply in progress.
  The contract's bounds limit how far cm2 advances the machine for one
  message to one quantum plus one bus timeout of modeled time (section
  10.2), so that wait is bounded, and plan gate FR holds it within the
  monitor's budget, with a documented fallback if the gate fails
  (`design-frontend.md` §6.4, §12.3, §16.3; D21). When the exchange ends,
  the slave answers from the FEBI's disconnected image (section 9.1;
  D20). The FEBI originates no VME master cycle: there is no DMA on the
  host transfer path (manual §10.1; `design-febi.md` §1.2), so the
  protocol carries only the front end's cycles.
- **Licensing boundary.** The forwarding protocol, the vme-remote
  protocol, is specified in cm2-qemu's `docs/interop/vme-remote.rst`
  (the vme-remote specification), which names nothing of the CM-2, so
  that it can go upstream with the QEMU device that speaks it. The
  specification is GPL-2.0-or-later, the license QEMU gives a file that
  names no other, and it lives only in the cm2-qemu repository (section
  2.1), so that there is one text with nothing to keep equal and cm2's
  tree, BSD-2-Clause throughout, holds no GPL file; cm2's code
  implements the protocol and does not derive from the text. The QEMU
  patches implement it too; the files they add are GPL-2.0-or-later, as
  QEMU takes new code (QEMU `LICENSE`, point 2), QEMU as a whole stays
  GPL-2.0, and the patches live in their own repository. The patch that
  adds the forwarding slave adds the specification as QEMU documentation
  (`design-frontend.md` §§5.2, 15). cm2 is never linked into QEMU and no
  QEMU code enters cm2: QEMU and `cm2-emu` share only the protocol, and
  the `cm2-launcher`, which starts them both, drives QEMU's own QMP
  monitor as a client in a run that takes or restores a paired snapshot
  (`design-snapshot.md` §6.8).
- **Time.** QEMU's virtual clock is the front end's modeled time, and every
  access reaches cm2 stamped with it. QEMU runs with instruction counting
  at a fixed rate (`-icount shift=N,sleep=off,align=off`): each guest
  instruction advances the clock by 2^N ns, the front end's instruction
  time, which the launcher's entry for the front-end machine gives and
  each recording's header holds (section 11.2); an idle guest jumps to
  its next timer instead of waiting for the host. Instruction counting
  counts the instructions of all CPUs on one clock, so the machine has
  one CPU. The guest's time-of-day clock runs on the same virtual clock
  (`-rtc clock=vm`), from a start that is the same for every run on a
  fresh copy of an image and never goes backwards for a persistent disk
  (`design-frontend.md` §6.7). A virtual-clock timer in the forwarding
  slave fires one quantum after each reply, on the guest CPU's thread
  between two instructions, and its callback exchanges with cm2; that is
  the contract's yield. When a reply's completion time (section 10.2) is
  later than the clock, the VME interface holds the guest CPU until the
  clock reaches it, for a write only until the one-deep write buffer
  accepts it (section 10.2); the paused CPU is idle, so the clock jumps
  and the hold costs no host time (research survey §12). Posted FIFO
  writes (section 10.2) travel in the same stream as every other message,
  so cm2 applies posted and synchronous accesses in the order the guest
  made them.
- **Repeatability.** Even with those options, QEMU's host I/O (disk,
  console) can complete at different virtual times from run to run, so two
  runs of one workload may differ. Repeated runs of one workload make the
  same accesses in the same order but agree on no access's time stamp
  (research survey §10). Deterministic tests therefore replay recorded
  access streams into cm2 (section 10.2), and a QEMU run is an end-to-end
  check. QEMU's record and replay reproduces a recorded run for
  debugging, as long as cm2 answers as it did when the run was recorded
  (*unverified:* no run has combined it with the forwarding slave, which
  needs no special case there, because under replay QEMU's main loop
  never runs while the guest CPU executes or runs its timers, where the
  slave sends its messages; `design-frontend.md` §6.4).
- **Hygiene, not isolation.** QEMU does not isolate emulated guests: its
  security policy says that without a hardware virtualization accelerator
  it must not be relied on for guest isolation [QEMU documentation,
  "Security"]. The guests are historical software the user chooses to run,
  so cm2 does not confine the QEMU process. It keeps to basic hygiene: the
  guest's Ethernet has no host backend unless the user attaches the
  optional guest network (`cm2-launcher run -N`), QEMU's user-mode network,
  through which guest programs reach the host's loopback interface, for
  an X server there, and everything the host reaches if the guest adds a
  route, an exposure the project owner accepted; it forwards no port
  into the guest (`design-frontend.md` §6.14); the forwarding
  channel, and the QMP channel of a run that takes or restores a paired
  snapshot, are socket pairs QEMU inherits, so nothing else can connect to
  them; every socket QEMU listens on (monitor, console) and every file of a
  run live in one directory the launcher creates private to the user, so
  no other user can reach the guest's console; the launcher starts no
  debugger stub;
  and the base disk image is opened
  read-only, with each run writing to a copy-on-write overlay. cm2's own
  guarantees are unaffected, because protocol messages are untrusted input
  to cm2 (section 2.4).
- **CM daemons.** Exclusive-mode attach and cold boot need no CM daemon:
  `cmattach` attaches and starts the cold boot in single-user SunOS with
  none running (research survey §11), so the guest image starts none.

`design-frontend.md` specifies the VME bus and interface models, the
forwarding slave, the forwarding protocol, whose normative text is
cm2-qemu's `docs/interop/vme-remote.rst`, `cm2-emu`'s felink server
and its control channel, the firmware and the `cm2-launcher`, including
how messages are framed so that a stray byte cannot desynchronize the two
sides, and what happens when any of the processes dies or stops answering
in the middle of an access. It also specifies how a
guest disk image is built from the user's media (SunOS, the driver, the
Thinking Machines runtime, which is the 6.1.1 patch tree installed over the
6.1 programs it does not replace, and the CM configuration files generated
from the cm2 configuration), how programs and results move into and out of
the guest without a network, the optional guest network that lets guest
programs draw on an X server on the host, and how tests drive guest
programs.

### 10.4 User-mode route

In the user-mode route, the fallback, cm2 emulates a SunOS *process*
environment (a SPARC CPU in user mode, the SunOS 4.1 system-call interface,
and `/dev/cm` at the level its driver presented to programs), not a
workstation. It needs no SunOS
media: the Thinking Machines system tools are statically linked a.out
executables (research survey §3.3), the driver's user interface (device
nodes, ioctls, mapping rules) is defined by its source, and requests the
driver relays to daemons are answered by those daemons, which are
themselves guest programs. Its costs are a SPARC CPU, the system calls the
tools use, and a reimplementation of the driver's user interface.

- **CPU**: a SPARC integer unit and FPU in user mode, at the instruction-set
  level the configuration names. On a SPARC V7 CPU the opcodes V8 added,
  such as integer multiply and divide, trap as illegal instructions.
  *Inference:* the sun4 machines the driver was built for have V7 CPUs;
  `design-frontend.md` records the evidence. Register windows are spilled
  and filled through the guest stack as SunOS does. The FPU uses SoftFloat
  through its wrapper.
- **Memory**: each guest process has its own address space of mapped
  regions allocated by the emulator. Every guest load and store is
  translated through it; an unmapped access becomes SIGSEGV or SIGBUS in the
  guest. The FEBI window is a region whose accesses call the FEBI model.
  File mappings are copies in emulator memory, never host `mmap` of guest
  files.
- **Loader**: SunOS a.out executables (ZMAGIC, NMAGIC, OMAGIC). Statically
  linked executables need nothing more. Dynamically linked ones need a
  SunOS `ld.so` replacement and the user's SunOS shared libraries, decided
  in `design-frontend.md`.
- **Kernel services**: processes (`fork`, `vfork`, `execve`, `wait`),
  descriptors, pipes, signals, `select`, and Unix-domain sockets in a
  namespace internal to the emulator. Internet sockets fail with a defined
  error number. All guest processes run inside the emulator under a
  deterministic scheduler. `cmattach` forks and executes the user's program
  and talks to the timesharing daemon over sockets [ARC611 `bin.sun4/cmattach`,
  symbol and string tables]; the daemon, when needed, is itself an original
  executable run as another guest process.
- **`/dev/cm`**: the device nodes the driver creates (`cm`, `cm00`, `cmi`n,
  `cmx`n) [ARC611 `sys/MAKEDEV.cm`], the driver's ioctls by number, and
  `mmap` of the FEBI window with the driver's rules: a MAP_SHARED mapping
  needs exclusive access; a MAP_PRIVATE one needs a connected interface
  running microcode 6100 or later, and may be writable anywhere with
  exclusive access, but without it only if it starts at the FIFO
  register, offset 0x4000, or above, which leaves the FIFO page, a
  reserved range and the EEPROM [ARC611 `sys/cm.c`, `sys/cmioctl.h`]
  (manual §16.2).

### 10.5 User-mode sandbox and filesystem

Guest programs are untrusted. The user-mode front end never runs host
processes on a guest's behalf and has no network access.

**A tree of nodes the emulator owns.** The guest's filesystem is a tree of
nodes kept by the emulator. Each node has a parent link and is backed by a
read-only lower-tree object, an overlay object, or, for a directory present
in both, the two merged. Open files and current directories refer to
nodes, and links and renames are recorded only in the emulator's metadata,
so they behave as SunOS defines them: after a directory is moved, `..`
inside it leads to its new parent, and a file copied up on its first write
stays the same node, so every process holding it open sees the write. The
guest's device nodes, such as `/dev/null`, `/dev/tty` and `/dev/cm`, are
emulator objects (section 10.4), never host devices.

**One path-resolution funnel.** Every guest path is resolved by one
function, the same on every host, over these nodes:

- `.` stays and `..` follows the parent link, stopping at the root;
  neither is ever passed to a host call.
- Every other component is matched exactly against the node's directory
  listing (for a merged directory, the merged listing), so a
  case-insensitive host filesystem cannot alias two guest names.
- A lower-tree entry becomes a node only after its type is checked with
  `fstatat` and `AT_SYMLINK_NOFOLLOW`, relative to its parent's held
  descriptor. Host devices, FIFOs and sockets in the lower tree, and
  entries on another file system than the lower tree's root (so a mount
  point inside it cannot expose `/proc` or similar), are invisible to the
  guest and never opened. Regular files and directories are opened with
  `openat` and `O_NOFOLLOW | O_NONBLOCK | O_NOCTTY | O_CLOEXEC`, plus
  `O_DIRECTORY` for directories, and `fstat` confirms that the opened
  object is the one checked (same device and inode).
- Symbolic links, including absolute ones in an extracted tape tree, are
  read and resolved by the emulator in the guest namespace, with a hop
  limit that fails with `ELOOP` as SunOS does, so no link can point outside
  the root.

No guest string reaches a host path API: the host sees only names the
emulator matched from a listing or assigned itself. On Linux the platform
layer may also open each lower-tree component with `openat2` and
`RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_XDEV`, as defense in
depth; the semantics come from the emulator's walk on every host.
Descriptors the emulator holds count against the machine's budget.

**Read-only originals.** The lower tree (the user's files) and the scratch
overlay owned by the emulator are disjoint host directories. Lower-tree
files are only ever opened read-only; a guest that writes one gets a copy
in the overlay, so a guest can modify or delete files only there. The lower
tree is shown as the user supplied it: a host hard link inside it to a file
elsewhere shows that file, as the user chose. Overlay objects are host
files named from numeric identifiers the emulator assigns, never from names
read back from its metadata, and are opened with the same type and identity
checks. The guest's names live in the overlay's metadata, so the host's
rules for names (case folding, Unicode normalization, forbidden bytes)
never reach the guest. Overlay metadata kept between runs is untrusted
input (section 2.4).

**Limitation.** The lower tree must not change while a machine runs. A host
process that swaps an entry for a device between the type check and the
open can make the emulator open that device, though never read it: the
identity check rejects it, and `O_NONBLOCK` and `O_NOCTTY` keep the open
itself from blocking or acquiring a terminal.

**Deterministic metadata.** File owners, inode numbers, times, directory
order, filesystem statistics, the host name and the environment are
synthesized from the configuration, not taken from the host, so host
details neither leak into the guest nor change its behavior.

Resource limits come from the machine's budget (section 2.4).

## 11. Time

*In brief.* cm2 keeps time on one modeled clock, never on the host's.
Every step costs a fixed modeled time. The cost model assigns each
machine step its length (section 11.3): a microcycle lasts the ticks its
microword selects, at least 4 ticks (a tick is a quarter of the CM clock
period, so 4 ticks last one period, about 143 ns at the default 7 MHz),
and a refresh adds 8 ticks. A guest SPARC instruction costs a fixed
64 ns, the front-end machine's rate (section 11.2). How long the host
takes to compute a step changes only how long the run takes in wall-clock
time. A slot that touches a great deal of processor memory takes the host
longer to compute than one that touches none, but each lasts exactly its
modeled ticks. A slow host and a fast one, one thread or sixteen, give the
same results, tick counts included, and the engine pairs of section 12.1
hold this: engines and schedules that claim to model the same thing agree
bit for bit, modeled time included.

The parts of the machine stay in step by construction. All running
sequencers advance one slot at a time together: each computes its next
state from the committed state, then all commit at once
(`design-sequencer.md` §6.1), so no sequencer gets ahead of another however
long its slot takes the host to compute. Array work split across host
threads gives results independent of the thread count (section 5.5).

The front end and the machine share the clock. The full-system front end
counts the guest's instructions, so its virtual clock moves only when the
guest executes instructions or waits out a modeled delay, and never while
QEMU waits for cm2 to answer (`design-frontend.md` §1, "Compute, then
hold"). Each VME access carries the time it starts. cm2 advances the
machine to that time, works out from the machine's state when the access
completes, and replies with that time; QEMU holds the guest until its
clock reaches it. *Example:* the guest reads the empty output FIFO at time
T, and the microcode pushes a word 100 four-tick slots later. The read
completes at about T + 100 × 143 ns, near T + 14.3 µs, plus 8 ticks for
each memory refresh served in that span (one falls due every 224 ticks),
and that is the time the guest sees, whatever the host spent computing
those slots. Had no word arrived within the FEBI's waiting limit, 38.4 µs
under the driver's set-up word, the read would have ended at the limit
with the reply the FEBI's controls select (`design-febi.md` §6.1, §6.3).
An interrupt the machine raises reaches the guest within one quantum plus
one bus timeout (section 11.2).

What the model cannot promise is a real machine's timing where the cost
model is approximate: the refresh interval and some bus latencies are
labelled choices (`design-timing.md` §16.2), and every SPARC instruction
costs the same, where a real SPARC's did not. These differences are the
same on every run, and front-end software tolerates them: a Sun's timing
varied too, and the software synchronizes through FIFO flags, bus
acknowledges and interrupts rather than through elapsed time. Only the
links to the world outside the model vary from run to run: host disk and
network I/O in the full-system route (section 11.1), a person's
keystrokes, and the optional pacing of the front-panel view to real time.

### 11.1 Determinism

No part of cm2 reads wall-clock time, and no result depends on host time.
The monotonic host clock is read, and host time slept on or waited on
with a timeout, only where one allowlist names the use: the front-panel
view and pacing to real time, observers outside the machine that change
only when a reply is sent, and the shard workers' spin bound, which
changes only speed (`design-panel.md` §6.6, invariant P3;
`design-array.md` §6.13). The allowlist is inverted: the build lists
every C library symbol each part of libcm2 imports, and an import the
list does not name fails, so a new clock, sleep or timed wait is a
reviewed edit, never an omission. Host threads are used only for
sharded array work (section 5.5), whose results are independent of thread
count. A cm2-launcher run is therefore a deterministic function of its
configuration, its inputs, its cost model and the front end's access
stream (section 10.2).

The user-mode front end is deterministic itself (its scheduler and the
metadata it shows are synthesized, sections 10.4 and 10.5), so its runs are
deterministic end to end. The full-system front end is not: QEMU's host I/O
completes at varying virtual times (section 10.3). Tests that must be
bit-exact therefore replay recorded access streams into cm2, which works
the same whichever route recorded them.

### 11.2 One timeline

The front end and the machine advance on one modeled timeline, ordered by
one event queue. Events are ordered by time. The access cut below orders
microcycles and accesses, and events at the same time that it leaves
unordered run in the order in which they were queued.

- Each microcycle costs the time the cost model assigns it (section 11.3).
  Each guest SPARC instruction costs the front end's instruction time, a
  property of the front-end machine, not of the cost model: the
  full-system front end's instruction-counted clock advances by the rate
  its launcher machine entry sets, and the user-mode front end charges
  the one its own description gives. The machine computes nothing from
  the rate, whose effect it sees only in the stamps, and records the rate
  the front end reports in each recording's header (section 10.3;
  decision D31).
- Advancing the machine to time T executes every microcycle that begins
  before T and none that begins at or after it; an access stamped T
  applies between the two, and a microcycle's effects are visible from
  the first whole nanosecond after its start (`design-timing.md` §6.6).
  An event a microcycle raises (an interrupt, a `select` wake-up)
  carries the time the microcycle begins. A FEBI event, such as an
  EEPROM write's completion, keeps its exact time in nanoseconds and runs
  before an access at T exactly when it is due by T, never merely because
  it falls in the same tick as T.
- A guest FEBI access at T first advances the machine to T. Idle skipping
  (section 8.3) makes this cheap when the sequencer is waiting for the
  front end. The access completes at T, or later if it stalls or times out
  (section 9.1). A stalled access completes at the first time at which a
  fresh access would succeed, unless the FEBI's own waiting limit or the
  master's deadline expires first; an expiry wins over readiness at the
  same tick, and the master's deadline over the FEBI's limit
  (`design-febi.md` §6.1). The front end makes no later access and
  reaches no delivery point before its completion time (section 10.2),
  so the front end never falls behind the machine. The guest itself
  resumes at the completion, or earlier only where the modeled front-end
  hardware lets it run on (section 10.2).
- A running guest yields one quantum of modeled time after the last
  delivery point unless an access comes first (section 10.2), so it meets
  a delivery point at least once per quantum, a parameter of the cost
  model; the machine advances to each yield's time.
- Machine events are delivered to the front end at the first delivery
  point (section 10.2) at or after their time, so their delay is bounded by
  one quantum plus one bus timeout (an access that starts just before a
  yield is due completes at most one bus timeout later) and is
  deterministic given the access stream; every event raised
  while advancing to a delivery point's time is delivered there. A guest
  that waits for the machine (in the user-mode route, a blocking call on
  `/dev/cm`) first advances the machine to the time it starts waiting, and
  resumes at the time of the event that wakes it, never earlier. If the
  front end waits only for the machine, no event is pending and every
  clocked component reports an infinite quiescence horizon (section 3),
  the run ends in a modeled stop.
- Bus timeouts, FIFO stalls, timers and the performance monitor all read
  this timeline.

### 11.3 The cost model

Each microcycle's length comes from the cycle-length field of the
microword whose bundle it executes (4 to 14 high-speed ticks), and is at
least 8 ticks when that word's MADDR load signals NEW PAGE, which the
sequencer computes from the row lines and the page mode
(`design-sequencer.md` §6.7), with refresh cycles inserted where the
refresh control permits (manual §9). *Inference:* a memory write lasts
what its cycle-length field selects. The clock state machine takes no
opcode or write-enable input (SEQSCH sheet 20; research survey §27),
which supports the reading that a write's length does not depend on its
opcode. It does not settle it, nor how many ticks each code lasts: three
of the machine's inputs have no net drawn, its program is not drawn, and
the 1991 boards may differ from the 1987 drawing (manual §22, question
22);
`design-timing.md` §6.3 labels the choice. *Inference:* SPRINT's per-node
indirect accesses do not touch MADDR, so they never signal NEW PAGE, and
no cost depends on array data (section 4.2); `design-timing.md` §6.3
records the evidence. The tick period is configured; the sources
disagree on it (manual §9.1), and the default is labelled with the
evidence it rests on. The router adds no cost of its own: a ROUTE costs
what its microword's clock code costs, and router timing claims are
withheld until a source supports them (`design-router.md`).

The cost model also sets the quantum at which a running guest yields
(section 11.2), a labelled parameter of 1 ms (`design-timing.md` §6.8).
It does not set the front end's instruction time, which belongs to the
front-end machine (decision D31): a power of two nanoseconds, because
that is all the full-system route's instruction-counted clock can
express (section 10.3), and 64 ns for the SS-600MP's entry, the 16 MIPS
rating of a Sun-4/330, a front end of TMC's Paris 6.1 timings, rounded
to a power of two (`design-frontend.md` §5.7).

The cost model has a version. Every result that depends on modeled time
(traces, snapshots, recorded test expectations) records it, and a result
recorded under another version fails to compare rather than drifting
silently, so refining the model invalidates expectations visibly. A
machine runs the newest version unless it replays a recording or
restores a snapshot, whose version it then runs. An ordinary version,
one numbered below 1000, is frozen once a kept recording names it, one
that a release writes or one that a dated research record cites; from
then on a change that could change its results is a new version, and no
build drops the frozen one. Before that, a calibration change re-pins
the version in place, with its digests, and the test suite's recordings
are made again. Version 1 is frozen. Version numbers from 1000 up
belong to research builds that change a profile; cm2's tree never
contains one, and only the research build that a dated record names
reproduces it (`design-timing.md` §6.11).

## 12. Verification

### 12.1 Engine pairs

| Pair | Compared at | Inputs |
|---|---|---|
| scalar array vs packed array | every bundle | random bundle sequences |
| fused vs unfused kernels | end of each fused run | random and recorded bundle sequences |
| sharded vs single-thread array | every barrier | random bundle sequences, all shard counts |
| run-ahead vs lockstep sequencer | every slot's inputs and effects, every sense sample and every FEBI access, including modeled time; the inference record, the array trace and any stop | microcode workloads |
| idle skipping vs stepping | every FEBI access, including modeled time | microcode workloads |
| active skipping vs stepping, with the quiet repeat on and off | every FEBI access, including modeled time, the lights and their lit-cycle totals | microcode workloads, the blinking display's scans, random active loops |
| cm2 native loader vs original `coldboot-paris` | final control-store contents | each known microcode image |
| posted vs synchronous FIFO writes | every delivery point, including modeled time | recorded access streams |
| host floating point vs SoftFloat FPU model | every FPU operation, result and flags | random operands and recorded operation streams |
| lazy vs eager SPRINT and FPU settling | every bundle, the part's canonical state | random bundle sequences (`design-sprint-fpu.md` §6.8) |
| snapshot restore vs uninterrupted run | final state and trace | native-API workloads and recorded access streams |
| with vs without observers (front-panel frames, statistics samples and microcode glimpses, pacing on an erratic test clock) | every reply and END; final state and inference-record digests | recorded access streams |

The pairs that compare a fast path with its reference also compare the
statistics counted by cm2 that the path reaches (decision D37): the
array's pairs each section's activity histogram, the SPRINT settling and
floating-point pairs each section's floating-point operations, and the
skipping pairs every counted statistic and each sequencer's latest
macroinstructions; the run-ahead pair compares every slot's effects,
the start of a macroinstruction among them.

**Fast-path registry.** Every fast path (packed lanes and NEON lanes,
fused kernels, sharding, run-ahead, idle and active skipping, the quiet
repeat, the predecoded control store, posted FIFO writes, host floating
point) registers itself with an off switch in one registry, and the
test harness iterates the registry, so no fast path can escape the
toggled runs. Whether fast paths run is a set the owner of the work
passes in, never a process-wide switch.
Sets are built only from what the host can run (its availability is
asked once per process) and can only lose members, so a set never
selects a fast path the host lacks; testing one also masks it with the
cached availability, so not even a set built by hand can run an
instruction the CPU lacks.

### 12.2 Sources pinned by tests

Each documented behavior has a test that cites its source: nanoinstruction
semantics (BETA, CMIS and the 1991 microcode), microword fields (the
microword documentation strings), FEBI register bits (`cmreg.h`), Weitek
deviations (WTL3132 data sheet), published operation costs (manual §9.3).

### 12.3 Original software as conformance tests

`coldboot-paris` and `cmattach` are the first conformance targets;
`cmverify`, the system's own hardware verifier (manual §18), is the broad
one. These tests need user-supplied files and are skipped without them.

### 12.4 Fuzzing and sanitizers

- Every parser in cm2 has a fuzz target; the front end's Ruby readers of
  guest output have property tests instead (section 2.4).
- Guest actions are fuzzed too: random FEBI register traffic, random
  forwarding-protocol messages, posted writes included, random microcode,
  random SPARC instruction streams and system calls, random snapshots.
  The property is the index rule (section 2.4): no host undefined
  behavior, crash or out-of-bounds access, only modeled conditions.
- The suite runs under AddressSanitizer, UndefinedBehaviorSanitizer and
  ThreadSanitizer, as `CLAUDE.md` requires.

## 13. Performance

Performance is a product goal, measured by `cm2-bench` on the primary host
and reported with host, compiler, flags, workload and baseline. Dated
measurements made for the design documents are kept in the research
record [host-measurements.md](host-measurements.md), which the documents
cite.

A 64K-processor bundle touches one 8 KB memory row plus the latch and
flag planes. The packed engine's traffic divides among shards, but every
bundle also carries per-bundle work, decode at issue and the step's
bookkeeping: about 212 ns on one thread and one section (measured), and
up to about 600 ns of work projected to stay serial on four sections
(estimate), both above the real machine's 190 ns a bundle, so real time
at 65,536 processors needs that work cut, not more bandwidth
(`design-array.md` §§6.18, 12.1; host measurements §21).
Microword interpretation, by comparison, is a few dozen host instructions
per microcycle. Real-time full-machine speed is a target to measure, not
a promise.

## 14. Subsystem design documents

Each is written, and referenced from here, before its subsystem is
implemented:

| Document | Covers |
|---|---|
| [`design-array.md`](design-array.md) | bundle consumers on the array side, nanoinstruction semantics and bit layouts, sense outputs and latencies, engines, sharding proofs |
| [`design-microword.md`](design-microword.md) | the microword field table and its meaning, the generator of the decoder and the bundle's types, the decoded word and its faults, bundle formation, the `.cs` and `.mis` parsers, layout selection and digest, the microcode listing of `cm2-dis` |
| [`design-sequencer.md`](design-sequencer.md) | the microcontroller model and its slot, control-store identity, the FIFOs and the host interface, the scheduler, run-ahead, idle and active skipping, the native API, `cm2-emu boot` |
| [`design-febi.md`](design-febi.md) | FEBI registers, HBUS, the Nexus for one sequencer, configuration format, the disconnected image, cycles the bus timer aborts |
| [`design-partitions.md`](design-partitions.md) | machines of several sequencers: the route R0 derives, host operations on whole groups, the member that answers a read and the quarter tag, the gang's FIFO invariant and `gang-skew`, the combined error and global, the clocked mask, section placement, register 2 per sequencer and several FEBI units |
| [`design-frontend.md`](design-frontend.md) | the front-end contract's entry point and recorded access streams; then the full-system route chosen at plan gate FE: the VME bus and interface models, the forwarding slave and protocol, `cm2-emu`'s felink server and its control channel, the `cm2-launcher`, the firmware, the guest image builder and the guest's configuration files, file exchange, the optional guest network for X, the guest clock, console-driven tests and interactive sessions; and, only if the fallback is ever built, the user-mode route's open decisions (sections 10.4, 10.5) |
| [`design-panel.md`](design-panel.md) | the front-panel lights as observation-only array state, with each light's exact lit-cycle total; observers at delivery points and the inspection handle; pacing to host time; the viewer process, its one-way channel, HTTP server and three.js page, which draws the cabinet with its glowing lights in a machine room with the DataVault |
| [`design-panel-page.md`](design-panel-page.md) | the front panel's page around the view: its layers and drawer, the effective clock as a large number, the run statistics, their catalogue and the counters behind them, MFLOPS among them, the microcode glimpses and the macroinstruction feed named from the user's symbol file, and where the evidence goes |
| [`design-sprint-fpu.md`](design-sprint-fpu.md) | SPRINT and its node's FPU as one array part: SPRINT's operations, devices, transposers, registers, check bits, error and global outputs and indirect addressing; control per section and data per node, settled by the section clock; sharding and narrowed error marks; the transfer fast paths; the part's interface to the FPU models; the cold-boot subset (section 6) |
| [`design-fpu.md`](design-fpu.md) | the WTL3132 and WTL3164 models the SPRINT part runs: pipelines, register files, modes, status and arithmetic, with their labelled readings; the fixed stages of work in flight, settled by the section clock; FPU execution sharded per node within the array's shards; the reference arithmetic over SoftFloat; the host floating-point fast path and its differential tests against SoftFloat (section 6) |
| [`design-router.md`](design-router.md) | the cube wires and their resolution across sections and groups, the chips' cube transfers, NEWS and cube swaps; the router: registers, injector, heart, address checker, combiner, ejector, message parity, the deferred LOADA and STORE effects and its state schema; with every inference labelled |
| [`design-framebuffer.md`](design-framebuffer.md) | the I/O system as an array part on every machine: IO-CNTL, the I/O select as a bundle member, register reads on the instruction bus with 0xFFFF for an empty slot, the always-ready line; the framebuffer: its registers, scratch memory, transfer engine, superword transfers over the chips' I/O lines with the read pipe, the serial port and the vertical-sync bit from the section clock; the colour tables and scan-out pointer as observation-only state; the picture on the front panel's page and in `-G` files; with every inference labelled |
| `design-matrix-board.md` | the matrix board beyond the bounded model of `design-array.md` §7.2: the configuration EEPROM, forced board parity errors, the direct CM read/write path |
| [`design-timing.md`](design-timing.md) | cost model and its versions: ticks, the slot function, page faults, refresh, the period advance, the access cut and the event cutoff, the front end's quantum |
| [`design-state-schema.md`](design-state-schema.md) | the state schema: one table per subsystem declaring each owner of the sequencer's, the FEBI's and the Nexus's, the cost model's and the router's state and its fields, with roles, kinds, bounds and reset rules; the generator (a C reader, Datalog rules evaluated by awklog, a C emitter) of the owners' structs and straight-line save, restore, check, compare and reset code; a restore's element and relation passes and the sequencer's one restore entry point; the shape steps of group host operations |
| [`design-snapshot.md`](design-snapshot.md) | snapshot and trace formats, restore through the checked accessors, the paired snapshot file and the pairing of the machine's snapshot with QEMU's between `cm2-emu` and the `cm2-launcher` (a pair is discarded when QEMU sent a frame, or resumed its guest, after the PAUSE reply and before the launcher read QEMU's half, `design-frontend.md` §6.4), and the per-user key that authenticates pairs and tags image manifests: where it lives, how it is created and the label of each use |

## 15. Decisions

Decisions that bind more than one subsystem, with their reasons.

| # | Decision | Reason |
|---|---|---|
| D1 | C17 built with Make; no C++. | Project rule; the design needs no C++ facility. |
| D2 | One nanoinstruction interface carries every change to array-side state; the bundle's section records are generated from the field table, and the mask of the sections it clocks, which no field declares, is set by its producer (`design-partitions.md` §5.5). | One definition of the hardware, which no field can bypass (section 4.1). |
| D3 | Sense outputs, including array-raised errors, are pure functions of the bundle prefix; array-side state is observed only through one accessor that drains the bundle queue; the array reads nothing but bundles; whether an error stops the sequencer is decided in the cycle it takes effect. | Batching and threading cannot change results, and no list of synchronization points has to be kept (section 4.2). |
| D4 | The original microcode is the only sequencer; there are no native routines. | Native routines would have to reproduce every front-end-observable effect and would reimplement Thinking Machines code; the array side dominates the cost (sections 8.3, 13). |
| D5 | Original front-end software runs on SunOS 4.1 with the real Thinking Machines driver, in a patched QEMU (SPARCserver 600MP with a modeled VME bus and interface, and a generic VME slave forwarding to cm2), as plan gate FE chose; a user-mode SPARC and SunOS layer with `/dev/cm` emulated at the driver's user interface stays the fallback. | The real kernel and driver run, so neither is reimplemented, and the 600MP was a CM-2 front end; QEMU stays a separate process and its GPL patches stay outside cm2; the fallback needs no SunOS media (section 10). |
| D6 | Address-major bit-plane memory; the bundle carries the twenty MADDR lines the boards receive, and one accessor decodes the lines the installed size uses. | One row per nanoinstruction; SPRINT slices are aligned words; every memory size answers cold boot's probe as the hardware does (section 5). |
| D7 | Control gaps raise a modeled stop unless a design document argues an inference for one; data gaps return labelled inferences; a strict switch turns every inference into a stop, and runs record the inferences they exercised, each an entry of one core registry as fast paths are (`design-array.md` §7.4). An inference is exercised when a result depends on it, and it is recorded when the work that rests on it executes, never ahead of it, so work that a stop discards, such as bundles a sequencer issued ahead of the array, records nothing. The producer marks; the executor records: a value formed in one subsystem and read in another carries a provenance bit that tells its reader the value may rest on the inference, and the reader records it where a result uses the value; where the producer's own condition already implies such a use, the producer marks the inference itself, and the executor records it with the work (`design-microword.md` §6.5). A recorder that cannot see the dependence exactly records on the use its declarations state, so a record may name an inference that no result needed but never misses one; the design that owns a recorder, or a mark it records, lists each case in which it records more than a result needed. SunOS calls follow SunOS error semantics. Observation-only state (section 1.2) is outside this rule: it is canonical, so snapshots carry it, test programs may expect it, traces, state digests and the engine pairs compare it, but the readings it rests on are labelled in the document that owns it, are not registry entries, are never recorded and never stop strict mode. Work outside the array's steps, such as the FEBI's readings and the sequencer provenance a host access uses, records through the array's one recorder, `cm2_array_record_inference()`, which drains the bundle queue first and never stops, so the record and an attached trace see every entry in execution order; the array owns the record and lets it be read only through `cm2_array_inferences()`, which refuses while a bundle is queued; the recorder's caller checks the strict switch before the action that rests on the entry (`design-array.md` §§7.1, 7.4, invariant I16). After a run's original stop and before its record is closed, the recorder may still add end-of-run metadata, such as the selection of the disconnected image, which never replaces that stop (`design-febi.md` §16.1). The cost model's labelled readings are not registry entries either: its version identifies them (section 11.3). | Gaps stay visible without making programs unrunnable (section 1.2). Recording at the reader keeps inferences that no result used out of a run's record and out of strict mode's stops, and needs no list of consumers at the producer; recording at execution keeps the record and the stops independent of run-ahead; erring toward a spare entry keeps the record a complete list of what a run's results may rest on, and listing the spare cases keeps that error visible. Observation-only state reaches no result, so its readings would only fill records and strict stops; labels in the owning document keep them visible, and bit-exactness still covers the state. One recorder keeps a trace's entries those of the record, and its drain keeps them in execution order with no argument about the order of writes; a recorder that leaves the queued bundles queued saves drains, about 0.12 per 100 slots in the booted copy loop on a gang of two (host measurements §16.1), but no host-time gain from them has been measured that would justify its added mechanism (`design-array.md` §15). The array owning the record, with one reader that refuses while a bundle is queued, makes every read come after the queued bundles have recorded, with no list of readers to keep. The cost model's readings underlie every run from its first cycle, so recording them would name all of them at cycle 0 and make strict mode stop every run (`design-timing.md` §6.11). |
| D8 | No wall-clock input to cm2, and no host-time input to a result (D24); threads only where results are thread-count independent; front-end runs are compared by replaying their recorded access streams into cm2, with the configuration, cost model and initial FEBI EEPROM they name, and QEMU runs are end-to-end checks. | cm2's results are deterministic given the configuration, the input hashes, the cost model and the access stream, whichever route produced the stream, although QEMU's are not (sections 1.3, 10.2, 11.1). |
| D9 | Modeled time is machine state, produced by one always-on, versioned cost model; fast paths charge identical time. | Guests read time, so time affects results (sections 1.2, 11). |
| D10 | Configurations name the machine; inputs, including guest-loaded control stores and the FEBI EEPROM's initial contents, are identified by content; an unknown or mismatched input loads with a warning naming its hash, as on a real CM-2, and the strict switch refuses it; snapshot, recording and expectation mismatches fail. | CM-2, CM-2a and CM-200 and their revisions differ (section 1.3); a real CM-2 runs whatever it is given, and the warning keeps results traceable to the checked builds. |
| D11 | Historical material (section 2.3) lives only in the private `historical/` repository, outside cm2's own tree and not a submodule of it; code is written from facts documented in our own words. | Licensing and traceability (section 2.3). |
| D12 | Every guest-derived index is reduced where it is formed (full-range structure, documented mask, or one checked accessor). | Memory safety holds by construction, not by a list of checks (section 2.4). |
| D13 | Snapshots are taken at a delivery point with the machine advanced to the front end's time and no bundle queued, never of a stopped machine, include the front end's state (the user-mode route's overlay and node tree by content, or, for the full-system route, a QEMU snapshot that the `cm2-launcher` binds to the machine's by hash in a paired file authenticated with a per-user key, the key that also tags guest image manifests under a label of its own), and are restored through the checked accessors on a freshly built machine. By the project owner's decisions: one key per user, shared by the hosts that share the home directory; a paired snapshot records the exchange disk's size, not its contents; a run takes at most one snapshot, on SIGUSR1, the only trigger; no build reads another layout's snapshots; and a restore creates the session it restores into. | Restored state passes the same checks as guest actions, and QEMU loads only snapshots the same user took, and only images the same user sealed (section 2.4); each decided point removes a mechanism no requirement needs (`design-snapshot.md` §16). |
| D14 | In the user-mode front end, the guest filesystem is a tree of emulator-owned nodes; guest paths resolve through one funnel over it, backed by a read-only lower tree and a scratch overlay under emulator-assigned names. | The sandbox and its semantics hold by construction on every host (section 10.5). |
| D15 | Every clocked component computes its next state from the current state and commits in a separate phase, and reports its quiescence horizon. | Call order cannot change simulated concurrency, and idle skipping covers every component (sections 3, 8.3). |
| D16 | The front end and the machine share one event queue ordered by modeled time; machine events are delivered at the first delivery point at or after their time, and a running guest meets one at least once per quantum (section 10.2). | Machine events reach the front end with a bounded, deterministic delay (section 11.2). |
| D17 | Each microcycle's cost depends only on the bundle sequence and sequencer state; an array-data-dependent cost is reported as a sense output. | Run-ahead cannot change modeled time (section 4.2). |
| D18 | Both front-end routes implement one contract (section 10.2): time-stamped accesses whose replies carry bounded completion times, yields, delivery points, posting within cm2's credit, identity, snapshots and recording; the rest of cm2 depends on nothing else about a route. | The rest of cm2 is the same for either route by construction, and posting cannot change results (section 10.2). |
| D19 | Every FEBI access, from either route, from replay or from the native API, enters through one funnel in `src/frontend/`, which holds every rule of the contract and writes the recording; the FEBI model's register accessors are visible only to that funnel, and a build rule enforces it. | One definition of a front-end access, as the nanoinstruction interface is one definition of the array (section 4.1); replay, tracing and both routes cannot diverge (`design-frontend.md` §3.1, invariant I4). |
| D20 | When a full-system session ends, by a modeled stop or a failure on either side, the FEBI stays on the bus with its CM side disconnected: the FEBI model computes that state's register values when the session starts, and the forwarding slave answers from them for the rest of the QEMU process. | SunOS's driver has a path for a powered-off or disconnected CM, while a bus timeout on its plain loads is a kernel data fault; one image makes a stop and a detach look the same (section 9.1; `design-frontend.md` §6.4). |
| D21 | The full-system route's forwarding slave keeps QEMU's global lock from sending each message until it has applied the reply, in every context, so QEMU's console and monitor wait for the message in progress, whose modeled span the contract bounds (section 10.3). Plan gate FR (`design-frontend.md` §12.3) is the criterion; if it fails, the slave releases the lock only while the guest CPU itself waits (`design-frontend.md` §16.3). | A message is indivisible for QEMU, so the stream's order, the consistency of QEMU snapshots and the guest's independence from cm2's reply time hold by construction rather than by a list of contexts; the price is a budget on the machine model's speed during a message, which is why it binds the machine model as well as the front end (`design-frontend.md` §6.4, §12.3, §17.2). |
| D22 | The array side (processor chips and memory, SPRINT, the FPUs, the router, the cube wires and the I/O system) is one clocked component. Each bundle is one step: decode once for each group of sections whose fields other than chip select agree, and reduce each section's chip select on its own; take the shared buses in a fixed order, memory lanes first, letting every part drive each from the state before the cycle and the buses resolved before it, and resolving each in one function that sees every driver; let every part compute its next state from the resolved buses; commit. A memory lane written with no driver, or driven twice, is a modeled stop. | The memory lanes and the cube wires are shared within a cycle; separate components would need a latency the hardware does not have or a list of cross-part cases, while one step with phases keeps two-phase clocking at the component's boundary and makes conflicts visible by construction (`design-array.md` §6.1, §15). |
| D23 | Generated C is committed in the tree, at the paths the build compiles it from; `make check` regenerates it into the build directory and fails on any difference, and an ordinary build never runs a generator. | Reviewers read the code that runs, the build does not depend on a generator, and a stale file cannot pass the suite (`design-microword.md` §7.1). |
| D24 | Code that watches a run is an observer outside the machine: the route's loop calls it at delivery points, before it sends a reply (to pace) and after (to read), never inside the funnel or an advance, and it reaches the machine only through an inspection handle that drains and reads. Host time is read only where one allowlist, checked by the build, names the reading, and every allowed reading changes only speed or when a reply is sent. | The machine is the same watched or not by construction, not by a test per mode; host time cannot reach a result; the front-panel view and pacing need no hook inside the machine (`design-panel.md` §4, §6.6). |
| D25 | Partitions are derived from committed R0, never configured: R0's write ports group the sequencers; every host operation acts on one whole group through one prepared operation, and a POP without the direct bit answers from the one member that the quarter tag the output FIFO keeps beside each word picks (`design-partitions.md` §6.3); the members of a group stay in step, with equal FIFO lines and a pending output word on all or none, or the machine stops with `gang-skew`; each section changes only in bundles its own sequencer clocks. | A group of one executes as the single-sequencer machine by construction, its slots falling later in modeled time where other partitions' words are longer, the cost of one shared clock (`design-partitions.md` §6.8); no Nexus composite of unequal FIFO lines is needed, which no source gives, and a gang's reply needs no combining function either, since under the reading the tag the board stores with each output word picks one member (`design-partitions.md` §6.3); the sequencer, the FEBI, the array and the cost model each read one derived fact instead of a list of partition cases (`design-partitions.md` §3.1). |
| D26 | A run ends in at most one modeled stop, which the machine keeps in one stop record whatever raised it. Its code is the raising subsystem's source number in bits 31:24 and that subsystem's own reason in bits 23:0: 0x01 the sequencer, 0x02 the array, 0x03 the FEBI and the Nexus, 0xfe the front-end funnel. Each source keeps its reasons in one list with explicit values, which are never renumbered or reused, and a failure ends the run through the same record with the reason 0xffffff, which no list assigns; a recording's END, the stop the machine hands the funnel and `cm2_machine_stop()` carry that one code. | Two sources' codes cannot collide, and each subsystem adds a stop to its own list without a central table; a recording made by one build names the same stop in a later one, so recordings stay comparable (`design-sequencer.md` §7.3, §9; `design-frontend.md` §5.3). |
| D27 | The sequencer's, the FEBI's and the Nexus's, the cost model's, the router's, the SPRINT part's (each node's SPRINT and FPU and each section's control, `design-sprint-fpu.md` §5.5) and the I/O system's state (its framebuffer and display state, `design-framebuffer.md` §§5.4, 5.5) is declared in the state schema, one table per subsystem, from which a generator checked by Datalog rules writes each owner's struct and straight-line code for every consumer; no consumer lists an owner's fields. A field's role decides, through one rule, whether snapshots save it, the engine pairs compare it and resets set it. A restore checks each element alone, then the relations. The machine's own state (the budget's totals, the inference record), the front-end funnel's and the snapshot container's identity record are declared the same way, in schema files `design-snapshot.md` gives; the event queue holds no state of its own, since the FEBI holds its one kind of event. Outside the schema: the array's own state (its chips, memory, section-wide latches and pipelines), declared in its item tables (`design-array.md` §7.1); members that are not state, such as the sequencer's error marks and stop record and the machine's warning log, which a private owner declares as members in no set; and wire formats, which keep their own versions. A group host operation decides its outcome and its effect on the group state from the group state alone, and its commit checks each member's effect against that prediction; the one exception is the guard step before it, which may read the whole member and whose stop on any member stops the operation before anything commits. | A field added to the schema reaches every consumer, and none can miss it; the order in which a restore reads elements decides at most which fault it reports; the in-step comparison covers what a group operation depends on by the shape step's signature, not by a list, and a guard stop commits nothing, so it cannot part a group (`design-state-schema.md` §§2.3, 3.1, 6.6). |
| D28 | A snapshot's format is identified by one layout digest, the SHA-256 of a text derived from every rule by which its bytes are read: each saved form's declaration (the state schema's generated layout functions, the array's item tables, each modeled part's form), the framing and the encodings; a build reads exactly the snapshots of its own digest. One root table orders every root's save and restore and folds every root's state digest, and a modeled part's state rides in the array's root through the part table. A snapshot is taken only at a rest point, never of a stopped machine, which is refused before anything is written. An ordinary cost-model version, one numbered below 1000, is re-pinned in place until a kept recording names it, one that a release writes or one that a dated research record cites; from then on it is frozen, a change that could change its results takes a new version, and every build keeps it. A research version, numbered from 1000 up, is never in cm2's tree: only the research build that its dated record names, the cm2 commit and the change applied to it, reproduces it. Every change to the recording format's layout takes the next format version, and a build reads only the one it writes, so a recording made by another build is refused by its version, never misread; which other format versions a build also reads is a promise only a release makes. Snapshots follow their layout digest throughout. | No saved form can change without changing which snapshots a build reads, so none is misread, no subsystem versions its own form and no version is bumped by hand; a root or part added once is saved, restored, laid out and digested; a restore builds a running machine, which a saved stop record would contradict; a cost-model version stays cheap to change while no kept file names it, and the version a research record cites keeps the meaning it had, in every cm2 build for an ordinary version and in the record's own build for a research one; a research record names the build that replays its recordings, so the recording format owes no compatibility before a release, only refusal by version (`design-snapshot.md` §§5.3, 5.5, 6.1, 8; `design-timing.md` §6.11; `design-frontend.md` §8.1). |
| D29 | The cube wires are the only path between processor chips: one resolution over every chip's cube-pin drive, in each bundle in which some chip latches, joins a wire only where both ends' sections are clocked and in one group, which the bundle names for each clocked section, and a section's chips send only when a section of their own group latches. The router drives no bus and reaches only its own section: the chips drive every pin, taking the router's values through one getter, and a router's state changes only in ROUTE and in RUG writes of its registers. What LOADA and STORE do to router latches is kept in one section-wide field, which the step driver derives from bundle fields alone; one function applies it, building the view from which every router action and every read works. | Each router is node-local in every cycle, so shards, sections and fusion cannot change a result; LOADA and STORE never call the router, so a fused run, which holds no router use, runs as it would without one; no list of callers keeps the deferred effects exact, since nothing reads the stored fields but the one function that applies them; and a group neither sees another group's chips nor sends because another group latches, so a group of one stays the single-sequencer machine D25 requires (`design-router.md` §§3.1, 6.1, 6.5). |
| D30 | The machine is an independent device with one front-end interface. `cm2-emu`, the emulator's C program, holds the machine and nothing else: its configuration, which describes the CM-2 and its FEBI boards and nothing about the front end; its power-up; its saved state; and the FEBI, which it serves to one client of the vme-remote protocol on a descriptor it inherits (`cm2-emu serve`), with a line-oriented control channel to the program that runs it. Through that channel the program ends the run, asks for the machine's snapshot at a delivery point and asks whether any felink byte has arrived since; it learns the run's progress, its end and the facts a result reports. The machine knows nothing about who drives the FEBI: not QEMU, SunOS, guest images, sessions, the guest clock, QMP, manifests, the per-user key or firmware. Running a front end is another program's work: for the full-system route the Ruby `cm2-launcher`, which starts QEMU, `cm2-emu` and the front-panel viewer, connects them and owns everything QEMU and the guest need (`design-frontend.md` §§3.4, 3.5); a native front end or a test harness plugs into the same interface. The machine takes its settings on its command line, as `-s key=value` flags or a configuration file, and records them by their canonical text and its hash; the launcher holds one configuration for a run, whose machine settings it passes as flags and whose front-end settings it keeps, and it spawns the viewer, which reads the lights from a descriptor the machine writes. A client of the vme-remote protocol that counts no instructions reports so in HELLO and is accepted. The user's command is `cm2-launcher`, the launcher; the emulator's program is `cm2-emu`, with the commands `boot`, `serve`, `replay` and `config`. | A real CM-2 served whatever front end spoke its bus protocol through the FEBI. A machine that knows its driver must change with each driver, while one interface lets QEMU, native host software or a test harness drive the same machine unchanged. Running a front end is process control, file layout and pattern matching, which Ruby states briefly, and C stays for what parses input for the machine (`design-frontend.md` §§3.4, 16.2; decisions M12 to M16 there). |
| D31 | The front end's instruction time belongs to the front-end machine, not to the cost model. The launcher's table of machines gives each machine its QEMU model, its CPU, which the vector names with `-cpu`, its bus timer and its instruction time, and QEMU runs at that rate. HELLO reports it, and `cm2-emu` writes it into each recording's header with the rest of the stream and holds a resumed stream to the saved rate, but computes nothing from it and refuses no value of it in a fresh stream. The user-mode route, which has no QEMU, takes its rate from one constant of its own description. The SS-600MP's entry runs QEMU's `TI-SuperSparc-II` at 64 ns. | The rate is one fact with one home, so no list of places must agree on it; the machine computes nothing from it, so a cost-model version would be no reliable label for it, and every recording states the rate it was made at instead, a research run's at another rate included; a change of front-end machine changes no cost-model version; at 16 ns TMC's Lisp cold boot cuts ROUTER-INIT-CODE short, and 64 ns is a Sun-4/330's rated speed rounded to a power of two (`design-frontend.md` §§5.3, 5.7, 6.6, decision M24; `design-timing.md` §§6.8, 15). |
| D32 | A loop whose bundles are active is skipped only by active skipping: the reference path executes one period while the array audits it, and the period becomes a summary only when the audit finds it quiet (its bundles passed the owner test, no commit changed an element of the array's canonical state but the counters and the sense pipelines, and each sense pipeline ended with the outputs it began with, in the same order of time, compared through one function that orders them by the pipeline's count) and its slots changed one register per core and nothing else. The audit compares each kind of the array's item table inside the installer that installs it, by one rule per kind that the build requires. Each further period is evaluated slot by slot: a slot that reads a varying register, or runs while the MADDR lines differ, is computed again by `seq_compute()` and compared member by member with the observed slot; a record whose lines differ passes only the array's pure row match, which compares everything each engine keeps for the rows the two sets of lines reach; and the array applies the copies as a quiet repeat, advancing only its counters. A summary has one use, and its application first checks the advance's serial, the host generation and the array's token for the audited window, which an issued bundle or a restore invalidates. A period holds at most `CM2_ARRAY_PERIOD_MAX`, 32, slots, the one limit of the summaries, the array's repeats and the cost model's period advance. | The sequencer knows its words and the array knows its state, so each proves its own half by running its reference once and comparing, with no allowlist of what a word or a bundle may do; auditing by item kind inside the installers ties the audit to the one definition of the array's state, so a kind added to it fails to build until it has an audit rule, and the engine pairs' walks catch an installer that misses a change; a strobe fails the owner test, so the lights stay exact without folding; checking a summary where it is used needs no list of the events that would end it; and the blinking display's passes over rows that hold zero, nearly all of an idle machine's stepped slots after cold boot, cost an estimated 14 to 22% of stepping them (`design-sequencer.md` §§6.17, 12; `design-array.md` §6.17, I18). |
| D33 | The I/O bus is modeled on every machine. The I/O system is an array part, present and modeled in every configuration, with no board (`io none`) or one framebuffer (`io framebuffer:B:I`); the board's storage exists only on a machine whose configuration names a board. The bundle carries the I/O select register's bits 9:0 as a member, which each section applies to the backplanes its own sequencer drives. A register read releases its section's instruction bus, which the selected board drives, and its word reaches RDATA as a READ's does: a register read that no board answers reads 0xFFFF, on a backplane the machine has or on one it lacks, such as the backplane behind a buffer board that a section of 8,192 processors does not have. The board's data reaches the processors as a per-chip I/O line, array state that only block commands set and LOADA reads. A cycle with an action that reads the bus, the chips' READ or a register read, admits no second bus read and no action that reads INSTR: no chips' opcode whose INSTR row reads a bit and no part action that declares `reads_instr`. A cycle that breaks this bus-read rule is the decode-time stop `bus-read-conflict`. Readership is declared per action and the array's decode reads the declarations (`design-array.md` §5.2). | TMC's framebuffer presence test, its CMIOC presence count and its gang-wide vertical-sync wait each work only if an empty slot on a present backplane reads 0xFFFF, while TMC's comment says a missing backplane returns garbage, a value no source gives, which the model reads as 0xFFFF too, so one rule covers every undriven bus (research survey §67, finding 7); one model, with or without a board, leaves no machine on which the I/O controls mean something else, and keeping the board's data in the chips' state means a bundle without an I/O command never involves the part, so the one-pass step, fusion and active skipping keep their coverage (`design-framebuffer.md` §§3.1, 6.3, invariant F2). The sequencer does not drive INSTR in a bus read [BETA pp. 7-8], so a reader of INSTR in that cycle would read a word the bus does not carry, and two bus reads would share one bus; declaring readership per action makes a part that reads INSTR fall under the rule with no list to extend, and no word of the 6.1.04 CM-2 image breaks it (research survey §70, findings 2 and 6; `design-framebuffer.md` §6.1). |
| D34 | The I/O ready line reads 1 on every machine: branch condition 4 is true, condition 11 false and UCSR0 bit 15 set, whatever the I/O system holds. No slot raises `io-absent`: it stays in the sequencer's stop list as a retired entry, with its value 5 and its name (`design-sequencer.md` §9; decision D26). The reading, `io-ready-always`, is recorded where a word tests the line and at every UCSR0 read. | TMC's I/O microcode tests ready only to wait, and a board that is always ready runs those loops at the time their clock fields set; no source says when a board drops ready; a constant needs no state, no timing and no rule for combining ready across a gang, whose Nexus combination is unknown but moot when every input is 1 (research survey §67, finding 8; `design-framebuffer.md` §6.11). |
| D35 | The array's static decode and every part's decode hook see a cycle's MADDR lines as 0 and read no configuration but a copy the array makes of each part's configuration when it is created; MADDR reaches a decoded cycle only as its row, bound after the decode. A part that needs the MADDR lines, such as a model of the matrix board's configuration EEPROM or of the I/O boards' registers, reads them in the step, where it acts, through `array_step_maddr()`. | The decode memo serves every record whose cycle fields other than MADDR repeat, and run-ahead decodes up to 4,096 bundles before they execute; both rest on a decode that is a function of its key. The two rules make that hold by construction, for every part, instead of by a list of parts that promise not to read MADDR or state that changes (`design-array.md` §6.18, invariant I19). |
| D36 | The packed engine's one-pass step takes a bundle that meets five conditions: (1) no part gives per-node rows in a clocked section and (2) no part declares a bus in one, the two under which the step bus by bus calls a part's rows or drive hook; (3) no action of the chips declares both a bus the chips' pass folds, every bus but the cube pins, and a part's values; (4) the lane rule is closed; (5) where a part's receive or a chip's cube send may read the resolved lanes, no clocked section drives or writes a memory lane. The admission negates the predicates the step bus by bus tests before those calls, through the same functions, and every lane accessor and the admission call one gate. In a bundle that latches, or whose chips declare the cube pins, the one pass runs the cube pins' drive and resolution through `step_bus()`, the function the step bus by bus runs every bus with, before any receive. Both steps take the lanes' stored words from one function: the step bus by bus overlays the declared drivers on them, and the one pass calls it before the cube pins and the first receive where condition 5 applies. The one pass calls the parts' receives before the chips' pass and the lights' receive last, as the step bus by bus does. Fusion and the audits keep the owner test. | The one pass leaves out exactly the hook calls the admission rules out and runs the one hook it keeps, the cube-wire resolve, through the step bus by bus's own function, so it equals the step bus by bus by construction, which stays its reference and off switch (`array-chips-alone`); a rule restated from the actions' declarations would miss the cube-wire resolve of a code that only latches. No list of eligible owners exists: the lights, the router's value reads and register writes, SPRINT's words that move no lanes, its loads from memory beside chips that drive no lane, the matrix board's LOADIs, NEWS, cube swaps and the router's wire sends follow from the step's own predicates. A strobe costs the lights' fold, about 1.5 µs at 65,536 processors, not a step bus by bus of about 17 µs at 8,192 processors and 140 µs at 65,536. SPRINT's loads from memory, beside NOPs, took 19.5% of the slow path's host time over ten recorded sessions; their one pass and the lanes' fill, which both steps share, save about half of session D's host time, about a third of F's and about a seventh of B5's in one replay of each, the one pass about 36%, 22% and 7% of it after the fill. A bundle that latches costs its cube bus beside a one-pass step: a NEWS STORE 15.2 µs less than the step bus by bus at 8,192 processors and 121 to 124 µs less at 65,536, a send under WDS 19 7.8 to 8.7 µs and 63 to 64 µs less, which saves 11.6 to 17.5% of the four recorded sessions replayed for it. The lane condition is the bundle's, not the section's, so that a part whose reach crosses sections finds every lane resolved (`design-array.md` §§6.12, 12.1, invariant I20; `design-router.md` §12.1; `design-panel.md` §6.1; host measurements §§25, 27, 28, 29). |
| D37 | Statistics that observers read have one of three origins, which every consumer labels: the machine's own state, read through inspection; counts of modeled work that cm2 keeps and the real machine did not (*counted by cm2*); and figures about cm2's own work (*emulator*). A count of modeled work has one writer, the function that commits the work it counts: the sequencer's slot commit for FIFO words and macroinstructions, the SPRINT part's commit for floating-point operations, and for a section's activity the one function that advances its count of clocked bundles. What a writer adds is a function of the bundle records, the configuration and committed state, never of a mask or flag that exists for scheduling. A part's decode, which may read the fast-path set in its copy of the configuration (D35), may change with a fast path only by adding or removing a slot that only settles, which no count reads, so the parts a cycle consumes fields of are the same with every fast path (`design-array.md` §7.2). The counts live outside canonical state, are read only through inspection, and are equal at every delivery point with every fast path on and off; emulator figures may differ with fast paths. One exception to section 1.3's refusal under the strict switch follows: a symbol file given for the front panel's names meets its partner, the microcode the guest loads, only during the run, so the page shows the names with a caveat that they may not match the store, under both settings of the switch, and a contradiction stops nothing; the switch acts on the file only at startup, refusing one the known-file table lacks or one built for another model. | Counting where work commits needs no list of the paths that must take part: a fast path either skips no counted work or advances through the counting function with the work of the period it stands for, so the counts are equal by the arguments that make the fast paths equal to stepping, and the pairs that check those arguments compare the counts too (section 12.1). A scheduling mask may change with a fast path (SPRINT's settle-only slots join the parts a cycle uses only with `sprint-lazy` off), so no count reads one. Outside canonical state, no snapshot, digest, recording or result gains a field, and no result can depend on a count (D7, D24). The labels tell a reader which numbers describe the machine and which describe the emulator. A stop caused by an observer would break the promise that observation changes nothing (D24) (`design-panel-page.md` §§1.5, 5.3-5.5, 6.6, invariants S1-S3, S5). |

## 16. Open questions

The open questions about the machine are listed, with leads, in manual §22;
the research track of [plan.md](plan.md) schedules the work to answer them.
None of them blocks a design document. The ROUTE interface and message
format are known from the 1991 software (manual §7.2; research survey
§16, findings 9-12), and `design-router.md` gives a labelled
deterministic rule for each router internal that manual §22 item 4
leaves open (section 7).

The microword layout is recovered (plan gate G1; research survey §13,
§18.4, §21), and [`design-microword.md`](design-microword.md) specifies its
decoder; of the bits that manual §22 item 1 leaves unexplained, the
spares decode as fields without function and STATIC-FPARG-INSTR enters
as a labelled inference (`design-microword.md` §16.2). The Beta chip
specification gives the INSTR layouts, the truth-table order and the flag
numbers [BETA pp. 4-7]; [`design-array.md`](design-array.md) builds on it,
and its section 16.2 lists where the 1991 software departs from the
specification and the reading taken for each. Whether the chips that ran
the 1991 microcode follow either in every detail (manual §22 item 3)
stays open.

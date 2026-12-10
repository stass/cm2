# Review of the original emulator proposal

**Record type:** point-in-time research record.
**Checked:** 2026-10-20.
**Subject:** `cm2-emulator-design-plan.md`, the C++20 proposal for a CM-2
emulator. It is no longer in the tree; the reviewed text is in the first
commit (`git show 65d7ec6:cm2-emulator-design-plan.md`).
**Checked against:** the sources and archive members listed in
[research-survey.md](research-survey.md) §1 and §3, the measurements in its
§6, and the explanatory synthesis in [cm2-manual.md](cm2-manual.md).
**Host:** Apple M3 Max, macOS 27.0.1.

This record states which of the proposal's claims hold, which need
correction, which unknowns the archive check resolved, and how cm2's
[design](design.md) and [plan](plan.md) depart from the proposal and why.
Section references of the form "P§n" point into the proposal.

## 1. Summary

The proposal's method is sound and survives intact: it separates documented
fact, firsthand report and hypothesis; insists on one authoritative machine
state, a scalar oracle beside a packed engine, staged state updates,
provenance and machine identity, and honest timing claims; and keeps
proprietary files out of the source tree.

Its plan, however, was built around three unknowns: what the Bitsavers
archives contain, whether the microcode can be decoded, and how the front
end reaches the machine. The archive check answered the first and third
outright and made decoding the microcode plausible. The microcode, its
symbol files, the assembler's field documentation, the driver source and
static front-end executables with their symbol tables all survive; the
microword field positions remain to be recovered (plan gate G1). That
changes the order of work (run the real microcode early instead of
reimplementing Paris first) and the front-end strategy (a user-mode SunOS
layer instead of QEMU).

The implementation language changes from C++20 with CMake to C17 with Make,
as the project requires.

## 2. Claims confirmed

| Claim | Where | Source |
|---|---|---|
| Up to 65,536 bit-serial processors, 16 per chip, 4,096 chips, 32-processor nodes, up to 2,048 FPUs | P§2.1 | TS90 pp. 12, 92, 95 |
| 44-bit memory path per chip pair (32 data + 12 ECC) | P§2.1 | TS90 p. 92 |
| 12-dimensional hypercube between chips | P§2.1 | TS90 p. 95 |
| Three-input, two-output ALU; LOADA, LOADB, STORE | P§2.3 | TS90 pp. 91, 93 |
| CM-2 clock 7 MHz; CM-200 8 or 10 MHz | P§2.6 | RN611 p. 12 |
| CMOST 6.1.1 ships new CM-2 and CM-200 microcode | P§2.2 | RN611 p. 19 |
| Front ends run SunOS 4.1.1 or 4.1.2, or ULTRIX 4.2 | P§3.1 | RN611 p. 3 |
| Weitek WTL3132 FPUs in the CM-2 | P§2.5 | CMIS p. 9 (WTL3132 or WTL3164) |
| Paris 5.1 floating point is not IEEE-complete | P§2.5 | PRN51 p. 14 |
| No working C/Paris simulator on Sun-4 in Paris 5.1 | P§4.3 | PRN51 p. 19 |
| Axis descriptors with news-order and send-order | P§8.2 | PRN51 p. 43 |
| The 2023 CM-2 emulator effort is unpublished | P§3.2 | HN item 41472135, 2024-09-07 |
| The sequencer is a 2901/2910-style bit-slice design | P§5.3, P§6.6 | TGF p. 4; the parts are IDT49C402A and IDT49C410A [rev-4-uwdefs] |
| Branch and FPU microword fields overlap (P§14.1 asked to verify) | P§14.1 | TGF p. 4; the next-address and FP-dynamic overlays of the literal field [rev-4-uwdefs] |

## 3. Corrections

| Proposal says | Correction | Source |
|---|---|---|
| Clock table on "printed page 11 / PDF page 11" of RN611 (P§2.6) | PDF page 12, printed page 10 | RN611 |
| "New microcode" list in RN611 "Appendix A, PDF page 18" (P§2.2) | PDF page 19 | RN611 |
| TS90 Chapter 10 is "PDF pages approximately 88-97" (P§2) | PDF pages 89-98 | TS90 |
| `cmss61.zip` holds host executables and libraries (P§3.1) | It holds only raw tape images (two tapes, three read attempts each, burst files); the extracted CMOST trees are in `cmss611.zip` and `cmss612.zip` | research survey §3.1 |
| HA88-1 has no verified public full text (P§5.3) | It is on archive.org, odd pages only | research survey §1 |
| Host interface may have "DMA descriptors (if documented)" (P§6.3) | There is no DMA; the FEBI registers are mapped into the user process and scalar transfers run at 2.5-3.5 MB/s | OS88 pp. 3, 6 |
| FPU tests cover "all rounding modes, infinities, NaNs, subnormals" (P§8.2) | The WTL3132 rounds to nearest only, flushes denormals and does not detect NaN or infinity operands; tests must pin the device's behavior, and IEEE corner-case tests apply only where a part claims IEEE behavior (the WTL3164) | WTL3132 data sheet p. 43; CMIS p. 9 |
| Start at 16-32 processors (D03, M1) | Fine for engine tests. A microcode run needs a configuration that existed (an 8K section for the CM-2, 4K for the CM-2a), because the loader and microcode read the machine's configuration. *Unverified:* whether the microcode runs on smaller arrays at all. | TS90 p. 12; inference |
| 512 MiB for a full machine at 8 KiB per processor (P§9.1) | Correct for 64 Kbit memories; 256 Kbit and 1 Mbit memories need 2 GiB and 8 GiB, so memory is reserved and committed lazily | TS90 p. 12; design §5.1 |
| Real-time cost argued from packed-group steps per nanocycle (P§9.2) | Incomplete rather than wrong: memory-plane traffic, about 32 KB per ALU cycle at 64K processors, is the cost to estimate (unmeasured) | design §13 |

## 4. Unknowns the archive check resolved

| Proposal's unknown | What was found | Where recorded |
|---|---|---|
| Archive members not validated (P§3.1) | `cmss611` holds an extracted CMOST 6.1.1 runtime (build 6104): driver source, headers, executables, libraries, CM-2 and CM-200 microcode, IMP libraries, and the microcode tool chain | research survey §3.2 |
| Whether microcode exists and in what format (P§3.3, P§6.6) | `paris-ucode.cs` with a symbol file (`.mis`), host-side entry symbols (`paris-64-ucode.s`) and a trap table. The image is a pool of 79,031 128-bit microwords, each with odd parity, plus two address maps that build two control-store layouts | research survey §6; manual §15 |
| Microword fields (P§14.1) | The assembler's field definitions carry documentation strings for every field: sequencer and ALU control, buses, MADDR and bounds, literal overlays, nanoinstruction formation, cycle length, refresh, encoded controls. Bit positions remain to be read out | manual §8.3 |
| Driver registers, FIFOs, ioctls (P§6.9, P§13) | Driver source and headers give the Sun VME FEBI register block, its bits, about thirty ioctls and the `mmap` rules | manual §10.2, §16.2 |
| Host executable format (P§14.4) | `coldboot-paris`, `cmattach` and `cmverify` are statically linked SunOS SPARC a.out executables with their symbol tables; `cmattach` and `cmverify` carry stabs debugging information for some functions, `coldboot-paris` for one | research survey §3.3, §7 |
| Front-end bus (P§7.3) | The FEBI is a VME card: the driver's kernel configuration places FEBIs at VME A24 addresses 0x800000 + 0x10000 per unit | ARC611 `sys/cm.config.sun4` |
| Router connectivity (P§2.1) | Besides the 12-cube between chips that the proposal describes, the machine has 16 logical dimensions, the low four on chip through the "flipper" | CMIS p. 40 |

## 5. Strategy assessment

### 5.1 Kept

- One authoritative machine state owned by one object; several machines per
  process (D02, P§6.3).
- Bit-serial semantics preserved beneath every acceleration (D04).
- Machine and firmware identity as first-class data; mismatches fail (D06,
  P§11).
- Proprietary inputs outside the tree, supplied by path, identified by hash
  (D07, P§16).
- A deterministic single-thread reference before parallel execution (D08).
- Timing claims labelled by evidence (D10, P§8.5).
- A scalar oracle beside the packed engine, and differential testing with
  minimized failing cases (P§8.1, P§8.4).
- Staged state updates so call order cannot change simulated concurrency
  (P§6.10).
- Never silently guess unknown fields (P§6.6).
- Snapshots, traces and a monitor built on the same API as the tests
  (P§6.11).
- Fuzzing small models (P§8.4).

### 5.2 Changed

1. **Language and build.** C17 and Make, not C++20 and CMake (project
   requirement).
2. **Microcode before a native Paris.** The proposal's M2 builds a native
   Paris subset before the microcode, and M3 makes microcode conditional.
   cm2 runs the real microcode as its only sequencer and reimplements
   neither Paris, nor CMIS, nor individual microcode routines. Reasons: the
   microcode and its field documentation survive; a Paris written from the
   manuals (the CMIS manual is a draft) would define a second machine that
   the microcode path would later have to match; and a native routine would
   have to reproduce everything the front end can observe while it runs.
   (design D4, §8.3)
3. **Front-end strategy reversed.** The proposal prefers full-system QEMU
   (C1) and calls user-mode ABI translation (C3) a fallback with "more work
   and risk". cm2 makes C3 the primary path, early in the plan. Reasons:
   - the FEBI is a VME card, and no emulator we know of models a VME bus for
     the kernel architectures the driver was built for;
   - a full-system route also needs SunOS 4.1.1 or 4.1.2 installation media,
     which were not recovered;
   - hosting the FEBI inside QEMU would link cm2 into a GPL emulator;
   - the system tools are static executables, and the driver source defines
     the interface programs use;
   - a user-mode layer is deterministic and can be sandboxed;
   - running the original `coldboot-paris` cross-checks cm2's native loader.
   (design D5, §10)
4. **One model with time as state.** The proposal has functional,
   nanocycle and timed engine modes, with mode switches at quiescent points.
   cm2 has one model with one always-on cost model. Reasons: guests read
   time (the performance monitor, `cmverify`'s clock calibration, SunOS
   clocks, FIFO and bus timing), so an untimed mode would compute different
   results; and microcycle length is encoded in each microword, so time is
   cheap to keep. There are no mode-switch rules to get wrong. (design D9,
   §11)
5. **Register-level native API.** The proposal's `cm2_submit(command)`
   becomes FEBI register access; native tools push macroinstructions as the
   hardware received them. (design §9.3)
6. **Router driven by the microcode.** A functional router that delivers
   messages by fiat cannot serve the microcode, which runs the petit-cycle
   loop itself. cm2 models the router per ROUTE nanoinstruction. That needs
   the ROUTE interface and message format, which the sources read do not
   give (plan gate G3); buffering, arbitration and referral get labelled
   deterministic rules. The hardware's delivery into virtual-processor
   memory regions (TS90 p. 96) is part of the model. (design §7)
7. **Virtual processors live in the microcode.** The proposal places a
   VP mapper in the core. In cm2 the array knows only physical processors;
   VPs are implemented by the microcode, apart from the router's hardware
   delivery into VP regions. (design §5, §7)
8. **Recompiling original sources deferred.** Track B needs a toolchain
   route to new SunOS executables; it is a breadth item, not on the
   critical path. (plan Stage 9)
9. **No LLVM JIT.** Host code generation for microcode is considered only
   if measurements show the interpreter is the bottleneck (plan gate G4),
   with an interpreter fallback; no LLVM dependency.

### 5.3 Not adopted

- `rose-zoe/libcm` as a reference: it models the CM-1, whose processor and
  router differ from the CM-2's.
- The *Lisp F20 simulator and the original `psim`: not scheduled. They
  check language-level semantics, which cm2 inherits from the original
  microcode and libraries rather than reimplementing.

## 6. Not checked in this review

- The C* Programming Guide example (a sum of 196,608 on 8,192 processors,
  microcode version 6002).
- `rose-zoe/libcm` and the Oxford report; the F20 simulator; the NASA/ICASE
  router measurements; the Paris reference manuals; the CM Fortran guides.
- QEMU's current SPARC machine list, whether any QEMU machine has a VME
  bus, and its SunOS 4 compatibility.
- The Bitsavers access notice.

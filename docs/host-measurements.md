# Host measurements

**Record type:** point-in-time research record.
**Measured:** 2026-10-22 (sections 1-4), 2026-10-23 (sections 5 and 6),
2026-10-25 (sections 7 to 9), 2026-10-26 UTC (sections 9.1, 9.2 and
10 to 12), 2026-10-27 UTC (sections 13, 13.1 and 14), 2026-10-28 UTC
(section 15), 2026-10-29 UTC (sections 16, 16.1 and 17 to 19, section
18 re-stated from an earlier record of that day), 2026-10-30 UTC
(sections 20, 20.1, 20.2, 21 to 23, 23.1, 24, 25, 25.1 and 26) and
2026-10-31 UTC (sections 27, 28, 28.1 and 29).
**Host:** Apple M4 Max, 12 performance and 4 efficiency cores, macOS
27.0.1 (build 26A434).
**Tools:** Apple clang 21.0.0 (clang-2100.3.34.2); Ruby 4.0.7; for
section 7, awklog `c0e57ed`, BWK awk 20200816, mawk 1.3.4 and gawk 5.4.1;
for section 9, SoftFloat 3e as cm2's Makefile builds it; for section 10,
Ruby's `openssl` extension 4.0.2 on OpenSSL 4.0.3, `json` 2.18.0 and
`io-console` 0.8.2; for sections 13 and 13.1, the cm2-qemu
installation's `qemu-img` 11.1.2 and Homebrew's `qemu-io` 11.1.2, whose
digests section 13.1 gives; for section 14, cm2-qemu's test harness
and the `qemu-system-sparc` its `build.sh` builds, both at cm2-qemu
commit `4553d69`; for section 21, Instruments' `xctrace` 27.1 (Xcode
27.1, 27A9275) and Apple's `objdump` (LLVM 21.0.0); for sections 27,
28 and 29, zstd 1.5.7; for sections 28 and 29, `xctrace` as in section
21.

This record holds measurements made on the primary host for cm2's design
documents: what was run, from which sources, how, and what it gave. The
design documents cite it for numbers and keep the arguments built on
them. [design-array.md](design-array.md) uses sections 1 and 2 in its
cost model and budgets (§12), section 3 in its reading of the read-data
latency (§6.10, §16.2), section 6 for the engines measured against
those budgets (§12.3, §12.4), section 21 for where the packed engine's
host time goes, in its cost model, budgets and risks and in the
arguments for its check bits, flipper, 128-bit step functions, shards
and fused kernels (§§5.5, 6.5, 6.12-6.14, 12.1-12.3, 15, 16.1),
section 22 for what the flipper identity flags gain (§§6.5, 6.18),
sections 23 and 23.1 for what the one-pass STORE gains (§§6.18, 12.1),
section 24 for what the bookkeeping by masks gains (§§6.18, 12.1),
sections 25 and 25.1 for what the one-pass rule gains and costs
(§§6.12, 12.1), sections 28 and 28.1 for what the lanes' fill and
the one pass of SPRINT's loads from memory gain (§§6.12, 12.1, 12.4,
16.1), section 29 for what the one pass for bundles that latch gains
(§§6.12, 12.1, 16.1), and
sections 16 and 16.1 for the drains host
accesses make, with a recorder that drains before every entry and with
one that drains only for a trace (§§12.1, 15), as
[design-sequencer.md](design-sequencer.md) does for its
`seq-runahead-depth` workload (§12).
[design-microword.md](design-microword.md) uses section 4 in its cost
model and budgets (§12).
[design-panel.md](design-panel.md) uses section 5 for the lights' cost
and the channel (§6, §12.2), section 5.1 for Ruby's library (§14,
§15.1), section 5.2 for its source check (P3), section 12 for the
viewer's start (§§6.8, 6.9, 14, 17) and sections 15 and 17 for the size
of its model description (§§5.5, 12.2), and
[design-frontend.md](design-frontend.md) section 10 for the Ruby
launcher's process control, signals, session lock, terminal mode,
digests, flushes and socket buffers (§§1.4, 5.4, 5.5, 5.9, 6.8, 7.1,
10.5, 10.6, 11.2, 12.2, 13), as [design-snapshot.md](design-snapshot.md)
does for the QMP reader's JSON limits, the tag vectors and the hashing
rate (§§6.8, 10, 11.2, 12, 14); both use section 11 for the paired
snapshot's flushes and its look at the control channel (§6.8 of the
first, §§6.3 and 12 of the second), and the first uses sections 13 and
13.1 for the names `cm2 session-import` gives `qemu-img` for a backing
chain (§§7.1, 10.6), section 14 for how often vme-remote's BYE needs
its cap (§§6.4, 11.5) and section 17 for the host cost of a stepped
slot while the sequencers idle after a cold boot (§12.2).
[design-state-schema.md](design-state-schema.md) uses section 7 for its
rules' run under the pinned awklog, the planted mistakes and
misspellings they catch, their time and the awks' agreement (§§5.8,
11.2, 12, 13), and the sizes of the state copies its restores and idle
skipping make (§§6.3, 12). [design-router.md](design-router.md) uses
section 8 for the cost of resolving the cube wires, of a stand-in for
the router's work per ROUTE and of the sending chips' wire outputs
(§§6.1, 6.18, 12), and section 29 for what the one pass for bundles
that latch gains and where their time goes (§§12.1, 15, 16.1). [design-sprint-fpu.md](design-sprint-fpu.md) uses
section 9 for its cost model, transposer layout and transfer fast paths
(§§5.3, 6.10, 12) and the static counts it cites (§1.5), and
[design-fpu.md](design-fpu.md) for its cost model, fast path and
alternatives (§§6.4, 12, 15), its double rounding (§6.3) and the static
counts it cites (§§6.2, 16.3). Section 21 also gives the array's step
that [design.md](design.md) (§13), design-microword.md (§12),
design-sequencer.md (§12), [design-partitions.md](design-partitions.md)
(§§12, 16.1), [design-timing.md](design-timing.md) (§12),
design-panel.md (§§12.2, 12.3) and [plan.md](plan.md) (gate G5) set
their own costs against.
design-panel.md also uses section 25 for a strobe's cost (§12.3), and
[design-framebuffer.md](design-framebuffer.md) uses section 26 for what
the panel channel's socket pair holds before a write would block
(§§7.5, 12.1).
design-sprint-fpu.md uses section 28 for what a word that moves lanes
costs on each of the array's steps (§12.1), and design-panel.md (§12.3)
and design-framebuffer.md (§12.1) section 28.1 for a strobe's step bus
by bus with the lanes' fill.
Section 27 records which bundles of recorded sessions the packed
engine still steps bus by bus under the one-pass rule of design-array.md
(§6.12), and why. It informs the decision whether to design a fast path
for bundles that latch on the cube wires.

Files named below under `historical/` are kept in the private
`historical/` submodule (design §2.3) and are identified by SHA-256.

## 1. Scratch kernels for the array engine

**Purpose.** To ground the cost model of `design-array.md` §12.1 before the
engines exist: what one bundle costs in a packed kernel, what check bits,
the deviation scan, the flipper and a scalar engine cost beside it, and
what one release and barrier of shard workers costs.

**Sources.** Four C files written for this purpose; they are scratch
experiments, not cm2 code, and are kept in
`historical/notes/host-measurements-2026-10-22/`:

| File | Measures | SHA-256 |
|---|---|---|
| `kernels.c` | LOADB, LOADA and STORE as packed 64-bit kernels; the check bits of one row, table-driven; a scan of one row of a deviation store | `9b721c7a8340075e5040a22b18dfcc066ca1804e18f3ade68ee79e0dbd842f71` |
| `flipbench.c` | the packed flipper, four delta swaps per 64-bit word with per-word masks, and a copy of the row for comparison | `7f98c7d41dcbf361afd255e4abdba2e873e082f199e2cb303fdf2efc72144f77` |
| `scalar.c` | a scalar engine, one processor at a time, with the flipper as 32 conditional exchanges per chip and check bits computed bit by bit on every word written | `94dbdee79b3422cfbb9d977ea6ac80b79a7ec76af20050a10f87504e324a9ea7` |
| `barrier.c` | one release and one barrier for an empty run handed to 2, 4, 8 and 12 workers, with workers that sleep on a condition variable and with workers that spin on an atomic counter | `028197e3a7d15449bf112b5a4e169fa686fb5334e9f8ed35ffdc119b6e0229c2` |

**Build and run.** `clang -std=c17 -O2 -o NAME NAME.c`, then `./NAME`, three
times each. The kernels run on one thread; `barrier` uses POSIX threads,
mutexes and condition variables, and C11 atomics. Time comes from
`clock_gettime(CLOCK_MONOTONIC_RAW)` around a loop of repetitions.

**Conditions.** Every repetition reads the same input row and writes the
same output row next to six planes, 8 KiB in all at 8,192 processors and
64 KiB at 65,536, so every access hits the first- or second-level cache;
a workload that streams rows from DRAM can be slower. The kernels omit
write-enable masks, deviation checks, the global fold and sense outputs.
The load from other work on the host was not recorded. The runs' outputs
were not kept; the ranges below were written down from them at the time.

**Results**, the range of three runs:

| Workload | 8,192 processors | 65,536 processors |
|---|---|---|
| LOADB + LOADA + STORE, packed 64-bit kernels | 82-91 ns per triple (27-30 ns per bundle) | 633-646 ns per triple (211-215 ns per bundle) |
| check bits of one row, table-driven | 146 ns | 1.15-1.22 µs |
| scan of one row of the deviation store | 10 ns | 29-32 ns |
| flipper, four delta swaps per word | 131 ns per row | 1.04-1.10 µs per row |
| copy of one row, for comparison | 10 ns | 75 ns |
| scalar loop, one processor at a time, with flipper and check bits | 1.07 ns per processor and bundle (0.93 at 1,024 processors) | not run |

One release and one barrier for an empty run cost 0.16-0.35 µs with 2
spinning workers, 0.65-2.0 µs with 8, and 4.7-16 µs with 12, where the
workers and the spinning driver oversubscribe the 12 performance cores;
workers that sleep on a condition variable between runs cost 10-16 µs
with 2 and 36-39 µs with 8. The runs with 4 workers were not written
down.

## 2. Re-check of section 1

**Measured:** 2026-10-22, 10:48 PDT, with a load average of 6.9 to 7.6
from other work on the host.

The sources of section 1, rebuilt with the same command, gave binaries
identical byte for byte to the ones section 1 ran. Each ran three times;
the outputs are in `historical/notes/host-measurements-2026-10-22/`,
`recheck-kernels-2026-10-22-1048.txt`
(`61c66724e475faa7c3aa4b32ad07f1d1f5e0b43c1228832d88bf98366fc79e0a`) and
`recheck-barrier-2026-10-22-1048.txt`
(`085b09af32f940994f04aa459544f6f1b81e93bcdcdd7fec6b8af146d46ec9a5`).

| Workload | 8,192 processors | 65,536 processors |
|---|---|---|
| LOADB + LOADA + STORE, packed 64-bit kernels | 74.8-110.1 ns per triple (24.9-36.7 ns per bundle) | 616.7-811.6 ns per triple (205.6-270.5 ns per bundle) |
| check bits of one row, table-driven | 139.7-190.8 ns | 1.11-1.38 µs |
| scan of one row of the deviation store | 9.6-12.8 ns | 26.7-32.7 ns |
| flipper, four delta swaps per word | 124.8-199.8 ns per row | 0.98-1.41 µs per row |
| copy of one row, for comparison | 9.7-15.4 ns | 70.1-94.3 ns |
| scalar loop | 0.94-1.02 ns per processor and bundle (0.90-1.21 at 1,024 processors) | not run |

In every workload but the scalar loop at 8,192 processors, the first of
the three runs was the slow end of its range, 20 to 60 percent slower
than the other two. Every second and third run falls within or below the
range of section 1. Whether the first runs met a core waking from a
low-power state or ran on an efficiency core was not determined.

| Workers | Sleeping on a condition variable | Spinning |
|---|---|---|
| 2 | 6.3-7.1 µs | 0.12 µs |
| 4 | 9.1-9.5 µs | 0.23-0.26 µs |
| 8 | 20.9-22.0 µs | 0.50-0.55 µs |
| 12 | 31.6-35.6 µs | 1.1 µs |

The barriers cost less than in section 1: with 8 workers, 20.9-22.0 µs
against 36-39 µs sleeping and 0.50-0.55 µs against 0.65-2.0 µs spinning;
with 12 spinning workers, 1.1 µs against 4.7-16 µs.

## 3. RDATA samples after READ words in the 6.1.04 image

**Purpose.** `design-array.md` §6.10 reads the read-data latency from the
distances at which the 1991 microcode samples RDATA after a READ. This
count gives how often each distance occurs in the 6.1.04 image and how
long the words in between last.

**Inputs:**

| Input | SHA-256 |
|---|---|
| the counter, `historical/notes/design-array-rdata/rdata-count.rb` | `b412038c43302cbd09892bbd9838f244539f37326a9b00e17f36e5810c49e059` |
| `research/ucdecode.rb`, which the counter loads as a library | `cc028bc197d187ec950f1ee13bde2b7f815444910b906a1a352a5e1d567ecb8e` |
| `research/microword-fields.txt`, the field table | `02bff15fc15c11d9d7f16a2a95eadb50651924ac96721d311d137cbabc1360d3` |
| the 6.1.04 image of research survey §19, `paris-ucode.cs` from ARC611 `cm-runtime-6104/microcode-cm2/`, read in its primary layout | `d7186c7e333c176e61382ae0431af16fef73bf252ef54a3bb4ddd92df8f2e12e` |

**Run.** `ruby rdata-count.rb UCDECODE FIELD-TABLE IMAGE`, with the paths of
the three other inputs.

**Method.** From each READ word the counter follows the next address while
the word's SEQ-I is CONT, LDCT or PUSH, the codes that always go on to the
next address, and counts the first word at distance 2 or 3 whose
DBUS-SRC-SEL selects RDATA, with or without its halves exchanged. It
repeats the count in two other ways: following also the conditional codes
that go on to the next address when not taken, and following addresses
alone, whatever the control flow. For each sample it adds up the cycle
lengths (CLK-CNTL ticks) of the words between the READ and the sample.

**Results.**

| Following | Samples at distance 2 | Samples at distance 3 |
|---|---|---|
| codes that always go on | 2 | 67 |
| also conditional codes not taken | 2 | 70 |
| addresses alone | 3 | 78 |

Every READ word in these patterns lasts 14 ticks. Under the first way of
following, the words between a READ and its sample last 4 ticks in both
two-word samples; in the three-word samples they last 8 ticks in 35 and
18 in 32, where the routine's second READ lies between. The output is
`historical/notes/design-array-rdata/rdata-count-2026-10-22.txt`
(`be295c38c97fb53ff66d39ec75d94eff134916119160f64e0853f119bd57c785`).

**Re-check.** Run again at about 10:50 PDT with the same inputs, the
counter printed an output identical byte for byte, kept as
`historical/notes/host-measurements-2026-10-22/recheck-rdata-count-2026-10-22.txt`
(`be295c38c97fb53ff66d39ec75d94eff134916119160f64e0853f119bd57c785`,
the digest of the first output).

**Versions.** The count and its re-check both ran with the versions of
`research/ucdecode.rb` and `research/microword-fields.txt` whose digests
the inputs table gives, which cm2's history holds. The files in the tree
can differ from them, so a re-run takes those versions from the history.

## 4. Scratch microword decoder, formation and layout digest

**Measured:** 2026-10-22, 12:53 PDT, with a load average of 7.6 to 12.7
from other work on the host.

**Purpose.** To ground the cost model of `design-microword.md` §12 before
the generator exists: what decoding one 128-bit microword into its fields
costs, what forming one section's record costs, how large the decoded
word is, and what the SHA-256 of a whole layout (65,536 microwords of 16
bytes, 1 MiB) costs.

**Sources.** Two C files written for this purpose; they are scratch
experiments, not cm2 code, and are kept in
`historical/notes/host-measurements-2026-10-22/`:

| File | Measures | SHA-256 |
|---|---|---|
| `decode-bench.c` | a hand-written stand-in for the generated decoder: the 57 fields of `research/microword-fields.txt` in table order, extracted with constant shifts, the literal fields under their LIT-VERT conditions, the defined-code tables of the eight enum fields with undefined codes, the two zero rules, the requires rule and the parity fold; and a stand-in for formation: the 13 cycle members, chip select and 4 timing members, with the INSTR and FP-instruction hooks and the inference conditions | `24cbf6825724f69d68807100efbe4a570428ea4800e8b6cb2d09e70637d80a5c` |
| `digest-bench.c` | `cm2_sha256()` over 1 MiB of pseudo-random bytes, with the default fast-path set and with none, linked against `build/default/libcm2.a` built from commit `b838d455` (`8a08625778a39d0cd86c422a754f38d827f0ace0eff4e6b91bb064e2db620697`) | `ac0f56065e7dd32f5ded09d47c74ea4874ffd1eed13bf92ad09c925cf27256aa` |

**Build and run.** `clang -std=c17 -O2 -Wall -Wextra -o decode-bench
decode-bench.c` and `clang -std=c17 -O2 -Wall -Wextra -Iinclude -o
digest-bench digest-bench.c build/default/libcm2.a`, then each program
three times. Time comes from `clock_gettime(CLOCK_MONOTONIC_RAW)` around
the loops.

**Conditions.** The decoder runs over 65,536 pseudo-random microwords
(xorshift, seed 20261022) 200 times, so most words have faults and every
literal format occurs; the formation runs over the decoded words with
pseudo-random datapath values. The arrays (1 MiB of raw words, 6.5 MiB of
decoded words) exceed the first-level cache, so the numbers include
streaming from the second-level cache. The stand-ins omit the field
metadata, the explanation text and the inference-to-registry mapping. The
output is `microword-bench-2026-10-22.txt`
(`8b7593b950350724bdc0a9dbb9679b59cb9092c878940bdccdcf860f34c95398`).

**Results**, the range of three runs:

| Workload | Result |
|---|---|
| size of the decoded word, fields in table order and the fault record | 104 bytes |
| size of one section record; of one timing record | 24 bytes; 4 bytes |
| decoding one microword | 20.0-21.4 ns |
| forming one section's records from a decoded word | 4.1-5.4 ns |
| SHA-256 of 1 MiB, default fast paths (ARMv8 SHA-2 instructions) | 0.425-0.430 ms |
| SHA-256 of 1 MiB, no fast paths | 1.94-1.96 ms |

## 5. Scratch programs for the front-panel design

**Measured:** 2026-10-23, 18:08 UTC, with load averages of 39.4, 30.4
and 22.5 from other work on the host.

**Purpose.** To ground the choices of `design-panel.md` before the panel
exists: what a strobe of the lights costs, how a local socket takes the
panel's messages when the viewer falls behind, what passing a shared
segment to a child takes, how `poll()` reports a closed pipe, how
`posix_spawn` maps a descriptor onto its own number.

**Sources.** Scratch experiments, not cm2 code, kept with their output in
`historical/notes/host-measurements-2026-10-23/`:

| File | Measures | SHA-256 |
|---|---|---|
| `accum6.c` | the receive and commit of `design-panel.md` §6.1: one `latched_at` per block of 64 lights, a multiply-add per light capped at 2^63 − 1 into staged totals, the staged latch words and cycles, then the copy back; random lit words; 4,096 or 512 lights | `ee2ae06ed28b596db7ff614793d395a96419fbd72894feeb89c0b92fa9aee801` |
| `accum.c` | the fold without staging, with a `latched_at` per light | `83a10b0da1b121d47ec3db10dd570775d53801482d088981651a39bb8c613ae3` |
| `accum2.c` | the fold without staging, with one `latched_at` per section | `19fc44be0516fab65d7f84b8a073ea5ab5c79e8c3517dbcc19e4dc34425e5205` |
| `sock2.c` | a nonblocking `AF_UNIX` stream socket pair whose reader never reads, written with messages of 4,144 bytes, at the default send buffer and at 64 KiB; a datagram and a `SOCK_SEQPACKET` pair of the same size | `06cb9fd9e7141f5ad54902f88d295eb825c91c0bc1a630c8783e802fe97bb58a` |
| `shm2.c` | `shm_open`'s close-on-exec flag, a second `ftruncate`, a child's read-only and read-write maps of an inherited segment, and `posix_spawn_file_actions_adddup2()` of a descriptor onto its own number, with and without `POSIX_SPAWN_CLOEXEC_DEFAULT` | `8a05dbde096a73837d653231d2c0f9d1ec0f7981de6e30eec8a20a08f63dff75` |
| `pollhup.c` | what `poll()` reports on a pipe's read end before and after its only writer closes, with and without unread bytes | `feed8a64d138f8056f5eafb0bb1735c04113a3ecf61e2d03be71cb3f25ed78dc` |

**Build and run.** `historical/scripts/panel-bench/run.sh SRC OUT`
(`91f3294696a4679090f8071237c5dc78392195aa82d4e2de0e1af6cbe631c536`),
with `SRC` the directory above and `OUT` a scratch directory under
`$TMPDIR`, builds each program with
`clang -std=c17 -O2 -Wall -o NAME NAME.c` and runs `accum6` five times
at 4,096 lights and five at 512, `accum` and `accum2` three times each
at 4,096, and the others once. Time comes from
`clock_gettime(CLOCK_MONOTONIC)` around 200,000 strobes. The output is
`panel-bench-2026-10-23.txt`
(`38fe44a3503dc7493dac9680d1540557fdefd36cd31fb127d476a35b6cc2937b`).

**Conditions.** The strobe kernels keep their state in the first- and
second-level caches (66 KiB at 4,096 lights); they omit the lights'
inputs, the lit-word function and the per-block calls of the real
path. The host carried other work, as the load averages show.

**Results:**

| Workload | Result |
|---|---|
| a strobe, `accum6`, 4,096 lights (median of five; range) | 1.55 µs (1.540-1.563 µs) |
| a strobe, `accum6`, 512 lights (median of five; range) | 187 ns (183-212 ns) |
| the unstaged fold, `latched_at` per light, 4,096 lights (median of three; range) | 1.50 µs (1.462-1.522 µs) |
| the unstaged fold, `latched_at` per section, 4,096 lights (median of three; range) | 0.62 µs (0.624-0.684 µs) |
| stream socket, default send buffer (8,192 bytes), from empty | 1 whole message of 4,144 bytes, then 4,048 bytes of the next, then `EAGAIN` |
| stream socket, send buffer 64 KiB, from empty | 15 whole messages, then 3,376 bytes of the 16th, then `EAGAIN` |
| a datagram of 4,144 bytes; a `SOCK_SEQPACKET` pair | `EMSGSIZE` (`net.local.dgram.maxdgram` 2,048); `EPROTONOSUPPORT` |
| `shm_open` | close-on-exec set |
| `ftruncate` to 4,096, then to 8,192 | ok, then `EINVAL` |
| a child given the segment's descriptor | maps it read-only, and read-write |
| `adddup2` of a close-on-exec descriptor onto its own number (3 to 3), default flags and `POSIX_SPAWN_CLOEXEC_DEFAULT` | closed in the child, both ways |
| `adddup2` from another number (10 to 3), `POSIX_SPAWN_CLOEXEC_DEFAULT` | open in the child |
| `poll()` on a pipe: empty, writer open; a byte, writer open; writer closed, with or without a byte | nothing; `POLLIN`; `POLLIN` and `POLLHUP` |

### 5.1 Ruby's standard library

**Measured:** 2026-10-23, 17:38 UTC.

**Purpose.** To ground what `design-panel.md` §14 and §15.1 say the
viewer may rely on in Ruby: which libraries load with `--disable-gems`,
the descriptor constructors it uses, base64 from the core, and whether
`IO::Buffer` offers ordered access.

**Sources.** `historical/scripts/panel-ruby/ruby-stdlib.rb`
(`8767c5f0df9e405c19fe7c680a8e622885ae0bb16391316c6b21dcb9016d29d0`),
which prints one line per check and touches no file and no network.

**Run.** `RUBY --disable-gems ruby-stdlib.rb`, with `RUBY` the resolved
Homebrew Ruby 4.0.7. The output is
`historical/notes/host-measurements-2026-10-23/ruby-stdlib-2026-10-23.txt`
(`4f3817ec06ab229ed1cabfa735aef34b8258c4639016386eae8592504438b707`).

**Results:**

| Check | Result |
|---|---|
| `require` of `socket`, `json`, `digest/sha2` with gems disabled | each loads |
| `require "base64"` with gems disabled | `LoadError` |
| `BasicSocket.for_fd`, `TCPServer.for_fd` | present |
| `Array#pack("m0")` of the bytes 255, 0 | `/wA=` |
| `IO::Buffer.map` | present |
| `IO::Buffer` methods whose names suggest atomic or ordered access | none |

### 5.2 Asm labels in system headers

**Measured:** 2026-10-23, 18:09 UTC.

**Purpose.** To ground the scope of the source check of
`design-panel.md` P3, which looks for `asm` statements in preprocessed
sources: whether the system headers alone put any there.

**Run.** A file of three lines, `#include <stdio.h>`,
`#include <time.h>` and `#include <pthread.h>`, and an empty `main`, run
through `clang -E` and counted with `grep -c '__asm\|asm('`.

**Results:** 30 lines, each an asm label that names a function's
symbol, such as `__asm("_" "fopen")` after the declaration of `fopen`.

## 6. The array engines in `cm2-bench`

**Measured:** 2026-10-23, between 19:30 and 21:00 UTC, with load
averages of about 65 from other work on the host (sixteen cores), so
every figure below is perturbed and the differences between fast-path
sets smaller than about 30% are noise: two runs of `array-lls` at 8,192
processors under the default set, 5 and 11 runs apart, gave 331.8 and
333.7 ns per bundle, but the default set without `array-idle-skip`,
which `array-lls` never uses, gave 442.6. The columns without
`array-idle-skip` and without `array-flip-skip` are therefore
inconclusive: they show nothing about what those fast paths save. Only
the columns with differences of ten times or more (none, without
`array-packed`, without `array-chips-alone`) say something.

**Purpose.** The Stage 1 numbers of `design-array.md` §12.4: what the
packed engine and the reference engine cost per bundle on the workloads
of that section, against budgets B1, B2 and B4 (§12.3). The reference
engine, the only engine before the packed engine, is the baseline.

**Sources.** `tools/cm2-bench.c` and the array engines as they stood in
the working tree on commit `23a7842` (the packed engine and
`cm2-bench`, then uncommitted), built by `make` (Apple clang 21.0.0, clang-2100.3.34.2,
`-std=c17 -O2 -g`, no LTO); macOS 27.0.1 (26A434), Darwin 27.0.0, arm64.

**Run.** `cm2-bench -a -p 8192` (every workload, the default set, no
fast paths and the default without each array fast path, median of five
runs, each run calibrated to about a quarter second). At 65,536
processors, where a machine needs four sections and every section takes
the same records: `cm2-bench -p 65536 -r 3`, then `-n array-idle-skip`
and `-n array-flip-skip` with `-r 3`, and `-n array-chips-alone`,
`-n array-packed` and `-F` with `-r 1 -b 1024`, since the reference
engine takes about half a millisecond per bundle there. One shard in
every run: the parallel path is not built.

**Results**, nanoseconds per bundle:

| Workload, 8,192 processors | default | none | without idle-skip | without packed | without flip-skip | without chips-alone |
|---|---|---|---|---|---|---|
| `array-lls` | 332 | 58,313 | 443 | 83,680 | 601 | 62,586 |
| `array-lils` | 554 | 94,842 | 595 | 94,529 | 664 | 67,463 |
| `array-random` | 17,712 | 102,391 | 19,827 | 104,265 | 19,548 | 83,375 |
| `array-flip` | 799 | 151,947 | 1,060 | 150,911 | 807 | 82,847 |
| `array-parity` | 7,878 | 109,805 | 7,594 | 111,297 | 8,141 | 89,616 |
| `array-clear` | 1,744 | 109,626 | 1,675 | 57,608 | 908 | 42,678 |
| `array-sections` (4 sections) | 838 | 61,863 | 847 | 62,665 | 940 | 46,748 |

| Workload, 65,536 processors, 4 sections | default | none | without idle-skip | without packed | without flip-skip | without chips-alone |
|---|---|---|---|---|---|---|
| `array-lls` | 2,068 | 453,570 | 2,050 | 458,731 | 2,379 | 449,192 |
| `array-lils` | 1,794 | 468,609 | 1,889 | 430,591 | 2,119 | 461,871 |
| `array-random` | 90,608 | 474,097 | 96,090 | 432,716 | 91,681 | 433,823 |
| `array-flip` | 2,408 | 806,873 | 2,423 | 754,435 | 2,201 | 396,821 |
| `array-parity` | 26,862 | 489,202 | 28,804 | 456,493 | 28,151 | 429,510 |
| `array-clear` | 5,567 | 519,049 | 5,606 | 453,368 | 6,008 | 506,732 |
| `array-sections` | 2,155 | 481,916 | 2,123 | 500,825 | 2,503 | 449,581 |

**Findings.**

- The packed engine runs `array-lls` at 8,192 processors about 175 times
  faster than the reference engine, at about 330 ns per bundle, more than
  five times budget B1's 60 ns. A profile of the same workload (`sample`,
  4 s) puts about a quarter of the time in decode at issue and spreads
  the rest over the STORE kernels, which the compiler vectorizes two
  words at a time, rows streamed from DRAM (the workload's 64 MiB of rows
  do not fit the caches), and the step's per-bundle bookkeeping.
- At 65,536 processors on one thread `array-lls` takes about 2.1 µs per
  bundle, against B2's 190 ns at the default shard count; the parallel
  path is not built.
- The reference engine takes about 58 µs per `array-lls` bundle at 8,192
  processors, almost three times B4's 20 µs. Without `array-chips-alone`
  the packed engine is as slow, so the cost is the step's drive and
  resolution bus by bus, chip by chip, which both share.
- `array-random` and `array-parity` take the chip-by-chip paths (READ,
  the RUG operations, the memory check of chips in parity mode) and run
  at 8 to 18 µs per bundle at 8,192 processors.

## 7. awklog on schema-shaped facts, and the state structs' sizes

**Measured:** 2026-10-25 UTC: the timing from 05:24:00 to 05:24:05 and
the sizes at 05:25, the constraint check at 05:53:31, with load averages
of 34 to 39 from other work on the host (sixteen cores). The design and
the headers measured are those of the commit that adds this section,
whose parent is `5312ad4`.

**Purpose.** To ground `design-state-schema.md` §§5.8, 6.3, 11.2, 12 and
13 before the generator exists: whether the rules of §5.8, as written,
run under the pinned awklog as §6.1 step 3 runs it, report each planted
schema mistake once at its schema line and pass a clean schema; whether
a misspelled predicate fails the run; how long the rules take at the
sizes the schema files reach and twice that; whether BWK awk, mawk and
gawk give the same rows; and how large the copies are that the cost
model's and the FEBI's restores and idle skipping's comparison make.

**Sources.** cm2's own scripts and crafted input, kept in
`research/state-schema/`, outside the build and `make check`:

| File | What it is | SHA-256 |
|---|---|---|
| `extract-rules.rb` | prints the `prolog` block of `design-state-schema.md` §5.8, the rules file | `b4abcfbfeecfa94324265f21569fe554fd7ad64fdfc691751a3b054bfa517cd3` |
| `planted-facts.dl` | facts as the reader writes them: declarations; a clean schema, the cost model's two owners and a sequencer fragment with an `unless` naming a later line, two private owners, a length field, live arrays and a transient field with its restore value; then 23 planted mistakes, at least one per constraint, at schema lines 110 to 330 | `dde4f48a9347f75885ad4d474b98b60762521b1506ceaaddb9491bdc8668decb` |
| `check-rules.rb` | the constraint and misspelling check below, holding the rows the clean part must give and, for each planted schema line, the constraint line that must report it | `dd9d8285a9411d2aa14f5648cc9b1a09367046273e564da16f19711c93b4185f` |
| `synth-facts.rb` | writes one-file facts of a given number of fields, as its header describes; the output is a function of that number alone, with no random choice | `c9b742abbaf637b61b79ba921817134485454ca4a42870fda208348bf73a04c9` |
| `time-rules.rb` | the timing run below | `5cdd058793e48d1cc47e2ab02d5316535b6b80f4a4f86bc04e95441be2281d52` |
| `state-sizes.c` | prints `sizeof` of the state structs from the tree's headers | `5ba0b154d24b0dd1102370e0b31eda8ff952656e8164dcde9e7cf9b1d1f17019` |

awklog's engine is `awklog.awk` at commit
`c0e57ed8eb476a7aa4f61de815227fc278254c81` (2026-10-24) of the author's
repository, SHA-256
`fd5b76e6b6b4b1ec7fe03b9c561c8f7e90f8476f97fdc77382c28f9cedb5b52c`, the
file design §2.2 pins. The rules the scripts ran, `extract-rules.rb`'s
output, have SHA-256
`65d532b41e25ef02d14ce6c85283edfebc38d6b5af8819d0b898cd4ea2a0d076`. The
facts `synth-facts.rb` wrote for 8, 35, 75 and 150 fields have SHA-256
`4ce508a6dd8381a2b5e93d6f4920b7304c8c4af29a4dd695fee9b4c9b0c2073f`,
`4841ec8ad411c2a7f601db0b7198a64c9854a62e56bd01d584e79f32a649f4b1`,
`93324bb9298b7cd36a98f82a8f2eddfa8ad19987ca36911f550a33ccad4567d0` and
`9f69afef28ff4173c7615144a3e92c404ad5097091ba4f5e4822f9660f9d6c2a`.

**Tools.** BWK awk 20200816 (macOS `/usr/bin/awk`); mawk 1.3.4 20260302
and GNU Awk 5.4.1, from Homebrew; Ruby 4.0.7; Apple clang 21.0.0
(clang-2100.3.34.2).

**Run.** From the tree's root, with `OUT` an empty scratch directory
outside the tree, `AWKLOG` a clone of awklog, and `MAWK` and `GAWK` the
paths of those awks:

```sh
git -C "$AWKLOG" show c0e57ed:awklog.awk > "$OUT/awklog.awk"
ruby research/state-schema/extract-rules.rb docs/design-state-schema.md \
    > "$OUT/rules.dl"
ruby research/state-schema/check-rules.rb "$OUT/awklog.awk" \
    "$OUT/rules.dl" research/state-schema/planted-facts.dl "$OUT" \
    /usr/bin/awk "$MAWK" "$GAWK"
for n in 8 35 75 150; do
	ruby research/state-schema/synth-facts.rb "$n" > "$OUT/syn$n.dl"
done
ruby research/state-schema/time-rules.rb "$OUT/awklog.awk" \
    "$OUT/rules.dl" 5 "$OUT" /usr/bin/awk "$MAWK" "$GAWK" -- \
    "$OUT/syn8.dl" "$OUT/syn35.dl" "$OUT/syn75.dl" "$OUT/syn150.dl"
cc -std=c17 -I include -I src -o "$OUT/state-sizes" \
    research/state-schema/state-sizes.c && "$OUT/state-sizes"
```

Each awklog run is the awk run directly, `AWK -f awklog.awk FACTS
RULES`, with standard input from `/dev/null` and an environment of
exactly `PATH=/usr/bin:/bin`, `LC_ALL=C`, `AWKLOG_FORMAT=tsv`,
`AWKLOG_SORT=1`, `AWKLOG_WERROR=1` and `AWKLOG_QUERY` holding the
generator's three queries, `covers(saved, Line)?`,
`covers(compared, Line)?` and `covers(reset, Line)?`, one per line.
`time-rules.rb` times each run with Ruby's monotonic clock, from the
spawn to the exit. The scripts' output is not kept; the results below
are what they printed.

**Conditions.** The synthetic facts are clean: no constraint fires. The
awks read the facts from files; the generator's spawn, reader and
emitter are not included. The host was heavily loaded, so the times are
higher than a quiet host gives.

**Results.** The constraint and misspelling check, the same under every
awk:

| Run | Result |
|---|---|
| clean part | exit 0, nothing on standard error; exactly the expected rows, three blocks of 20, 21 and 20 schema lines (the saved, compared and reset sets), separated by one empty line |
| whole file | exit 1, no query output; exactly the 23 expected violations, each planted schema line once at the constraint line expected for it, every one of the 22 constraints among them, and nothing else on standard error |
| misspelled body predicate | exit 1, no query output; `misspelled-body.dl:67:26: error: undefined predicate has_hok/2: no facts and no rules, treated as empty` |
| misspelled head | exit 1, no query output; `misspelled-head.dl:25:23: error: undefined predicate is_array/2: no facts and no rules, treated as empty` |

A violation names the constraint's line and the match's variables, as
`rules.dl:28:1: error: constraint violated: O=b, F=c1, K=power_up, Line=110`.
The two planted uses of `length=` that name a later field and an array
are both reported by the constraint at line 66.

The timing, seconds per run, the lowest and highest of five:

| Fields (owners, rules) | BWK awk | mawk | gawk | Rows: saved, compared, reset |
|---|---|---|---|---|
| 8 (2, 8) | 0.025 to 0.070 | 0.015 to 0.055 | 0.030 to 0.099 | 6, 8, 8 |
| 35 (3, 56) | 0.034 to 0.064 | 0.044 to 0.101 | 0.039 to 0.122 | 29, 35, 32 |
| 75 (5, 132) | 0.082 to 0.101 | 0.047 to 0.052 | 0.050 to 0.066 | 63, 75, 70 |
| 150 (9, 274) | 0.171 to 0.197 | 0.111 to 0.133 | 0.112 to 0.129 | 127, 150, 141 |

| Struct | `sizeof`, bytes |
|---|---|
| `cm2_timing_state_t` | 32 |
| `febi_state_t`, one unit with the Nexus | 3,160 |
| `febi_eeprom_state_t` | 2,352 |
| `nexus_state_t` | 88 |
| `febi_prov_t`, for 98 registry entries | 16 |
| `seq_core_t` | 496 |
| `seq_group_state_t` | 64 |
| `cm2_seq_lines_t` | 60 |

**Findings.**

- The rules run as written with warnings as errors: no warning on clean
  facts, which give exactly the expected rows, and every planted mistake
  fails the run, reported once with its schema line by the constraint
  written for it, each constraint firing on its own planted mistakes and
  nowhere else.
- A misspelled predicate, read or defined, fails the run with exit 1 and
  no query output.
- The three awks wrote the same bytes for every input.
- At the sizes the schema files reach, 75 fields at most, a run takes
  about a tenth of a second under the slowest awk on this loaded host;
  twice the fields take about twice as long.

## 8. Resolving the cube wires, and stand-ins for the router's work

**Measured:** 2026-10-25 UTC, from 20:06:20 to 20:06:26: three runs
back to back, with one-minute load averages of 57.90, 57.98 and 57.98
from other work on the host (sixteen cores). The program measured is
identified by its SHA-256 below and includes nothing from cm2's tree
but itself.

**Purpose.** To ground `design-router.md` §§6.1, 6.18 and 12 before the
parts exist: the CPU cost, at the largest machine of 4,096 chips, of
resolving every chip's twelve cube pins from per-chip drive words, a
chip at a time and a dimension at a time, and of rebuilding the
dimension-at-a-time method's per-chip masks of joined wires; the cost
of a rough stand-in for the router's per-chip work in one ROUTE; and
the cost of the wire output that every sending chip reads in one
latching bundle.

**Source.** `research/router/cube-bench.c`, cm2's own scratch program,
outside the build and `make check`, SHA-256
`91d6991e80241fd40f7aa62bfe1545c79169654efadf45d06451473d6d60961d`.
Its inputs are pseudo-random with a fixed seed: every chip of even index
drives all twelve pins with a random value and every other chip none, in
four sections of 1,024 chips, all clocked and in one group. The per-chip
loop is the algorithm of `design-router.md` §6.1; the dimension-at-a-time
loop gathers each dimension's far drives in one pass and ANDs them with
a precomputed mask of joined wires; the program checks that the two give
the same pins. The ROUTE stand-in runs, per chip and for each of the 12
columns, a shift of a seven-row S and H slice and, on a decision cycle,
the seven-row decision chain of `design-router.md` §6.7, then one AND
per row. It leaves out the injector, the address checker's actions, the
combiner, the ejector and parity, so the full router costs more. The
wire-output stand-in runs, for each of the 2,048 even chips, the view
of `design-router.md` §6.5 (five bytes copied, the pending field's
copies applied) and the wire rule of §6.8: per column, the mode from
the chip's last cycle, the output slice, an AND with the valved rows
reduced to one bit, complemented under release.

**Tools.** Apple clang 21.0.0 (clang-2100.3.34.2).

**Run.** With `OUT` a scratch directory outside the tree:

```sh
cc -std=c17 -O2 -g -Wall -Wextra -o "$OUT/cube-bench" \
    research/router/cube-bench.c
"$OUT/cube-bench" < /dev/null      # three times
```

Each workload line gives microseconds per call of wall time and of the
thread's CPU time (`CLOCK_THREAD_CPUTIME_ID`); the resolutions and the
wire outputs ran 20,000 calls each, the masks 1,000 and the ROUTE
stand-in 5,000.

**Results,** in µs of CPU per call, wall time in parentheses:

| Workload, 4,096 chips | Run 1 | Run 2 | Run 3 |
|---|---|---|---|
| per-chip resolution | 33.14 (33.49) | 33.27 (33.59) | 33.13 (33.33) |
| resolution a dimension at a time | 20.53 (20.71) | 20.12 (20.17) | 19.95 (20.05) |
| rebuilding the masks of joined wires | 22.53 (22.57) | 22.40 (23.06) | 22.45 (23.06) |
| router stand-in, one ROUTE | 33.26 (33.36) | 33.61 (34.20) | 32.71 (32.74) |
| wire outputs of the 2,048 sending chips, one latching bundle | 15.19 (15.28) | 15.83 (16.17) | 14.88 (14.93) |

Every run printed that the dimension-at-a-time result equals the
per-chip result, and the same checksum, 97554765.

**Findings.**

- Per-chip resolution costs about 33 µs at 4,096 chips, inside the
  40 µs that `design-router.md` §12.3 budgets for a latching bundle,
  with little margin.
- A dimension at a time costs about 20 µs, but each change of the
  clocked mask or the groups costs another 22 to 23 µs to rebuild the
  masks, so it pays only while they stay fixed over many latching
  bundles.
- The ROUTE stand-in costs about 33 µs per ROUTE.
- The sending chips' wire outputs cost about 15 µs per latching bundle,
  half the resolution's cost, on top of it.
- Wall and CPU time differ by up to 0.7 µs on this loaded host.

## 9. SPRINT and FPU costs, the host's controls, double rounding, and the image's SPRINT words

**Measured:** 2026-10-25 UTC, on a host loaded by other work (sixteen
cores):

- the cost kernels and the first control probe from 09:51:05 to
  09:51:25, with load averages of 79 to 81;
- the first double-rounding check at 16:28:06, with a load average of
  62;
- the static counts from 18:04:29 to 18:04:44, with a load average of
  50; again, with the memory-lane counts added, from 19:18:31 to
  19:18:33 (60); and a third time, with the must-be-zero counts added,
  from 19:34:44 to 19:34:46 (48);
- the control probe again, reading FPCR back, and the double-rounding
  check again, with its round-to-nearest control and its constructed
  midpoint cases, from 20:27:36 to 20:27:42, with a load average of 59;
- the static counts a fourth time, with the control-flow walk, the
  routine names and the status-transposer reads added, from 20:30:13 to
  20:30:15, with a load average of 55.

**Purpose.** To ground `design-sprint-fpu.md` and `design-fpu.md` before
the part and the models exist: the per-node costs of their cost models
and budgets (§12 of each), the part's transposer layout (§5.3) and
transfer fast paths (§6.10); how the host's floating-point controls
treat tininess and flushing, for the FPU fast path (`design-fpu.md`
§6.4, design §6); the double rounding the WTL3132 reference rests on
(`design-fpu.md` §6.3); and the static counts of SPRINT and FPU words
behind research survey §44, which the two designs cite
(`design-sprint-fpu.md` §§1.5, 6.1, 6.3 to 6.7, 6.12, 7.9;
`design-fpu.md` §§6.1, 6.2, 16.3), among them what the routines cold
boot calls can reach and which routines read the status transposer.

**Sources.** cm2's own programs, kept in `research/sprint-fpu/`, outside
the build and `make check`:

| File | What it is | SHA-256 |
|---|---|---|
| `fp-cost.c` | the cost kernels, timed for 2,048 nodes or, with `-DCOST_NODES=256`, for 256 | `4e806d159af6c9d892119b1c5726c6fefb1b5cb7a318de9a171b531941d62406` |
| `fp-cost.h` | the declarations its two halves share | `d7f3dcc49cdd0dbdef86e2035c62530de4c5f08f622919b36d318fb389e0bd7a` |
| `fp-cost-softfloat.c` | its SoftFloat half: one operation per node, the rounding mode set and the flags cleared and read around each, as an FPU wrapper calls it | `0ce24e323bef92a527ab6724aecc1645f5f7a56aa39e542c45dfaaedf15c7586` |
| `fpcr-tininess.c` | the probe of the AArch64 controls FZ, AH and FIZ, which reads FPCR back after each write | `7b2f49eea41b71e189d26774aa240b98de7669d2790a7201b1b33b9c02b3fb35` |
| `odd-rounding.c` | the double-rounding check, with its round-to-nearest control and constructed midpoint cases | `ee125a56fb34cb753e6b3f85c0d57e5970fb2c1f6ba72bc956aa474a46f1de40` |
| `sprint-words.rb` | the static counter; it prints counts, cell names and routine names, never an address or a microword | `77b051165e2cf21ae389fcc3b2a7f2ce1b3db73ae2e4b34236febd5a5dd8b6bc` |

The programs that call SoftFloat include it through cm2's
`src/fpu/softfloat_cm2.h` (SHA-256
`114362ef816bcd731aaccbdb076ca931f60c973ee8c6c0163520a79a0232b441`).
The copies run differ from those above only in comments, corrected after
the runs to name the documents and sections the programs serve:
`fp-cost.c`
`5667aeb522eba670495bc79b05499da9a6c5b658678849aa783640b3982a8d30`,
`fp-cost-softfloat.c`
`effcd24972df7aa542d5bc41e75a0d320345a6b3e24128df68c4f1bd0cd7b228`,
`fpcr-tininess.c`
`eeabcf5736e2952ebf140e4be554f5b97fca5c6f9653bd8653f9ecea4a764f64`,
`odd-rounding.c`
`241228f99fd613a53222e806cfad2318a676692ac374c5765b688f83286fc5de` and
`sprint-words.rb`
`5bacab04ff3df4363a9d3e9bddea6fcbb9494192fac03ff712ef6f2f2079c55a`. None
of the programs uses `__LINE__`, `__FILE__` or `assert()`, so a comment
changes neither the code nor the output. The cost runs of 09:51 used
still earlier copies of `fp-cost.c`
(`0b4570bb315506a5cf3b2e052cb2943787db3508736dab2e4694877d2ed53ad4`) and
`fp-cost-softfloat.c`
(`38b60f993ad0deac1f887a2188d56a5bcbd3463c00cd21252df4b369d6403e92`),
which differ from the later copies only in an AArch64 guard and in
including SoftFloat through that header, which defines the same two
macros the earlier copy defined itself. Compiled with `-S`, the earlier
and the later `fp-cost-softfloat.c` give the same assembly, so the cost
tables below stand without a new run.

The static counts read these inputs:

| Input | SHA-256 |
|---|---|
| `research/ucdecode.rb` | `dea9a63fe887a6149f8e01300e8dda83266fe517f52e9ec0baf4cb2e09843ae0` |
| `research/microword-fields.txt` | `8960962e2453c4d2bdca477eddf0944db9d21f895030ea8093c1c279cf27e3e3` |
| the 6.1.04 image, `paris-ucode.cs` from ARC611 `cm-runtime-6104/microcode-cm2/` | `d7186c7e333c176e61382ae0431af16fef73bf252ef54a3bb4ddd92df8f2e12e` |
| its symbol file, `paris-ucode.mis`, from the same directory | `92db8e6286ebc2009ff2a470c3bd4abdd14f2d2e35fa60deecdb2532e0cc607e` |
| the primary layout's listing, `ucdecode.rb`'s output | `ccbb9dd1d6860cc00dabdab2acb8f73cef36a9bf754eef84b86ee790cfea7be5` |
| the alternate layout's listing | `03e60304c3376d617b6b874d4c7d03568ec6693c2ac24899c9b32008be4be1e4` |
| `docs/cm2-manual.md` as of commit `b3ae3fd`, for the routines cold boot issues (Appendix E) | `f1098406bc97f2582e830609bc1480c6eaeb1a6eccfe0bd4ab8aa401f86f13dd` |

The earlier runs of the counter read the copy with SHA-256
`b15002e169b3e1dbc2086c177b1b9025d70c76d5c74abf5405f49113567b7c26`, the
manual as of commit `4c9371c`, whose Appendix E is byte for byte the
same.

**Tools.** Apple clang 21.0.0 (clang-2100.3.34.2); SoftFloat 3e as the
Makefile builds it (thread-local state, round to odd); Ruby 4.0.7.

**Run.** From the tree's root, with `OUT` an empty scratch directory
outside the tree and `RUNTIME` the `cm-runtime-6104` directory:

```sh
make build/default/libsoftfloat.a
cc -std=c17 -O2 -Wall -Wextra -I src -I research/sprint-fpu \
    -o "$OUT/fp-cost" research/sprint-fpu/fp-cost.c \
    research/sprint-fpu/fp-cost-softfloat.c build/default/libsoftfloat.a
cc -std=c17 -O2 -Wall -Wextra -DCOST_NODES=256 -I src \
    -I research/sprint-fpu -o "$OUT/fp-cost-256" \
    research/sprint-fpu/fp-cost.c research/sprint-fpu/fp-cost-softfloat.c \
    build/default/libsoftfloat.a
cc -std=c17 -O2 -Wall -Wextra -o "$OUT/fpcr-tininess" \
    research/sprint-fpu/fpcr-tininess.c
cc -std=c17 -O2 -Wall -Wextra -ffp-contract=off -I src \
    -o "$OUT/odd-rounding" research/sprint-fpu/odd-rounding.c \
    build/default/libsoftfloat.a
for i in 1 2 3; do "$OUT/fp-cost"; "$OUT/fp-cost-256"; done
"$OUT/fpcr-tininess"
"$OUT/odd-rounding"
for layout in primary alternate; do
	ruby research/ucdecode.rb show research/microword-fields.txt \
	    "$RUNTIME/microcode-cm2/paris-ucode.cs" "$layout" 0-65535 \
	    > "$OUT/$layout.txt"
done
ruby research/sprint-fpu/sprint-words.rb "$OUT/primary.txt" \
    "$RUNTIME/microcode-cm2/paris-ucode.mis" docs/cm2-manual.md
ruby research/sprint-fpu/sprint-words.rb "$OUT/alternate.txt"
```

Each cost kernel runs 4,000 times per trial, and a run reports the best
of five trials, timed with `clock_gettime(CLOCK_MONOTONIC_RAW)`. The
outputs are not kept; the tables give what the programs printed.

**Conditions.** The kernels' state fits the caches: at 256 nodes the
first-level cache, at 2,048 nodes the second. Operands are normal, with
exponent fields 100 to 155, so every lane lies inside the fast path's
domain (the run counted none outside). The kernels omit the step's
bookkeeping. The host was heavily loaded, with load averages of 79 to
81, so the times are higher than a quiet host gives.

**Results: costs**, nanoseconds per node, the lowest and highest of the
three runs:

| Kernel | 256 nodes | 2,048 nodes |
|---|---|---|
| SoftFloat `f32_add` | 5.59-5.92 | 5.72-6.41 |
| SoftFloat `f32_mul` | 4.00-4.03 | 4.00-4.19 |
| SoftFloat `f32_mulAdd` | 7.20-7.37 | 7.26-7.85 |
| the WTL3132 reference's shape: an add in double precision rounded to odd, then rounded to single | 11.27-12.19 | 13.41-14.67 |
| host scalar add, flags cleared and read around each | 15.16-15.52 | 15.31-16.00 |
| NEON add, four lanes, flags read once per vector | 3.86-3.90 | 3.87-4.08 |
| NEON add, four lanes, no flags | 0.068-0.069 | 0.068-0.069 |
| NEON add with the domain test and the condition flag from the value | 0.292-0.302 | 0.291-0.297 |
| a transposer's column read, reference, one plane per row | 5.64-5.85 | 10.99-13.97 |
| a whole transposer's transpose, one plane per row | 14.80-15.14 | 46.54-47.75 |
| a row written in every node, uniform pointer, one plane per row | 0.039-0.041 | 0.041-0.043 |
| a column read, reference, block-major | 5.17-5.30 | 5.38-5.47 |
| a whole transposer's transpose, block-major | 14.42-14.95 | 15.97-16.09 |
| a row written in every node, uniform pointer, block-major | 0.061-0.067 | 0.258-0.322 |

**Results: controls.** Under each setting, the product
(2^25 − 1) x 2^-151, just below 2^-126, its result and flags; a denormal
input times 4; the product's negation; and a tiny exact sum,
2^-128:

| Controls | FPCR read back | product | denormal x 4 | negated product | tiny sum |
|---|---|---|---|---|---|
| default | 0x0 | 0x00800000, underflow and inexact | 0x01000000, no input-denormal flag | 0x80800000 | 0x00200000, no underflow, exact |
| FZ | 0x1000000 | 0x00000000, underflow | 0x00000000, input denormal | 0x80000000 | 0x00000000, underflow |
| FZ and AH | 0x1000002 | 0x00800000, inexact, no underflow | 0x01000000, input denormal | 0x80800000 | 0x00000000, underflow and inexact |
| FZ, AH and FIZ | 0x1000003 | 0x00800000, inexact | 0x00000000, no input-denormal flag | 0x80800000 | 0x00000000, underflow and inexact |
| AH | 0x2 | 0x00800000, inexact, no underflow | 0x01000000, input denormal | 0x80800000 | 0x00200000, no underflow, exact |

FPCR held 0 when the probe started, in both runs. The second run, the
first to read FPCR back, printed every result as the first did (SHA-256
of its output
`cb7e823b7fd59db23e9bc2fd0c6da95933d6191451814a8c119423110eb67f80`).

**Results: double rounding.** Twenty million random cases of each
operation, operands normal; a case is compared when the host's correctly
rounded single result is normal. Each compared case is computed twice in
double precision, rounded to odd as the WTL3132 reference does and, as a
control, rounded to nearest even, and then rounded to single:

| Operation | Compared | Different, rounded to odd | Different, rounded to nearest |
|---|---|---|---|
| add | 19,999,422 | 0 | 0 |
| multiply | 17,496,810 | 0 | 0 |
| fused multiply-add | 18,725,846 | 0 | 7 |

The first run, without the control, compared the same cases and found no
difference. The constructed set puts the exact multiply-add result less
than half a double-precision ulp from a single-precision midpoint
without lying on it, from 24-bit significands whose product is
2^47 + T with 0 < |T| < 2^18; half of its cases are built so that the
round-to-nearest intermediate lands on the midpoint and then rounds to
the wrong neighbor:

| Constructed multiply-add cases | Different, rounded to odd | Different, rounded to nearest | of the cases built to differ, differing | SoftFloat `f32_mulAdd` against the host |
|---|---|---|---|---|
| 730,304 | 0 | 365,152 | 365,152 of 365,152 | 0 differ |

SHA-256 of the check's output:
`f63fe30144a9baac7b29615066215540e2e266ae95426d91a1bc041b187fbc5f`.

**Results: static counts**, as the counter printed them:

| Count | Primary layout | Alternate layout |
|---|---|---|
| SPRINT words: SOP, LBL, LBH, SPRINT-RUG, ISOP; SPRINT-OP 6 and 7 | 9,819, 295, 300, 702, 196; 0 and 0 | 12,783, 188, 190, 438, 200; 0 and 0 |
| SPRINT words taking INSTR from the Y bus | 265 | 205 |
| literal SOPs | 9,817 | 12,781 |
| with an idle memory-bus transfer; an idle float-bus transfer; both idle | 3,653; 3,538; 1,407 | 4,412; 4,288; 1,475 |
| with unused bit 9 set | 0 | 0 |
| naming the status transposer on the float bus (all with a chip LOADB) | 10 | 10 |
| with a pointer control on the bypass or the condition register | 70 | 70 |
| stopping at decode by `design-sprint-fpu.md` §6.1's rules; by the part of them a two-phase reading leaves (two writes of one storage element, or two different controls reaching one pointer) | 0; 0 | 0; 0 |
| literal SOPs and ISOPs reading the status transposer onto the memory bus | 94 | 73 |
| with equal controls reaching one pointer | 0 | 64 |
| writing the bypass from one bus while reading it onto the other | 958 | 3,201 |
| writing a transposer from memory while reading its companion onto the float bus | 320 | 272 |
| in a cell of the 1987 chart [VAS87 p. 28], both-idle SOPs apart | 958: FB read and MB write of the bypass 690, FB write and MB read of the bypass 268 | 3,265: the same pairs 2,329 and 872, FB write of TA with MB read of TC 64 |
| in a cell of the table in `basic-sop-uc.lisp`'s header, both-idle SOPs apart | 1,278 | 3,537 |
| SPRINT words with a chip LOADA or LOADB, an SOP driving the memory lanes in each | 23 | 23 |
| SPRINT words meeting the chips on the memory lanes, literal INSTR: SPRINT drives them while the chips run LOADA, LOADB or RUG-NEWS; SPRINT latches them while the chips STORE | 73: 9, 14, 8; 42 | 73: 9, 14, 8; 42 |
| of these, with INSTR<15>, the chips' PMODE bit, set | 0 | 0 |
| of these, setting INSTR bits their chip operation requires to be 0; with a write enable | 73; 73 | 73; 73 |
| array words with a literal INSTR setting bits their chip operation requires to be 0 (`design-array.md` §5.2) | 73 | 73 |
| SPRINT words with a chip operation and INSTR from the Y bus | 0 | 0 |
| routines holding a word where SPRINT drives the lanes a LOADA, a LOADB or a RUG-NEWS reads; where SPRINT latches a STORE | 3, 5, 1; 8 | not counted |
| their names: for LOADA, three CMIS cube-swap routines; for LOADB, five cube-swap routines; for RUG-NEWS, `BWD-DO-PETIT-CYCLE`; for STORE, four CMIS cube-swap routines, `SPRINT-DELIVERY-PHASE-1-PHASE-2-NO-COMBINING`, `SPRINT-DELIVERY-PHASE-4-OVERWRITE`, `SPRINT-QUEUE-AREF32-INDEX-PROCESSOR` and `SPRINT-QUEUE-INDEX-PROCESSOR` | as printed | not counted |
| routines holding a memory-bus read of the status transposer: 22 `CMIS-FPU-MRTS-` routines, 42 `OCMI::WTL3132-` routines, `MB-READ-STATUS` and `MB-READ-TS-N`; such words outside any routine's range | 66; 0 | not counted |
| ISOP words with a CM operation | 0 | 0 |
| literal ISOPs; with EVEN-ODD 1; in a cell of the 1987 chart | 194; 194; 34 | 198; 198; 38 |
| address-adjacent SPRINT word pairs whose first word can continue to the second, literal INSTR | 8,581 | 9,931 |
| of these: an MB write of a transposer, then an MB read of it; then an FB read of it | 5; 0 | 5; 0 |
| an MB write of the bypass, then an MB read of it; an FB write, then an FB read | 51; 0 | 56; 4 |
| an MB write of the condition register, then an FB transfer of a transposer | 1 | 1 |
| a SPRINT-RUG write, then an SOP or ISOP; an SOP or ISOP, then a SPRINT-RUG write of register 4 | 0; 1 | 0; 1 |
| literal FPU statics by FUNC (bits 8:4), code:count | 0:2 1:23 2:20 3:42 5:8 6:1 7:37 8:3 9:4 10:4 11:206 20:2 24:2 25:2 26:2 31:60 | 0:32 1:12 2:8 3:18 5:2 7:10 8:3 11:55 16:3 20:2 24:2 25:2 26:2 31:200 |
| routines holding an ISOP word | 105 | not counted |
| routines cold boot issues and the two Paris routines of research survey §34, found in the symbol file; of them holding an ISOP word | 79 of 79; 0 | not counted |
| SPRINT words in ROUTER-INIT-CODE | 0 | not counted |
| SPRINT words in the dispatch routine, the dispatch cycles and the dispatch table | 0 | not counted |
| the walk from the first addresses of those 79 routines: starts; words reached; of them in the routines' own ranges, of their words; elsewhere | 79; 1,086; 1,056 of 1,056; 30, all in `WAIT-FOR-IFIFO-TIMING` | not counted |
| words reached whose next address comes from the dispatch register; from the counter register; branch addresses outside the layout | 0; 0; 0 | not counted |
| ISOP words reached | 0 | not counted |
| SPRINT words reached; of them taking INSTR from the Y bus: LBL, LBH, SPRINT-RUG, any other | 211; 14: 7, 5, 2, 0 | not counted |
| routines holding the two SPRINT-RUG words that take INSTR from the Y bus | `SPRINT-READ-RUG-TO-MEMORY-INTERNAL`, `SPRINT-WRITE-RUG-INTERNAL` | not counted |
| literal SOPs reached; of them meeting a decode-time stop | 178; 0 | not counted |

The adjacent-pair counts follow address order and the sequencer
instruction's fall-through, as the counter's header describes: a pair
joined by a jump is not seen, and a conditional fall-through counts as
possible. They are a static approximation, not an execution count. The
earlier runs printed every other line as the last did: the first runs,
before the memory-lane counts (SHA-256 of their outputs, the same in two
runs:
`092390248d92cb5595ef6a107bbc3bf592c6cc1b1d79723afb9accca6def8902`
primary,
`4a1001127717e68979ef5864f3e75b98a46da88200c43b9dccc694cc439e6e74`
alternate), the second, before the must-be-zero counts
(`22d9dad9e0e0f024175f6ec44fada2992553843e0ae222216c332c83670b5b65`
primary,
`058f0c48b1c421e5be13a037783e71729f9d5849a95196cf2e45362f49015239`
alternate), and the third, before the walk, the routine names and the
status-transposer reads
(`26f204244618b2144ca92fd84abe41f21219fc6a2478f5446a37ba0bb8a3551b`
primary,
`4e6b5e0ab0d79762bc63cfee007c46fac0cdbd9ad5c6c83add2a8d1da1e648c7`
alternate). The last run's outputs:
`c47f0d7823b00a38c0f795bd482f2064e530c62e201971d9154e9504fd618042`
primary,
`0042b98df20172058a1dcc5dfb136819dbcd8815fe98cefedb21faca9969b6cc`
alternate.

The walk follows the sequencer's control flow from each routine's first
address, where the dispatch table's jump enters it: the next address
unless the instruction cannot continue, the branch address of a branch
or call whose condition is not constantly false, and the word after a
call, taken as the callee's return. It does not enter the dispatch
routine and table, which it counts apart, nor trap handlers.

**Findings.**

- The domain kernel costs about 0.3 ns per node, a twentieth of a
  SoftFloat call and a thirteenth of a NEON add that reads the flag
  register once per vector. The WTL3132 reference's shape costs about
  twice a SoftFloat add.
- Block-major transposers keep a whole-transposer transpose at 14 to 16
  ns per node at both sizes; one plane per row costs three times that at
  2,048 nodes, where its rows lie 8 KiB apart. A block-major column read
  on the reference path costs about a third of a whole transpose.
- Under its default controls the host judges tininess before rounding:
  the product that rounds up to 2^-126 raises underflow. AH moves the
  judgement after rounding; FZ flushes that product to a zero of its
  sign, and flushes denormal inputs unless AH is set; FIZ flushes inputs.
  FPCR reads back as written, so the primary host implements AH and FIZ.
- Rounding to odd in double precision, then to nearest even in single,
  matched the correctly rounded single result in every compared random
  case of add, multiply and fused multiply-add, and in every constructed
  midpoint case. Rounding the double-precision step to nearest instead
  changed no add and no multiply, but changed 7 of the random
  multiply-adds and every constructed case built to show it: only the
  multiply-add told the two intermediate roundings apart, so only the
  multiply-add cases test the round-to-odd step.
- No literal SOP or ISOP of either layout meets one of
  `design-sprint-fpu.md` §6.1's decode-time stops; the three kinds of
  charted pair the 1991 code uses,
  and the adjacent pairs, are the counts `design-sprint-fpu.md` cites.
- SPRINT and the chips meet on the memory lanes in 73 literal words of
  each layout: in 31 the chips load what SPRINT drives, by LOADA, LOADB
  or RUG-NEWS, and in 42 SPRINT latches what a chip STORE drives. None
  sets the chips' PMODE bit, so the chips run all 73 in ECC mode
  unless their Parity-p bit is set. The eight RUG-NEWS words lie in one
  routine of the primary layout, `BWD-DO-PETIT-CYCLE`. The 73 are
  exactly the array words whose literal INSTR sets bits their chip
  operation requires to be 0, and every one has a write enable.
- Through branches and calls, the routines cold boot issues and the two
  Paris routines reach 1,086 words: every word of their own ranges and
  30 of one helper routine. None is an ISOP word, no literal SOP among
  them meets a decode-time stop, and none takes its next address from
  the dispatch or counter register, so the walk is complete for those
  starts; the path from a FIFO call to a routine holds no SPRINT word.
  Of the 211 SPRINT words reached, 14 take INSTR from the Y bus: 12 LBL
  and LBH words, whose INSTR is the data they load, and 2 SPRINT-RUG
  words whose register and direction come from the Y bus. What the walk
  does not check is what depends on run-time values: those two words'
  registers and values, and register contents in general; trap
  handlers; and any routine cold boot calls other than those Appendix E
  lists.
- Of the routines that read the status transposer onto the memory bus,
  those that test status bits read slices 0 to 4 at most: the Paris
  WTL3132 routines read slices 0 to 2 [ARC61 tape 2, cm-optional
  `paris/hardware/fp/wtl3132/f6101/wtl3132-vp-macros.lisp`], and the
  WTL3164 status collection for divides and compares reads slices 0 to
  4 [`cmis/uc/f6101/mi-w64-pipes.lisp`]. Slices 5 to 12 are read only by
  routines that copy the status transposer to memory: `MB-READ-STATUS`
  copies slices 0 to 15 [`paris/hardware/sprint/f6100/basic-sop-uc.lisp`,
  `mb-read-device-macro`], and `MB-READ-TS-N` copies slices 0 to 12 for
  time sharing's save, whose restore writes them back
  [`paris/hardware/sprint/f6100/transposer-utils.lisp`,
  `save-transposers-to-memory`; `transposer-utils-uc.lisp`,
  `mb-read-ts-n`]. The 22 `CMIS-FPU-MRTS-` routines move
  whichever slice the status pointer selects, as the IMP code that calls
  them leaves it [`cmis/uc/f6101/mi-sprint.lisp`]; which slices compiled
  IMP code reads is not visible in the microcode. The 1991 float
  verifier's check of all 13 slices is commented out
  [`verifiers/float/f6103/paris-float-tests.lisp`].

### 9.1 Re-run with the corrected counter and double-rounding check

**Measured:** 2026-10-26 UTC, from 04:57:33 to 04:58:01, on the same
host, OS and tools as section 9, with load averages of 51 to 53.

**Purpose.** An outside review found faults in two of section 9's
programs. `sprint-words.rb` stopped SOPs by a stricter rule than
`design-sprint-fpu.md` §6.1 and never tested two of its stops, lacked
one cell of the 1987 chart, counted from listings and walks it had not
checked for completeness, and took the end of the dispatch area from a
constant in its code. `odd-rounding.c` exited 0 whenever rounding to odd
never differed, even when its controls showed that the check could not
have failed. Both were corrected and run again; research survey §44.1
says what the corrected counts establish.

**Sources.** The programs, in `research/sprint-fpu/`:

| File | What it is | SHA-256 |
|---|---|---|
| `odd-rounding.c` | the double-rounding check of section 9; it also exits 1, naming the control on standard error, when an operation has no compared case, when the add or multiply control differs, or when the constructed set is empty or rounding to nearest does not differ in exactly the cases built to make it differ | `bcab97aefe236e2d3d3b712444b883d7e1ecd8afcb26c264364218643abeaa73` |
| `sprint-words.rb` | the static counter, corrected (research survey §44.1) | `60e9d04e5d443ab70fd7023cf7633989623507a1e4f5105195fa5169cefdef8c` |
| `test-sprint-words.rb` | the counter's checks on synthetic input, with the bounded runner of `research/test-support.rb` (`d2d1ca885fb404ba833b5076c38fc861a26c8860b22366862422dffdbd900d67`) | `36e69de9df47b1e9b02ff0cce9c42354c019e8c90b01e18d36bb7d75afe6fed6` |

The inputs are section 9's, with the same SHA-256, among them the
manual as of commit `b3ae3fd`; the two listings decoded again are byte
for byte section 9's.

**Run.** From the tree's root, with `OUT` a new empty scratch directory
outside the tree and `RUNTIME` as in section 9:

```sh
make build/default/libsoftfloat.a
cc -std=c17 -O2 -Wall -Wextra -ffp-contract=off -I src \
    -o "$OUT/odd-rounding" research/sprint-fpu/odd-rounding.c \
    build/default/libsoftfloat.a
"$OUT/odd-rounding"
ruby research/sprint-fpu/test-sprint-words.rb
for layout in primary alternate; do
	ruby research/ucdecode.rb show research/microword-fields.txt \
	    "$RUNTIME/microcode-cm2/paris-ucode.cs" "$layout" 0-65535 \
	    > "$OUT/$layout.txt"
done
ruby research/sprint-fpu/sprint-words.rb "$OUT/primary.txt" \
    "$RUNTIME/microcode-cm2/paris-ucode.mis" docs/cm2-manual.md
ruby research/sprint-fpu/sprint-words.rb "$OUT/alternate.txt"
```

Every program exited 0 and wrote nothing to standard error.

**Results: double rounding.** The output is byte for byte section 9's
(SHA-256
`f63fe30144a9baac7b29615066215540e2e266ae95426d91a1bc041b187fbc5f`).
Three copies, each edited to break one control, exit 1 with the
matching diagnostic: one whose constructed cases round the control to
odd, one whose bound on |T| is 0, which leaves the constructed set
empty, and one whose random control compares with the host's result
with its low bit flipped. Section 9's copy with the first edit exits 0.

**Results: synthetic checks.** All 48 checks of `test-sprint-words.rb`
pass (SHA-256 of its output
`7bfcab7761abd5abdc4071a9109f9366fd3e5ba11853e0c6915e53ec6b1b6390`).
Section 9's counter fails the inputs of its program checks: it counted
a listing that lacked an address, printed the counts of a walk that
reached an unmapped address with every edge count 0, and found no stop
in an SOP naming transposer D.

**Results: static counts.** These rows are new or replace section 9's
rows on the decode-time stops, the dispatch area and the walk's edges;
every other count of section 9's table repeats:

| Count | Primary layout | Alternate layout |
|---|---|---|
| listed words; unmapped addresses (every address listed once) | 60,812; 4,724 | 63,342; 2,194 |
| literal SOPs stopping at decode by `design-sprint-fpu.md` §6.1 on version 2; on version 1 | 0; 1,034 | 0; 1,235 |
| of these on version 1, by cause: pointer control 3; naming transposer D; two writes of one storage element; two different controls on one pointer | 0; 1,034; 0; 0 | 0; 1,235; 0; 0 |
| literal ISOPs stopping at decode on version 2; on version 1 | 0; 0 | 0; 0 |
| literal SPRINT-RUG words naming registers 10 to 15 | 0 | 0 |
| routines holding a literal SOP naming transposer D; of them with TD in their names | 344; 344 | not counted |
| SPRINT words below the symbol file's initial code location, the dispatch routine and table | 0 | not counted |
| the walk from the first addresses of the 7 symbol-file entries named DISPATCH, the dispatch routine and cycles: words reached; words branching through the dispatch register; other edges it cannot follow; SPRINT words reached | 400; 6; 0; 0 | not counted |
| the walk from the 79 called routines: edges it cannot follow, unmapped addresses included | 0 | not counted |
| literal SOPs that walk reaches meeting a decode-time stop on version 2; on version 1 | 0; 2, both in `MB-WRITE-TD` | not counted |

The chart counts are section 9's with the faint cell transcribed, since
no literal SOP falls in it. SHA-256 of the outputs:
`5c8e33cb20d3f98aed2f7c11713e0e209e2b0516e233f893eab666da020add9f`
primary,
`5f9546ea0729c474d5a72710d32d1cd6bb35924875263cc64cdd695917148ddf`
alternate.

**Findings.**

- On the decode-time stops this run supersedes section 9's. On version
  2 no literal SOP or ISOP of either layout meets one, as before. On
  version 1 every literal SOP naming transposer D does, 1,034 in the
  primary layout and 1,235 in the alternate, all in routines named for
  transposer D, and so do 2 of the 178 the cold-boot walk reaches, in
  `MB-WRITE-TD`, which cold boot issues only on a four-transposer
  SPRINT (manual §16.4).
- Every address of both layouts is accounted for, and both walks are
  complete. The path from a FIFO call to a routine, counted now with
  the dispatch cycles and the routines they call, holds no SPRINT word.
- The double-rounding check now fails unless its controls fail where
  they were built to, and they do.

### 9.2 The static counts with the companion-D stop

**Measured:** 2026-10-26 UTC, from 14:07:53 to 14:08:49, on the same
host and OS as section 9, with load averages of 46 to 49.

**Purpose.** `design-sprint-fpu.md` §6.1 gained a decode-time stop:
on version 1, an FB write of transposer B, whose companion is the
absent transposer D, stops naming `sprint-companion-d`. Section 9.1's
counter did not know the rule, so the count behind §1.5's claim, that
on version 1 only two literal SOPs the cold-boot walk reaches stop, was
re-measured with it.

**Sources.** The programs, in `research/sprint-fpu/`:

| File | What it is | SHA-256 |
|---|---|---|
| `sprint-words.rb` | section 9.1's counter with the companion-D stop among its causes, and a count, with their names, of the routines holding a literal SOP that writes transposer B from the float bus | `007c00a3cf646d0bff137218bf8bc29ff121531defb7d3d809d87ed1af21ff6a` |
| `test-sprint-words.rb` | its checks, with three cases more: an FB write of transposer B, which stops on version 1 only; an FB read of it and an FB write of transposer A, which stop on neither | `effceab0881386eb5aa4b9b806c6271e290e534f94be9d3f7e26aebeb625d610` |

The bounded runner `research/test-support.rb` is section 9.1's. The
inputs are section 9's, with the same SHA-256, the manual taken from
commit `b3ae3fd`; the two listings decoded again are byte for byte
section 9's.

**Tools.** Ruby 4.0.7 (2026-09-15 revision 229531a6cf, arm64-darwin27).

**Run.** As section 9.1's run of the counter, from the tree's root,
with `OUT` a new empty scratch directory outside the tree and `RUNTIME`
as in section 9:

```sh
git show b3ae3fd:docs/cm2-manual.md > "$OUT/manual.md"
ruby research/sprint-fpu/test-sprint-words.rb
for layout in primary alternate; do
	ruby research/ucdecode.rb show research/microword-fields.txt \
	    "$RUNTIME/microcode-cm2/paris-ucode.cs" "$layout" 0-65535 \
	    > "$OUT/$layout.txt"
done
ruby research/sprint-fpu/sprint-words.rb "$OUT/primary.txt" \
    "$RUNTIME/microcode-cm2/paris-ucode.mis" "$OUT/manual.md"
ruby research/sprint-fpu/sprint-words.rb "$OUT/alternate.txt"
```

Every program exited 0 and wrote nothing to standard error.

**Results: synthetic checks.** All 51 checks pass (SHA-256 of the
output
`892f733d5eb0e5f80903f5aa2317c0a35c523fedf8052c743357ae9b1bd06ff4`).
A copy without the rule fails the first of the three new cases.

**Results: static counts.** These rows replace section 9.1's rows on
the decode-time stops; every other count of sections 9 and 9.1 repeats:

| Count | Primary layout | Alternate layout |
|---|---|---|
| literal SOPs stopping at decode by `design-sprint-fpu.md` §6.1 on version 2; on version 1 | 0; 1,206 | 0; 1,514 |
| of these on version 1, by cause: pointer control 3; naming transposer D; an FB write of transposer B; two writes of one storage element; two different controls on one pointer | 0; 1,034; 172; 0; 0 | 0; 1,235; 279; 0; 0 |
| literal ISOPs stopping at decode on version 2; on version 1 | 0; 0 | 0; 0 |
| routines holding a literal SOP that writes transposer B from the float bus | 38: 34 CMIS FPU routines named for that write, `FB-WRITE-TB`, `MB-WRITE-TA-FB-WRITE-TB`, `SPRINT-QUEUE-INDEX-PROCESSOR`, `SPRINT-SHARED-QUEUE-INDEX-PROCESSOR`; none outside a routine | not counted |
| literal SOPs the walk from the 79 called routines reaches meeting a decode-time stop on version 2; on version 1 | 0; 2, both in `MB-WRITE-TD` | not counted |

No SOP both names transposer D and writes transposer B from the float
bus, so the causes add up to the totals. SHA-256 of the outputs:
`c360386f5263de3a6b6399006dcab49038c82872612a10e55613334da0301007`
primary,
`8a51d5e3b2f2cae134fddacd84560346aa1ede7baf0c6a6cca065d1cf9d465aa`
alternate.

**Findings.**

- The cold-boot walk's count stands: with the companion-D stop, the
  178 literal SOPs it reaches meet no decode-time stop on version 2
  and two on version 1, both in `MB-WRITE-TD` and both for naming
  transposer D. None of the reached SOPs writes transposer B from the
  float bus.
- Outside the walk, the stop is not rare: on version 1, 172 literal
  SOPs of the primary layout and 279 of the alternate write transposer
  B from the float bus and stop. They lie in 38 routines, among them
  the CMIS floating-point routines that write that transposer from the
  float bus and two queue routines, `SPRINT-QUEUE-INDEX-PROCESSOR` and
  its shared form, so a version-1 machine that ran them would stop
  there. Whether the 1991 software
  issues them on a three-transposer SPRINT is not measured here.

## 10. Ruby's process control, signals and digests for the launcher

**Measured:** 2026-10-26 UTC: every probe twice, from the files in the
tree, whose digests the table gives, at 12:46:51 to 12:46:56 and at
12:46:56 to 12:47:01, each run in fresh scratch directories and with the
environment reduced to `HOME`, `LANG`, `PATH` and `TMPDIR`. One-minute
load averages were 44.9 to 45.7 from other work on the host (sixteen
cores). Both runs of each probe printed the same findings; the times
they report differ by a few milliseconds.

**Purpose.** To ground `design-frontend.md` §§1.4, 5.4, 5.5, 5.9, 6.8,
7.1, 10.5, 10.6, 11.2, 12.2 and 13 and `design-snapshot.md` §§6.8, 10,
11.2, 12 and 14 before the Ruby launcher exists: what a child started by
`Process.spawn` inherits (descriptors, signal mask and dispositions,
process group, environment), also when Ruby itself starts with a signal
blocked; what an ignored SIGCHLD inherited by Ruby does to waiting for a
child, and to the children Ruby starts; whether a Ruby signal handler's
work ends an `IO.select` wait; the throughput of Ruby's two SHA-256
implementations; `F_FULLFSYNC` from Ruby on a file and on a directory;
whether Ruby's `openssl` extension reproduces the tag vectors of
`design-snapshot.md` §11.2; what a write to a channel whose reader has
gone does to a Ruby process and its children's SIGPIPE; how many bytes a
socket pair holds while nobody reads it; how `JSON.parse`'s
`max_nesting` bounds the depth it parses; whether a session's `flock`
lock outlives a launcher killed while a child it spawned holds the
lock's descriptor; whether `IO#console_mode` restores a terminal left in
raw mode; and whether `Process.spawn` hands a command given as the pair
`[path, argv0]` to a shell.

**Sources.** cm2's own scratch programs in `research/launcher/`,
outside the build and `make check`:

| File | Measures | SHA-256 |
|---|---|---|
| `fdprobe.c` | the other probes' child: as `fdprobe report LABEL`, its open descriptors 0 to 255, whether it leads its process group, its blocked signals, every signal whose disposition is not the default, its environment; as `fdprobe hold LABEL`, the same, then a sleep of at most 60 s holding what it inherited; with `FDPROBE_ARGS` in its environment, its whole argument vector; as `fdprobe ignore-chld PROGRAM ...`, starts PROGRAM with SIGCHLD ignored; as `fdprobe block-term PROGRAM ...`, adds SIGTERM to its blocked signals and starts PROGRAM with `execv` | `ebc0f2ce2549f98ef0100180c4673aa5ca268dd9b472a2accc2209aa9cce99e5` |
| `spawnprobe.rb` | whether a SIGTERM it sends itself reaches its handler within 1 s; `fdprobe` spawned with `close_others` true and false, `pgroup: true`, `unsetenv_others: true` and a map of a socket pair's end and a locked file onto descriptors 3 and 4, from a parent that holds handlers for INT, TERM, HUP, QUIT and USR1 and a descriptor without close-on-exec; the close-on-exec flag of both ends of a `UNIXSocket.pair`; `flock`; the three labelled HMAC-SHA-256 tags; `OpenSSL.fixed_length_secure_compare`; `SecureRandom.random_bytes`; run under `fdprobe ignore-chld`, the same children, which it cannot reap and so waits out; run under `fdprobe block-term`, the same, with Ruby started with SIGTERM blocked | `75924e0572cb15e50ca3b8ff2ee971b1fc0830eb3af8eda933e194a01f3de415` |
| `chldprobe.rb` | run under `fdprobe ignore-chld`: the disposition Ruby inherits, `Process.waitpid2` with it, and after `Signal.trap("CHLD", "SYSTEM_DEFAULT")` | `911709bd8084a7deeb7fb199ba1d9ffc35f2dde9398ec24cb6a5e1d001aa232a` |
| `launcherprobe.rb` | the time an `IO.select` with a 2 s timeout takes to return when a SIGUSR1 handler that only appends to a queue runs 0.2 s into it, and when a SIGUSR1 or a SIGQUIT handler also writes a byte to a pipe in the select's set; 256 MiB hashed in 1 MiB blocks held in memory by `Digest::SHA256` and by `OpenSSL::Digest`; `IO#fcntl(51)`, `F_FULLFSYNC` in the macOS SDK's `sys/fcntl.h`, on a regular file | `14408b677f2f4bc88bc56ad7e66f95a2cc0c2762b451f218f73d758b2967ea94` |
| `dirsyncprobe.rb` | a directory opened with `File.open` and flushed with `IO#fcntl(51)` and `IO#fsync` | `e787045fd854adcc1151d64f7f995a01b1e3b01302993119586170c5da79f94e` |
| `jsonprobe.rb` | `JSON.parse` with `max_nesting: 64` on arrays nested 63 to 66 and 100 deep, the innermost empty or holding a number; a string holding `\u0000` | `3c14edfb0f711358aeaa4a329d6cdc2feebe53fe337c591873ef2f4f2a9ce8b8` |
| `pipeprobe.rb` | a write of 64 KiB to a pipe whose reader has closed and to a socket pair whose peer has closed; the bytes that 1 KiB nonblocking writes put into a socket pair nobody reads before a write would block, the writing end's `SO_SNDBUF` and the reading end's `SO_RCVBUF`; the dispositions of `fdprobe` spawned with Ruby's own SIGPIPE handling in place, and again after `Signal.trap("PIPE", "IGNORE")` | `17cab31d3fc2fbe37d0236f2396c09e99462ddfaa8074e6fa182ec7c40c77c2d` |
| `lockprobe.rb` | a forked launcher that takes an exclusive `flock` without waiting on a fresh file and spawns `fdprobe hold` with `close_others: true`, `pgroup: true` and the lock mapped onto descriptor 4, or, as the control, without the lock; the probe's own exclusive `flock` without waiting, from a fresh open, while both live, after it has sent the launcher SIGKILL and reaped it, and after it has sent the child SIGKILL and seen it gone | `a9d16af883a2b7df051b8a990f7df725a2d2cd23d2cd72ee94a80916da2d55ea` |
| `consoleprobe.rb` | the slave side of a pseudo-terminal from `PTY.open`, read as `IO#echo?` and `stty -g`: at the start; after `IO#console_mode=` of the mode `IO#console_mode` saved, with no change before it; after `IO#raw!`, and after `stty raw -echo` run with the terminal as its standard input, each followed by that restore and by a line typed on the master side and read | `27ae76e2171185382a9204aea8e504e4af50d703d4f4064547f60286ba6fda64` |
| `spawnformprobe.rb` | `Process.spawn` of `fdprobe` with `FDPROBE_ARGS`, given as the pair `[path, argv0]` with one argument holding shell metacharacters, with no argument and metacharacters in argv0, and with a path holding a space and `;echo INJECTED`; the lone strings `echo a; echo b`, `echo $0` and that path | `4f8eb8beb74fc7833e37efe3cb051f8806fbc83f9c347d927f6db40e70ba8144` |

**Tools.** Homebrew Ruby 4.0.7 with its `openssl` extension 4.0.2 on
OpenSSL 4.0.3 (29 September 2026), `json` 2.18.0 and `io-console`
0.8.2; Apple clang 21.0.0 (clang-2100.3.34.2) for `fdprobe`; macOS's
`/bin/stty` and `sysctl`. Ruby 3.2, the floor `design-frontend.md` §13
names, is not measured: installing Homebrew's `ruby@3.2` (3.2.11) would
also have replaced the host's shared `openssl@3` 3.6.3 with 3.5.9.

**Run.** From the tree's root, with `OUT` a fresh scratch directory
outside the tree holding the empty directories `s1` to `s6`, and
`date -u` and `uptime` recorded before and after each run:

```sh
cc -std=c17 -O2 -Wall -o "$OUT/fdprobe" research/launcher/fdprobe.c
ruby research/launcher/spawnprobe.rb "$OUT/fdprobe" "$OUT/s1"
"$OUT/fdprobe" ignore-chld "$(command -v ruby)" research/launcher/chldprobe.rb
"$OUT/fdprobe" ignore-chld "$(command -v ruby)" \
    research/launcher/spawnprobe.rb "$OUT/fdprobe" "$OUT/s2"
ruby research/launcher/launcherprobe.rb "$OUT/s3"
ruby research/launcher/dirsyncprobe.rb "$OUT/s3"
ruby research/launcher/pipeprobe.rb "$OUT/fdprobe"
ruby research/launcher/jsonprobe.rb
ruby research/launcher/lockprobe.rb "$OUT/fdprobe" "$OUT/s4"
ruby research/launcher/consoleprobe.rb
ruby research/launcher/spawnformprobe.rb "$OUT/fdprobe" "$OUT/s5"
"$OUT/fdprobe" block-term "$OUT/fdprobe" report direct
"$OUT/fdprobe" block-term "$(command -v ruby)" \
    research/launcher/spawnprobe.rb "$OUT/fdprobe" "$OUT/s6"
sysctl net.local.stream.sendspace net.local.stream.recvspace
```

**Results:**

| Check | Result |
|---|---|
| a child spawned with `close_others: true`: open descriptors | 0, 1, 2, 3 and 4: the standard ones and the two mapped |
| the same with `close_others: false` | 0 to 4 and the parent's descriptor without close-on-exec |
| the child's process group, blocked signals, dispositions not the default, environment | its own group, which it leads; none; none, although the parent held handlers for SIGINT, SIGTERM, SIGHUP, SIGQUIT and SIGUSR1; exactly the two variables given |
| a SIGTERM that `spawnprobe.rb` sends itself | reaches its handler within 1 s |
| `fdprobe block-term` starting `fdprobe report` directly: its blocked signals | SIGTERM |
| `spawnprobe.rb` started by `fdprobe block-term`: a SIGTERM it sends itself; its children's blocked signals, with `close_others` true and false | reaches its handler within 1 s; none, both times |
| `UNIXSocket.pair`: close-on-exec on each end | set on both |
| `flock` exclusive without waiting, on a fresh file | 0 |
| HMAC-SHA-256 under key bytes 0x00 to 0x1f of `cm2 snapshot`, NUL, `abc`; of `cm2 image manifest`, NUL, `abc`; of `abc` | `732cf3e6...951c7c86`, `d61a3f42...4fc83ed2`, `f0133729...b14e1e47`: the tags `design-snapshot.md` §11.2 records from the `openssl` command |
| `OpenSSL.fixed_length_secure_compare` | present; true for equal 32-byte strings |
| `SecureRandom.random_bytes(32)` | 32 bytes |
| Ruby started with SIGCHLD ignored: the disposition it reports | `IGNORE` |
| `Process.waitpid2` on a child it spawned, with that disposition | `Errno::ECHILD` |
| a child Ruby spawns with that disposition | starts with SIGCHLD ignored; `Process.waitpid2` on it fails with `Errno::ECHILD` |
| after `Signal.trap("CHLD", "SYSTEM_DEFAULT")`: `Process.waitpid2` | the child's status |
| `IO.select` with a 2 s timeout, SIGUSR1 at 0.2 s, handler appends to a queue | returns after 2.001 to 2.005 s with nothing ready; the queue holds the signal |
| the same, a SIGUSR1 or a SIGQUIT handler that also writes a byte to a pipe in the select's set | returns after 0.205 to 0.210 s with the pipe ready, either signal; the queue holds the signal |
| `Digest::SHA256`, `OpenSSL::Digest` SHA-256, 256 MiB | 0.090 to 0.092 s each, 2,770 to 2,838 MiB/s |
| `IO#fcntl(51)` on a regular file; on a directory; `IO#fsync` on a directory | 0; 0; 0 |
| a write to a pipe whose reader has closed; to a socket pair whose peer has closed | `Errno::EPIPE` both times; the process lives |
| a socket pair that nobody reads: the bytes 1 KiB nonblocking writes put into it before a write would block; the writing end's `SO_SNDBUF` and the reading end's `SO_RCVBUF` | 8,192; 8,192 and 8,192 |
| `sysctl net.local.stream.sendspace net.local.stream.recvspace` | 8192 and 8192 |
| `Signal.trap("PIPE", "IGNORE")`: the handler it reports replacing | `nil`, Ruby's own |
| a child's dispositions, with Ruby's SIGPIPE handling and after trapping SIGPIPE to `IGNORE` | the default for every signal, SIGPIPE included, both times |
| `JSON.parse(text, max_nesting: 64)`, `json` 2.18.0 | parsed: arrays nested up to 64 deep, and 65 deep with the innermost empty; `JSON::NestingError` ("nesting of 65 is too deep"): 65 deep holding a number, and 66 and 100 deep either way |
| a JSON string holding `\u0000` | parsed, a Ruby string holding the byte 0 |
| the launcher's exclusive `flock` without waiting; the open descriptors of its child, spawned with the lock mapped onto descriptor 4 and, as the control, without it | 0 both times; 0, 1, 2 and 4, and 0, 1 and 2 |
| the probe's exclusive `flock` without waiting, from a fresh open: launcher and child alive; launcher sent SIGKILL and reaped, child alive; child sent SIGKILL and gone, 0.001 to 0.002 s later | `false`; `false`; 0 |
| the same with the control's child | `false`; 0; 0 |
| a pseudo-terminal's slave at the start: `IO#echo?`; what `IO#console_mode` returns | true; an `IO::ConsoleMode` |
| `IO#console_mode=` of that mode with no change before it: `stty -g` | as at the start |
| after `IO#raw!`; after `stty raw -echo` from another process | `IO#echo?` false, and `stty -g` changed in `iflag` (2b02 to 801), `lflag` (5cb to 41) and `oflag` (3 to 2), both times |
| after each, `IO#console_mode=` of the mode saved at the start | `IO#echo?` true; `stty -g` as at the start but for `lflag` 200005cb, which adds PENDIN (0x20000000) |
| then a line typed on the master side and read from the slave | the line read; `stty -g` as at the start |
| `Process.spawn` of `[path, argv0]` and one argument, `a;echo INJECTED` or `$(echo X)`: the child's argument vector | argv0, then the argument as given |
| `[path, argv0]` with no argument, argv0 `argv0;echo INJECTED` | argv0 alone, as given |
| `[path, argv0]`, the path ending in `fd probe;echo INJECTED` | the program at that path runs, with argv0 alone |
| the lone string `echo a; echo b`; the lone string `echo $0` | `a` and `b` on two lines; `sh` |
| the lone string naming the path that ends in `fd probe;echo INJECTED` | `INJECTED`: the text after the semicolon ran as a command |

**Findings.**

- `Process.spawn` with `close_others: true`, `pgroup: true`,
  `unsetenv_others: true` and an explicit descriptor map gives a child
  exactly the mapped descriptors, an empty signal mask, default
  dispositions for the signals the parent handles, SIGQUIT among them,
  a process group of its own and exactly the environment given. Without
  `close_others` a descriptor that lacks close-on-exec leaks into the
  child. `UNIXSocket.pair` sets close-on-exec on both ends.
- A blocked signal that Ruby inherits does not stay blocked. `execv`
  keeps the mask, as `fdprobe report` started directly by
  `fdprobe block-term` shows, so Ruby started that way begins with
  SIGTERM blocked; yet a SIGTERM it sends itself reaches its handler,
  and the children it spawns have no signal blocked. *Inference:* Ruby
  empties the mask it inherits when it starts, and its children inherit
  that empty mask; the probe cannot tell this from Ruby emptying each
  child's mask before the child's `execve`.
- An ignored SIGCHLD that Ruby inherits makes `Process.waitpid2` fail
  with `ECHILD`, and it passes to every child Ruby spawns; resetting it
  to the system default first restores both.
- A Ruby signal handler runs during `IO.select` without ending the
  wait: Ruby runs the handler and resumes the select. A handler that
  writes to a pipe in the select's set ends the wait at once, for
  SIGQUIT as for SIGUSR1.
- Ruby's SHA-256 runs at 2,770 to 2,838 MiB/s on this host, either
  implementation, so hashing a 2 GiB image takes about 0.7 s.
- Ruby reaches `F_FULLFSYNC` through `IO#fcntl(51)` on files and
  directories.
- A Ruby process does not die of SIGPIPE: a write whose reader has gone
  raises `Errno::EPIPE`. Its children start with SIGPIPE at the default,
  even when the Ruby program has trapped it to `IGNORE`.
- A socket pair that nobody reads takes 8,192 bytes before a write
  would block, not the sum of its two buffers. The writing end reports
  8,192 for `SO_SNDBUF` and the reading end 8,192 for `SO_RCVBUF`, equal
  to `net.local.stream.sendspace` and `net.local.stream.recvspace`.
- `JSON.parse` with `max_nesting: 64` refuses any input that nests 65
  containers that hold a value, before it descends further, so the
  depth it parses is bounded by the option; an empty container at the
  65th level is not counted.
- Ruby's `openssl` extension reproduces the labelled tag vectors that
  OpenSSL's command computed.
- An `flock` lock belongs to the open file. A lock that a launcher took
  survives the launcher's SIGKILL while a child it spawned holds the
  file as descriptor 4, mapped by `Process.spawn` with
  `close_others: true`, and is free once that child has gone. A child
  spawned without the descriptor does not hold the lock: it is free as
  soon as the launcher has been reaped. `File#flock` with `LOCK_NB`
  answers `false` for a lock held elsewhere, which Ruby's documentation
  of `File#flock` gives as its answer where the call would block.
- `IO#console_mode` saves a terminal's mode, and `IO#console_mode=`
  restores it whether this process made the terminal raw (`IO#raw!`) or
  another process did (`stty raw -echo`): echo returns at once, and
  `stty -g` reads as at the start once a line has been read. Until that
  read, `lflag` also holds PENDIN, a state bit ("retype pending input"
  in `<sys/termios.h>`), which the restores from raw mode leave set and
  a restore with no change before it does not.
- `Process.spawn` with the pair `[path, argv0]` hands nothing to a
  shell, with one argument or with none: an argument or an argv0
  holding `;`, `$(...)` or a space reaches the child as given, a path
  holding a space and a semicolon runs the program it names, and the
  child's `argv[0]` is argv0. A lone string that holds metacharacters
  goes to a shell whose `$0` is `sh`: `echo a; echo b` printed two
  lines, and the path above, given as a lone string, ran the command
  after its semicolon.
- Only Ruby 4.0.7 was measured; the Ruby 3.2 floor of
  `design-frontend.md` §13 is not measured.

## 11. Flushes during a paired snapshot's copy

**Measured:** 2026-10-26 UTC: the probe twice, from the file in the
tree, whose digest the table gives, at 14:09:57 to 14:10:18 and at
14:10:18 to 14:10:30, each run in a fresh scratch directory under
`$TMPDIR`, on the host's internal SSD (APFS), in the shell's own
environment. One-minute load averages were 47.5 to 49.5 from other work
on the host (sixteen cores).

**Purpose.** To ground `design-snapshot.md` §§6.3 (*The copy and the
loop*) and 12 and `design-frontend.md` §6.8: what it costs a paired
snapshot's copy to flush the staged file durably after every 256 MiB,
how long the final flush takes with and without such flushes, and what
the copy's look at the control channel after each piece costs.

**Sources.** cm2's own scratch program in `research/launcher/`, outside
the build and `make check`:

| File | Measures | SHA-256 |
|---|---|---|
| `flushprobe.rb` | 2,867 MiB, about 2.8 GiB, copied in pieces of 1 MiB from a 256 MiB file of bytes from `Random.new(1)`, read again from its start as needed, each piece hashed with `Digest::SHA256` and written to a fresh file, with `IO#fcntl(51)`, `F_FULLFSYNC`, after every 256 MiB, after every 64 MiB, or only at the end, and always once at the end; 100,000 calls of `IO.select` with a zero timeout on one end of a `UNIXSocket.pair` that holds nothing | `21db09ca2658f1e24d19aabb6604d0555f8b58ad2317af2bd3779579404f387b` |

**Tools.** Homebrew Ruby 4.0.7, as in section 10.

**Run.** From the tree's root, with `OUT` a fresh scratch directory
outside the tree holding the empty directories `r1` and `r2`, and
`date -u` and `uptime` recorded before and after each run:

```sh
ruby research/launcher/flushprobe.rb "$OUT/r1"
ruby research/launcher/flushprobe.rb "$OUT/r2"
```

**Results,** the two runs' values:

| Check | Result |
|---|---|
| the copy with one flush, at the end: the whole copy; the final flush | 1.871 and 2.037 s; 9.6 and 7.4 ms |
| a flush after every 256 MiB: the whole copy; its 11 flushes before the end, together and the longest; the final flush | 1.884 and 1.915 s; 0.088 and 0.081 s, 13.1 and 8.7 ms; 6.4 and 7.9 ms |
| a flush after every 64 MiB: the whole copy; its 44 flushes before the end, together and the longest; the final flush | 2.215 and 2.194 s; 0.336 and 0.349 s, 11.3 and 16.8 ms; 6.4 and 6.7 ms |
| `IO.select` with a zero timeout on an empty socket pair | 1.04 and 1.03 µs a call |
| the scratch directories after each run | empty |

**Findings.**

- On this host the final flush of a 2.8 GiB copy takes 6 to 10 ms,
  whether or not the copy flushed before: the copy's writes reach the
  disk as the copy goes, and little is left for the last flush. The
  probe does not show how much a host with a larger write cache, or a
  slower disk, leaves for it.
- A flush after every 256 MiB costs 7 to 8 ms on average and at most 13
  ms, 0.08 to 0.09 s for 2.8 GiB, less than the 0.17 s by which the two
  copies with one flush differ. A flush after every 64 MiB costs 0.34 to
  0.35 s for 2.8 GiB.
- A look at a socket pair with a zero-timeout `IO.select` costs about 1
  µs, 3 ms for the 2,867 pieces of a 2.8 GiB copy.

## 12. Ruby facts for the front-panel viewer's start

**Measured:** 2026-10-26 UTC, 20:17:22, one run of the probe from the
file in the tree, whose digest the table gives, in the shell's own
environment. One-minute load averages were about 86 from other work on
the host (sixteen cores); nothing below is a time.

**Purpose.** To ground `design-panel.md` §§6.8, 6.9, 14 and 17: the
libraries the viewer and the launcher load under `--disable-gems`, the
report pipe's descriptors, the viewer's listening socket and its
checks of its descriptors, the source of the token's bytes, and the
interpreter the launcher starts the viewer with.

**Sources.** cm2's own scratch program in `research/launcher/`, outside
the build and `make check`:

| File | Checks | SHA-256 |
|---|---|---|
| `viewerprobe.rb` | `RbConfig.ruby` and its real path; for each of `socket`, `json`, `digest/sha2`, `securerandom`, `fcntl`, `rbconfig` and `base64`, whether `require` succeeds in an interpreter started with `--disable-gems` through `Process.spawn` and an argument vector; close-on-exec on both ends of `IO.pipe`, `File::Stat#pipe?` and the access mode of the write end; `TCPServer.new("127.0.0.1", 0)`, its `#addr`, a second bind of the same port and its close-on-exec flag; `BasicSocket.for_fd` on one end of a `UNIXSocket.pair` and its `SO_TYPE`; the form of `SecureRandom.hex(16)`, the source location of `SecureRandom.gen_random`, the SHA-256 of that file and its lines that name `urandom` | `2fc0bfd3230b4b627cd62ecba535cdec4856d263b697904927f6073c6f66df23` |

**Tools.** Homebrew Ruby 4.0.7, as in section 10.

**Run.** From the tree's root:

```sh
ruby research/launcher/viewerprobe.rb
```

**Results:**

| Check | Result |
|---|---|
| `RbConfig.ruby`, and its real path | `~/homebrew/Cellar/ruby/4.0.7_1/bin/ruby`, with the home directory written `~`; the same |
| `require` under `--disable-gems` | `socket`, `json`, `digest/sha2`, `securerandom`, `fcntl` and `rbconfig` load; `base64` fails |
| `IO.pipe`: close-on-exec on the read end and the write end | true, true |
| `IO.pipe` write end: `File::Stat#pipe?`; access mode `O_WRONLY` | true; true |
| `TCPServer.new("127.0.0.1", 0)#addr` | `["AF_INET", 64662, "127.0.0.1", "127.0.0.1"]`: the port the system chose |
| a second `TCPServer.new` on that port | `Errno::EADDRINUSE` |
| the listening socket's close-on-exec | true |
| `BasicSocket.for_fd` on a socket pair's end: `SO_TYPE` | `SOCK_STREAM` |
| `SecureRandom.hex(16)` | 32 lowercase hexadecimal digits |
| `SecureRandom.gen_random` | `lib/ruby/4.0.0/securerandom.rb` line 70, a file of SHA-256 `2a99f878e3cf2d92b88dad1512c9c86272ca8679af9a8a1d5790f7c37a9d40a4`, whose lines 70 to 84 define `gen_random_urandom` over `Random.urandom` and make it `gen_random` once `Random.urandom(1)` succeeds |

**Findings.**

- Every library the viewer and the launcher's viewer module load is
  available under `--disable-gems` on this host; `base64` is not, as
  section 5.1 found.
- Ruby sets close-on-exec on both ends of a pipe and on a listening TCP
  socket, as it does on socket pairs (section 10), so neither leaks into
  a child the launcher spawns unless the spawn maps it.
- A listening socket on port 0 reports the port the system chose through
  `#addr`, and a second bind of that port is refused.
- `SecureRandom` takes its bytes from `Random.urandom`, the operating
  system's random source, in Ruby 4.0.7.

**Re-measured:** 2026-10-26 UTC, 22:54:33 to 22:54:43, one run of the
probe from the tree's root, as above, after the probe gained the
project's script header (`# frozen_string_literal: true` and the SPDX
line) and nothing else; its SHA-256 is then
`3a14f2523c0ab03cc6584d89f047069428e1ed4df9aed66f86d4c0c8b754698e`.
Ruby 4.0.7, as above. One-minute load averages were about 90 from other
work on the host. Every check gave the result the table above records,
except the port the system chose for port 0, 61352 in this run, which
differs from run to run.

## 13. qemu-img and the JSON names of a backing chain

**Measured:** 2026-10-27 UTC, at 04:47:25 and 04:47:27, two runs of the
probe from the file in the tree, whose digest the table gives, each in a
fresh scratch directory under `/tmp` with standard input closed. The
one-minute load average was about 74 from other work on the host
(sixteen cores); nothing below is a time. Both runs printed the same
findings, apart from the scratch directory's name and qemu-io's
throughput line.

**Purpose.** To ground `design-frontend.md` §§7.1 and 10.6: whether
`qemu-img convert` copies a backing chain given as one JSON name of
nested qcow2 nodes, each naming its file, the last's backing null, into
a standalone image; whether a qcow2 node's `data-file` option can keep
QEMU from opening the external data file a header names; and whether
`qemu-img` reads chain files named `/dev/fd/N`, descriptors it inherits.

**Sources.** cm2's own scratch program in `research/launcher/`, outside
the build and `make check`:

| File | Checks | SHA-256 |
|---|---|---|
| `qcowchainprobe.rb` | builds a three-level qcow2 chain (the top names its backing file by an absolute path, the middle by `../b/base.qcow2`, each level holding its own 64 KiB pattern), an image with an external data file and a plain image; converts the chain as nested JSON nodes and compares the copy with it; converts the data-file image with `"data-file": null`, reads the copy back for the data file's pattern, then converts again with the data file moved away; converts the plain image with `data-file` set to a node; converts the chain with each file named `/dev/fd/N` and compares | `c21e146907742a8de6d4420fee70c89a5203866af21e234d6df431c31e84d973` |

**Tools.** Homebrew Ruby 4.0.7, as in section 10; the cm2-qemu
installation's `qemu-img` 11.1.2 (SHA-256
`19708e998a714347d204ac020a994d626504892f3bcbae858b9e66e46b0dab21`) and
Homebrew's `qemu-io` 11.1.2.

**Run.** From the tree's root, with SCRATCH an empty directory:

```sh
ruby research/launcher/qcowchainprobe.rb QEMU_IMG QEMU_IO SCRATCH
```

**Results:**

| Check | Result |
|---|---|
| convert the chain as nested JSON nodes | exit 0 |
| `qemu-img compare` of the chain and the copy | exit 0, "Images are identical." |
| the copy's backing-name offset and size | 0 and 0 |
| convert the data-file image with `"data-file": null` | exit 0 |
| the copy read for the data file's 64 KiB pattern | it holds it |
| the same with the data file moved away | exit 1, "Could not open" the data file's path |
| convert a plain image with `data-file` set to a node | exit 1, "'data-file' can only be set for images with an external data file" |
| convert the chain with each file named `/dev/fd/N` | exit 0 |
| `qemu-img compare` of the chain and that copy | exit 0, "Images are identical." |

**Findings.**

- `qemu-img` copies a chain given as nested qcow2 nodes, each with its
  file and its backing, into one image that holds every level's data
  and names no backing file.
- `"data-file": null` does not stop the open of the data file a header
  names: QEMU falls back to the header's name, and the copy holds the
  data file's contents. Setting `data-file` on an image without one is
  refused. No value of the option keeps a data file out while accepting
  images without one; QEMU 11.1.2's `qcow2_do_open` in `block/qcow2.c`
  reads the same way.
- On macOS `qemu-img` opens a file named `/dev/fd/N` through a
  descriptor it inherits, and the copy is the same.

### 13.1 Decoys at the header-named paths

**Measured:** 2026-10-27 UTC, at 06:36:36 and 06:36:37, two runs of the
probe from the file in the tree, whose digest the table gives, each in a
fresh scratch directory under `/tmp` with standard input closed, on the
same host, OS, Ruby and `qemu-img` as section 13. The one-minute load
average was 26.6 just after the runs, from other work on the host
(sixteen cores); nothing below is a time. Both runs printed the same
findings, apart from the scratch directory's name and qemu-io's
throughput line.

**Purpose.** Section 13 showed that `qemu-img convert` copies a chain
given as nested nodes, by path and by `/dev/fd/N`, but not that it
leaves the backing names the headers hold unresolved, nor that it reads
the descriptors' files when the paths have changed since they were
opened. `design-frontend.md` §§7.1 and 10.6 rest on both.

**Sources.** Section 13's probe, extended by a fifth step; steps 1 to 4
are unchanged:

| File | Checks | SHA-256 |
|---|---|---|
| `research/launcher/qcowchainprobe.rb` | steps 1 to 4 of section 13; then, with step 4's descriptors still open, moves the three files of the chain away and creates decoys, qcow2 images each holding its own 192 KiB pattern from offset 0, at the middle's absolute path (the name the top's header holds), at the base's path, `b/base.qcow2`, which the middle's header names by the relative name `../b/base.qcow2` (the middle decoy names it the same way), and at the top's own path; converts the chain through the descriptors as in step 4 and compares the copy with step 1's; as a control, converts the top alone through its descriptor, a qcow2 node without a `backing` member, so its backing comes from its header, and compares that copy with step 1's; then sets the decoys' mode to 0000 and does both again (step 5b) | `202617160f0620046dad5e3ce4aaaf5f6b4b2f4c65fecd27642fd13eeb616941` |

**Tools.** Homebrew Ruby 4.0.7; the cm2-qemu installation's `qemu-img`
11.1.2 (SHA-256
`19708e998a714347d204ac020a994d626504892f3bcbae858b9e66e46b0dab21`, the
binary of section 13); Homebrew's `qemu-io` 11.1.2 (SHA-256
`e75250882d950101d2412f7cc87b4b5231f19c50903a0266730a57311c30eb94`),
which writes the patterns; macOS 27.0.1 (build 26A434).

**Run.** As section 13's.

**Results** (step 1 found its copy identical to the real chain, so a
copy identical to step 1's holds the real chain's contents):

| Check | Result |
|---|---|
| steps 1 to 4 | as section 13 |
| 5: convert the chain by `/dev/fd/N`, decoys at its paths | exit 0 |
| 5: `qemu-img compare` of that copy and step 1's | exit 0, "Images are identical." |
| 5: control, the top by `/dev/fd/N` with its header's backing | exit 0 |
| 5: `qemu-img compare` of the control's copy and step 1's | exit 1, "Content mismatch at offset 0!" |
| 5b: convert the chain by `/dev/fd/N`, the decoys mode 0000 | exit 0 |
| 5b: `qemu-img compare` of that copy and step 1's | exit 0, "Images are identical." |
| 5b: control, as in step 5 | exit 1, "Could not open backing file: Could not open" the middle's absolute path, "Permission denied" |

**Findings.**

- Given the chain as nested qcow2 nodes, each with its file and its
  backing and the last's backing null, `qemu-img convert` opens no
  backing name a header holds. The top's header names the middle by an
  absolute path, where step 5b put an unreadable decoy: the convert by
  descriptor succeeds, so it never tried that name, while the control,
  whose backing comes from the top's header, fails on it. The middle's
  header names the base by the relative `../b/base.qcow2`. In the
  convert by descriptor QEMU would resolve that name against the name
  it opened the middle by, `/dev/fd/N`, not against the decoy's
  directory, so the decoy at `b/base.qcow2` does not test it; only the
  control's decoy middle, opened by its path, reaches that decoy. The
  name so resolved, `/dev/fd/../b/base.qcow2`, names no file
  (*inference*: the open was never made), so an attempt to open it
  would have failed the convert too, and the convert's success shows
  that the relative name was not opened either. QEMU 11.1.2's `block.c`
  reads the same way: a `backing` of null sets `BDRV_O_NO_BACKING`
  (lines 4116-4128), under which the backing file is not opened (lines
  4202-4203).
- With the files named `/dev/fd/N`, `qemu-img` reads the files behind
  the descriptors, not what the paths name when it runs: with the real
  files moved away and decoys at all three paths, the copy holds the
  real chain's contents, while the control, which reaches the decoys
  by the header's name, does not.

## 14. vme-remote's BYE past the next yield

**Measured:** 2026-10-27 UTC, 05:49:11 to 05:50:19: five runs of one
cm2-qemu test, one after another, from the cm2-qemu checkout, whose
files the table identifies. The one-minute load average was about 32
from other work on the host (sixteen cores), so the times below say
little about the test's cost.

**Purpose.** To ground `design-frontend.md` §11.5 (test
`remote-bye-bound`) and §6.4 (*BYE*): how often a QEMU that counts
instructions exits with its virtual clock past vme-remote's next
yield's time, the case in which vme-remote caps BYE's clock at that
time (`vme-remote.rst` *BYE*). The yield timer runs only between guest
instructions, so the clock can pass the yield's time by less than one
instruction before the yield goes out, and QEMU can exit in between.

**Sources.** cm2-qemu, the patch repository for QEMU 11.1.2, at commit
`4553d6952179c3f1bf5e1af8b46c2368fe699410`, and the QEMU it builds:

| File | Role | SHA-256 |
|---|---|---|
| `tests/remote_tests.rb` | holds test `remote-bye-bound`: 40 rounds, each a QEMU run with `-icount shift=10,sleep=off,align=off` and the trace event `vme_remote_bye_capped`, against the harness's own server of the protocol; each round waits for a number of YIELD frames drawn from 1 to 300, sends `quit` on the monitor, checks QEMU's exit status, that the last frame is BYE and that every frame keeps the peer's bounds, BYE's included, and counts the round as capped if QEMU's log holds the trace event | `6cf9e01a463cff8fa2712fb5ea58e0cdefdc2f4bf3833e26d5f95233308879c0` |
| `tests/run-tests.rb` | the runner, which prints each test's result and wall time | `47f66d5b3dbd5cd917274cd3683f291a57588e7d09f21b49059026c692604ebf` |
| `tests/lib/qemu_run.rb` | starts QEMU with an argument vector and reads its monitor and log | `435b2467b506967e598f48f7f1f7ad12ee70ac8c90e58bc7c6f99e6a886a745d` |
| `tests/lib/felink.rb` | the harness's server of the vme-remote protocol, which checks every frame | `d12100f483d8ec78aa60e320477b6b9af2e5cf88df4d5d3efb6cf070d20ef337` |
| `tests/lib/testing.rb` | the test registry and checks | `ee30752d8836a2775293abe3042581b83ea7e578061f7c31245620f24c3cf871` |
| `tests/lib/sparc_code.rb` | SPARC code the tests assemble | `db74000979988b1d4e2bc7c14e16dbfc36a6275f420a26ccc28267455ee40c92` |
| `qemu-system-sparc` in the installation `build.sh` made from that commit | QEMU 11.1.2 with cm2-qemu's patches; its vme-remote caps BYE at the next yield's time, raises it to the floor, and records the cap with `vme_remote_bye_capped` | `9245bfaa17591fc67d771c0b745a2c0add1edd0865995999963934d2535f0425` |

**Tools.** Homebrew Ruby 4.0.7, as in section 10.

**Run.** From the cm2-qemu checkout, with `QEMU` the installed
`qemu-system-sparc` above, five times:

```sh
ruby tests/run-tests.rb -q "$QEMU" remote-bye-bound
```

**Results:**

| Run | Rounds whose BYE was capped | Result | Wall time |
|---|---|---|---|
| 1 | 35 of 40 | PASS | 2.9 s |
| 2 | 37 of 40 | PASS | 2.6 s |
| 3 | 34 of 40 | PASS | 2.8 s |
| 4 | 32 of 40 | PASS | 4.3 s |
| 5 | 31 of 40 | PASS | 8.0 s |

**Findings.**

- At shift 10, QEMU's clock had passed the next yield's time when it
  exited in 169 of the 200 rounds, 31 to 37 of each run's 40. In each of
  those rounds, a BYE that carried the clock unchanged would have lain
  more than one quantum after the last reply, outside the bounds the
  server checks (`vme-remote.rst` *BYE*); the capped BYE kept them in
  all 200.
- A device without the cap therefore fails the test in practically
  every run. As an estimate from these counts, taking the rounds as
  independent: 31 of 200 rounds needed no cap, and the chance that all
  40 rounds of a run need none is about 0.155^40, below 10^-32. The
  commit message of `4553d69` reports that the test failed in each of
  four runs against the uncapped device; that result was not re-measured
  here.
- These runs measured shift 10 only, the shift the test runs at; the
  share at other shifts is not measured.

## 15. The size of the front panel's model description

**Measured:** 2026-10-28 UTC, 05:15:03, one run of the probe from the
file in the tree, whose digest the table gives, at cm2 commit `d8db79a`.
Nothing below is a time.

**Purpose.** To ground `design-panel.md` §§5.5 and 12.2: how large the
viewer's `model.json` is, in its format 1, for each machine the
configuration accepts, against the 300,000-byte bound the viewer's test
checks.

**Sources.** cm2's own scratch program in `research/launcher/`, outside
the build and `make check`, which loads the viewer's
`tools/panel/lib/cm2panel/layout.rb` as committed at `d8db79a`:

| File | Checks | SHA-256 |
|---|---|---|
| `modelsizeprobe.rb` | for HELLOs of a CM-2 with 8,192, 16,384, 32,768 and 65,536 processors and the sequencer counts the configuration accepts, the chip kind `eunuch` and a 64-digit configuration hash, the size of `JSON.generate(Layout.model_document(hello))`, which is how the viewer serves `model.json` | `f62501898b79936a07c97759502138a20a0761272b1a2b9f1680f5e81090cda6` |

**Tools.** Homebrew Ruby 4.0.7, as in section 10.

**Run.** From the tree's root:

```sh
ruby --disable-gems research/launcher/modelsizeprobe.rb
```

**Results:**

| Processors | Sequencers | Bytes |
|---|---|---|
| 8,192 | 1 | 143,703 |
| 16,384 | 1 | 155,506 |
| 16,384 | 2 | 155,505 |
| 32,768 | 2 | 180,082 |
| 32,768 | 4 | 180,081 |
| 65,536 | 4 | 229,235 |

**Findings.**

- The largest document, at 65,536 processors, is 229,235 bytes, 77% of
  the bound; most of it is the 4,096 entries of `lights` and `dark`, so
  the size depends on the machine's lights, not on its sequencers, which
  change only the sections' numbers.
- These are sizes of format 1. A format that adds the cabinet's parts
  and the studio adds what those tables hold, independent of the
  machine.

## 16. Drains of the run-ahead queue at host accesses

**Measured:** 2026-10-29 UTC: two runs of `cm2-bench`, begun at
14:18:42 and 14:19:02, which overlapped, at cm2 commit `fd17b56`. The
1-, 5- and 15-minute load averages were 15.9, 45.8 and 31.5 when the
first run began. The results used are counts of slots, bundles and
drains and their ratios; the times `cm2-bench` also prints were taken
on that loaded host with two runs at once, are not used and are left
out.

**Purpose.** To ground `design-array.md` §§12.1 and 15 and
`design-sequencer.md` §12: how often the array's bundle queue drains at
host accesses, on a gang and on one sequencer, with the recorder of
that commit, which drains the queue before every entry. Section 16.1
tells apart the accesses that drain and measures a recorder that drains
only for a trace.

**Sources.**

| File | Role | SHA-256 |
|---|---|---|
| the 6.1.04 image, `paris-ucode.cs` from ARC611 `cm-runtime-6104/microcode-cm2/` | the booted machines' microcode | `d7186c7e333c176e61382ae0431af16fef73bf252ef54a3bb4ddd92df8f2e12e` |
| its symbol file, `paris-ucode.mis`, from the same directory | `cm2-bench`'s names for the memory clear | `92db8e6286ebc2009ff2a470c3bd4abdd14f2d2e35fa60deecdb2532e0cc607e` |

**Tools.** Apple clang 21.0.0 (clang-2100.3.34.2). cm2 built by its
Makefile's default variant, `-O2 -g`.

**Run.** From the tree's root, with `$UC` the image's directory, each
command under `nice -n 10` and Homebrew's `gtimeout`:

```sh
make build/default/bin/cm2-bench
build/default/bin/cm2-bench -g 2 -r 1 -i "$UC/paris-ucode.cs" \
    -s "$UC/paris-ucode.mis" seq-runahead-depth
build/default/bin/cm2-bench -r 1 -i "$UC/paris-ucode.cs" \
    -s "$UC/paris-ucode.mis" seq-runahead-depth
```

`cm2-bench`'s booted machines have 8,192 processors on one sequencer,
or 32,768 on a gang of two with `-g 2`, booted from the image and run
with every fast path but `seq-idle-skip`, on one shard.
`seq-runahead-depth` runs each stream with run-ahead on and in lockstep
and counts the slots and the array's drains, a drain being one that
executes at least one bundle (`design-array.md` §9.3). Every slot issues
a bundle. Between runs of 100 µs of modeled time, the copy loop's host
pops every word the output FIFO holds and pushes 256 words when the
input FIFO is empty; the memory clear's host issues CLEAR-CM-MEMORY
again whenever the previous one has answered, which takes about 4,540
slots (`tools/cm2-bench.c`).

**Results.** `cm2-bench -g 2`, 32,768 processors on two sequencers:

| Stream | Mode | Slots | Bundles a drain | Drains per 100 slots |
|---|---|---|---|---|
| dispatch-wait | run-ahead | 319,274 | 4,093.3 | 0.02 |
| dispatch-wait | lockstep | 317,924 | 1.0 | 100.00 |
| copy-loop | run-ahead | 367,874 | 675.0 | 0.15 |
| copy-loop | lockstep | 312,524 | 1.0 | 100.00 |
| memory-clear | run-ahead | 240,513 | 2,269.0 | 0.04 |
| memory-clear | lockstep | 235,976 | 1.0 | 100.00 |

`cm2-bench`, 8,192 processors on one sequencer:

| Stream | Mode | Slots | Bundles a drain | Drains per 100 slots |
|---|---|---|---|---|
| dispatch-wait | run-ahead | 497,474 | 4,077.7 | 0.02 |
| dispatch-wait | lockstep | 486,674 | 1.0 | 100.00 |
| copy-loop | run-ahead | 462,374 | 4,091.8 | 0.02 |
| copy-loop | lockstep | 453,600 | 1.0 | 100.00 |
| memory-clear | run-ahead | 428,538 | 4,081.3 | 0.02 |
| memory-clear | lockstep | 409,895 | 1.0 | 100.00 |

Each run-ahead count includes the terminal drain: `cm2-bench` reads the
counters after the runs through a view, whose observation executes the
bundles still queued (`seq_array_counters()` in `tools/cm2-bench.c`).
In lockstep nothing is queued then, so that drain executes nothing and
is not counted.

**Findings.**

- On the gang the copy loop drained every 675.0 bundles, once per host
  turn, a turn of 100 µs running 675 slots (section 16.1); on one
  sequencer it drained only when the queue filled, 4,096 bundles a
  drain, and 4,091.8 is the average with the terminal drain of the
  bundles still queued at the final read.
- Every answered pop of a gang records `nexus-gang-read`
  (`design-partitions.md` §6.3), and the recorder drained before it
  wrote the entry, so the gang's drain per turn is that recorder's
  (inference: whatever else a turn records finds the queue already
  empty, so it cannot add a drain; section 16.1 confirms it).
- The memory clear on the gang drained about twice per clear, 2,269.0
  bundles a drain against about 4,540 slots a clear, which fits one drain
  at the answer's pop and one when the queue filled (inference).

### 16.1 The accesses that drain, and a recorder that drains only for a trace

**Measured:** 2026-10-29 UTC, from 17:02:24 to 17:02:31, four runs of
the probe one after another, on the same host and tools as section 16,
at cm2 commit `e235915` with the probe and the patch hashed below. That
commit's code is `fd17b56`'s: `git diff` between the two names no file
under `src/`, `include/` or `tools/`, nor the Makefile. The load
averages were 48.04, 51.59 and 28.56 when the first run began. The
results are counts, which the host's load does not change.

**Purpose.** To tell which host accesses make the queue drain, and to
measure the recorder of `design-array.md` §7.1, which drains only with a
trace sink attached, against section 16's, which drains before every
entry.

**Sources.**

| File | Role | SHA-256 |
|---|---|---|
| `research/runahead/drainprobe.c` | cm2's own scratch probe, outside the build and `make check`: `cm2-bench`'s booted machine and copy-loop host turns, with one access more per turn | `b3661aea4fdd2f666257e3513681b0812e8fb3abb25332247335a7dbe1df2e5b` |
| `research/runahead/recorder-traced-drain.patch` | the second build's recorder: it drains the queue first only with a trace sink attached, and leaves out the check of the queued bundles marked `may_stop`, which executes nothing and so changes no count | `51d67b64bb934571fdb0fc5cbfc23ce7fad6988c50d9e4459a8bc8ea832cf2dd` |
| `src/array/array.c` at `5c2323a`, the commit the patch's header names, and the same file at `e235915` | the patch's base | `7a04391c1fd89de20789b80aaf27cd01ce3506f832cca0d86c781676e7a2b56f` |

The image is section 16's, with the same SHA-256.

**Run.** From the tree's root, with `$UC` as in section 16 and `$OUT` a
new empty scratch directory outside the tree, each probe run under
`nice -n 10` and `gtimeout 600`:

```sh
make build/default/libcm2.a build/default/libsoftfloat.a
cc -std=c17 -O2 -g -Wall -Wextra -Iinclude -Isrc \
    -o "$OUT/drainprobe-stock" research/runahead/drainprobe.c \
    build/default/libcm2.a build/default/libsoftfloat.a
patch -p1 -o "$OUT/array.c" < research/runahead/recorder-traced-drain.patch
cc -std=c17 -O2 -g -DCM2_HAVE_SHA256_ARM64 -Iinclude -Isrc -Wall \
    -Wextra -Wpedantic -Werror -Wconversion -Wshadow \
    -Wstrict-prototypes -Wmissing-prototypes -Wswitch-enum -Wformat=2 \
    -Wundef -Wcast-qual -Wvla -Wimplicit-fallthrough \
    -c "$OUT/array.c" -o "$OUT/array-patched.o"
cc -std=c17 -O2 -g -Wall -Wextra -Iinclude -Isrc \
    -o "$OUT/drainprobe-patched" research/runahead/drainprobe.c \
    "$OUT/array-patched.o" build/default/libcm2.a \
    build/default/libsoftfloat.a
for g in 1 2; do
	"$OUT/drainprobe-stock" -g "$g" -t 200 "$UC/paris-ucode.cs"
	"$OUT/drainprobe-patched" -g "$g" -t 200 "$UC/paris-ucode.cs"
done
```

`patch -o` writes the changed file to the scratch directory and leaves
the tree unchanged. The copy is compiled with the Makefile's flags for
`src/array/array.c` (`make -n -B build/default/src/array/array.o`), and
the probe linked with its object takes every array function from it.
The probe builds
`cm2-bench`'s booted machine, 8,192 processors on one sequencer or, with
`-g 2`, 32,768 on a gang of two, afresh for each variant; makes 200 of
the copy loop's host turns, each with the variant's access; and reads
the array's cycle and drain counters before and after them. The
variants: `baseline`, nothing more; `hstat`, one HSTAT read per turn;
`ucsr0`, one UCSR0 read per turn; `irq-enable`, the CSR written once
before the turns with the driver's set-up word and the access-error
enable, so every reply's interrupt collection reads an enabled source,
which never latches.

**Results.** Bundles a drain, with the drains in parentheses; every run
executed 135,000 bundles in its 200 turns of 100,000 ns:

| Variant | One sequencer, drains before every entry | One sequencer, drains only for a trace | Gang of two, drains before every entry | Gang of two, drains only for a trace |
|---|---|---|---|---|
| baseline | 4,090.9 (33) | 4,090.9 (33) | 675.0 (200) | 4,090.9 (33) |
| hstat | 675.0 (200) | 4,090.9 (33) | 675.0 (200) | 4,090.9 (33) |
| ucsr0 | 675.0 (200) | 675.0 (200) | 675.0 (200) | 675.0 (200) |
| irq-enable | 675.0 (200) | 4,090.9 (33) | 675.0 (200) | 4,090.9 (33) |

Each count includes the terminal drain: the probe's final counter read
takes a view, whose observation executes the bundles still queued
(`read_counters()` in the probe).

**Findings.**

- A turn of 100 µs runs 675 slots (135,000 bundles in 200 turns).
  Where no access drains, the queue drains when it fills, 4,096
  bundles a drain, its capacity. The 33 drains are 32 of those and the
  terminal drain of the last 3,928 bundles (135,000 = 32 × 4,096 +
  3,928), so 4,090.9 is the average over this run's length. Where one
  access a turn drains, the first turn finds the queue empty, since
  the counter read before the turns drained it, and each of the other
  199 drains the 675 bundles the turn before ran; the terminal drain
  takes the last turn's: 200 drains of 675.
- With the recorder that drains before every entry, one HSTAT read per
  turn, or an interrupt source enabled once, made one sequencer drain
  once per turn, and the gang drained once per turn with no access
  added. Each of those records an inference at every such access:
  `febi-hstat-errors` at the read, `febi-irq-latched` at each reply's
  interrupt collection, and `nexus-gang-read` at each answered pop of a
  gang (`design-partitions.md` §6.3). The later accesses of a turn
  found the queue empty and added no drain, since a drain counts only
  when it executes a bundle.
- With the recorder that drains only for a trace, those drains are
  gone: `baseline`, `hstat` and `irq-enable` reach 4,090.9 on both
  machines, the full-queue drains and the terminal one alone. The
  recorder's drains were therefore all of their per-turn drains, as
  section 16 inferred for the gang, and the copy loop on a gang drains
  as on one sequencer.
- A UCSR0 read drained once per turn with either recorder, on both
  machines, so its drain is not the recorder's. When a member of the
  read's group sends its section's global lines, the read samples them
  at its cut (`design-partitions.md` §6.6): `cm2_seq_sample()` observes
  the array at the next cycle to issue, which executes every queued
  bundle (`src/seq/seq_hostops.c:208-247`, the observe at line 231).
  The read's bit 26 depends on those lines, so that drain belongs to the
  access. That this sample is the drain that remains is an inference
  from the code: besides the recorder, it is the read's one call into
  the array (the function's comment and body), and it makes that call
  only when a member sends its section's lines, so the booted machine's
  member sends the array's lines rather than its shift register's bit.

## 17. The size of the front panel's model description, format 4

**Measured:** 2026-10-29 UTC, 17:54, one run of the probe of section 15
on each of two trees: cm2 commit `4666832`, whose `model.json` is in
format 3, exported with `git archive` to a scratch directory, and the
working tree of the change that makes format 4, which adds the
cabinet's details and the Status panel's lamps (`design-panel.md`
§§5.5, 5.6). Nothing below is a time.

**Purpose.** To ground `design-panel.md` §§5.5 and 12.2: how much
format 4 adds to `model.json`, against the 300,000-byte bound the
viewer's test checks.

**Sources.** `research/launcher/modelsizeprobe.rb`, SHA-256
`f62501898b79936a07c97759502138a20a0761272b1a2b9f1680f5e81090cda6`, as
in section 15, loading each tree's `tools/panel/lib`.

**Tools.** Homebrew Ruby 4.0.7.

**Run.** In each tree's root:

```sh
ruby --disable-gems research/launcher/modelsizeprobe.rb
```

**Results:**

| Processors | Sequencers | Format 3, bytes | Format 4, bytes |
|---|---|---|---|
| 8,192 | 1 | 40,563 | 53,088 |
| 16,384 | 1 | 68,334 | 80,859 |
| 16,384 | 2 | 68,333 | 80,857 |
| 32,768 | 2 | 124,846 | 137,370 |
| 32,768 | 4 | 124,845 | 137,367 |
| 65,536 | 4 | 237,870 | 250,392 |

**Findings.**

- Format 4 adds 12,522 to 12,525 bytes to a machine's document. The
  cabinet's parts and materials do not depend on the machine; the
  Status lamps do by one byte a lamp, each switch lamp's `lit` being
  `true` for a sequencer the machine has and `false` otherwise.
- The largest document, at 65,536 processors, is 250,392 bytes, 83% of
  the bound.
- Of the 12,525 bytes at 8,192 processors, `JSON.generate` of each
  top-level entry gives: the cabinet's description,
  `cabinet_document("cm-2")`, 4,084 bytes in format 3 and 15,336 in
  format 4, so 11,252 more; the Status lamps, 755 bytes, and their key,
  16; the readings, 4,166 bytes in format 3 and 4,660 in format 4, so
  494 more, the status-lamps reading among them; and the faces, 729
  and 737 bytes, so 8 more. The room's description, 2,782 bytes, is
  unchanged.

## 18. A stepped slot's host cost while the sequencers idle after a cold boot

**Measured:** 2026-10-29, before 09:55 UTC, the time of cm2 commit
`7690fb2`, which first recorded these numbers, in `TODO.md`'s item on a
stepped slot's cost; its parent commit is `132ee95`. The item names
neither the cm2 commit the replays ran on nor when they began.
**Recorded here:** 2026-10-29, from that item, with the conditions it
gives; nothing was measured again for this section.

**Purpose.** To ground C in `design-frontend.md` §12.2, the machine's
host time a modeled second while its sequencers idle after a cold boot,
on which that section's estimates of the guest's host time per
instruction rest.

**Tools.** Apple LLVM 21.0.0 (clang-2100.3.34.2); cm2 built with
`-O2 -g`.

**Run.** `cm2-emu replay` of the recordings the cold-boot tests make
(`tests/frontend-tools/test-launcher-coldboot*.rb`), each once, on the
primary host at one-minute load averages of 200 to 300. The window
measured is the 13 modeled seconds of SunOS's `sync; sync; halt` after
the cold boot and `cmattach`'s detach. The machines: 8,192 processors on
one sequencer (`test-launcher-coldboot`), 32,768 on a gang of two
(`-32k`), 65,536 on a gang of four (`-64k`); and for halted sequencers,
16,384 processors on one sequencer (`-16k`), and one running sequencer
of 16,384 beside one and beside three halted ones (`-32k-plain`,
`-64k-plain`). The first three ran with idle skipping and without it.

**Results.** On every machine the window stepped 1.45 to 1.64 million
slots a modeled second and skipped the rest, about 77% of them.

| Machine | With idle skipping, µs a stepped slot | Host s a modeled s | Without idle skipping, µs a slot |
|---|---|---|---|
| 8,192 processors, one sequencer | 0.73 | 1.15 | 0.68 |
| 32,768 processors, a gang of two | 1.23 | 1.79 | 1.09 |
| 65,536 processors, a gang of four | 2.33 | 3.46 | 1.72 |

One running sequencer of 16,384 processors stepped at 0.77 µs a slot
alone, 0.84 µs beside one halted sequencer and 1.03 µs beside three;
the item does not say whether idle skipping was on for these. The
full-system halts the recordings come from took 23.6 s (8,192
processors), 28.8 s (`cmattach -p32k`) and 50.6 s (`cmattach -p64k`) of
host time, one run each at load averages of 60 to 190.

**Findings, as the item gives them.**

- The stepped slots are the blinking routine's address scans, active
  work that idle skipping steps by design (`design-sequencer.md` §6.9),
  and a gang's members run them in step. What grows with the gang is
  the host cost of each stepped slot.
- The difference between the two modes, 0.05, 0.14 and 0.61 µs, grows
  faster than the gang. *Inference:* it is the mix of slots, not idle
  skipping's own cost: with skipping only the scans are stepped, whose
  active bundles do array work that grows with the processors, while
  without it the cheaper idle words of the counted waits, about three
  quarters of the slots, are averaged in. The skipper's own cost per
  stepped slot was not measured apart.
- The times are a loaded host's, from one run each; the item asks for
  them to be measured again on an idle host.

## 19. The size of the front panel's model description with the doors' bezel

**Measured:** 2026-10-29 UTC, one run of the probe of section 15
between 23:05 and 23:08 on cm2 commit `37e8b55`, before the tree was
changed, and one at 23:08 on the working tree of
the change that draws the doors as glass edge to edge in a thin bezel,
without their frames, locks and latch slots (`design-panel.md` §5.6).
Nothing below is a time.

**Purpose.** To ground `design-panel.md` §§5.5 and 12.2: the size of
`model.json`, format 4, with the doors' bezel, against the 300,000-byte
bound the viewer's test checks.

**Sources.** `research/launcher/modelsizeprobe.rb`, SHA-256
`f62501898b79936a07c97759502138a20a0761272b1a2b9f1680f5e81090cda6`, as
in section 15, loading the tree's `tools/panel/lib`.

**Tools.** Homebrew Ruby 4.0.7, on the primary host (Apple M4 Max).

**Run.** In the tree's root:

```sh
ruby --disable-gems research/launcher/modelsizeprobe.rb
```

**Results:**

| Processors | Sequencers | `37e8b55`, bytes | With the bezel, bytes |
|---|---|---|---|
| 8,192 | 1 | 53,088 | 52,216 |
| 16,384 | 1 | 80,859 | 79,987 |
| 16,384 | 2 | 80,857 | 79,985 |
| 32,768 | 2 | 137,370 | 136,498 |
| 32,768 | 4 | 137,367 | 136,495 |
| 65,536 | 4 | 250,392 | 249,520 |

**Findings.**

- The bezel takes 872 bytes from every machine's document. Of them,
  `JSON.generate` of each top-level entry at 8,192 processors gives:
  the cabinet's description, 15,336 bytes at `37e8b55` and 14,403 with
  the bezel, so 933 fewer; and the readings, 4,660 and 4,721, so 61
  more, 55 from the cabinet-exterior reading's label and 6 from its
  statement. No other
  entry changes size.
- The largest document, at 65,536 processors, is 249,520 bytes, 83% of
  the bound.

## 20. Active skipping's gain and its cost where it does not apply

**Measured:** 2026-10-30 UTC, between 02:11 and 02:41, on the working
tree of the change that builds active skipping (`design-sequencer.md`
§6.17, `design-array.md` §6.17), uncommitted on cm2 commit `cc99858`,
and, for the baselines, on `cc99858` itself, built in a separate
worktree. One-minute load averages 3.1 to 5.4 throughout, with the
host's background daemons running and no other test or bench of
cm2's; a few runs at 8.2 are left out and named below.

**Purpose.** To settle the estimates of `design-sequencer.md` §12 for
active skipping (the skipped period's cost, an idle second's host time,
the gain over stepping) and its budget: no workload active skipping
does not cover grows by more than 1% in host time, and no `array-*`
workload by more than 1% with the audit's tests in the installers.

**Sources.**

| Input | Role | SHA-256 |
|---|---|---|
| the 6.1.04 image, `paris-ucode.cs`, from ARC611 `cm-runtime-6104/microcode-cm2/` | the booted machines' microcode | `d7186c7e333c176e61382ae0431af16fef73bf252ef54a3bb4ddd92df8f2e12e` |
| its symbol file, `paris-ucode.mis`, from the same directory | the scratch writes and the memory clear | `92db8e6286ebc2009ff2a470c3bd4abdd14f2d2e35fa60deecdb2532e0cc607e` |
| a recording of a full-system session on 8,192 processors on one sequencer: cold boot, then `*cold-boot`, `pref!!` and `*pset` forms in *Lisp, then `(lcl:quit)` | the cold-boot replay on one sequencer | `4ca93eea31e303f081f8728cd064b71b70ac2e824e1824b82db397932677c14e` |
| the same session's recording on 65,536 processors on four sequencers | the cold-boot replay on four | `ad4da25ea9c98e38e7aa2d1d9bf0beded7242f43882c613db8c89bbbf363c014` |

The two recordings were made with cm2-qemu `3afbc5e0534b` on
2026-10-29 for another piece of work and kept outside the tree; they
are not the recordings section 18 replayed, which were not kept.

**Tools.** Apple LLVM 21.0.0 (clang-2100.3.34.2); cm2 built by its
Makefile's default variant, `-O2 -g`, both trees.

**Run.** From each tree's root, with `$UC` the image's directory and
`$REC` the recordings' directory, one command at a time:

```sh
build/default/bin/cm2-bench -r 3 [-g 2 | -g 4] -i "$UC/paris-ucode.cs" \
    -s "$UC/paris-ucode.mis" fe-idle-scan
build/default/bin/cm2-bench -r 5 -i "$UC/paris-ucode.cs" \
    -s "$UC/paris-ucode.mis" seq-slot
build/default/bin/cm2-bench -r 5 -i "$UC/paris-ucode.cs" \
    -s "$UC/paris-ucode.mis" seq-runahead-depth
build/default/bin/cm2-bench -r 5 -p 8192 array-lls array-sections
build/default/bin/cm2-emu replay [-n seq-active-skip] "$REC/<recording>"
```

`seq-slot`, `seq-runahead-depth` and the `array-*` workloads ran in
alternation, the baseline's bench then the change's, three, two and
four times; the tables give each run's median of `-r` runs, or the
median of those medians. `fe-idle-scan` exists only on the change's
tree; its baseline is its own first line, every slot stepped. A replay
was timed by its wall clock in whole seconds.

**Results: `fe-idle-scan`.** One modeled second of the blinking
display's scan over memory that holds nothing (research survey §65's
setup), 5,818,994 to 5,819,000 slots; stepped slots, applied periods
and refused applications from the bench's counts; host ms for the
second:

| Machine | Every slot stepped, ms (ns a slot) | Active skipping, ms (µs a period) | Without `array-quiet-repeat`, ms (µs a period) | Gain |
|---|---|---|---|---|
| 8,192 processors, one sequencer | 2,216.54 (380.92) | 331.75 (1.355) | 1,853.87 (7.951) | 6.7 |
| 32,768 processors, a gang of two | 3,875.69 (666.04) | 648.18 (2.665) | 3,742.38 (16.073) | 6.0 |
| 65,536 processors, a gang of four | 6,965.57 (1,197.04) | 1,213.73 (5.000) | 6,805.73 (29.233) | 5.7 |

With active skipping each machine stepped 49,963 to 50,002 slots,
applied 230,762 to 230,765 periods of 25 slots and saw 14 applications
end in a refused period. A period's cost is the bench's estimate: the
run's time less its stepped slots at the stepped run's cost, over the
periods.

The first runs of the change, before the row match's comparison was
cut to the words the range holds whole and its deviation check to a
test for no storage (`packed_rows_equal()`), took 508.59 ms (2.121 µs a
period) on one sequencer and 2,584.31 ms (10.939 µs) on four; a
`sample(1)` profile of the scan on four put 70% of the time in
`packed_rows_equal()`. After the cut, `seq_core_differs()` leads at
about a quarter of the time, then the interpreter's `compute()`.

**Results: the budget.** `seq-slot`, every slot stepped (the baseline's
"without seq-idle-skip", the change's "without skipping"), ns a slot,
the median of three alternated runs:

| Stream | `cc99858` | The change | Difference |
|---|---|---|---|
| dispatch wait | 341.80 | 343.82 | +0.6% |
| copy loop | 352.45 | 358.21 | +1.6% |
| memory clear | 415.08 | 422.50 | +1.8% |

The runs of one stream spread by 2 to 6% within each tree (copy loop on
`cc99858`: 348.36, 352.45 and 368.22). With `seq-active-skip` on beside
the stepping (the change's "without seq-idle-skip"), one run gave
14.25, 302.54 and 402.17 ns a slot against 347.30, 359.76 and 421.00
stepped: active skipping takes the dispatch wait and the copy loop's
waits between host turns, and no stream grew.

`seq-runahead-depth`, ns a slot, two alternated runs each:

| Stream, mode | `cc99858` | The change |
|---|---|---|
| dispatch wait, run-ahead | 343.74, 340.18 | 341.37, 337.11 |
| dispatch wait, lockstep | 344.89, 347.69 | 352.08, 347.32 |
| copy loop, run-ahead | 360.47, 350.43 | 353.64, 352.10 |
| copy loop, lockstep | 354.67, 353.37 | 364.13, 358.34 |
| memory clear, run-ahead | 405.82, 409.56 | 417.07, 415.74 |
| memory clear, lockstep | 420.81, 425.49 | 428.36, 425.19 |

The bundles a drain and drains a hundred slots are the same in both
trees (about 4,092 and 0.02 with run-ahead, 1.0 and 100 in lockstep).

`array-lls` and `array-sections`, 8,192 processors, the default set, ns
a bundle, four alternated runs:

| Workload | `cc99858` | The change | Medians |
|---|---|---|---|
| `array-lls` | 329.3, 336.3, 335.3, 333.6 | 330.1, 333.9, 333.4, 335.3 | 334.5, 333.7 |
| `array-sections` | 692.1, 691.4, 694.8, 689.5 | 701.2, 700.6, 696.5, 701.3 | 691.8, 700.9 (+1.3%) |

These change runs came before the audit's test was moved ahead of the
per-bundle call in `commit_step()`, which only removes a call while no
window is open. Two runs at a load average of 8.2, left out above, gave
`array-lls` 342.2 and 344.8 and `array-sections` 718.5 and 738.7, the
change's first.

**Results: the cold-boot replays.** Wall-clock seconds; every replay
ended with status 0, so each reproduced the recording's replies and
times:

| Recording | `cc99858` | The change | The change without `seq-active-skip` |
|---|---|---|---|
| 8,192 processors, one sequencer | 53, 52 | 21 | 54 |
| 65,536 processors, four sequencers | 337 | 328 | not run |

**Findings.**

- Active skipping gains 6.7, 6.0 and 5.7 times on the scan on one, two
  and four sequencers, within §12's estimate of 5 to 7 and 4.5 to 6.5.
  The skipped period costs 1.36 µs on one sequencer and 5.0 µs on four,
  within the estimates of 1.25 to 1.7 and 4.8 to 6.3 µs.
- With active skipping a modeled second of the scan costs 0.33 s on one
  sequencer and 1.21 s on four. An idle machine after cold boot also
  spends part of each second in the counted waits, which idle skipping
  takes; §12's estimate of 80 to 120 ms and 0.29 to 0.42 s for that mix
  is not measured here.
- On four sequencers the evaluation's per-core work, the interpreter
  and the comparison of each computed core, is the largest share after
  the row match's cut, but the period's 5.0 µs already meets §12's
  estimate, so computing a gang's identical cores once (open question
  4) is not needed for N3.
- With `array-quiet-repeat` off, its reference path issues every copy
  under an audit, and a second costs 84 to 98% of stepping it: the off
  switch keeps the sequencer's evaluation and executes every bundle.
- No stream of `seq-slot` grew with `seq-active-skip` on. The cost of
  the change's tests with both skipping fast paths off is within the
  runs' spread on `array-lls`, the dispatch wait and the drains, and
  1.3 to 1.8% on `array-sections`, the copy loop and the memory clear,
  medians of a few runs at load averages near 4: at the budget's
  bound, and to be measured again on an idle host.
- The 8,192-processor session replays in 21 s with active skipping
  against 52 to 54 s without; the 65,536-processor session, whose time
  goes to `pref!!`'s routing more than to waits, in 328 s against 337 s.

### 20.1 Where active skipping applies in the cold-boot sessions

**Measured:** 2026-10-30 UTC, between 05:00 and 05:26, on the change of
section 20 after its review's changes (the log keeps its candidacy for
an idle summary when the audit refuses, the evaluation works on a copy
of the logged cores, the reference quiet repeat compares each bundle's
pipeline form), rebased on cm2 commit `5308f56`, uncommitted, with a
temporary tally of refusals by clause in `machine_advance()` that was
not kept. One-minute load averages 3.1 to 17 for the 8,192-processor
replays and 9 to 106 for the 65,536-processor ones, from the host's
endpoint-protection daemons and processes outside cm2, with no other
test or bench of cm2's running.

**Purpose.** To find why the 65,536-processor session of section 20
gained 3% from active skipping while `fe-idle-scan` on four sequencers
gains 5.7 times, and whether the audit makes any replay slower than
with `seq-active-skip` off (`design-sequencer.md` §16.1, the risk of
refused attempts).

**Sources.** The two recordings of section 20 (SHA-256 `4ca93eea...` and
`ad4da25e...`). Commit `5308f56` reads recording format 3, which adds
the front end's instruction time at header offset 60, a field format 2
kept zero and reserved, and from which cm2 computes nothing; each
recording was rewritten for the run with format 3 and an instruction
time of 64 ns by a scratch script, which changes bytes 8 and 60 to 63
only.

**Tools.** As section 20: Apple LLVM 21.0.0, the default variant,
`-O2 -g`.

**Run.** `build/default/bin/cm2-emu replay [-n seq-active-skip]
<recording>`, timed by its wall clock, and for the 65,536-processor
session once more under `/usr/bin/time -p`; every replay ended with
status 0.

**Results.** Counts from the machine's counters and the tally; a log is
refused at most once:

| | 8,192, on | 8,192, off | 65,536, on | 65,536, off |
|---|---|---|---|---|
| wall clock, s | 21 | 54 | 349; 338 | 339; 349 |
| user CPU, s | | | 335.22 | 345.01 |
| slots stepped | 7,933,286 | 108,637,257 | 197,245,177 | 200,422,614 |
| periods skipped, all | 956,139,254 | 952,111,133 | 20,092,568 | 19,965,819 |
| of them active | 4,028,164 | 0 | 127,145 | 0 |
| idle summaries made | 11,041 | 11,037 | 10,008 | 10,004 |
| active summaries made | 29,542 | 0 | 836 | 0 |
| applications refused | 912 | 0 | 8 | 0 |

The logs refused with `seq-active-skip` on, by clause (the refusal a
log names is its active candidacy's):

| Clause | 8,192 | 65,536 |
|---|---|---|
| `changed: plane` | 12,633 | 19,429 |
| effects besides the bundle and samples | 9,799 | 19,244 |
| a host operation during the log | 4,043 | 9,428 |
| no return to the head within 32 slots | 2,173 | 7,149 |
| `owner` | 1,484 | 4,075 |
| two registers of one core changed | 2,912 | 3,955 |
| an environment member besides the varying register | 1,400 | 1,957 |
| `changed: section` | 1,286 | 1,446 |
| `changed: memory` | 917 | 1,464 |
| `changed: chip` | 7 | 16 |

The applications refused were 847 and 4 at a row the match refused, 64
and 4 at a computed slot that left its core otherwise, and one at the
advance check on 8,192 processors.

With the same changes, one `fe-idle-scan` run on 8,192 processors
(`-r 3`, load average 3.7) gave 349.35 ms for the modeled second,
1.432 µs a skipped period, against 2,194.25 ms stepped (377.08 ns a
slot).

**Findings.**

- Active skipping applies in the 65,536-processor session, but to
  little of it: 127,145 periods, about 3.2 million slots of 200
  million. That session spends its modeled time stepping work, not
  scans: it skips 20 million periods in all, against 956 million on
  8,192 processors. Its 197 million stepped slots are, by inference
  from the refusals above and not from a profile, mostly the work of
  `pref!!` and `*pset`, whose loops change planes, push and pop, take
  parts (`owner`) or run longer than 32 slots. `fe-idle-scan` measures only the
  scan, which the session reaches seldom.
- No replay is shown slower with `seq-active-skip` on. On 65,536
  processors the two pairs of runs differ by 3% in opposite directions
  (349 against 339 s, then 335 against 345 s of user time), within the
  spread of runs at these loads. The audit runs over about 70,000
  logs there, a few tens of slots each, against 3.2 million slots
  skipped; the opening at a head whose previous period passed
  eligibility items 1 to 3 (`design-sequencer.md` §16.1) would take it
  off about 25,000 of them and is not built.
- On 8,192 processors the session replays in 21 s with active skipping
  against 54 s without, as in section 20 before the review's changes.

### 20.2 Active skipping's gain over today's default

**Measured:** 2026-10-30 UTC, between 08:44 and 08:56, on the change of
section 20.1, `cm2-bench` with a first choice added to `fe-idle-scan`:
both skipping fast paths off. One-minute load averages 4.8 to 9.4, with
the host's endpoint-protection daemons and another session's light
QEMU guest running; each run started when no other `cm2-bench`,
replay or test suite ran.

**Purpose.** Section 20 gave the gain over its first column, the
default set without `seq-active-skip`, which is today's default: idle
skipping on, active skipping off. Idle skipping leaves the scan, whose
bundles touch the array, to be stepped, so that column stepped every
slot; this section measures it beside the set without either skipping
fast path and gives the gain over both.

**Sources and tools.** As section 20.

**Run.** `build/default/bin/cm2-bench -r 3 [-g 2 | -g 4] -i
"$UC/paris-ucode.cs" -s "$UC/paris-ucode.mis" fe-idle-scan`, one
machine at a time.

**Results.** Host ms for one modeled second of the scan (ns a stepped
slot, or µs an applied period); every run stepped all 5,818,994 to
5,819,000 slots but the default set's, which stepped 49,963 to 50,002
and applied 230,762 to 230,765 periods with 14 applications refused:

| Machine | Without skipping | Today's default | Active skipping | Without `array-quiet-repeat` |
|---|---|---|---|---|
| 8,192 processors, one sequencer | 2,276.98 (391.30) | 2,295.78 (394.53) | 381.58 (1.569) | 2,029.97 (8.712) |
| 32,768 processors, a gang of two | 3,973.88 (682.91) | 4,081.37 (701.39) | 736.41 (3.043) | 4,294.52 (18.462) |
| 65,536 processors, a gang of four | 7,181.21 (1,234.10) | 7,346.99 (1,262.59) | 1,371.37 (5.676) | 7,752.49 (33.328) |

| Machine | Gain over today's default | Gain over no skipping |
|---|---|---|
| 8,192 processors, one sequencer | 6.0 | 6.0 |
| 32,768 processors, a gang of two | 5.5 | 5.4 |
| 65,536 processors, a gang of four | 5.4 | 5.2 |

**Findings.**

- Over today's default, active skipping gains 6.0, 5.5 and 5.4 times
  on the scan on one, two and four sequencers. Today's default costs
  1 to 3% more than stepping with neither skipping fast path, the
  cost of idle skipping's attempts on a loop it cannot take.
- The applied period costs 1.57, 3.04 and 5.68 µs, against 1.36, 2.67
  and 5.00 µs in section 20 at load averages near 4: the evaluation
  now copies the machine's logged cores into a working copy for each
  computed slot rather than writing into the log (a one-sequencer run
  at load 3.7 in section 20.1 gave 1.43 µs), and these runs met twice
  the load. The four-sequencer period stays within §12's estimate of
  4.8 to 6.3 µs.

## 21. Where the packed engine's host time goes

**Measured:** 2026-10-30, 08:01 to 08:19 UTC. Other work kept the
host's one-minute load average between 5.3 and 12.9 (each run's is
given below); throughout, an interactive full-system session, a
`qemu-system-sparc` and its `cm2-emu`, ran beside the measurements at
about one core each. Each run started only when no other `cm2-bench`,
`cm2-emu replay`, test runner or QEMU than that session's was running.

**Purpose.** To find where the packed engine spends host time on the
common bit-serial loop at 8,192 and 65,536 processors: how much goes to
decoding at issue, to the step's per-bundle bookkeeping, to each
kernel, to check bits, to written-bit and deviation tracking, to the
per-section work of a four-section machine and to memory stalls; how
many instructions the hot loops spend per 64-bit word; and what rate of
memory traffic the engine reaches against what one core of the host can
move. Section 6 attributed part of `array-lls`'s time to rows streamed
from DRAM and measured no cache-resident loop.

**Sources.** cm2 at commit `32426d1` with one uncommitted change to
`tools/cm2-bench.c`: the workload `array-context` (below), and a
workload's start runs after the fill rather than before it, which no
earlier workload depends on. The section's scripts, kept in
`research/arrayprof/`, outside the build and `make check`; each file's
header gives its usage and inputs:

| File | Does | SHA-256 |
|---|---|---|
| `research/arrayprof/bw.c` | one thread's read (eight 128-bit XOR accumulators), write (a store loop) and copy (`memcpy`, counted as read plus write) bandwidth over buffers of 16 KiB to 256 MiB, best of five trials of about 2 GiB each | `c36500f090b16193d0379865b724c844bdee0d26a26c09fd125820c78618d2f4` |
| `research/arrayprof/xprofile.sh` | waits until no other heavy job runs, except the processes its `-a` names, launches `cm2-bench` under `xctrace record --template 'Time Profiler'` and exports the trace's `time-profile` table | `86be09a913d6ce8514bafb8e84d9fb4ddbe4ba10792824573aa6b191bbfb48d1` |
| `research/arrayprof/analyze.rb` | reads an export: drops the samples of the machine's setup (`open_bench`) and of the bench's untimed bundle generator, assigns each sample to a category by the first frame, from the leaf, that a rule names (inlined frames included), and prints categories, leaf functions and lines, inclusive totals and leaf addresses | `4cc4945cd7fc89c9763f20579c65274e6ba3785d66a83a6efd0771cca002c1fe` |
| `research/arrayprof/all.rb`, `research/arrayprof/table.rb` | run `analyze.rb` on every export with its run's ns per bundle, and group the categories into the table below | `548ad6b9f902a928bf966c2f533a5bf9ccd8583722ac983e1dcdbf5e12fbfe20`, `fec6e58ade1f4b168439aca254de4c06d5040ad6af0ffe13a58e48f132d30410` |
| `research/arrayprof/loops.rb` | lists each inner loop of a `clang -S` listing, from its header to the branch back to it, with its instructions and, under `-g`, its source lines | `67d422bf30383628085bc4404bc4e5daf9162272f5a0e1977412cdcc3fac2cef` |

`research/arrayprof/test-analyze.rb` (SHA-256
`d27b5ae294d2efa0e3f9bef9057ee3f3afd3a767fc102ca667345771653936d5`)
tests `analyze.rb`, `all.rb` and `table.rb` on synthetic exports and
reports under `make check-research`.

The measurements were taken with earlier forms of these files, outside
the tree, which held the same rules; the kept files add the headers,
argument handling, validation of each sample's weight, thread state and
backtrace, and diagnostics in printable ASCII for malformed input, and
`analyze.rb` reads the export with its own tokenizer instead of the
REXML gem. Run over the same exports, the kept `analyze.rb`, `all.rb`
and `table.rb` print the same reports and table byte for byte. The kept
`bw.c` adds a compiler barrier between passes and feeds every read pass
to its sink; the measured program's assembly, checked from `cc -std=c17
-O2 -S`, already ran every pass of its three repetition loops, and the
kept program, run once (Results: bandwidth), gave numbers within the
measured ranges or differing from them by run-to-run variation. The
kept `cm2-bench` also checks, untimed and before its runs, that
`array-context`'s bundles are conditional: LOADB's condition is the
context flag, uninverted, both flags are written, and one triple keeps
the inactive lanes' row; the check was added after the measurements and
issues its one triple before timing, so no timed bundle changes. The
kept `loops.rb`
prints a different list from the earlier script's, which ran each loop
to the next block label and so counted blocks after the branch back and
missed headers named on a comment line; the per-word counts below were
taken by hand from the listing, and the kept script confirms each of
them (Build, below). The kept `xprofile.sh`, in an earlier form of its
busy test, made one short recording at 08:43 UTC to check it, whose
numbers are not used. The recordings and their exports were not kept.

**Build.** `make -j4 build/default/bin/cm2-bench`: Apple clang 21.0.0
(clang-2100.3.34.2), `-std=c17 -O2 -g`, no LTO; macOS 27.0.1 (26A434),
Darwin 27.0.0, arm64. The listing for the loop counts is
`cc -std=c17 -O2 -DCM2_HAVE_SHA256_ARM64 -Iinclude -Isrc -S
src/array/packed_engine.c`; regenerated at 09:24 UTC from the same
source it was identical, and the same command with `-g` gave the same
instructions with the source lines that tie each loop to the lines
below. The addresses below are the binary's, from `objdump -d`. `bw.c` is built with `cc -std=c17 -O2`. The host's
performance cores have a 128 KiB first-level data cache each and share
a 16 MiB second-level cache per cluster of six, with 128-byte lines
(`sysctl hw.perflevel0`).

**Workloads** (`design-array.md` §12.4), each on one thread under the
default fast-path set, with `array-chips-alone` taking every bundle of
the adds in one pass:

- `array-lls`: 32-bit adds over 1,024 address pairs, so the adds walk
  all 65,536 rows: 64 MiB at 8,192 processors and 512 MiB at 65,536.
- `array-context`, new: the same adds over 4 address pairs, whose 256
  rows (256 KiB at 8,192 processors, 2 MiB at 65,536) stay in the
  second-level cache, with each LOADB's COND from flag 1, loaded once
  after the fill with one random 16-bit pattern, the same in every
  chip, so each chip's processors differ; the STOREs
  write the sum where COND is 1 and C elsewhere, and flag 0 only where
  COND is 1.
- `array-flip`: `array-lls` over 64 pairs with random flip registers.
- `array-sections`: four sections with differing chip selects, and the
  time-sharing copy's LOADI and STORE.
- `array-nop`: idle NOPs, which cost only what every bundle costs at
  issue and in the step.

At 65,536 processors every workload runs in four sections, each taking
the same records except in `array-sections`.

**Runs.** First `cm2-bench -r 3 -p 8192` and `-p 65536` of the five
workloads (run 1 below). Then each workload under the profiler, one
launch at a time, by the earlier form of `xprofile.sh`; the kept one
makes the same recording as `sh research/arrayprof/xprofile.sh -a QEMU
OUT build/default/bin/cm2-bench -r 1 -b COUNT -p N WORKLOAD`, QEMU the
full-system session's process, COUNT chosen for 5 to 7 s (16,000,000
bundles for `array-lls`, `array-context` and `array-flip` at 8,192
processors, 8,000,000 for `array-sections`, 30,000,000 for
`array-nop`; 2,500,000 to 3,000,000 at 65,536, where `array-nop` was
not profiled); its report is run 2. The Time Profiler samples every
millisecond: 5.5 to 6.4 s of samples a profile after the drops. Then
the size sweep, two passes of `cm2-bench -r 3 -p N array-context` at
N = 1,024, 4,096, 16,384 and 32,768, the second pass followed by
`cm2-bench -r 3 -p 1024 array-nop` and `-p 65536 array-nop`. Last,
`bw`, which takes no options, twice.

**Results: time per bundle**, in nanoseconds, the load average at the
start of each run in brackets:

| Workload | 8,192, run 1 [11.4] | 8,192, run 2 [11.0-12.6] | 65,536, run 1 [11.4] | 65,536, run 2 [11.4-12.1; `array-nop` 5.5] |
|---|---|---|---|---|
| `array-lls` | 366.1 | 344.5 | 2,081.3 | 2,059.5 |
| `array-context` | 355.6 | 345.5 | 2,045.7 | 1,975.8 |
| `array-flip` | 373.1 | 400.5 | 2,488.3 | 2,441.0 |
| `array-sections` (4 sections at both sizes) | 699.1 | 750.6 | 2,205.8 | 2,109.5 |
| `array-nop` | 184.4 | 178.1 | 464.0 | 460.9 |

`array-nop`'s second run at 65,536 processors is from the size sweep's
second pass, without the profiler.

`array-context` by size, the sweep's two passes at load averages of 5.3
to 5.9, with run 1 and run 2 above for 8,192 and 65,536 processors,
which the sweep did not run; up to 16,384 processors the machine has
one section:

| Processors | 1,024 | 4,096 | 8,192 | 16,384 | 32,768 (2 sections) | 65,536 (4 sections) |
|---|---|---|---|---|---|---|
| ns per bundle | 222.4, 242.1 | 278.6, 285.5 | 355.6, 345.5 | 495.0, 501.2 | 962.7, 982.4 | 2,045.7, 1,975.8 |

The 8,192 and 65,536 entries were taken at loads of 11.0 to 12.6, and
their run 2 under the profiler. A least-squares line through the four
one-section means, the 8,192 one from runs 1 and 2, gives 211.9 ns per
bundle plus 1.11 ns per 64-bit word of a plane (16 words at 1,024
processors, 256 at 16,384), within 3.5 ns of each mean. `array-nop`
took 187.7 ns per bundle at 1,024 processors.

**Results: the profiles.** Each category's nanoseconds per bundle are
its share of the profile's timed samples times the run's ns per bundle
(run 2 above). Inlined functions appear as their own frames. A sample
inside `memmove` or `memset` often lacks the primitive's caller, the
frame walk going from the leaf to the caller's caller; such samples
are charged to the copy that caller's caller reaches: the LOADA and
LOADB plane copies under `packed_step_alone()`, the memory funnel's
row copy under `packed_commit()`, the cycle's clear under
`array_decode_bundle()`, as the samples whose caller was kept show.

| Category, ns per bundle | `array-context` 8,192 | `array-lls` 8,192 | `array-context` 65,536 | `array-lls` 65,536 |
|---|---|---|---|---|
| **decode at issue** | **128** | **124** | **287** | **281** |
| ... the cycle's decode (`decode_cycle()`) | 60 | 57 | 55 | 59 |
| ... grouping, selection, the chips-alone test | 30 | 30 | 116 | 113 |
| ... the marks (`array_bundle_marks()`) | 20 | 20 | 61 | 60 |
| ... acceptance (`bundle_acceptable()`) and queueing | 18 | 18 | 56 | 49 |
| **step bookkeeping** | **66** | **67** | **244** | **225** |
| ... step setup and section plumbing | 21 | 22 | 107 | 108 |
| ... the driver's commit (`commit_step()`: latches, parts, written-bit loop, pipelines, counters) | 23 | 19 | 83 | 68 |
| ... the engine's commit (`packed_commit()`, `commit_element()`) | 17 | 19 | 32 | 34 |
| ... drain loop and row lookup | 5 | 6 | 22 | 15 |
| **written-bit, inference and error tracking** | **16** | **15** | **83** | **94** |
| **ECC and memory checks** | **2** | **2** | **8** | **10** |
| **kernels** | **132** | **136** | **1,352** | **1,429** |
| ... STORE: global latch, cube select and global lines (`receive_store()`), COND's all-ones test | 40 | 40 | 327 | 360 |
| ... STORE: the flag's masked carry (`store_flag()`) | 14 | 16 | 177 | 162 |
| ... STORE: sum and select (`compute_store_lanes()`) | 15 | 17 | 160 | 175 |
| ... STORE: the flipper's identity scan (`flip_section()`) | 20 | 19 | 144 | 153 |
| ... LOADA and LOADB plane copies | 23 | 21 | 283 | 321 |
| ... LOADA's other loops | 6 | 7 | 95 | 100 |
| ... LOADB's other loops | 3 | 4 | 46 | 56 |
| ... the memory write (prepare, reserve, funnel) | 11 | 12 | 120 | 102 |
| other | 1 | 1 | 2 | 20 |
| **total** | **346** | **344** | **1,976** | **2,060** |

Inclusive totals of the same profiles: issuing, decode included and the
drains excluded, took 38.0% (131 ns) of `array-context`'s bundle at
8,192 processors and 15.3% (302 ns) at 65,536; executing took 61.5%
(213 ns) and 84.6% (1,671 ns).

- `array-flip`, 8,192 processors, 400.5 ns: decode at issue 128,
  bookkeeping 67, tracking 17, kernels 186, of them the flipper 81
  (`flip_section()`, its scan and the flip). At 65,536, 2,441.0 ns:
  issue 286, bookkeeping 220, tracking 88, kernels 1,833, the flipper
  641.
- `array-sections`, 8,192 processors in four sections, 750.6 ns: issue
  322, bookkeeping 191, tracking 64, kernels 165. At 65,536, 2,109.5 ns:
  issue 314, bookkeeping 219, tracking 89, kernels 1,461.
- `array-nop`, 8,192 processors, 178.1 ns: issue 121 (the cycle's
  decode 50, grouping and selection 29, marks 25, acceptance 18),
  bookkeeping 45, tracking 11, nothing in the kernels.

**Results: the hot loops.** Instructions per 64-bit word of a section's
range in a STORE with every flipper at the identity, from the listing,
with the binary's loops matched to the profile by leaf address:

| Loop (`packed_engine.c` lines) | Vector? | Instructions per word | Plane loads, stores per word |
|---|---|---|---|
| flag FLAGW's masked carry, `store_flag()` (1039-1041) | 128-bit, 2 words an iteration | 9.5 | 5, 1 |
| `section_all_ones()` of COND (1066-1067) | 128-bit, 8 words | 1 | 1, 0 |
| global latch and cube select (992-1000) | 128-bit, 2 words, after a run-time overlap check, with a 38-instruction scalar copy for overlap | 14 | 5, 2 |
| global lines (1010-1014) | scalar; its latch, which clang places before the header, counted by hand | 8 | 2, 0 |
| sum, `compute_store_lanes()` (1217-1218) | 128-bit, 2 words | 8 | 3, 1 |
| flipper identity scan, `flip_section()` (918-928) | 128-bit structure loads, 8 words | 3.25 | 4 (32 bytes), 0 |
| select (1220-1221) | 128-bit, 8 words | 1.75 | 3, 1 |
| merge into the staged row, `prepare_row_write()` (1377-1378) | 128-bit, 8 words | 2.5 | 2, 1 |
| OR of the staged row (1380-1381) | 128-bit, 8 words | 1 | 1, 0 |
| the funnel's copy of the staged row, at commit | `memmove` | | 1, 1 |

The counts are each loop body's instructions, its branch included,
over the words one iteration takes; for the global lines, the five of
the header block and the three of the latch, on the path where no
chip's line is set. A STORE thus spends about 50
instructions a word in ten passes and loads A, B and F three times
each and COND four times; the carry is computed twice, in the flag's
pass and in the global latch's. LOADA
copies the row into A and into C and flag FLAGR into F (`memmove`) and
stores 0 into every I/O latch and 1 into every I/O-from-pin field, 0.75
instructions a word for the two (869-872); LOADB copies the row into B
and into R and XORs COND (1.25 a word, 904-905). With random flip
registers (`array-flip`) the flip itself runs as a scalar loop of about
30 instructions a word, kept scalar by a test of each word's masks
(929-936). The leaf addresses of `array-context` at 65,536 processors
cluster on the instruction after each loop's last store. Of the timed
samples, `store_flag()`'s loop holds 8.6%, the global-latch loop 9.2%,
the global-lines loop 5.5%, LOADA's two constant fills 4.7% and LOADB's
COND loop 2.2%.

**Results: bandwidth.** `bw`, GB/s, two runs at load averages of 7.2
and 6.3:

| Buffer | Read | Write | Copy (read + write) |
|---|---|---|---|
| 16 and 64 KiB | 180.4-184.7 | 98.7-114.3 | 191.2-211.8 |
| 256 KiB to 16 MiB | 105.5-110.5 | 104.3-126.1 | 117.1-166.0 |
| 256 MiB | 84.4, 87.0 | 120.7, 123.8 | 136.5, 143.6 |

The kept `bw.c` (Sources), run once at 10:28 UTC at a load average of
8.0 to 8.8 beside a full-system session of the same kind, gave read 181.5
and 183.1, write 113.3 and copy 186.9 and 222.3 at 16 and 64 KiB; read
104.8 to 110.8, write 112.1 to 123.1 and copy 143.1 to 162.0 from 256
KiB to 16 MiB; and read 84.6, write 122.9 and copy 142.6 at 256 MiB.
Only the small-buffer copies and the 16 MiB read fall outside the two
runs' ranges, by at most 5%, both ways; the table stands.

Bytes the engine moves per bundle in these workloads, counted from the
loops above in planes of P/8 bytes (1 KiB at 8,192 processors, 8 KiB at
65,536), against the cost model of `design-array.md` §12.1:

| Bundle | Engine: read + written | Cost model |
|---|---|---|
| LOADA | 3 + 5 = 8 | 5 |
| LOADB | 3 + 3 = 6 | 5 |
| STORE | 27 + 7 = 34 | 8 |
| LOADB, LOADA and STORE | 48 | 18 |

At 8,192 processors `array-context`'s 16 KiB a bundle passes in its 132
ns of kernels at 124 GB/s, and in the whole bundle at 47 GB/s; at
65,536, 128 KiB passes in 1,352 ns at 97 GB/s, and in the whole bundle
at 66 GB/s. The cost model's 6 KiB and 48 KiB a bundle, over the same
times, are 18 and 25 GB/s. The rows `array-lls` streams from and to
DRAM, two read and one written a triple, come to 3.0 GB/s at 8,192
processors and 4.0 GB/s at 65,536. The queue's 4,096 entries, plus its
scratch entry, take 944 bytes each on one section and 3,200 on four (a
192-byte bundle and a 752-byte decoded cycle per section, from the
debug information): 3.9 MB and 13.1 MB. Of the 752 bytes, 480 are the
parts' declarations (`array_part_cycles_t`; `dwarfdump` of
`build/default/src/array/decode.o`, read later the same day from an
object built from the same source). Each decode first clears its 752 bytes, which took 2.6% of
`array-context`'s timed samples at 8,192 processors (`memset` under
`array_decode_bundle()`), and the step reads them 4,096 bundles later,
by when, from the sizes (an inference), they have left the first-level
cache.

**Findings.**

- At 8,192 processors the engine is not bound by memory bandwidth.
  About 212 ns of each bundle is fixed: the intercept of the size
  sweep; an idle NOP costs 178 to 188 ns. Decode at issue takes 37% of
  `array-context`'s bundle (128 ns), step bookkeeping and tracking 24%
  (82 ns), the kernels 38% (132 ns), whose 124 GB/s lies within `bw`'s
  second-level range (copy 117 to 166 GB/s), below its first-level
  read rate.
- These two workloads differ by at most 4.2%: `array-lls`, which walks
  64 MiB or 512 MiB of rows, and the cache-resident `array-context`, at
  both sizes in both runs. They differ in their computation as well as
  in where their rows lie, `array-context`'s STOREs being conditional,
  so the pair does not bound what DRAM costs; `array-lls`'s row traffic
  is 3 to 5% of the single-core DRAM read rate. These runs give no
  support to section 6's attribution of part of `array-lls`'s time to
  rows streamed from DRAM.
- At 65,536 processors the kernels take 68% (1,352 ns) and move 2.7
  times the cost model's bytes, at 97 GB/s, near the core's second-level
  cache rate, since a STORE makes ten passes and moves 34 planes where
  the model counts 8, and the elements, each kept twice for the commit's
  exchange, outgrow the first-level cache. That cache traffic bounds
  them is an inference: the Time Profiler shows where time goes, not
  stalls, and their instructions, about 50 a word in a STORE, could
  account for the time as well.
- A four-section machine repeats per-section work: against one section
  at 8,192 processors, `array-context` at 65,536 spends 159 ns more on
  decode at issue (marks, acceptance and selection run per section,
  the cycle's decode once), 178 ns more on step bookkeeping and 67 ns
  more on tracking, 404 ns a bundle or 20%; an idle NOP costs 461 to
  464 ns in four sections against 178 to 188 in one.
- Check bits cost 0.5%, the deviation store letting clean rows load
  without them; written-bit, inference and error tracking 4 to 5%.
- Single hot spots: the flipper's identity scan, which reads four mask
  words per data word on every STORE to find all flippers at the
  identity, 6% at 8,192 processors and 7% at 65,536; the global-latch
  pass and the separate global-lines pass, 12% and 17%; LOADA's and
  LOADB's plane copies, 7% and 14%; LOADA's constant fills of the I/O
  latch fields, 4.7% at 65,536; the walk over every bundle field at
  each decode (`bundle_fields_owners()`), 4 to 5% at 8,192; the engine's
  commit, which tests the dirty sets of all 34 elements, 5% at 8,192;
  the field-by-field canonical check at acceptance, 2 to 4%. With
  random flip registers the flipper takes 20% of a bundle at 8,192
  processors and 26% at 65,536.

## 22. The flipper's per-block identity flags

**Measured:** 2026-10-30, 12:51 to 12:54 UTC. Other work kept the
host's one-minute load average between 4.3 and 6.9 (each pass's range
is given below): a full-system session, a `qemu-system-sparc` with its
`cm2-emu`, ran beside the measurements at about one core together when
checked, as did Spotlight's indexers. The host was thus loaded, not the
quiet host that [todo-array-cost.md](todo-array-cost.md) asks for. Each
pass started only when no other `cm2-bench`, `cm2-emu replay` or test
runner was running.

**Purpose.** To measure the flipper identity flags of
`design-array.md` §6.18: one flag per 1,024-processor block, set when
every flip mask of the block is zero, with which the STORE's drive and
the RUG reads skip the flip of a block whose flag is set, in place of
the per-word scan that section 21 found reading four mask words for
each data word on every STORE. Section 21's profile put the scan at
about 20 ns a bundle at 8,192 processors and 144 ns at 65,536 on
`array-context`.

**Sources.** Two builds of `cm2-bench`: master at commit `7afb4b0`
(SHA-256 of the binary
`633f45fa611cda60933ae8a7c9a798d7022c9c224e45a00b3aa6176e348a8205`),
and the same commit with the flags in `src/array/packed_engine.c`
(SHA-256 `cdd11753f4bde64bd8f2319a01119aef9243d8bbdec9bc79015d89cf3dbae669`)
and `src/array/packed_engine.h` (SHA-256
`3119ed862d70431373c17ca7ec91ba1d10fa86b91df546e58b333368511f08e0`),
uncommitted (SHA-256 of the binary
`f193c69cfe8404ffef535c9eea10c391f0fa11649c940ae68968ee830978b75a`).
With the flags, `derive_flip_masks()` writes the masks of its words and
then rescans each block they touch, and `flip_section()` skips a block
whose flag is set; in any other block the STORE's drive flips every
word in a loop with no test per word, and the RUG reads, which no
workload here times, skip each word whose masks are zero. The committed
source differs from the measured one in the RUG reads, which flip every
word of such a block as the STORE does, in the mask parameter's
qualifier, in `derive_flip_masks()` holding the mask loop inline, and
in comments; none of these changes the STORE's path.

**Build.** `make -j4 build/default/bin/cm2-bench` for each: Apple clang
21.0.0 (clang-2100.3.34.2), `-std=c17 -O2 -g`, no LTO; macOS 27.0.1
(26A434), Darwin 27.0.0, arm64. In the listing of the flagged source
(`cc -std=c17 -O2 -DCM2_HAVE_SHA256_ARM64 -Iinclude -Isrc -S
src/array/packed_engine.c`), the loop that flips every word of a block, and the one over every word with
`array-flip-skip` off, are 128-bit vector loops of two words an
iteration, the masks loaded by `ld4.2d`, each with a scalar tail;
section 21 found the flip a scalar loop of about 30 instructions a
word, kept scalar by a test of each word's masks.

**Workloads** (section 21): `array-context`, `array-lls`, `array-flip`,
`array-sections` and `array-nop`, each on one thread under the default
fast-path set, at 8,192 processors, in one section but for
`array-sections`'s four, and at 65,536 in four.

**Runs.** Three passes, each running one workload at a time, on
master's binary and on the flagged one back to back, as `cm2-bench -r 5
-p N WORKLOAD`, which prints the median of five runs: pass A with
master's binary first and the default bundle counts, about 0.2 s a run
for the bit-serial workloads; pass B the same with the flagged binary
first; pass C with master's first and `-b 4000000` at 8,192 processors
and `-b 600000` at 65,536, about 0.7 to 2.8 s a run at 8,192 and 0.3 to
1.4 s at 65,536.

**Results**, in nanoseconds per bundle, master / flagged:

| Workload, processors | Pass A [4.3-4.7] | Pass B [4.3-4.6] | Pass C [4.5-6.9] |
|---|---|---|---|
| `array-context`, 8,192 | 375.2 / 358.0 | 371.6 / 358.3 | 349.3 / 320.0 |
| `array-lls`, 8,192 | 380.9 / 359.5 | 356.2 / 346.1 | 334.7 / 324.5 |
| `array-flip`, 8,192 | 428.2 / 391.8 | 406.2 / 368.5 | 380.3 / 354.5 |
| `array-sections`, 8,192 | 749.3 / 761.5 | 755.2 / 748.9 | 703.1 / 701.0 |
| `array-nop`, 8,192 | 185.6 / 186.4 | 187.2 / 185.0 | 172.5 / 173.1 |
| `array-context`, 65,536 | 1,972.4 / 1,705.4 | 1,976.0 / 1,821.7 | 1,854.5 / 1,713.4 |
| `array-lls`, 65,536 | 1,892.6 / 1,737.5 | 2,004.1 / 1,860.5 | 1,905.0 / 1,738.6 |
| `array-flip`, 65,536 | 2,268.9 / 2,020.8 | 2,419.1 / 2,177.6 | 2,255.7 / 2,034.3 |
| `array-sections`, 65,536 | 1,997.6 / 1,799.1 | 2,094.5 / 1,916.5 | 1,965.8 / 1,791.9 |
| `array-nop`, 65,536 | 429.4 / 427.7 | 460.5 / 453.9 | 435.5 / 425.3 |

**Findings.**

- `array-context` gains in every pass: 13 to 29 ns a bundle at 8,192
  processors, 4 to 8%, against section 21's 20 ns for the scan, and 141
  to 267 ns at 65,536, 8 to 14%, against its 144 ns. Pass B's 13.3 ns
  at 8,192 is below the lower end of the step's estimate, 20 ns, but
  above half of it, so the step lands under the landing rule's
  at-least-half clause, as a net gain that deletes the scan.
- `array-lls` gains 10 to 21 ns at 8,192 processors and 144 to 166 ns
  at 65,536; `array-sections` 174 to 199 ns at 65,536.
- `array-flip`, whose random flip registers leave no block at the
  identity, gains 26 to 38 ns at 8,192 processors and 221 to 248 ns at
  65,536. The baseline also ran the scan, about 20 and 144 ns (section
  21), so the flip loop's own share is about 6 to 18 ns and 77 to 104
  ns, derived by subtracting the two; that it comes from the vectorized
  flip of Build is an inference.
- `array-nop`, which flips nothing, moves by 0.6 to 2.2 ns at 8,192
  processors, both ways, and gains 1.7 to 10.2 ns at 65,536;
  `array-sections` at 8,192 processors stays within -12 to +6 ns, from
  a loss of 12.2 ns to a gain of 6.3. `cm2-bench` prints the median of the five runs, not
  their spread, so the landing rule's test, that no workload slows
  beyond the spread of its five runs, could not be applied to either
  change.

## 23. The one-pass STORE

**Measured:** 2026-10-30, 15:35 to 15:44 UTC. Other sessions' work kept
the host's one-minute load average between 2.1 and 3.5 (each pass's
range is given below). No `qemu-system`, other `cm2-bench`, `cm2-emu
replay` or test runner was running when checked before the passes, and
each pass checked for the last three before each workload.

**Purpose.** To measure the one-pass STORE of `design-array.md` §6.18:
one loop over a section's words that computes each word's carry and
global term once, the flag's next word, the global latch, cube select,
the global lines and COND's coverage, and in a bundle the chips take
alone the word the chips drive and the staged row's word, in place of
the separate passes section 21 counted (the flag's masked carry,
COND's all-ones test, the global latch and cube select, the global
lines, the sum, the select, the merge into the staged row and its OR).
The global pins' drive takes each word's term from the same function as
the receive. Section 21's profile
put the passes at 80 ns of a bundle at 8,192 processors and 784 ns at
65,536, and §6.18 estimated a saving of 35 to 50 ns and 350 to 450 ns.

**Sources.** Two builds of `cm2-bench`: the flipper identity flags of
section 22, commit `73dea41`, built from an unlanded commit whose
`src/array` and `include` trees are identical to it (SHA-256 of the
binary
`3887f35387b767a8e4ae727b0a48197252bdccabaa5c677139a4636d3020e641`),
and the same source with the one-pass STORE in
`src/array/packed_engine.c` (SHA-256
`c95d70f84a73d0eba8d510740ba0944befeab88810bc87bdf7e5b22085a600f6`),
`src/array/packed_engine.h` (SHA-256
`62c6e6dfe99fc16663c2d6d18209da91878ea5e457cd9a3f95de3f97d4bcdf4a`) and
`include/cm2/cdefs.h` (SHA-256
`3377501f1e74db0cd6796600fd2389c5b66893f5c8bdf6551a7bb426c52609ca`),
uncommitted (SHA-256 of the binary
`dbb783eac8105e57ee66cfaeb0e9c8d8709af38bffc2f0e68a13819b41e34ccf`). In
the measured source the one pass covers a clean write, of both halves
in ECC mode, whose row takes every word from the drive; any other write
takes a separate drive loop and the merge. The measured source also
computed the drive once per section and step bus by bus, which none of
these workloads exercises, since each runs with `array-chips-alone`
on. Section 23.1 re-measures the source as committed, which differs.

**Build.** `make -j4 build/default/bin/cm2-bench` for each: Apple clang
21.0.0 (clang-2100.3.34.2), `-std=c17 -O2 -g`, no LTO; macOS 27.0.1
(26A434), Darwin 27.0.0, arm64. The loop counts are from `cc -std=c17
-O2 -DCM2_HAVE_SHA256_ARM64 -Iinclude -Isrc -S
src/array/packed_engine.c` of each source, listed by
`research/arrayprof/loops.rb` (SHA-256
`67d422bf30383628085bc4404bc4e5daf9162272f5a0e1977412cdcc3fac2cef`),
and divided by the words an iteration takes, from the loop's step.

**Workloads** (section 21): `array-context`, `array-lls`, `array-flip`,
`array-sections`, `array-nop` and `array-random`, each on one thread
under the default fast-path set, at 8,192 processors, in one section
but for `array-sections`'s four, and at 65,536 in four.

**Runs.** Three passes, each running one workload at a time, on the base
binary and on the one-pass binary back to back, as `cm2-bench -r 5 -p N
WORKLOAD`, which prints the median of five runs: pass A with the base
binary first and the default bundle counts, about 0.2 s a run for the
bit-serial workloads; pass B the same with the one-pass binary first;
pass C with the base binary first and `-b 4000000` at 8,192 processors
and `-b 600000` at 65,536 (`array-random`: `-b 100000` and `-b 15000`).
Then pass D, `array-nop` alone at 65,536 processors with `-b 3000000`,
twice with the base binary first and once with the one-pass binary
first.

**Results**, in nanoseconds per bundle, base / one-pass:

| Workload, processors | Pass A [2.1-2.8] | Pass B [2.3-2.8] | Pass C [2.1-3.5] |
|---|---|---|---|
| `array-context`, 8,192 | 319.1 / 280.4 | 312.5 / 286.1 | 310.7 / 285.1 |
| `array-lls`, 8,192 | 314.6 / 289.5 | 317.4 / 290.0 | 316.8 / 286.8 |
| `array-flip`, 8,192 | 350.1 / 327.1 | 349.9 / 333.1 | 351.7 / 330.5 |
| `array-sections`, 8,192 | 690.5 / 656.5 | 691.2 / 658.5 | 689.5 / 659.1 |
| `array-nop`, 8,192 | 177.1 / 176.2 | 175.5 / 175.1 | 175.3 / 173.9 |
| `array-random`, 8,192 | 12,760.7 / 12,989.1 | 13,084.3 / 12,639.0 | 15,660.4 / 15,573.7 |
| `array-context`, 65,536 | 1,675.3 / 1,481.2 | 1,674.5 / 1,367.5 | 1,669.9 / 1,373.4 |
| `array-lls`, 65,536 | 1,700.0 / 1,456.6 | 1,725.2 / 1,461.1 | 1,707.6 / 1,438.1 |
| `array-flip`, 65,536 | 2,034.7 / 1,699.2 | 1,986.3 / 1,707.2 | 2,011.4 / 1,710.4 |
| `array-sections`, 65,536 | 1,730.7 / 1,474.4 | 1,774.2 / 1,483.3 | 1,752.8 / 1,464.2 |
| `array-nop`, 65,536 | 430.7 / 429.3 | 426.9 / 444.3 | 422.5 / 429.5 |
| `array-random`, 65,536 | 87,245.6 / 86,316.2 | 88,303.0 / 87,986.9 | 91,477.7 / 92,078.0 |

Pass D [3.0-3.3], `array-nop` at 65,536 processors: 422.2 / 423.3,
423.0 / 424.9, and with the one-pass binary first 411.7 / 425.4.

**Results: the loops.** Instructions per 64-bit word of a section's
range in a STORE with every flipper at the identity that writes a flag
plane and both halves of its row in ECC mode, in a bundle the chips
take alone:

| Source | Loops | Instructions per word |
|---|---|---|
| base | the flag's masked carry (2 words an iteration) 9.5; COND's all-ones test 1; global latch and cube select 14; global lines 8 (scalar, section 21's hand count, the same code); sum 8; select 1.75; merge into the staged row 2.5; its OR 1 | 45.75 |
| one-pass | one 128-bit loop of 2 words an iteration, 66 instructions | 33 |

Without a flag plane to write (FLAGW 4 to 7) the one-pass loop takes 61
instructions an iteration, 30.5 a word; over a run of blocks whose
flippers are not all at the identity, 93 and 88, 46.5 and 44 a word.
The receive alone, the step bus by bus, takes 82 and 74 instructions
for 4 words, 20.5 and 18.5 a word. Of the one-pass loop's 66
instructions, 12 advance a pointer each, one for each array the loop
reads or writes, where one shared offset would do.

A trial build earlier the same day, at a load average of 3.7 to 3.8,
kept clang's loop-strength reduction from that choice by calling the
run's loop out of line with pointers already advanced to the run's
first word: 53 instructions an iteration, 26.5 a word. Against the
one-pass binary (SHA-256 of the trial binary
`59260f7fff388443f889ec5e04d0b646940de2202551632d21d3546026e1b451`;
the one-pass binary built from the measured source with a different
build path, SHA-256
`6a4405b8aac7d2c8481ff501149bae76d2f494b74359fbf9a5e9115da396e874`),
`array-context` at 8,192 processors took 288.2 / 288.4 and 287.5 /
289.0 ns (one-pass / trial, `-r 5`, two pairs), so the 6.5 fewer
instructions a word gained nothing measurable. The trial was not kept.

**Findings.**

- `array-context` gains 25.6 to 38.7 ns a bundle at 8,192 processors,
  8 to 12%, against §6.18's estimate of 35 to 50 ns, and 194.1 to
  307.0 ns at 65,536, 12 to 18%, against 350 to 450 ns. Passes B and C
  agree at 8,192 processors (26.4 and 25.6 ns) and at 65,536 (307.0 and
  296.5 ns); pass A gives 38.7 and 194.1. In each pass the gain is below
  the lower end of the estimate and above half of it.
- `array-lls` gains 25.1 to 30.0 ns at 8,192 processors and 243.4 to
  269.5 ns at 65,536; `array-sections` 30.4 to 34.0 ns and 256.3 to
  290.9 ns; `array-flip` 16.8 to 23.0 ns and 279.1 to 335.5 ns.
- `array-nop`, which issues no STORE, takes 1.4 ns less to 17.4 ns
  more at 65,536 processors across passes A to D, while the base
  binary's own medians there span 411.7 to 430.7 ns, and 0.4 to 1.4 ns
  less at 8,192. `array-random` takes 3.4% less to 1.8% more at 8,192
  processors and 1.1% less to 0.7% more at 65,536.
- The one-pass loop's 33 instructions a word are 12.75 fewer than the
  base's passes, and above the target of 30 or fewer that the step was
  set; the trial's 26.5 gained nothing over 33. Of the loop's
  66 instructions for 2 words, 40 are vector operations, about 22 of
  them the two truth tables, and the 12 pointer increments are integer
  operations. That the loop is bound by the vector units rather than by
  its instruction count is an inference from the listing and the trial,
  resting on the assumption, not checked here, that the core has four
  128-bit vector pipes, which 40 operations keep busy for 10 cycles.

### 23.1 The one-pass STORE as committed

**Measured:** 2026-10-30, three sets of passes: the gain, 17:23 to
17:27 UTC; the staged row's own share, 18:31 to 18:33 UTC; the other
workloads, 18:39 to 18:41 UTC. Other sessions' work kept the host's
one-minute load average between 5.0 and 5.4 in the first set, a
`cm2-emu serve` session and a `qemu-system` at 50 to 75% of a core each
among it; the fifteen-minute load average between 7.8 and 8.0 in the
second set, the one-minute one 8.0 at its end; and the one-minute load
average between 6.7 and 9.5 in the third, system-management work
among it. No other `cm2-bench`, `cm2-emu replay` or test runner was
running; each pass checked before each workload.

**Purpose.** To check that the gain of section 23 holds for the source
as committed, which differs from the measured one: the step bus by bus
computes the drive on each data-lane drive, without a cache; the pass
runs in one of three modes, the receive alone, the receive and the
drive through the flippers, and the receive and the drive with the
flippers at the identity; a STORE whose FLAGW names no plane reads the
flag as zero words and writes its next word to a scratch row, so it
takes the same loop as one that writes a flag plane; and a write that
is not clean takes the drive from the same pass into the drive scratch
for `prepare_write()`, in place of a separate drive loop. Then to
measure what staging a clean write's row in the pass gains over taking
it through the drive scratch and `prepare_write()`, and to re-run the
other workloads of section 23 on the final source.

**Sources.** The base is commit `73dea41`, the flipper identity flags
of section 22, exported with `git archive` and built in `$TMPDIR`. The
first set ran a build of an unlanded commit with the same `src/array`
and `include` trees (SHA-256 of the binary
`007e12c439c99afbb4300dfe41fd4652b2487f0e80d4809afc69db61e5388a8a`),
the third a build of `73dea41` itself (SHA-256
`9d50588c651d838e85e9f9c66296e588118f91c7a64e9886a3903d56a692153f`);
they and section 23's base binary differ only in their build paths.
Against it, on top of it:

- in the first and second sets, the one-pass STORE with
  `src/array/packed_engine.c` of SHA-256
  `31bc09bd8b65836cb61b9422a13f9a7f5e24e37cb3494b3ab40a8bfabbb9fea6`
  and `src/array/packed_engine.h` of SHA-256
  `ab15520db8c04690f06e54ee77c71fdd883f8a13567e8b5ccac6ed13a4f6c73f`
  (SHA-256 of the binary
  `da78675d1bd3af5ec411404d2805beffb0bdf26f714ac13ccc6a7b555fb892d9`
  in the first set and
  `e8a0b44f13adba4b8a71067edef6ab076b1b82d5fb83a936936ccd74cd482e7d`,
  another build path, in the second);
- in the second set, the same source with `alone_drive_write()`
  returning the scratch path where it returns the staged one, so every
  clean write takes the drive scratch and `prepare_write()` (SHA-256 of
  the binary
  `7d405b2e7b062ecd437fef9c97b771d96866ff2356fe264debbe6f8650bf7134`);
- in the third set, the committed source, `src/array/packed_engine.c`
  of SHA-256
  `19a7da3eb66e0d559be45d96a73902c771cbd80776ae9d3e88fd096e7724b2f0`
  and `src/array/packed_engine.h` of SHA-256
  `57579f596e4bee5fae654b58367d2a89110c75219a491b309a9be7a688f23862`,
  which differ from the first set's in names, comments and the order of
  `word_run_at()`'s arithmetic (SHA-256 of the binary
  `3809babe5e83aa54d0f31a4b0f2db239a29015f786ab0e68a330d53e668cf5fa`).

`include/cm2/cdefs.h` is of SHA-256
`3377501f1e74db0cd6796600fd2389c5b66893f5c8bdf6551a7bb426c52609ca`
throughout. Build and loop counts as in section 23.

**Runs.** Each pass runs one workload at a time, the two binaries back
to back, as `cm2-bench -r 5 -p N WORKLOAD`.

- First set: `array-context` and `array-lls` at 8,192 and 65,536
  processors; passes A and C with the base binary first, B and D with
  the one-pass binary first, and pass E with the base binary first and
  `-b 4000000` at 8,192 processors and `-b 600000` at 65,536.
- Second set: `array-context` at 8,192 and 65,536 processors; four
  passes alternating which binary runs first, then two with `-b
  4000000` and `-b 600000`, the one-pass binary first in the first of
  them.
- Third set: the six workloads of section 23 at 8,192 and 65,536
  processors; pass F with the base binary first, pass G with the
  committed binary first.

**Results: the gain**, in nanoseconds per bundle, base / one-pass:

| Workload, processors | Pass A | Pass B | Pass C | Pass D | Pass E |
|---|---|---|---|---|---|
| `array-context`, 8,192 | 313.1 / 286.3 | 325.6 / 317.8 | 332.1 / 302.7 | 338.8 / 301.9 | 333.5 / 305.7 |
| `array-lls`, 8,192 | 315.3 / 311.2 | 347.7 / 315.6 | 341.3 / 311.9 | 330.6 / 309.5 | 341.2 / 310.0 |
| `array-context`, 65,536 | 1,878.6 / 1,469.8 | 1,783.7 / 1,545.9 | 1,806.5 / 1,504.2 | 1,800.8 / 1,467.5 | 1,859.4 / 1,467.2 |
| `array-lls`, 65,536 | 1,838.2 / 1,562.3 | 1,849.4 / 1,545.4 | 1,828.0 / 1,573.2 | 1,849.5 / 1,576.6 | 1,846.0 / 1,615.8 |

**Results: the staged row**, `array-context`, staged / through the
scratch, in the order the passes ran:

| Processors | 1 | 2 | 3 | 4 | 5 (long) | 6 (long) |
|---|---|---|---|---|---|---|
| 8,192 | 288.6 / 284.3 | 280.9 / 290.2 | 289.5 / 298.7 | 289.4 / 300.2 | 286.8 / 294.9 | 288.8 / 293.5 |
| 65,536 | 1,333.3 / 1,444.1 | 1,374.7 / 1,462.5 | 1,380.4 / 1,490.1 | 1,415.8 / 1,479.5 | 1,362.3 / 1,490.9 | 1,359.5 / 1,452.9 |

**Results: the other workloads**, base / committed:

| Workload, processors | Pass F | Pass G |
|---|---|---|
| `array-context`, 8,192 | 310.5 / 292.1 | 313.0 / 289.5 |
| `array-lls`, 8,192 | 319.7 / 293.2 | 316.8 / 294.2 |
| `array-flip`, 8,192 | 351.8 / 333.3 | 353.2 / 339.5 |
| `array-sections`, 8,192 | 695.3 / 677.9 | 708.2 / 699.7 |
| `array-nop`, 8,192 | 177.3 / 179.0 | 176.0 / 176.2 |
| `array-random`, 8,192 | 13,124.0 / 12,757.9 | 12,967.9 / 12,802.1 |
| `array-context`, 65,536 | 1,703.0 / 1,384.0 | 1,677.8 / 1,385.2 |
| `array-lls`, 65,536 | 1,770.7 / 1,469.9 | 1,774.2 / 1,463.0 |
| `array-flip`, 65,536 | 2,039.9 / 1,766.7 | 2,038.5 / 1,765.3 |
| `array-sections`, 65,536 | 1,813.5 / 1,516.3 | 1,778.3 / 1,531.0 |
| `array-nop`, 65,536 | 444.2 / 433.7 | 431.1 / 434.4 |
| `array-random`, 65,536 | 87,652.8 / 88,697.2 | 85,745.2 / 87,278.9 |

**Results: the loops**, counted as in section 23, the same for both
sources. The pass with the drive and the flippers at the identity, as
a clean write in a bundle the chips take alone runs it, takes 66
instructions for 2 words, 33 a word, whether or not FLAGW names a
plane, against the target of 30 or fewer that the step was set; with
the drive through the flippers, 91 for 2 words, 45.5 a word; the
receive alone, 82 for 4 words, 20.5 a word.

**Findings.**

- `array-context` gains 7.8 to 36.9 ns a bundle at 8,192 processors,
  27.8 ns the median of passes A to E, and 237.8 to 408.8 ns at 65,536,
  333.3 ns the median; `array-lls` gains 4.1 to 32.1 ns, 29.4 ns the
  median, and 230.2 to 304.0 ns, 272.9 ns the median. Section 23
  measured 25.6 to 38.7 ns and 194.1 to 307.0 ns for `array-context` on
  a quieter host. At 8,192 processors four of the five passes give
  `array-context` more than half the estimate's lower end (17.5 ns) and
  one, pass B, less; at 65,536 every pass gives more than half the
  lower end (175 ns). Passes F and G agree: 18.4 and 23.5 ns, 319.0 and
  292.6 ns.
- Staging the clean write's row in the pass gains 64 to 129 ns at
  65,536 processors in all six passes, and 4.7 to 10.8 ns at 8,192 in
  five of them; in the other, pass 1, the scratch path is 4.3 ns
  faster.
- In passes F and G, `array-flip` gains 13.7 to 18.5 ns at 8,192
  processors and 273.2 ns at 65,536 in both; `array-sections` 8.5 to
  17.4 ns and 247.3 to 297.2 ns. `array-nop`, which issues no STORE,
  takes 0.2 to 1.7 ns more at 8,192 processors and 10.5 ns less to
  3.3 ns more at 65,536. `array-random` takes 1.3 to 2.8% less at 8,192
  processors and 1.2 to 1.8% more at 65,536, where the base binary's
  own medians in the two passes differ by 2.2%.
- Under this load the medians at 8,192 processors in the first set lie
  up to 11% above section 23's for the base binary and up to 13% above
  them for the one-pass one, and the passes spread more widely than
  there.

## 24. Bookkeeping by masks

**Measured:** 2026-10-30, 19:56 to 20:05 UTC, and the confirmation
passes 21:32 to 22:02 UTC. Other sessions' work kept
the host's one-minute load average between 9.2 and 25.4 (each pass's
range is given below), a `buck2d` daemon at about one and a half cores
among it when checked before the passes; the fifteen-minute load
average fell from 69 to 45 over the passes, after a burst that took the
one-minute average to 173 twenty minutes before them. Before each
workload of each pass, no `qemu-system`, other `cm2-bench`, `cm2-emu
replay` or test runner was running.

**Purpose.** To measure the bookkeeping by masks of `design-array.md`
§6.18. The packed engine keeps its dirty bits as one 64-bit mask per
section, bit e for element e, in place of one byte per element whose
bit s named section s, and its commit visits the set bits of the
masks' OR in ascending element order, in place of a loop over all 34
elements. The engine operation `covered` returns the mask of the items
a section's step covered, in both engines, and the driver sets the
written bits of the items in the section's writes that the mask or the
section-wide latches complete, visiting set bits and skipping bits
already set, in place of a loop over all 33 items that asked the
engine about each item in the writes. Section 21's profile put the
engine's commit at 17 ns of an `array-context` bundle at 8,192
processors and 32 ns at 65,536, the driver's commit at 23 and 83 ns and
the tracking at 16 and 83 ns, and §6.18 estimated that the masks would
save 20 to 30 ns and 100 to 150 ns of them.

**Sources.** Two builds of `cm2-bench`: the one-pass STORE of section
23.1, commit `61914ff`, exported with `git archive` and built in
`$TMPDIR` (SHA-256 of the binary
`30752a7fdc82b1de10efd5e3e581a93861325e52545ee6f0ac86bb6489d087ba`),
and the same commit with the masks in `src/array/packed_engine.c`
(SHA-256
`160e1ab298804b14ab48cf5e66656c422076ac1a596b67a769362bcad4a143a9`),
`src/array/packed_engine.h` (SHA-256
`dd531ddc9a8781627e6498d65e36d04aef770fd8ed14a3219666bd0081df4189`),
`src/array/ref_engine.c` (SHA-256
`6a18dbeea19e38ab274edb1c1d1b27b5e818f9e87f510ada10b8fb8b2b7af4f6`),
`src/array/array.c` (SHA-256
`a3a8b934cb53960a1c4bcc222bb8ff8f6c89169a199d75a5a50d96a086dd31c7`)
and `src/array/array_impl.h` (SHA-256
`9de9f0d569b34bacb4bf38e66a49c3ac8c7cce8e3807abe2ccdd3074e8f8483c`),
uncommitted, built in its worktree (SHA-256 of the binary
`37f1b390d5e923f33997d0127f183034d9f1d4ee0150aed4c3d8278dc7dd1040`).
The committed source differs from the measured one; the confirmation
passes at the end of this section measure it.

**Build.** `make -j4 build/default/bin/cm2-bench` for each: Apple clang
21.0.0 (clang-2100.3.34.2), `-std=c17 -O2 -g`, no LTO; macOS 27.0.1
(26A434), Darwin 27.0.0, arm64.

**Workloads** (section 21): `array-context`, `array-lls`, `array-flip`,
`array-sections` and `array-nop`, each on one thread under the default
fast-path set, at 8,192 processors, in one section but for
`array-sections`'s four, and at 65,536 in four.

**Runs.** Four passes, each running one workload at a time, the two
binaries back to back:

- pass A, `cm2-bench -r 5 -p N WORKLOAD`, which prints the median of
  five runs, with the base binary first and the default bundle counts,
  about 0.25 s a run;
- pass B, the same with the masks binary first;
- pass C, five single runs of each binary, `cm2-bench -r 1 -b 1000000`
  at 8,192 processors and `-b 300000` at 65,536, alternating base and
  masks, the base first, so that each binary's five runs give a median
  and a spread;
- pass D, `cm2-bench -r 5` with the masks binary first and `-b 4000000`
  at 8,192 processors and `-b 600000` at 65,536, about 0.6 to 2.8 s a
  run at 8,192 and 0.2 to 1.1 s at 65,536.

**Results**, in nanoseconds per bundle, base / masks; pass C gives the
median of the five runs, with their range in parentheses:

| Workload, processors | Pass A [18.5-25.4] | Pass B [9.2-10.4] | Pass C [10.6-23.5] | Pass D [10.8-17.3] |
|---|---|---|---|---|
| `array-context`, 8,192 | 288.2 / 266.3 | 289.9 / 260.4 | 286.0 (283.6-289.4) / 257.0 (255.9-260.7) | 288.8 / 261.8 |
| `array-lls`, 8,192 | 295.3 / 265.5 | 294.8 / 264.7 | 293.3 (293.1-296.0) / 267.8 (262.5-269.2) | 296.4 / 265.4 |
| `array-flip`, 8,192 | 338.9 / 305.2 | 339.3 / 310.7 | 333.9 (331.1-338.8) / 307.0 (302.9-310.8) | 334.2 / 309.4 |
| `array-sections`, 8,192 | 708.8 / 620.0 | 694.9 / 596.2 | 709.7 (694.6-746.5) / 623.9 (602.1-643.0) | 698.8 / 604.9 |
| `array-nop`, 8,192 | 179.7 / 166.1 | 176.7 / 164.3 | 180.3 (178.0-182.2) / 161.9 (159.7-163.2) | 178.6 / 161.9 |
| `array-context`, 65,536 | 1,438.4 / 1,319.4 | 1,410.7 / 1,320.8 | 1,418.5 (1,404.2-1,421.2) / 1,296.0 (1,287.3-1,322.0) | 1,434.1 / 1,314.8 |
| `array-lls`, 65,536 | 1,529.0 / 1,428.4 | 1,490.0 / 1,405.3 | 1,536.3 (1,522.9-1,613.6) / 1,470.6 (1,424.5-1,533.0) | 1,485.5 / 1,380.3 |
| `array-flip`, 65,536 | 1,793.3 / 1,713.7 | 1,767.3 / 1,690.3 | 1,817.3 (1,795.9-1,860.7) / 1,711.9 (1,693.4-1,760.8) | 1,795.7 / 1,718.6 |
| `array-sections`, 65,536 | 1,540.0 / 1,420.7 | 1,563.4 / 1,453.4 | 1,617.2 (1,571.8-1,655.7) / 1,510.3 (1,501.7-1,603.0) | 1,532.4 / 1,442.3 |
| `array-nop`, 65,536 | 438.7 / 396.1 | 439.6 / 401.8 | 456.2 (445.9-465.1) / 405.4 (402.2-409.5) | 442.3 / 396.8 |

**Findings.**

- `array-context` gains 21.9 to 29.5 ns a bundle at 8,192 processors,
  8 to 10%, against §6.18's estimate of 20 to 30 ns, and 89.9 to 122.5
  ns at 65,536, 6 to 9%, against 100 to 150 ns. At 8,192 processors
  every pass gains at least the lower end of the estimate; at 65,536
  passes A, C and D do (119.0, 122.5 and 119.3 ns) and pass B gains
  89.9 ns, below the lower end and above half of it.
- `array-lls` gains 25.5 to 31.0 ns at 8,192 processors and 65.7 to
  105.2 ns at 65,536; `array-flip` 24.8 to 33.7 ns and 77.0 to 105.4
  ns.
- `array-sections`, four sections at 8,192 processors, gains 85.8 to
  98.7 ns, three to four times `array-context`'s gain on one section, and
  90.1 to 119.3 ns at 65,536. The masks take 19 to 23 ns off each
  further section's cost at 8,192 processors (derived pass by pass: the
  gain of `array-sections` less that of `array-context`, over three
  further sections); the base binary's loop over every item ran once
  per clocked section.
- `array-nop`, whose NOPs load no item, gains 12.4 to 18.4 ns at 8,192
  processors and 37.8 to 50.8 ns at 65,536: the base binary's loops
  over every element and every item ran on every bundle.
- No workload slows. In pass C every workload's median falls, and at
  every size and workload the masks binary's five runs lie below the
  base binary's but at 65,536 processors in `array-lls`, where the
  masks binary's slowest run, 1,533.0 ns, lies above two of the base's
  five, and in `array-sections`, where its slowest, 1,603.0 ns, lies
  above one.

**Confirmation on the committed source.** The committed source clears
the dirty masks in `packed_begin_step()` instead of in
`commit_element()` and the discard, so the commit reads the masks
without copying them; `ref_covered()` takes a plane's full coverage
from the item table, and the rest differs in comments and one
initializer. It is `src/array/packed_engine.c` of SHA-256
`fe455c1c78ab6458a7f91196d8d34397347d12ef88f9a5f1db8a423aaf59f87d`,
`src/array/packed_engine.h` of SHA-256
`1c584ba5c3e1e5352218232630aa25c0328751538eeb25680db2c9207d1d7402`,
`src/array/ref_engine.c` of SHA-256
`08a44570cdf9169d888f4db769eb1dd89121798967780abcb041eb322c0edfb2`,
`src/array/array.c` of SHA-256
`5c04b7502f3304a6851c1f37800f011192352a34a700e45ab5ae2a39ed4c0948` and
`src/array/array_impl.h` unchanged (SHA-256 of the binary
`eb41fe97c0503371746ebdcca529969f2cfef7784e14696b4f0ab678b29c75d7`),
built as above. Pass E ran `array-context` and `array-nop` at both
sizes, `cm2-bench -r 5`, the base binary first; pass F the same with
the committed binary first, at a one-minute load average of 12.6 to
13.0. Pass F's last workload waited 25 minutes for another session's
sanitizer run to finish and ran at 8.0. Pass G, at 9.0 to 9.6, repeated
`array-context` at 65,536 processors, `-r 5` each, in the order base,
committed, committed, base, then measured, committed, committed,
measured, base, the measured binary being the one of the table above.

| Workload, processors | Pass E, base / committed | Pass F, committed / base |
|---|---|---|
| `array-context`, 8,192 | 297.3 / 264.0 | 261.6 / 294.6 |
| `array-nop`, 8,192 | 183.8 / 164.4 | 162.6 / 177.0 |
| `array-context`, 65,536 | 1,421.9 / 1,330.2 | 1,289.3 / 1,351.2 |
| `array-nop`, 65,536 | 441.7 / 391.4 | 394.5 / 447.4 |

Pass G, `array-context` at 65,536 processors: base 1,392.6, committed
1,328.7 and 1,327.6, base 1,409.8; then measured 1,304.6, committed
1,287.9 and 1,305.2, measured 1,317.1, base 1,406.5.

- The committed binary takes 261.6 to 264.0 ns an `array-context`
  bundle at 8,192 processors and 162.6 to 164.4 ns an `array-nop` one,
  inside the measured binary's medians above (257.0 to 266.3 and 161.9
  to 166.1 ns); at 65,536, 391.4 to 394.5 ns for `array-nop`, below
  them, and 1,287.9 to 1,330.2 ns for `array-context`, against 1,296.0
  to 1,320.8. In pass G's second half, the committed and measured
  binaries alternate within 30 ns of each other, 1,287.9 to 1,317.1 ns.
- `array-context` gains 33.0 and 33.3 ns at 8,192 processors. At
  65,536 it gains 91.7 ns in pass E, 61.9 in pass F, 63.9 and 82.2 ns
  against pass G's first two base runs and 101.3 to 118.6 against its
  last: the base binary's medians there, 1,351.2 to 1,421.9 ns, spread
  more than the committed binary's. `array-nop` gains 14.4 and 19.4 ns,
  and 50.3 and 52.9 ns.
- Taken with passes A to D, the gain at 65,536 processors spans 61.9
  to 122.5 ns over nine comparisons, four of them at or above the lower
  end of the estimate, 100 ns, and every one above half of it. At
  8,192 processors it spans 21.9 to 33.3 ns, every comparison at or
  above the lower end, 20 ns. On `array-context` and `array-nop`, the
  two workloads of passes E and F, the committed binary is as fast as
  the measured one (passes E and F against the table above, and pass G
  for `array-context`), so the change of source does not move their
  result; the spread at 65,536 processors is the base binary's. The
  other three workloads were not re-measured on the committed source.

## 25. The one-pass rule: strobes, the router's reads and writes, SPRINT's words

**Measured:** 2026-10-30. The benchmark passes ran from 21:16 to 21:19
UTC; other sessions' work kept the host's one-minute load average
between 8.2 and 15.3, the fifteen-minute one between 77 and 89. The base's
replay ran from 21:00 to 21:02 UTC, under a one-minute load average
above 100, and the change's from 21:20 to 21:22 UTC, under one near
12. Before each benchmark
workload the pass checked that no `qemu-system`, other `cm2-bench`,
`cm2-emu replay` or test runner was running; the replays ran one at a
time, with no benchmark beside them.

**Purpose.** To measure the one-pass rule of `design-array.md` §6.12,
which takes a bundle onto the packed engine's one-pass step whenever
the step bus by bus would call no part's rows, drive or resolve hook in
it, against the owner test it replaces, which kept every bundle another
owner takes part in on the step bus by bus: what a strobe costs on
either step, what the router's `llsr` and SPRINT's constants gain, that
SPRINT's lane-moving words and the bundles the owner test already
admitted cost no more, and what share of a recorded session's stepped
bundles the one-pass step takes.

**Sources.** The base is commit `6c1ced0`, exported with `git archive`
and built in `$TMPDIR` (SHA-256 of `cm2-bench`
`4ac9b2267c9681696b4a62c7e2c5fbf024fdc5d0c3efda4086c9cfd9fafe9145`).
The change is commit `debb251`, the lane gate, with the admission, the
driver and the one-pass light inputs on top of it, uncommitted when
measured: `src/array/array.c` of SHA-256
`f32d5c1f9e8e5ff3ec4078e3a7be232cd67775b221974eda53945becbcb2e64f`,
`src/array/decode.c`
`2302331efe5af6aab1f2dd08acab0fa098b41d50fb3d3c791c27429034a06f67`,
`src/array/packed_engine.c`
`d343543f95863b7f7fc96453d696df1318cfd2ce3493c18bfd7a81d4ffc58dd6` and
`src/array/array_impl.h`
`29ea3420f316f30eab1b5a7ea7509d74fb65f55053c348bb00bd4b0b460e00e2`,
the four as committed in `80fc0ca`, and `src/array/array_types.h`
`ce4b4ef58933ecca1c40e0407fd7909badfdafea4571a7c29026d1a1bb247874`
as committed there
(SHA-256 of `cm2-bench`
`3751793dfecd58df3f4c8f583e724128f722629ad96072403e9f2845ebdd24a1`).
The replay used the recording of session D of
`historical/qemu/runs/apps-1/` (`recordings/D.rec.zst`, decompressed
with `zstd -d --long=27`; SHA-256 of the recording
`a01a458e10b736c11be9cd0a491e7795b22b17a5085500d20f230e30d565fcdb`):
cold boot of an 8,192-processor machine on one sequencer, then C*'s
`fadd.cs` on the CM and under `cs -sim` and Getting Started's `add.cs`.
For the replay each tree's `tools/cm2-emu/replay.c` was patched in
`$TMPDIR`, and in no tree kept, to print the array's path counters,
read through `cm2_array_read()`, on standard error after the replay.

**Build.** `make -j8 build/default/bin/cm2-bench
build/default/bin/cm2-emu` in each tree: Apple clang 21.0.0
(clang-2100.3.34.2), `-std=c17 -O2 -g`, no LTO; macOS 27.0.1 (26A434),
Darwin 27.0.0, arm64, Apple M4 Max.

**Workloads** (`design-array.md` §12.4): `lights-strobe`, whose mixes
put a STORE every N bundles into `array-lls`'s adds, with LATCH-LED
and without it, the baseline, for N = 2, 10, 100, 1,000 and 24,000;
`router-llsr`; `sprint-constant`, an LBL, an LBH and an SOP that stores
the bypass; `sprint-transpose`, whose SOPs move lanes; and `array-lls`.
Each at 8,192 processors in one section and at 65,536 in four, on one
thread under the default fast-path set.

**Runs.** Two passes, each running one workload at a time on the two
binaries back to back, as `cm2-bench -r 5 -p N WORKLOAD`, which prints
the median of five runs: pass C with the base binary first, pass D with
the change's first. A strobe's cost is twice the difference between
`lights-strobe/2` and `lights-base/2`, since one bundle in two strobes.
Then `cm2-emu replay D.rec` with each tree's patched build, default
fast paths, each timed by `time -p`.

Two earlier passes, A and B, ran the same commands on an earlier form
of the change whose admission sat in `array.c` and called
`array_chips_action()` in `decode.c` once per rank and test, and asked
every part rather than those whose hooks the step calls. They gave
`array-lls` 5 to 9% more time than the base, and a `sample(1)` profile
of `array-lls` at 65,536 processors showed the admission and the lane
rule at 6.0% of the samples against the base's 3.9%; the measured
source asks the chips' actions in one call into `decode.c`
(`array_chips_declare_alone()`) and only the hooked parts. The other
workloads of passes A and B agree with passes C and D within the
spread below.

**Results** (ns per bundle; pass C, then pass D):

| Workload | Processors | Base | Change |
|---|---|---|---|
| `lights-base/2` | 8,192 | 310.9, 318.6 | 321.0, 316.4 |
| `lights-strobe/2` | 8,192 | 8,811.7, 9,100.4 | 416.0, 418.4 |
| `lights-base/10` | 8,192 | 319.9, 311.8 | 315.2, 313.2 |
| `lights-strobe/10` | 8,192 | 2,103.2, 2,023.7 | 338.1, 326.8 |
| `lights-base/100` | 8,192 | 315.8, 303.8 | 313.8, 302.7 |
| `lights-strobe/100` | 8,192 | 494.4, 487.7 | 310.6, 309.5 |
| `lights-base/1000` | 8,192 | 303.4, 303.9 | 302.0, 307.2 |
| `lights-strobe/1000` | 8,192 | 325.6, 321.5 | 298.3, 303.2 |
| `lights-base/24000` | 8,192 | 308.8, 302.8 | 312.0, 309.4 |
| `lights-strobe/24000` | 8,192 | 304.7, 303.6 | 300.7, 308.8 |
| `router-llsr` | 8,192 | 48,695.8, 48,553.0 | 43,969.8, 43,802.1 |
| `sprint-constant` | 8,192 | 20,642.5, 19,754.2 | 6,957.1, 7,009.4 |
| `sprint-transpose` | 8,192 | 24,599.2, 25,089.0 | 25,009.0, 24,524.8 |
| `array-lls` | 8,192 | 306.6, 302.0 | 311.5, 308.4 |
| `lights-base/2` | 65,536 | 1,493.0, 1,469.0 | 1,581.9, 1,554.6 |
| `lights-strobe/2` | 65,536 | 71,907.5, 70,161.1 | 2,321.3, 2,302.7 |
| `lights-base/10` | 65,536 | 1,524.8, 1,510.2 | 1,553.7, 1,556.1 |
| `lights-strobe/10` | 65,536 | 15,568.7, 15,129.8 | 1,699.5, 1,690.2 |
| `lights-base/100` | 65,536 | 1,538.5, 1,510.9 | 1,555.3, 1,550.3 |
| `lights-strobe/100` | 65,536 | 2,964.8, 2,899.6 | 1,593.3, 1,590.0 |
| `lights-base/1000` | 65,536 | 1,526.5, 1,513.6 | 1,577.7, 1,535.6 |
| `lights-strobe/1000` | 65,536 | 1,695.3, 1,685.7 | 1,581.7, 1,535.1 |
| `lights-base/24000` | 65,536 | 1,555.1, 1,534.4 | 1,587.9, 1,550.6 |
| `lights-strobe/24000` | 65,536 | 1,553.3, 1,518.0 | 1,575.1, 1,538.6 |
| `router-llsr` | 65,536 | 401,705.5, 395,095.5 | 360,770.9, 355,087.9 |
| `sprint-constant` | 65,536 | 163,530.6, 160,015.4 | 53,501.0, 53,374.9 |
| `sprint-transpose` | 65,536 | 192,287.3, 197,276.9 | 189,417.4, 193,033.9 |
| `array-lls` | 65,536 | 1,491.5, 1,517.1 | 1,537.8, 1,532.8 |

**Results: the replay.** Both builds reproduced every reply and the END
record (exit status 0) over 6,611,100,712 cycles, of which the array
stepped 25,910,667 serially, none in parallel and none fused; the rest
the idle and active shortcuts skipped.

| Build | `chips-alone-bundles` | Share of `serial-bundles` | Wall clock |
|---|---|---|---|
| base | 22,932,337 | 88.51% | 99.8 s |
| change | 23,117,381 | 89.22% | 99.6 s |

**Findings.**

- A strobe costs 17.0 and 17.6 µs on the step bus by bus at 8,192
  processors and 137.4 and 140.8 µs at 65,536, which the base pays for
  every strobe; on the one-pass step it costs 190 and 204 ns and 1.48
  and 1.50 µs, within the lights' budget of 2 µs at 4,096 lights
  (`design-panel.md` N3). At N = 1,000 and 24,000 the difference from
  the baseline lies within the spread of the baselines themselves.
- `router-llsr` takes 9.7 and 9.8% less at 8,192 processors and 10.2
  and 10.1% less at 65,536: its LOADA with BSEL, one bundle of four,
  saves about 19 µs and 160 to 164 µs.
- `sprint-constant` takes 66.3 and 64.5% less at 8,192 processors and
  67.3 and 66.6% less at 65,536: its LBL and LBH, two bundles of three,
  take the one-pass step and cost little beside the SOP that stores,
  which keeps its step. `sprint-transpose` changes by -2.3 to +1.7%,
  within the passes' spread.
- `array-lls` takes 1.6 and 2.1% more at 8,192 processors (4.9 and
  6.4 ns) and 3.1 and 1.0% more at 65,536 (46.3 and 15.7 ns), in four
  sections: the admission runs once per clocked section at issue. The
  baselines of `lights-strobe`, which strobe nowhere, take -1.5 to
  +3.2% more at 8,192 processors and 1.1 to 6.0% more at 65,536, the
  most at N = 2; the admission and the step's loops over the lights'
  and parts' receives are all that differs for them, as for
  `array-lls`.
- In the replayed session the one-pass step takes 185,044 more of the
  serially stepped bundles, 0.71% of them: 89.22% against 88.51%. The
  wall clocks, measured once each under different loads, show no gain
  beyond their noise. An earlier form of the change, replayed from
  20:58 to 21:00 UTC, counted the same 23,117,381 bundles.

### 25.1 The admission's cost after its split into two predicates

**Measured:** 2026-10-30, from 23:14 to 23:15 UTC, at a one-minute load
average between 7.2 and 8.4. Before the passes no `qemu-system`, other
`cm2-bench`, `cm2-emu replay` or test runner was running.

**Purpose.** To measure again what the admission costs bundles the
owner test already admitted, after the admission became two predicates
(`step_calls_part_hook()` and `chips_pass_computes()`), read the chips'
declarations through `array_chips_declared()`, which `declares_bus()`
also uses, and stopped asking further sections once one refuses the
bundle, and after the clearing of the light inputs stopped computing
the range of a section without the lights' action.

**Sources.** The base is commit `6c1ced0` again, exported with `git
archive` and built in `$TMPDIR` (SHA-256 of `cm2-bench`
`9cac10ca0c65ad8b1ac1d04230be318051de02a02abc3a68408632b0d85e1bb7`; the
build differs from §25's base binary only by its path). The change is
the working tree on top of commit `aa64327`: `src/array/array.c` of
SHA-256
`e57ebb74a66cd310cb4e32027822adbb3ebb8888a6c38fe34a62803b09cef37e`,
`src/array/decode.c`
`f83ca2d4d794d745631272c2a5434c1e535a4abdc976f1de319e522f28e2e914`,
`src/array/array_impl.h`
`9f524e930c7e3dddeb0b76a8d8204a33e5ef13dc9a41a17ea2b55593547f55ae`,
`src/array/packed_engine.c` and `src/array/array_types.h` as in §25
(SHA-256 of `cm2-bench`
`f686d1c5ee9b74be9d0437813e62909345ca04deb5bebdd99aeec2ceeed40f0d`).
Build, compiler and host as in §25.

**Runs.** `cm2-bench -r 5 -p N WORKLOAD` for `array-lls` and
`array-context` at 8,192 processors in one section and 65,536 in four,
default fast paths, one thread: pass E with the base binary first,
pass F with the change's first, each workload on the two binaries back
to back.

**Results** (ns per bundle; pass E, then pass F):

| Workload | Processors | Base | Change |
|---|---|---|---|
| `array-lls` | 8,192 | 299.9, 297.0 | 301.2, 301.0 |
| `array-lls` | 65,536 | 1,500.9, 1,565.3 | 1,554.4, 1,548.8 |
| `array-context` | 8,192 | 292.7, 296.2 | 293.7, 295.7 |
| `array-context` | 65,536 | 1,454.9, 1,423.6 | 1,446.5, 1,451.8 |

**Findings.**

- `array-lls` takes 0.4 and 1.3% more at 8,192 processors (1.3 and
  4.0 ns), against 1.6 and 2.1% in §25. At 65,536 processors the two
  passes disagree in sign, +3.6 and -1.1%, as the base's own two
  results differ by 4.3%: the residue there lies within the passes'
  spread.
- `array-context` changes by +0.3 and -0.2% at 8,192 processors and
  by -0.6 and +2.0% at 65,536, within the same spread.

## 26. What a stream socket pair's send buffer holds

**Measured:** 2026-10-30 at 15:32 PDT (22:32 UTC), one run of the probe
below on the primary host, shared with other work (one-minute load
average about 19). Nothing below is a time. An earlier run that day, at
10:23 PDT, of a first form of the probe, which stopped at the first
partial write and wrote 1,048-byte messages in place of 4,144-byte ones,
gave the same bytes for 3,096-byte messages.

**Purpose.** To ground `design-framebuffer.md` §7.5: whether the front
panel's channel, a stream socket pair (`design-panel.md` §6.4), can
take a whole picture of tiles in about two panel frames without its
writer ever blocking, and what send buffer it can ask for. The messages
are the sizes of the channel's RGB-TILE, 3,096 bytes, and of its FRAME,
4,144 bytes.

**Sources.** `research/launcher/sndbufprobe.rb`, SHA-256
`265c88b252e77893f445fb621a978c77da3c9f1cf1fc7d0e685a987ede6f74a9`.

**Tools.** Homebrew Ruby 4.0.7, on the primary host (Apple M4 Max,
macOS 27.0.1 build 26A434, Darwin 27.0.0). The kernel's limits, read
with `sysctl`: `kern.ipc.maxsockbuf` 8,388,608, and
`net.local.stream.sendspace` and `net.local.stream.recvspace` 8,192
each, the defaults of a local stream socket.

**Run.** In the tree's root:

```sh
ruby --disable-gems research/launcher/sndbufprobe.rb
```

**Results:** for each requested SO_SNDBUF, on a fresh pair whose other
end nothing reads, the size read back and the bytes the writing end
took, through any partial write, until a nonblocking write returned
EAGAIN, which every probe reached:

| Requested | Read back | Taken in 3,096-byte messages | Taken in 4,144-byte messages |
|---|---|---|---|
| 65,536 | 65,536 | 65,016 | 65,536 |
| 1,048,576 | 1,048,576 | 1,048,576 | 1,048,432 |
| 2,097,152 | 2,097,152 | 2,095,992 | 2,096,864 |
| 4,194,304 | 4,194,304 | 4,194,304 | 4,193,728 |
| 8,388,608 | 8,388,608 | 8,387,064 | 8,387,456 |
| 16,777,216 | 8,388,608 | 8,387,064 | 8,387,456 |

**Findings.**

- setsockopt accepts every request, and the kernel grants it up to
  `kern.ipc.maxsockbuf`, 8 MiB; a larger request reads back as 8 MiB.
- With nothing reading, the writing end takes within one message of
  the granted size before a write would block: the send buffer, not
  the peer's receive buffer of 8,192 bytes, bounds what the pair holds.
- A probe has at most one partial write, the last write that takes any
  bytes; three of the twelve have one (65,536 bytes in 4,144-byte
  messages, 1 MiB and 4 MiB in 3,096-byte messages), and after it the
  next write returns EAGAIN. The panel's outbox finishes every message
  it starts (`design-panel.md` §6.4).
- A 4 MiB buffer holds a whole 1,280 × 1,024 picture in RGB tiles,
  3,962,880 bytes of messages, with 231,424 bytes to spare, room for 55
  frames of lights of 4,144 bytes. The rate at which the viewer drains
  the pair, and the writer's cost per tile, are not measured here.

## 27. The bundles the packed engine still steps bus by bus in recorded sessions

**Measured:** 2026-10-31 UTC. The instrumented replays ran from 00:43
to 01:33, the overhead check from 01:33 to 01:36, the benchmarks from
01:36 to 01:38 and the replays with the WDS sample from 01:39 to 01:53.
Other sessions' work kept the host's one-minute load average between
4.5 and 9.8 during the replays and between 7.0 and 8.0 during the
benchmarks; the table of replays gives each one's load at its start.
Before each build, replay and benchmark workload the scripts checked
that no test runner, `cm2-bench`, `cm2-emu replay` or `qemu-system` of
another session was running, matching each pattern at the start of the
command line, and waited while one was. The replays ran one at a time
under `nice -n 5`.

**Purpose.** To find which bundles of recorded sessions the packed
engine's one-pass rule (`design-array.md` §6.12, invariant I20,
decision D36) still leaves on the step bus by bus, why, and how much
host time they take. The measurement informs whether to design a fast
path for bundles that latch on the cube wires. It asks three things:
what share of the slow path's host time those bundles take; the most a
latching fast path could save if it ran at about the one-pass step's
cost; and what takes the rest.

**Sources.** cm2 commit `80fc0ca`, the one-pass rule as implemented on
a branch then in review, exported with `git archive` into `$TMPDIR`
and built there. That commit is not on master: the rule landed rebased
onto the bookkeeping by masks (section 24) as `6e72336` and `7ceecde`,
followed by review changes (`c5c9aa8`, `1b95d3a`) that change which
bundles take the one pass in no default configuration. Two throwaway patches were applied to the export and
kept in no tree:

- The first patch has SHA-256
  `d5b4bedfb0387c3a7bb3864d681ab5579e0985ef6dbf101ce6fd10b3669b375f`:
  249 lines of unified diff against `src/array/array.c` and
  `tools/cm2-emu/replay.c`. It renames `execute_bundle()` and wraps it.
  - For a bundle the one-pass step takes, the wrapper counts it and adds
    the host time of the call, read with `mach_absolute_time()` before
    and after.
  - For any other bundle, the wrapper first gathers, from the decoded
    bundle alone and over every clocked section:
    - the reasons the admission refuses it (listed below);
    - the CUBE-CNTL codes, and which of them latch;
    - the opcodes;
    - the parts that give per-node rows, declare a bus or read the lanes;
    - whether a section runs a ROUTE;
    - whether SPRINT acts with memory traffic, meaning an action that
      declares node rows, a memory bus or a memory read.

    Then it times the call the same way and adds the count and the time
    to a table keyed by all of these.
  - The timed span is the whole of `execute_bundle()`: the step, its
    commit and any stop. The decode at issue lies outside it on both
    steps.
  - `cm2-emu replay` times `fe_replay()` the same way and prints the
    table on standard error after the replay.
- The second patch has SHA-256
  `a6d24dfa5d8ec6676519afe9768834c3cd78739f4836f322e5983b62e776bf1a`:
  66 lines on top of the first. It adds three facts to the key of a
  latching bundle, read through the engine's `read` operation from the
  state before the step:
  - the WDS of chips 0 and 1;
  - whether none, some or every chip of the clocked sections has WDS 19,
    the router's wires.

The patch tests each reason with the admission's own functions:
`array_chips_action()`, `declares_bus()`, `array_part_reads_lanes()`,
`array_lane_rules_open()`, the cycle's `node_rows_parts` and the
bundle's latching. A bundle's class is the first of its reasons in the
order below. That order is the admission's order of tests, but taken
over every clocked section at once rather than section by section:

1. latch: some clocked section's CUBE-CNTL code latches;
2. node rows: a part gives per-node rows;
3. ROUTE: the chips' opcode action is a ROUTE, which drives memory
   lanes and reads the router's values;
4. cube send: the chips' cube action declares the cube pins, a heard
   send, which also reads the router's values;
5. other value condition: another action of the chips drives a bus and
   reads a part's values;
6. part declares a bus: a part whose hooks the step calls declares one;
7. part reads the lanes: such a part's action declares a memory read;
8. lane rule open;
9. anything else.

The same export was also built without the patches. Its `cm2-emu`
(SHA-256
`1ce9a8dd6779026c63ca917d8410624f003287d18bdc079c87946354fe3a90db`) is
the overhead check's baseline. Its `cm2-bench` (SHA-256
`7c15de01c3cd81a8389943a4a21f1e8412432efe7fed5c0641d7485d179c9db6`)
ran the benchmarks. The instrumented `cm2-emu` has SHA-256
`7af2bf62bada9cd93b9e3153b398b5285e139fca23576612549b605a3e87d61b`;
with the second patch, the SHA-256 is
`3adab60768b1d47191c4a469b4132f732440d5f271f142e41341b057271db2a2`.

**The recordings.** Each lies under `historical/qemu/runs/` and was
decompressed into `$TMPDIR` with zstd 1.5.7 (`zstd -d --long=27`). Each
matched the SHA-256 that its run's README or
`recordings/SHA256-uncompressed` gives. Every session ran on 8,192
processors in one section on one sequencer. F had a WTL3132 FPU; the
others had none.

| Name | Recording | What the session ran (its run's README) | Records | SHA-256 of the decompressed recording |
|---|---|---|---|---|
| D | `apps-1/recordings/D.rec.zst` | cold boot; C*'s `fadd.cs` on the CM and under `cs -sim`; Getting Started's `add.cs` | 7,670,350 | `a01a458e10b736c11be9cd0a491e7795b22b17a5085500d20f230e30d565fcdb` |
| F | `apps-1/recordings/F.rec.zst` | on the WTL3132 machine: `fdiv2`, `fadd` and `matmulp` | 11,780,855 | `7cb85a632d567127f6e93750b314646aeba8d55a56f931698b92295f2ed8649b` |
| X | `apps-1/recordings/X.rec.zst` | network and X checks; the graphics programs compiled; `fdiv` on the CM and under `cs -sim`; julia and life started, nothing drawn | 9,326,572 | `87c0adaefffecd7703a54bc38c0f044a413cdf84a82485ac0f90edfd20ed8bd1` |
| X2 | `apps-1/recordings/X2.rec.zst` | C*'s julia, life, lifealt and julia60, `cmdisplay-cbars` and `cmdisplay-grid` over X; *Lisp's ramp; the 3-bit image in rainbow colours, which stopped the machine | 84,253,423 | `80c3bcd9edd3526a44e0568463d8e7636a13dae54754b8c65cb2a6cbeaaaf7c8` |
| X3 | `apps-1/recordings/X3.rec.zst` | *Lisp's ramp, then the 3-bit image in grey, which stopped the machine | 2,635,971 | `77d99dee8bb072f98e08bb0267bfe00fef108afde05aced41abf8ee422e2ab17` |
| X5 | `apps-1/recordings/X5.rec.zst` | the 3-bit image step by step; *Graphics' `checkerboard` and `test-draw-circles`; `display-biomorphs`, which stopped the machine | 4,361,522 | `6abd946c519b6e9fb3f51806694ea3887a729136c3df0c192296eb63eb7d61fd` |
| B | `apps-1/recordings/B.rec.zst` | *Lisp's examples, determinants, definitions examples, automaton and tutorial in `starlisp-ts`, up to the stop in the definitions examples | 6,867,594 | `5cc8afa9c27ca8f8be2609a978c1639181a0414e74ad8b5b422d12aeecf1818e` |
| B5 | `apps-1/recordings/B5.rec.zst` | UIC's primes; `starlisp-ts` with determinants, automaton, tutorial and definitions examples; `starlisp` with the examples and the automaton; chapter 2.5's steps, which stopped the machine | 32,536,347 | `a0ea5802cf752ba121065a046460a70563b955b34daac29df9786907f77670f2` |
| V | `uccsa-1/recordings/V.rec.zst` | chapter 2.5's deferred-error example to its end, then `pref`, `*set` and `*sum` | 2,784,409 | `60d5a8dc9bc321d3b05c2f1b1d0affb02ed69be504f73735ba6db2d28cab0d48` |
| Y | `xephyr-1/recordings/Y.rec.zst` | *Graphics on an 8-bit PseudoColor Xephyr screen: ramp, grey and rainbow images, checkerboard, circles, biomorphs, redraws, 24-bit attempts | 34,805,478 | `7342cfe3e0bb5a582f45f845882a4de5d6d484881b60c474369c79c63b0cb66b` |

No recording of a 65,536-processor session replays on the measured
build, which reads recording format version 3:

- The only 65,536-processor recordings in the runs' `recordings/`
  directories are starlisp-3's `fix64k` and starlisp-4's `w64` and
  `n6-64`. All three name version 2 in their headers.
- So do the other recordings decompressed from starlisp-2, starlisp-3,
  starlisp-4 and fpu-1: `starlisp-2/fix8k`, `starlisp-3/diag` and
  `fix8k`, `starlisp-4/w8` and `n6`, and `fpu-1/fs64F`.
- The version-3 recordings found, those of apps-1, uccsa-1 and
  xephyr-1, are all of 8,192-processor sessions.
- A replay of `starlisp-3/fix8k` was refused before it replayed
  anything.

The 65,536-processor figures below are therefore an estimate from the
benchmarks.

**Build.** `make -j4 build/default/bin/cm2-emu` (and `cm2-bench`) in
each tree: Apple clang 21.0.0 (clang-2100.3.34.2), `-std=c17 -O2 -g`,
no LTO; macOS 27.0.1 (26A434), Darwin 27.0.0, arm64, Apple M4 Max.
`mach_absolute_time()`'s timebase was 125/3 ns a tick (24 MHz). In a
separate loop of 10^8 calls, five trials, one call cost 5.64 to 5.73 ns.

**Runs.**

1. Each recording once with the first build, as `nice -n 5
   /usr/bin/time -p cm2-emu replay REC` under the default fast paths, in
   the order X3, D, X5, V, X, F, Y, B, B5, X2.
2. The overhead check: X3 once with the uninstrumented build, then X5
   with the uninstrumented and the instrumented build alternately, twice
   each.
3. The benchmarks.
4. X3, X5, B, F and Y with the second build. Its counts per class equal
   the first build's. Its times are used only for the split by WDS.

**Results: the replays' outcome.** D, F, X, V and Y reproduced every
record and END (exit status 0). X2, X3, X5, B and B5 reproduced every
record but the last, END. Its run field differs: "run differs: recorded
0, replayed 1".

Each of those sessions ended in the sequencer stop `nvm-access`, on a
read of register 3. The measured source answers that read with
0xFFFFFFFF instead of stopping (commit `45518f2`, an ancestor of
`80fc0ca` made after the sessions). The uninstrumented build stopped
with the same message at the same record for X3 and X5. The counts
below cover each whole session.

**Results: the bundles by step.** The replay time is in-process, the
span of `fe_replay()`; `time -p`'s real time lay within 0.02 s of it.
Bus-by-bus time is the host time of `execute_bundle()` for the bundles
the step bus by bus took:

| Name | Load at start | Replay (s) | Bundles | One-pass | Bus by bus | One-pass mean (ns) | Bus-by-bus mean (µs) | Bus-by-bus time (s, % of replay) |
|---|---|---|---|---|---|---|---|---|
| D | 9.28 | 99.0 | 25,910,665 | 23,117,379 | 2,793,286 | 113 | 25.3 | 70.7 (71.4%) |
| F | 7.54 | 261.0 | 44,941,100 | 37,420,133 | 7,520,967 | 231 | 29.8 | 224.0 (85.8%) |
| X | 9.20 | 35.2 | 20,614,029 | 20,590,173 | 23,856 | 131 | 26.1 | 0.6 (1.8%) |
| X2 | 5.81 | 1,697.1 | 1,244,087,813 | 1,226,815,559 | 17,272,254 | 236 | 50.9 | 879.9 (51.8%) |
| X3 | 9.74 | 8.5 | 6,052,857 | 6,002,512 | 50,345 | 162 | 46.6 | 2.3 (27.6%) |
| X5 | 7.17 | 41.4 | 17,886,927 | 17,370,908 | 516,019 | 227 | 44.9 | 23.2 (55.9%) |
| B | 7.44 | 71.5 | 16,965,048 | 15,794,448 | 1,170,600 | 492 | 43.6 | 51.0 (71.3%) |
| B5 | 6.53 | 255.9 | 113,251,712 | 109,046,546 | 4,205,166 | 270 | 35.3 | 148.5 (58.0%) |
| V | 9.77 | 7.7 | 5,823,912 | 5,814,760 | 9,152 | 130 | 26.9 | 0.2 (3.2%) |
| Y | 4.77 | 444.9 | 359,913,047 | 355,151,734 | 4,761,313 | 187 | 39.9 | 189.8 (42.7%) |

Over all ten replays, 2,922.3 s in all:

- the one-pass steps took 412.3 s;
- the steps bus by bus took 1,590.3 s, 54.4%.

**Results: the classes.** No bundle fell in the classes cube send,
other value condition, lane rule open or anything else. Over all ten
replays every bus-by-bus bundle had one of these reason sets:

- latch with cube send, 15,450,162 bundles;
- latch with cube send and a part reading the lanes, 2,727,202, all of
  them SPRINT;
- ROUTE with the router reading the lanes, 6,216,264;
- a part declaring a bus, alone, 1,759,391;
- a part declaring a bus, with node rows, 769,960;
- a part reading the lanes, alone, 11,282,179;
- a part reading the lanes, with node rows, 117,800.

The parts were these:

- node rows: SPRINT in every bundle;
- reading the lanes: SPRINT, except the router under a ROUTE;
- declaring a bus: SPRINT, except 32 to 384 READ bundles a session
  under the matrix board.

The part-reads-the-lanes class is mostly NOP cycles with SPRINT acting.
The latching bundles used only codes 2 and 3, which send from one cube
group and latch into the other. Each had one clocked section; their
opcodes were STORE, LOADB, NOP and RUG.

| Name | Class | Bundles | Host time (s) | Mean (µs) | % of bus-by-bus time | % of replay |
|---|---|---|---|---|---|---|
| D | latch | 3,938 | 0.11 | 28.5 | 0.2 | 0.11 |
| D | ROUTE | 2 | 0.00 | 93.7 | 0.0 | 0.00 |
| D | part declares a bus | 84,646 | 2.06 | 24.3 | 2.9 | 2.08 |
| D | part reads the lanes | 2,704,700 | 68.52 | 25.3 | 96.9 | 69.20 |
| F | latch | 1,922,262 | 54.10 | 28.1 | 24.2 | 20.73 |
| F | node rows | 10,304 | 0.38 | 37.1 | 0.2 | 0.15 |
| F | ROUTE | 76,057 | 6.57 | 86.4 | 2.9 | 2.52 |
| F | part declares a bus | 654,145 | 15.82 | 24.2 | 7.1 | 6.06 |
| F | part reads the lanes | 4,858,199 | 147.13 | 30.3 | 65.7 | 56.38 |
| X | latch | 14,586 | 0.40 | 27.2 | 63.6 | 1.13 |
| X | ROUTE | 3 | 0.00 | 85.2 | 0.0 | 0.00 |
| X | part declares a bus | 3,063 | 0.07 | 22.4 | 11.0 | 0.20 |
| X | part reads the lanes | 6,204 | 0.16 | 25.4 | 25.3 | 0.45 |
| X2 | latch | 9,740,560 | 388.32 | 39.9 | 44.1 | 22.88 |
| X2 | node rows | 691,520 | 25.21 | 36.5 | 2.9 | 1.49 |
| X2 | ROUTE | 4,836,990 | 415.13 | 85.8 | 47.2 | 24.46 |
| X2 | part declares a bus | 348,404 | 8.20 | 23.5 | 0.9 | 0.48 |
| X2 | part reads the lanes | 1,654,780 | 43.07 | 26.0 | 4.9 | 2.54 |
| X3 | latch | 31,502 | 1.17 | 37.0 | 49.6 | 13.68 |
| X3 | node rows | 1,648 | 0.06 | 36.8 | 2.6 | 0.71 |
| X3 | ROUTE | 11,102 | 0.97 | 87.0 | 41.1 | 11.34 |
| X3 | part declares a bus | 1,445 | 0.03 | 23.8 | 1.5 | 0.40 |
| X3 | part reads the lanes | 4,648 | 0.12 | 26.1 | 5.2 | 1.42 |
| X5 | latch | 377,280 | 13.99 | 37.1 | 60.4 | 33.76 |
| X5 | node rows | 7,080 | 0.25 | 35.3 | 1.1 | 0.60 |
| X5 | ROUTE | 98,803 | 8.12 | 82.1 | 35.0 | 19.58 |
| X5 | part declares a bus | 9,825 | 0.23 | 23.0 | 1.0 | 0.54 |
| X5 | part reads the lanes | 23,031 | 0.59 | 25.6 | 2.5 | 1.42 |
| B | latch | 648,870 | 23.73 | 36.6 | 46.5 | 33.20 |
| B | node rows | 39,304 | 1.27 | 32.3 | 2.5 | 1.78 |
| B | ROUTE | 268,180 | 20.41 | 76.1 | 40.0 | 28.56 |
| B | part declares a bus | 161,897 | 4.23 | 26.1 | 8.3 | 5.92 |
| B | part reads the lanes | 52,349 | 1.35 | 25.7 | 2.6 | 1.88 |
| B5 | latch | 1,330,302 | 48.33 | 36.3 | 32.6 | 18.88 |
| B5 | node rows | 78,632 | 2.49 | 31.7 | 1.7 | 0.97 |
| B5 | ROUTE | 538,249 | 41.20 | 76.5 | 27.7 | 16.10 |
| B5 | part declares a bus | 439,154 | 11.14 | 25.4 | 7.5 | 4.35 |
| B5 | part reads the lanes | 1,818,829 | 45.32 | 24.9 | 30.5 | 17.71 |
| V | latch | 6,048 | 0.17 | 28.1 | 68.9 | 2.19 |
| V | ROUTE | 1 | 0.00 | 83.4 | 0.0 | 0.00 |
| V | part declares a bus | 930 | 0.02 | 23.0 | 8.7 | 0.28 |
| V | part reads the lanes | 2,173 | 0.06 | 25.4 | 22.4 | 0.71 |
| Y | latch | 4,102,016 | 149.80 | 36.5 | 78.9 | 33.67 |
| Y | node rows | 59,272 | 2.12 | 35.8 | 1.1 | 0.48 |
| Y | ROUTE | 386,877 | 32.53 | 84.1 | 17.1 | 7.31 |
| Y | part declares a bus | 55,882 | 1.28 | 22.9 | 0.7 | 0.29 |
| Y | part reads the lanes | 157,266 | 4.06 | 25.8 | 2.1 | 0.91 |

Over all ten replays the 1,590.3 s of steps bus by bus divide as
follows:

| Class | Host time (s) | Share of bus-by-bus time |
|---|---|---|
| latch | 680.1 | 42.8% |
| ROUTE | 524.9 | 33.0% |
| part reads the lanes | 310.4 | 19.5% |
| part declares a bus | 43.1 | 2.7% |
| node rows | 31.8 | 2.0% |

The latch class is 23.3% of the replays' time; without X2, 23.8% of the
other nine's 1,225.2 s.

**Results: the latching bundles.** The table splits the latching
bundles three ways:

- those with no refusal but the cube send ("cube only"), divided into
  LOADBs and the rest;
- those with another refusal, all of them SPRINT reading the lanes.

The table also gives two savings, as if those bundles cost each
replay's mean one-pass step:

| Name | Latch bundles | Cube-only LOADBs (bundles, s) | Other cube-only (bundles, s) | With another refusal (bundles, s) | Saving, every latch bundle (s, % of replay) | Saving, cube only (s, % of replay) |
|---|---|---|---|---|---|---|
| D | 3,938 | 0, 0.00 | 3,938, 0.11 | 0, 0.00 | 0.11 (0.11%) | 0.11 (0.11%) |
| F | 1,922,262 | 76,054, 2.98 | 1,807,512, 49.31 | 38,696, 1.81 | 53.66 (20.56%) | 51.86 (19.87%) |
| X | 14,586 | 0, 0.00 | 14,586, 0.40 | 0, 0.00 | 0.39 (1.12%) | 0.39 (1.12%) |
| X2 | 9,740,560 | 4,836,978, 189.52 | 2,569,626, 92.73 | 2,333,956, 106.08 | 386.03 (22.75%) | 280.50 (16.53%) |
| X3 | 31,502 | 11,101, 0.43 | 14,838, 0.48 | 5,563, 0.26 | 1.16 (13.62%) | 0.91 (10.64%) |
| X5 | 377,280 | 98,802, 3.89 | 260,933, 9.31 | 17,545, 0.79 | 13.91 (33.55%) | 13.12 (31.65%) |
| B | 648,870 | 89,552, 3.48 | 513,223, 18.18 | 46,095, 2.07 | 23.41 (32.75%) | 21.36 (29.89%) |
| B5 | 1,330,302 | 179,435, 6.92 | 1,059,295, 37.30 | 91,572, 4.12 | 47.97 (18.74%) | 43.88 (17.14%) |
| V | 6,048 | 0, 0.00 | 6,048, 0.17 | 0, 0.00 | 0.17 (2.18%) | 0.17 (2.18%) |
| Y | 4,102,016 | 386,876, 15.06 | 3,521,365, 126.02 | 193,775, 8.72 | 149.03 (33.50%) | 140.35 (31.55%) |

Over all ten replays, the saving with every latching bundle at its
replay's one-pass mean is 675.8 s, 23.1% of the replays' time.

In F, X2, X3, X5 and Y the latching LOADBs, all under code 2, number
the same as the ROUTE bundles, to within 12.

The WDS sample gave the following picture in the five replays it ran:

- Most latching bundles of X3, X5, B and Y had WDS 19 on every chip:
  chips 0 and 1 both held 19, and so did every other chip of the
  section. These sends carry the router's wire outputs, which the cube
  send reads from the router as the chips drive the pins.
- Every other latching bundle had WDS 19 on no chip. Chips 0 and 1 held
  8 and 8, 8 and 0, 3 and 0, 5 and 5, 4 and 0, 0 and 1, or 18 and 18.
- In F, 84% of the latching bundles were STOREs under codes 2 and 3 in
  equal numbers, with chips 0 and 1 at WDS 8 and 8 or 3 and 0: sends
  along a dimension, as in NEWS. Another 7.7% had WDS 18. The router's
  sends were the 76,054 LOADBs under code 2 and as many STOREs under
  code 3.

| Name | WDS 19 everywhere: bundles, share of latch time | Their saving at one-pass cost (s, % of replay) | WDS 19 nowhere: bundles, share of latch time | Their saving (s, % of replay) |
|---|---|---|---|---|
| F | 152,108, 11.0% | 5.78 (2.21%) | 1,770,154, 89.0% | 46.65 (17.87%) |
| X3 | 24,426, 83.4% | 0.95 (11.11%) | 7,076, 16.6% | 0.19 (2.21%) |
| X5 | 369,924, 98.6% | 13.42 (32.37%) | 7,356, 1.4% | 0.20 (0.47%) |
| B | 536,356, 87.1% | 20.14 (28.19%) | 112,514, 12.9% | 2.96 (4.14%) |
| Y | 4,092,888, 99.8% | 146.82 (33.00%) | 9,128, 0.2% | 0.25 (0.06%) |

The sample's latching bundles cost these means a bundle:

| Latching bundles | Mean (µs) |
|---|---|
| STOREs under WDS 19 | 35.8 to 39.3 |
| LOADBs under WDS 19 | 37.2 to 38.8 |
| NOPs under WDS 19 (B) | 37.8 |
| STOREs under a dimension's WDS or 18, groups of 1,000 bundles or more | 25.5 to 28.0 |
| The same, every group | 24.6 to 30.4 |
| NOPs and RUGs under WDS 18, groups of 18 to 1,836 bundles | 25.3 to 34.5 |

**Results: the instrumentation's cost.** The classification and the
table took 0.002 to 0.095% of each replay's time, measured by timer
reads around them. A bus-by-bus step's own window holds one timer
read's cost beside 22 to 93 µs of work. The other overheads:

- The timer reads add at most two reads per one-pass bundle and four
  per bus-by-bus bundle, at 5.64 ns each: 0.23 to 0.92% of each
  replay's time.
- The one-pass means include up to one read each, 5.6 ns of 113 to
  492 ns, so they lie slightly high and the savings above slightly low.
- In the overhead check, X5 took 41.69 and 41.74 s with the
  uninstrumented build and 41.83 and 41.83 s with the instrumented one,
  0.3% more; it had taken 41.45 s in step 1.
- The timer's 41.7 ns tick bounds each bus-by-bus reading's rounding
  at 0.2% of a step. Each one-pass mean averages millions of readings.

**Results: the benchmarks.** `cm2-bench -r 5 -p N WORKLOAD` at 80fc0ca,
two passes A and B in turn, each the median of five runs, in ns a
bundle. A latching bundle's cost is derived from its workload's mean:

- cube-swap: a LOADB and two latching NOPs, so (3 × mean − LOADB) / 2;
- news-shift: a LOADB and 32 latching STOREs, so (33 × mean − LOADB) /
  32.

In both, the LOADB is taken as `array-lls`'s mean at the same size.

| Workload | 8,192 (A, B) | 65,536, four sections (A, B) | A latching bundle, 8,192 and 65,536 (µs) | 65,536 over 8,192, means of A and B |
|---|---|---|---|---|
| `cube-swap` | 18,985.0, 19,084.9 | 152,333.3, 156,467.9 | NOP: 28.4, 230.8 | 8.13 (a latching NOP) |
| `news-shift` | 24,759.8, 24,882.9 | 211,631.8, 206,827.4 | STORE: 25.6, 215.7 | 8.43 (a latching STORE) |
| `router-wires` (LOADBs latching under WDS 19) | 38,499.6, 37,854.2 | 304,926.5, 313,033.4 | LOADB: 38.2, 309.0 | 8.09 |
| `router-route` | 88,066.9, 87,780.8 | 700,740.0, 693,320.5 | | 7.93 |
| `router-llsr` | 44,592.4, 44,123.9 | 359,663.9, 356,856.7 | | 8.08 |
| `sprint-transpose` | 24,610.2, 24,098.4 | 192,292.2, 194,133.1 | | 7.93 |
| `sprint-constant` | 6,848.9, 6,838.5 | 52,370.2, 53,512.8 | | 7.74 |
| `array-lls` | 305.4, 310.6 | 1,503.3, 1,501.5 | | 4.88 |
| `array-nop` | 176.7, 191.1 | 463.9, 471.5 | | 2.54 |

At 8,192 processors the benchmarks' latching bundles cost what the
replays' do:

| Bundles | Benchmark (µs) | Replays (µs) |
|---|---|---|
| NEWS STOREs, latching | 25.6 | 25.5 to 28.0 |
| NOPs under WDS 18, latching | 28.4 | 25.3 to 28.9 |
| LOADBs under WDS 19, latching | 38.2 | 37.2 to 38.8 |
| ROUTEs | 87.9 | 76.1 to 87.0 |
| SPRINT's SOPs moving lanes | 24.4 | 22.4 to 30.3 |

**Estimate at 65,536 processors.** This is an estimate, not a
measurement: no recording of that size replays on the measured build.
It assumes the following:

- The sessions issue the same bundles, class for class, as at 8,192
  processors.
- Each bus-by-bus bundle's time scales by the benchmark ratio of its
  class:
  - latching STOREs, 8.43;
  - latching LOADBs, 8.09;
  - other latching bundles, 8.13;
  - ROUTEs, 7.93;
  - SPRINT's classes, 7.93.
- The one-pass steps scale by `array-lls`'s 4.88.
- The rest of the replay, the sequencers, the decode at issue and the
  front end, scales by K. K = 1 bounds the latch share of the replay
  from above; K = 4 stands for four sequencers each doing the one's
  work.

| Name | Latch share of bus-by-bus time, 8,192 | Estimate, 65,536 | Bus-by-bus share of replay, 8,192 | Estimate, 65,536 (K = 1; 4) | Latch saving at one-pass cost, 8,192 | Estimate, 65,536 (K = 1; 4) |
|---|---|---|---|---|---|---|
| D | 0.2% | 0.2% | 71.4% | 93.6%; 82.9% | 0.1% | 0.2%; 0.1% |
| F | 24.2% | 25.2% | 85.8% | 96.2%; 92.1% | 20.6% | 24.2%; 23.1% |
| X | 63.6% | 64.9% | 1.8% | 10.2%; 3.5% | 1.1% | 6.6%; 2.3% |
| X2 | 44.1% | 45.2% | 51.8% | 78.6%; 66.9% | 22.7% | 35.4%; 30.1% |
| X3 | 49.6% | 50.8% | 27.6% | 65.7%; 42.7% | 13.6% | 33.3%; 21.6% |
| X5 | 60.4% | 61.6% | 55.9% | 84.9%; 71.2% | 33.6% | 52.1%; 43.7% |
| B | 46.5% | 47.7% | 71.3% | 89.1%; 82.3% | 32.8% | 42.1%; 38.9% |
| B5 | 32.6% | 33.5% | 58.0% | 84.4%; 72.4% | 18.7% | 28.2%; 24.2% |
| V | 68.9% | 70.0% | 3.2% | 16.3%; 6.2% | 2.2% | 11.4%; 4.3% |
| Y | 78.9% | 79.9% | 42.7% | 75.4%; 59.3% | 33.5% | 60.1%; 47.3% |

The same bundle mix is the estimate's weakest assumption, and it more
likely understates the latch share than overstates it. At 65,536
processors a machine has more chips and cube dimensions, so a scan,
NEWS or router operation that spans the machine crosses more of them,
which takes more latching bundles relative to the rest. That
direction is an inference; no 65,536-processor session was measured
here.

**Findings.**

- **Latch share.** At 8,192 processors latching bundles take 42.8% of
  the slow path's host time over the ten replays. By session this is
  0.2% (D) to 78.9% (Y): F 24.2%, B5 32.6%, X2 44.1%, B 46.5%, X5
  60.4%. Measured per bundle, a latching step costs 25 to 40 µs
  against a one-pass step's 0.11 to 0.49 µs. At 65,536 processors the
  estimate puts the share about one point higher in every session but
  D, since latching bundles scale slightly faster than the others (8.1
  to 8.4 times against 7.9).
- **Upper bound.** A latching fast path at the one-pass step's cost
  would save at most what the latching bundles cost beyond a one-pass
  step:
  - 23.1% of the ten replays' time in all;
  - by session, 0.1% (D) to 33.5% (Y): X5 33.6%, B 32.8%, X2 22.8%,
    F 20.6%, B5 18.7%, X3 13.6%, V 2.2%, X 1.1%;
  - without the bundles that also have SPRINT reading the lanes,
    0.1 to 31.7%.

  At 65,536 processors the estimate gives 24 to 60% of the replay in
  the sessions with many latching bundles (F, X2, X3, X5, B, B5, Y) at
  K = 1, and 22 to 47% at K = 4.

  Most of this gain needs the router. In X3, X5, B and Y, 83 to 99.8%
  of the latching time is sends under WDS 19, whose cube send reads the
  router's wire outputs as the chips drive. A fast path that served
  only sends from the chips' own state would save at most 0.06 to 4.1%
  in those sessions, though 17.9% in F, whose latching time is 89%
  NEWS-style sends.
- **Remainder.** The rest of the slow path is three things:
  - ROUTEs at 76 to 88 µs each, 33.0% of the slow path's time over the
    ten replays: X2 24.5% of its replay, B 28.6%, X5 19.6%, B5 16.1%,
    X3 11.3%, Y 7.3%;
  - SPRINT's actions that read the memory lanes, mostly in NOP cycles,
    19.5% of the slow path's time: D 69.2% of its replay, F 56.4%, B5
    17.7%;
  - SPRINT's stores (a part declaring a bus) and its per-node rows, 2.7
    and 2.0%.

  No bundle was refused by another value condition or by the lane rule.
  Every latching bundle had a cube send, and every ROUTE had the router
  reading the lanes.

## 28. The lanes' fill and the one pass of SPRINT's loads from memory

**Measured:** 2026-10-31 UTC. The benchmark passes ran from 05:15:56
to 05:20:18, the replays from 05:21:14 to 05:47:05, the classifying
replays from 05:48 to 05:55, the profiles at 05:56:30 and 05:56:47 and
the third benchmark pass from 05:58:25 to 05:59:00. Other sessions'
work kept the host's one-minute load average between 4.0 and 5.9
during the benchmarks and the profiles; the table of replays gives
each one's load at its start. Before each build, workload, replay and
profile the scripts checked that no test runner, `cm2-bench`, `cm2-emu
replay` or `qemu-system` of another session was running, matching each
pattern at the start of the command line, and waited while one was.
The replays ran one at a time under `nice -n 5`.

**Purpose.** To measure the two parts of the one pass of SPRINT's
loads from memory (`design-array.md` §§6.12, 12.4, invariant I20,
decision D36): the fill, through which both of the packed engine's
steps take the lanes' stored words from one engine operation per
section, and the admission, which lets the one-pass step take a bundle
in which a part may read the lanes when no clocked section drives or
writes one. It asks what one memory-bus write saves, what the fill
does to the step bus by bus, whether any other bundle costs more, what
the recorded sessions D, F and B5 of section 27 gain, and which of
their lane-reading bundles still keep the step bus by bus and why.

**Sources.** Three trees, each exported into `$TMPDIR` with `git
archive` (which leaves out the `historical/` submodule) and built
there:

- the base, commit `9eab5ee`, before the fill (SHA-256 of
  `cm2-bench`
  `ea41f8f8365e99e8ba05d455b8c97a6bf60001dd3692c1f66da962b0abba6986`);
- the fill alone: the base with the change that landed as master's
  commit `455e4b2`, "Array: both steps take the lanes' stored words
  from one driver function, fill_stored_lanes(), ...", measured before
  it landed (`git diff` of `src/`, `tools/` and `include/` against the
  base, SHA-256
  `6930221815dd608b3c97f3661dd9cedab5ca74ea12b5d6e9bd420bbfc1aca46b`,
  the same as the landed commit's; `cm2-bench`
  `058d3c7b19ef39067c23d677febe63c7550761f76d112757158b19733fbc44f1`);
- the admission: the fill alone with the admission, uncommitted when
  measured, on top: `src/array/array.c` of SHA-256
  `4296fa308ba998b29623b4b0eb8c3fcc8c4b632c55c4bc86eb2a6785ddb763cd`,
  `src/array/decode.c`
  `979c2e5b8061d4a11de20828ca0102ab43a0cb88d4548bffc72b01c558ddb899`,
  `src/array/array_types.h`
  `6d2180213de65bd73c269fb12d32cb3267d1a858688f139d28ee5a5c096e18fb`,
  `src/array/array_impl.h`
  `93002a6d8dbb8ce7e35bbc37c9447e0544ed4758d28988fb8d5a23d99fb29846`,
  `src/array/packed_memory.c`
  `836dece40a4ba4d0f02dbbcd870e459d1519021d0ddef612098e84f9473a91c6`,
  `src/array/ref_engine.c`
  `e1b724b2996d3fa7fcbe2a834729443fecb233ca01784fa1eaeb27765c2aefbe`,
  `src/array/generator.c`
  `060370f13838e8b0bcc42e5d1c0589c75d912690d977d6034abe199daefbead2`,
  `src/array/generator.h`
  `5123fd1e647f7ae09af02c0b59b43bbed0f60f54c98ec861e578a2f48d64e8b2`,
  `src/sprint/sprint.h`
  `c4ff00bad983c48b901e8fe44e267d72726fda127ced4938f10cb2073176c9d6`
  and `src/sprint/sprint_decode.c`
  `5cb50f88582a61021e6c5846bad185524d7cf2cd0401cfae964336f5badca9e9`
  (`cm2-bench`
  `0e190f77f9c4e28c6be287d84070452c713f1ccd83cd8a415099ca040bb8a481`).
  Section 28.1 measures the source as committed.

For the replays each tree's `tools/cm2-emu/replay.c` was patched in
`$TMPDIR`, and in no tree kept, to print the array's
`serial-bundles` and `chips-alone-bundles` counters, read through
`cm2_array_read()`, on standard error after the replay: 34 lines of
unified diff (SHA-256 against the base's file
`20b6c3ff06df60fc51d787fccdf9b155f393f369a29b96498b77f43961a37319`).
The patched `cm2-emu` builds have SHA-256
`e9863942714d17c445743ebd147eaa15c9f0ac339c2b1f0dde578f9b89d65664`
(base),
`f3aa65fa675775524c0967be78bbb882544cf20d20ef2b092cb5dd07648447e8`
(fill) and
`68e08e92cf791c9945718dce134262fac9c210eb5477b9d7bc5d372835e0445b`
(admission). A second throwaway patch on the admission's tree, 75
lines of unified diff against its `src/array/array.c` (SHA-256
`74fecac7fa71ae181eb3bf5210a8f7ae01a3f8312fbaf489f3f42d801d847844`),
classifies every executed bundle in which some clocked section's part
may read the lanes (`array_parts_read_lanes()`): by the step taken;
for a bundle kept bus by bus, by the first of these reasons that
holds, latching on the cube wires, a clocked section whose chips
drive or write a lane (`array_lanes_undriven()` false), or another
refusal; and by the first clocked section's CM opcode (`cm2-emu`
`3ccd4d64880fef2878ba2be4ce7d404e6212671b1e5ad6681df7da5b959fd319`).

The recordings are sessions D, F and B5 of section 27, decompressed
into `$TMPDIR` with zstd 1.5.7 (`zstd -d --long=27`) and deleted after
the replays. Each matched the SHA-256 section 27 gives:
`a01a458e10b736c11be9cd0a491e7795b22b17a5085500d20f230e30d565fcdb`
(D),
`7cb85a632d567127f6e93750b314646aeba8d55a56f931698b92295f2ed8649b`
(F) and
`a0ea5802cf752ba121065a046460a70563b955b34daac29df9786907f77670f2`
(B5).

**Build.** `make -j4 build/default/bin/cm2-bench
build/default/bin/cm2-emu` in each tree: Apple clang 21.0.0
(clang-2100.3.34.2), `-std=c17 -O2 -g`, no LTO; macOS 27.0.1 (26A434),
Darwin 27.0.0, arm64, Apple M4 Max.

**Workloads** (`design-array.md` §12.4): `sprint-transpose`, whose 32
memory-bus writes of every 64 bundles are SOPs beside NOPs that the
admission lets take the one pass and whose 32 memory-bus reads drive
the lanes and keep the step bus by bus; `sprint-constant`, an LBL, an
LBH and a storing SOP; `array-lls` and `array-context`, whose bundles
no part takes part in. Each at 8,192 processors in one section and at
65,536 in four, on one shard, under the default fast-path set and with
`array-chips-alone` off (`-n array-chips-alone`), which takes every
bundle bus by bus.

**Runs.**

1. Two benchmark passes, each running every workload, size and
   fast-path setting on the three builds back to back, as `cm2-bench
   -r 5 -p N [-g 4] [-n array-chips-alone] WORKLOAD`, which prints the
   median of five runs: pass 1 in the order base, fill, admission,
   pass 2 in the reverse order.
2. `cm2-emu replay` of D with the base, fill and admission builds in
   that order, F in the reverse order and B5 in the first order, each
   timed by `/usr/bin/time -p`, default fast paths.
3. The classifying build's replay of D, F and B5, once each; its times
   are not used.
4. Time Profiler recordings of `sprint-transpose` at 8,192 processors
   with the admission's `cm2-bench`, under the default set and with
   `array-chips-alone` off, by `research/arrayprof/xprofile.sh`. Each
   sample was split by a throwaway script, kept in no tree, by the step
   on its stack (`step_chips_alone()`, `step_bus_by_bus()`, the commit,
   or issue and drain) and, within it, the fill (`fill_stored_lanes()`
   on the stack), SPRINT's code (a frame from a source file named
   `sprint*`, with the array's accessors it calls) or the rest; a
   second such script counted the one-pass step's samples under
   `array_step_node_words()` and under its reach check.
5. A third benchmark pass of `array-lls` and `array-context` under the
   default set at both sizes, the base and the admission alternating,
   three rounds.

**Results: the benchmarks** (ns per bundle; pass 1, then pass 2):

| Workload | Processors | Fast paths | Base | Fill | Admission |
|---|---|---|---|---|---|
| `sprint-transpose` | 8,192 | default | 24,577.6, 25,061.5 | 20,101.0, 20,497.0 | 14,898.0, 15,437.7 |
| `sprint-transpose` | 8,192 | without `array-chips-alone` | 24,832.7, 25,544.6 | 20,086.0, 20,265.3 | 20,735.2, 20,197.6 |
| `sprint-transpose` | 65,536 | default | 197,051.4, 195,089.4 | 157,489.2, 159,955.1 | 122,083.8, 119,151.7 |
| `sprint-transpose` | 65,536 | without `array-chips-alone` | 194,370.9, 196,196.2 | 159,087.3, 159,750.3 | 158,808.8, 159,383.4 |
| `sprint-constant` | 8,192 | default | 7,025.2, 7,031.1 | 6,985.1, 6,928.5 | 7,058.7, 7,004.9 |
| `sprint-constant` | 8,192 | without `array-chips-alone` | 20,832.9, 20,588.7 | 14,476.2, 13,438.0 | 14,392.6, 14,397.7 |
| `sprint-constant` | 65,536 | default | 54,382.4, 54,864.3 | 53,550.4, 54,658.3 | 55,123.6, 55,520.6 |
| `sprint-constant` | 65,536 | without `array-chips-alone` | 161,160.6, 161,044.8 | 112,578.7, 113,938.6 | 112,001.7, 113,176.2 |
| `array-lls` | 8,192 | default | 277.2, 273.3 | 279.7, 280.8 | 279.4, 286.4 |
| `array-lls` | 8,192 | without `array-chips-alone` | 19,394.3, 19,289.0 | 13,644.2, 13,386.9 | 13,575.0, 13,444.6 |
| `array-lls` | 65,536 | default | 1,403.9, 1,393.3 | 1,445.0, 1,485.2 | 1,434.7, 1,397.6 |
| `array-lls` | 65,536 | without `array-chips-alone` | 155,222.6, 156,698.6 | 105,978.9, 107,824.5 | 107,641.4, 107,400.6 |
| `array-context` | 8,192 | default | 273.4, 265.8 | 278.8, 277.3 | 283.6, 273.7 |
| `array-context` | 8,192 | without `array-chips-alone` | 19,374.3, 19,240.0 | 13,594.2, 13,516.0 | 13,849.4, 13,590.7 |
| `array-context` | 65,536 | default | 1,344.0, 1,338.5 | 1,354.2, 1,333.8 | 1,350.5, 1,364.5 |
| `array-context` | 65,536 | without `array-chips-alone` | 153,588.4, 157,035.5 | 108,459.1, 107,181.1 | 108,978.3, 106,727.6 |

The third pass, base then admission in each round (ns per bundle):

| Workload | Processors | Round 1 | Round 2 | Round 3 |
|---|---|---|---|---|
| `array-lls` | 8,192 | 273.6, 277.0 | 274.9, 277.9 | 273.4, 277.2 |
| `array-lls` | 65,536 | 1,429.6, 1,411.1 | 1,398.4, 1,439.6 | 1,393.5, 1,410.6 |
| `array-context` | 8,192 | 268.5, 277.5 | 267.0, 276.0 | 266.7, 285.4 |
| `array-context` | 65,536 | 1,333.5, 1,349.5 | 1,346.1, 1,347.2 | 1,335.4, 1,344.3 |

**Results: the profiles.** The default set's run gave 15,063.0 ns a
bundle and 1,279 ms of samples outside the setup, the run without
`array-chips-alone` 20,000.8 ns and 1,196 ms (percent of those
samples):

| Step | Part | Default set | Without `array-chips-alone` |
|---|---|---|---|
| bus by bus | rest | 52.4% | 65.5% |
| bus by bus | SPRINT | 19.2% | 24.0% |
| bus by bus | fill | 2.7% | 3.6% |
| one pass | SPRINT | 17.0% | - |
| one pass | fill | 2.0% | - |
| one pass | rest | 0.1% | - |
| commit | SPRINT | 4.4% | 2.8% |
| issue and drain | all | 2.4% | 4.2% |

Under the default set the largest leaves of the step bus by bus were
the drive-rule check's loops (`drive_faults()` and
`drive_keeps_rule()`, 22.0% of the samples), `resolve_memory()`
(14.9%) and `resolve_global()` (4.2%).

**Results: the replays.** Every replay of D and F reproduced every
record and END (exit status 0); every replay of B5 reproduced every
record but END, with the run difference and the sequencer stop
section 27 describes. The array stepped every bundle serially, none
in parallel and none fused.

| Name | Build | Load at start | Wall clock (s) | Serial bundles | One-pass bundles | One-pass share |
|---|---|---|---|---|---|---|
| D | base | 4.47 | 97.71 | 25,910,667 | 23,117,381 | 89.22% |
| D | fill | 4.38 | 74.68 | 25,910,667 | 23,117,381 | 89.22% |
| D | admission | 4.92 | 48.12 | 25,910,667 | 25,822,081 | 99.66% |
| F | admission | 5.43 | 168.84 | 44,941,100 | 42,278,332 | 94.07% |
| F | fill | 5.79 | 216.53 | 44,941,100 | 37,420,133 | 83.26% |
| F | base | 7.77 | 256.79 | 44,941,100 | 37,420,133 | 83.26% |
| B5 | base | 4.91 | 247.46 | 113,251,712 | 109,046,546 | 96.29% |
| B5 | fill | 3.90 | 226.87 | 113,251,712 | 109,046,546 | 96.29% |
| B5 | admission | 6.32 | 211.97 | 113,251,712 | 110,865,375 | 97.89% |

The classifying build's lane-reading bundles, by step, reason and the
first clocked section's opcode:

| Name | One pass | Kept: latch | Kept: lanes driven | Kept: other |
|---|---|---|---|---|
| D | 2,704,700 NOP | - | 2 ROUTE | - |
| F | 4,858,199 NOP | 38,696 STORE | 76,057 ROUTE | - |
| B5 | 1,818,829 NOP | 90,852 STORE, 720 NOP | 538,249 ROUTE | 77,772 NOP |

**Findings.**

- *One memory-bus write.* From the fill alone to the admission under
  the default set, `sprint-transpose` takes 25.9 and 24.7% less at
  8,192 processors and 22.5 and 25.5% less at 65,536: one memory-bus
  write saves 10.4 and 10.1 µs at 8,192 processors and 70.8 and
  81.6 µs at 65,536. With `array-chips-alone` off the admission
  changes nothing beyond the passes' spread: +3.2 and -0.3% at 8,192
  processors, -0.2% in both passes at 65,536.
- *Combined.* From the base to the admission, `sprint-transpose` takes
  39.4 and 38.4% less at 8,192 processors (24.6 and 25.1 µs a bundle
  to 14.9 and 15.4 µs) and 38.0 and 38.9% less at 65,536.
- *The fill and the step bus by bus.* The fill makes the step bus by
  bus cheaper, not dearer. With `array-chips-alone` off it takes 19.1
  and 20.7% off `sprint-transpose` at 8,192 processors and 18.2 and
  18.6% at 65,536, and 29.3 to 34.7% off `sprint-constant`,
  `array-lls` and `array-context` at both sizes. On `array-lls` that is
  5.75 and 5.90 µs a bundle at 8,192 processors and 49.2 and 48.9 µs
  at 65,536.
- *The frame alone.* `array-lls`'s step bus by bus less its one pass,
  a bundle no part takes part in, is 19.1 and 19.0 µs at 8,192
  processors at the base and 13.4 and 13.1 µs after the fill; at
  65,536, 153.8 and 155.3 µs and 104.5 and 106.3 µs.
- *What the one pass of a memory-bus write costs.* In the default
  set's profile the one-pass step holds 19.1% of the samples, all of
  them in the memory-bus writes, one bundle in two: about 5.8 µs a
  write at that run's 15.1 µs a bundle, of which SPRINT's hooks with
  the accessors they call take about 5.1 µs, the fill about 0.6 µs
  and the chips' pass of a NOP under 0.1 µs, before SPRINT's commit.
  Without `array-chips-alone` SPRINT's hooks take 24.0% of the run,
  about 4.8 µs a bundle averaged over the writes and the reads, the
  fill 3.6%, about 0.7 µs, and the rest of the step bus by bus 65.5%,
  about 13.1 µs.
- *The node words' reach check.* Of the one-pass step's 244 ms of
  samples in the default set's profile, `array_step_node_words()`,
  through which SPRINT's load reads the node's words and syndromes,
  holds 115 ms, 47%, and its per-chip reach check
  (`step_may_reach_chip()`) 62 ms, 25.4%.
- *The replays.* Every bundle that section 27 put in the class "part
  reads the lanes" takes the one pass after the admission: the
  one-pass counts grow by exactly that class's 2,704,700 (D),
  4,858,199 (F) and 1,818,829 (B5) bundles, every one of them a NOP
  cycle. The lane-reading bundles kept bus by bus are latching STOREs
  and NOPs, the router's ROUTEs, whose chips drive the lanes, and in
  B5 77,772 NOPs refused for another reason. The wall clocks fall as
  follows. Each replay ran once per build, under uneven loads, 3.90 to
  7.77 at their starts, the highest F's base, so each figure carries
  its run's noise and the three-figure percentages are not more
  precise than about a point:

  | Name | Fill against base | Admission against fill | Admission against base | Admission's saving per moved bundle | Fill's saving per bundle bus by bus at the base |
  |---|---|---|---|---|---|
  | D | -23.6% | -35.6% | -50.8% | 9.82 µs | 8.24 µs |
  | F | -15.7% | -22.0% | -34.2% | 9.82 µs | 5.35 µs |
  | B5 | -8.3% | -6.6% | -14.3% | 8.19 µs | 4.90 µs |

- *Other bundles.* Under the default set `sprint-constant` changes by
  -0.4 to +1.4% from the base to the admission. `array-lls` takes 1.1
  to 1.4% more at 8,192 processors in the third pass (3.0 to 3.8 ns)
  and 0.8 and 4.8% more in passes 1 and 2; at 65,536 its results lie
  on both sides of the base's, -1.3 to +2.9%. `array-context` takes
  3.0 to 7.0% more at 8,192 processors (8 to 19 ns) in every pass, and
  0.1 to 1.9% more at 65,536. The fill alone already shows the same
  rise at 8,192 processors (279.7 and 280.8 ns for `array-lls`, 278.8
  and 277.3 ns for `array-context`), though its change alters no
  function the one-pass step runs, and the admission adds one test a
  bundle there. The rise is unexplained here; section 28.1 finds its
  cause in code placement.

### 28.1 The one-pass step's layout, a strobe's step bus by bus and the final source

**Measured:** 2026-10-31 UTC, from 07:47 to 08:02, at one-minute load
averages between 6.1 and 10.3, higher than in section 28. Before each
build and workload the scripts made section 28's check for other
sessions' processes.

**Purpose.** To find why `array-context` and `array-lls` took a few
nanoseconds more on the one-pass step at 8,192 processors from the
fill on (section 28, *Other bundles*), to measure a fix, to measure
what the fill does to the step bus by bus of a strobing STORE, whose
chips drive every lane, and to confirm section 28's benchmarks on the
source as committed.

**Sources.** Builds exported with `git archive` into `$TMPDIR`, as in
section 28, compiler and flags as there:

- the base, `9eab5ee` (SHA-256 of `cm2-bench`
  `ce4222b6f305a419ad4241db138febeb9648f6934f7019b467405c77ccd214e7`);
- the fill, `455e4b2`, section 28's fill rebased onto `582c763`, whose
  two commits change no source (`cm2-bench`
  `e0e5a37006741842bf7b7100e0c987bd9895250f52e3ccbf78ee5602480a4148`);
- the fill with `execute_bundle()` declared always inline, a
  throwaway patch of two lines (`cm2-bench`
  `a939421784351a38b20210af9be5d17795d528a9fdf96315e6c637e45557c6e0`);
- the final source, which declares `execute_bundle()` always inline:
  `src/array/array.c` of SHA-256
  `9024063ec6ed21125669cd73b99be3c4d01c8f55f5ff275c683ece691206e956`,
  `src/array/decode.c`
  `73d2c7c2b3a61cb2eb8a144a89bea3a1740216a8bf8926a34abb627e002b6ed7`,
  `src/array/array_types.h`
  `bb61bcba91a23be8bf0ebeb8316e20c9c77fd3bb15abd04f7f55d9b6d8a78898`,
  `src/array/generator.c`
  `c351e52c060b112f6c5b158dc8c38d96e616a3ef3d621d61fa48126f12e62a69`,
  the other sources as committed with this section (`cm2-bench`
  `05e0f2bbe51ed03d95b352edf39ac32dbfecf998509a29a86a870e5474750ef7`);
- the final source with `step_bus_by_bus()` declared never inline in
  place of that, and the final source with neither (`cm2-bench`
  `0c13a9a3ee408cf9a2627392d03c351e3422b7944449792be7fcd76fb4d91e75`
  for the second).

**Runs.** `nm -n` and `objdump -d` of each `cm2-bench`; then
`cm2-bench -r 5` passes as in section 28, the builds of each
comparison back to back in rotating order, three rounds for the
one-pass comparisons and two or three for the rest.

**Results: the layout.** In the base `execute_bundle()`, with the step
bus by bus and the one-pass step inlined in it, is inlined into its
one caller, `drain()`, which spans 13,384 bytes. In the fill it is
not: `drain()` spans 272 bytes and calls `execute_bundle()`, 13,068
bytes, whose prologue saves x19 to x28 and d8 to d11 and opens a frame
of 0x230 bytes for every bundle. The fill's edits to the step bus by
bus tipped the compiler's decision; no function of the one-pass step
changed. Declared always inline, `execute_bundle()` is inlined into
`drain()` again, in the fill and in the final source.

**Results: the fixes** (ns per bundle under the default set, three
rounds, base, fill, fill always inline, final):

| Workload | Processors | Base | Fill | Fill, always inline | Final |
|---|---|---|---|---|---|
| `array-lls` | 8,192 | 276.4, 278.1, 276.6 | 298.1, 279.0, 282.3 | 269.7, 275.3, 287.8 | 280.5, 276.5, 278.8 |
| `array-lls` | 65,536 | 1,435.5, 1,437.2, 1,542.2 | 1,462.0, 1,465.4, 1,445.7 | 1,455.4, 1,439.2, 1,540.3 | 1,436.8, 1,437.3, 1,536.3 |
| `array-context` | 8,192 | 268.3, 267.6, 290.1 | 274.8, 272.4, 292.4 | 273.0, 266.0, 291.4 | 271.2, 274.9, 293.1 |
| `array-context` | 65,536 | 1,350.0, 1,358.2, 1,444.9 | 1,358.7, 1,353.8, 1,447.9 | 1,351.3, 1,365.9, 1,460.2 | 1,378.6, 1,378.9, 1,437.2 |

The third round ran at a load near 7.5 after two near 9 and 10, and
every build's figures rose together in it.

`step_bus_by_bus()` declared never inline, the other way to keep the
step bus by bus out of the one-pass step's path, against the final
source with neither declaration, three rounds each (ns per bundle,
never inline second):

| Workload | Processors | Fast paths | Round 1 | Round 2 | Round 3 |
|---|---|---|---|---|---|
| `array-lls` | 8,192 | without `array-chips-alone` | 13,754.1, 14,750.7 | 13,324.8, 14,387.8 | 13,398.7, 14,409.9 |
| `array-lls` | 65,536 | without `array-chips-alone` | 105,499.2, 114,985.6 | 105,711.7, 116,266.2 | 105,610.0, 114,853.5 |
| `sprint-transpose` | 8,192 | default | 15,215.6, 15,660.0 | 15,146.8, 15,583.0 | 15,033.1, 15,938.5 |
| `array-lls` | 8,192 | default | 286.7, 287.4 | 277.0, 275.9 | 275.4, 275.7 |

**Results: a strobe's step bus by bus.** `cm2-bench -r 5 lights-strobe`
on the base and the final source, under the default set and without
`array-chips-alone`, two rounds. A strobe's step bus by bus less its
one pass is twice the difference of `lights-strobe/2` between the two
settings less that of `lights-base/24000`, the adds' own, since one
bundle in two strobes and `lights-base/24000` holds one STORE in
24,000:

| Build | Processors | An add's step bus by bus less its one pass (µs) | A strobe's step bus by bus less its one pass (µs) |
|---|---|---|---|
| base | 8,192 | 18.5, 19.2 | 16.8, 17.2 |
| final | 8,192 | 12.9, 13.0 | 17.3, 16.5 |
| base | 65,536 | 153.4, 149.2 | 134.8, 148.8 |
| final | 65,536 | 104.2, 102.9 | 136.3, 131.5 |

An earlier pass of the same workload measured the final source with
`step_bus_by_bus()` never inline and is not used.

**Results: the final source against the base** (ns per bundle, two
rounds, base then final):

| Workload | Processors | Fast paths | Base | Final |
|---|---|---|---|---|
| `sprint-transpose` | 8,192 | default | 24,664.0, 24,472.7 | 15,199.9, 15,140.6 |
| `sprint-transpose` | 8,192 | without `array-chips-alone` | 25,080.9, 25,152.0 | 20,582.6, 20,300.1 |
| `sprint-transpose` | 65,536 | default | 192,922.1, 191,368.7 | 119,777.3, 119,351.1 |
| `sprint-transpose` | 65,536 | without `array-chips-alone` | 194,386.1, 185,480.8 | 157,644.2, 151,673.7 |
| `array-lls` | 8,192 | without `array-chips-alone` | 19,704.5, 18,754.1 | 13,906.8, 13,267.8 |
| `array-lls` | 65,536 | without `array-chips-alone` | 152,527.4, 157,961.4 | 107,183.8, 105,731.5 |

**Findings.**

- *The cause.* The rise on the one-pass step that section 28 found
  from the fill on came from `execute_bundle()` leaving `drain()`, so
  that every bundle paid the step bus by bus's prologue and frame. It
  is a fact of code placement, not of the one-pass step's work.
- *The fix.* With `execute_bundle()` always inline the final source
  lies within the spread of the base under these loads: `array-lls`
  -0.6 to +1.5% at 8,192 processors and -0.4 to +0.1% at 65,536,
  `array-context` +1.0 to +2.7% and -0.5 to +2.1%. In the same rounds
  the fill alone takes +0.3 to +7.9% for `array-lls` and +0.8 to +2.4%
  for `array-context` at 8,192 processors; at these loads a few
  nanoseconds lie within the spread.
- *Never inline instead.* Declaring `step_bus_by_bus()` never inline
  costs the step bus by bus 7.2 to 8.0% at 8,192 processors and 8.8 to
  10.0% at 65,536, about 1 µs and 9 to 11 µs a bundle, more than a call
  costs; the cause was not looked into. It was not kept.
- *A strobe.* The fill leaves a strobing STORE's step bus by bus where
  it was: its saving from the one pass is 16.5 to 17.3 µs at 8,192
  processors and 131.5 to 136.3 µs at 65,536, against 16.8 to 17.2 and
  134.8 to 148.8 µs at the base. Its chips drive every lane, so the
  fill's reads of their rows replace no per-chip work there. The adds'
  saving falls from 18.5 to 19.2 µs to 12.9 to 13.0 µs.
- *Confirmation.* On the final source `sprint-transpose` takes 38.4
  and 38.1% less than the base at 8,192 processors and 37.9 and 37.6%
  less at 65,536 under the default set, as in section 28, and the step
  bus by bus of `array-lls` 29.4 and 29.3% and 29.7 and 33.1% less.

## 29. The one pass for bundles that latch

**Measured:** 2026-10-31 UTC. The builds ran at 11:21 and 11:22, the
two benchmark passes from 11:22:43 to 11:39:39, the third pass from
11:49:50 to 11:50:35, the profiles from 11:51:35 to 11:54:14, the
check of the decode's cube-pin test from 11:55:05 to 11:55:47 and the
replays from 11:56:13 to 12:17:45. Other sessions' work kept the
host's one-minute load average between 9.5 and 19.4 during the
benchmarks and the profiles; the table of replays gives each one's
load at its start. Before each build, workload, profile and replay the
scripts checked that no test runner, `cm2-bench`, `cm2-emu replay` or
`qemu-system` of another session was running, matching each pattern at
the start of the command line, and waited, checking every 30 s, while
one was. The replays ran one at a time under `nice -n 5`.

**Purpose.** To measure the one pass for bundles that latch on the
cube wires (`design-array.md` §§6.12, 12.4, invariant I20, decision
D36; `design-router.md` §§12.1, 12.4): what a NEWS STORE, a cube
swap's NOP and a send under WDS 19 save, against the budgets of
`design-router.md` §12.3; whether any other bundle costs more; how the
cost that remains divides between the cube bus's parts; and what the
recorded sessions F, X5, B and Y of section 27 gain. The estimates of
`design-array.md` §12.1 were made against the step bus by bus before
the lanes' fill, which section 28 found made it cheaper; this section
measures against the step bus by bus with the fill.

**Sources.** Two trees, each exported into `$TMPDIR` with `git
archive` (which leaves out the `historical/` submodule) and built
there:

- the base, commit `f55f067`, which steps every bundle that latches
  bus by bus (SHA-256 of `cm2-bench`
  `142f936d0fdbb9990bde18734e1019b44c130c0d7ae7bfd0b56fd5cb71a7074f`);
- the one pass, the base with three commits, measured before they
  landed: one bus's drive and resolution as one function,
  `step_bus()`; the one pass taking the bundles that latch; and the
  generator's legal cube controls with the differential floors (`git
  diff f55f067 -- src tools include`, SHA-256
  `e018621fe9e055d229c41bcceef91447e8a9086265a3cf3a66832d4d3440d6c1`;
  `cm2-bench`
  `77666d1d8809d54743030cb93e84d2c2977cab1f0d355a3f62e311411ccde92d`).
  They landed, after review, as the commits whose subjects begin
  "Array: one bus's drive and resolution is one function,
  step_bus()", "Array and router: the one-pass step takes the bundles
  that latch on the cube wires" and "Array: every generated stream
  latches on the cube wires under legal cube controls", with the
  generator's draws of the cube-control register and the decode's
  admission restructured. The third commit changes two things the
  benchmarks run: the generator, which only `array-random` runs and
  this section does not measure (section 29.1), and decode's
  `decode_cycle()`, which every issued bundle runs once per distinct
  cycle, where the cube table's index asks
  `array_fields_load_cube_in()` of the record's fields instead of
  `loads_cube_in()` of the decoded cycle, the same tests of the
  opcode and the RUG operation.

For the replays each tree's `tools/cm2-emu/replay.c` (SHA-256
`3ac2e2679bcdb23ae4ef3444af64d4d00ce6612942a1b09b3332d7b4918f3e4a`)
was patched in `$TMPDIR`, and in no tree kept, to print the array's
`serial-bundles` and `chips-alone-bundles` counters, read through
`cm2_array_read()`, on standard error after the replay: 33 lines of
unified diff, the patched file of SHA-256
`bb7a5b9f505e00b8f3bc20be459c535b3be7e19a07b670a3f968d900587c3007` in
both trees. The patched `cm2-emu` builds have SHA-256
`bbcf2a3e0d1f4fd71eb710f358d7bdd26f62bc5f1caa1a3af32666eb530fc820`
(base) and
`e39623272bea799a5f7eea43f35a4d4b798f01382d3a50cb9022f297bf0d9f93`
(one pass). A third tree, the one pass with the decode's test of
chips that declare the cube pins removed (three lines of
`src/array/decode.c`), built only `cm2-bench` (SHA-256
`7158fc005c66e18078855efc212eec0de675e5fbcb791be438ac01a37e9a6372`)
for the check of the decode's cost below.

The recordings are sessions F, X5, B and Y of section 27, decompressed
into `$TMPDIR` with zstd 1.5.7 (`zstd -d --long=27`) and deleted after
the replays. Each matched the SHA-256 section 27 gives.

**Build.** `make -j4 build/default/bin/cm2-bench
build/default/bin/cm2-emu` in each tree: Apple clang 21.0.0
(clang-2100.3.34.2), `-std=c17 -O2 -g`, no LTO; macOS 27.0.1 (26A434),
Darwin 27.0.0, arm64, Apple M4 Max.

**Workloads** (`design-router.md` §12.4, `design-array.md` §12.4):
`news-shift`, per bit a LOADB and 32 NEWS STOREs that latch;
`cube-swap`, per bit a LOADB and two NOPs that latch at WDS and WDR
18; `router-wires`, LOADBs under WDS 19 that latch, with a busy heart;
`router-llsr`, the 1991 llsr's LOADB under code 2, LOADA with BSEL,
STORE under code 3 and ROUTE; and `array-lls`, `array-context` and
`array-nop`, whose bundles no part takes part in. Each at 8,192
processors in one section and at 65,536 in four, on one shard, under
the default fast-path set and with `array-chips-alone` off (`-n
array-chips-alone`), which takes every bundle bus by bus.

**Runs.**

1. Two benchmark passes, each running every workload, size and
   fast-path setting on the two builds back to back, as `cm2-bench -r
   5 -p N [-n array-chips-alone] WORKLOAD`, which prints the median of
   five runs: pass 1 base first, pass 2 one pass first.
2. A third pass of `array-lls`, `array-context` and `array-nop` under
   the default set at both sizes, the base and the one pass
   alternating, three rounds.
3. Time Profiler recordings, by `research/arrayprof/xprofile.sh`, of
   `router-wires` and `news-shift` at 8,192 processors under the
   default set, `cm2-bench -r 5`, on both builds. Each sample was
   split by a throwaway script, kept in no tree (SHA-256
   `93c2a9a3e96999fd42debe3c159ac06049a6c6c285d14d4709aab96d9ce09dc5`,
   `analyze.rb`'s reader with its own split), by the step on its stack
   (`step_chips_alone()`, `step_bus_by_bus()`, the commit, or issue and
   drain) and, within it, by the first of these frames on the stack:
   `forward_wires()`; the router's value hook, `router_value()`, apart
   from it, its checks and records; `check_drivers()`, the driver
   check, of every bus on the step bus by bus and of the cube pins
   alone on the one pass; `resolve_cube()`, the resolution; the chips'
   send (`array_cube_send()`, the packed engine's `drive_cube()`); the
   latch (`array_cube_latch()`, the packed engine's `latch_cube()`);
   the fill; the rest of `step_bus()`, its slot clearing and on the
   step bus by bus the other buses; or the rest.
4. Two recordings of `array-nop` at 65,536 processors, `-r 1`, one
   per build, read with `analyze.rb`.
5. The check of the decode's cost: `array-nop` and `array-context` at
   both sizes on the base, the one pass and the third tree, back to
   back, three rounds.
6. `cm2-emu replay` of each session on both builds, timed by
   `/usr/bin/time -p`, default fast paths: F base first, X5 one pass
   first, B base first, Y one pass first.

**Results: the benchmarks** (ns per bundle; pass 1, then pass 2):

| Workload | Processors | Fast paths | Base | One pass |
|---|---|---|---|---|
| `news-shift` | 8,192 | default | 24,178.8, 24,189.5 | 9,433.4, 9,447.3 |
| `news-shift` | 8,192 | without `array-chips-alone` | 24,637.2, 24,193.1 | 24,078.7, 24,515.7 |
| `news-shift` | 65,536 | default | 212,318.5, 211,692.3 | 92,369.6, 94,756.6 |
| `news-shift` | 65,536 | without `array-chips-alone` | 207,154.0, 214,305.0 | 204,766.2, 213,659.9 |
| `cube-swap` | 8,192 | default | 12,216.0, 12,622.5 | 6,431.4, 6,629.3 |
| `cube-swap` | 8,192 | without `array-chips-alone` | 15,589.6, 15,854.5 | 15,796.0, 16,008.6 |
| `cube-swap` | 65,536 | default | 104,745.7, 101,929.2 | 58,680.2, 59,635.8 |
| `cube-swap` | 65,536 | without `array-chips-alone` | 129,106.6, 129,167.2 | 130,122.6, 128,710.0 |
| `router-wires` | 8,192 | default | 28,194.6, 27,304.8 | 19,502.2, 19,485.3 |
| `router-wires` | 8,192 | without `array-chips-alone` | 28,141.7, 27,481.3 | 28,082.1, 27,405.9 |
| `router-wires` | 65,536 | default | 233,546.1, 229,903.1 | 170,627.9, 166,351.1 |
| `router-wires` | 65,536 | without `array-chips-alone` | 232,022.5, 232,951.3 | 232,560.1, 232,541.7 |
| `router-llsr` | 8,192 | default | 40,476.8, 40,532.9 | 34,417.7, 34,558.4 |
| `router-llsr` | 8,192 | without `array-chips-alone` | 43,407.7, 43,366.0 | 43,319.9, 42,937.0 |
| `router-llsr` | 65,536 | default | 328,258.0, 319,099.7 | 280,861.0, 273,917.6 |
| `router-llsr` | 65,536 | without `array-chips-alone` | 345,199.0, 340,586.5 | 346,507.2, 345,273.5 |
| `array-lls` | 8,192 | default | 275.7, 283.3 | 278.8, 279.4 |
| `array-lls` | 8,192 | without `array-chips-alone` | 13,406.8, 13,293.5 | 13,519.4, 13,468.0 |
| `array-lls` | 65,536 | default | 1,416.7, 1,434.4 | 1,472.3, 1,458.3 |
| `array-lls` | 65,536 | without `array-chips-alone` | 105,806.5, 104,233.6 | 107,991.1, 103,638.1 |
| `array-context` | 8,192 | default | 272.2, 274.6 | 276.8, 276.0 |
| `array-context` | 8,192 | without `array-chips-alone` | 13,322.3, 13,230.0 | 13,461.8, 13,381.8 |
| `array-context` | 65,536 | default | 1,331.1, 1,351.7 | 1,366.3, 1,384.3 |
| `array-context` | 65,536 | without `array-chips-alone` | 105,272.7, 105,651.0 | 105,401.6, 106,420.8 |
| `array-nop` | 8,192 | default | 169.3, 167.9 | 174.7, 170.8 |
| `array-nop` | 8,192 | without `array-chips-alone` | 10,303.6, 10,171.6 | 10,291.3, 10,335.0 |
| `array-nop` | 65,536 | default | 428.5, 432.9 | 454.7, 444.5 |
| `array-nop` | 65,536 | without `array-chips-alone` | 81,997.2, 82,476.8 | 82,225.2, 81,683.3 |

The third pass, base then one pass in each round (ns per bundle):

| Workload | Processors | Round 1 | Round 2 | Round 3 |
|---|---|---|---|---|
| `array-lls` | 8,192 | 272.9, 282.0 | 280.8, 279.9 | 284.4, 284.7 |
| `array-lls` | 65,536 | 1,478.1, 1,446.7 | 1,453.1, 1,504.5 | 1,437.9, 1,464.5 |
| `array-context` | 8,192 | 267.0, 276.4 | 271.2, 277.6 | 270.1, 274.2 |
| `array-context` | 65,536 | 1,365.8, 1,396.6 | 1,347.3, 1,387.5 | 1,369.5, 1,374.1 |
| `array-nop` | 8,192 | 164.6, 168.7 | 168.3, 171.4 | 168.5, 168.7 |
| `array-nop` | 65,536 | 428.6, 438.0 | 443.5, 464.4 | 406.6, 442.0 |

The check of the decode's cost, base, one pass and the third tree in
each round (ns per bundle):

| Workload | Processors | Round 1 | Round 2 | Round 3 |
|---|---|---|---|---|
| `array-nop` | 8,192 | 174.1, 176.5, 169.6 | 171.0, 169.7, 168.9 | 167.7, 172.6, 173.6 |
| `array-nop` | 65,536 | 411.2, 440.6, 440.4 | 431.2, 433.0, 437.7 | 435.4, 457.8, 435.0 |
| `array-context` | 8,192 | 274.8, 272.8, 269.7 | 273.7, 274.5, 268.8 | 272.3, 277.8, 271.8 |
| `array-context` | 65,536 | 1,373.7, 1,367.8, 1,384.1 | 1,358.3, 1,376.9, 1,378.2 | 1,319.3, 1,383.2, 1,378.4 |

**Results: the profiles.** Percent of the samples outside the setup
and the bench's own bundle generator, and the share of the run's ns per
bundle that percent stands for (µs). `router-wires` ran at 27,844.5 ns
a bundle on the base (1,244 ms of samples) and 20,042.1 ns on the one
pass (1,322 ms); `news-shift` at 24,022.9 ns (1,279 ms) and 9,490.7 ns
(1,216 ms):

| Step | Part | `router-wires` base | `router-wires` one pass | `news-shift` base | `news-shift` one pass |
|---|---|---|---|---|---|
| bus by bus | driver check, every bus | 28.9%, 8.05 | - | 50.7%, 12.18 | - |
| bus by bus | chips' send | 18.4%, 5.12 | - | 6.0%, 1.44 | - |
| bus by bus | `forward_wires()` | 13.4%, 3.73 | - | - | - |
| bus by bus | value hook's checks and records | 4.4%, 1.23 | - | - | - |
| bus by bus | resolution | 12.9%, 3.59 | - | 13.5%, 3.24 | - |
| bus by bus | latch | 12.5%, 3.48 | - | 13.5%, 3.24 | - |
| bus by bus | fill | 4.0%, 1.11 | - | 2.4%, 0.58 | - |
| bus by bus | rest | 2.1%, 0.58 | - | 10.4%, 2.50 | - |
| one pass | chips' send | - | 28.7%, 5.75 | - | 17.9%, 1.70 |
| one pass | `forward_wires()` | - | 17.7%, 3.55 | - | - |
| one pass | value hook's checks and records | - | 7.3%, 1.46 | - | - |
| one pass | resolution | - | 16.0%, 3.21 | - | 29.9%, 2.84 |
| one pass | latch | - | 18.4%, 3.69 | - | 33.0%, 3.13 |
| one pass | driver check, cube pins | - | 6.7%, 1.34 | - | 11.2%, 1.06 |
| one pass | slot clearing | - | 0.5%, 0.10 | - | 3.4%, 0.32 |
| one pass | fill | - | 3.6%, 0.72 | - | - |
| one pass | rest | - | 0.3%, 0.06 | - | 2.5%, 0.24 |
| commit | all | 0.2%, 0.06 | 0.1%, 0.02 | 0.2%, 0.05 | - |
| issue and drain | all | 3.1%, 0.86 | 0.8%, 0.16 | 3.2%, 0.77 | 2.1%, 0.20 |

In the one pass of `router-wires` the largest leaves of the chips'
send were `chip_value()` and `drive_cube()` themselves, then the
lanes' reach check and ECC check reads of the R a LOADB sends.
`array-nop`'s two recordings at 65,536 processors held 182 and 167 ms
of samples, about 60% of them in issue (selection, marks, decode and
queue) on both builds, too few to resolve a difference of 10 to 30 ns.

**Results: the replays.** Every replay of F and Y reproduced every
record and END (exit status 0); every replay of X5 and B reproduced
every record but END, with the run difference and the sequencer stop
section 27 describes. The array stepped every bundle serially, none in
parallel and none fused.

| Name | Build | Load at start | Wall clock (s) | Serial bundles | One-pass bundles | One-pass share |
|---|---|---|---|---|---|---|
| F | base | 10.92 | 167.08 | 44,941,100 | 42,278,332 | 94.07% |
| F | one pass | 24.39 | 137.79 | 44,941,100 | 44,161,898 | 98.27% |
| X5 | one pass | 12.27 | 34.08 | 17,886,927 | 17,753,674 | 99.26% |
| X5 | base | 10.23 | 39.32 | 17,886,927 | 17,393,939 | 97.24% |
| B | base | 9.90 | 65.63 | 16,965,048 | 15,846,797 | 93.41% |
| B | one pass | 7.71 | 58.01 | 16,965,048 | 16,450,292 | 96.97% |
| Y | one pass | 7.62 | 363.19 | 359,913,048 | 359,217,242 | 99.81% |
| Y | base | 5.55 | 426.15 | 359,913,048 | 355,309,001 | 98.72% |

**Findings.**

- *What a latching bundle saves.* Under the default set the one pass
  takes `news-shift` 61.0 and 60.9% lower at 8,192 processors and
  56.5 and 55.2% at 65,536, `cube-swap` 47.4 and 47.5% and 44.0 and
  41.5%, `router-wires` 30.8 and 28.6% and 26.9 and 27.6%, and
  `router-llsr` 15.0 and 14.7% and 14.4 and 14.2%. Taking out the
  workloads' LOADBs, which take the one pass on both builds at about
  0.3 µs at 8,192 processors and 1.4 µs at 65,536 (`array-lls`), a
  NEWS STORE costs 24.9 µs on the base and 9.7 µs on the one pass at
  8,192 processors, 218 to 219 µs and 95 to 98 µs at 65,536; a cube
  swap's NOP 18.2 to 18.8 µs and 9.5 to 9.8 µs, 152 to 156 µs and 87
  to 89 µs; a LOADB under WDS 19 27.3 to 28.2 µs and 19.5 µs, 230 to
  234 µs and 166 to 171 µs. The saving, the step bus by bus less the
  one pass, is 15.2 µs for the NEWS STORE, 8.7 to 9.0 µs for the cube
  swap's NOP and 7.8 to 8.7 µs for the WDS-19 LOADB at 8,192
  processors, and 121 to 124 µs, 63 to 69 µs and 63 to 64 µs at
  65,536. An llsr saves 23.9 to 24.2 µs of 162 µs at 8,192 processors
  and 181 to 190 µs of 1.28 to 1.31 ms at 65,536.
- *Against the estimate.* `design-array.md` §12.1 estimated these
  bundles on the one pass at 9, 10 and 20 µs at 8,192 processors and
  78, 70 and 154 µs at 65,536, and the measured 9.7, 9.5 to 9.8 and
  19.5 µs and 95 to 98, 87 to 89 and 166 to 171 µs lie near them at
  8,192 processors and above them at 65,536. The saving is smaller
  than its 16.5 to 18.7 µs because the step bus by bus it was taken
  against was section 27's, before the fill: that step ran the three
  workloads at 25.6, 28.4 and 38.2 µs a bundle with
  `array-chips-alone` off, the base here at 24.2 to 24.6, 15.6 to 15.9
  and 27.5 to 28.1 µs.
- *The budgets.* Every bundle meets `design-router.md` §12.3's budget
  on the one pass: the NEWS STORE 9.7 µs against 12 µs at 8,192
  processors and 95 to 98 µs against 100 µs at 65,536, the cube swap's
  NOP 9.5 to 9.8 µs and 87 to 89 µs against 12 and 100 µs, the WDS-19
  LOADB 19.5 µs and 166 to 171 µs against 25 and 195 µs.
- *The step bus by bus.* With `array-chips-alone` off the four cube
  workloads change by -2.3 to +1.4%, within the passes' spread:
  `step_bus()` leaves the step bus by bus's cost where it was.
- *Other bundles.* Over the five rounds `array-lls` changes by -1.4 to
  +3.3% at 8,192 processors and -2.1 to +3.9% at 65,536, on both sides
  of the base. `array-context` takes 0.5 to 3.5% more at 8,192
  processors (1 to 9 ns) and 0.3 to 3.0% more at 65,536 (4 to 40 ns)
  in every round, and `array-nop` 0.1 to 3.2% more (0.2 to 5 ns) and
  2.2 to 8.7% more (9 to 35 ns). The decode's test of chips that
  declare the cube pins is not the cause: without it the third tree
  lies where the one pass lies, 435.0 to 440.4 ns against 433.0 to
  457.8 ns for `array-nop` at 65,536 processors. The change to
  `decode_cycle()` (*Sources*) runs in these bundles too; its share
  was not measured. These bundles are issue-bound, and the cause of a
  rise of this size was not found.
- *Where a latching bundle's time goes now.* On the one pass the cube
  bus is 95.3% of both workloads: 19.1 µs of a WDS-19 LOADB at 8,192
  processors and 9.05 µs of a NEWS STORE. Of the LOADB's, the chips'
  send takes 5.75 µs, the wire outputs 5.0 µs (`forward_wires()`
  3.55 µs, the value hook's checks and records 1.46 µs), the latch
  3.69 µs, the resolution 3.21 µs and the cube pins' driver check 1.34
  µs; of the NEWS STORE's, the latch 3.13 µs, the resolution 2.84 µs,
  the chips' send 1.70 µs and the driver check 1.06 µs. On the step bus
  by bus the driver checks of every bus took 8.05 µs and 12.18 µs, most
  of what the one pass saves.
- *The replays.* Every bundle section 27 classed as latching with no
  other refusal takes the one pass: the one-pass counts grow by
  1,883,566 (F), 359,735 (X5) and 3,908,241 (Y), section 27's counts
  exactly, and by 603,495 in B, 720 more than its 602,775, which were
  not classified here. The wall clocks fall by 17.5% for F (29.29 s),
  13.3% for X5 (5.24 s), 11.6% for B (7.62 s) and 14.8% for Y
  (62.96 s): 15.6, 14.6, 12.6 and 16.1 µs for each bundle moved. Each
  replay ran once per build; F's one pass started at a load of 24.4
  against 10.9 for its base, Y's base at 5.6 against 7.6. Every replay
  saves more than its gate of `design-array.md` §12.4, F 6% and X5, B
  and Y 7%. The bundles still stepped bus by bus number 779,202 (F),
  133,253 (X5), 514,756 (B) and 695,806 (Y).

### 29.1 The generator's stream in `array-random`

**Measured:** 2026-10-31 UTC. The builds ended at 18:35, the benchmarks
ran from 18:35:25 to 19:04:28: the first two passes and the third's
first run back to back, the rest of the third after a wait for another
session's test run. Other sessions' work kept the host's
one-minute load average between 14.5 and 16.7. Before each workload the
script made section 29's check for other sessions' processes and
waited, checking every 30 s, while one ran.

**Purpose.** `array-random` runs the differential generator's legal
stream (`design-array.md` §12.4), which the commits of section 29
changed: the stream draws cube codes that send and latch on the cube
wires, and RUG writes of legal values to the cube-control register
(`design-array.md` §11.4). Sections 23, 23.1 and 28 measured the stream
without them. This section measures how much of `array-random`'s
change is the stream's and how much the engine's.

**Sources.** Three trees, each exported into `$TMPDIR` with `git
archive` and built there or, for the third, in its worktree:

- master, exported at commit `a0052d8`, whose `src/`, `tools/` and
  `include/` equal those of `3c9c72d`, the third tree's base (`cm2-bench`
  `8c5368b7ec3fff4c0efbdd1473c0fb88fc1838ab699c10948e08675f88b3dcad`);
- master's stream on the branch's engine: master's tree with
  `src/array/array.c`, `array_impl.h`, `array_types.h`, `cube_chip.c`
  and `decode.c` of the third tree, its generator master's (`cm2-bench`
  `ce16df992adb0c3bc1163296819a38794791573f8759699538e966a69e71df8e`);
- the branch: section 29's commits after the internal review, on
  `3c9c72d`; the external review's fix to the generator's normalization
  of mixed records came after, changing the stream only where a
  section's mixed record pairs a RUG opcode with operation 4 of
  register 22 (`git diff 3c9c72d -- src tools include`,
  SHA-256
  `314563b02c44d14e1080f21e26783f57c8b0c7d16ea4c42b718db88dd9c9c8a8`;
  `cm2-bench`
  `4621f0e8d3aee56e5e8ce5e3120cfcce6f5ffe1d93d67b5266ff1be087ea8c7c`).

**Build.** As section 29: `make -j4 build/default/bin/cm2-bench`, Apple
clang 21.0.0 (clang-2100.3.34.2), `-std=c17 -O2 -g`.

**Runs.** `cm2-bench -r 5 -p N array-random`, the median of five runs,
under the default set on one shard, at 8,192 processors in one section
and at 65,536 in four, the three builds back to back in that order,
three passes.

**Results** (ns per bundle, one figure per pass):

| Processors | Master | Master's stream, branch's engine | Branch |
|---|---|---|---|
| 8,192 | 9,829.6, 9,983.6, 9,706.9 | 9,996.1, 9,767.0, 10,033.0 | 10,381.9, 10,165.7, 10,379.4 |
| 65,536 | 55,844.5, 56,193.1, 57,239.5 | 56,239.8, 56,578.3, 58,559.5 | 61,832.9, 61,833.0, 62,955.6 |

**Findings.**

- *The stream, not the engine.* Master's stream on the branch's
  engine lies near master: -2.2 to +3.4% at 8,192 processors and +0.7
  to +2.3% at 65,536, pass by pass, at loads of 14.5 to 16.7. The
  branch's stream takes 3.5 to 4.1% more than master's stream on the
  same engine at 8,192 processors and 7.5 to 9.9% more at 65,536, and
  1.8 to 6.9% and 10.0 to 10.7% more than master. The bundles that
  latch, whose cube bus costs 9 to 19 µs at 8,192 processors on the one
  pass (section 29), and the cube-control writes are the difference
  (inference, from the stream's draws; the share of latching bundles
  was not counted).
- *Comparisons.* `array-random`'s figures before this section measure
  another stream and do not compare with these; a later change that
  keeps the generator compares against the branch's figures here.

## 30. The framebuffer's block transfers

**Measured:** 2026-10-31 from 18:14 to 18:31 PDT (2026-11-01 01:14 to
01:31 UTC), on the primary host shared with other sessions' work: the
one-minute load average lay between 6.8 and 15.6. Before the runs no
test runner or `cm2-bench` of another session was running (both
patterns matched at the start of the command line).

**Purpose.** To check `design-framebuffer.md` §12.2's budget, that the
I/O line's read adds at most 2% to `array-lls` and `array-lils` at
8,192 and 65,536 processors, and to give the first figures of §12.3's
`io-superword` and `io-status-poll`.

**Sources.** Trees exported into `$TMPDIR` with `git archive` and
built there, or built in the branch's worktree:

- master, commit `f9509c0` (`cm2-bench` SHA-256
  `37cc432ca0c0bd8c399d69ac3f7394b709dd6f6d9d8e2a9429d5cfae616ed1fb`);
- the branch: master with build step 1 of `docs/todo-framebuffer.md`,
  the block transfers, as committed after this section (`cm2-bench`
  `44a015c4374e5d4a2205cbd342f7d297ee281c87db5911a358a55c1308974493`);
- two experiments, kept in no tree: the branch with the packed LOADA
  storing 0 and 1 as master does in place of reading the line
  (`44aff4250f9f34505474e90bb1679939d9c40fc7859302a7f77644f392a5c4b0`),
  and master with an `ARRAY_TABLE_IO` slot the decode leaves NULL and
  nothing else (`1c3bf3b7ebac1a88b617f5d056a753044046f7cc2128f3fc84eff3174849f4c4`).

**Build.** `make -j4 build/default/bin/cm2-bench`: Apple clang 21.0.0
(clang-2100.3.34.2), `-std=c17 -O2 -g`, no LTO; macOS 27.0.1 (26A434),
Darwin 27.0.0, arm64, Apple M4 Max.

**Runs.** `cm2-bench -r 5 -p N workload ...`, the median of five runs
under the default set on one shard, at 8,192 processors in one section
and at 65,536 in four, master and the branch alternating, three passes.

**Results: the budget** (ns per bundle, one figure per pass):

| Workload | Processors | Master | Branch | Medians |
|---|---|---|---|---|
| `array-lls` | 8,192 | 281.9, 279.5, 279.9 | 283.8, 284.3, 284.7 | +1.6% |
| `array-lils` | 8,192 | 265.4, 264.0, 264.5 | 265.8, 267.5, 271.4 | +1.1% |
| `array-lls` | 65,536 | 1,481.4, 1,464.4, 1,443.7 | 1,495.9, 1,498.4, 1,499.3 | +2.3% |
| `array-lils` | 65,536 | 1,345.3, 1,326.9, 1,292.5 | 1,380.8, 1,393.3, 1,381.3 | +4.1% |

`array-lils` at 65,536 processors in three more passes of master, the
NULL-slot experiment and the branch: 1,355.7, 1,345.0, 1,387.1;
1,414.7, 1,379.8, 1,357.6; 1,396.9, 1,397.8, 1,365.6. In three passes
of master, the experiment without the line's read and the branch:
1,370.3, 1,348.0, 1,329.1; 1,363.3, 1,378.4, 1,337.6; 1,378.5, 1,342.0,
1,358.0.

**Results: the I/O workloads** on the branch, with `array-lls` beside
them as §12.3's baseline (one pass each, ns per bundle):

| Workload | 8,192 | 65,536 | 8,192 without `array-chips-alone` | 65,536 without |
|---|---|---|---|---|
| `array-lls` | 287.5 | 1,564.1 | 13,222.7 | 107,918.2 |
| `io-superword/write` | 3,156.1 | 5,118.4 | 17,516.9 | 114,640.1 |
| `io-superword/read` | 2,211.1 | 15,509.9 | 16,142.5 | 126,007.6 |
| `io-status-poll/board` | 797.1 | 5,410.2 | | |
| `io-status-poll/none` | 179.7 | 458.4 | | |

**Findings.**

- *The budget.* `array-lls` meets the 2% budget at 8,192 processors and
  misses it narrowly at 65,536; `array-lils` meets it at 8,192 and
  misses it at 65,536 in the table's passes. Pass to pass the figures
  of one build differ by up to 3.5% at these loads, as much as the
  differences measured.
- *Where the cost lies: unresolved at this load.* The decode's walk
  over the I/O table's slot and the larger decoded cycle are costs of
  each bundle, the same at every machine size: they could give the 1.1%
  at 8,192 processors, about 3 ns a bundle, but not the 55 ns a bundle
  of `array-lils` at 65,536. The one addition that grows with the
  machine is the packed LOADA's read of the line array, once a word, so
  if the miss is real that read is its likely cause (inference; no
  profile was taken, since `sample` cannot attach to the process in the
  session's sandbox). The passes do not show that it is real: in the
  last set the branch is 0.7% over master on `array-lils` at 65,536
  processors (medians 1,358.0 and 1,348.0), inside the spread between
  passes, and the experiment without the read is as slow as the branch.
  In `array-lls` the experiment without the read ran at master's figures
  in an earlier pass (1,471.9, 1,479.5, 1,470.2 against master's
  1,468.0, 1,474.1, 1,474.0). The budget is to be measured again on a
  quiet host before any remedy is built.
- *The I/O workloads.* A superword, a pair of bundles, costs about
  6.3 µs to write and 4.4 µs to read at 8,192 processors and 10.2 and
  31 µs at 65,536, within `design-framebuffer.md` §12.1's estimates of
  3.5 to 11.3 µs and 8.2 to 16.8 µs a write superword and 3.5 to 11.3 µs
  and 26 to 89 µs a read superword; a poll's bundle with a board costs 4.4
  times one without at 8,192 processors and 11.8 times at 65,536, the
  step bus by bus of its two READ-REGs.

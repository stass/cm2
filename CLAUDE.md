# Working agreement

## Collaboration

* Ask, don't assume. If something is unclear, ask before writing a single line.
  Never make silent assumptions about intent, architecture, or requirements.
* Flag uncertainty explicitly. If you are not confident about an approach or
  technical detail, say so before proceeding. Confidence without certainty
  causes more damage than admitting a gap.
* I'm always open to ideas on better ways to do things. Please don't hesitate
  to suggest a better way, or one that has long lasting impact over a tactical
  change.
* Security is paramount and on equal footing with correctness.
* **If you discover a bug, discrepancy, or something unexpected, fix it**
  whether or not it relates to the task at hand. Fix it if it is
  straightforward or required to make progress; otherwise document it in
  `TODO.md`.
* Read this file again after each context compaction.

## Dependencies

Third-party libraries are allowed when they pay for themselves.

* Prefer mature, maintained libraries with a C API. Because of the no-C++
  rule below, a library written in C++ is usable only through a C interface
  it already provides.
* Prefer permissive licenses (ISC, BSD, MIT, Apache-2.0). A copyleft
  dependency needs explicit agreement first.
* Record every dependency, with its purpose and license, in the dependency
  table of [docs/design.md](docs/design.md) (§2.2).
* External tools are invoked as subprocesses, never linked: the C compiler
  (clang), the patched QEMU that runs the full-system front end (design
  §10.3), the front-panel viewer (Ruby,
  [docs/design-panel.md](docs/design-panel.md)), the vendored awklog
  Datalog engine that checks the state schemas
  ([docs/design-state-schema.md](docs/design-state-schema.md)) and, in the
  historical-host test harness, reference emulators.
* **No hand-written C++ anywhere in the tree.** cm2 is C17: the emulator core,
  its tools and the test harness. See [docs/design.md](docs/design.md) §2.1.
* **Scripts are POSIX `sh` or Ruby.** Shell scripts start with `#!/bin/sh`
  and use no bash extensions; a script that parses data, keeps structured
  state or talks to a socket is Ruby. Python only for a very good reason
  (for example a library with no Ruby or C equivalent), stated in the
  script's header. A Ruby gem is a dependency like any other.
  Code that runs in a browser is JavaScript (the front-panel page,
  [docs/design-panel.md](docs/design-panel.md)); it loads only vendored
  libraries.
* **These language rules cover what runs on the host.** A program that runs
  inside the emulated machine, on the guest SunOS or on the CM through it,
  may be in any language the guest can build and run: K&R C for SunOS's
  `cc`, CM Fortran, *Lisp, the SunOS shell or anything else. It is built
  inside the guest only, never on the host, and its source is ASCII.

Development tools are a separate question. If a build or development tool is
missing, install it via Homebrew or ask me to install it. Do not
work around a missing tool.

## Historical material and evidence

cm2 emulates the Thinking Machines CM-2. Its behavior is defined by
historical documents and recovered software, not by our preferences.

* **Historical material lives only in `historical/`.** Historical material
  is every file we did not write that cm2 is built or researched from
  (Thinking Machines manuals, microcode, sources, libraries, binaries and
  tape images; Lucid and Sun material; data sheets, papers and patents;
  snapshots of other projects), and everything derived from such files
  (notes, decodes, OCR text, decompilations, Ghidra outputs, guest disks,
  transcripts, listings). The vendored dependencies of design §2.2 are not
  historical material.
  * Material worth keeping is versioned in the private `historical/`
    repository, checked out beside cm2, never inside it and never as a
    submodule, and nowhere in cm2's tracked tree. Its README states the
    layout and its own rules; files over 1 MiB go in Git LFS.
  * Temporary copies and outputs (`build/`, `$TMPDIR`, a local document
    index) may hold historical material. They are gitignored or outside
    the tree, and nothing in them is committed to cm2.
  * A gitignored `.research` symlink points at the historical checkout,
    so the `.research/` paths in dated research records and in files
    inside `historical/` resolve.
* **Only facts cross from `historical/` into cm2, in our own words, with a
  citation.** The separation keeps cm2's own tree free of third-party
  material, so that every fact in it can be traced to its source.
  * No code outside `historical/` builds in a path into it: no `#include`,
    `require`, build rule or default path. Tools and tests read its files
    only through paths given at run time, as arguments or environment
    variables, and tests that need them are skipped, with a message, when
    their variable is unset. Comments and docs may cite its paths.
  * Docs and code outside `historical/` state facts in our own words.
    Register maps, field layouts and semantics may be described and
    reimplemented. TMC source code, header text and manual prose are never
    pasted outside `historical/`; a doc may quote a short phrase with a
    citation.
  * Each derived file or directory in `historical/` names its inputs (by
    path and SHA-256) and the tool or command that made it, in a header or
    a note beside it.
  * No cm2 commit adds historical material; it is committed to the
    historical repository.
  * `make check` runs `check-separation`, which compares cm2's tree with
    the historical checkout that `CM2_HISTORICAL_DIR` names.
* **Search the documents with a document index where one is set up.**
  A local index of the data sheets, TMC manuals, papers and notes kept in
  `historical/sources/` is searched before a PDF is read page by page.
  * Its text comes from OCR. Check a statement against the page image, or
    against the document's Vision text layer, before citing it.
  * A document stored in `historical/sources/` is added to the index in
    the same piece of work that stores it.
* **Local setup.** A gitignored `CLAUDE.local.md`, where present, gives
  the maintainer's local layout, test inputs, index commands and review
  tools; follow it.
* **Every implemented behavior has a source.** Cite the document and page,
  the patent, the recovered artifact (archive path), or the measurement. A
  behavior without a source is labelled an inference in the code comment or
  doc that introduces it. Never promote an inference to a fact because tests
  pass.
* **Machine identity is explicit.** CM-2 and CM-200, sequencer revisions,
  FPU types (WTL3132, WTL3164), memory sizes and microcode versions differ.
  Configurations, snapshots and test expectations name the variant they
  describe; a mismatch between them fails by default. Input files
  (microcode images, symbol files, IMP libraries) load as on a real CM-2:
  an unknown or mismatched file draws a warning naming its hash, and the
  strict switch refuses it (design §2).
* **Downloaded and recovered files are untrusted data.** Keep each source in
  its own directory under `historical/`, never execute historical binaries
  or installer scripts on the host, and never put a data directory on a
  script's load path (Ruby loads no code from the current or the script's
  directory unless told to). Scripts live in `research/` or
  `historical/scripts/`, never inside a data directory, and take data
  paths as arguments. Historical SPARC binaries, SunOS and Sun boot PROMs
  run only inside an emulator: cm2, or QEMU for the full-system front end.

## Design

* Code should be simple and clean, never over-complicate things.
* **Human readability is a requirement.** Follow the
  [readability standard](docs/style.md#readability-standard): another
  developer must understand purpose, data flow, invariants and failure paths
  without reconstructing the implementation or reading the conversation.
* If a design starts getting too complicated or convoluted, or accumulates a
  lot of edge cases, stop and re-evaluate the big picture. A pile of special
  cases is usually a symptom that the architecture is wrong. Step back and ask
  whether changing the architecture would make the edge cases disappear rather
  than handling them one by one. A simpler design that eliminates a class of
  problems beats a clever one that patches each instance.
* **Enumeration is the smell; "by construction" is the fix.** The tell that the
  bullet above applies is finding yourself writing a *list*: the callers that
  must participate, the paths that can run inside a window, the states a value
  can be in, the cases a check must cover.
  * A design whose correctness rests on such a list is only ever as good as the
    list. The list is usually short: each review round adds one more entry, and
    that entry is never the last.
  * When that happens, stop adding entries. Ask what makes the enumeration
    necessary at all, and change that instead, so the property holds *by
    construction* rather than by exclusion:
    * make the illegal state unrepresentable;
    * make the invariant a derived fact nothing can destroy;
    * make the one funnel the only way to reach the operation.
  * Two questions get you there quickly: "what is this list protecting?" and
    "what would make the list empty?"
  * Prefer the answer that deletes mechanism over the one that adds it. A fix
    that is wider but shallower (many mechanical call-site edits, each failing
    loudly if wrong) beats one that is narrow but deep (a small clever
    interlock whose failures are schedule-dependent).
  * cm2's architecture is built this way:
    * every control source (the microcode interpreter, test programs)
      changes the array only through one nanoinstruction interface, so there
      is one definition of what the hardware does;
    * every clocked component computes its next state from the current state
      and commits in a separate phase, so the order in which components are
      called cannot change simulated concurrency;
    * every fast path is defined as equal to the reference path it replaces,
      so an optimization bug shows up as a differential-test failure, never
      as a silently different machine.

    Keep new mechanisms in that spirit.

## Code

* Follow the [style guide](docs/style.md). It covers layout, naming, `_t`
  typedefs, comments, the BSD memory primitives, and `getopt(3)` flags.
* Watch the argument order of `bcopy(src, dst, n)`, the opposite of `memcpy`.
  Flag it in code review.
* **Generated C is code too.** Tables and kernels produced by our generators
  (microword decoders, truth-table kernels) must be readable, ASCII-only, and
  free of undefined behavior:
  * every variable shift is guarded;
  * every stored value is kept canonical (zero-extended above its width);
  * there is no reliance on signed overflow.
* **Untrusted input.** Microcode images, IMP libraries, configuration files,
  archives and tape images, SunOS executables, guest disk images,
  snapshots, traces, test programs, and forwarding-protocol messages and
  posted writes from QEMU are all untrusted input.
  * Bounds-check every parse.
  * Never let input-controlled depth drive unbounded recursion.
  * Fail with a diagnostic, never with a crash.
* **Guest actions are untrusted too.** A front-end program, a microcode image
  or an IMP can ask the machine to do anything. No guest action may cause
  host undefined behavior, a host crash, or an access outside memory the
  emulator owns. Guest misbehavior becomes a modeled machine condition (CM
  exception, bus error, FIFO timeout) or a diagnostic. Guest-controlled
  addresses reach emulator memory only through the bounds-checked accessors;
  that single funnel is what makes the core memory-safe by construction.
* **Subprocesses** (the C compiler, the patched QEMU, the front-panel
  viewer, reference emulators) are started with an argument vector, never
  through a shell: `posix_spawn` from C, and from Ruby `Process.spawn`
  with the program as `[path, argv0]` and each argument a separate
  string, so that no call, even one without arguments, reaches `sh`.
* **Portability.** Apple Silicon macOS is the primary host. Keep
  platform-specific APIs (Mach VM, `MAP_JIT`, NEON intrinsics, kperf) behind a
  small platform layer so the Linux/x86-64 port stays mechanical.
* **No temporal or campaign-specific marks.** Do not leave them in code,
  comments, doc strings, design docs or user-facing docs: no "now fixed",
  "previously broken", "as of <date>", "Wave 3", "Addressing BUG-12", "(fixed
  in commit abc123)". Code and docs describe the current state of the system.
  The why-and-when belongs in commit messages, which are read in temporal
  context. Research records are the exception: they are dated by design.
* **Source files are ASCII-only.** This covers `.c`, `.h`, build files, shell
  and Ruby scripts, and the reStructuredText of the vme-remote specification;
  `make check` fails on any byte > 0x7f. Markdown prose is exempt.

## Tests and sanitizers

* Write a detailed test suite as you add features. It must be re-executed at
  every major change.
* When fixing a non-trivial bug, write a regression test FIRST.
  * It must exercise the broken path, and you must confirm it actually fails
    against the unfixed tree. Only then apply the fix and re-run the test to
    confirm it now passes.
  * A fix without a failing-then-passing test is not a fix. It is a guess that
    happens to compile.
  * Trivial typo and one-line obvious-correct fixes are exempt. Anything
    involving the parsers and loaders, the array kernels, the router, the
    microword interpreter, the front-end layers (forwarding protocol,
    user-mode SPARC/SunOS layer), snapshots, memory ownership, or a
    multi-step code path is not trivial.
* **Bit-exactness is the correctness criterion.** Any divergence between two
  engines that claim to model the same thing (the scalar reference array and
  the packed array, fused and unfused operation streams, sharded and
  single-thread execution, run-ahead and lockstep sequencing, idle skipping
  and stepping) at an observable boundary, modeled time included, is a bug,
  never "close enough". No optimization
  merges with an unexplained divergence. The supporting rules:
  * every fast path has an off switch, and the suite runs with fast paths
    toggled;
  * randomly generated operation sequences must match the reference engine
    bit for bit;
  * behavior taken from a historical source is pinned by a test that cites
    the source.
* **Performance is a product goal.** Changes to the array kernels, router,
  microword interpreter or SPARC interpreter come with before/after
  `cm2-bench` numbers on the primary host (Apple M4 Max). Any performance
  number written into docs states host, compiler, flags, workload and
  baseline.
* **`make check-asan`** rebuilds with AddressSanitizer and runs the full suite
  with strict `ASAN_OPTIONS`.
  * Leaks, use-after-return and init order fail the run.
  * Allocations may return NULL, so failure handling is exercised.
  * Treat any ASan report as a HIGH finding and fix the root cause.
  * It is mandatory before any commit touching allocators and arenas, the
    parsers and loaders, machine-state layout, snapshots, the front-end
    layers, or the FEBI device model.
* **`make check-ubsan`** runs the suite under UndefinedBehaviorSanitizer. Run
  it alongside `check-asan` when touching arithmetic, bit-level code, the
  array kernels, the microword decoder, the floating-point models, or the
  SPARC interpreter.
* **`make check-tsan`** runs the suite under ThreadSanitizer. Run it when
  touching anything shared between threads (parallel array execution,
  background tracing).
* **`make check-lsan`** (standalone LeakSanitizer) and **`make check-msan`**
  (MemorySanitizer) run on Linux where available, and are no-ops elsewhere.

## Committing

* Each solid progress should be committed in the git repository.
* **History is linear: master only fast-forwards.** Never create a merge
  commit. Rebase a branch onto the current master, re-run its checks on the
  rebased tree, and land it with `git merge --ff-only`; if master moved in
  the meantime, rebase again.
* Before committing code, test that what you produced is high quality and that
  it works:
  - Launch a code-review subagent **FIRST**, before running tests. Ask it to
    enumerate bugs, design issues, AND security / information-leak concerns.
    Frame the security pass explicitly in the prompt; don't assume the agent
    will check on its own.
  - Ask the reviewer to apply the style guide's
    [readability review](docs/style.md#readability-review). Require specific
    functions or passages as evidence. Formatting,
    comment count, and passing tests are insufficient. Address readability
    findings before committing.
  - Address every CRITICAL and HIGH finding before committing. Note MEDIUM
    findings in `TODO.md` or the commit message if not fixed.
* For designs and complex code changes, run one external review with a
  second model once the internal reviews pass (the local setup names the
  tool). Run it once per change, at the end, not after every review
  round, so it does not slow the work down. Run it read-only on an export
  made with `git archive` into `$TMPDIR`, plus the change, and tell it to
  read only that directory, so the historical material and local
  configuration are not in its workspace. Its CRITICAL and HIGH findings
  are handled like the internal ones.
* Check that no historical material is staged in cm2: run
  `make check-separation` with `CM2_HISTORICAL_DIR` naming the historical
  checkout and `CM2_REQUIRE_HISTORICAL=1` (see "Historical material and
  evidence").

## Documents

* **Document roles.**
  * [docs/design.md](docs/design.md) is the architecture.
  * [docs/plan.md](docs/plan.md) is the staged roadmap, with exit criteria and
    decision gates.
  * [docs/cm2-manual.md](docs/cm2-manual.md) is the reference manual for the
    machine being emulated: how the CM-2 works, with sources.
    [docs/cm2-manual-microcode.md](docs/cm2-manual-microcode.md), its
    companion on the sequencer and its microcode, is part of the manual and
    follows the same rules.
  * [docs/book/](docs/book/) is the book: the same machine explained for a
    first-time reader, in plain words, built as HTML by
    `tools/book/build-book.rb`. It cites the manual's sources and links to
    the manual for detail; the manual is the reference.
  * [docs/style.md](docs/style.md) is the code style guide.
  * [docs/vme-remote.rst](docs/vme-remote.rst) is the normative
    specification of the vme-remote protocol between QEMU's `vme-remote`
    device and cm2-emu. QEMU carries a byte-identical copy as
    `docs/interop/vme-remote.rst`, so the file is licensed
    GPL-2.0-or-later, the one GPL file in cm2's tree; no cm2 code derives
    from its text. A protocol change edits it first, and the design docs
    and both implementations follow it.
  * [TODO.md](TODO.md) is the index of open work outside the roadmap.
  * [docs/research-methods.md](docs/research-methods.md) describes how the
    recovered material is examined: the rules, the research tools in
    `research/` and the Ghidra recipe. It holds no measurements; those go
    in the research records.
  * [docs/microcode-provenance.md](docs/microcode-provenance.md) tells
    where the microcode images came from, the pieces that rebuild them and
    how every word is accounted for. It summarizes the research records and
    cites them, and changes when they do.
  * [docs/evidence-map.md](docs/evidence-map.md) maps each fact cm2
    rests on to its sources, how it was corroborated and a confidence
    level, and ranks the weakest points. It summarizes the manual and
    the research records and cites them, holds no measurements, and
    changes when they do.
  * [docs/research-survey.md](docs/research-survey.md),
    [docs/claims-review.md](docs/claims-review.md) and
    [docs/host-measurements.md](docs/host-measurements.md) are research
    records. host-measurements.md holds the dated measurements on the
    primary host that the design documents cite.
* **For every major feature, write `docs/design-<feature>.md` first** and
  reference it from `docs/design.md` before implementation.
* **Design docs describe the target design, in the present tense.**
  * Edit them when the design changes, not to record what shipped, what was
    deferred, or which parts are not built yet. That belongs in `TODO.md`, and
    scheduling belongs in `docs/plan.md`.
  * A design doc is never trimmed to match a partial implementation.
* **The manual describes the CM-2, not the emulator.** Every statement cites
  its source; inferences and unknowns are marked as such. Update it when new
  evidence arrives.
* **The book follows the manual.** The same rules apply: every statement has
  a source, and inferences and unknowns are marked. A fact the two state
  differently is a bug in one of them, so a change that edits the manual
  updates the book in the same change wherever the book states an affected
  fact, or says in its commit message why the book is unaffected.
  Implementer briefs and review prompts for such a change say so. Every
  term is explained before it is used. Images of historical documents are
  rendered only into a local build, from the reader's own copies, and are
  never committed to cm2's tree.
* **Research records are point-in-time reports.** They state the date, host,
  tool versions and sources they were checked against. Update a number by
  re-measuring or re-checking it, never by editing it in place.
* **Where decisions live.** A decision that constrains more than one subsystem
  is recorded, with its rationale, in `docs/design.md`. Any other decision
  lives in the design doc it shapes. When a decision changes, edit it in place;
  git holds the history.
* **`TODO.md` structure.** It is split into categories: major initiatives,
  bugs by subsystem, security residuals, planned features.
  * Each item has a `[Severity]` tag (Critical / High / Medium / Low) and a
    component pointer.
  * Small items live inline as one- to few-line bullets.
  * Larger initiatives fan out to category docs in `docs/todo-*.md` and are
    referenced from `TODO.md` by a one-paragraph summary. Each category doc
    follows the same rule recursively: small items inline, anything beyond
    about a page splits into its own file linked from the category doc.
  * When an item is closed, delete it. Git history is the record of completed
    work.
* **`TODO.md` holds only work worth doing.** Do not add an item for something
  not worth fixing, or for behaviour a design doc already states as a contract
  or limitation. A limitation users should know about belongs in the
  user-facing docs, not in `TODO.md`.

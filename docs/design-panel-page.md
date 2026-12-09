# Front-panel page design

The front panel's page is what a visitor sees of a cm2-launcher run: the
CM-2's cabinet in three dimensions with its lights glowing, and around it what
the machine is and how the run goes. This document specifies that page:
its layout around the view, the speed shown as a large number in
megahertz, the run statistics and machine signals it shows, a glimpse
of the word at each sequencer's micro-address register, and a feed of
the macroinstructions each sequencer starts. The key idea has two
halves. The view fills the window, and everything else is either a thin
layer over its edges or one
click away in a drawer. And `cm2-emu` sends what it knows as one
self-describing statistics record, a catalogue sent once and a
statistics sample four times a second, whose counts of modeled work are
taken where that work commits, so the page renders a statistic of a
shown group it has no code for and every such count is the same with
every fast path on and off. [design-panel.md](design-panel.md)
specifies the channel,
`model.json`, the viewer and the inspection functions that carry the
data; this document specifies what the data means, where it comes from
inside the machine, and how the page shows it.

Decisions every reader must know:

- **The view is the page.** The 3D view fills the window. A translucent
  top bar names the machine and holds the speed; a bottom strip holds
  one card per sequencer and one for the machine; a drawer with four
  tabs (Machine, Activity, Microcode, Diagnostics) opens over
  the right edge. No panel stands permanently beside the view (section
  6.1).
- **The large number is the effective clock**: the CM-2's clock rate
  times modeled time over host time, across the last 2 s of statistics
  samples, each stamped with `cm2-emu`'s own monotonic clock. 7.00 MHz
  is real time on a 7 MHz CM-2 (section 6.2).
- **Statistics travel as one generic record**: a CATALOGUE message
  describing every statistic once, then STATS messages carrying their
  values about four times a second (`design-panel.md` §5.4). The page
  places and formats a value by its catalogue entry alone, and names
  only the few entries its cards show, in one table (section 7.2).
- **Every statistic names its origin** (design decision D37): the
  machine's own state, shown untagged; *counted by cm2*, a count of
  modeled work the real machine kept no counter for; or *emulator*, a
  figure about cm2 rather than the machine. A legend explains the tags
  (section 6.1).
- **Counted statistics are the same with every fast path on and off**
  (invariant S2). Each is written only in the function that commits the
  work it counts, from the bundle records, the configuration and
  committed state, never from a mask that exists for scheduling. A skip
  either carries no such work or advances a section's clock count
  through the one function that also counts its activity (section 5.3).
- **MFLOPS counts what the FPUs execute**: an add, subtract, multiply,
  divide or square root is one floating-point operation per FPU, a fused
  or chained multiply-add two, counted where the SPRINT part commits the
  word that executes it. A divide and a square root counting one each is
  cm2's choice, the project owner's, and the page says so (section 5.4).
- **The instruction stream is a glimpse and a feed, not a trace.** Four
  times a second, for each sequencer, the stored word at its
  micro-address register with its decoded microword and its routine, and
  up to the last eight macroinstructions the sequencer started since its
  microcode was last loaded, named from the symbol file the user gives
  at run time. A dispatch code reaches the page only for a
  macroinstruction no symbol file names, and cm2's tree holds no table
  that pairs codes, addresses and names (sections 6.4, 6.5).
- **A rate has two figures**: per second of host time, the live rate,
  and per second of modeled time, the rate at the machine's speed. The
  drawer shows both; the strip shows the live figure and the other in
  its tooltip (section 6.3).
- **The symbol file is `-y`**, on `cm2-emu serve`, `cm2-emu replay` and
  the launcher's commands, with the image directory's `paris-ucode.mis`,
  the CM-2 runtime's, as the launcher's default; the full-system route
  runs only a CM-2 (`design-panel.md` §7.4; section 6.6).
- **The page's messages are channel version 2 and `model.json` format
  5.** The framebuffer's tiles extend them as version 3 and format 6
  (`design-panel.md` §8).
- **The page shows no evidence.** The readings that are not
  established and the layout knobs live in `design-panel.md` §5.2 and
  in `model.json`, and the channel carries the catalogue's group
  *evidence* (inferences exercised, warnings) like every other group;
  the page lists none of them and uses no entry of that group anywhere,
  chosen by its group, not by its name (section 6.7).
- **A visualization, not an instrument.** The page is a view of a hobby
  emulator, so it keeps only the guarantees the machine needs: counts
  that no fast path changes, no host misbehaviour from guest values, and
  no table of dispatch codes in the tree. A statistics message the
  viewer cannot use is ignored, never fatal; each glimpse stands alone;
  names that may not match the store carry a caveat rather than being
  withheld; and the one cost budget is the activity histogram's
  (sections 6.6, 12.3).

## 1. Context

### 1.1 The problem

A page that sets the 3D view beside a fixed column of lists (the
machine, the run, the view's switches, the readings that are not
established and the layout knobs) gives the view only what the column
leaves. Lists in a column read like a debugging dump. A speed computed
from when frames arrive jitters with the channel, and as a small ratio
it is hard to find. Such a page also says nothing about the microcode
the machine runs or about what the machine does beyond its lights.

The project owner asked to rethink it: "I also want to make our webui
nicer. Right now it feels like a debug one with this right side panel.
Can we make it more user-centric. I like this visualization, but let's
provide more information about the machine and run time stats, what
other interesting data can we provide? Which signals can we show? Maybe
even instruction stream? We should show runnign Mhz as a large number on
the screen somewhere. Anyway, rethink the UI".

### 1.2 Who the page is for

- **A visitor** watches the machine run. They want the picture first,
  then at a glance what the machine is, whether it runs, how fast, and
  what it is doing.
- **An enthusiast or a maintainer** wants the machine's full identity,
  the microcode and the run's diagnostics, and accepts a click to reach
  them.

The layout serves the first without hiding anything from the second.

### 1.3 Where it sits

The page is the last link of the front panel's chain
(`design-panel.md` §3.2). The panel in `cm2-emu` samples the machine
through an inspection handle at delivery points and writes messages to a
one-way channel; the viewer, a Ruby process, validates them and turns
them into server-sent events; the page draws the scene and its text.
This document refines `design-panel.md` §6.10 (the page) and its
requirements F5, F14 and F15. Each fact has one home:

| Fact | Normative home |
|---|---|
| the channel's messages, their layouts, sizes and validation: HELLO's title, configuration text and symbol-file hash, CATALOGUE, STATS, MICROCODE with its feed; the numbers that encode a run state | `design-panel.md` §5.4 |
| `model.json`, its `title`, `configuration`, `symbols` and `statistics` | `design-panel.md` §5.5 |
| when the panel takes a statistics sample, the order of its offers, the outbox | `design-panel.md` §§6.3, 6.4 |
| the viewer's latest statistics sample and glimpses, the `stats` and `microcode` events | `design-panel.md` §§6.8, 7.6 |
| the inspection functions' contracts | `design-panel.md` §7.2 |
| the `-y` flag and the launcher's default for it | `design-panel.md` §7.4 |
| the panel's and the viewer's memory, the channel's byte rates | `design-panel.md` §§5.8, 12.2 |
| the trust boundaries of the channel, the glimpses and the symbol file | `design-panel.md` §10.1 |
| the rule for counted statistics, and why a contradiction found during the run stops nothing | design §15, decision D37 |
| the page's layout, mockups, drawer, picture card and narrow windows | this document, §§6.1, 6.8, 6.9 |
| the speed's definition, smoothing and captions | this document, §6.2 |
| rates, shares and levels, and a rate's two figures | this document, §6.3 |
| what each statistic means, its source and origin; the catalogue's rows | this document, §§5.1, 5.2 |
| the counters: the activity histogram, the FPU operation count, the sequencer's observed counts, the identification cache, and their memory | this document, §§5.3-5.5, 5.7 |
| the glimpse, the macroinstruction feed and its inference, the rules for names, the symbol file's checks and their failures | this document, §§6.4-6.6, 9 |
| `stats.js` and the page's tests | this document, §§7.2, 11 |

### 1.4 What it builds on

- **The inspection handle and observers** (`include/cm2/inspect.h`;
  design D24; `design-panel.md` §§5.3, 6.6). Every value the page shows
  is read through the handle at a delivery point, after a reply has been
  sent.
- **The outbox and its pending queue** (`design-panel.md` §6.4): a
  message is sent at once or dropped and counted, and only the messages
  that must arrive wait.
- **The sequencer's pseudo-registers** "run-state", "micro-address",
  "ififo-count" and "ofifo-count" of `cm2_machine_seq_read()`
  (`include/cm2/machine.h`, `src/seq/seq_inspect.c`), and the FIFO depth
  of 512 words, four 7201A chips [SEQSCH sheets 1, 3]
  (`src/seq/seq_limits.h`). "micro-address" is the micro-address
  register, `seq_next_micro_address()` (`src/seq/seq_host.c`); the core
  executes the stored word there next, except in the first slot after a
  reset, which runs the all-zero reset word instead
  (`reset_word_next`, `src/seq/state.schema`; `executing_word()` in
  `src/seq/seq_slot.c`).
- **The store's writes** go through `seq_store_write()`
  (`src/seq/seq_store.c`), which sets the store's dirty flag, so the
  core's next slot identifies the store again, before any word of it
  runs (`design-sequencer.md` §6.11).
- **The slot commit**, `seq_commit_slot()` in `src/seq/seq.c`, the one
  function that applies a committed slot's effects (the effect bits are
  in `src/seq/seq_types.h`), and the skippers' rule that a skipped
  period has no effect but its bundles and samples (`src/seq/seq_skip.c`,
  `src/seq/seq_skip_active.c`; `design-sequencer.md` §§6.9, 6.17).
- **The dispatch register.** A microword loads it from the Y-bus
  (YBUS-DEST-SEL 5), and a later word sets BR-BUS-SRC-SEL to 1 so that
  the register drives the branch-address bus, from which the 2910 can
  take its next address (companion §4.3; `drive_branch_bus()` and
  `sequence_next_address()` in `src/seq/seq_step.c`). The dispatch
  cycle and the dispatch table use it to start every front-end
  macroinstruction (companion §§4.4-4.6), and much other microcode uses
  it too: counter loads, the calls of the IMP executor, the routine
  that works through an IMP (a list of macroinstruction calls in the
  sequencer's scratch RAM, section 1.5), and every IMP step's closing
  jump, jump tables and computed jumps [research survey §71, findings
  1-3]. TMC's microcode marks the dispatch cycles' words with
  spare bits: WCS-SP-3 on the word that loads the register from the
  FIFO word's code field and WCS-SP-4 on the word that calls through it
  (companion §3.12); cm2's microword decoder gives both fields.
- **The array's per-section clock count.** `commit_step()` in
  `src/array/array.c` calls `pipeline_record()` once per clocked section
  of every stepped bundle; the idle repeat (`skip_idle_copies()`) and the
  quiet repeat of active skipping (`advance_past_copies()` in
  `src/array/audit.c`) advance the count past copies they do not step;
  the audit keeps one `array_audit_bundle_t` per bundle of its window,
  filled by `array_audit_bundle_begins()`. The path counters "count work
  for performance; they are not state" (`include/cm2/array.h`,
  `src/array/items.c`), and `cm2_array_part_name()` names the parts.
- **The decoded cycle's part masks** (`array_selection_t`,
  `src/array/array_types.h`): `hook_parts`, the parts whose hooks the
  step calls; `used_parts`, those and the parts whose values an action
  reads, which scheduling counts; and `field_parts`, the used parts but
  a part whose slot only settles: those whose bundle fields the cycle
  consumes and those whose values an action reads. SPRINT declares such
  settle-only slots only with its `sprint-lazy` fast path off
  (`src/sprint/sprint_decode.c`), so `used_parts` differs with that fast
  path and `field_parts` does not. A decode hook may read the fast paths
  in its copy of the configuration (design D35), but a fast path may
  change what a part's slot does only by adding or removing a
  settle-only slot (`design-array.md` §7.2; design D37), so every fast
  path leaves `field_parts` as it is.
- **The SPRINT part and the FPU models.** The part's receive computes a
  range's next state, its commit (`sprint_commit()` in
  `src/sprint/sprint.c`) applies it, and both run per range, each shard
  for its own blocks (`design-sprint-fpu.md` §§6.9, 6.11;
  `design-array.md` §6.13). The part calls `fpu_word()` (`src/fpu/fpu.c`)
  in the receive of every word with FPU fields; a WTL3132 instruction
  executes when the word after the one that forms it is a dynamic word,
  and a WTL3164 instruction when its dynamic word issues it
  (`design-fpu.md` §§6.1, 6.2), in a word in which the part acts under
  both settings of `sprint-lazy` (`design-sprint-fpu.md` §6.8).
- **Control-store identification**: in the first slot a core runs after
  its store was written, `identify_stores()` (`src/seq/seq_slot.c`)
  hashes the store and looks the digest up in the known-contents table
  (`src/seq/seq_known.h`; `design-sequencer.md` §6.11), which names a
  known image, its layout and its dispatch cycle; the known-file table
  gives the image's microcode version, model and release
  (`include/cm2/assets.h`, `src/core/assets.c`).
- **The configuration's canonical text**, at most 1,023 bytes in a
  field of `CM2_CONFIG_TEXT_MAX`, 1,024, as recordings and snapshots
  carry it (`include/cm2/config.h`), and `cm2_model_display_name()`.
- **The microword describer**, `cm2_microword_describe()`, whose text
  fits `CM2_MICROWORD_TEXT_MAX`, 2,048 bytes, and **the symbol-file
  reader**, `cm2_symbols_parse()` (`include/cm2/microcode.h`;
  `src/load/symbols.c`), whose names are 1 to 128 printable bytes other
  than space and the two parentheses, and which refuses a file that
  gives one dispatch code to two routines.
- **The warning log's count** (`cm2_machine_warning_count()`) and **the
  inference record** (`include/cm2/inference.h`).
- **The page's rendering and policy**: three.js r186 and its bloom
  pass, the import map and the content security policy
  (`design-panel.md` §§6.10, 7.6, 14), text set only through
  `textContent`.

### 1.5 Terms

- **View**: the 3D canvas that draws the cabinet and the room
  (`design-panel.md` §6.11).
- **Top bar, strip, card, drawer, tab**: the page's layers over the view
  (section 6.1). The strip runs along the bottom edge and holds cards;
  the drawer slides over the right edge and holds tabs.
- **Delivery point**: a point between two advances of the machine at
  which the route's loop calls its observers, after it has sent a reply
  (`design-panel.md` §6.6).
- **Statistic**: one named quantity the panel reads, described by one
  catalogue entry. **Catalogue**: the list of entries, sent once.
  **Statistics sample**: one STATS message, the values of every entry at
  one delivery point; it is distinct from the lights sample a frame is
  made from (`design-panel.md` §6.3). **Value**: one 64-bit number of a
  statistics sample; an entry scoped per sequencer has one value per
  sequencer.
- **Total** and **level**: a total only grows during a run (a count),
  and the page shows how fast it grows; a level is a quantity at the
  statistics sample (a FIFO's fill), and the page shows it as it stands.
- **Origin**: *machine*, a value of the modeled machine's state;
  *counted by cm2*, a count of modeled work that cm2 keeps and the real
  machine did not, the same with every fast path on and off; *emulator*,
  a figure about cm2 itself, which promises nothing across fast paths
  (design D37).
- **Live rate** and **machine rate**: a total's growth per second of
  host time and per second of modeled time.
- **Effective clock**: the clock rate the emulated machine runs at as
  seen in host time (section 6.2).
- **Window**: the statistics samples of the last W = 2 s of host time,
  over which the page computes rates and shares.
- **Section-cycle**: one section clocked by one bundle; a machine of
  four sections has up to four section-cycles a cycle.
- **IMP**: an Internal Macroinstruction Procedure, a list of
  macroinstruction calls kept in the sequencer's scratch RAM, which a
  microcode routine, the IMP executor, works through (manual §13.1).
- **Macroinstruction**: one front-end request as the microcode starts
  it: the dispatch cycle takes the request's first word from the input
  FIFO and calls, through the dispatch register, the dispatch table's
  entry for the word's **dispatch code**, its bits 31:20, which jumps to
  the routine the code selects (companion §§4.4-4.6). The symbol file
  gives each routine that has a code its code (companion §7). The steps
  of an IMP, which the microcode's executor runs inside one
  EXECUTE-IMP macroinstruction, are not macroinstructions.
- **VP set-up load**: a macroinstruction that loads the sequencer
  registers that step each operand of an operation on fields from one
  virtual processor (VP) to the next (manual §12.5).
- **Owner test**: `array_cycle_chips_only()`, which passes a section's
  decoded cycle when the chips and the memory port are the only owners
  that act in it, so that no part's slot acts and no action uses a part
  or reads its values (`design-array.md` §6.14).
- **Idle repeat** and **quiet repeat**: the two ways the array applies
  copies of a period of bundles without stepping each copy. The
  sequencer's idle skipping asks for an idle repeat of bundles that
  change nothing but the cycle count: the array steps the first copy
  and advances its counts past the others (`cm2_array_repeat()`, fast
  path `array-idle-skip`; `design-array.md` §6.15). Its active skipping
  asks for a quiet repeat of a window of bundles that the array's audit
  found quiet, bundles that pass the owner test and leave the array as
  they found it but for its counters and sense pipelines: the array
  advances its counts past the copies without executing them
  (`cm2_array_quiet_repeat()`, fast path `array-quiet-repeat`;
  `design-array.md` §6.17).
- **FPU operation**: one floating-point add, subtract, multiply, divide
  or square root that one FPU executes; a fused or chained multiply-add
  is two (section 5.4).
- **Glimpse**: one MICROCODE message, a sample of the stored word at one
  sequencer's micro-address register and of its store's identity.
  **Feed**: up to the last eight macroinstructions the sequencer started
  since its microcode was last loaded, which every glimpse carries.
- **Known-contents table**: cm2's table of the digests a control store
  holds under each dispatch cycle when it holds a known image's layout,
  against which the sequencer identifies a store (`src/seq/seq_known.h`).
  **Known-file table**: the input files cm2 knows by SHA-256, with their
  release and the machine they are built for (`include/cm2/assets.h`).
- **Symbol file**: TMC's `paris-ucode.mis`, the user's own copy, which
  names the routines of a control-store image, their address ranges in
  each layout and their dispatch codes.

## 2. Requirements

### 2.1 Functional

| # | Requirement |
|---|---|
| R1 | The view fills the window. Over it lie only the top bar, the strip, and on request the drawer, a popover or the framebuffer's card; at a window of 1,280 × 800 CSS pixels the cabinet at the start view lies in the band the top bar and the strip leave clear (section 6.1, "Framing"). |
| R2 | Name the machine: its model's title, processors, sequencers, memory per processor and in all, FPU, microcontroller revision, clock and configuration hash, and on request every configuration pair; and for each sequencer the microcode its store holds: version, release, layout and dispatch cycle when the known-contents table knows the store, its digest otherwise (sections 5.1, 6.1; machine identity, design §1.3). |
| R3 | Show the effective clock as a large number in megahertz, with a caption, the ratio to real time and a sparkline of the last 60 s, defined for a paced run, an idle-skipping run, a machine with no sequencer running, a run whose statistics samples stop arriving, and a run that has ended (section 6.2). |
| R4 | For each sequencer show its run state, its input FIFO's level against its 512 words, the words a second the microcode takes from it, the macroinstructions it starts a second, and its newest macroinstruction (sections 5.5, 6.1). |
| R5 | Show what the machine does: modeled time, microcycles a second, MFLOPS, the array's busy share, and for each section its MFLOPS, the share of its cycles by opcode and by part used, its strobes, and the lights' mean duty (sections 5.3, 5.4, 6.3). |
| R6 | Show for each sequencer its latest glimpse: the address in its micro-address register, the routine there and its decoded microword, with the store's identity; take routine names only from a symbol file the user gives at run time (sections 6.4, 6.6). |
| R7 | Show for each sequencer the macroinstructions it starts: up to the last eight at each glimpse, the page keeping the last 32 it has seen with the ones it did not see counted; name each from the user's symbol file, and show a dispatch code only where no symbol file names it (sections 6.5, 6.6). |
| R8 | Show no entry of the catalogue's group *evidence*, whatever its name, and derive no value from one, while the channel carries the group like every other (sections 5.2, 6.7). |
| R9 | Mark every statistic's origin: in the drawer as a tag beside the value, in the strip and the top bar in the value's tooltip, and explain the tags in a legend (sections 5.2, 6.1). |
| R10 | Keep the diagnostics the page reports: the last sequence number, the frames and statistics samples dropped, the frame and tile events ignored, whether the last frame is held, its cycle and modeled time, the drawing buffer's size and pixel ratio, the tiles drawn and ignored, and the emulator's statistics (section 6.1). |
| R11 | On a machine with a framebuffer, show its picture in a card over the view's corner that enlarges to an overlay (section 6.8; `design-panel.md` F13). |
| R12 | Show a statistic the page names nowhere, of a group the page shows, in its group's tab, formatted by its unit and kind alone (sections 5.2, 6.3). |
| R13 | From 640 CSS pixels of width up, keep the view, the run state and the speed visible (section 6.9). |
| R14 | Give every rate both figures, the live rate and the machine rate, without a label on each figure (section 6.3). |

### 2.2 Non-functional

| # | Requirement |
|---|---|
| NF1 | Collection changes no result, modeled time included: every value is read through inspection, and every counter lives outside canonical state (design D24, D37; `design-panel.md` P2; invariant S1). |
| NF2 | Cost on the primary host measured before and after with `cm2-bench` (section 12.3); the activity histogram, whose cost the project owner bounded, at most 2% on the array workloads. |
| NF3 | The page keeps `design-panel.md` N8, 60 frames a second at the pixel budget: the layers update at most four times a second, outside the WebGL canvas, and use no backdrop blur (section 12). |
| NF4 | Readability: the code meets [style.md](style.md#readability-standard)'s standard. |
| NF5 | The page's logic that computes numbers is pure functions in `stats.js`, tested under JavaScriptCore in `make check` with no browser (section 11). |
| NF6 | Security in proportion to a local tool: the one input this document adds from outside cm2 is the user's symbol file, read by the existing bounded reader; every text the page shows goes through `textContent` (section 10). |

### 2.3 Non-goals

- Controlling the machine from the page, which `design-panel.md` §2.3
  rules out.
- A trace of every microinstruction or every macroinstruction: `-v`
  traces exist for that, and a stream at millions of words a second has
  no place on a page.
- Naming Paris calls. A Paris call issues none, one or several
  macroinstructions, depending on its arguments, the machine and the
  library's state (research survey §71, finding 8), so the page names
  macroinstructions only (section 6.5).
- The operands of a macroinstruction: the feed carries names, and the
  words after a macroinstruction's first are the user's data.
- A profile of where the microcode spends its time (section 15.10).
- Counting router messages: among further counts the project owner chose
  MFLOPS alone (section 5.1).
- A history of statistics beyond the sparkline's 60 s and the feed's 32
  entries, across reloads or across runs; the page records nothing.
- Remembering the drawer's state or the switches across reloads beyond
  what the browser restores of check boxes.
- Showing the framebuffer's picture on the room's colour display, which
  `design-panel.md` P11 forbids; the project owner chose to keep that
  screen dark.
- Themes, languages other than English, or a layout for printing.

## 3. Design overview

### 3.1 The core idea

**The view is the page.** The visitor came for the picture, so it fills
the window. The machine's name and the speed sit in a bar along the top
edge and the sequencers in a strip along the bottom edge, both
translucent and thin; the rest waits in a drawer. Each item the page
shows lives in the layer whose reader needs it.

**One self-describing record.** The panel does not send the speed, the
FIFO levels and the opcode counts as fields of their own. It sends a
catalogue once, each entry a name, a title, a unit, a kind, an origin, a
group and a scope, and then statistics samples of every entry's values.
The page places an entry by its group and formats it by its unit and
kind, so a statistic added in `cm2-emu` to a group the page shows
reaches the page with no change to the channel, the viewer or the
page, and one removed leaves no code behind. Only the cards of the
strip and the speed's caption name entries, from one table in
`stats.js`, and a card whose entry is missing leaves that line out.

**Counted where work commits.** A statistic counted by cm2 is written
only in the function that commits the work it counts: the sequencer's
slot commit for FIFO words and macroinstructions, the SPRINT part's
commit for FPU operations, and for array activity the one function
through which a section's count of clocked bundles advances. What each
count adds is a function of the bundle records, the configuration and
committed state. A fast path that skips work either skips none of the
counted kind, or advances clock counts through that same function with
the activity of the period it stands for. Such a count therefore reads
the same with fast paths on and off, as every fast path of cm2 already
must (design §12.1), and the pairs that compare fast paths compare these
counts too.

**A glimpse and a feed.** A sequencer executes millions of
microinstructions a second, far more than a page can show. Four times a
second the panel takes, per sequencer, a glimpse of the stored word at
its micro-address register and of the last eight macroinstructions the
sequencer started, which the sequencer records with one store each.
Each glimpse stands alone, so the outbox may drop any message without
breaking another. Names come from the user's symbol file; without one,
the page shows addresses and codes.

### 3.2 Diagram

```text
  machine (canonical state)              counters, host-side, not state
  [seq] run state, FIFO lines,           seq: FIFO words, macroinstruction
        micro-address, store words  -+        count and ring of 8, at the
  [array] cycle, clock counts        |        slot commit; the last
  [warning log] [inference record]   |        identification (5.5)
        |                            |   array: activity histogram per
        |                            |        section, in section_clocked()
        |                            |        (5.3); path counters
        |                            |   SPRINT: FPU operations per range's
        |                            |        first block, at commit (5.4)
        v                            v
  cm2_inspect_stats()        cm2_inspect_microcode(), one per sequencer
        |  values in catalogue order     |  address, word text, routine,
        v                                v  feed: names from the user's
  panel (after a reply, when a frame       symbol file, else codes
        is due, at most 4 a second):
        FRAME, then STATS, then MICROCODE x sequencers, then tiles
        --> outbox --> one-way channel (design-panel.md 5.4, 6.3, 6.4)
        |
        v
  viewer: validates; keeps the latest frame, state, statistics sample
        and glimpse per sequencer; model.json with title,
        configuration, symbols, statistics (design-panel.md 5.5, 6.8)
        |  events: frame, tile, stats, microcode, state
        v
  page: panel.js (start, events, layers) -- stats.js (pure: window,
        speed, rates, shares, formats, feed) -- scene.js (view) --
        picture.js (framebuffer card)
```

### 3.3 Data flow

Follow one statistics sample on a machine of 65,536 processors and four
sequencers running the blinking display. A FEBI access completes, the
route sends its reply, and the panel's `after_reply` finds a frame due
and at least 250 ms of host time since its last statistics sample. It
offers the frame (`design-panel.md` §6.3). It then reads its monotonic
clock and calls `cm2_inspect_stats()`, which observes the array (the
frame's observation has drained the queue, so nothing executes) and
reads 94 values in catalogue order: 22 per sequencer, among them the run
state, the FIFO levels and words, the macroinstructions, the FPU
operations and fifteen activity rows of the sequencer's section, and six
for the machine. The panel encodes a STATS and offers it. Then for each
sequencer it calls `cm2_inspect_microcode()`, which takes the address in
the core's micro-address register, describes the stored word there,
names its routine from the user's symbol file, copies the core's last
identification and its newest macroinstructions, and names each of
those; the panel encodes a MICROCODE and offers it. Each offer enters
the outbox if it is empty after the previous send, and is dropped and
counted otherwise, each on its own.

The viewer checks the STATS against the catalogue it read after HELLO
and stores it as the latest statistics sample; each event stream writes
a `stats` event. In the browser, `panel.js` hands the event to
`stats.js`, which appends it to the window and returns the
effective clock (6.93 MHz), the rates (input words a second per
sequencer, live and at the machine's speed), the shares (each section's
opcode mix over the window) and the levels; `panel.js` writes them into
the top bar, the cards and, if open, the drawer's tab. The `microcode`
events update the cards' macroinstruction lines and the Microcode tab,
whose feed `stats.js` merges with what the page has seen.

### 3.4 Where the pieces live

```text
src/array/
  decode.c             each section's activity cell at decode (5.3)
  array.c, audit.c     section_clocked(), the one advance of a section's
                       clock count, which counts its activity; the
                       repeats' cells and skipped cycles (5.3)
src/sprint/
  sprint.c             the FPU operations at commit, per range's first
                       block; sprint_read_fpu_operations() (5.4)
src/fpu/
  fpu.c, wtl3132.c,    fpu_word() returns the operations the word's
  wtl3164.c            instruction performs per node (5.4)
src/seq/
  seq_step.c           a word with WCS-SP-4 that calls through the
                       dispatch register sets SEQ_FX_MACRO (6.5)
  seq.c                the FIFO words and macroinstructions at the slot
                       commit; seq_core_store_identified() keeps an
                       identification and empties the ring (5.5)
  seq_slot.c           identify_stores() passes what it found to
                       seq_core_store_identified()
  seq_inspect.c        "ififo-words", "ofifo-words"; the feed's reader
src/load/
  symbols.c            the name-only lookups and the index by code (7.3)
src/core/
  inspect.c            the catalogue, cm2_inspect_stats(),
                       cm2_inspect_microcode() (design-panel.md 7.2)
  assets.c             cm2_known_file_by_hex() (7.3)
src/panel/
  panel.c, channel.c   CATALOGUE, STATS, MICROCODE (design-panel.md
                       5.4, 6.3, 6.4)
tools/cm2-emu/
  serve.c, replay.c    -y: the symbol file's load and checks (6.6)
tools/frontend/lib/cm2fe/
  panel.rb             -y passed through, and its default
tools/panel/
  lib/cm2panel/channel.rb   the messages' validation
  lib/cm2panel/server.rb    the latest statistics sample and glimpses
  lib/cm2panel/layout.rb    model.json's title, configuration, symbols,
                            statistics
  web/index.html       the layers' markup (6.1)
  web/panel.css        the layers' style (6.1, 6.9)
  web/panel.js         start, events, the layers' text (6.1-6.8)
  web/stats.js         pure functions: window, speed, rates, shares,
                       formats, feed (7.2)
  test-stats.js        the tests of stats.js under JavaScriptCore (11.2)
```

## 4. Invariants

**S1. A statistic changes no result.** No result of a run (design §1.2),
modeled time included, and no element of its canonical state depends on
whether or how often statistics and glimpses are taken.

- *Why it holds.* The counters this document adds (each section's
  activity histogram, the SPRINT part's FPU operation slots, each core's
  FIFO words, macroinstruction count and ring, and its identification
  cache) are host-side members outside canonical state. No item of the
  array's tables names them, the sequencer's state schema declares its
  member "not state", and the SPRINT part's schema has no field for its
  slots, so no snapshot, digest, comparison of state or restore reaches
  them. They are written where the work they record commits, and no
  step, slot or skip decision reads them. The panel reaches them only
  through the inspection handle (`design-panel.md` P10), whose functions
  drain and read (design D3); reading the next micro-address and a
  store word reads committed state between advances.
- *What would break it.* A counter declared as an item or a schema
  field; a step, slot or skip decision that reads a counter; an
  inspection function that writes.
- *How it is checked.* The observer pair of `design-panel.md` §11.4,
  which replays every recorded stream with the panel on and off, runs
  with statistics and glimpses at every frame due instead of every
  250 ms, so they are taken as often as possible; the import check of
  `design-panel.md` P10 keeps the panel to inspection.

**S2. A statistic counted by cm2 is the same with every fast path on and
off.** At every delivery point, every value of origin *counted by cm2*
is equal across the engine, shard and fast-path pairs that design §12.1
runs and across the sequencer's skipping pairs.

- *Why it holds.* By construction, in three parts.
  1. *One writer each.* FIFO words and macroinstructions are written in
     `seq_commit_slot()`, the one function that applies a committed
     slot's effects; a section's activity in `section_clocked()`, the
     one function that advances its count of clocked bundles, the
     element restore `cm2_array_restore()` aside, which sets it; FPU
     operations in `sprint_commit()`, the one function that applies the
     part's work.
  2. *Inputs that no fast path changes.* What each writer adds is a
     function of the bundle records, the configuration and committed
     state. An activity cell comes from the opcode, the section's
     `field_parts` and the strobe, never from `used_parts`, which
     `sprint-lazy` changes; `field_parts` leaves out settle-only slots,
     and adding or removing one is the only change a fast path may make
     to a decode (section 5.3; `design-array.md` §7.2). An FPU weight is
     that of the instruction a word executes, computed where the model
     decides it, in a word in which the part acts under both settings of
     `sprint-lazy` (section 5.4). The FIFO and macroinstruction counts
     come from a committed slot's effects.
  3. *Skips.* A sequencer skip applies only periods whose slots have no
     effect but their bundles and samples, a rule each skipper tests as
     an allowlist of effect kinds (`design-sequencer.md` §§6.9, 6.17). A
     FIFO word is an effect, and so is the start of a macroinstruction
     (section 5.5), so no skip passes over either. An array repeat, idle
     or quiet, holds no SPRINT action, since an idle bundle's actions
     are inert and a quiet window passes the owner test, which admits no
     used part (`design-array.md` §§6.15, 6.17); and it advances each
     clock count only through `section_clocked()`, with the cells of the
     period it executed, so it counts for each copy what that period
     counted. A copy executes the same bundles from the same state, and a
     cell does not depend on a copy's MADDR lines (design D35). Fusion,
     sharding and run-ahead commit every bundle they step through
     `commit_step()`, and the FPU slots are kept per range's first block,
     so their per-section sums do not depend on how shards divide a
     section.
- *What would break it.* A count read from a scheduling mask or flag; a
  fast path that changes what a part's slot does other than by adding or
  removing a settle-only slot; a write of a section's clock count
  outside `section_clocked()` and `cm2_array_restore()`; a FIFO effect
  or a slot applied outside `seq_commit_slot()`; a macroinstruction
  recorded anywhere but from its effect; an FPU weight counted in the
  receive instead of at commit, or for an instruction the model does not
  execute; a repeat admitted over a SPRINT action.
- *How it is checked.* The sequencer's machine-level pairs, with idle
  and active skipping toggled, compare every *counted by cm2* value of
  `cm2_inspect_stats()` and each core's feed at every FEBI access
  (`design-sequencer.md` §11.4); the array's engine, shard, fusion and
  drain pairs compare the activity histograms (`design-array.md` §11.4);
  SPRINT's differential suite compares each section's FPU operations
  across `sprint-lazy`, the transfer fast paths, `fpu-host` and shard
  counts (`design-sprint-fpu.md` §11.4); a decode test compares every
  section's `field_parts` across the fast-path sets
  (`design-array.md` §11.2); a source check confines the writes of a
  section's clock count (section 11.5).

**S3. A section's activity accounts for each of its clocked cycles
once.** Between two statistics samples that no element restore
separates, the growth of section s's histogram, summed over its cells,
equals the growth of its count of clocked bundles.

- *Why it holds.* By construction: `section_clocked()` adds the same
  number to the count and to one cell, and it is the count's one writer
  besides `cm2_array_restore()`, the element restore through which a
  snapshot's restore and a test program's assignments set state. A
  snapshot's restore builds a fresh machine, whose histograms start at
  zero; a test program sets its counts before it runs, and no route
  that hosts the panel runs a test program. So only an element restore
  can separate the two.
- *What would break it.* Another writer of the count, or a cell counted
  without it.
- *How it is checked.* The source check of section 11.5, which finds the
  count assigned only in `section_clocked()` and in
  `cm2_array_restore()`; the property test of section 11.4.

**S4. A dispatch code reaches the page only where no symbol file names
it, every name comes from the user's symbol file, and cm2's tree holds
no table that pairs codes, addresses and names.**

- *Why it holds.* `src/core/inspect.c` and `src/panel/` reach a symbol
  file only through two name-only lookups,
  `cm2_symbols_name_containing()` and `cm2_symbols_name_of_code()`
  (section 7.3), which return a name or NULL and never a routine, its
  code or its range. `cm2_inspect_microcode()` sets a feed entry's code
  only where its name is NULL, and the encoder writes either the name or
  the code of an entry (`design-panel.md` §5.4). Names exist only in a
  file the user named on the command line.
- *What would break it.* A lookup in those files that returns a
  `cm2_routine_t`; an entry encoded with both; a table of names built
  into cm2; a symbol file shipped in the tree.
- *How it is checked.* A source check that `src/core/inspect.c` and
  `src/panel/` name neither `cm2_routine_t` nor a function returning it
  (section 11.5); the encoder's tests of named and unnamed entries; the
  separation check of the tree (design §2.3) refuses historical material
  outside `historical/`.

**S5. Names that may not match the store say so.** When the store is
not identified or not a known image, the symbol file is not a known
file, or the two are known files of different builds, the page shows
the names with a caveat that says which.

- *Why it holds.* HELLO says whether the symbol file is known and each
  glimpse whether its store is; `cm2_inspect_microcode()` compares the
  two known-file entries with `cm2_known_file_same_build()` and sets the
  glimpse's other-build flag on a contradiction. The page words the
  caveat from those three facts alone (section 6.6).
- *What would break it.* A comparison of hashes instead of builds.
- *How it is checked.* The glimpse test of section 11.3 with a store of
  CMOST 6.1.1's image and the symbol file of the build "CMSS 6.1,
  Paris 6.1 final" sets the flag.

**S6. The effective clock is one function of two statistics samples.**
The number the page shows is `clock_hz` × (time_ns(b) − time_ns(a)) /
(host_ns(b) − host_ns(a)), with a the window's oldest statistics sample
and b its newest, and nothing else. Every caption line is a function of
the same window, the run's state and the catalogue; the staleness line
alone also takes the seconds since the last statistics sample by the
page's own clock.

- *Why it holds.* `speed()` of `stats.js` is the only code that computes
  the number, from the statistics samples' `host_ns`, stamped by the
  panel, never from arrival times (section 6.2). The page reads its own
  clock, `performance.now()`, only for the staleness test, which decides
  only whether the staleness line applies and how many seconds it
  reports (section 6.2).
- *What would break it.* A second computation in `panel.js`, or a rate
  or a caption computed from `performance.now()`.
- *How it is checked.* The tests of `speed()` and `caption()` under
  JavaScriptCore, with statistics samples whose arrival differs from
  their stamps (section 11.2).

**S7. No entry of group *evidence* reaches the page.** The channel
carries the group, and the page neither shows any of its entries nor
derives a value from one, whatever their names.

- *Why it holds.* `stats.js` has a list of hidden groups, which holds
  *evidence*, and one predicate, `visible()`, that tests an entry's
  group against it. Each of its functions that looks an entry up in the
  catalogue asks `visible()` first: `groupEntries()`, which gives every
  table its rows, `entryIndex()`, which finds the entries the cards and
  the caption name, and `derived()`'s scan for the opcode rows.
  `panel.js` reaches an entry only through an index one of them
  returns. The test is of the group, so an entry added to the group, or
  under a name the page looks up, stays hidden with no edit of the page.
- *What would break it.* A lookup in `stats.js` that skips `visible()`,
  code in `panel.js` that scans the catalogue itself, or a skip that
  tests an entry's name.
- *How it is checked.* The tests under JavaScriptCore of
  `groupEntries()`, with an evidence-group entry under another entry's
  name and an evidence name in a shown group, and of `entryIndex()` and
  `derived()`, with evidence-group entries named `flops` and `op-route`
  (section 11.2).

## 5. Data model

### 5.1 What `cm2-emu` knows at run time

The inventory below lists every candidate considered, what it means,
where it comes from, its origin, its cost on the emulation thread, and
what carries it. "Header" means a field of the STATS header, "row" a
catalogue entry, "HELLO" a field of HELLO and "MICROCODE" a field of the
glimpse (`design-panel.md` §5.4). Costs are estimates, explained in
section 12.2.

**Recommended.**

| Candidate | Meaning | Source | Origin | Cost | Carried by |
|---|---|---|---|---|---|
| effective clock | the clock rate the machine runs at in host time (section 6.2) | `cm2_inspect_time_ns()`, the panel's `cm2_host_monotonic_ns()` | machine and host | two reads a statistics sample | header `time_ns`, `host_ns` |
| microcycles a second | slots per second; each running sequencer executes one microinstruction a slot | the array's cycle, `CM2_ARRAY_COUNTER_CYCLE`, canonical | machine | one item read | header `cycle` |
| modeled time | the machine's time since power-up | `cm2_inspect_time_ns()` | machine | one read | header `time_ns` |
| identity | title, processors, sequencers, memory, FPU, SPRINT version, chip kind, microcontroller revision, Nexus, clock, FEBI units and addresses, and the configuration hash | the configuration's canonical text and `cm2_model_display_name()` | machine | once, at `panel_open()` | HELLO `title`, `configuration` |
| microcode identity | per sequencer: whether its store is identified, the store's digest, and for a known image its SHA-256, version, model, release, layout and dispatch cycle | the identification cache (section 5.5), the known-contents and known-file tables | machine | a copy a glimpse | MICROCODE |
| run state | per sequencer: reset, halted, running, or held at a breakpoint | pseudo-register "run-state" | machine | one read | row `run-state` |
| FIFO levels | per sequencer: words waiting in the input FIFO's chips and in the output FIFO's, out of 512 [SEQSCH sheets 1, 3] | pseudo-registers "ififo-count", "ofifo-count" | machine | two reads | rows `ififo-level`, `ofifo-level` |
| FIFO words | per sequencer: words the microcode took from the input FIFO and pushed to the output FIFO | counted at the slot commit (section 5.5) | counted by cm2 | one increment per word | rows `ififo-words`, `ofifo-words` |
| macroinstructions | per sequencer: the macroinstructions it started, and up to the last eight since its store's last identification | counted and recorded at the slot commit (sections 5.5, 6.5) | counted by cm2 | one store and one increment per macroinstruction | row `macroinstructions`; MICROCODE's feed |
| FPU operations | per section: the floating-point operations its FPUs executed | counted at the SPRINT part's commit (section 5.4) | counted by cm2 | one multiply-add per FPU word and range | row `flops` |
| array activity | per section: cycles by opcode, cycles that use each part, cycles that strobe the lights | the activity histogram (section 5.3) | counted by cm2 | one increment per section-cycle | 15 rows `op-*`, `part-*`, `strobes` |
| lights' mean duty | the mean over the lights of each one's duty in the last frame, the share of the frame's cycles it was lit | the frame's duties, on the page | machine | none in `cm2-emu` | FRAME, as sent |
| glimpse | per sequencer: the address in its micro-address register (bits 15:0), the stored microword there described field by field, and its routine's name | "micro-address", the store's raw word, `cm2_microword_describe()`, `cm2_symbols_name_containing()` | machine; names from the user's file | a description and a lookup a glimpse | MICROCODE |
| cycles skipped | cycles the array advanced past without stepping them, in an idle or a quiet repeat | path counter `CM2_ARRAY_COUNTER_SKIPPED_CYCLES` (section 5.3) | emulator | one item read | row `cycles-skipped` |
| one-pass bundles | bundles the packed engine stepped on its one-pass step | path counter `CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES` | emulator | one item read | row `chips-alone` |
| drains | drains of the run-ahead queue that executed a bundle | path counter `CM2_ARRAY_COUNTER_DRAINS` | emulator | one item read | row `drains` |
| host memory | bytes the machine's budget charges to host memory | `machine_budget_used(m, CM2_RESOURCE_HOST_MEMORY)` (`src/core/machine_impl.h`) | emulator | one read | row `host-memory` |
| inferences exercised | registered inferences the run has relied on so far | the inference record's entries with a first cycle | emulator | a pass over the registry's entries | row `inferences` |
| warnings | entries of the machine's warning log | `cm2_machine_warning_count()` | emulator | one read | row `warnings` |
| frames and statistics samples dropped | what the outbox dropped | the panel's own counts | emulator | none | FRAME `dropped`, STATS `dropped` |

Inferences exercised and warnings describe the evidence cm2 rests on,
not the machine, so their origin is *emulator*; they belong to group
*evidence*, which the channel carries and the page does not show
(section 6.7).

**Rejected.**

| Candidate | Why not |
|---|---|
| the global and error lines, sampled | A sample at four a second of a one-cycle value is noise; a duty of the lines would need per-cycle accounting in the step, at a cost the lights already pay once: each light shows its chip's global term (`design-panel.md` §3.3). |
| the performance monitor's count (`pm_count`, manual §9.4) | It counts what the guest's mode makes it count (real time, cycles, page faults or refreshes), so a number without the guest's intent misleads; the monitor and test programs read it. |
| router messages delivered | The project owner chose MFLOPS alone among further counts; this one would cost a count per message in the router's hot path. The activity histogram's `op-route` and `part-router` shares say how busy the router is. |
| inference names | The registry's entries come with statements; their names alone exceed the channel's largest message. Row `inferences` carries the count. |
| the Paris instruction stream as input FIFO words | The words mix a request's first word, which holds a dispatch code, with its operands, which only the microcode tells apart. The feed records what the microcode tells: each dispatch (section 6.5). |
| the operands of a macroinstruction | The feed names macroinstructions; operands are the user's data, and the page shows none. |
| a profile of routines by glimpses | Glimpses are taken where cm2 answers the front end, so they over-represent the routines that wait on it (section 6.4); a fair profile needs a count per slot (section 15.10). |
| the cost model's internals (microcycle lengths, stalls) | They describe cm2's timing model, not the machine a visitor sees; `design-timing.md`'s own tools show them. |
| host processor use | The operating system's tools show it, and reading it would add an import to `src/panel/`'s row of the host-time allowlist (`design-panel.md` P3) for no machine fact. |
| the picture on the room's display | `design-panel.md` P11; the project owner chose to keep that screen dark. |

### 5.2 The statistics catalogue

The catalogue is a table in `src/core/inspect.c`, a function of the
build alone, read through `cm2_inspect_catalogue()` (`design-panel.md`
§7.2). Its rows, in order:

| Name | Title | Unit | Kind | Origin | Group | Scope | Full scale |
|---|---|---|---|---|---|---|---|
| `run-state` | run state | state | level | machine | sequencer | sequencer | 0 |
| `ififo-level` | input FIFO | words | level | machine | sequencer | sequencer | 512 |
| `ofifo-level` | output FIFO | words | level | machine | sequencer | sequencer | 512 |
| `ififo-words` | words in | words | total | counted | sequencer | sequencer | 0 |
| `ofifo-words` | words to output chips | words | total | counted | sequencer | sequencer | 0 |
| `macroinstructions` | macroinstructions | count | total | counted | sequencer | sequencer | 0 |
| `flops` | floating-point operations | count | total | counted | activity | sequencer | 0 |
| `op-NAME`, one per opcode | cycles with NAME | cycles | total | counted | activity | sequencer | 0 |
| `part-NAME`, one per part | cycles using NAME | cycles | total | counted | activity | sequencer | 0 |
| `strobes` | cycles that strobe the lights | cycles | total | counted | activity | sequencer | 0 |
| `cycles-skipped` | cycles skipped | cycles | total | emulator | emulator | machine | 0 |
| `chips-alone` | one-pass bundles | cycles | total | emulator | emulator | machine | 0 |
| `drains` | drains | count | total | emulator | emulator | machine | 0 |
| `host-memory` | host memory | bytes | level | emulator | emulator | machine | 0 |
| `inferences` | inferences exercised | count | total | emulator | evidence | machine | 0 |
| `warnings` | warnings | count | total | emulator | evidence | machine | 0 |

The opcode rows are generated from `cm2_array_opcode_name()` for each of
the `CM2_ARRAY_OPCODES` opcodes of the chips' OP pins [BETA p. 7], in
their numbering (`nop`, `loada`, `loadb`, `store`, `read`, `loadi`,
`route`, `rug`, the names test programs spell them with), and the part
rows from `cm2_array_part_name()` for every `cm2_array_part_t`
(`router`, `cube-wires`, `sprint`, `matrix-board`, `direct-path`,
`io`). An opcode or a part added to the array therefore adds its row
with no edit of the catalogue. The table holds 28 rows: six of the
machine and 22 per sequencer, so a statistics sample carries 28 values
on a machine of one sequencer and 94 on one of four.

The fields mean, for the page (their encoding is `design-panel.md`
§5.4's):

- **unit** formats a value: a *count* or *words* as a number with
  thousands separators, *cycles* as a share of the header's cycles
  (section 6.3), *bytes* in KiB, MiB or GiB, and *state* as a run
  state's word.
- **kind** says whether the page shows how a value grows (a total) or
  the value (a level); a level with a nonzero **full scale** also shows a
  meter against it.
- **origin** chooses the tag (section 6.1).
- **group** chooses the place: *sequencer* the Machine tab's
  sequencers and the strip's cards, *activity* the Activity tab,
  *emulator* the Diagnostics tab, and *evidence* nowhere (section 6.7).
- **scope** says whether the entry has one value or one per sequencer;
  an activity row's per-sequencer values are its sections', section x
  being the part of the array that sequencer x drives
  (`design-partitions.md` §5.1).

`host-memory` has no full scale: the budget's limit is set when the
machine is built, and the catalogue is a function of the build
(`design-panel.md` §6.9).

### 5.3 The activity histogram

Each section of the array keeps, outside canonical state, a histogram of
its clocked cycles by three things its decode gives: the cycle's
opcode, the parts the section uses but a part whose slot only settles
(`field_parts`), and whether the cycle strobes the lights.

**The cell.** `section_parts()` (`src/array/decode.c`), which
`array_select()` calls for each clocked section of every bundle it
decodes, computes the section's cell beside its part masks:

```c
/* Cells of a section's activity histogram: opcode, field parts, strobe. */
#define ARRAY_ACTIVITY_CELLS	(ARRAY_OP_COUNT << (CM2_ARRAY_PART_COUNT + 1))

/* In array_selection_t, beside field_parts: */
	/*
	 * The section's cell of the activity histogram,
	 * ((op << CM2_ARRAY_PART_COUNT) | field_parts) << 1 | strobe, strobe
	 * being whether the cycle latches the lights.
	 */
	uint16_t		 activity_cell;
```

With eight opcodes and six parts the histogram has 1,024 cells, 8 KiB a
section, 32 KiB on a machine of four sections; the assertion that a part
mask fits a byte (`src/array/array_types.h`) bounds it at 32 KiB a
section. The cell is a function of the section's record without its
MADDR lines and of the configuration's modeled parts, as the cycle and
the selection it comes from are (design D35). The decode memo serves the
cycle, but the selection is computed for each clocked section at issue
(`design-array.md` §6.18), so the cell costs one shift and two ORs per
section-cycle issued, beside the masks `section_parts()` computes there.

The cell takes `field_parts`, not `used_parts`. With `sprint-lazy` off,
SPRINT declares a settle-only slot in every bundle, which joins
`used_parts` and `hook_parts` and stays out of `field_parts`; with it
on, no such slot exists. A count of `used_parts` would therefore differ
with that fast path. `field_parts` leaves settle-only slots out, and a
fast path may change what a slot does only by adding or removing one
(`design-array.md` §7.2), so `field_parts` is the same under every
fast-path set: a function of the record and of the configuration's
modeled parts, which is the rule decision D37 sets for every count of
modeled work.

**The one advance of a clock count.** A section's count of clocked
bundles (`pipeline.clocked`) advances in one function, which counts the
bundles it advances by in the same call:

```c
/*
 * Advance section state's count of clocked bundles by copies of one
 * bundle whose activity cell is cell, and add copies to that cell of the
 * section's histogram. Besides cm2_array_restore(), which sets the count
 * from a snapshot or a test program and leaves the histogram alone, this
 * is the count's only writer, so every bundle by which the count grows
 * is counted in exactly one cell, whether a step or a repeat accounts
 * for it.
 */
static inline void
section_clocked(array_section_state_t *state, uint16_t cell,
    uint64_t copies);
```

`array_section_state_t` gains `uint64_t *activity`, the section's
`ARRAY_ACTIVITY_CELLS` counters, allocated with the array and charged
to its budget (design §2.4). The three ways a count advances all go
through `section_clocked()`:

- **A stepped bundle.** `pipeline_record()` takes the section's state
  and the cycle's cell; after it rotates the sense pipeline it calls
  `section_clocked(state, cell, 1)`. `commit_step()` calls it once per
  clocked section of every stepped bundle, on every path that steps
  bundles, fused and parallel runs included, on the step driver's
  thread.
- **The idle repeat.** `period_idle()` decodes each bundle of the period
  to test its idle mark; it also keeps each clocked section's cell, at
  most `CM2_ARRAY_PERIOD_MAX` × `CM2_ARRAY_MAX_SECTIONS` = 128 of them,
  in the repeat's frame. `skip_idle_copies()` executes the first copy
  through the step, which counts it, and then, in place of adding the
  skipped cycles to each count, calls `section_clocked()` for each
  bundle of the period and each section it clocks with copies − 1.
- **The quiet repeat.** `array_audit_bundle_begins()` keeps each
  clocked section's cell in the window's `array_audit_bundle_t`, beside
  the row it keeps there. For each section, `advance_past_copies()`
  reads the pipeline's form under the count before the copies
  (`array_section_form()`), then calls `section_clocked()` once for each
  bundle of the window that clocks the section, with the number of
  copies, in place of adding to the count, and only then writes the
  form back under the advanced count. The order matters: the form is
  read by the old count and written by the new one. The reference path,
  which issues each copy, counts through `pipeline_record()`. A copy's
  MADDR lines may differ from the window's (design D32), but a cell does
  not depend on them (design D35).

A repeat's whole cost in activity is at most 128 calls, whatever its
number of copies. A snapshot's restore builds a fresh machine, whose
histograms start at zero while its counts start at the snapshot's.

**Skipped cycles.** The two repeats advance the cycle count past the
cycles they do not step through one function, `array_skip_cycles()`, which
also adds them to the path counter `CM2_ARRAY_COUNTER_SKIPPED_CYCLES`,
"skipped-cycles". Like every path counter it counts cm2's work: with
`array-idle-skip` and `array-quiet-repeat` both off, the array steps
every copy and the counter stays 0.

**Reading.** `cm2_array_read_activity()` (section 7.3) sums one
section's cells into the catalogue's rows: each opcode's cycles, each
part's cycles and the strobing cycles. Every cell counts one
section-cycle, so the opcode rows of a section sum to its clocked
cycles (invariant S3); a cycle that uses two parts counts once in each
part's row, and a part whose slot only settles counts in none.

**Why a histogram and not separate counters.** Counting the opcode,
each used part and the strobe separately costs up to eight increments a
section-cycle; the cell is one. The derivation moves to the reader:
1,024 cells a section summed into 15 rows, at most 4,608 additions,
four times a second (section 12.2).

### 5.4 The FPU operation count

**What one operation is.** One FPU operation is one floating-point add,
subtract, multiply, divide or square root that one FPU executes, in
either precision; a fused or chained multiply-add is two. Every node has
one FPU, and all the FPUs of a section execute the instruction its
control state holds (`design-sprint-fpu.md` §6.9), so an instruction a
section executes counts its operations once per node of the section.
An instruction counts when the model executes it:

| Model | Instruction executed | Operations per FPU |
|---|---|---|
| WTL3132 | `fadd`, `fsub`, `fsubr` (F = 011, 010, 001) | 1 |
| WTL3132 | `fmac`, `fmna`, `fmns` (F = 111, 101, 110): a multiply and an add or subtract | 2 |
| WTL3132 | the miscellaneous functions of F = 000 (`fclsr`, `fstsr`, `fmode`, `fabs`, `float`, `fix`, `flut`); the reserved F = 100; and an arithmetic F whose ABin is the reserved code 5, which the model decodes as reserved and does not execute (`wtl3132-reserved-op`) | 0 |
| WTL3164 | a row with one unit's result whose operation is an add, a subtract, a multiply (single, double or mixed precision), a divide or a square root; a divide or square root the divide unit accepts | 1 |
| WTL3164 | a chained or a concurrent row: a product and a sum | 2 |
| WTL3164 | every other row: compares, conversions, passes and absolute values, integer and logical functions, wraps and unwraps, NOP, RESET, status and code-register transfers; a divide or square root the divide unit ignores, which executes nothing (`wtl3164-divide-overlap`); a reserved encoding | 0 |

A WTL3132 instruction formed in word w executes when word w + 1 is a
dynamic word, and is cancelled otherwise (`design-fpu.md` §6.1); it
counts in w + 1, and a cancelled one counts nothing. A WTL3164
instruction executes in the dynamic word that issues it; EXCR counts as
the code register's word it issues (`design-fpu.md` §6.2). The functions
are the data sheets' [WTL3132 p. 12; WTL3164 pp. 152-155], as the
models' tables give them.

**Why this definition.** TMC counted a chained multiply-add as two
floating-point operations: "we use chained multiply-add operations
exclusively, allowing two floating-point operations to occur per clock
cycle" [TGF p. 4]. The rates that paper reports counted only useful
operations, five multiply-adds as nine operations when one add merely
adds a product to zero [TGF p. 11]. Whether an operation is useful is
a property of the program, which the machine cannot see, so cm2 counts
every operation the FPUs execute; for a program of adds and multiplies,
its figure is therefore at least what TMC's convention gives. The
paper's measurements are all of stencil computations, which its compiler
executes as chained multiply-adds [TGF pp. 4, 11], so they say nothing
of a divide or a square root. Counting each of those as one operation,
and compares, conversions and moves as none, is cm2's choice, made by
the project owner; the MFLOPS tooltip says so: "an add, subtract,
multiply, divide or square root counts one, a multiply-add two; counting
a divide and a square root as one each is cm2's choice".

**Where it is counted.** The model reports the operations, the part
counts them at commit:

- `fpu_word()` returns the operations the instruction it executes
  performs per FPU: 0, 1 or 2. Each model computes the weight where it
  decides what executes, so an instruction the model does not execute
  weighs nothing. The WTL3132's `execute()`, which decides the
  instruction formed in the word before, takes it from the decoded
  instruction (`instr_t`): 2 for an arithmetic instruction that is fused
  (`KIND_ARITH` with `fused`), 1 for another arithmetic one, and 0 for
  every other kind, `KIND_RESERVED` among them, which the decode gives
  an arithmetic F whose ABin is reserved. A static word, which cancels
  the instruction, calls no `execute()` and weighs 0. The WTL3164's
  `w64_word()` takes it in its switch over the issued row's kind, after
  the stops the word may raise: 2 for a chained or a concurrent row, 1
  for a row of one unit's result whose operation is a floating add,
  subtract, multiply, divide or square root, by a switch over
  `w64_operation_t`, and for a long issue the divide unit accepts, and
  0 for an ignored long issue and every other kind. Both switches have
  no default, so the build's `-Wswitch-enum` makes them cover every
  enumerator.
- The part's receive keeps the weight in the range's pending effects,
  beside the load list it already keeps there.
- `sprint_commit()` adds the weight times the range's node count to the
  part's slot for the range's first block, `fpu_operations[first_block]`,
  when it applies the rest of the range's effects; `sprint_discard()`
  drops the weight with them, so a step that stops counts nothing.

The slots are host-side, one `uint64_t` per 1,024-processor block, at
most 64 and 512 bytes, allocated and charged with the part; its schema
has no field for them. A shard commits only its own blocks and writes no
section-wide state (`design-array.md` §6.13), so the slots of different
ranges are disjoint and need no synchronization; the drain that precedes
every read orders the shards' writes before it.
`sprint_read_fpu_operations()` (section 7.3) sums a section's slots
through a view, and gives 0 on a machine without FPUs.

**Why it is the same with fast paths on and off.** Every fast path of
the part and of the models is defined as equal to its reference in the
instructions that execute and in the words that decide or issue them
(`design-sprint-fpu.md` §§6.8, 6.10, 6.11; `design-fpu.md` §6.4). The
one fast path that changes whether the part acts in a word,
`sprint-lazy`, changes it only in words that decide nothing: an
instruction is decided or issued in a word with FPU fields, in which the
part acts under both settings, and records its readings there for the
same reason (`design-sprint-fpu.md` §6.8, "Records"). No repeat skips a
word in which the part acts (section 4, S2). So the count, taken where
the deciding word commits, is equal by the same argument that makes
those fast paths equal to their references.

### 5.5 The sequencer's observed counts and the identification cache

Each sequencer core keeps, outside canonical state, what observers read
of it beside its registers:

```c
/* The most recent macroinstructions a core keeps. */
#define CM2_SEQ_MACROS_RECENT	8

/*
 * What observers read of a core beside its state: counts of the modeled
 * work its committed slots did, its latest macroinstructions, and its
 * store's last identification. Not machine state: the schema declares
 * the member that holds it "not state", so no snapshot, digest or
 * comparison of state reaches it, and no slot reads it.
 */
typedef struct seq_observed {
	uint64_t		ififo_words;	/* SEQ_FX_IFIFO_POP commits */
	uint64_t		ofifo_words;	/* SEQ_FX_OFIFO_PUSH commits */
	uint64_t		macros;		/* SEQ_FX_MACRO commits */
	uint64_t		macros_kept;	/* macros when identified */
	/*
	 * The codes of the newest macroinstructions: the one counted as
	 * number n, from 0, is in macro_code[n % CM2_SEQ_MACROS_RECENT].
	 * Only those numbered from macros_kept on are kept.
	 */
	uint16_t		macro_code[CM2_SEQ_MACROS_RECENT];
	seq_identified_t	identified;	/* the last identification */
} seq_observed_t;
```

`seq_t` holds one per core, `observed[CM2_ARRAY_MAX_SECTIONS]`, a
member that `src/seq/state.schema` declares "not state" beside the
sequencer's other host-side members. A machine that is built or
restored starts with every count at zero.

**FIFO words.** `seq_commit_slot()` adds one to `ififo_words` when the
slot's effects carry `SEQ_FX_IFIFO_POP` and to `ofifo_words` when they
carry `SEQ_FX_OFIFO_PUSH`, in the commit that applies the effect. A word
the microcode takes passes the holding register once, so `ififo_words`
counts the words the microcode consumed, not the words the host wrote;
the input FIFO's level shows the host's backlog. `SEQ_FX_OFIFO_PUSH`
marks a word that joins the output chips; a word the microcode pushes
while they are full waits in the one pending register and joins them at
the host's next pop, which is no slot commit, so `ofifo_words` leaves it
out: at most one word each time the chips fill, since a word that loads
the output registers while one is pending stops the machine
(`ofifo-overrun`, `design-sequencer.md` §6.6). The catalogue's title for
the row, "words to output chips", says what it counts. The host's writes
into the input FIFO and a restore's refill of the FIFOs are not slot
commits and count nothing. The pseudo-registers "ififo-words" and
"ofifo-words" of `cm2_machine_seq_read()` read them (section 7.3).

**Macroinstructions.** A slot that starts a macroinstruction carries an
effect of its own, `SEQ_FX_MACRO`, with the macroinstruction's code in
the effects record (section 6.5 gives when a slot carries it, and why):

```c
#define SEQ_FX_MACRO		0x0800u	/* the slot starts a macroinstruction */

/* In seq_effects_t: */
	uint16_t		macro_code;	/* with SEQ_FX_MACRO */
```

The one helper that sets the bit, `seq_effects_macro()`, also sets the
code, as each effect bit is set only by its own helper in
`src/seq/seq_step.c` (`src/seq/seq_types.h`).
`seq_commit_slot()` stores the code at `macro_code[macros %
CM2_SEQ_MACROS_RECENT]` and adds one to `macros`: one store and one
increment per macroinstruction. Because the start of a macroinstruction
is an effect, each skipper's allowlist of effect kinds refuses its
slot, so no skip passes over a macroinstruction, whatever microcode the
store holds, and active skipping's comparison of effect kinds covers it.
The allowlists and the counted kinds are named masks in
`src/seq/seq_types.h`, `SEQ_FX_IDLE_SKIPPABLE`,
`SEQ_FX_ACTIVE_SKIPPABLE` and `SEQ_FX_COUNTED`, and a `_Static_assert`
that the counted kinds lie outside both allowlists makes this hold by
construction (`design-sequencer.md` §5.5).
`cm2_machine_seq_macros()` reads a core's count and its newest kept
codes, newest first: the smaller of `macros` − `macros_kept` and
`CM2_SEQ_MACROS_RECENT` of them (section 7.3).

**Identification empties the ring.** `seq_core_store_identified()`,
which keeps what an identification found (below), also sets
`macros_kept` to `macros`: the count goes on, and the ring keeps only
the macroinstructions started since the store's last identification, at
most eight. A store is identified in the core's first slot after it is
written, before any word of it runs, so every kept code was started by
the contents that identification describes. Between a write and that
slot the store reads as not identified, and the names of the entries
still kept carry that caveat (section 6.6).

**The identification cache.** The member keeps the result of the
store's last identification:

```c
/* What identify_stores() found for a core's store; not machine state. */
typedef struct seq_identified {
	cm2_sha256_digest_t	 digest;	/* the store's contents */
	seq_known_identity_t	 identity;	/* entry NULL: unknown */
	seq_known_verdict_t	 verdict;
} seq_identified_t;
```

`identify_stores()` (`src/seq/seq_slot.c`) fills it where it calls
`seq_core_store_identified()`, with the digest it computed and the
verdict and identity `seq_known_identify()` returned, for the silent
and the warned outcomes alike. A strict refusal leaves the store
unidentified and the cache as it was; the store's dirty flag, which
stays set, tells a reader that the cache does not describe the store.
`cm2_machine_store_identified()` (section 7.3) returns the cache when
the store is not dirty, and "not identified" otherwise: a store being
loaded or changed by TMC's breakpoint utility
(`design-sequencer.md` §6.11), a fresh machine, or a restored one, whose
stores stay dirty until their first slot (`store_dirty` restores as 1,
`src/seq/state.schema`). Reading the cache costs nothing, where hashing
on request, as `cm2_machine_store_identity()` does, costs about 0.43 ms
a core, 7 ms a second for four cores glimpsed four times a second
(section 15.17). The 0.43 ms is the SHA-256 of 1 MiB, a store's raw
words, with the ARMv8 SHA-2 instructions: 0.425 to 0.430 ms over three
runs on the primary host, an Apple M4 Max, built by Apple clang 21.0.0
with `-O2` (measured, host measurements §4, as `design-sequencer.md`
§6.11 cites it).

### 5.6 The page's state

`panel.js` keeps what the events gave, and `stats.js` derives every
number from it:

```js
// What the page knows of the run; every number shown derives from it.
const run = {
	model: null,		// model.json, frozen
	window: [],		// statistics samples of the last W of host time
	first: null,		// the first statistics sample this page saw
	final: null,		// the final statistics sample, at the run's end
	spark: [],		// [host_ns, mhz] of the last 60 s, at most 240
	frame: null,		// the latest frame event, decoded
	state: null,		// the latest state event
	glimpse: [],		// per sequencer, its latest microcode event
	feed: [],		// per sequencer: { last, items }, newest first
	ignored: { frame: 0, tile: 0 },	// events not drawn
	lastStatsAt: 0,		// performance.now() at the last stats event
};
```

A statistics sample in `window` keeps its decimal strings as `BigInt`s,
since a 64-bit count can exceed 2^53; a rate or a share becomes a
`Number` only after the subtraction. A feed holds at most 32 items,
each a macroinstruction (a name or a code) or a gap with the number of
macroinstructions the page did not see (section 6.5).

### 5.7 Memory

| Holder | Size | Lifetime |
|---|---|---|
| array: activity histograms | 8 KiB a section, 32 KiB at four | the array's |
| array: a repeat's cells | at most 256 bytes in the idle repeat's frame; 8 bytes per bundle of the audit's window, 256 at most | a call; the array's |
| SPRINT: the FPU operation slots | 8 bytes per 1,024-processor block, at most 512 bytes | the part's |
| sequencer: the observed counts, the ring and the identification cache | about 120 bytes a core | the machine's |
| a parsed symbol file's index by code | 16 KiB | the parsed file's |
| page: window, sparkline, glimpses, feeds | under 250 KiB | the page's |

The histograms are charged to the machine's budget with the array's
other host-side tables, and the slots with the SPRINT part (design
§2.4). The panel's and the viewer's buffers are `design-panel.md` §5.8's.

## 6. Algorithms and behavior

### 6.1 The layout

**What a visitor sees first**, in a window of 1,440 × 900 CSS pixels, on
a machine of four sequencers:

```text
+------------------------------------------------------------------------------------------------+
| CM-2  65,536 processors * 4 sequencers * 256 Kbit each     [ RUNNING ]         1.40 MHz        |
| FPU wtl3132 * microcode 6104 (CMOST 6.1.1, runtime 6104)                   __/\__/\___  [i] [*]|
|                                                                            0.20 x real time    |
+------------------------------------------------------------------------------------------------+
|                                                                                                |
|                                                                                                |
|                       the 3D view: the cabinet, its lights and the room,                       |
|                       filling the window under the two bars                                    |
|                                                                                                |
| +--------------------+                                                                         |
| | framebuffer    [x] |                                                                         |
| |    (picture)       |                                                                         |
| +--------------------+                                                                         |
+------------------------------------------------------------------------------------------------+
| sequencer 0  running | sequencer 1  running | sequencer 2  halted     | sequencer 3  held      |
| in [###.....] 122    | in [#.......]  30    | in [........]   0       | in [##......]  61      |
| 2.1 k words/s * 840  | 0.4 k words/s * 95   | 0 words/s * 0           | 0 words/s * 0          |
|  macroinstructions/s |  macroinstructions/s |  macroinstructions/s    |  macroinstructions/s   |
| <macroinstruction>   | <macroinstruction>   | no macroinstruction yet | <macroinstruction>     |
+------------------------------------------------------------------------------------------------+
| machine time 0:12:34.567 * 0.68 M microcycles/s                                                |
| 82 MFLOPS * 410 at machine speed * array busy 38%                                              |
+------------------------------------------------------------------------------------------------+
```

- **The top bar**, 64 px tall, holds three groups. On the left the
  machine: its title in large type and the identity line (processors,
  sequencers, memory per processor), and under it the FPU and the
  microcode of sequencer 0, "no microcode started" before any store is
  identified, and "sequencers differ" when their identities differ. In
  the middle the run state as a badge: RUNNING while the run runs and a
  sequencer runs, IDLE while it runs and none does, STOPPED or ENDED
  with the reason once the final state arrives, and before the first
  state the event stream's own word (connecting, reconnecting,
  disconnected). Whether a sequencer runs is read from the newer
  observation by cycle: the latest frame's running mask or the newest
  sample's run states, whichever was taken at the later cycle, the
  frame on a tie, so a held or dropped message of either kind never
  leaves the badge behind the other. On the right the speed
  (section 6.2): the number in 40 px tabular figures, the sparkline
  beside it, the caption under it, and two buttons, `[i]` for the
  drawer and `[*]` for the View popover.
- **The strip**, two rows along the bottom edge. The upper row has one
  card per sequencer, numbered as the configuration numbers them, not
  lettered as the Status panel's lamps may be, since which lamp shows
  which sequencer is one of the readings that are not established
  (`design-panel.md` §5.2, reading L6). A card shows the run state in
  words with a coloured dot, the input FIFO's level as a meter of 512
  words with its number, the live rates of the words the microcode takes
  from the input FIFO and of the macroinstructions it starts, and the
  newest macroinstruction: its name, or "code N" where no symbol file
  names it, or "no macroinstruction yet". The lower row is the machine
  card: modeled time, microcycles a second, MFLOPS with its machine
  rate, and the array's busy share (the share of possible section-cycles
  whose opcode is not `nop`). At
  widths of 1,100 px and above the strip is at most 160 px tall.
- **The drawer**, 26rem wide, slides over the right edge when `[i]` is
  pressed and closes with `[i]`, Escape or its close button. It covers
  the view rather than shrinking it, so the camera's framing never
  changes. Its tabs:

```text
                                         +----------------------------------------------+
                                         | Machine | Activity | Microcode | Diagnostics |
                                         |----------------------------------------------|
                                         | CM-2, configuration 8c1f...                  |
                                         |   model cm-2        clock-hz 7000000         |
                                         |   processors 65536  sequencers 4             |
                                         |   memory-bits 262144 (2 GiB in all)          |
                                         |   chip beta         sprint version-2         |
                                         |   fpu wtl3132       microcontroller rev-4    |
                                         |   ... every pair, in canonical order         |
                                         | Microcode                                    |
                                         |   sequencer 0  6104, CMOST 6.1.1, runtime    |
                                         |     6104; primary layout; dispatch cycle 16; |
                                         |     image 3f9c...; store 77a0...             |
                                         |   symbol file  known, same build; 5b2e...    |
                                         | Sequencers               live /s  machine /s |
                                         |   0 running  in 122/512  out 0/512           |
                                         |     words in       2.1 k     10.5 k  [c]     |
                                         |     macroinstr.     840      4.2 k   [c]     |
                                         +----------------------------------------------+
```

  - *Machine*: the title, the configuration hash and every
    configuration pair from `model.json`'s `configuration`, with
    `memory-bits` also given as the machine's memory in all; per
    sequencer its microcode identity (section 6.4); the symbol file's
    state (given or not, known or not, its SHA-256); the entries of
    group *sequencer*, each with its level or its two rates and its
    origin tag ("[c]" above stands for the tag "counted by cm2").
  - *Activity*: per section, its FPU operations a second, live and at
    the machine's speed (78 M a second is 78 MFLOPS), and a meter for
    each opcode row, each part row and the strobes, each its share of
    the window's cycles (section 6.3), and for "not clocked"; the
    lights' mean duty from the last frame; and one sentence saying these
    are counted by cm2 over the last 2 s, with the definition of an FPU
    operation (section 5.4). A catalogue without activity rows leaves
    the table out, and the sentence says the build counts no array
    activity.
  - *Microcode*: per sequencer, the latest glimpse in full and the
    macroinstruction feed (sections 6.4, 6.5), with the two sentences on
    sampling and on macroinstructions those sections give.
  - *Diagnostics*: the last sequence number, frames dropped, statistics
    samples and glimpses dropped, the frame events ignored, whether the
    last frame is held, its cycle and modeled time in full, the drawing
    buffer's size and pixel ratio, on a machine with a framebuffer the
    tiles drawn and ignored, the entries of group *emulator*: the
    share of cycles skipped, the one-pass share, drains a second and
    host memory; and the legend of origins.
- **The View popover**, under `[*]`: the glow switch, the section tint
  switch, the help line (drag to orbit, wheel to zoom, double-click to
  reset), and the statement that the room, the DataVault, the display
  and the front end are decoration and show nothing of the machine
  (`design-panel.md` P11).
- **The error banner** spans the top of the view when the view cannot
  be created, its context is lost or a frame throws, with the messages
  of `design-panel.md` §9.1.

**Framing.** The bars lie over the view, so the start view frames the
cabinet in the band they leave clear: at a canvas of 1,280 × 800 CSS
pixels, with the top bar 64 px tall and the strip at most 160 px, the
cabinet seen from the start view lies between them. The view's
projection does not change for the bars: the camera looks at the
enclosure's centre and its vertical field of view is fitted to the
whole canvas (`design-panel.md` §6.11), so the start state's distance in
`model.json` (`design-panel.md` §5.5) is chosen far enough for the
cabinet to fit the band's shorter half, 240 px below the centre. The
manual layout check of section 11.6 confirms it.

**Origins.** In the drawer, a value of origin *counted by cm2* carries a
small tag "counted by cm2" and one of origin *emulator* the tag
"emulator"; a value of the machine's own state carries none. The strip
and the top bar have no room for tags, so their values give the origin
in their tooltip. The Diagnostics tab's legend explains the three.

**Style.** The bars are near-black at 72% opacity with light grey
text, so the room shows through and the text stays readable over the
lit cabinet; the drawer and the popover, which hold text read at
length, are at 97%, so the strip and the lights under them do not show
through their text; the one accent colour is the LEDs' red, used for the
running dots, the meters and the speed's sparkline; numbers use tabular
figures of the system's sans-serif font. No layer uses
`backdrop-filter`: a blur behind a layer is recomputed whenever the
canvas under it changes, every animation frame of a running machine,
while plain translucency is one blend in the compositor (recalled
browser behaviour, not measured; the manual performance check of
section 11.6 confirms N8 with the layers). Colours never carry meaning
alone: every state is also a word.

### 6.2 The speed

**Definition.** With `clock_hz` the configured clock (HELLO), and a, b
the oldest and newest statistics samples of the window:

```text
ratio = (b.time_ns - a.time_ns) / (b.host_ns - a.host_ns)  # modeled/host
mhz   = clock_hz * ratio / 1e6
```

`time_ns` is modeled time at the statistics sample and `host_ns` the
panel's monotonic clock there (`design-panel.md` §5.4 gives its rule),
so the jitter of the channel, the viewer and the event stream does not
enter the number. The number is the rate the emulated machine's clock
ticks at in host time: at real time it is the configured clock, 7.00 MHz
on a CM-2.

**The window.** `stats.js` keeps the statistics samples whose `host_ns`
lies within W = 2 s of the newest. One whose `time_ns` or `cycle` is
below its predecessor's (a restore went back), or whose `host_ns` is not
above its predecessor's, empties the window before it enters. With
fewer than two statistics samples the number is "-". At four a second
the window holds eight or nine, so the number moves smoothly, and a
change of pace shows within 2 s. No further smoothing applies.

**Format.** Always in MHz, with digits that keep three or four
significant figures: 100 or more, no decimals ("1,250 MHz"); 10 to 100,
one decimal; 1 to 10, two decimals ("6.93 MHz"); 0.001 to 1, three
decimals; below 0.001, "< 0.001 MHz". The ratio to real time takes two
significant figures ("0.99 x real time", "180 x real time").

**The caption** under the number is the first line that applies:

| Condition | Caption |
|---|---|
| the final state has arrived | "average since this page opened, stopped: REASON" or "... ended: REASON"; the number becomes that average (below) and dims |
| no statistics sample for 3 s of page time while running | "no news from cm2 for N s"; the number dims |
| no sequencer runs (no `run-state` value is the running state) | "no sequencer is running"; the number dims |
| the window's skipped share is 50% or more | "idle: cm2 skipped N% of the cycles" |
| fewer than two statistics samples in the window | "waiting for the run's first figures" |
| HELLO says the run is paced | "R x real time, paced" |
| otherwise | "R x real time" |

The skipped share is Δ`cycles-skipped` / Δ`cycle` over the window, from
the emulator row and the header; with no such row or no cycle in the
window the line does not apply. Staleness alone uses the page's clock,
`performance.now()`: `panel.js` stamps each `stats` event with it in
`lastStatsAt` and compares it with that stamp once a second, and the
seconds between decide whether the staleness line applies and give its
N. No other line, and no number, reads that clock (invariant S6).

**At the end.** The final STATS arrives before the final state
(`design-panel.md` §6.5), so the page shows the average from the first
statistics sample it saw to the final one, by the same formula, and the
host time between them. A page opened during the run saw its first
statistics sample then, which the caption's words say.

**The sparkline** plots one point per statistics sample, the windowed
MHz there, over the last 60 s (at most 240 points), on a 2D canvas
160 × 32 px, with a faint line at the configured clock. Its vertical
scale is linear from 0 to the larger of 1.25 times the configured clock
and the largest point shown, so an idle stretch that runs at many times
real time shows as a plateau above the line.

### 6.3 Rates, shares and levels

Every number of a statistic comes from the window, by one of four rules
chosen by the entry's kind, unit and group:

- **A level** is the newest statistics sample's value; with a full
  scale, a meter shows the value against it. A *state* level is the
  word `design-panel.md` §5.4 gives its value.
- **A total in cycles** is a share: Δvalue / Δ`cycle` over the window,
  the header's cycle being the machine's cycles. An activity row of
  section x is the share of the machine's cycles in which section x did
  that; its opcode rows sum to the share of cycles in which the section
  was clocked, and the remainder is shown as "not clocked". With no
  cycle in the window, shares are "-".
- **Another total** has two rates over the window: the live rate,
  Δvalue / Δhost, per second of host time, the time the visitor
  watches; and the machine rate, Δvalue / Δmodeled, per second of
  modeled time, the rate at the machine's own speed. With no modeled
  time in the window the machine rate is "-".

**Two figures without clutter.** The drawer shows a total's two rates
in two columns headed once per table, "live /s" and "machine /s", never
a label on each figure. The strip and the top bar have room for one
figure per value: they show the live rate, the one that moves with the
view, and give the machine rate in the value's tooltip. MFLOPS on the
machine card is the one value that shows both on the strip, "82 MFLOPS ·
410 at machine speed", since its machine rate is the figure a reader
compares with the machine's published rates.

**Derived values.** MFLOPS is the sum over sections of Δ`flops`,
divided by Δhost or Δmodeled in seconds and by 10^6. The array's busy
share is Σ over sections of (Δclocked − Δ`op-nop`) / (sections ×
Δ`cycle`), Δclocked being the sum of the section's opcode rows. A
value that fell between two samples of the window (a count a restore
changed) is "-", and is left out of a derived value, which is then
absent, until the sample before the change leaves the window; a restore
that takes the cycle or modeled time back empties the window, as for
the speed.
The lights' mean duty is Σ duty /
(255 × lights) over the latest frame of duties, and is not taken from a
held frame.

### 6.4 The microcode glimpse

At each statistics sample, after the STATS, the panel takes one glimpse
per sequencer through `cm2_inspect_microcode()` (`design-panel.md`
§7.2). Each glimpse stands alone, with its own modeled time, so it
means the same whether or not its STATS arrived. A glimpse holds:

- the sequencer's run state, and bits 15:0 of its micro-address
  register, UA<15:0>, the 16 bits the store decodes, taken from the
  pseudo-register "micro-address" (`seq_next_micro_address()`);
- the store's word at that address, described field by field by
  `cm2_microword_describe()`, as `cm2-dis` describes a word:
  `NAME=VALUE(MNEMONIC)` items separated by spaces. It is the word the
  core executes next, except in the first slot after a reset, which runs
  the all-zero reset word first; the Microcode tab calls it "the word at
  the micro-address", not the next instruction;
- the name of the routine whose range in the store's layout holds the
  address, from the symbol file given with `-y` (section 6.6), when one
  is given;
- the store's identity from its last identification (section 5.5):
  whether it is identified, its digest, and for a known image the
  image's SHA-256, its microcode version, the model it is built for,
  its release, its layout and its dispatch cycle, and whether that
  layout contradicts the configured FPUs;
- the sequencer's count of macroinstructions and up to its last eight,
  each named or given by its code (section 6.5).

**The address is the word's.** The micro-address has 18 bits. Its bank
bits, UA<17:16>, select no word: they are ones after a trap, a literal
transfer copies LIT<17:16> into them, and only the host's reads of the
micro-address show them (companion §§2.4, 4.7; `design-sequencer.md`
§6.4). The glimpse takes bits 15:0 alone, for the store read, the
routine's lookup and the message, and leaves the bank bits out. A
core whose last slot took a trap therefore glimpses its trap vector's
word, at 0xFFF0 plus the vector, as the store holds it. A stop message,
which gives the 18-bit micro-address, shows the bank bits above the
same 16.

**What it is and is not.** A glimpse is one microinstruction out of the
millions a sequencer executes each second, taken where cm2 has just
answered the front end (`design-panel.md` §6.6): after a FEBI access or
a yield. Accesses cluster where the front end talks to the machine, so
glimpses over-represent the microcode that waits on the front end, the
dispatch cycle and the FIFO waits; yields, one a modeled millisecond in
the full-system route, sample the rest more evenly. The Microcode tab
says so in one sentence: "Sampled four times a second where cm2 answers
the front end: a glimpse, not a trace."

**On the page.** The Microcode tab shows, per sequencer: the run state;
the identity line, such as "microcode 6104, CMOST 6.1.1, runtime 6104,
primary layout, dispatch cycle 16", or "control store not identified",
or "unknown control store, digest 77a0..."; the glimpse's address as
four hexadecimal digits and its routine in large type; the description,
wrapped in a monospace block; and the feed (section 6.5). An image built
for another model than the machine's, or a layout that contradicts the
FPUs, is marked with a warning sign and the words of the sequencer's own
warning.

**Addresses and names.** A glimpse's address and names come from the
user's run and the user's file and exist only on the page and in the
viewer's memory; cm2's tree holds neither. The rule that nothing in the
tree pairs a dispatch code with its routine, and that only a dated
research record gives a word's address beside a name
(`research-methods.md` §1), governs the tree, and the page writes
nothing into it.

### 6.5 The macroinstruction feed

**What cm2 counts as a macroinstruction.** A slot starts a
macroinstruction when all three of these hold:

1. its microword carries WCS-SP-4;
2. the slot's source for the branch-address bus is the dispatch
   register (BR-BUS-SRC-SEL 1), as the slot holds it in
   `slot->br_bus_src_sel`. A slot that takes a trap never meets this:
   `substitute_trap()` replaces the word's selection with the literal
   path's, and the bus then carries the trap address;
3. the 2910 takes the slot's next address from that bus
   (`SEQ_NEXT_BUS`).

The macroinstruction's code is the address the call takes from the
dispatch register. In TMC's dispatch cycles that address is the
request's dispatch code: the wait loop loads the register with bits
31:20 of the first FIFO word, and the call goes to the dispatch table's
entry for the code (companion §§4.4-4.6). The slot computation tests
the three conditions where it takes the next address
(`sequence_next_address()` in `src/seq/seq_step.c`) and records the
start as the effect `SEQ_FX_MACRO` with the code; `seq_commit_slot()`
counts it and keeps the code (section 5.5).

**Why this test.** TMC's 6.1.04 image sets WCS-SP-4 in six words, the
call words of its six dispatch cycles; each calls through the dispatch
register and pops the input FIFO. The six words that load the register
from the FIFO word's code field, the wait loops' words, carry WCS-SP-3
(companion §3.12; research survey §71, findings 1 and 2). Besides those
six calls, the register drives the branch-address bus in 4,628 words of
the image's primary layout: 2,369 counter loads, 2,231 closing jumps of
IMP steps, the IMP executor's 16 calls, and 12 jump tables, jumps and
calls through addresses held in registers (finding 2). A feed of every
transfer through the dispatch register would therefore record about one
entry per IMP step besides the macroinstructions, while the six marked
calls give one entry per front-end macroinstruction (finding 5). The
test reads microword fields only, so it names no address, holds in both
layouts and under whichever dispatch cycle the loader selects, and needs
no table.

*Inference.* That the six marked calls give exactly one entry per
front-end macroinstruction is established for the image's words and an
inference for a run [research survey §71, finding 5]; the cold-boot
replay of section 11.3 tests it macroinstruction by macroinstruction.
That a word with WCS-SP-4 is a dispatch call is TMC's convention in the
images cm2 knows, not a function of the hardware: the sequencer is not
known to read the bit (companion §3.12; reading seq-spare-bits). For
microcode the known-contents table does not know, the feed may be empty
or record other calls, and the Microcode tab says so (below).

**What it leaves out.** An IMP's steps, which the executor calls
through the dispatch register inside one EXECUTE-IMP macroinstruction,
are not macroinstructions: an IMP shows in the feed as its EXECUTE-IMP.
A call made inside a macroinstruction, such as an IMP's call of an
older routine through IMP-CALL-PARIS or the call to any address that
PHYSICAL-CALL-16-BIT-ADDRESS makes, carries no WCS-SP-4 and is not
recorded; the macroinstruction that makes it is (research survey §71,
finding 2).

**Equal with every fast path.** The start is an effect of the slot, so
it is recorded only where the slot commits, through
`seq_commit_slot()`, in lockstep and run-ahead sequencing alike. No
skipper's allowlist admits the kind, so no skip passes over a
macroinstruction whatever microcode the store holds; in TMC's images
the call word pops the input FIFO as well, which the allowlists refuse
too. The sequencer's skipping pairs compare each core's count and
codes (invariant S2).

**Names.** `cm2_inspect_microcode()` reads the core's count and its
newest kept codes, at most eight (`cm2_machine_seq_macros()`), and names
each code from the user's symbol file with `cm2_symbols_name_of_code()`.
Identification empties the ring (section 5.5), so a kept code was
started by the contents the store's identity describes, and the names
and their caveat follow that identity (section 6.6). An entry carries
the name, or the code where no name is found, never both (invariant S4).
The symbol file gives a code only to the routines a front-end request
can start (companion §7): 1,069 of the 5,751 entries of the 6.1.04
image's file (research survey §71, finding 14).

**What the label means.** The page calls the entries
"macroinstructions", never Paris instructions or Paris calls, because
the two do not correspond one to one. Of the 1,285 `CM_` entry points
of the 6.1.1 C library, 117 can send no macroinstruction, 324 at most
one routine besides the VP set-up loads, which the library skips when
the values it last loaded match, and 844 several, 406 of them because
the operation has versions for the kinds of FPU. With WTL3164s a
floating-point add sends the set-up and one EXECUTE-IMP, whose IMP
runs the operation as its steps [manual §12.5; research survey §71,
findings 8 to 10]. These count what an entry point can reach by direct
calls, not what one call sends; and 30 of the entry points, 26 of the
first group and 4 of the second, reach a call through a pointer or a
jump table that the survey did not follow, so they may send more than
their group says (finding 8).

**On the page.** A sequencer card's last line is its newest
macroinstruction from the latest glimpse: its name, "code N" where no
symbol file names it, "no macroinstruction yet" when the glimpse counts
none, and "-" before any glimpse has arrived. The page keeps the last
glimpse it got: no glimpse follows the final STATS (`design-panel.md`
§6.5), so a run shorter than one statistics period shows "-", and the
macroinstructions after the last periodic glimpse show in the final
count but not in the feed. The card's rate of macroinstructions comes
from the catalogue's `macroinstructions` row (section 6.3). The
Microcode tab shows the feed under the glimpse, newest first: up to 32
items, each a macroinstruction (a name, or a code in a monospace "code
N") or a gap, "N macroinstructions not shown". Under the feed:

- always: "Macroinstructions are the requests the front end sends this
  sequencer. One Paris call sends none, one or several, and an IMP runs
  inside one EXECUTE-IMP. Each glimpse brings up to the last eight; the
  others are counted, not shown.";
- when the store is identified but not a known image: "This microcode
  is not a known image. cm2 recognizes a macroinstruction by a mark
  TMC's microcode puts on its dispatch calls, which this microcode may
  not carry."

**The page's merge.** Each glimpse carries the count c and k entries,
its newest kept codes or names, at most eight. `mergeFeed()` of
`stats.js` keeps, per sequencer, the count `last` of the previous
glimpse it took and at most 32 items:

1. With no previous glimpse, the items become the glimpse's entries,
   and `last` becomes c.
2. A count below `last`, which only a machine built or restored since
   the previous glimpse gives (section 5.5), clears the items; the
   glimpse is then taken as the first.
3. Otherwise n = c − `last` macroinstructions are new. With n = 0
   nothing changes. With n of k or fewer, the newest n entries go in
   front. With n above k, the k entries go in front, followed by a gap
   of n − k.
4. Items beyond the 32nd are dropped, and `last` becomes c.

A glimpse the outbox dropped is therefore never a silent hole: the next
one counts what it did not bring.

### 6.6 Symbol files and names

**Where the file comes from.** The full-system route's guest loads its
microcode through the FEBI from the guest's own disk, so `cm2-emu` never
sees a host path to the image the run loads, and nothing on the host
pairs that image with a symbol file. The file therefore comes from the
command line, `-y FILE`, on `cm2-emu serve` and `cm2-emu replay` and on
the launcher's `cm2-launcher run`, `cm2-launcher restore` and
`cm2-launcher replay`; `design-panel.md` §7.4 specifies the flag and the
launcher's default, the image directory's copy of the symbol file that
lies beside the image the guest loads. That image is the CM-2 runtime's:
the guest configuration generator maps only the model `cm-2`, and the
launcher, which runs it at every launch, refuses any other model before it
starts anything, so the full-system route runs only a CM-2
(`design-frontend.md` §6.9, invariant I7) and the default always meets
a machine of its model. A symbol file built for another model than
the configuration's, such as a CM-2's given to a CM-200 that
`cm2-emu serve` runs without the launcher, draws check 3's warning
below, and under `serve -I` a refusal before the run starts.

**Checks at startup.** `cm2-emu` reads the file before `panel_open()`
as it reads every input file (design §1.3): `cm2_input_load()` with the
role `CM2_INPUT_SYMBOL_FILE` and the limit `CM2_SYMBOLS_MAX_BYTES`,
1 MiB, refuses a file that is not regular, is too large or cannot be
read, with a diagnostic that names no path; a file the known-file table
lacks, or one built for another model than the configuration's, draws
the usual warning naming its SHA-256 (`cm2_input_unknown_warning()`,
`cm2_input_check_config()`), a refusal under `serve`'s strict switch
`-I`; and `cm2_symbols_parse()` refuses a file that does not parse. A
refusal ends `cm2-emu` before `ready` or the first record. The parsed
file, its known-file entry or none, and its SHA-256 go to the panel in
`panel_params_t` (`design-panel.md` §7.3); HELLO carries the hash and
whether the file is known.

**At run time** a store's identity becomes known only when the guest
has loaded and started it, so the pairing of file and image can only be
judged at each glimpse. The page shows the names in every case, and
says when they may not match (invariant S5):

- a known store and a known file of different builds, by
  `cm2_known_file_same_build()`: the glimpse sets its other-build flag,
  and the page says "names may not match: the symbol file is of another
  build";
- a store that is not identified or not a known image, or a file that
  is not known: "names may not match: the store is not identified", "...
  the store is not a known image" or "... the symbol file is not a known
  file"; the warnings for an unknown store and an unknown file were
  given already, by the sequencer and at startup.

A routine is looked up in the identified image's layout, or, for a
store that is not identified or not known, in the layout the configured
FPUs take (`cm2_layout_for_fpu()`). A dispatch code names the same
routine in both layouts, so the feed's lookup takes no layout. A
contradiction found during the run stops nothing under either setting
of the strict switch, which acts at startup only: the panel observes,
and a stop caused by an observer would break invariant S1 (decision
D37).

**Without a symbol file** the glimpse carries the address and the
described word and no routine, the feed carries codes, and the page
shows "no symbol file: give one with -y to see names".

### 6.7 The evidence, off the page

The evidence is what the picture and the run rest on: the readings of
`design-panel.md` §5.2 that are not wholly established, the layout
knobs, and the catalogue's group *evidence*, the run's inferences
exercised and warnings. The page shows none of it, by the project
owner's choice:

- **The readings and the knobs** keep their labels and sources in
  `design-panel.md` §5.2 and the code that implements them;
  `model.json` carries `readings` and `knobs`, and the page does not
  read them.
- **The group *evidence*** travels on the channel like every other
  group, in the catalogue and in each statistics sample. Every lookup
  of the catalogue in `stats.js` skips the entries of a hidden group,
  and *evidence* is the one hidden group, so no table, card or derived
  value uses them. The skip tests the entry's group, never its name, so
  an entry the group gains is hidden with no edit of the page
  (invariant S7).
- **The statement that decoration shows nothing** is the View
  popover's (section 6.1).

### 6.8 The framebuffer's card

On a machine whose `model.json` says `framebuffer`, a card stands over
the view's lower left corner, above the strip: the title
"framebuffer", a fold button, and the picture's canvas, 320 CSS pixels
wide at the picture's aspect, drawn by `picture.js` as
`design-panel.md` §6.10 specifies. Before any tile arrives the card
reads "no picture yet". A click on the picture enlarges the card to an
overlay that fits the window less a margin, at the largest whole
multiple of the picture's size that fits, or scaled down to fit when
none does, with `image-rendering: pixelated` from `panel.css`; Escape
or a click closes it. The fold button folds the card to its title bar,
which stays to unfold it. The card is no part of the scene, and the
room's colour display stays dark (`design-panel.md` P11).

### 6.9 Narrow windows, input and accessibility

| Window width (CSS px) | Changes |
|---|---|
| 1,100 and above | as section 6.1 shows |
| 800 to 1,100 | the top bar's second identity line moves into the Machine tab; the sequencer cards drop their macroinstruction line; the drawer is 24rem |
| 640 to 800 | the sparkline hides; the sequencer cards shrink to the state's dot and word and the input FIFO's meter; the machine card shows modeled time and MFLOPS; the drawer covers the whole width |
| below 640 | the top bar keeps the title, the state badge and the speed's number; the strip keeps one line of state dots and hides the machine card; the framebuffer's card starts folded |

Each row is one media query of `panel.css`; the markup does not change
with the width, so no script follows the window's size except the
renderer's (`design-panel.md` §6.11).

**Input.** The canvas keeps its orbit, zoom and reset
(`design-panel.md` §6.10); the layers take the pointer only over
themselves, so a drag that starts on the view orbits even beside the
translucent bars. The drawer's button and the popover's are buttons
with `aria-expanded`; the tabs are buttons in a `role="tablist"` with
`aria-selected`; Escape closes the topmost of the enlarged picture, the
popover and the drawer. A meter is a `<meter>` element with its value,
minimum and maximum set as attributes, which `panel.css` styles. The
page writes no `style` attribute: visibility goes through the `hidden`
attribute and classes that `panel.css` defines, and the sparkline is
drawn on a canvas, so the content security policy's `style-src 'self'`
stands unchanged (`design-panel.md` §7.6).

**Updates.** `panel.js` writes the layers' text at most once per `stats`
or `microcode` event, about four times a second each, and the Activity
and Microcode tabs only while they are shown; a frame event updates only
the view, the lights' mean duty and the held state. Text goes through
`textContent` of elements built once at start, so an update changes
text nodes and attributes and never builds markup; the feed's 32 items
are 32 elements built at start and filled in place.

### 6.10 Worked example

A CM-2 at 7 MHz with four sequencers, unpaced, on the blinking display
after cold boot. The numbers are illustrative, chosen to show the
arithmetic, not measured. The page has these statistics samples in its
window, `host_ns` and `time_ns` in seconds for brevity:

| Statistics sample | host | time | cycle | `cycles-skipped` |
|---|---|---|---|---|
| a | 10.00 | 41.00 | 140,000,000 | 131,000,000 |
| (seven more) | | | | |
| b | 12.00 | 93.40 | 318,000,000 | 307,040,000 |

- ratio = (93.40 − 41.00) / (12.00 − 10.00) = 26.2, so the number is
  7,000,000 × 26.2 / 10^6 = 183.4 MHz, shown as "183 MHz", with the
  ratio "26 x real time".
- The skipped share is (307,040,000 − 131,000,000) / (318,000,000 −
  140,000,000) = 176,040,000 / 178,000,000 = 98.9%, so the caption
  reads "idle: cm2 skipped 99% of the cycles".
- Microcycles a second, live: 178,000,000 / 2 = 89 million, shown as
  "89 M microcycles/s"; at the machine's speed, 178,000,000 / 52.4 =
  3.4 million.

The user then starts a Paris program of single-precision floating-point
operations on WTL3132s. Over a later window the four sections' `flops`
grow by 164,000,000 in all, modeled time by 0.40 s and host time by
2.00 s:

- MFLOPS live = 164,000,000 / 2.00 / 10^6 = 82; at the machine's speed
  164,000,000 / 0.40 / 10^6 = 410; the machine card reads "82 MFLOPS ·
  410 at machine speed".
- The effective clock is 7,000,000 × 0.40 / 2.00 / 10^6 = 1.40 MHz,
  "0.20 x real time", the same ratio as between the two MFLOPS figures,
  as it must be.

Sequencer 0's feed held, newest first, items of a glimpse whose count
was 1,000. The next glimpse brings count 1,003 and eight entries: its
three newest go in front. The glimpse after it is dropped by the outbox.
The one after that brings count 1,500: 497 are new, so its eight
entries go in front, then the gap "489 macroinstructions not shown",
and the items beyond the 32nd are dropped.

## 7. Interfaces

### 7.1 What the page reads

The page reads `model.json` once and the event stream after it; both
are specified in `design-panel.md` (§§5.5, 7.6). It uses:

| Source | Fields | For |
|---|---|---|
| `model.json` `machine` | `title`, `processors`, `sequencers`, `memory_bits`, `clock_hz`, `paced`, `framebuffer`, `configuration_sha256`, `configuration` | the top bar, the Machine tab, the speed's caption, the framebuffer's card |
| `model.json` `machine.symbols` | `given`, `known`, `sha256` | the Machine and Microcode tabs |
| `model.json` `statistics` | every entry | placing and formatting values (section 5.2) |
| event `frame` | `seq`, `cycle`, `time_ns`, `held`, `running`, `dropped`, `duty` | the view, the lights' mean duty, the badge (its `running` and `cycle`, section 6.1), Diagnostics |
| event `stats` | `seq`, `host_ns`, `time_ns`, `cycle`, `dropped`, `values` | the window (sections 6.2, 6.3), the badge (section 6.1) |
| event `microcode` | every field, the feed's included | the cards and the Microcode tab (sections 6.4, 6.5) |
| event `tile` | as `design-panel.md` §6.10 | the framebuffer's card |
| event `state` | `state`, `reason` | the badge, the caption, closing the stream |

The page knows the CM-2 only through these. It names configuration
keys only where the top bar's identity line picks `processors`,
`sequencers`, `memory-bits` and `fpu`, and leaves out a key the
configuration lacks; it names catalogue entries only through the table
of section 7.2.

### 7.2 `stats.js`

`stats.js` is a module of pure functions on plain values; it imports
nothing and touches no DOM, so `test-stats.js` runs it under
JavaScriptCore as `test-orbit.js` runs `orbit.js`
(`design-panel.md` §11.5).

```js
// The catalogue entries the page names: the strip's cards, the speed's
// caption and the machine card's derived values. An entry missing from
// the catalogue leaves its line out; every other entry of a group the
// page shows is shown in its group's tab by its unit and kind alone.
export const NAMED = Object.freeze({
	runState: "run-state",
	inputLevel: "ififo-level",
	inputWords: "ififo-words",
	macroinstructions: "macroinstructions",
	flops: "flops",
	opNop: "op-nop",
	opPrefix: "op-",	// opcode rows: "op-" and the opcode's name
	skipped: "cycles-skipped",
});

// A stats event's values as BigInts, in catalogue order.
export function decodeStats(event) { /* -> statistics sample */ }

// The window: the statistics samples of the last WINDOW_NS of host time,
// newest last. A sample that goes back in cycle, modeled time or host
// time, or does not advance host time, empties the window before it
// enters.
export const WINDOW_NS = 2_000_000_000n;
export function admit(window, sample) { /* -> window */ }

// The effective clock over the window: { mhz, ratio }, ratio being
// modeled time over host time between its oldest and newest samples and
// mhz the configured clock times ratio; null with fewer than two.
export function speed(model, window) { /* -> object or null */ }

// The same figures from the first statistics sample the page saw to the
// final one, for a run that has ended.
export function average(model, first, final) { /* -> object or null */ }

// The caption under the number: the first line that applies of ended or
// stopped, stale (staleSeconds of 3 or more while running), no
// sequencer running, a skipped share of half or more, paced, and the
// ratio alone.
export function caption(model, window, state, staleSeconds) { /* -> string */ }

// One value of entry entryIndex over the window, for sequencer s when
// the entry is scoped per sequencer: a level's text and fraction of its
// full scale, a state's word, a total in cycles as its share of the
// window's cycles, another total as { live, machine } rates a second
// over host and modeled time, each null without the time it divides by.
export function render(model, window, entryIndex, s) { /* -> object */ }

// The machine card's derived values: microcycles a second and MFLOPS,
// each live and at the machine's speed, the array's busy share and each
// section's not-clocked share; a value whose rows the catalogue lacks
// is absent.
export function derived(model, window) { /* -> object */ }

// One sequencer's feed after a glimpse: the new { last, items }, items
// newest first, at most 32, each { name }, { code } or { gap }. A count
// below last clears the items; more new macroinstructions than the
// glimpse's entries leave a gap of the ones it did not bring.
export function mergeFeed(feed, glimpse) { /* -> object */ }

// Formats: megahertz to three or four significant figures, the ratio to
// two, counts with separators, rates, bytes in binary units, and
// modeled time as h:mm:ss.mmm.
export function formatMhz(mhz) { /* -> string */ }
export function formatRatio(ratio) { /* -> string */ }
export function formatCount(n) { /* -> string */ }
export function formatRate(perSecond) { /* -> string */ }
export function formatBytes(n) { /* -> string */ }
export function formatTime(timeNs) { /* -> "h:mm:ss.mmm" */ }

// The indices of the catalogue's entries of group, in catalogue order;
// none for a hidden group, of which evidence is the one (section 6.7).
// Like entryIndex() and derived(), it skips a hidden group's entries.
export function groupEntries(model, group) { /* -> [index] */ }

// The index of the entry named name outside a hidden group, or -1.
export function entryIndex(model, name) { /* -> index */ }

// The lights' mean duty of a frame of duties, 0 to 1.
export function meanDuty(duties) { /* -> number */ }
```

The page takes the viewer's `stats` and `microcode` events as they come:
the viewer has read them from cm2's own messages, and a wrong event
costs at most a wrong number on a page. A `microcode` event for a
sequencer the model lacks is not shown.

### 7.3 Functions of the array, SPRINT, the sequencer, the symbol reader and the asset table

The collection adds these functions; the inspection functions that use
them, and their contracts, are `design-panel.md` §7.2's. Their owners'
documents hold the rest of those subsystems' interfaces.

**The array** (`include/cm2/array.h`):

```c
/* The chips' opcodes, the values of their three OP pins [BETA p. 7]. */
#define CM2_ARRAY_OPCODES	8

/*
 * The name test programs spell opcode op with: "nop", "loada", "loadb",
 * "store", "read", "loadi", "route" or "rug". An op of CM2_ARRAY_OPCODES
 * or more is a bug in the caller and stops the process.
 */
const char	*cm2_array_opcode_name(uint32_t op);

/* One section's activity, summed into the catalogue's rows. */
typedef struct cm2_array_activity {
	uint64_t	op[CM2_ARRAY_OPCODES];		/* by opcode number */
	uint64_t	part[CM2_ARRAY_PART_COUNT];	/* by part */
	uint64_t	strobes;
} cm2_array_activity_t;

/*
 * Section's activity at the view's cycle: each bundle the section has
 * clocked since the machine was built, a snapshot's restore building a
 * new machine, counted once in op[] by its opcode, once in part[p] for
 * each part p the section uses in it but for a part whose slot only
 * settles, and once in strobes when it latches the lights. Counted by
 * cm2, not machine state. CM2_ERR_INVALID for a stale view or a section
 * the array lacks. Records nothing.
 */
cm2_status_t	cm2_array_read_activity(const cm2_array_view_t *view,
		    uint32_t section, cm2_array_activity_t *activity,
		    cm2_error_t *error);
```

`cm2_array_counter_t` gains `CM2_ARRAY_COUNTER_SKIPPED_CYCLES`, named
"skipped-cycles" among the path counters. `src/array/array_types.h`
asserts `CM2_ARRAY_OPCODES == ARRAY_OP_COUNT`, so the public count and
the decoder's enumeration cannot drift apart, and the names come from
the table the test-program syntax already spells
(`src/array/program_syntax.c`).

**SPRINT and the FPU models** (`src/sprint/sprint.h`, `src/fpu/fpu.h`):

```c
/*
 * The floating-point operations section's FPUs have executed, counted
 * by cm2 (not machine state): the sum of the section's slots at the
 * view's cycle, 0 on a machine without FPUs. CM2_ERR_INVALID for a
 * stale view or a section the machine lacks. Records nothing.
 */
cm2_status_t	sprint_read_fpu_operations(const cm2_array_view_t *view,
		    uint32_t section, uint64_t *operations,
		    cm2_error_t *error);

/*
 * The receive of a word with FPU fields. Returns the floating-point
 * operations each FPU of the range performs in the instruction this
 * word executes, 0, 1 or 2: an add, subtract, multiply, divide or
 * square root counts one, a multiply-add two; 0 in a word that executes
 * none, or whose instruction the model does not execute.
 */
uint32_t	fpu_word(fpu_range_t *range, const fpu_fields_t *fp,
		    uint64_t c, const uint32_t *bus, fpu_bus_t source);
```

**The sequencer** (`include/cm2/machine.h`; `src/seq/seq.h`):

```c
/* The newest macroinstructions a core keeps. */
#define CM2_SEQ_MACROS_RECENT	8

/*
 * Core's macroinstructions, counted by cm2 (not machine state): *count
 * the macroinstructions it has started since the machine was built or
 * restored, and codes[0] to codes[*kept - 1] the codes of the newest,
 * newest first: at most CM2_SEQ_MACROS_RECENT, all started since the
 * core's store was last identified. A core the machine lacks has a
 * count of 0 and keeps none. Records nothing.
 */
void		cm2_machine_seq_macros(const cm2_machine_t *m, uint32_t core,
		    uint64_t *count, uint16_t codes[CM2_SEQ_MACROS_RECENT],
		    uint32_t *kept);

/*
 * The identity core's store had at its last identification, without
 * hashing: true, with *identity and *other_layout (a known image whose
 * layout the configured FPUs contradict), when the store is identified
 * and unwritten since; false, with both zeroed, otherwise, a core the
 * machine lacks included. Records nothing.
 */
bool		cm2_machine_store_identified(const cm2_machine_t *m,
		    uint32_t core, cm2_seq_identity_t *identity,
		    bool *other_layout);

/*
 * The raw microword at address of core's control store, and true; false,
 * with *word zeroed, for a core the machine lacks. Every address names a
 * word: the store holds CM2_CONTROL_STORE_WORDS, 65,536, of them.
 * Records nothing.
 */
bool		cm2_machine_store_word(const cm2_machine_t *m, uint32_t core,
		    uint16_t address, cm2_microword_t *word);

/*
 * Mark core's store identified, as found: its digest, the identity and
 * verdict seq_known_identify() gave. Keeps the result for
 * cm2_machine_store_identified(), empties the core's ring of newest
 * macroinstructions, keeping their count, and clears the store's dirty
 * flag.
 */
void		seq_core_store_identified(seq_t *seq, uint32_t core,
		    const seq_identified_t *found);
```

`cm2_machine_seq_read()` gains the pseudo-registers "ififo-words" and
"ofifo-words", the counts of section 5.5, documented beside
"ififo-count" as counted by cm2 and not machine state.

`cm2_machine_seq_macros()`, `cm2_machine_store_identified()` and
`cm2_machine_store_word()` are total. `cm2_machine_store_word()` takes a
16-bit address, so its type makes an address past the store
unrepresentable (`CM2_CONTROL_STORE_WORDS` is 2^16, which
`src/seq/seq_store.c` asserts); `cm2_inspect_microcode()` passes bits
15:0 of the micro-address, the bank bits left out (section 6.4). A core
the machine lacks gives a zero answer from each, never a stop, though
the inspection layer checks the sequencer before it calls them.

**The symbol reader** (`include/cm2/microcode.h`). The two lookups that
`src/core/inspect.c` and `src/panel/` use return a name and nothing
else, so no code, address or range of a routine reaches them:

```c
/*
 * The name of the routine whose range in layout holds address, or
 * NULL; valid while symbols is.
 */
const char	*cm2_symbols_name_containing(const cm2_symbols_t *symbols,
		    cm2_layout_t layout, uint32_t address);

/*
 * The name of the routine whose dispatch code is code, or NULL when no
 * routine has it, code being 0 or at least 4,096 included; valid while
 * symbols is. One look in the index by code that the parse builds.
 */
const char	*cm2_symbols_name_of_code(const cm2_symbols_t *symbols,
		    uint32_t code);
```

The parse's indexing step builds the index by code beside the index by
name: 4,096 entries of a routine's index or none, 16 KiB, which the
parse's existing refusal of a repeated code keeps unambiguous.

**The asset table** (`include/cm2/assets.h`):

```c
/*
 * The known-file table's entry whose SHA-256 is hex, 64 lowercase
 * hexadecimal digits, or NULL.
 */
const cm2_known_file_t	*cm2_known_file_by_hex(const char *hex);
```

The glimpse uses it to reach the known image's version, model and
release from the identity's `image`, which the known-contents table
gives as hexadecimal.

### 7.4 Other subsystems

| Subsystem | What changes |
|---|---|
| array (`design-array.md`) | the activity cell at decode; `section_clocked()`, the one advance of a section's clock count; the idle repeat's and the quiet repeat's cells; `array_skip_cycles()` and the skipped cycles; `cm2_array_read_activity()`, `cm2_array_opcode_name()`; the engine, shard, fusion and drain pairs compare the activity (sections 5.3, 7.3, 11.4) |
| SPRINT and the FPU models (`design-sprint-fpu.md`, `design-fpu.md`) | `fpu_word()`'s returned weight; the weight in the range's pending effects; the slots at commit; `sprint_read_fpu_operations()`; the differential suite compares the operations (sections 5.4, 7.3, 11.4) |
| sequencer (`design-sequencer.md`) | `SEQ_FX_MACRO` and its code, set where the slot takes its next address; the observed counts, the ring and the identification cache at the slot commit and at identification, which also empties the ring; `cm2_machine_seq_macros()`, `cm2_machine_store_identified()`, `cm2_machine_store_word()` and the two pseudo-registers; the skipping pairs compare the counted statistics and the feeds (sections 5.5, 6.5, 7.3, 11.4) |
| load and assets | the two name-only lookups and the index by code; `cm2_known_file_by_hex()` |
| core | the catalogue, `cm2_inspect_stats()` and `cm2_inspect_microcode()` in `src/core/inspect.c` (`design-panel.md` §7.2); decision D37 in `design.md` |
| panel (`design-panel.md`) | channel version 2: HELLO's title, symbol-file hash and configuration text, CATALOGUE, STATS and MICROCODE with its feed; the statistics sample after a frame due; the final STATS among the messages that must arrive; the viewer's latest statistics sample and glimpses and their events; `model.json` format 5 with `title`, `configuration`, `symbols` and `statistics`; `-y` (§§5.4, 5.5, 6.3, 6.4, 6.8, 7.2-7.7, 8) |
| front end (`design-frontend.md`) | `-y` on `cm2-launcher run`, `cm2-launcher restore` and `cm2-launcher replay`, passed to `cm2-emu`; `cm2-mkimage` copies the CM-2 runtime's symbol file, taken from the archive whose SHA-256 it checks, into the image directory (§§5.4, 6.9, 7.1) |
| microword | nothing: `cm2_microword_describe()` serves as it is |
| framebuffer (`design-framebuffer.md`) | its picture shows in the page's card; its tiles extend channel version 2 as version 3 (section 6.8; its §7.5) |
| FEBI, timing, router | nothing |

## 8. Compatibility and migration

- **The channel and `model.json`.** The messages and fields of this
  design are channel version 2 and `model.json` format 5. The
  framebuffer's tiles extend them: version 3 is version 2 with HELLO's
  `flags` bit 1 and RGB-TILE, and format 6 is format 5 with
  `machine.framebuffer` (`design-panel.md` §8). `cm2-emu` and the
  viewer ship together and promise only that matching versions work, so
  a version names the whole set of messages a matching pair speaks, and
  two different versions refuse each other at HELLO. A statistic
  added to or removed from the catalogue changes no version, since the
  catalogue describes itself; a change of a message's layout, such as
  the feed's, does.
- **Results, recordings and snapshots.** Nothing changes: the counters
  are not state, so no snapshot, recording, trace or digest gains a
  field, and no expectation of a result changes (invariant S1). No
  inference is registered: the feed's rule is an interpretation for the
  page, not a behavior of the machine, and it is labelled where it is
  stated (section 6.5).
- **Commands.** `-y` is an addition to `cm2-emu serve`, `cm2-emu
  replay`, `cm2-launcher run`, `cm2-launcher restore` and `cm2-launcher
  replay`; a command line without it means what it meant. The launcher's
  default for `-y` applies only with `-P` and an image directory that
  holds the symbol file (`design-panel.md` §7.4), so an image directory
  without the file gives the page no names, and building the image again with
  `cm2-mkimage` adds it.
- **The symbol reader.** The index by code is built from what the parse
  already reads; a file the reader accepted before it accepts still.
- **The page.** The page and the viewer ship together; a browser tab of
  an older page is closed at its run's end (`design-panel.md` §6.10) and
  never talks to a later viewer.
- **The policy.** Unchanged: the page adds a module of its own origin and
  no inline script or style (section 6.9).

## 9. Failure handling, diagnostics and debuggability

| Failure | Detected by | State left | Cleanup | What the user sees |
|---|---|---|---|---|
| `-y` without `-P` | `cm2-emu`'s option check, the launcher's | nothing started | none | the usage line; result `launch-failed` for a launcher run |
| the symbol file cannot be read, is too large or does not parse | `cm2_input_load()`, `cm2_symbols_parse()` in `cm2-emu` | `cm2-emu` refuses to start, before `ready` or the first record | the input freed | the loader's or parser's diagnostic, without the path, on `cm2-emu`'s standard error; result `launch-failed` |
| the symbol file is unknown, or built for another model | `cm2_input_unknown_warning()`, `cm2_input_check_config()` | the run goes on; under `serve -I` it does not start | none | a warning naming the file's SHA-256, or the same text as a refusal |
| the store and the symbol file are of different builds | `cm2_inspect_microcode()` at a glimpse | the glimpse's other-build flag set | none | the names with "names may not match: the symbol file is of another build" |
| no store identified yet, or a store changed since | the identification cache and the store's dirty flag | glimpses without identity; the feed keeps the entries from before the change until the store's next identification empties it | none | "control store not identified", and beside any names "names may not match: the store is not identified" |
| microcode that marks no dispatch call with WCS-SP-4 | nothing at run time: the feed stays empty | no macroinstructions counted | none | "no macroinstruction yet", and, for a store that is not a known image, the Microcode tab's sentence on it (section 6.5) |
| a CATALOGUE, STATS or MICROCODE breaks a rule of its table (a `cm2-emu` bug) | the viewer's checks (`design-panel.md` §5.4) | the message ignored; the viewer goes on | none | one line in `panel.log`; the page lacks that sample or glimpse |
| a statistics read fails (a drain that fails) | `cm2_inspect_stats()`'s status | the array failed; no STATS this time | none | nothing of the panel's own: the run's next step reports the failure (`design-panel.md` §7.2) |
| a STATS or a MICROCODE finds the outbox busy | the panel's offer | dropped, counted in the next STATS's `dropped` | none | Diagnostics' count of statistics samples and glimpses dropped; the speed's window has a gap, which the formula ignores; the feed's next glimpse shows a gap (section 6.5) |
| statistics samples stop while the run runs (a long advance, a silent front end) | the page's staleness test | the last numbers kept | none | "no news from cm2 for N s", the number dimmed |
| a statistics sample goes back in cycle, modeled time or host time | `admit()` | the window emptied | none | "-" until two statistics samples arrive |
| a count falls between two samples of the window (a restore changed it) | `stats.js`'s growth of a value | the window kept | none | "-" for that value, and the derived values that use it left out, until the sample before the fall leaves the window (section 6.3) |
| a glimpse's macroinstruction count falls below the feed's last | `mergeFeed()` | the feed's items replaced by the glimpse's | none | the feed starts again from the glimpse's entries (section 6.5) |
| the activity histogram costs more than the owner's bound | `cm2-bench`, before the change lands (section 12.3) | nothing at run time | the histogram, its cells and its 15 rows are left out of the change; nothing else depends on them | the Activity tab without opcode and part shares, and the machine card without the busy share, since their entries are missing (section 7.2) |

**Diagnostics for a maintainer.** The Diagnostics tab shows the raw
numbers a comparison of two runs needs. The channel decoder of
`test-panel.rb` (`design-panel.md` §9.2) prints CATALOGUE, STATS and
MICROCODE messages field by field. A maintainer who doubts a counted
statistic replays the recording with `-F`, every fast path off, and
compares the page's counts at the same modeled time; by invariant S2
they agree. A maintainer who doubts the feed runs `cm2-dis` on the image
the guest loaded and finds the words with WCS-SP-4 by their fields.

## 10. Security

The trust boundaries this design touches are `design-panel.md` §10.1's
rows for the channel, the glimpse and the symbol file; that section is
their normative statement. This section gives the reasoning behind
them and the risks accepted, in proportion to a local tool
(`design-panel.md` §10).

- **The user's symbol file** is the one input this design adds from
  outside cm2. It is read by the existing bounded reader and parser: a
  regular file of at most `CM2_SYMBOLS_MAX_BYTES`, every parse
  bounds-checked, every allocation bounded by the line count before any
  is made, names of 1 to 128 printable bytes other than space and the
  two parentheses (`src/load/symbols.c`). Its path reaches no message;
  only its SHA-256 does. The index by code is indexed only by a code
  below 4,096, which the parse checks before it stores one.
- **The guest's numbers.** A glimpse carries the guest's micro-address,
  the guest's word as cm2 describes it from its own field and mnemonic
  tables, and the feed's codes, which the guest's microcode loads into
  the dispatch register: numbers, and text cm2 composes. No guest string
  reaches the viewer or the page, as `design-panel.md` §5.4 states.
- **No guest address reaches past the store.** The glimpse reads the
  store word at bits 15:0 of the guest's micro-address through
  `cm2_machine_store_word()`, whose 16-bit address parameter names a
  word for every value (section 7.3), so neither a trap's bank bits nor
  a literal's reach an index past the store's 65,536 words.
- **No guest value indexes a counter unchecked.** The activity cell is
  computed from decoded fields whose widths bound it: an opcode below
  `ARRAY_OP_COUNT`, a part mask below 2^`CM2_ARRAY_PART_COUNT` and one
  strobe bit, so every cell lies below `ARRAY_ACTIVITY_CELLS`, which a
  static assertion keeps within `uint16_t`. The ring's index is the
  count modulo `CM2_SEQ_MACROS_RECENT`. An FPU slot's index is a range's
  first block, below the part's block count. Every count is 64 bits and
  grows by at most a bundle's or a slot's work; at the machine's speed
  none can wrap within a run.
- **The host clock.** `host_ns` counts from `panel_open()`, so a
  statistics sample tells the page how long the run has been watched,
  not how long the host has been up (`design-panel.md` §5.4).
- **Names on the page** go through `textContent` only, so no name is
  read as markup.
- **Nothing else.** The design adds no path, shell, subprocess,
  listening socket or secret; the launcher passes `-y`'s path to
  `cm2-emu` as one element of the argument vector of its one spawn
  function (`design-frontend.md` §10.5).

**Residual risks accepted.** A user who gives a symbol file of their own
making sees its names, true or not, as the page's routines and
macroinstructions: the warning for an unknown file says so, and the
strict switch of `serve` refuses such a file. A guest that loads its own
microcode can make the feed show any code, or any name of the user's
file, and can leave it empty. A guest that rewrites its store makes
every glimpse "not identified" until its next start, which shows what
the store holds; until then the feed may still show up to eight calls
the old contents made, under the same caveat, and the start empties it.

## 11. Verification and testing

The tests guard what the machine relies on: counts that no fast path
changes, the glimpse's reads of guest values, and the rule that keeps
dispatch codes and names apart. The page's own tests stay few.

### 11.1 Map of requirements and invariants

| Requirement or invariant | Test |
|---|---|
| R1, R9-R11, R13, NF3 | the manual checks (11.6) |
| R8, S7 | `groupEntries()`, `entryIndex()` and `derived()` under JavaScriptCore (11.2) |
| R2, R6, S4, S5 | the glimpse's tests and the source check (11.3, 11.5) |
| R3, S6 | `speed()` and `caption()` under JavaScriptCore (11.2) |
| R4, R5, R12, R14 | `render()` and `derived()` under JavaScriptCore (11.2); the C tests of the counters (11.3) |
| R7 | the feed's C tests and its replay check (11.3); `mergeFeed()` under JavaScriptCore (11.2) |
| NF1, S1 | the observer pair with statistics and glimpses at every frame due (11.4) |
| S2 | the engine, shard, fusion, drain, SPRINT and skipping pairs (11.4); the decode test of `field_parts` across fast-path sets (`design-array.md` §11.2) |
| S3 | the activity property test (11.4); the source check of the clock count's writers (11.5) |
| NF2 | the `cm2-bench` runs before and after (12.3) |
| NF4 | the readability review of `style.md` in the code review of each change |
| NF5 | `test-stats.js` in `make check` |
| NF6 | the symbol file's startup tests (11.3) |

### 11.2 `stats.js` under JavaScriptCore

`tools/panel/test-stats.js` imports `web/stats.js` and runs where `jsc`
exists, from `test-panel.rb`, as `test-orbit.js` does; it prints one
line per failure and `ok N`, and the Ruby test passes on exactly the
expected count. Elsewhere it is skipped with a message.

- **The speed.** Nine statistics samples 250 ms apart in host time
  whose modeled time advances 247 ms each give 6.92 MHz on a 7 MHz
  clock and "0.99 x real time", whatever their arrival times (S6); one
  sample gives null; one whose cycle, modeled time or host time goes
  back empties the window first. A first sample at host 0, modeled 0
  and a final one at host 100 s, modeled 50 s give an average of
  3.50 MHz.
- **The caption.** Each row of section 6.2's table is reached, and an
  ended state wins over staleness.
- **Rates and shares.** For a catalogue with every unit and kind: a
  level, a state's word, a total's live and machine rates, and a total
  in cycles as a share, a section's opcode shares with "not clocked"
  summing to 1; a count above 2^53 subtracts exactly through `BigInt`;
  a count that went back is "-" and leaves the busy share out, and so
  is one that fell between two samples though the window's ends grew
  (100, 20, 140).
- **Derived values.** The worked example's later window (section 6.10)
  gives 82 MFLOPS live and 410 at the machine's speed. A catalogue
  without the activity rows gives no busy share and no opcode or part
  shares, and one without `flops` no MFLOPS: each line is left out, not
  shown as 0, and `render()` still renders every other entry.
- **The groups.** `groupEntries()` gives a shown group's entries in
  catalogue order and none of group *evidence*; an entry of that group
  under another entry's name is skipped, and an entry named `inferences`
  in a shown group is not. Entries of group *evidence* named `flops` and
  `op-route` are not found by `entryIndex()` and add neither MFLOPS nor
  busy cycles to `derived()` (S7).
- **The feed.** `mergeFeed()` on the worked example's glimpses gives
  three items in front, then eight and a gap of 489; a glimpse that
  brings fewer entries than its new macroinstructions leaves a gap of
  the rest; a count below the last clears the items.
- **Formats.** `formatMhz()` in each of its five ranges.

### 11.3 C tests of collection

In `tests/test_panel.c`, `tests/test_machine.c`, `tests/test_symbols.c`
and the array's, SPRINT's, the FPU models' and the sequencer's own
suites:

- **The catalogue.** Whatever rows the build has: names distinct and of
  the form `[a-z0-9-]{1,23}`, titles printable and at most 31 bytes,
  every field in its range, a full scale only on a level; where the
  histogram is built, one `op-` row per opcode and one `part-` row per
  part, in their numbering. No test names the number of rows, so a step
  that adds rows, or leaves the histogram's out, changes no test.
- **FIFO words.** A test program that writes N words to sequencer 0's
  input FIFO and runs microcode that pops and pushes them:
  "ififo-words" and "ofifo-words" grow by the words popped and pushed,
  and not by the host's writes.
- **Macroinstructions, the mechanism.** A store the test builds, with
  no historical input: a wait loop whose word loads the dispatch
  register from IFIFO-UPPER, a call through the register that carries
  WCS-SP-4 and pops the input FIFO, and routines that return. Writing N
  first words with codes c1 to cN gives a count of N and the codes
  newest first, through `cm2_machine_seq_macros()`. The same call
  without WCS-SP-4, a word with WCS-SP-4 whose branch-address bus takes
  the literal, one whose slot traps, one whose 2910 instruction
  continues instead of taking the bus, and a slot that stops: each
  counts nothing. The ring keeps the eight newest across a count of
  20. An identification keeps the count and empties the ring: after a
  store of other microcode has run marked calls and the store is
  written again with the microcode the symbol file names, a glimpse
  after the next slot names only the calls made since.
- **Macroinstructions, the inference.** The cold-boot replay of
  `tests/test_coldboot_replay.c`, which issues cold boot's
  macroinstructions one at a time through `cm2_machine_issue()` from the
  user's copies of the 6.1.04 image, its symbol file and the cold-boot
  table (skipped with a message without them), checks after each
  issued macroinstruction and its run that the core's count has grown by
  exactly one and that its newest code is the dispatch code the symbol
  file gives the routine issued, and after each host action that the
  count has not grown. This tests, on a run, the one-to-one relation
  research survey §71 finding 5 establishes for the words.
- **Activity.** Hand-built bundles of each opcode, each part set and a
  strobe, stepped one by one: each counts its cell once per clocked
  section and nothing else; a SPRINT slot that only settles, with
  `sprint-lazy` off, adds nothing to `part-sprint`. An idle repeat of a
  period of three bundles over 1,000 copies, and a quiet repeat of a
  window over 1,000 copies, give the histogram that stepping every copy
  gives, and leave each pipeline as stepping does, which pins the order
  of section 5.3's quiet repeat; `skipped-cycles` counts the cycles
  they skip.
- **FPU operations.** Each of the WTL3132's eight function codes and
  each WTL3164 row kind and operation gives the weight of section 5.4's
  table; an `fadd` whose ABin is the reserved code 5 weighs 0; a
  WTL3132 instruction cancelled by a static word, and a step that stops
  after the deciding word, count nothing; one add at 8,192 processors,
  one section, adds 256, one per node.
- **The glimpse.** With synthetic stores and a synthetic symbol file
  built by the test: the routine and the description of the word at
  the micro-address register, read through `cm2_machine_store_word()`;
  feed entries named and unnamed; without a symbol file, codes; with an
  unknown store, the configured layout. Three cases pin the address: a
  core whose last slot took a trap glimpses 0xFFF0 plus the vector; one
  after a literal transfer whose LIT<17:16> is 2 glimpses LIT<15:0>;
  and one after a reset, before its first slot, glimpses its register's
  address and the stored word there. The identification cache reads
  "not identified" on a fresh machine and after a store write until the
  next slot. With the user's copies of CMOST 6.1.1's CM-2 image and its
  symbol file, the glimpse is of a known image and names the routine
  the core waits in; with the file's table entry taken as that of the
  build "CMSS 6.1, Paris 6.1 final", also microcode 6104, it still names
  the routine and sets its other-build flag (S5), the flag depending on
  the two entries alone; without the copies the case is skipped with a
  message.
- **The symbol reader.** `cm2_symbols_name_of_code()` at 0, at 4,095 and
  at 4,096.
- **Startup.** `cm2-emu serve -P 5 -y FILE` with a missing file and with
  one that does not parse: each refused before `ready`, the message
  naming no path; `-y` without `-P`: the usage line.

The encoding and the offers of the three messages, and the viewer's
handling of them, are tested in `design-panel.md` §§11.2 and 11.5.

### 11.4 Differential and property tests

- **Counted statistics are the same with every fast path (S2).** The
  array's engine, shard, fusion and drain pairs (`design-array.md`
  §11.4) compare every section's activity after each run, and the
  random bundle streams of the generator, whose legal streams draw
  SPRINT words, compare it between the reference and the packed engine.
  SPRINT's differential suite (`design-sprint-fpu.md` §11.4) compares
  each section's FPU operations across `sprint-lazy`,
  `sprint-narrow-marks`, the transfer fast paths, `fpu-host` and shard
  counts. The sequencer's idle- and active-skipping pairs
  (`design-sequencer.md` §11.4) read `cm2_inspect_stats()` and each
  core's macroinstructions at every FEBI access and compare every value
  of origin *counted by cm2* and every feed. The suite runs them with
  fast paths toggled, as every pair runs.
- **Activity accounts for every clocked cycle (S3).** Random bundle
  streams from the generator, with idle periods and quiet loops mixed
  in, on machines of one, two and four sections: at each of 1,000
  reads, the growth of each section's histogram equals the growth of
  its count of clocked bundles.
- **Observation changes nothing (S1).** The observer pair of
  `design-panel.md` §11.4 takes its statistics sample and its glimpses
  at every frame due instead of every 250 ms, and its replies, END,
  final state and inference-record digests still match the run without
  the panel.

The C tests run under `make check-asan` and `make check-ubsan`, which
the symbol reader's index, the counters' arithmetic and the decoder's
cell require (`CLAUDE.md`), and the SPRINT pairs with shards under
`make check-tsan`, since the shards write the FPU slots of their own
ranges.

### 11.5 Static checks

In the C suite's source checks, which read the tree as text:

- `src/core/inspect.c` and the files of `src/panel/` name neither
  `cm2_routine_t` nor any function that `include/cm2/microcode.h`
  declares returning it; the check reads that list from the header's
  prototypes, so a lookup added to the reader joins it (S4).
- A section's count of clocked bundles is assigned, added to or
  incremented only in `section_clocked()` and `cm2_array_restore()`
  (S3).

`test-stats.js` runs `stats.js` under JavaScriptCore, where no DOM
exists, which keeps it a module of pure functions.

### 11.6 Manual checks

On the primary host, in current Safari, Chrome and Firefox, with a
65,536-processor machine on the blinking display and with a Paris
program, and once with the framebuffer:

- **The layout** at window widths of 1,440, 1,100, 900, 700 and 600 CSS
  pixels: the rows of section 6.9 hold; at 1,280 × 800 the cabinet at
  the start view lies clear of the bars.
- **The speed**: unpaced on the idle display, the caption reports the
  skipped share; with `-R` it reads about "1.0 x real time, paced"; at
  the end the average and the reason.
- **The glimpse and the feed**: with the image directory's symbol file,
  the cards' macroinstructions change while a Paris program runs, and
  the Microcode tab's routine names follow; without it, codes and the
  hint about `-y`.
- **MFLOPS**: a Paris program of floating-point operations shows both
  figures, in the ratio the speed's caption gives.
- **Performance**: the frame-rate check of `design-panel.md` §11.7 with
  the drawer open on the Activity tab.

## 12. Performance

### 12.1 Cost model

| Work | Where | Cost per event | Events |
|---|---|---|---|
| the activity cell | `section_parts()`, at issue, beside the section's part masks | one shift and two ORs | one per section-cycle issued |
| the activity count | the step driver's thread, in `commit_step()`'s loop over clocked sections | one indexed increment beside the clock count's | one per section-cycle stepped |
| a repeat's activity and skipped cycles | the step driver's thread, at an idle or a quiet repeat | at most 128 calls of `section_clocked()` and one addition | one per repeat applied |
| the FPU weight | the part's receive, per range | a table entry or a switch, and one store into the pending effects | one per word with FPU fields, per range |
| the FPU count | the part's commit, per range, on the thread that commits the range | one test, and a multiply-add and a store where the weight is not 0 | one per committed word, per range |
| the macroinstruction test | the slot computation | one test of WCS-SP-4, the rest only when it is set | one per slot |
| FIFO words and macroinstructions | the emulation thread, at the slot commit | two tests of effect bits; an increment per word; a store and an increment per macroinstruction | one per slot |
| the identification cache | the emulation thread, at an identification | a copy of about 80 bytes | one per start of a store written since |
| a statistics sample | the emulation thread, after a frame due | an observe that finds the queue empty, about 100 reads, the cells of each section summed, one encoding and one `send()` | at most 4 a second |
| a glimpse | the emulation thread, after the statistics sample | a pseudo-register read, a word's description, a binary search of the routines, up to eight looks in the index by code, an encoding and one `send()` | 4 a second per sequencer |
| the viewer | its own process | one validation and one JSON encoding per message, one write per stream | 4 × (1 + sequencers) messages a second besides frames and tiles |
| the page | the browser's main thread | `stats.js` over at most nine statistics samples, the feed's merge, text updates of the shown layers | at most 4 a second per event kind |

### 12.2 Numbers

All are estimates, not measurements; the runs of section 12.3 settle
them.

- **The activity count.** One increment of an entry of an 8 KiB table
  that stays in the first-level cache, beside the clock count's own
  update: about 1 to 2 ns per section-cycle (estimate: a load, an add
  and a store on a line the loop keeps hot). The committed binary of
  host measurements §24 takes 162.6 to 164.4 ns an `array-nop` bundle
  and 261.6 to 264.0 ns an `array-context` one at 8,192 processors, one
  section, and 391.4 to 394.5 ns and 1,287.9 to 1,330.2 ns at 65,536
  processors, four sections (measured there: Apple M4 Max, Apple clang
  21.0.0, `-std=c17 -O2 -g`, default fast paths, one thread); `array-lls`
  took 262.5 to 269.2 ns at 8,192 in the same section's medians. So the
  count costs about 0.6 to 1.2% of `array-nop` and 0.4 to 0.8% of
  `array-lls` and `array-context` at 8,192 processors, and 1.0 to 2.0%
  of `array-nop` and 0.3 to 0.6% of `array-context` at 65,536. These
  lie inside the owner's 2%, `array-nop` at 65,536 at its edge; a bundle
  made cheaper raises the shares.
- **The FPU count.** A single-precision Paris add at 8,192 processors
  moves through 96 to 192 words with 32 FPU instructions
  (`design-sprint-fpu.md` §12.1, estimated there): 96 to 192 tests at
  about 0.3 ns and 32 multiply-adds and stores at 1 to 2 ns, 60 to
  125 ns, against the part's estimated 28 to 38 µs for the operation:
  about 0.2 to 0.45% (estimate).
- **The sequencer's counts and the test.** About 0.5 to 1 ns a slot for
  a test in the slot computation and two at the commit (estimate),
  against 0.73 µs a stepped slot on one sequencer of 8,192 processors
  and 2.33 µs on a gang of four (measured, host measurements §18:
  `cm2-emu replay` of the cold-boot recordings, the window of SunOS's
  halt with idle skipping on, on the primary host at one-minute load
  averages of 200 to 300, Apple LLVM 21.0.0, `-O2 -g`): about 0.14% at
  most.
- **A statistics sample.** About 100 reads through inspection at 10 to
  20 ns each (the cost of a checked accessor, `design-panel.md` §12.2);
  1,024 cells a section summed into its 15 rows, at most 4,608 additions
  a section, since each cell adds to its opcode's row, to one row per
  part of its mask (3,072 in all) and, with its strobe bit, to
  `strobes`; and the encoding and `send()`: 8 to 16 µs at four
  sequencers, 35 to 65 µs a second.
- **A glimpse.** `cm2_microword_describe()` formats a few dozen fields
  into at most 2,048 bytes, estimated at 2 to 10 µs; the routine's
  lookup is a binary search over at most one range per routine, 5,751
  in the 6.1.04 image's file (research survey §71, finding 14), about
  13 comparisons, under 1 µs; eight looks in the index by code, under
  0.1 µs; the encoding and `send()`, 2 to 5 µs. At four sequencers, four
  times a second: 80 to 260 µs a second. With the statistics samples,
  115 to 325 µs a second, 0.01 to 0.03% of a core.
- **The channel.** `design-panel.md` §12.2 gives the byte rates of the
  statistics samples and the glimpses beside the lights'.
- **The page.** Text updates of a few dozen nodes and one feed four
  times a second, and one small canvas; the WebGL canvas is redrawn only
  when a frame changes it, as before, so N8's budget is unaffected
  (estimate).

### 12.3 Measurement

One run of `cm2-bench` before the change and one after, on the primary
host, on the main workloads: `array-nop`, `array-lls` and
`array-context` at 8,192 and 65,536 processors, `sprint-fpu-add`,
`seq-slot`, and `fe-idle-blink`, whose runs with the front panel take
the statistics samples and glimpses as a run does
(`design-panel.md` §12.4). The numbers go into `host-measurements.md`
with host, compiler, flags and workload.

The one budget is the project owner's, for the activity histogram,
whose cost they accepted at 1 to 2%. If the array workloads show it
costing more than 2%, the histogram, its cells,
`cm2_array_read_activity()` and its 15 rows are left out; nothing else
depends on them, and the page leaves out what used them (section 9).
The page keeps `design-panel.md` N8 with the drawer open, which the
manual check of section 11.6 confirms.

## 13. Portability

Nothing platform-specific is added. The counters are plain C; the
panel's clock for `host_ns` is the existing `cm2_host_monotonic_ns()`
of `src/platform/` (`design-panel.md` §13). The page uses `BigInt`,
canvas 2D, `<meter>`, CSS media queries and `aria-*` attributes, which
current Safari, Chrome and Firefox support (recalled, not checked); the
manual checks of section 11.6 run in all three.

## 14. Dependencies

No dependency is added. The page uses no library but three.js; the
sparkline is drawn on a 2D canvas and the meters are `<meter>`
elements, where a charting library would add a vendored file larger
than the page for one small drawing.

## 15. Alternatives considered

### 15.1 Keep the side panel, restyled

A narrower aside with cards instead of lists. It keeps the view smaller
by a fixed share of the window and keeps the reading order of a
debugging tool, which is what the project owner asked to leave; it lost
to layers over the view.

### 15.2 A dashboard of charts beside the view

A grid of time charts around a smaller view. It shows more history but
makes the picture one tile among many, against "I like this
visualization"; the drawer holds the detail instead, and 60 s of the
speed is the one history on the surface.

### 15.3 A fixed STATS layout instead of a catalogue

Each statistic a field of STATS, the viewer and the page naming each.
Every statistic added or removed would change the encoder, the
validator, the event, the page and their tests, four places that must
agree, and a statistic left out for its cost would leave a field
behind. The catalogue costs one message once, 2,040 bytes with its
header at 28 rows, and makes those changes one row of one table.

### 15.4 Statistics inside FRAME

FRAME goes 60 times a second and sets the channel's largest message;
statistics need four a second. Putting them in FRAME would multiply
their cost by fifteen and grow the largest message.

### 15.5 The speed from arrival times

A speed that divides modeled time by the arrival times of frames
carries the jitter of the socket, the viewer's loop, the event stream
and the browser's event loop, and a frame dropped and a stream that
coalesces both shift it. The panel's own clock at the statistics sample
has none of that, for 8 bytes a statistics sample.

### 15.6 Another big number

- *Microcycles a second.* It varies with the microcycle's length, 4 to
  14 ticks (`design-timing.md`), so it is not comparable with the
  machine's rated clock, and it reads zero while every core halts
  though modeled time passes. It is on the machine card.
- *Stepped cycles only.* A rate that leaves out what idle skipping skips
  would understate what the guest sees: the skipped cycles are modeled
  time that passed. The caption reports the skipped share instead.

### 15.7 The Paris instruction stream as FIFO words

The words the front end writes to the input FIFO could be sent, as
numbers. Which words start a request and which are operands is decided
only by the microcode, so the page would show a mix it could not tell
apart; and a Paris call maps to none, one or several macroinstructions
(section 6.5), so even the requests are not Paris calls. The feed
records what the microcode decides, one entry per dispatch.

### 15.8 A feed of every transfer through the dispatch register

Recording every slot whose next address comes from the dispatch
register needs no spare bit. Besides the macroinstructions it records
the IMP executor's calls, every IMP step's closing jump, and the jump
tables, jumps and calls through addresses held in registers: 2,265
words in the image's primary layout transfer through the register, six
of them the dispatch calls (research survey §71, findings 2 and 5).
During an IMP it would show each step.
Telling them apart would need a list of addresses or routines, which
is the table cm2's tree must not hold. The WCS-SP-4 test needs neither.

### 15.9 A trace of every microinstruction

A sequencer executes millions of microinstructions a second; a page
cannot show them and the channel should not carry them. `-v` traces
exist for that (`design-array.md` §5.8).

### 15.10 A profile from the glimpses

Tallying glimpses by routine would give a ranking that looks like a
profile. Glimpses are taken where cm2 answers the front end, so the
tally over-represents the routines that wait on it; a fair profile needs
a count per slot by routine in the sequencer's hot path. The page shows
the latest glimpse and no tally.

### 15.11 A second channel or an HTTP endpoint in `cm2-emu`

A request channel would let the page ask for what it shows. It would
put a parser of browser input on a route into `cm2-emu`, against
`design-panel.md` P5 and decision D30; the one-way stream carries a
statistics sample four times a second for less.

### 15.12 Counting activity with separate counters

Up to eight increments per section-cycle (an opcode, each used part, a
strobe) against one for the histogram (section 5.3); the histogram
moves the work to the reader, four times a second.

### 15.13 Counting beside each writer of the clock count

The activity could be counted where each of the three paths advances a
section's clock count, with each repeat adding its period's cells
again. Its correctness would rest on the list of those paths being
complete, and a fourth path, or a repeat that forgot its cells, would
make the counts differ with fast paths silently until a pair caught it.
Making `section_clocked()` the only way to advance the count deletes
the list: the count and the histogram advance together or not at all,
at the same cost per section-cycle.

### 15.14 Counting the parts a cycle uses for scheduling

`used_parts` is at hand where `field_parts` is, and includes the parts
whose values an action reads. It also includes SPRINT's settle-only
slots with `sprint-lazy` off, so a count of it would differ with that
fast path (section 5.3), and the pairs would refuse it.

### 15.15 Counting useful floating-point operations

The rates TMC published for its convolution compiler counted only the
operations useful to the program [TGF p. 11]. Usefulness depends on the
program's data and intent, which the machine cannot see; counting every
executed operation is the one definition cm2 can keep equal across fast
paths.

### 15.16 Counting an FPU operation when its result lands

A WTL3164 result lands two words after the instruction, the divide
unit's later, and a word in which the part does not act lands it only
when the range next settles (`design-fpu.md` §§6.2, 6.5). Counting at
landing would move the count into the settle path, which more code
paths reach, for the same total. Counting where the instruction is
decided or issued, in a word in which the part always acts, keeps one
counting point.

### 15.17 Hashing the store at each glimpse

`cm2_machine_store_identity()` hashes on request, about 0.43 ms a core
(measured, host measurements §4: the SHA-256 of 1 MiB with the ARMv8
SHA-2 instructions on the primary host, Apple clang 21.0.0, `-O2`,
0.425 to 0.430 ms over three runs): about 7 ms a second at four
sequencers and four glimpses a second, 0.7% of a core, for no gain,
since the scheduler identifies every store before it runs a word of it.

### 15.18 A table of routine names in cm2

Names built into cm2 would give the page names without a symbol file.
Such a table pairs codes or addresses with routines, which
`research-methods.md` §1 keeps out of the tree; the user's own file at
run time gives the same names.

### 15.19 A glimpse paired with its STATS

A glimpse could share its STATS's modeled time and come only after it,
so that a page reads the two as one sample. The outbox offers each
message on its own and drops what finds it busy, so a STATS can be
dropped while the MICROCODE after it is sent; pairing them would need an
outbox that offers or drops a group as one, for a page that gains
nothing from the pairing. Each glimpse carries its own modeled time
instead and stands alone.

### 15.20 Withholding names on a build mismatch

The glimpse could carry no names when the symbol file is of another
build than the store, with a warning per image on standard error. That
is a flag, a comparison before every lookup and a set of the images
warned about, to keep a visitor from reading names that may be wrong;
the caveat on the page says the same for less, and the startup warning
already names an unknown file.

### 15.21 Tagging each kept macroinstruction with its store

Each entry of the ring could carry the identification it was made
under, so that a glimpse names old entries by their own image. An
identification emptying the ring gives the same guarantee, that a name
comes from the image that started the call, with one count and no tags;
between a reload and the store's next identification the caveat "the
store is not identified" covers the entries still kept, and the page
loses at most eight entries across the reload, which its feed shows as
a gap.

## 16. Risks and open questions

### 16.1 Risks

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| The activity count costs more than the owner's 2% on `array-nop` at 65,536 processors | medium | low: the Activity tab loses its shares | one increment by design; the runs and the rule of section 12.3 |
| A path that advances a clock count without `section_clocked()` | low | medium: counted activity differs with fast paths | the source check of section 11.5 and the pairs (S2, S3) |
| A weight of section 5.4's table is wrong for an instruction | low | medium: MFLOPS off by a factor for programs that use it | a test per function code and row kind against the data sheets' tables (section 11.3) |
| Microcode cm2 does not know marks no dispatch call with WCS-SP-4, or marks other words | medium for such microcode, nil for the known images | low: an empty or wrong feed for it | the Microcode tab's sentence on unknown microcode; the known images' six words checked (section 6.5) |
| A dispatch traps or stops so that a macroinstruction counts twice or not at all | low | low | the trap and stop conditions of the test; the cold-boot replay counts every macroinstruction once (section 11.3) |
| Visitors read macroinstructions as Paris calls | medium | low | the label and the sentence under the feed (section 6.5) |
| Glimpses mislead a visitor into reading them as a profile | medium | low | the sentence on sampling; no tally (section 15.10) |
| The translucent layers cost frames over a busy scene | low | low | no backdrop blur; the manual performance check with the drawer open |
| The framebuffer's card covers part of the view on small windows | medium | low | it starts folded below 640 px and folds on request |
| An image directory that lacks the symbol file gives the page no names by default | medium | low | the page's hint about `-y`; building the image again with `cm2-mkimage` adds the file |
| A guest runs another build's microcode than the symbol file's | low | low: names that may be wrong | the caveat on the page (section 6.6); `-y` with the matching file |
| `cm2_microword_describe()` costs more than estimated | low | low | `fe-idle-blink` with the panel shows it; the glimpse's rate is one constant |

### 16.2 Open questions

None. Two points are the project owner's choices: a divide and a
square root count one floating-point operation each, labelled as cm2's
choice (section 5.4), and the native tools `cm2-dis` and `cm2-bench`
take a symbol file as `-s`, where `cm2-launcher` and `cm2-emu` take `-y`
(`design-frontend.md` §7.1, decision M16).

## 17. References

- **cm2 design documents.** [design.md](design.md) §§1.2, 1.3, 2.3, 2.4,
  12.1, decisions D3, D7, D24, D30, D32, D35, D37;
  [design-panel.md](design-panel.md) §§2, 3.2, 5.2-5.5, 5.8, 6.3-6.6,
  6.8-6.11, 7.2-7.7, 8, 9, 10, 11, 12, 13, N8, P2, P3, P5, P10, P11;
  [design-array.md](design-array.md) §§5.8, 6.13-6.15, 6.17, 6.18, 7.2,
  11.2, 11.4, 12.4; [design-sequencer.md](design-sequencer.md) §§6.4, 6.9,
  6.11, 6.17, 11.4; [design-sprint-fpu.md](design-sprint-fpu.md)
  §§6.8-6.11, 11.4, 12.1, 12.3; [design-fpu.md](design-fpu.md) §§6.1, 6.2,
  6.4, 6.5; [design-frontend.md](design-frontend.md) §§5.4, 6.9, 7.1,
  10.5; [design-framebuffer.md](design-framebuffer.md) §7.5;
  [design-partitions.md](design-partitions.md) §5.1;
  [design-timing.md](design-timing.md);
  [research-methods.md](research-methods.md) §1; [style.md](style.md).
- **Research records.** [research-survey.md](research-survey.md) §71
  (Paris calls, macroinstructions and the dispatch register; checked
  2026-10-31): findings 1, 2 and 5 (the dispatch register's loads and
  transfers, the six words WCS-SP-4 marks), 8 to 10 (what an entry point
  of the 6.1.1 C library can send), 14 (the symbol file's entries and its
  coded ones); [host-measurements.md](host-measurements.md) §4 (the
  SHA-256 of 1 MiB, the control store's digest, as `design-sequencer.md`
  §6.11 cites it), §18 (a stepped slot's cost), §24 (the packed engine's
  cost per bundle, committed binary), §25 (the one-pass rule).
- **The manual and its sources.** [cm2-manual.md](cm2-manual.md) §9.4
  (the performance monitor), §11.4 (the lights), §12.5 (from a Paris
  call to macroinstructions, VP set-up loads), §13.1 (IMPs);
  [cm2-manual-microcode.md](cm2-manual-microcode.md) §2.4 and §4.7 (the
  18-bit micro-address and its bank bits), §3.12 (the spare
  bits WCS-SP-3 and WCS-SP-4), §§4.3-4.6 (the dispatch register, the
  dispatch cycle, the dispatch table, from a FIFO word to a routine),
  §7 (dispatch codes); SEQSCH sheets 1 and 3 (the FIFOs' four 7201A
  chips, as `src/seq/seq_limits.h` cites them); BETA p. 7 (the chips'
  opcodes, as `src/array/array_types.h` cites it); WTL3132 p. 12 (the
  function field); WTL3164 pp. 152-155 (the instruction listing); TGF:
  Bromley, Heller, McNerney and Steele, *Fortran at Ten Gigaflops: The
  Connection Machine Convolution Compiler*, PLDI 1991, p. 4 (chained
  multiply-adds as two operations, the compiler's use of them) and p. 11
  (only useful operations counted, every measurement a stencil
  computation), PDF pages as the manual cites them.
- **Code**, by path: `include/cm2/inspect.h`; `include/cm2/array.h`
  (the path counters, `cm2_array_part_name()`); `include/cm2/assets.h`
  (the known-file table, `cm2_known_file_same_build()`);
  `include/cm2/config.h` (`CM2_CONFIG_TEXT_MAX`);
  `include/cm2/machine.h` (`cm2_seq_run_state_t`,
  `cm2_seq_identity_t`, `cm2_machine_seq_read()`,
  `cm2_machine_store_identity()`); `include/cm2/microcode.h` (the
  symbol reader, `cm2_microword_describe()`); `include/cm2/inference.h`;
  `src/array/array.c` (`commit_step()`, `pipeline_record()`,
  `skip_idle_copies()`, `period_idle()`, `cm2_array_restore()`);
  `src/array/audit.c` (`array_audit_bundle_begins()`,
  `advance_past_copies()`); `src/array/array_types.h`
  (`array_selection_t`, `array_op_t`); `src/array/program_syntax.c`;
  `src/sprint/sprint.c` (`sprint_receive()`, the pending effects, the
  commit); `src/fpu/fpu.h` (`fpu_word()`); `src/fpu/fpu_impl.h`
  (`w64_kind_t`); `src/fpu/fpu_arith.h` (`w64_operation_t`);
  `src/seq/seq.c` (`seq_commit_slot()`, `seq_core_store_identified()`);
  `src/seq/seq_step.c` (`drive_branch_bus()`,
  `sequence_next_address()`, the effect helpers);
  `src/seq/seq_slot.c` (`identify_stores()`, `executing_word()`);
  `src/seq/seq_known.h`;
  `src/seq/seq_inspect.c`; `src/seq/seq_limits.h`;
  `src/seq/seq_types.h` (the effect kinds); `src/seq/seq_skip.c`,
  `src/seq/seq_skip_active.c` (the allowlists); `src/seq/state.schema`;
  `src/load/symbols.c`; `src/core/assets.c`; `src/core/machine_impl.h`;
  `src/panel/`; `tools/cm2-emu/serve.c`, `tools/cm2-emu/replay.c`;
  `tools/cm2-bench.c`; `tests/test_coldboot_replay.c`;
  `tools/panel/web/`; `tools/panel/lib/cm2panel/`;
  `src/seq/seq_host.c` (`seq_next_micro_address()`);
  `src/seq/seq_store.c` (`seq_store_write()`, the store's size
  assertion);
  `src/seq/seq_step.c` (`substitute_trap()`, `next_bank()`);
  `src/fpu/wtl3132.c` (`decode_instr()`, `execute()`);
  `src/fpu/wtl3164.c` (`w64_word()`).
- **The web platform.** W3C *Content Security Policy Level 3*,
  `style-src` and its treatment of `style` attributes, cited from
  memory; WHATWG *HTML Living Standard*, the `hidden` attribute, the
  `meter` element and server-sent events; WAI-ARIA 1.2, the `tablist`,
  `tab` and `aria-expanded` patterns, cited from memory; ECMAScript
  2020, `BigInt`.

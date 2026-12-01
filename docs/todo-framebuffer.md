# TODO: build the framebuffer design

Open work to build [design-framebuffer.md](design-framebuffer.md): the
I/O system on every machine and the CM-2 framebuffer, so that TMC's
demos and libraries (C\* `julia.cs` and `life.cs` with the Graphics 2.0
library, \*Render, \*Graphics) find a framebuffer in the display menu
and draw on it, with the picture on the host. The evidence is research
survey §§58, 67 and 70 and manual §§11.1 and 11.3. Section numbers are
the design's. The picture reaches the host as RGB tiles on the front
panel's channel, with `-G` beside them, the project owner's choice
(decision Q1, §16.2). This file is linked from [TODO.md](../TODO.md);
closed items are deleted.

## Medium

- **[Medium] The build, in order** (`src/io/`; `src/array/`, the
  `io-line` element, `ARRAY_TABLE_IO` with its read and write entries;
  `src/core/inspect.c`; `src/panel/`, `tools/panel/`;
  `tools/frontend/lib/cm2fe/guest_config.rb`; design D33 to D36;
  `docs/plan.md` Stage 9, which schedules the I/O system).
  1. The picture's transport, RGB tiles on the front panel's channel, as
     `docs/design-panel.md` specifies it: channel version 3, which is the
     page's version 2 with RGB-TILE and HELLO's bit 1, the panel's
     picture step with its 4 MiB send buffer, the viewer's tile table and
     its events, `model.json` format 6, which is format 5 with
     `machine.framebuffer`, and the page's `picture.js` card, placed as
     `docs/design-panel-page.md` §6.8 places it, with the panel's,
     viewer's and page's picture tests and `cm2-bench` `io-picture-step`
     (§7.5; `docs/design-panel.md` §§5.4, 5.5, 6.3, 6.4, 6.8, 6.10, 7.3,
     8, 11.2, 11.5, 12.4). It builds on version 2 and format 5
     ([todo-panel-page.md](todo-panel-page.md)).
  2. The guest scenarios G1 to G9, with G3's and G7's times recorded
     (§11.5). G1, G2, G3, G4, G6 and G9 have run by hand on the apps
     runs' session to the design's expectations, julia.cs's picture the
     same live and from its recording's replay with `-G`. What remains:
     - pin them: the recordings and pictures go into `historical/`, and
       a test, skipped unless a variable names their directory, replays
       each with `-G` and checks the picture's SHA-256;
     - G5 at 16,384 processors with `framebuffer:2:1` reads back
       nothing: by a disassembly of the C library's
       `__CMI_set_backplane_offset` (libparis2-6104.a, member ps-15.o),
       its offset is the reverse of the Lisp's `set-backplane-offset`
       (`paris/hardware/io/f6102/io-microcode.lisp`), so the block
       read's select marks no processor. Record the finding in the
       research survey, and the project owner decides what G5 expects
       there;
     - G7 has not run, and G8 waits for paired snapshots;
     - G5 to G7's guest program, `tests/data/guest-programs/fb-pattern.c`,
       is on the unlanded branch `worktree-agent-abb46f5804315336b`.
- **[Medium] `array-lils` and `array-lls` at 65,536 processors may be
  over §12.2's budget** (`src/array/packed_engine.c` `receive_loada()`;
  §12.2; host measurements §30). On a loaded host one set of passes put
  the block transfers' cost at 4.1% of `array-lils` and 2.3% of
  `array-lls` at 65,536 processors, against a budget of 2%, and another
  put `array-lils` 0.7% over master, inside the 3.5% spread between
  passes; 8,192 processors are within the budget. The miss is unresolved
  at that load. If it is real, the packed LOADA's read of the line
  array, the one added cost that grows with the machine, is its likely
  cause: the decode's costs, the same for every bundle, cannot give 55 ns
  a bundle. Measure again on a quiet host before building anything.
- **[Medium] Measure the picture's path on the primary host**
  (`tools/cm2-bench.c`, `tools/panel/`; §§12.1, 16.1;
  `docs/design-panel.md` §12.4). The cost of
  one tile's send and the viewer's drain rate, in tiles a second
  validated, encoded and written to one event stream, fed from
  `panel-feed` at 640 tiles a frame, recorded in
  `docs/host-measurements.md` beside the send buffer's record (§26). If
  the viewer drains a whole picture more slowly than two frames, the
  lights skip frames while a picture streams; the record decides whether
  the cap of 640 tiles a frame stays.

- **[Medium] No machine-level engine pair has a board**
  (`tests/test_fb_transfer.c` `test_engine_pairs()`; §11.4). The
  transfer pairs issue bundles to the array directly, so run-ahead,
  idle and active skipping and repeats never run beside a board, and no
  machine-level pair configures one. A skip that moved modeled time
  around a STATUS poll (bit 6, vertical sync, clears 329 bundles into
  each raster of 116,666) would pass.
  Add a machine-level pair, the sequencer driving the board's write,
  read and vertical-sync routines, that compares modeled time and the
  state under every set and shows each sequencer fast path ran.

## Low

- **[Low] The gang test runs no vertical-sync wait**
  (`tests/test_partitions.c` `test_fb_gangs()`; §11.2). §11.2 has every
  gang run TMC's write routine, its read routine and its vertical-sync
  wait, the poll of STATUS until bit 6 is set; the test runs the two
  routines. Add the wait's words to the routines and check, as §11.2
  states, that it acts in every gang that holds the board's section.
- **[Low] A board's stop names the command, not the register or the
  transfer case** (`src/io/io.c`, `src/io/fb.c`, `src/array/array.c`
  `raise_stop()`; §§6.3, 6.6, 6.8). §6.3 has a register command the
  table does not model stop naming the register, and §§6.6 and 6.8 have
  a transfer outside the model stop naming the case (the serial path,
  the direction, the diagnostic stage, the plane group, wide transfer
  mode); the stop names the I/O part and the command, and the register
  and XFERCNTL are left to the trace. Naming them needs a stop detail
  for part-unmodeled, which `array_raise()` does not take.
- **[Low] The send buffer on Linux** (`src/panel/panel.c`; §13;
  `docs/design-panel.md` §§6.4, 13). The designs' figure for
  `net.core.wmem_max`, about 208 KiB, is recalled, not measured. Measure
  the granted size with `research/launcher/sndbufprobe.rb` on a Linux
  host, and correct `docs/design-panel.md` §6.4 and this design's §13
  from the record.
- **[Low] The remedies of §12.4, only if a benchmark calls for one**
  (`src/array/`, `src/io/`; §§12.1, 12.4, 15.11; `docs/design-array.md`
  §16.3, item 7). A bulk read of a bank's global levels if
  `io-superword` shows the write loop's per-chip reads matter; a bulk
  form of the value hook if it shows the read loop's value calls matter
  at 65,536 processors; a part's drive of the instruction bus in one
  pass if `io-status-poll` shows the vertical-sync wait's register reads
  matter, estimated at up to 1.1 s a frame of polls at 65,536
  processors (§12.1). Each bulk form keeps the per-chip form as its
  reference, with an off switch and the engine pairs.

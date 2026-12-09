# TODO: build the front panel's page

Open work to build [design-panel-page.md](design-panel-page.md): the
front panel's page around the 3D view, with the effective clock as its
large number, the run statistics as a catalogue and samples, the
counters behind them, MFLOPS among them, and each sequencer's microcode
glimpse and macroinstructions named from the user's symbol file. The
channel's messages and `model.json`'s fields are
[design-panel.md](design-panel.md)'s (§§5.4, 5.5); section numbers
below are the page design's. The messages are channel version 2 and
`model.json` format 5; the framebuffer's tiles extend them as version 3
and format 6 ([todo-framebuffer.md](todo-framebuffer.md), step 2). This
file is linked from [TODO.md](../TODO.md); closed items are deleted.

## Medium

- **[Medium] The build, in order**
  (`src/array/`, `src/sprint/sprint.c`, `src/fpu/`, `src/seq/seq.c`,
  `src/seq/seq_step.c`, `src/seq/seq_slot.c`, `src/seq/seq_inspect.c`,
  `src/load/symbols.c`, `src/core/inspect.c`, `src/core/assets.c`,
  `src/panel/`, `tools/cm2-emu/serve.c`, `tools/cm2-emu/replay.c`,
  `tools/frontend/lib/cm2fe/panel.rb`, `tools/panel/`;
  `docs/design-panel-page.md`; `docs/design-panel.md` §§5.4, 5.5, 6.3,
  6.4, 6.8, 6.10, 7.2-7.6; design D37). The channel's version 2, the
  statistics' first rows, the viewer's part of them, the page, the
  FIFO counters, the glimpse with `-y` and the macroinstruction feed are
  built; two steps remain, numbered as the plan of seven numbers them:
  6. MFLOPS: `fpu_word()`'s weight, taken in the WTL3132's `execute()` and
     the WTL3164's issue, the weight in the range's pending effects, the
     slots at `sprint_commit()`, `sprint_read_fpu_operations()` and the
     `flops` row. With the weight tests, the reserved-ABin case among
     them, SPRINT's differential suite comparing the count, and
     `cm2-bench sprint-fpu-add` before and after.
  7. The activity histogram, last: the cell in `section_parts()`,
     `section_clocked()` as the one advance of a section's count of
     clocked bundles, the repeats' cells, `cm2_array_read_activity()`,
     `cm2_array_opcode_name()` and the fifteen rows. With the C tests, the
     property test and the pairs' comparison (`design-panel-page.md`
     §§11.3, 11.4), the decode test of `field_parts` across fast-path sets
     (`design-array.md` §11.2), the source check of the count's writers,
     and `cm2-bench array-nop`, `array-lls` and `array-context` at 8,192
     and 65,536 processors before and after. A histogram that costs more
     than 2% (§12.3) is dropped with its rows, and the page leaves out
     what used them.

## Low

- **[Low] The page's manual checks that need a person or a real run**
  (`tools/panel/web/`; `design-panel-page.md` §11.6). The layouts at
  1,440, 1,100, 900, 700 and 600 px and the framing at 1,280 x 800 hold
  in headless Chrome on a fake 65,536-processor feed. Left:
  Safari and Firefox; the speed's captions with a real run (idle,
  `-R`, the end); the glimpse and the feed with and without
  `-y`; MFLOPS with a Paris program, once step 6 counts
  them; and the frame-rate check with the drawer open on the Activity
  tab.
- **[Low] The drawer updates its hidden tabs** (`tools/panel/web/panel.js`
  `update()`; section 6.9, "Updates"). The design updates the Activity
  and Microcode tabs only while they are shown, but `update()` refreshes
  every table of figures and the Microcode tab whenever the drawer is
  open, and `page.openTab` is written and never read. Gate the two by
  the open tab, or state the cheaper rule in the design if the cost
  does not matter.

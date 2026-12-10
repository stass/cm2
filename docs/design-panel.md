# Front-panel design

The CM-2's cabinet carries one red light per processor chip, 4,096 on a
full machine, on its front and back [TR88 p. 7; manual §11.4]. Each
light latches its chip's LED-CS pin when the sequencer strobes it, and
keeps that value until the next strobe; Thinking Machines' microcode
strobes the lights to show memory while the machine is idle, and Paris
programs set them with `latch-leds` (manual §11.4). This document
specifies how cm2 models the lights and how it shows them. The model is
part of the array side: it latches, per chip, whether the light is lit,
and counts the cycles each light has been lit. The view is a separate
Ruby process that serves a three.js rendering of the cabinet to a
browser on the local host; the `cm2-launcher` starts it beside the
emulator. The key idea is that the lights are machine state that nothing
in the machine reads, and the view is an observer outside the machine:
the emulator's run loop reads the lights between machine steps and
writes frames of per-light duty cycles to the viewer without ever
waiting for it. The blinking appears because cm2 runs the microcode that
makes it, and no result of a run depends on whether or how it is
watched. The page draws the machine as photographs show it: the black
cube of eight subcubes with its recessed bands and plinth, its
semi-gloss panels, and its lights glowing red through the doors'
black-tinted windows, in a machine room of the period, with a raised
floor, a suspended ceiling and fluorescent lamps, and with the DataVault
and a colour display arranged as in Thinking Machines' studio
photograph. Everything it draws comes from one model description that
the viewer builds from two Ruby tables, the cabinet's and the room's,
each value labelled with its source or as a display choice; the page
itself is a generic renderer. On a machine with a framebuffer the same
channel also carries the board's picture, as the tiles that changed,
which the page shows in a card over the view's corner (section 6.13).
Four times a second the channel also carries a statistics sample of the
run and a glimpse of each sequencer's microcode with its latest
macroinstructions, which the page shows around the view;
[design-panel-page.md](design-panel-page.md) specifies the page's
layout and what those numbers mean.

Decisions every reader must know:

- **The lights are observation-only state** (section 4, P1): canonical
  array state that no sense output, register, cost or stop reads. The
  readings of the sources it rests on are labelled here, not registered
  as inferences (design §1.2, D7).
- **Each light's history is exact and costs nothing between strobes**
  (sections 5.1, 6.1, 6.2).
- **Brightness is a duty cycle** over each frame's cycles, so a light that
  changes faster than the display neither aliases nor disappears
  (section 6.3).
- **Observers sit outside the machine** at delivery points and hold an
  inspection handle; host time is read only where a build-checked
  allowlist names the reading (sections 5.3, 6.6; P2, P3; design D24).
- **The transport is a one-way socket stream** with an outbox that never
  blocks, for the lights and for the framebuffer's picture, which
  travels on it at the channel's version 3 as the tiles of RGB pixels
  that changed (sections 5.4, 6.3, 6.4, 6.13, 15.1; the project owner's
  choice; `design-framebuffer.md` decision Q1).
- **Statistics are one self-describing record**, at the channel's
  version 2: a CATALOGUE after HELLO describes every statistic once,
  and STATS messages carry their values about four times a second, with
  a MICROCODE glimpse per sequencer that stands alone; the page places
  and formats a value by its catalogue entry alone, and a glimpse
  carries a macroinstruction's code only where the user's symbol file
  gives it no name (sections 5.4, 6.3, 8; `design-panel-page.md`).
- **The launcher starts and ends the viewer; the emulator only writes
  to it.** `cm2-emu` writes the lights to one more descriptor it
  inherits. The viewer binds its own port, draws its own token and
  reports its URL to the launcher, which fills the result's `panel`
  line (sections 6.8, 6.9; design D30; the project owner's decision,
  `design-frontend.md` decision M14, §17.2).
- **The viewer's HTTP side is read-only, on 127.0.0.1, behind a token
  and an exact Host check.** It guards against other local web pages and
  DNS rebinding; like any local tool, it runs with the user's rights
  (sections 6.8, 10; the project owner's choice).
- **The cabinet's geometry is one Ruby table** whose values carry their
  labels; what the sources leave unknown is a knob, and `model.json`
  lists every reading that is not established (sections 1.6, 5.5, 5.6).
- **The scene is data; the page draws it.** The cabinet's exterior comes
  from the geometry table and the room (its floor, ceiling and lamps, the
  DataVault, the display, the front end and the camera's limits) from a
  second table, `scene.rb`; `model.json` carries both, and the page keeps
  only what a camera and a renderer decide: exposure, tone curve, glow,
  resolution and the controls' speeds (sections 5.5-5.7, 6.11).
- **A light's radiance is linear in its duty, and an unlit light is
  invisible** behind the door's window; the glow is a linear blur of the
  lights alone, as seen through their window, so it too grows in
  proportion to the duty and lays no veil of the room over the black
  cabinet; and the tone
  curve keeps a lit core the LED's red, as the photographs show it, by
  scaling each colour by its largest channel (readings D2, D7; section
  6.11).
- **Decoration shows no machine state** (P11): the display's screen is
  dark glass, the ceiling's lamps are constant, and only the lights
  change with a frame: the chip lights, and the Status panel's eight
  lamps, which show which sequencers the machine has and which of them
  run (reading L6).
- **The camera cannot leave the room or enter a solid, and never
  jumps** (P12): it sits on its ray from the cabinet's centre, between
  where the ray leaves the cabinet and where it leaves a box that every
  box-shaped solid stays out of, and it rises over the DataVault on an
  elevation floor that ramps up over its arc. Its placement is a
  continuous function of the controls, which a test of `placeCamera()`
  checks under JavaScriptCore.
- **The glow is three.js's bloom pass, vendored as four example modules
  of the same release, unmodified.** Their import of the bare name
  `three` resolves through one inline import map in `index.html`, which
  the content security policy allows by its SHA-256 and nothing else
  (sections 10.2, 14).

## 1. Context

### 1.1 The problem

The project owner asked for a view of the emulated CM-2: a rendering of
the cabinet in three dimensions with its lights blinking as they blinked
on the machine, served to a browser. The lights are the machine's best
known feature, and they carry information: idle, they show memory a bit
plane at a time; under program control, they show a program's data.

What drives them is known (manual §11.4; research survey §25). Each
processor chip has a pin, LED-CS. In READ, LOADI and RUG cycles it is the
chip-select input. In a STORE cycle the chip latches, in its
Global-latch, the NOR over its 16 processors of (condition AND carry),
and drives LED-CS from the latch's output; in a ROUTE cycle it drives the
pin from the OR of its message-present latches; a Led-Enable bit in the
chip's RUG error register gates both outputs [BETA pp. 8-9, 16, 28-29;
manual §7.6, §11.4]. The microword's LATCH-LED function, code 2 of the
encoded field ENC-FLD-A, "controls the latching of the LED on the matrix
board" [DEF5 pp. 8, 12; companion §3.9], which is the processor board
[TR88 p. 7]; each sequencer sends it to the backplane as one strobe
[SEQSCH sheets 36, 41]. A light is lit when no processor of its chip has
condition and carry both 1, which Paris states as every processor
holding 0 [PARIS60 p. 307; ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/hodgepodge-uc.lisp`], and it holds its value
until the next strobe [PARIS60 p. 307; DEF5 p. 12]. That a strobe
captures its own STORE's value is an inference (manual §11.4).

The patterns come from the microcode (manual §11.4; companion §4.4).
Cold boot selects the blinking display [ARC611
`etc.sun4/coldboot-paris`]. While the input FIFO is empty, the dispatch
loop runs it:

1. wait a programmed count, after cold boot 120,000 counts of three
   microwords;
2. step to the next memory bit address;
3. if that bit is the same in every processor of the section, go back to
   step 2 without waiting;
4. otherwise latch every chip's light from its processors' bits there,
   and go back to step 1.

The routine keeps its place only when it leaves during a test or right
after a show. So an idle period that ends during the wait discards the
planes it showed, and a program whose idle gaps last between one and two
waits shows the same plane in every gap (manual §11.4, an inference).

Other routines strobe the lights too: Paris `latch-leds`, the I/O and
framebuffer transfers, a host path that runs one LOADB, LOADA, STORE
triple for fault finding and RUG fields, memory and processor
diagnostics, and two router diagnostics. No Paris arithmetic,
communication or floating-point operation does, and every one of the
405 strobing microwords of each 6.1.04 image is a STORE (manual §11.4;
research survey §25, finding 12).

If cm2 models the latch, every one of these behaviors, the frozen lights
included, appears without cm2 knowing any of them.

The project owner also asked that the picture look like a real CM-2
standing in a real room, not a box floating in nothing, with lights that
look like the real ones. For the room the owner chose a machine room of
the period, with a raised floor of tiles, a suspended ceiling grid and
fluorescent light, holding the arrangement of Thinking Machines' studio
photograph of the CM-2 [THIELPH]: the cabinet, the curved DataVault
beside it and a colour display on a ledge. The photographs show what a
plain box misses: the eight subcubes stand apart, with finned bands
between them and a recessed plinth below; the doors are slabs whose
outer face is a dark window, dark red where lit from inside, behind
which an unlit light is invisible; and a lit light is a small red dome
whose glow spreads across the window (manual
§11.4, "Appearance"; section 5.2, readings D6 and D7). The picture rests
on photographs, which give shapes, proportions and colours but no
dimensions, so most of its numbers are estimates or display choices, and
section 5.2 labels them as such.

Four constraints of the architecture shape the design:

- **One way to observe the array** (design §4.2, D3). Array-side state is
  read only through one accessor, which first executes every queued
  bundle, so no observation depends on how far the sequencer ran ahead.
- **No host time in a result** (design §11.1, D8). A run is a
  deterministic function of its configuration, inputs, cost model and
  access stream. A viewer that paces the machine to real time or times
  its frames must do so where nothing it reads can reach a result.
- **Idle skipping** (design §3, §8.3). The machine skips idle stretches
  only when every component reports a nonzero quiescence horizon. The
  lights must not keep the array busy.
- **Untrusted input and process separation** (design §2.4). A server that
  speaks HTTP parses untrusted input; it must not share a process, or a
  data path back, with the machine.

### 1.2 Where it sits

The lights model sits on the array side, below the nanoinstruction
interface (design §3). The panel sits outside the machine, in the run loop
of `cm2-emu serve` and `cm2-emu replay`, beside the front-end route
(design §10). The viewer is a process of its own, which the `cm2-launcher`
starts, watches and ends as it does QEMU and `cm2-emu` (design D30). This
document refines these parts of the architecture:

| Design section | Refined here |
|---|---|
| §1.2 results, D7 | the lights are observation-only state; their readings are labelled here (section 5.2) |
| §1.4 non-goals | the lights are modeled as far as their latch; their drive circuits stay out (section 2.3) |
| §2.1 languages | the page is JavaScript, by the project owner's agreement (section 3.4) |
| §2.2 dependencies | three.js, vendored unmodified, with the four example modules of its bloom pass; Ruby at run time for `-P` (section 14) |
| §2.4 untrusted input | the viewer's request reader, a strict funnel in a Ruby process with no path into cm2; the viewer's URL line, which the launcher accepts only in one fixed form (sections 6.8, 6.9, 10) |
| §3 structure | the `panel` subsystem, outside the machine (section 3.4) |
| §4.2 one way to observe | observers read through an inspection handle that drains the queue (sections 5.3, 6.6) |
| §8.3 idle skipping | a strobe is an active bundle; the lights never hold the array busy (section 6.7) |
| §10, D30 the machine as a device | `cm2-emu` writes the lights to a descriptor it inherits and knows nothing of the viewer; the launcher spawns the viewer, takes its URL and ends it (sections 6.9, 7.5) |
| §11.1 determinism, D8, D24 | host time reaches only observers and the code an allowlist names (section 6.6; P3) |
| §12.1 engine pairs | the lights' state joins every pair through the item tables; observed against unobserved runs (section 11.4) |

It depends on documents that own adjacent decisions: `design-array.md`
(the step, the item tables, views, canonical state, quiescence),
`design-frontend.md` (the felink session loop, replay, the launcher, its
loop and its one spawn function, run directories, the result file),
`design-snapshot.md` (the snapshot format, which carries canonical array
state), `design-router.md` (the message-present term in ROUTE),
`design-sequencer.md` (modeled time, run-ahead, idle skipping of counted
waits) and `design-framebuffer.md` (the framebuffer, its picture and
the picture's tiles on this document's channel).

### 1.3 Terms

- **cm2**, in plain text, is the emulator, whose program is
  **`cm2-emu`**; the panel's C side runs in it, in `cm2-emu serve` and
  `cm2-emu replay` (`design-frontend.md` §7.1). **The launcher** is the
  user's command `cm2-launcher`, always written as code: the Ruby program that
  starts QEMU, `cm2-emu` and the viewer and connects them
  (`design-frontend.md` §6.8).
- **Light**: one front-panel light; there is one per processor chip of the
  machine, indexed like the chips (`design-array.md` §1.3). Its
  *physical chip number* is that index: the machine's array starts at
  physical chip 0, so light m is physical chip m across every section
  (`design-partitions.md` §5.1).
- **Upper LED**: the second LED in each of the top 11 housings of a
  board's strip, which shows something other than a chip (manual §11.4,
  "Other lights"); no chip drives it here, and since an unlit LED is
  invisible behind the door's window, the page does not draw it.
- **Strobe**: a bundle whose section record holds LATCH-LED. It latches
  the lights of that record's section.
- **Latch**: a light's stored value, *lit* or *dark*, set at the most
  recent strobe of its section.
- **Lit cycles**: for a light and a cycle t, the number of cycles u,
  0 ≤ u < t, after whose bundle the light's latch held "lit".
- **Observation-only state**: machine state that no sense output,
  register, cost or stop reads, so that no result depends on it
  (design §1.2). The lights are its one instance.
- **View's cycle**: the cycle of an array view (`design-array.md` §7.1):
  every bundle issued before it has executed.
- **Frame**: one sample of every light, taken by the panel; for each
  light, its lit cycles since the previous frame divided by the cycles
  the frame covers. **Duty**: that share as an integer 0 to 255.
  **Held frame**: a frame of no cycles, which gives each light its
  latch instead of a share; one is offered when the sequencers that run
  change while no cycle passes (section 6.3), and one ends every run
  that can be read. **Final frame**: the held frame that ends a run,
  which must arrive (sections 6.4, 6.5).
- **Observer**: code outside the machine that watches a run at delivery
  points: the pacer and the panel (section 6.6).
- **Inspection handle**: the only reference to the machine an observer
  holds. Its functions drain the bundle queue and read; none can change a
  result (section 5.3).
- **Panel**: the C side of the view, in `cm2-emu`: frames, the channel's
  writer and pacing (`src/panel/`).
- **Viewer**: the separate process `cm2-panel`, a Ruby HTTP server, and
  the page it serves.
- **Channel**: the socket pair that the launcher makes between `cm2-emu`
  and the viewer, written only by the panel, and the messages on it
  (section 5.4). **Outbox**: the panel's buffer for the one message being
  written (section 6.4). **Report pipe**: the pipe on which the viewer
  reports its URL to the launcher, in one line, when it is ready to
  serve (section 6.9).
- **Pacing**: holding modeled time no faster than host time (section 6.6).
- **Reading**: a choice this design makes from the sources, labelled as
  the manual labels facts: *established*, *inference*, *unknown* (a
  choice where no source decides) or *conflicting* (section 5.2). A
  **knob** is a reading kept as a parameter of the layout, because the
  sources leave it unknown.
- **Door** and **window**: each subcube's front or rear face is a door, a
  slab whose outer face is a window, black-tinted with a satin face,
  running edge to edge in a thin bezel, and dark red where lit from
  inside; the lights sit on the board edges a few millimetres behind it
  (readings D6, D7). The window's material is unknown.
- **Scene**: everything the page draws: the cabinet's parts, the lights,
  the room and its equipment. **Room**: the machine room (its raised
  floor, walls, suspended ceiling and lamps) and its equipment (the
  DataVault, the colour display on its ledge and the front end), all
  decoration. **Decoration**: drawn objects that show nothing of the
  machine. **Solid**: a drawn object of the room that the camera may
  not enter, a `box` or a `ring`. **Lamp**: one of the ceiling's
  fluorescent panels, drawn at a constant radiance. **Status lamp**:
  one of the eight small red lamps of the cabinet's Status panel, one
  above each switch and one behind each tile; the Status lamps are
  lights of the machine, not decoration (reading L6).
- **Camera response**: what turns the scene's light into screen colour,
  as a camera and its film would: the exposure, the tone curve and the
  glow, constants of the page. **Glow**: the blur of the lights' light
  into their surroundings, three.js's bloom pass fed the lights alone
  (section 6.11).
- Source tags BETA, DEF5, SEQSCH, TS87, TS90, TR88, PARIS60, CMSPEC91,
  THIEL94, THIELWEB, HUDSON, HUDSONPH, ARC61 and ARC611 are the manual's,
  and so are the tags of the photographs and pages the picture rests on:
  THIELPH, THIELBW, SGIPH, CHMPH, MIMMSPH, ICMPH, MOMA and ZKM (manual
  §11.4 and its source list). Section 17 gives their `historical/`
  paths, and the research record
  `historical/notes/front-panel-appearance-2026-10-28.md` the
  measurements made on them.

### 1.4 What it builds on

This design reuses:

- the array's step, the decoded cycle's declarations, views, the item
  tables and the validators of the step functions (`design-array.md`
  §5.2, §6.1, §7.1, §7.2), and the owner kind `BUNDLE_OWNER_LIGHTS` that
  `bundle_fields.c` already gives ENC-FLD-A code 2
  (`src/array/array_tables.h:55`, `src/array/bundle_fields.c:27-35`);
- the one draining accessor `cm2_array_observe()` and the rule that
  observation cannot change a result (design §4.2, D3);
- the canonical-state rules for restore, snapshots and traces
  (`design-array.md` §5.9, §7.1, §7.8);
- the platform layer's monotonic host clock
  (`src/platform/platform.h:109-110`);
- from `design-frontend.md`: the felink session loop (§6.5), replay
  (§7.2), the launcher's one spawn function with an exact descriptor
  map, its loop, its signal discipline and its rule that it signals only
  children it has not reaped, so never a reused process ID (§§3.5, 6.8,
  10.5), `SIGPIPE` suppression (§13), run directories and the result
  file (§5.5), and the rule that the Ruby tools load code only from
  their own `lib/` (§7.3);
- the manual's account of the lights (manual §11.4) and of chip select
  (manual §5.8), and the companion's account of LATCH-LED and the
  dispatch cycles (companion §3.9, §4.4);
- from three.js r186, beside the scene graph and instancing: the
  renderer's half-float output buffer, which renders the scene into a
  multisampled target and applies the tone curve and the sRGB encoding
  in one final pass, with its `setEffects()` hook for passes between the
  two (`WebGLOutput`, `third_party/threejs/three.module.js:4710`;
  `WebGLRenderer.setEffects`, `:16784`); the custom tone curve that
  final pass calls, `CustomToneMapping()` of the shader chunk
  `tonemapping_pars_fragment` (`:499`, `:4778-4779`);
  `PMREMGenerator.fromScene()` for the room's reflections (`:2722`); and
  the bloom pass of its examples (section 14).

### 1.5 Scope

In scope: the lights model (its state, strobe and reads), the inspection
handle and the observer hook, frames, the channel, pacing, the panel's
hosts (`cm2-emu serve` and `cm2-emu replay`), the launcher's part in
the view (the viewer's spawn, its URL and its end, for `cm2-launcher run`,
`cm2-launcher restore` and `cm2-launcher replay`), the viewer process, its
HTTP server and its page, the geometry table and the layout function, the
scene the page draws (the cabinet's exterior, the room, the lights' look
and the camera), and the framebuffer's picture on the channel and the page
(section 6.13).

Out of scope, with their owners: the chips' computation of the global
term (`design-array.md` §6.10); the router's message-present term
(`design-router.md`); the felink session's other rules and the rest of
the launcher (`design-frontend.md`); the snapshot format
(`design-snapshot.md`); idle skipping of the display's counted wait
(`design-sequencer.md`); the framebuffer device and its picture's
renderer and inspection functions (`design-framebuffer.md`).

### 1.6 What the sources leave open

The research of manual §11.4 and research survey §25 settles how a light
is driven, what lights it, which routines strobe it and what the cabinet
and its strips look like. What it leaves open, and what it settles only
as an inference, plugs into one place each, so new evidence changes that
place and the pinned test beside it, and nothing else:

| Point | Label | Where it plugs in |
|---|---|---|
| whether a strobe captures the strobing STORE's own value or the Global-latch's value from before it | inference: its own STORE, from the blinker's placement of LATCH-LED and the random pattern; the board's latch and its edge are unknown | `lights_lit_word()`, `src/array/lights.c` (reading L1) |
| which level of the message-present OR lights a light in a ROUTE | unknown; no shipped microcode strobes in a ROUTE | `lights_lit_word()` (reading L2) |
| what the latch takes when the chip does not drive LED-CS: Led-Enable clear, or a cycle other than STORE and ROUTE | unknown; no shipped microcode strobes outside a STORE | `lights_lit_word()` (reading L3) |
| the latch at power-up | unknown | the lights' power-up state (reading L5) |
| 32 housings to a strip, the lower LED of each a chip's light | inference | `chip_rows`, `layout.rb` (reading D3) |
| what the 11 upper LEDs at the top of each strip show | unknown; never driven, and not drawn, since an unlit LED is invisible behind the window | the statement of reading D3 |
| the horizontal pitch, about 20 mm | inference; HUDSON's 1 inch conflicting | `pitch_x` (reading D3) |
| the vertical pitch, 0.5 inch | established on a board; conflicting with about 13.6 mm estimated on photographs of lit doors | `chip_rows` keeps the board's (reading D3) |
| where the lights' grid sits on its door | estimate measured on photographs: about 0.055 m off the door's centre toward the channel | `grid_offset` (reading D3) |
| the order of the chips along a board's strip | unknown | knob `strip_order` (reading D4) |
| which backplane, and so which chip-number bits 11-9, fills which subcube | unknown | knob `subcube_position` (reading D4) |
| whether the rear faces are mirrored | unknown; SGIPH IHBKZJy, a cage whose slots run CM15 to CM8 from left to right, is a lead | knob `rear_mirrored` (reading D4) |
| how ganged sections number their chips | inference: section x of S starts at physical chip x·P/(16S), the placement `design-partitions.md` §6.9 rests on `chip-select-decode` | `light_position()` (reading D4) |
| the CM-2a's arrangement of its 256 or 512 lights | unknown | no geometry row; the viewer refuses the model (section 9.1) |
| the cabinet of a `cm-2` of 8,192 processors, which TMC sold as a CM-2a [TS90 p. 12] | display choice: drawn in the CM-2's cabinet, one subcube's face lit | `GEOMETRY`, `light_position()` (reading D5) |
| the enclosure's width and depth: CMSPEC91's 56 inches against MoMA's 58 and 57 | conflicting; MoMA's record is second-hand and may include the doors' overhang | `enclosure` keeps CMSPEC91 (reading D3) |
| the exterior's proportions: the plinth's height and inset, the bands' width and recess, the Status panel's and the details' sizes | estimates measured on photographs (manual §11.4, "Appearance"; research survey §§53, 60), some on a CM-1's, and the doors' bezel the project owner's estimate, the doors' locks left out at the owner's choice (finding 16); no drawing gives them | `exterior` and the detail tables, `layout.rb` (reading D6) |
| the window's colour, finish and material, and how much light it passes | inference from photographs for the colour and the satin finish; the material unknown, MoMA's "plexiglass" second-hand; the tint's transmittance and the finish's roughness display choices | the `window` material's `roughness` and `transmittance`, by which the page divides the lights' radiance (readings D6, D7) |
| what the Status panel's lamps show, and which sequencer each of its letters names | the switch lamps from the project owner's account of a CM-1; on a CM-2 they, the tile lamps, what running means and the letters' order inferences | `status_lamps_document()` and `sequencer_letters`, `layout.rb`; `running_sequencers()`, `src/core/inspect.c` (reading L6) |
| what the Status panel's switches and the emergency stop do | unknown; both drawn, unchanging | `STATUS_PANEL`, `EMERGENCY_STOP`, `layout.rb` (reading D6) |
| the lens's diameter | estimate measured on a photograph (manual §11.4, "Appearance") | `led_diameter` (reading D7) |
| the LED part, its exact colour, current and radiance | unknown | `led_color`; the page's radiance constant (reading D7) |
| the DataVault's height, depth, radius and arc | height: conflicting estimates from photographs, 1.13 m and 1.19 m (manual §11.2); depth, radius and arc: display choices | `ROOM`, `scene.rb` (reading D8) |
| the colour of the DataVault's tiles | conflicting: light in THIELPH, dark in MIMMSPH | `ROOM`, `scene.rb` (reading D8) |
| the front end's model and cabinet | unknown; its look follows one museum's period workstation (ICMPH), a display choice | `ROOM`, `scene.rb` (reading D8) |
| the machine room's look | display choice: no photograph of a CM-2's machine room of the period is in `historical/`; the raised floor's square light tiles with dark seams follow a modern photograph of an opened CM-2 (SGIPH a2yFC0S); the tiles' 2-foot size, the ceiling's 2-by-4-foot grid and its lamps are the usual sizes, from general knowledge | `ROOM`, `scene.rb` (reading D8) |

Manual §22, question 27, lists the leads: a processor-board drawing, a
backplane or cabinet drawing, a field-service manual, and a photograph or
video of a machine idling just after cold boot, whose first planes are a
known pattern (manual §11.4, "Defaults").

## 2. Requirements

### 2.1 Functional

| # | Requirement |
|---|---|
| F1 | Model one light per processor chip: a latch that each strobe of the light's section loads with whether the chip's LED-CS lights it in the strobing cycle (section 6.1). |
| F2 | Keep, per light, its lit cycles, exact at every view's cycle, idle skipping included, and read them through a view (sections 5.1, 6.2). |
| F3 | No guest action reads a light: the lights drive no bus and no sense output, raise no stop or error, record no inference, and no step function can read their state (section 4, P1). |
| F4 | Take frames at most 60 times per second of host time, each giving every light its duty over the cycles since the previous frame and naming the sequencers that run, and end a run with the final frame and the run's state (sections 6.3, 6.5). |
| F5 | Show the cabinet in three dimensions in a browser on the local host, each light at its position with its duty as brightness, filling the window, with the machine's identity, the effective clock, the run's state and the frames dropped around it (sections 6.10, 6.11, 7.6; `design-panel-page.md` §6.1). |
| F6 | Pace modeled time to host time on request (`-R`), off by default (section 6.6). |
| F7 | Host the panel and pacing in `cm2-emu serve` and `cm2-emu replay`, and spawn the viewer from the launcher's `cm2-launcher run`, `cm2-launcher restore` and `cm2-launcher replay` (sections 6.9, 7.4). |
| F8 | Show the configured machine: its lights at their positions, the positions of chips outside it dark, its sections distinguishable; refuse a model the geometry table lacks (sections 5.5, 5.6). |
| F9 | Give the viewer no way to change the machine or the run (section 4, P5; section 10). |
| F10 | Draw the cabinet as the photographs show it, eight subcubes with doors, recessed bands and a plinth, in a machine room of the period (raised floor, suspended ceiling, fluorescent lamps) holding THIELPH's arrangement: the DataVault beside the cabinet, a colour display on a ledge, and the front end; every drawn value that is not established is a labelled reading that `model.json` lists, and no decoration shows machine state (sections 5.2, 5.6, 5.7, 6.11; P11). |
| F11 | Draw a lit light as a small red dome glowing through the window, its radiance proportional to its duty, its core red, and an unlit light invisible; offer a switch that turns the glow off (sections 5.2, 6.11). |
| F12 | Let the camera orbit and zoom around the cabinet without ever leaving the room, entering a solid or jumping, starting from THIELPH's three-quarter view with the display and its ledge in sight (sections 5.7, 6.11; P12). |
| F13 | On a machine with a framebuffer, carry its picture to the page as the tiles of 32 × 32 RGB pixels that changed, and show the latest version of each in a card over the view's corner, within about two frames of the check that finds the picture changed (`design-framebuffer.md` R7; sections 5.4, 6.3, 6.8, 6.10; `design-panel-page.md` §6.8). |
| F14 | Carry the machine's configuration and a catalogue of run statistics once, and statistics samples of their values at most four times a second, each stamped with modeled time, the array's cycle and the panel's host clock (sections 5.4, 5.5, 6.3; `design-panel-page.md` §§5.1, 5.2). |
| F15 | Carry, at each statistics sample, a glimpse of each sequencer: the address in its micro-address register and the stored microword there described, its store's identity, the routine's name, and its count of macroinstructions with up to the last eight, each named from a symbol file the user gives with `-y` or, where the file gives no name, carried as its code (sections 5.4, 7.2, 7.4; `design-panel-page.md` §§6.4-6.6). |

### 2.2 Non-functional

| # | Requirement |
|---|---|
| N1 | Determinism: a run's results (design §1.2) and its final canonical state are the same with and without the panel and pacing (section 4, P2). |
| N2 | The emulator never waits for the viewer while a route runs: its one wait on the viewer is bounded and comes after the route has ended. The launcher's waits on the viewer are bounded and never hold the emulator; in `cm2-launcher run` and `cm2-launcher restore` they fall before QEMU starts and after `cm2-emu` exits, and in `cm2-launcher replay` the replay runs during the wait for the viewer's URL, and a failed report ends the replay as the user's first signal would (section 4, P4; section 6.9). |
| N3 | Cost: a strobe at most 2 µs at 4,096 lights in the packed engine, and so under 0.1% of host time on the blinking display; frames at most 0.5% of one core; the framebuffer's picture at most 10% of the emulation thread while TMC's demos draw, and nothing while it stays the same; the statistics, the glimpses and the counting behind them measured before and after with `cm2-bench` (`design-panel-page.md` §12.3); all on the primary host (section 12). |
| N4 | Security, in proportion to a tool on the loopback interface: the viewer listens on 127.0.0.1 only, serves only fixed content to requests that carry the run's token and a local Host, bounds every request, and loads nothing from another host; the launcher takes from it one URL line of a fixed form (section 10). |
| N5 | Portability: platform calls behind `src/platform/`; the viewer runs on Ruby 3.2 or later with its standard library only (sections 13, 14). |
| N6 | Readability: the code meets the readability standard of [style.md](style.md#readability-standard). |
| N7 | Test time: the panel's suites in `make check` finish within 20 seconds on the primary host, and none needs a browser; every time limit of the panel, the viewer and the launcher's steps for the viewer is a parameter the tests shorten (section 11). |
| N8 | The page: 60 frames per second with 4,096 lights, the room and the glow, at its pixel budget of 3,840 × 2,160 drawing-buffer pixels, on the primary host in current Safari, Chrome and Firefox; the scene ready within 1 s of `model.json` arriving (section 12). |
| N9 | Browsers: import maps, and WebGL 2 with a colour-renderable half-float or float format (`EXT_color_buffer_float` or `EXT_color_buffer_half_float`); a browser without WebGL 2 or the format gets a message naming what is missing, and the page's text still works; a browser without import maps runs none of the page's modules and shows the page's static headings only (sections 6.10, 13). |

### 2.3 Non-goals

- Controlling the machine from the browser: no pause, step, reset or
  input. A control path would put a parser of browser input on a route
  into cm2 (section 10.1). The project owner agreed to leave it out.
- Attaching a viewer to a run already in progress; the viewer starts with
  the run (section 15.4).
- Viewing from another host. A user who wants it forwards the port
  themselves, for example over SSH.
- Several machines in one view; one `cm2-emu` process models one machine,
  every section and partition of it included (`design-partitions.md`).
- The framebuffer device itself, which `design-framebuffer.md` models;
  this document carries its picture to a card over the view's corner
  (F13, section 6.13). The room's colour display is decoration, its screen
  dark.
- The lamps' drive circuits, response time, current and brightness, which
  the sources leave unknown (manual §11.4, "Appearance"; design §1.4).
- Photographs, scans or textures of the real machine: the page draws
  cm2's own geometry, from estimates the photographs support, with
  patterns it computes; no image of a historical document, and nothing
  traced or sampled from one, enters the tree.
- Equipment that works: the DataVault, the display and the front end show
  nothing of a run. cm2 models no DataVault, the room's display shows no
  framebuffer picture (section 6.13), and the front end's own screen is
  QEMU's.
- Opening the cabinet: the doors stay shut, and the boards, cables and
  backplanes behind them are not drawn.
- Walking through the room: the camera orbits the cabinet and zooms; it
  does not pan or fly.
- Simulating the room's light: the lighting is an approximation, the
  room and its lamps as a reflected environment and one spot for the
  shadows, tuned by eye against photographs, not a computation of light
  transport.
- The CM-2a's cabinet, whose light arrangement is unknown (section 1.6).
- Modeling the upper LEDs, the processor boards' error LEDs, the
  sequencer's refresh LED and the lamps seen behind the band's mesh:
  what they show, and where some sit, are unknown (manual §11.4 for the
  LEDs; research survey §60, finding 6, for the lamps behind the band).
  The page draws none of them; the Status panel's lamps are reading L6.
- Confining the viewer in an OS sandbox; it runs with the user's rights,
  like any local tool (sections 10.3, 15.10).
- Recording frames. A recorded access stream replays the lights exactly
  (section 6.6), so frames need no file of their own.

## 3. Design overview

### 3.1 The core idea

Four ideas carry the design.

**The lights are machine state that nothing in the machine reads.** The
lights model keeps a latch per chip, loaded by each strobe with whether
the chip's LED-CS lights the light, and the cycles each latch has held
"lit". Its action declares no bus, no stop and no error; its state lives
in `src/array/lights.c`, where no step function but its own can reach it,
and the step's item accessor refuses its items to every caller
(`design-array.md` §7.2). The only way out is inspection through a view.
So the lights cannot change a result, and because they are modeled on
every machine, the machine is the same whether a viewer exists or not.
Every pattern the microcode makes appears in that state without cm2
knowing the pattern.

**Observers stand outside the machine, at delivery points.** The run loop
of `cm2-emu` (the felink session, or replay) calls an observer at each
delivery point. Before the route sends the reply, the pacer may
sleep until host time catches up with modeled time; after it has sent
the reply, the panel takes a frame when one is due. The panel holds an
inspection handle, which can drain the queue and read and nothing else.
Neither observer runs inside the funnel or an advance, so neither can
change what the funnel computed, and host time reaches nothing a result
depends on.

**The viewer is a separate process on a one-way channel.** The launcher
makes a socket pair and spawns the viewer with one end and `cm2-emu`
with the other. `cm2-emu` writes frames to its end without blocking,
drops and counts a frame that does not fit, and never reads the
channel; it spawns nothing, listens on no port and waits for no
process. The viewer, a Ruby process with no machine state, binds its
own port on 127.0.0.1, draws its own token, reports its URL to the
launcher on a pipe, and turns frames into server-sent events for the
page, which renders the cabinet with three.js. Whatever the browser or
the viewer does, nothing reaches `cm2-emu` but end of file, and nothing
reaches the launcher but one line of a fixed form and an exit status.

**The scene is data, and the page a generic renderer.** What the page
draws, the cabinet's parts, the lights' places and the room with its
lamps and camera limits, is a description the viewer builds from two
Ruby tables, each value labelled with its source or as a display choice.
The page turns boxes, prisms, rings, labels and discs into meshes, and
keeps only the camera's response. So the picture's facts live where the
readings live, the layout tests can check the scene's geometry without
a browser, and new evidence changes a table, not the page.

### 3.2 Diagram

```text
  cm2-launcher (Ruby): makes the channel and the report pipe; spawns
  the viewer, then cm2-emu; takes the viewer's URL; reaps both; writes
  the result's panel line
        |                                         |           ^
        | spawns, its channel end                 | spawns,   | one URL
        | as fd 5                                 | fd 3, 4   | line, fd 4
        v                                         v           |
  cm2-emu process                                  viewer process (Ruby)

  QEMU frames, or a recorded stream
        |
  [felink session] or [replay]: run loop on the emulation thread
        |
        |  fe_access() / fe_yield(): the funnel computes the reply
        +--> observer.before_reply: pacer sleeps while modeled time
        |                           is ahead of host time
        |  the route sends the reply
        +--> observer.after_reply:  panel pumps its outbox, then,
        |                           if a frame is due:
        |      cm2_inspect_lights()
        |        cm2_array_observe()       drains the bundle queue
        |        cm2_array_read_lights()   lit cycles at the view's cycle
        |      duties --> outbox --> send(), nonblocking,
        |      dropped if the socket is full ---------------+
        |      at most 4 a second, statistics:              |
        |      cm2_inspect_stats() --> STATS, then          |
        |      cm2_inspect_microcode() --> MICROCODE        |
        |      per sequencer, each dropped if busy ---------+
        |      with a framebuffer, the picture step:        |
        |      changed RGB tiles --> the outbox when empty -+
        |                                                   |  fd 5 to fd 3,
  [seq] --> bundles --> [array step]                        v  one way
                            |                        [channel reader]
                            | LATCH-LED in a                |  latest frame,
                            | section's record              v  state, tiles,
                            v                        [HTTP server]  sample,
                     [lights model]                         |  glimpses; its
                     latch and lit cycles per chip;         |  own socket on
                     read only by inspection                |  127.0.0.1:
                                                            |  GET, token,
                                                            v  exact Host
                                                     browser: index.html
                                                     and its import map,
                                                     panel.js, stats.js,
                                                     scene.js, orbit.js,
                                                     shapes.js,
                                                     picture.js (the
                                                     framebuffer's card),
                                                     three.js r186
                                                     and its bloom pass;
                                                     model.json (machine,
                                                     statistics, cabinet,
                                                     room);
                                                     EventSource("events")
```

### 3.3 Data flow

Follow one strobe to the screen, on a machine of 8,192 processors (512
chips, one section). The blinking display issues a STORE whose word also
holds LATCH-LED, as bundle k. When the array executes bundle k, every chip
computes its global term, whether some processor has condition and carry
both 1 (`design-array.md` §6.10), and because the lights act in this
cycle, the chips' global drive also writes each block's light inputs,
that term and the chips' Led-Enable bits among them, into the step. The
lights' receive runs before the chips' receive. For each block of 64
lights it computes the block's lit word with `lights_lit_word()`: a light
is lit where its chip's term is clear and its Led-Enable bit is set. For
each light it adds to the light's lit cycles the cycles since the
section's previous strobe, if the latch held "lit" through them, then
loads the latch from the lit word and records k as the section's last
strobe. The lights commit with the rest of the step.

Some hundred QEMU frames later the felink session serves a yield. The
funnel advances the machine to the yield's time and computes the reply.
The session calls the observer's `before_reply`: the pacer finds host time
0.4 ms behind modeled time and sleeps 0.4 ms. The session sends the reply
and calls `after_reply`: the panel finds 16.7 ms of host time since its
last frame, so it asks the inspection handle for the lights. The handle
observes the array, which executes every queued bundle, and reads each
light's lit cycles at the view's cycle t. The panel subtracts the totals
of its previous frame, divides by the cycles since that frame, writes a
frame message of 16 + 32 + 512 bytes into its outbox, and calls `send()`
once. The socket takes it.

The viewer's channel loop reads the message, checks every field, and
stores it as the latest frame. Each open event stream wakes and writes one
`frame` event, the duties in base64 inside a small JSON object. In the
browser, `panel.js` decodes the 512 duties and sets the radiance of the
512 instances of the light mesh; the next animation frame draws the scene
into a half-float target, blurs its light into the glow, applies the tone
curve and shows it.

### 3.4 Where the pieces live

```text
include/cm2/
  inspect.h            the inspection handle (section 5.3)
src/array/
  lights.c             the lights model: state, receive, commit, reads,
                       lights_lit_word(); readings L1 to L5 (sections
                       5.1, 6.1, 6.2)
src/core/
  inspect.c            the inspection functions, the statistics
                       catalogue (section 7.2)
src/frontend/
  observer.h           the observer hook that the session and replay call
src/panel/
  panel.c              open, frames, statistics and glimpses, the
                       picture step, the end of a run (6.3, 6.5, 7.3)
  channel.c            message encoding and the outbox (5.4, 6.4)
  pace.c               pacing, with its host-clock constructor (6.6)
tools/frontend/lib/cm2fe/
  panel.rb             the launcher's part: the viewer's spawn, its URL
                       and its end (6.9, 7.5)
tools/panel/
  cm2-panel            the viewer's entry point and its start (Ruby;
                       6.8)
  lib/cm2panel/
    channel.rb         channel reader and validator (5.4)
    http.rb            the request reader and fixed responses (6.8)
    layout.rb          the geometry table, light_position(), the
                       cabinet's parts and model_document() (5.5, 5.6)
    scene.rb           the room's table and its layout checks (5.7)
    server.rb          threads, latest frame, tile table, event streams
                       (6.8)
    limits.rb          every limit of the server, in one table (6.8)
  web/
    index.html         the page: one inline import map, no other inline
                       script, no inline style (6.10)
    panel.css
    panel.js           start, the run's events, the page's layers and
                       text (6.10; design-panel-page.md 6)
    stats.js           the speed, rates, shares, formats and the
                       feed's merge, pure functions
                       (design-panel-page.md 7.2)
    scene.js           renderer, scene builders, lights, glow,
                       controls (6.11)
    orbit.js           the camera's placement, pure functions (6.11)
    shapes.js          the checks of the model's numbers, pure
                       functions (6.11)
    picture.js         the framebuffer's card: tile checks, RGBA,
                       drawing (6.10)
  test-panel.rb        the viewer's tests (11.5)
  test-panel-wire.rb   the wire agreement with panel-feed (11.5)
  viewer-support.rb    what the two share: the viewer, the client, the
                       event stream (11.5)
  test-orbit.js        the camera's tests, run under JavaScriptCore by
                       test-panel.rb (11.5)
  test-shapes.js       the tests of shapes.js, run likewise (11.5)
  test-picture.js      the tests of picture.js, run likewise (11.5)
  test-stats.js        the tests of stats.js, run likewise
                       (design-panel-page.md 11.2)
third_party/threejs/   three.js r186, unmodified: three.module.js,
                       three.core.js, LICENSE, and four modules of its
                       examples/jsm/ at their release paths; cm2's own
                       SHA256SUMS (section 14)
tests/test_lights.c    the lights model's unit, pinned and property tests
tests/test_panel.c     the channel's checks, frames, the picture step,
                       outbox, pacing, the final flush
tests/panel-feed.c     the wire agreement's producer (11.5)
tests/check-imports.rb, tests/imports.txt
                       the import check of P1, P3 and P10 (sections 4,
                       11.2)
```

C is used where the code touches the machine, and Ruby where it starts
and watches processes or parses browser input, as design §2.4 and
decision D30 assign them: the viewer holds no machine state, nothing it
parses reaches `cm2-emu`, and the launcher takes from it only one line
of a fixed form and its exit status. The page is JavaScript, the one
language a browser runs; the project owner agreed to Ruby, JavaScript
and three.js for the view, and design §2.1 records the exception.

## 4. Invariants

**P1. Nothing in the machine reads a light.** No bus, sense output,
register, cost, stop, step function or holder of a view takes a value
from the lights' state.

- *Why it holds.* By construction, in four ways. The lights' state is
  private to `src/array/lights.c`, whose only callers are the step driver
  (receive, commit, discard), the item tables and
  `cm2_array_read_lights()`. The step's item accessor
  `array_step_read()`, the one way a step function reads an element of
  the state, refuses the lights' items for every caller, through its
  validator (`design-array.md` §7.2). The lights' action declares no bus,
  no stop and no error, so `resolve()` and the raise functions fail any
  attempt (`design-array.md` §6.1). The sequencer and the FEBI read the
  array only through sense outputs and views (design §4.2); the commit
  computes sense outputs from the chips' state alone, and
  `cm2_array_read()` refuses the lights' items to every holder of a
  view. Only the restricted functions serve them: the reads
  `cm2_array_read_observation()` and `cm2_array_read_lights()`, and
  `cm2_array_trace_attach()`, whose sink receives every canonical
  element. The import check lets only the inspection functions, the
  snapshot writer, the test-program runner and the trace renderer
  reference those (`design-array.md` §7.1, §7.8).
- *What would break it.* A function of `lights.c` exported to other
  step code, a validator rule that admits the lights' items, an item read
  that serves an observation-only field, or an import table entry that
  lets a subsystem a result depends on call a restricted function.
- *How it is checked.* A unit test calls `array_step_read()` with each
  lights item from a test part's hooks and from the chips' context and
  expects the refusal; a unit test calls `cm2_array_read()` with each
  and expects `CM2_ERR_INVALID`; the import check refuses a crafted
  object outside its table that calls `cm2_array_read_lights()`; a
  source check that `src/array/lights.c` calls none of `array_raise()`,
  `array_raise_error()`, `array_record()` and `array_output()`; and the
  property test that random bundle streams with and without LATCH-LED
  give the same sense outputs at every sample and the same state apart
  from the lights' items (section 11.4).

**P2. Observation changes no result.** A run's results as design §1.2
defines them (replies and their completion times, sense outputs,
register and memory contents, modeled time, stops and the end of the
run, and the inference record) and its final canonical state, the
lights' observation-only items included, are the same with the panel
and pacing as without them.

- *Why it holds.* An observer runs between machine advances and outside
  the funnel. `before_reply` runs after the funnel has computed the reply
  and only sleeps; `after_reply` and `ended` run after the reply has been
  sent and hold only an inspection handle, whose one operation that
  executes anything is `cm2_array_observe()`. That an observation drains
  the queue and changes no result is design D3, which the run-ahead and
  lockstep pair checks (design §12.1). Inspection records no inference
  (`design-array.md` §7.1). Pacing delays when a reply is sent, never its
  content. In the full-system route the guest cannot see that delay when
  nothing outside QEMU acts on the machine (`design-frontend.md`,
  invariant I12); when host I/O does act, the access stream may differ,
  as it may between any two full-system runs, and recordings remain the
  comparison boundary (design §11.1).
- *What would break it.* An observer given the machine itself, or an
  observer call placed inside the funnel or inside an advance.
- *How it is checked.* The observer pair of section 11.4: every recorded
  stream in the suite replays with the panel and pacing (on a test clock
  that returns erratic times) and without them, and the replies, END and
  the final state and inference-record digests must match; the felink
  session test feeds the same frames with and without the observer and
  compares the reply bytes.

**P3. No result depends on host time.** Host time is read, slept on or
waited on with a timeout only where the import table allows it, and every
allowed use affects only speed or when a reply is sent.

- *Why it holds.* The machine's interfaces take no host time, and the
  table `tests/imports.txt` allows these uses alone:

  | Where | Host-time imports | Why no result depends on them |
  |---|---|---|
  | `src/platform/` | the C library's clock and sleep | it implements `cm2_host_monotonic_ns()` and `cm2_host_sleep_ns()` |
  | `src/panel/` | `cm2_host_monotonic_ns()`, `cm2_host_sleep_ns()`, `poll()` | frame and sample timing, the stamp of each STATS, pacing and the final flush's bound of 1 s, which run between advances or after the route has ended and change only when a reply is sent, when the flush gives up and what the page shows as the speed (sections 5.4, 6.5, 6.6) |
  | `src/array/` | `cm2_host_monotonic_ns()` | the shard workers' spin bound (`design-array.md` §6.13): every shard count computes the same function (invariant I6 there), so it changes only speed |

  The felink session uses none (`design-frontend.md` §6.4). The
  launcher, whose waits on the viewer have host-time bounds, is Ruby and
  outside libcm2, and decides nothing a result depends on (section 6.9).
- *What would break it.* A subsystem that reads the host clock, sleeps or
  waits with a timeout to decide something a result depends on, or reads
  a hardware counter.
- *How it is checked.* `make check` runs `tests/check-imports.rb`
  (section 11.2):
  - every undefined symbol of every libcm2 object that no libcm2 object
    defines, which `nm -u` lists, must be in the table for the object's
    directory, so any new C library import, a clock, a sleep or a timed
    wait among them, fails until a reviewed edit of the table allows it
    with its reason;
  - the table names `cm2_host_monotonic_ns()` and `cm2_host_sleep_ns()`
    restricted functions, callable only where the rows above allow;
  - in the sources outside `src/platform/`, preprocessed with the flags
    that decide the build's code (optimization, sanitizers, macros), so
    that code under `__OPTIMIZE__` is read as it compiles, the lines that
    come from cm2's own files hold no `asm` statement and no
    counter-reading builtin, which reads time without a symbol. The
    builtins are matched as families, so that one a later compiler adds
    is caught: `__builtin_read*counter` (`readcyclecounter`,
    `readsteadycounter`), `__builtin_arm_rsr*`, `__builtin_ia32_rd*`,
    `__rdtsc*` and `__rdpmc`. The preprocessor's line markers tell
    which file each line comes from. System headers are left out
    because they carry asm labels, such as the one that names
    `fopen`'s symbol: 30 come from `<stdio.h>`, `<time.h>` and
    `<pthread.h>` together on the primary host (host-measurements.md
    §5.2), and glibc's headers produce them through their `__REDIRECT`
    macro (recalled, not checked on a Linux host). A macro from a system
    header expands in the cm2 line that uses it, so it is still seen; an
    inline function from one is seen by its name, which is why the
    families hold `__rdtsc` beside the builtin it wraps.

  The check sees symbols, not arguments, so an allowed waiting call could
  gain a timeout unnoticed; the table states the timeout each waiting
  entry uses. The observer pair of P2, with an erratic test clock, checks
  the effect.

**P4. The emulator never waits for the viewer while a route runs.** From
the route's start to its end, no call on the emulation thread blocks on
the viewer.

- *Why it holds.* The channel's descriptor is nonblocking, every write
  is one `send()` that returns at once, a frame, a statistics sample or
  a glimpse that finds the outbox busy is dropped, a tile that finds it
  busy keeps its mark for a later
  picture step (section 6.3), and the messages that must arrive wait in
  the panel's pending queue instead of blocking (section 6.4). `cm2-emu`
  never reads the channel, and nothing else ties it to the viewer: it
  spawns nothing, listens on no port and waits for no readiness and no
  exit. Its one wait on the viewer is `panel_close()`'s flush, at most
  1 s, after the route has ended (section 6.5). The launcher's waits on
  the viewer are bounded: the wait for the viewer's URL, at most 10 s
  from its spawn, and the wait for its exit, at most 2 s and then 2 s
  more, once `cm2-emu` has exited and the viewer has reported (section
  6.9). Neither holds the emulator, since the launcher waits in its own
  loop, which goes on reading the control channel (`design-frontend.md`
  §6.8). In a run the first ends before QEMU starts; in `cm2-launcher
  replay` the replay runs during it, and a failed report ends the replay
  as the user's first signal would.
- *What would break it.* A blocking descriptor, a retry loop on a full
  socket, a read from the channel, a wait on the viewer added to
  `cm2-emu`, or `panel_close()` called while QEMU still waits for a
  reply.
- *How it is checked.* The outbox test with a viewer that never reads
  (section 11.2): every offer returns within 10 ms, the frames are counted
  as dropped, and the final frame and the final STATE still arrive once
  the reader drains. The import check of P3 lets `src/panel/` import only
  what its row of `tests/imports.txt` lists, which names no spawn, no
  wait for a process and no `bind`, `listen` or `accept`, so a tie to
  the viewer's process cannot enter `cm2-emu` without a reviewed edit of
  that table.

**P5. No data reaches `cm2-emu` from the viewer.**

- *Why it holds.* `cm2-emu` shuts down its end of the channel for
  reading (`shutdown(SHUT_RD)`) and has no code that reads it; it learns
  only that the peer is gone, from a failed `send()`. It shares nothing
  else with the viewer: no pipe, no listening socket, no process ID. The
  viewer's one output other than HTTP is its URL line on the report
  pipe, which goes to the launcher and never to `cm2-emu`: the launcher
  reads at most 128 bytes of it, accepts it only in its fixed form, and
  only prints it and writes it to `panel.url` (section 6.9). The
  result's `panel` word comes from the viewer's exit status, which the
  launcher's wait reads, never from bytes the viewer wrote.
- *What would break it.* A read of the channel in `cm2-emu`, a control
  message, or a launcher that passes something the viewer wrote on to
  `cm2-emu` or uses the URL line for anything but printing it and
  `panel.url`.
- *How it is checked.* A source check that `src/panel/` calls no `read`,
  `recv`, `recvfrom` or `recvmsg`; the test of section 11.2 in which a
  viewer stand-in writes to the channel during a run and the run is
  unaffected; and the launcher's tests of section 11.5, in which
  stand-in viewers write malformed, extra or oversized reports and the
  run ends `launch-failed` before QEMU starts.

**P6. Each light's lit cycles are exact.** For every light and every
view's cycle t, the value read equals the number of cycles u < t after
whose bundle the light's latch held "lit".

- *Why it holds.* The stored state changes only at a strobe, where the
  cycles since the previous strobe are folded into the total under the
  latch that held through them (section 6.1); between strobes the total
  grows by one per cycle while the latch is lit, which the read computes
  (section 6.2). An idle bundle never strobes, since the lights' action
  declares that it loads items (section 6.7), so the closed-form advance
  of `cm2_array_repeat()` crosses no strobe, and the read covers the
  skipped cycles by the same formula. No fused run contains a strobe:
  LATCH-LED is a code the lights own, so a strobing cycle fails the
  owner test `array_cycle_chips_only()` (`design-array.md` §6.14)
  whatever the parts' states, and every strobe runs the receive, on the
  one-pass step as on the step bus by bus (`design-array.md` §6.12). By
  the same test no quiet window holds a strobe, so the quiet repeat that
  active skipping applies crosses none either (`design-array.md`
  §6.17).
- *What would break it.* A strobe that skips the fold, a read that uses
  the wrong section's last strobe, a fused run that admits a strobe, or
  an engine that computes the lit word differently from the reference.
- *How it is checked.* The oracle test of section 11.4 against a
  cycle-by-cycle simulation of every latch, with idle repeats; the engine
  pairs, which compare the lights' items at every bundle; the
  sequencer's active-skipping pair, which reads every light and its
  total at every FEBI access with active skipping on and off
  (`design-sequencer.md` §11.4).

**P7. The viewer reads only whole messages, in order.**

- *Why it holds.* The outbox holds one message and writes its remainder
  before any other byte (section 6.4); a message takes its sequence number
  only when it enters the outbox, so the numbers the viewer sees are
  consecutive modulo 2^32.
- *What would break it.* Writing a message while a remainder is pending.
- *How it is checked.* The outbox test with a send buffer of one message
  and a reader that reads in random slices; the viewer's validator
  refuses any gap.

**P8. Every light of the machine has one position, and no two share
one.**

- *Why it holds.* One function, `light_position()`, maps a physical chip
  number to a face, a column and a row, and the geometry table bounds
  them; the knobs permute faces, columns and rows without merging them.
- *What would break it.* A layout or knob setting that maps two chips to
  one position, or outside a face.
- *How it is checked.* The layout test of section 11.5 for every
  machine the configuration accepts and for every combination of the
  knobs, over all 4,096 chip numbers, so the positions of chips a
  smaller machine lacks are checked too.

**P9. No request reaches a file.** The viewer answers from content it
loaded at startup, and no part of a request is used as a path.

- *Why it holds.* The server reads its files once, before it reports
  its URL, into a frozen table keyed by fixed names; the request reader
  matches the path exactly against those names (section 6.8).
- *What would break it.* Serving a directory, or decoding a path.
- *How it is checked.* The viewer's test asserts the table's keys are the
  fixed set and sends traversal, encoding and oversize paths, which all
  get 404 (section 11.5).

**P10. The panel reaches the machine only through the inspection
handle.** `src/panel/` references no libcm2 function outside the
inspection functions, the platform layer and the error functions.

- *Why it holds.* The panel's only machine input is the handle the route
  passes to its observer calls; its identity data comes as plain values
  in `panel_params_t` (section 7.3).
- *What would break it.* A panel function that calls an array, sequencer
  or FEBI function directly.
- *How it is checked.* The import check of P3 also takes every symbol
  `src/panel/` objects leave undefined and fails on any that another
  libcm2 object defines, unless that object is in `src/platform/`, is
  `src/core/error.c`, or is `src/core/inspect.c`. The allowed set is
  derived from where symbols are defined, so it needs no list of
  functions, in the manner of decision D19's build rule.

**P11. The picture shows the machine only through its lights.** The
lights are the chip lights and the Status panel's eight lamps (reading
L6). Every object of the scene except the light layer's two meshes is
built once from `model.json` and never changes with a frame or a state.
The chip lights' mesh changes only its instances' radiance, each a
function of that light's duty and the tint switch alone; the Status
lamps' mesh changes only its instances' radiance, a switch lamp's fixed
by `model.json` from the configuration and a tile lamp's a function of
its sequencer's bit in the frame's `running` mask, each with the tint
switch. The framebuffer's card is no part of the scene: a 2D canvas in
a card over the view's corner, which shows the board's picture and
nothing of the cabinet (section 6.10). Nor are the page's other layers,
the top bar, the strip and the drawer, which show text and 2D canvases
over the view and never write to the scene (`design-panel-page.md`
§6.1).

- *Why it holds.* By construction, in two ways. The page's frame handler
  has one way into the scene, the light layer's `setFrame()`; the
  builders of section 6.11 return meshes with no update function, and
  nothing else writes an instance color. And the page's material builder
  reads only a material's color, roughness, metalness, clearcoat, base
  specular, transmittance and pattern, so no decoration emits light: the
  display's screen is a dark glossy material like any other. The lamps
  emit, at the one radiance `model.json` gives them, fixed when the
  scene is built.
- *What would break it.* A material builder that reads more than those
  fields, or an emissive term built from them, a decoration animated
  from frames (activity lights on the DataVault, a picture on the
  display), a second writer of the lights' or the Status lamps'
  instance colors, or a Status lamp lit from anything but the
  configuration and the frame's `running` mask.
- *How it is checked.* The static check of section 11.5 finds
  `instanceColor` written in one function of `scene.js` and nowhere
  else; the builders' fixed inputs are a review item; and the manual
  check of section 11.7 sees the decoration unchanged while the lights
  run.

**P12. The camera stays in the room and outside every solid, and moves
continuously.** For every orientation and zoom the controls can reach,
the camera is at least the margin m from the cabinet, the room's walls,
floor and ceiling, and every solid of the room, and its near plane
crosses none of them; and its position is a continuous function of the
controls' state, so no small motion of the controls makes it jump.

- *Why it holds.* One function, `placeCamera()` of `orbit.js`, places
  the camera (section 6.11). It raises the elevation to a floor that
  ramps up continuously over each ring's arc, high enough that the ray
  from the orbit target passes above the ring grown by m; and it puts
  the camera on that ray at the requested distance, clamped between
  where the ray leaves the cabinet's enclosure grown by m and where it
  leaves the camera's bounds, a box in `model.json`. The two kinds of
  solid are kept clear by these two means, one each, and the schema has
  no third kind: every `box` solid lies at least m outside the bounds,
  and every `ring` is passed over. The layout conditions of section 5.7,
  which the viewer's tests check, keep the bounds inside the room and at
  least m from every box, and keep the clamp's interval from being empty.
  Every step is continuous in the state: the floor is piecewise linear in
  the azimuth, and the distances at which a ray leaves a box it starts in
  vary continuously with its direction. The near plane's distance is
  derived from m, the field of view and the aspect, so it cannot reach
  past m. Boxes are axis-aligned and rings are centred on the cabinet's
  vertical axis, both by the schema, which has no rotation and no ring
  centre, so every quantity has a closed form.
- *What would break it.* A solid of a third kind (the page refuses an
  unknown kind), a box moved inside the bounds, bounds that reach past a
  wall, an elevation range that lets a ray leave the cabinet through its
  base, a ring outside the floor formula's domain (section 5.7,
  condition 5), a floor computed from fewer than all the rings, or a
  fixed near plane larger than m.
- *How it is checked.* The layout test (section 11.5) checks the
  conditions of section 5.7 on the table as built and shows each one
  bite. The camera test (section 11.5) runs `placeCamera()` itself under
  JavaScriptCore over a grid of directions and zooms and at both sides
  of every azimuth where the floor changes slope, arcs crossing 0°
  included, and checks each position against distances computed without
  the clamp, and each small step of the controls against a bound on the
  camera's motion derived from the algorithm. The manual
  check of section 11.7 drives the camera into every wall, the floor, the
  DataVault and the cabinet.

## 5. Data model

### 5.1 The lights' state

The lights model keeps three things: per light, its latch and its lit
cycles before the section's last strobe; and the cycle of that strobe.
Every light of a section is strobed in the same step, so that cycle is
one value per section, but the model stores it once per block of 64
chips, the 1,024 processors that are the unit of a range
(`design-array.md` §6.1). Each block is then written only by the range
that holds it, on every path, so no two shards write one location; every
block of a section holds the same value, because a strobe acts on every
range of its section in one step and a stop discards the whole step.

```c
/*
 * The lights of one 1,024-processor block: 64 chips, one light each, bit
 * i for the block's chip i. latched_at is the cycle of the section's last
 * strobe, the same in every block of the section. Bits beyond the
 * machine's last chip are 0.
 */
typedef struct array_light_block {
	uint64_t	latch;		/* bit i: chip i's light is lit */
	uint64_t	latched_at;	/* below 2^63 */
} array_light_block_t;

/*
 * The lights' state. lit_before[c] counts the cycles before the
 * section's last strobe in which chip c's latch held "lit"; the total at
 * a later cycle is derived when read (section 6.2). The next_ arrays hold
 * a step's results until commit; discard drops them.
 */
typedef struct array_lights {
	array_light_block_t	*block;			/* blocks entries */
	uint64_t		*lit_before;		/* chips entries */
	array_light_block_t	*next_block;
	uint64_t		*next_lit_before;
	uint32_t		 blocks;
	uint32_t		 chips;
} array_lights_t;
```

At power-up every latch is dark (reading L5), every `lit_before` is 0 and
every `latched_at` is 0. The arrays are allocated and charged to the
machine's budget when the array is created; at 65,536 processors they take
4,096 × 8 bytes for the totals and 64 × 16 bytes for the blocks, doubled
for the staged copies, 66 KiB, plus the step's light inputs, 24 bytes per
block, 1.5 KiB (section 6.1).

**Canonical state.** The lights' state is canonical array state
(`design-array.md` §7.8). Its three fields carry the item table's
`canonical` flag, and the one walk of the canonical state is derived
from that flag, not from a list of fields, so state digests, the engine
comparisons, the `init` lines of traces and snapshots visit them with no
mechanism of their own; restore and test-program `init` and `expect`
lines reach them by name through the same tables:

| Item kind | Field | Width | Indices | Restore accepts |
|---|---|---|---|---|
| `CM2_ARRAY_ITEM_CHIP` | `light-latch` | 1 | chip | 0 (dark) or 1 (lit) |
| `CM2_ARRAY_ITEM_CHIP` | `light-lit-before` | 63 | chip | any value below 2^63 |
| `CM2_ARRAY_ITEM_SECTION` | `light-latched-at` | 63 | section | any value below 2^63; written to every block of the section |

Each of these elements restores alone, so its restore may come anywhere
among the others (`design-array.md` §7.1). No restore checks one of them
against another element, such as `light-latched-at` against the cycle
count: the reads are defined on every combination (section 6.2), so
restore needs no cross-element rule. A snapshot omits the elements that
hold 0, the lights' power-up value, as it omits zero memory words
(`design-snapshot.md` §5.4).

The items are observation-only (design §1.2): the inference record never
names them, the strict switch never stops on them, they take part in
every comparison of canonical state, and `cm2_array_read()` refuses
them; the restricted `cm2_array_read_observation()` serves them to
snapshots, test programs and traces (P1). They live in the item tables,
unlike the parts' states, because they are small, fixed by this design
and the same in every build (`design-array.md` §7.2).

### 5.2 Readings

Every choice the lights rest on is listed here, once, with the manual's
label; its evidence follows the table. The machine readings (L) decide
the lights' state; the display readings (D) decide only the picture.
None is an entry of the inference registry, because the lights are
observation-only (design §1.2, D7). Each is labelled in the comment of
the one function or table that implements it, and `model.json` lists
every reading that is not wholly established (section 5.5).

| # | Reading | Choice | Label |
|---|---|---|---|
| L1 | `light-capture` | a strobe latches the value its own STORE latches into the Global-latch | inference |
| L2 | `light-lit` | in a STORE, a light is lit when its chip's Led-Enable bit is set and no processor of the chip has condition and carry both 1; Global-Enable does not gate it. In a ROUTE, it is lit when Led-Enable is set and the OR of the chip's message-present latches is 1 | conflicting: the condition term; the rest of the STORE rule established; Global-Enable an inference; ROUTE unknown |
| L3 | `light-undriven` | with Led-Enable clear, or in a cycle that is neither a STORE nor a ROUTE, the latch takes "dark" | unknown |
| L4 | `light-strobe-section` | each sequencer's strobe latches its own section's lights | established; the latch per chip an inference |
| L5 | `light-power-up` | every latch powers up dark | unknown |
| L6 | `status-lamps` | on the Status panel, the lamp above sequencer x's switch is lit while the machine has sequencer x, and the lamp behind sequencer x's tile while x runs: its run state is RUNNING, RUN set and neither RESET nor a breakpoint holding it; the letters α, β, γ and δ mark sequencers 0, 1, 2 and 3 | the switch lamps from the project owner's account of a CM-1; on a CM-2 they, the tile lamps, what running means and the letters' order inferences |
| D1 | `duty-cycles` | a frame weighs every cycle alike, so a cycle of 14 ticks counts as much as one of 4 | display choice |
| D2 | `brightness` | a light at duty d emits d of its full radiance, in linear light, before the camera's response; the glow, a linear blur of the lights alone as seen through their window, grows in the same proportion; the tone curve keeps the light's hue | display choice on an inference |
| D3 | `cabinet-geometry` | the cabinet, its faces, slots and strips as section 5.6's table gives them | established, with the parts the notes name as inference, unknown and conflicting |
| D4 | `chip-to-light` | physical chip m shows in the subcube that bits 11-9 of m name, on the strip of slot CMb where b is bits 8-5, at position bits 4-0 of the strip, with the order along the strip, the subcube for each value of bits 11-9 and the mirroring of rear faces set by knobs | inference; the knobs unknown |
| D5 | `partial-machine` | the positions of chips outside the machine are dark; the CM-200 shows as the CM-2; a machine of 8,192 processors shows in the CM-2's cabinet | inference; the 8K cabinet a display choice |
| D6 | `cabinet-exterior` | eight subcube boxes with gaps between them, a band of zigzag fins and channels of slats, both over perforated mesh, recessed in the gaps, a recessed plinth, the Status panel and the emergency stop in the front channel; black lacquer panels, doors whose outer face is a satin black-tinted window edge to edge in a thin bezel, the lights behind it, dark red where lit from inside; gratings on the tops | the shapes and colours inferences from photographs, some of a CM-1, each detail's CM-2 status in its table, and the doors' bezel from the project owner's account; every dimension but the enclosure an estimate; the finish and the tint's strength display choices; the window's material unknown |
| D7 | `light-look` | a lit light is a red dome 3 mm across, drawn as an emitting disc a few millimetres behind its door's window, brighter at its centre, seen through the tint with the room's blurred reflections over it; an unlit light emits nothing and so is invisible; the glow spreads its light | the dome, its small distinct core through the satin window and the invisible unlit light inferences from photographs; the size an estimate; the colour, radiance, depth behind the window, the window's tint and finish and the glow display choices |
| D8 | `room` | a machine room of the period, with a raised floor of square tiles, plain walls, and a suspended ceiling grid with fluorescent lamps; in it THIELPH's arrangement: the DataVault as a quarter ring around the cabinet's right side, a colour display on a ledge by the right wall, and the front end by the left wall; all decoration, showing nothing of the machine | display choice, the room by the project owner's choice; the floor's tiles after a photograph, their size and the ceiling general knowledge; the DataVault's shape an inference from photographs, its height estimated, its radius, depth and arc chosen for display, its tiles' colour conflicting; the front end's look after one photograph |

**L1.** The pin carries the Global-latch's output, and the latch takes
its value on the STORE [BETA p. 8], so whether a strobe in that STORE
sees its new value or the one before rests on timing BETA does not give.
The blinker places LATCH-LED in the STORE whose carries are the bit to
show, and the STORE before it offers the bit's complement, under which
the random pattern would show every chip alike (manual §11.4, "Which
STORE a light shows"; research survey §25, finding 6). The board's latch
and its edge are unknown (manual §22, question 27). The alternative is
one line of `lights_lit_word()` (section 6.1).

**L2.** LED-CS carries the Global-latch's output, gated by Led-Enable
[BETA pp. 8, 16, 29; manual §11.4], and a light is lit when every
processor holds 0 [PARIS60 p. 307; ARC61 tape 2, cm-optional
`paris/hardware/random/f6102/hodgepodge-uc.lisp`]. The condition term
of the Global-latch is conflicting: BETA's status register includes it
and its STORE text and pin table do not; the manual adopts it, with
TMC's 1991 chip test (manual §7.6). That BETA's LED table means the
logical global is an inference, and neither of its readings changes the
rule (manual §11.4). BETA names Led-Enable alone as the gate of LED-CS,
and Global-Enable as the gate of the global pin [BETA pp. 16, 28-29;
manual §7.6], hence the inference that Global-Enable does not gate the
light. In a ROUTE the pin carries the OR of MSG-P [BETA pp. 9, 29], read
here at the level BETA gives both terms; no shipped microcode strobes in
a ROUTE (manual §11.4).

**L3.** A gap this design observes: Led-Enable gates the pin's output in
STORE and ROUTE, and in READ, LOADI and RUG cycles the pin is an input
[BETA pp. 8-9, 16, 28-29; manual §11.4], but no source gives what the
board latches from a pin the chip does not drive, and the board's latch
is unknown (manual §11.4; §22, question 27). No shipped microcode
strobes outside a STORE (manual §11.4).

**L4.** One strobe per sequencer, latched on the matrix board [SEQSCH
sheets 36, 41; DEF5 pp. 8, 12], which is the processor board [TR88
p. 7]; that each board latches its 32 chips' pins on it is an inference
(manual §11.4).

**L5.** No source gives the latch at power-up; the array's state powers
up zero (`design-array.md` §16.2, `power-up-zero`).

**L6.** On the CM-1, each switch plate of the Status panel carries one
red lamp, a dome above the knob [CM1PH 2706], and the project owner's
account is that the knob turns a quarter of the machine on and its lamp
shows it on [CM1ACC]. That a CM-2's switches carry the same lamps is an
inference from THIELPH's lit points, by their places (below); a
machine in cm2 has the sequencers its configuration
names, so the switch lamps of those sequencers are lit, fixed for the
run. That a lamp behind each tile shows whether its sequencer runs is
the owner's suggestion, an inference [CM1ACC]. THIELPH, a CM-2 in TMC's
studio, shows eight places of a lamp in two blocks of 2 x 2, rows a
tile's pitch apart within a block, seven lit and the top left tile's
dark, which fits four switch lamps of a full machine and three tile
lamps of the sequencers it ran (research survey §60, finding 15). The
CM-1's tiles show no lamp while it stands unpowered [CM1PH 2705], so
the tile lamp sits behind a translucent tile and is unseen while dark
(an inference). Running is the core's own run state RUNNING, which the
machine derives from UCSR0 (`cm2_seq_run_state_t`): microcode started
and neither halted, held in reset nor held at a breakpoint;
`running_sequencers()` in `src/core/inspect.c` is the one place that
reads it for the lights. A tile lamp lit while its sequencer is
attached to a front end, or while it belongs to a gang, would be the
alternatives; no source decides between them. The letters' order, α
for sequencer 0, β, γ and δ for 1 to 3, follows the Greek alphabet, an
inference; the panel marks α, δ, β and γ at the top left, top right,
bottom left and bottom right [CM1PH 2705].

**D1.** The array numbers cycles, not ticks, and the cost model owns time
(design §4.2, §11.3); a cycle lasts 4 to 14 ticks (manual §9.1). D1
errs only where a light's value correlates with cycle length within a
frame, and then by at most the ratio of the longest to the shortest
cycle, 14 to 4. Weighting by modeled time would need the cost model
inside the array side, which design §4.2 keeps out.

**D2.** Each light is on or off (manual §11.4, "Appearance", an
inference). A light that changes faster than the eye resolves looks as
bright as its average over time, the Talbot-Plateau law of
psychophysics, cited from general knowledge and not checked against a
primary source here. The reading fixes the light's radiance in the scene,
which is what a camera or an eye receives. What the screen shows passes
through the camera's response: the glow, a linear blur of the lights
added to the picture, keeps the proportion; the tone curve and the
display do not, as a photograph of the real machine would not (section
6.11). The glow is linear because the bloom pass is fed the lights'
radiance unchanged, with no threshold; a threshold would give the glow a
duty below which it vanishes, though it would stay monotone. The tone
curve
divides each colour by one plus its largest channel, so it keeps the
ratio of the channels: a lit core stays the LED's red however bright it
is, as in the colour photographs, where lit cores show red, not white
(manual §11.4, "Appearance"). AgX and three.js's neutral curve, which
fade bright colours toward white, would draw a core of the page's
radiance almost white (section 6.11).

**D3.** Sources: CMSPEC91 pp. 1-2; TR88 p. 7; THIEL94 p. 15; HUDSONPH
32907926133, 32878843504, 33337079670; manual §11.4 and Appendix A.
Established: the enclosure of 56 × 56 × 62 inches; eight subcubes, two
by two by two; twenty slots on a face, in the order one photographed
machine shows; housings at 0.5 inch, each with two LED places about
5 mm apart, both filled in the top 11; 32 chip lights to a strip.
Inferences: the order of the enclosure's dimensions; one face per
subcube, the front subcubes' on the front; 32 housings to a strip, the
lower LED of each a chip's light; the horizontal pitch of about 20 mm,
against HUDSON's 1 inch (conflicting). Unknown: what the 11 upper LEDs
show. Conflicting: MoMA's record gives 62 × 58 × 57 inches [MOMA], a
second-hand figure whose 62 agrees with CMSPEC91's height and whose
width and depth may include the doors' overhang; the table keeps
CMSPEC91's. The Computer History Museum calls the machine "the five-foot
cube" [CHMPH], which agrees with both. Estimates measured on THIELPH
and MIMMSPH (manual §11.4, "Appearance"): the lights' grid spans 0.56 to
0.61 of a door's width, as the table's 0.38 m does on a 0.6525 m door,
and sits about 0.055 m off the door's centre toward the channel between
the columns, which the table takes as `grid_offset`; it spans 0.63 of
the door's height, a row pitch near 13.6 mm, conflicting with the
board's 0.5 inch, which the table keeps (0.40 m, 0.60 of the door).

**D4.** Light m shows processors 16m to 16m + 15 [PARIS60 p. 307], which
are chip m in chip-select order: a processor's self-address is its
chip's position times 16 plus its place on the chip (manual §7.1,
§16.4), and the random pattern's choice of processor 0 agrees [ARC61
tape 2, cm-optional `paris/hardware/random/f6102/hodgepodge.lisp`].
Bits 8:5 pick the board and bits 4:0 the chip on it, as the sequencer
board drives them (manual §5.8), and the bits above 8 the subcube
[THIEL94 p. 15]. The order along a strip, which backplane fills which
subcube and whether the rear faces are mirrored are unknown (manual
§11.4; §22, question 27). A lead: SGIPH IHBKZJy shows the cage of an
upper right subcube, of a face it does not identify, with its slots
labelled CM15 to CM8 from left to right, the reverse of HUDSONPH
32907926133's order; it fits mirrored rear faces, or an order that
differs by subcube, and settles neither. How ganged sections number their chips rests
on the machine's placement, section x of S starting at physical chip
x·P/(16S) for P processors, an inference `design-partitions.md` §6.9
draws from `chip-select-decode`.

**D5.** The 16K, 32K and 64K machines share one enclosure [CMSPEC91
p. 2]; the CM-200 runs the same display microcode [ARC611
`microcode-cm200/paris-ucode.cs`] (manual §11.4). That a 16K or 32K
machine leaves subcubes dark in that enclosure is the manual's inference
(manual §11.4); no photograph of a partly filled CM-2 has been found.
From outside, with the doors shut, a position whose board is absent and
a light that is unlit look alike, since an unlit LED is invisible behind
the window (reading D7), so the page draws neither, and `model.json`
lists only the machine's lights. Every machine from 8,192 to 65,536
processors places its 512 to 4,096 lights through the one layout
function, on the full cabinet's grid, and the rest of the grid's 4,096
positions are dark; with the section tint on, the machine's unlit lights
glow faintly in their section's color and the dark positions stay dark,
which shows the machine's extent. A machine of 8,192 processors, the
size TMC sold as the CM-2a in a smaller cabinet of its own [TS90 p. 12;
manual §11.4], shows in the CM-2's cabinet with one subcube's face lit,
a display choice: cm2's configuration names it a `cm-2`, and the
CM-2a's own arrangement of lights is unknown.

**D6.** The cabinet's appearance is the manual's (manual §11.4,
"Appearance"; the measurements in the research record
`historical/notes/front-panel-appearance-2026-10-28.md`). It is a large
cube of eight smaller cubes, black [THIEL94 p. 15]; ZKM's page calls the
case matte black, a description rather than a witness [ZKM]. The
photographs of several machines [THIELPH; SGIPH; CHMPH -02; MIMMSPH;
ICMPH; HUDSONPH] agree on the rest: the subcubes stand apart; the gaps
between them hold recessed bands, the horizontal one of zigzag fins, the
vertical channels of slats, both over perforated mesh; the cabinet
stands on a recessed plinth; each door is a slab that slides aside and
stands proud of the bands, its outer face a dark, translucent window,
dark red from inside; the tops are gratings; and the front channel
holds, in the upper level, the Status panel and below it the emergency
stop. No lettering shows on any door. The project owner's photographs
of a CM-1 at the Computer History Museum [CM1PH] show these parts
close up, and the details they add are drawn where a CM-2
photograph confirms them and carried over as inferences where none
shows them; where the two machines differ the CM-2's value is kept
(research survey §60). Drawn as confirmed on a CM-2: the Status panel's
layout, a 2 x 2 block of tiles, a blank plate and a 2 x 2 block of
rotary switches with bar knobs [CM1PH 2705; ICMPH]; the emergency
stop's place [THIELBW; THIELPH; ICMPH]; the
band's fins, whose edges zigzag
seen from aside [ICMPH; SGIPH IHBKZJy]; the channels' slats, the bars at
their segments' joints, their stop about 0.09 m below the tops and the
vented sides above them [SGIPH IHBKZJy; ICMPH; MIMMSPH]; and the tops'
gratings [MIMMSPH; THIELBW]. From the project owner's account, not the
photographs: the doors' glass runs edge to edge in a bezel of about
1/32 to 1/16 inch [CM2ACC; research survey §60, finding 16]; the locks,
on each door's side face toward the channel, are left out at the
owner's choice. Carried over
from the CM-1 as inferences: the panel's heading, "Status", and its
letters, α, δ, β and γ on the tiles and the same on the switches,
which ICMPH does not resolve [CM1PH 2705]; the lamp above each
switch's knob, which THIELPH's lit points fit by their places but do
not resolve [CM1PH 2706; THIELPH]; the stop's brushed-metal
bezel and its marking, EMERGENCY STOP SHUTDOWN [CM1PH 2708], and the fins' shape, each
perpendicular to the face with its front edge slanting in depth, which
the way the zigzag grows with the angle of view implies [CM1PH 2712,
2715, 2716]. The Status panel's eight lamps, one above each switch and one
behind each tile, are lights of the machine, reading L6. Not drawn at
all: the CM-1's heat sink at the
top of the channel, which no CM-2 photograph shows, and the small red
lamps seen behind the band's mesh, of unknown purpose. The panels show
soft, broad highlights in MIMMSPH and look glossy in THIELPH's light;
the table takes black lacquer, a near-black base whose own specular
reflection is nil under a clear coat that alone reflects the room, a
display choice: the lamps' highlights lie on a black that stays black.
The window's face is satin, frosted-looking: every CM-2 and CM-1
photograph shows the room and its lamps on it only as broad, soft
glows, while the edges show crisp highlights [ICMPH; MIMMSPH; HUDSONPH
33337090920; CM1PH 2711, 2716], and the project owner saw it "almost
like frosted glass" [CM1OBS]. Its material is unknown: MoMA's record
calls it plexiglass [MOMA], second-hand and named by no other source. It
is drawn as a black-tinted sheet, neutral in hue so that a lit light
keeps its red, rough enough that its reflections blur, with the lights
a few millimetres behind its outer face; its roughness, how much light
it passes and how far behind it the lenses stand are display choices,
since no source gives them. The sizes are estimates measured on
photographs: a plinth about 0.13 m tall and set back about 0.1 m, a band
about 0.11 m and a channel about 0.12 m wide, doors about 0.65 m wide
and 0.67 m tall, and the Status panel about 0.13 m tall (manual §11.4;
research survey §53), the details' sizes on the CM-1 or on MIMMSPH
(research survey §60); the doors' bezel, about 1/32 to 1/16 inch, is
the project owner's estimate, and the doors' locks are left out at the
owner's choice (finding 16). The lights' grid sits about 0.055 m off its
door's centre toward the channel between the columns, in THIELPH and
MIMMSPH alike.

**D7.** The LEDs are round, domed, red-tinted, diffused lenses in black
housings on the board edges, about 3 mm across, an estimate measured on
a photograph (manual §11.4, "Appearance") [HUDSONPH 32878843504; CHMPH
-03]. With the door shut, unlit LEDs do not show, and lit ones glow red
through the window as soft blobs about one housing pitch across, which
merge along a strip; their centres are saturated red in THIELPH and
MIMMSPH, pinkish red in ICMPH, and white in none [THIELPH; MIMMSPH;
ICMPH; CMSPEC91 p. 1]. The light passes the dark window while the room's
light, reflected from the dark interior, does not, an inference from the
photographs: the page draws the window as a tinted sheet that passes a
share of the light behind it and reflects the room, so a lit light shows
through it and an unlit one, like the interior, stays dark. Through the
satin window a lit light keeps a small, distinct core inside a halo
about a pitch across at half its height [ICMPH; THIELBW]; no photograph
shows the window spreading it further (research survey §60), so the
window's finish leaves the lights' look alone: its roughness blurs what
it reflects, not what passes through it. No
source gives the LED part, its current or its radiance (manual §11.4),
nor how much light the window passes or how far behind it the lenses
stand.
The colour, the radiance, the window's transmittance, the lenses' depth
behind it and the glow are display choices, tuned against the
photographs (section 6.11).

**D8.** The project owner chose the room: a machine room of the
period, with a raised floor of tiles, a suspended ceiling grid and
fluorescent light, holding the arrangement of THIELPH. No photograph of
a CM-2 in a machine room of its time is in `historical/` (research
record `front-panel-appearance-2026-10-28.md`), so the room's look rests
on one modern photograph and on general knowledge. SGIPH a2yFC0S shows
an opened CM-2 standing on a raised floor of square, near-white tiles
with dark seams, under an exposed ceiling with strip lights (manual
§11.4, "Appearance"). The 2-foot (0.6096 m) floor
panel, and the suspended ceiling's grid of 2-by-4-foot panels with lamps
the size of one panel, are the usual sizes, from general knowledge and
not checked against a source. THIELPH gives the arrangement: the CM-2
at three-quarter view, a curved DataVault sweeping around its right
side, its concave face tiled in light grey with black ends and top, and
a colour monitor on a ledge behind it to the right. The DataVault is a
curved cabinet about three quarters of the cube's height, holding 42
drives and a controller (manual §11.2; TS90 p. 97); its height is
estimated at 1.13 m on THIELPH and 1.19 m on MIMMSPH (conflicting), and
the table takes 1.10 m, within THIELPH's estimate, since the room
follows THIELPH. Its radius, depth and arc are display choices: no
photograph gives them. MIMMSPH shows its tiles near-black (conflicting),
and THIELPH's light grey may be the studio light reflected, an
inference; the owner chose light grey. A 19-inch colour monitor
belongs to the system [TR88 p. 7], and TS90's drawing places a deskside
front end and monitors beside the machine [TS90 Fig. 1 p. 6]. The front
end is a VME Sun-4 (manual §3.4), whose model in a given installation is
unknown; its look follows ICMPH, a museum's CM-2 shown with a period
workstation of beige monitors and a desktop box on a white desk, a
display choice. The room's sizes, colours and lamps are display
choices.

The machine readings keep the lights' state at the level the sources
settle: the latch stores whether the light is lit, which PARIS60 and the
1991 microcode agree on, and no electrical polarity enters the model.
The page offers no polarity switch, by the project owner's decision: it
would only draw a machine the evidence contradicts (section 15.9).

### 5.3 Inspection

An observer holds an inspection handle, never the machine:

```c
/*
 * A handle on a machine, valid during one observer call. Its functions
 * drain the array's bundle queue through the one draining accessor and
 * read; none changes a result (design D3), and nothing else can be done
 * with it.
 */
typedef struct cm2_inspection cm2_inspection_t;

/* One light at a sample's cycle. */
typedef struct cm2_light_reading {
	uint64_t	lit_cycles;	/* cycles u < cycle with latch lit */
	bool		lit;		/* the latch at the sample's cycle */
} cm2_light_reading_t;

/*
 * The lights of the machine at one cycle, and which of its sequencers
 * run then. The caller owns lights[].
 */
typedef struct cm2_lights_sample {
	/* Every bundle before this cycle has executed. */
	uint64_t		 cycle;
	uint64_t		 time_ns;	/* modeled time at the sample */
	uint32_t		 count;		/* one entry per chip */
	cm2_light_reading_t	*lights;
	/* Bit x: sequencer x's run state is CM2_SEQ_RUN_RUNNING. */
	uint32_t		 running;
} cm2_lights_sample_t;
```

`cm2_light_reading_t` is declared in `include/cm2/array.h`, beside
`cm2_array_read_lights()` (section 7.1), and `inspect.h` includes it.
Section 7.2 gives the functions and their contracts.

### 5.4 The channel

The channel is a byte stream of messages on an `AF_UNIX`, `SOCK_STREAM`
socket pair, written only by the panel and read only by the viewer. Every
integer is little-endian and unsigned. One function encodes each message
field by field into the outbox; no structure is written as bytes, so the
layout depends on neither padding nor host byte order.

**Header**, 16 bytes, before every payload:

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 4 | `magic` | the bytes `C`, `M`, `2`, `P` |
| 4 | 2 | `version` | 3 |
| 6 | 2 | `type` | 1 HELLO, 2 FRAME, 3 STATE, 4 CATALOGUE, 5 STATS, 6 MICROCODE, 7 RGB-TILE |
| 8 | 4 | `length` | the payload's size, exactly as the type requires |
| 12 | 4 | `sequence` | 0 for HELLO, then one more for each message written, modulo 2^32 |

**HELLO**, 1,184 bytes, first and only once:

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 16 | `model` | the configuration's `model` value, NUL-padded, matching `[a-z0-9-]{1,15}` |
| 16 | 16 | `chip` | the configuration's `chip` value, the same rule |
| 32 | 4 | `processors` | a value the configuration accepts, at most 65,536 |
| 36 | 4 | `sequencers` | 1, 2 or 4 |
| 40 | 4 | `first_chip` | 0: the machine's array starts at physical chip 0 (`design-partitions.md` §5.1) |
| 44 | 4 | `lights` | `processors / 16`, 512 to 4,096 |
| 48 | 4 | `lights_per_section` | `lights / sequencers` |
| 52 | 4 | `clock_hz` | the configuration's `clock-hz` |
| 56 | 4 | `memory_bits` | the configuration's `memory-bits` |
| 60 | 4 | `frame_period_ns` | 16,666,667 |
| 64 | 4 | `flags` | bit 0: the run is paced; bit 1: the machine has a framebuffer, its configuration's `io` naming one (`design-framebuffer.md` §5.1); bit 2: a symbol file was given with `-y`; bit 3: that file is in the known-file table, only with bit 2; other bits 0 |
| 68 | 32 | `configuration_sha256` | the configuration hash: the SHA-256 of the configuration's canonical text (design §1.3; `design-snapshot.md` §5.7), as recordings and snapshots name it |
| 100 | 4 | reserved | 0 |
| 104 | 16 | `title` | the model as prose names it, `cm2_model_display_name()`, NUL-padded, matching `[A-Za-z0-9-]{1,15}` |
| 120 | 32 | `symbols_sha256` | the SHA-256 of the symbol file's bytes with `flags` bit 2, zero without it |
| 152 | 1,024 | `configuration` | the configuration's canonical text (`include/cm2/config.h`, `cm2_config_format()`), 1 to 1,023 bytes, then zero bytes to the field's end, the field recordings and snapshots carry |
| 1,176 | 8 | reserved | 0 |

The configuration hash identifies the machine without naming a path, and
the text gives every key the page shows (`design-panel-page.md` §6.1).
The viewer checks only that the text is printable ASCII and line feeds,
and passes it on as lines of a key, one space and a value. HELLO carries
no token: the viewer draws its own (section 6.8), so no secret passes
through `cm2-emu`.

**CATALOGUE**, 8 + 72 × `entries` bytes, once, directly after HELLO: the
statistics the STATS samples carry (`design-panel-page.md` §5.2):

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 4 | `entries` | 1 to 48, and the length is 8 + 72 × `entries` |
| 4 | 4 | `values` | the sum over entries of 1, or of HELLO's `sequencers` for an entry scoped per sequencer |
| 8 | 72 × `entries` | entry[] | as below, in catalogue order |

Each entry:

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 24 | `name` | NUL-padded, matching `[a-z0-9-]{1,23}`, no two entries alike |
| 24 | 32 | `title` | NUL-padded printable ASCII, 1 to 31 bytes |
| 56 | 1 | `unit` | 1 count, 2 cycles, 3 words, 4 bytes, 5 state |
| 57 | 1 | `kind` | 1 total, 2 level; a state is a level |
| 58 | 1 | `origin` | 1 machine, 2 counted by cm2, 3 emulator |
| 59 | 1 | `group` | 1 sequencer, 2 activity, 3 emulator, 4 evidence |
| 60 | 1 | `scope` | 0 one value, 1 one value per sequencer |
| 61 | 3 | reserved | 0 |
| 64 | 8 | `full_scale` | a level's full scale, 1 to 2^32 − 1, or 0 for none; 0 for a total and for a state |

**STATS**, 32 + 8 × `values` bytes, at most four a second
(section 6.3), the last one at the run's end a message that must arrive:

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `host_ns` | the nanoseconds of the panel's monotonic clock, `cm2_host_monotonic_ns()`, since `panel_open()`, at the statistics sample; one more than the previous STATS's where the clock has not passed it, so above the previous STATS's |
| 8 | 8 | `time_ns` | modeled time at the sample |
| 16 | 8 | `cycle` | the array's cycle at the sample, below 2^63 |
| 24 | 4 | `values` | CATALOGUE's `values` |
| 28 | 4 | `dropped` | STATS and MICROCODE messages dropped since the run began, saturating at 2^32 − 1 |
| 32 | 8 × `values` | `value[]` | in catalogue order, an entry scoped per sequencer giving one value per sequencer in order; a level with a full scale at most that; a state a run state (below) |

**Run states.** A run state, in STATS and in MICROCODE, is a core's run
state as `cm2_seq_run_state_t` numbers it (`include/cm2/machine.h`): 0
reset, 1 halted, 2 running, 3 held; the viewer and the page show it as
that word.

**MICROCODE**, 3,480 bytes, one per sequencer at each statistics
sample, after the STATS: a glimpse of the sequencer's micro-address
register, the stored word there and its latest macroinstructions
(`design-panel-page.md` §§6.4, 6.5). A MICROCODE stands alone: it
carries its own modeled time, and the outbox may drop it or its STATS
without the other (section 6.3):

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `time_ns` | modeled time at the glimpse |
| 8 | 4 | `sequencer` | below HELLO's `sequencers` |
| 12 | 4 | `state` | a run state |
| 16 | 4 | `address` | bits 15:0 of the sequencer's micro-address register, the store address of the word the glimpse describes, below 65,536; the bank bits 17:16 select no word and are not sent (`design-panel-page.md` §6.4) |
| 20 | 4 | `flags` | bit 0 identified: the store is identified and unwritten since; bit 1 known: the known-contents table holds it, only with bit 0; bit 2 other layout: a known layout the configured FPUs contradict, only with bit 1; bit 3 named: `routine` holds a name; bit 4 other build: the symbol file is a known file of another build than the image, so the names may not match, only with bit 1 and HELLO's flags bit 3; other bits 0 |
| 24 | 32 | `digest` | the store's SHA-256 with bit 0, zero without |
| 56 | 32 | `image` | the known image's SHA-256 with bit 1, zero without |
| 88 | 4 | `version` | the image's microcode version with bit 1, 0 without |
| 92 | 4 | `dispatch_cycle` | the dispatch cycle, 14 to 18, with bit 1, 0 without |
| 96 | 16 | `model` | with bit 1, the configuration's name for the model the image is built for, NUL-padded `[a-z0-9-]{1,15}`; empty without |
| 112 | 16 | `layout` | `primary` or `alternate`, NUL-padded: the known image's layout with bit 1, the configured FPUs' without, the one the routine was looked up in |
| 128 | 64 | `release` | with bit 1, the known-file table's release, NUL-padded printable ASCII of 1 to 63 bytes; empty without |
| 192 | 136 | `routine` | with bit 3, the symbol file's name of the routine whose range holds `address`, 1 to 128 bytes of printable ASCII other than space and parentheses, NUL-padded; empty without |
| 328 | 2,048 | `word` | `cm2_microword_describe()` of the word at `address`, 1 to 2,047 bytes of printable ASCII, NUL-padded |
| 2,376 | 8 | `macros` | the macroinstructions the sequencer has started since the machine was built or restored |
| 2,384 | 4 | `feed` | the entries that follow which hold a macroinstruction, at most the smaller of `macros` and 8: the newest the sequencer started since its store was last identified (`design-panel-page.md` §6.5) |
| 2,388 | 4 | reserved | 0 |
| 2,392 | 136 × 8 | `entry[]` | the newest macroinstructions, newest first, entry i the one counted as number `macros` − 1 − i; each as below; the entries from `feed` on all zero |

Each feed entry:

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 4 | `code` | the macroinstruction's code, below 65,536, where `name` is empty; 0 where `name` holds a name |
| 4 | 132 | `name` | the name the symbol file gives the code, 1 to 128 bytes of printable ASCII other than space and parentheses, NUL-padded; empty where the file gives none or no file was given |

An entry carries a name or a code, never both, and none of cm2's tables
supplies a name (`design-panel-page.md` invariant S4).

**FRAME**, 32 + `lights` bytes:

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 8 | `cycle` | the sample's cycle, below 2^63 |
| 8 | 8 | `cycles` | the cycles the frame covers: 1 to 2^56 − 1, or 0 in a held frame |
| 16 | 8 | `time_ns` | modeled time at the sample |
| 24 | 4 | `flags` | bit 0: held, the latches over no cycles, at the run's end or when the running sequencers change while no cycle passes (sections 6.3, 6.5); bit 1 + x: sequencer x runs, the sample's `running` (reading L6), for x below `sequencers` only; other bits 0 |
| 28 | 4 | `dropped` | frames dropped since the run began, saturating at 2^32 − 1 |
| 32 | `lights` | `duty[]` | per light, 0 to 255: the lit share of the frame's cycles, or, in a held frame, 255 for a lit latch and 0 for a dark one |

**STATE**, 72 bytes:

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 4 | `state` | 1 running, 2 stopped (a modeled stop), 3 ended (any other end) |
| 4 | 4 | reserved | 0 |
| 8 | 64 | `reason` | NUL-padded, matching `[a-z0-9-]{0,63}`: the stop reason's name from cm2's own table, or the END reason of `design-frontend.md` §5.5; empty while running |

**RGB-TILE**, 8 + 3,072 = 3,080 bytes, 3,096 with the header: one tile
of the framebuffer's picture, a square of 32 × 32 pixels that changed
(section 6.3), sent only on a machine with a framebuffer:

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 2 | `width` | the picture's width: 1,280 or 640 |
| 2 | 2 | `height` | 1,024 with width 1,280, 512 with 640 |
| 4 | 2 | `x` | the tile's first column, a multiple of 32 below `width` |
| 6 | 2 | `y` | the tile's first row, a multiple of 32 below `height` |
| 8 | 3,072 | `pixels` | 32 rows of 32 pixels, top to bottom, each pixel's red, green and blue bytes |

The two sizes are the framebuffer's monitor modes, high resolution and
NTSC (`design-framebuffer.md` §7.4), and both divide into whole tiles.

The largest message is 16 + 32 + 4,096 = 4,144 bytes, a FRAME at 4,096
lights; the others are smaller: HELLO 1,200 bytes with its header, a
CATALOGUE at most 16 + 8 + 72 × 48 = 3,480, a STATS at most 16 + 32 +
8 × 192 = 1,584, a MICROCODE 3,496 and an RGB-TILE 3,096. Every value in
a message comes from cm2's configuration, its tables or its counters,
except guest data and the user's names: a FRAME's duties and running
bits; an RGB-TILE's pixels, which the guest draws; a MICROCODE's
address, the word its description renders and its feed's codes, which
the guest's microcode loads, all numbers; and a MICROCODE's routine and
macroinstruction names, from the user's own symbol file. A description
is text, but `cm2_microword_describe()` composes it from cm2's own field
and mnemonic tables and the word's numbers. So the viewer and the page
use duties, running bits, addresses, codes and values only as numbers
and pixels only as colours, and no guest string reaches the viewer or
the page.

The viewer validates every message before it uses any field: the magic,
the version, a known type, a `length` of at most 4,128 bytes (checked
before the payload is read, so no message can make it buffer more than
4,144 bytes), the sequence, HELLO first and once, an RGB-TILE only after
a HELLO with `flags` bit 1 set, and for HELLO, FRAME, STATE and RGB-TILE
the exact length, every rule in the tables above and reserved bytes
zero, except HELLO's reserved bytes and its symbol file's hash and
flags bit 3 without bit 2, which mean nothing to the page and which
only cm2's encoder, under its own tests, could get wrong. Any such
violation is a bug in cm2; the viewer logs one line naming the
message's sequence number and the field, and exits with status 1
(section 9). The statistics never end the viewer: a CATALOGUE anywhere
but directly after HELLO (so a second one among them), a STATS before
the CATALOGUE, a CATALOGUE whose entry count, length or value count is
wrong or one of whose entries has a name, title or code outside its
table, a STATS whose value count or length is not the CATALOGUE's, and
a MICROCODE that breaks its table's rules are each ignored with one
line in `panel.log`. The viewer takes a CATALOGUE's full scales and
reserved bytes and a STATS's clocks and values as they come: a wrong
one costs at most a wrong number on the page. A run whose CATALOGUE was ignored has no statistics: its
`model.json` lists none, and each of its STATS is ignored as coming
before the CATALOGUE. A MICROCODE needs no STATS or
CATALOGUE before it. End of file between messages, after HELLO, ends the
viewer normally. End of file before HELLO means `cm2-emu` ended before
it wrote HELLO, and the viewer exits with status 1 and the line `channel
ended before HELLO`; end of file inside a message means `cm2-emu` gave
up on flushing it or was killed (section 6.5), and the viewer exits with
status 1 and the line `channel ended inside a message`.

### 5.5 The model description

The viewer builds one JSON document from HELLO, its geometry table and
its room table before it reports its URL, and serves it as
`model.json`. The machine's part comes from HELLO, the cabinet's from
`layout.rb` (section 5.6) and the room's from `scene.rb` (section 5.7):

```json
{
  "format": "cm2-panel-model 6",
  "machine": { "model": "cm-2", "title": "CM-2", "processors": 8192,
               "sequencers": 1, "first_chip": 0, "lights": 512,
               "lights_per_section": 512,
               "clock_hz": 7000000, "memory_bits": 65536,
               "chip": "beta", "configuration_sha256": "...",
               "configuration": [ [ "model", "cm-2" ],
                                  [ "clock-hz", "7000000" ], "..." ],
               "paced": true, "framebuffer": false,
               "symbols": { "given": true, "known": true,
                            "sha256": "..." },
               "frame_period_ns": 16666667 },
  "statistics": [ { "name": "ififo-level", "title": "input FIFO",
                    "unit": "words", "kind": "level",
                    "origin": "machine", "group": "sequencer",
                    "scope": "sequencer", "full_scale": 512 } ],
  "readings": [ { "name": "chip-to-light", "label": "inference",
                  "statement": "..." } ],
  "knobs": { "strip_order": "top-first", "rear_mirrored": false,
             "subcube_position": [ ... ] },
  "cabinet": {
    "enclosure": { "min": [-0.711, 0, -0.711], "max": [0.711, 1.575, 0.711] },
    "materials": {
      "panel":  { "color": "#060607", "roughness": 0.5, "metalness": 0,
                  "clearcoat": 1.0, "clearcoat_roughness": 0.1,
                  "base_specular": 0 },
      "window": { "color": "#050505", "roughness": 0.45, "metalness": 0,
                  "transmittance": 0.2 },
      "interior": { "color": "#0a0a0b", "roughness": 0.8, "metalness": 0 },
      "mesh":   { "color": "#141416", "roughness": 0.6, "metalness": 0.3,
                  "pattern": { "kind": "dots", "pitch_m": 0.0045,
                               "diameter_m": 0.0032,
                               "color": "#030304" } }
    },
    "parts": [
      { "name": "subcube front lower left", "kind": "box",
        "min": [-0.711, 0.127, 0.0585], "max": [-0.0585, 0.796, 0.7065],
        "material": "panel", "face_materials": { "+z": "interior" } },
      { "name": "window front lower left", "kind": "box",
        "min": [-0.711, 0.127, 0.7065], "max": [-0.0585, 0.796, 0.7105],
        "material": "panel", "face_materials": { "+z": "window" } },
      { "name": "doors' bezels along y", "kind": "box",
        "min": [-0.711, 0.127, 0.7105], "max": [-0.7098, 0.796, 0.711],
        "material": "panel",
        "repeat": [ { "count": 2, "step": [0.6513, 0, 0] },
                    { "count": 2, "step": [0, 0.779, 0] },
                    { "count": 2, "step": [0.7695, 0, 0] },
                    { "count": 2, "step": [0, 0, -1.4215] } ] },
      { "name": "emergency stop's marking", "kind": "label",
        "center": [0, 0.973, 0.6952], "facing": "+z",
        "size_m": [0.02024, 0.02024], "material": "button",
        "lines": [ { "text": "EMERGENCY", "color": "#e8e8e8",
                     "height_m": 0.0028, "font": "serif",
                     "weight": "bold" }, "..." ] }
    ]
  },
  "faces": [ { "subcube": 0, "side": "front",
               "center": [-0.32975, 0.4615, 0.7075],
               "right": [1, 0, 0], "up": [0, 1, 0] } ],
  "led": { "diameter_m": 0.003, "color": "#ff2412",
           "seen_through": "window" },
  "columns_m": [ "... 20 offsets of the slots, left to right ..." ],
  "rows_m": [ "... 32 offsets of the chip lights, top to bottom ..." ],
  "lights": [ { "chip": 0, "section": 0, "face": 0, "column": 19,
                "row": 0 } ],
  "status_lamps": {
    "switches": [ { "sequencer": 0, "lit": true, "diameter_m": 0.0023,
                    "center": [-0.012, 1.2075, 0.6982] } ],
    "tiles": [ { "sequencer": 0, "diameter_m": 0.0023,
                 "center": [-0.012, 1.2645, 0.6982] } ] },
  "room": {
    "box": { "min": [-6, 0, -3.6], "max": [4.4, 2.75, 6.4],
             "floor": "floor", "walls": "wall", "ceiling": "ceiling" },
    "materials": {
      "floor": { "color": "#c9cac5", "roughness": 0.5, "metalness": 0,
                 "pattern": { "kind": "grid", "cell_m": [0.6096, 0.6096],
                              "line_m": 0.006, "color": "#2a2a2a" } },
      "dv_tiles": { "color": "#c8cbd0", "roughness": 0.55, "metalness": 0,
                    "pattern": { "kind": "grid", "cell_m": [0.2985, 0.3267],
                                 "line_m": 0.008, "color": "#303236" } } },
    "solids": [
      { "name": "DataVault", "kind": "ring",
        "inner_radius_m": 1.9, "outer_radius_m": 2.65,
        "min_y": 0.12, "max_y": 1.1, "start_deg": 15, "end_deg": 105,
        "material": "dv_body", "face_materials": { "inner": "dv_tiles" } },
      { "name": "display", "kind": "box",
        "min": [3.84, 1.25, -0.75], "max": [4.3, 1.68, -0.29],
        "material": "monitor", "face_materials": { "-x": "screen" } }
    ],
    "lamps": { "size_m": [0.6096, 1.2192], "radiance": 6,
               "color": "#eef2ff",
               "centers": [ [-4.572, -1.8288], [0.3048, 0.6096] ] },
    "ambient": 0.3,
    "shadow_light": { "position": [0.3048, 2.7, 0.6096],
                      "target": [0, 0, 0], "intensity_cd": 25,
                      "half_angle_deg": 50, "penumbra": 0.9,
                      "color": "#eef2ff" },
    "camera": { "start": { "azimuth_deg": -38, "elevation_deg": 10,
                           "distance_m": 5.2 },
                "elevation_deg": [-10, 60], "elevation_ramp_deg": 10,
                "distance_m": [0.5, 9], "fov_deg": 40, "min_hfov_deg": 48,
                "margin_m": 0.1,
                "bounds": { "min": [-5.1, 0.1, -3.5],
                            "max": [3.7, 2.65, 6.3] } }
  }
}
```

The example shows one or two entries of each list; sections 5.6 and 5.7
give the full tables. Coordinates are metres, x to the right seen from
the front, y up and z toward the front, with the floor's top, the
raised floor's, at y = 0 and the cabinet's vertical axis at x = z = 0.
Numbers are plain JSON numbers: every value is below 2^53. The fields:

- **`machine`, `readings`, `knobs`**: the machine's identity from
  HELLO, `paced` and `framebuffer` from its `flags` bits 0 and 1,
  `title` from its `title`, `configuration` the canonical text's lines
  as `[key, value]` pairs in their order, and `symbols` from its bits 2
  and 3 and `symbols_sha256` (`sha256` empty when none was given); every
  reading of section 5.2 that is not wholly established,
  with its label and a one-sentence statement; and the knob settings.
  The last two come from `layout.rb`, so they cannot drift from the
  code; they record what the picture rests on for a reader of the
  document, and the page does not show them (`design-panel-page.md`
  §6.7).
- **`statistics`**: CATALOGUE's entries in order, each field as a word:
  `unit` one of `count`, `cycles`, `words`, `bytes`, `state`; `kind`
  `total` or `level`; `origin` `machine`, `counted` or `emulator`;
  `group` `sequencer`, `activity`, `emulator` or `evidence`; `scope`
  `machine` or `sequencer`; `full_scale` a number. The `values` of a
  `stats` event follow this order (section 7.6;
  `design-panel-page.md` §5.2).
- **`faces`, `columns_m`, `rows_m`, `lights`**: `lights` lists the
  machine's chips in index order, so entry i takes duty i of every
  frame, each with its section and its position from `light_position()`;
  `faces` gives each face's centre and directions; `columns_m` and
  `rows_m` are offsets in metres from a face's top-left corner, and the
  page centres the grid on the face's centre. Positions of chips the
  machine lacks are not listed: they are dark, and a dark position draws
  nothing (reading D5).
- **`status_lamps`**: the Status panel's lamps (reading L6), four of
  each kind, entry x for sequencer x, each a disc `diameter_m` across
  centred at `center` and facing +z, a standoff in front of the surface
  it shows on. `switches[x]`, on the dome above sequencer x's knob, has
  `lit`, true when the machine has sequencer x, so it is fixed for the
  run; `tiles[x]`, on sequencer x's tile, has no `lit`: a frame lights
  it while bit x of its `running` is set. Sequencer x's squares are
  those its letter marks, `sequencer_letters[x]` of `STATUS_PANEL`.
- **`cabinet.enclosure`**: the box that holds every part, the orbit's
  target at its centre and the camera's collider.
- **`cabinet.parts`, `room.solids`**: what is drawn, of four kinds; the
  cabinet's parts use `box`, `prism` and `label`, the room's solids `box`
  and `ring`. A `box` is axis-aligned, `min` below `max` on every axis.
  A `prism` is a simple polygon, its `profile`, extruded along its `axis`
  over its `span`, `[from, to]` with from below to: the profile's points
  are in the two other coordinates, in the order of the texture axes u
  and v of a box face across the axis (z and y for axis `x`, x and z for
  `y`, x and y for `z`), and its whole surface is of its `material`. A
  `label` is a rectangle `size_m` wide and tall, centred at `center`,
  upright and facing one of `+z`, `-z`, `+x` and `-x`, on which the page
  draws `lines` of text, each a `text` in its `color` and in a `font`
  (`sans-serif` or `serif`) and `weight` (`normal` or `bold`) of the
  browser's own, `height_m` being the font's size, the lines stacked
  and centred; the rectangle is of its `material`, an opaque one without
  a pattern, whose colour fills it behind the text, so a label on a
  surface of its material shows only its text. A label stands just in
  front of the surface it marks and casts no shadow. Any part may carry
  a `repeat`, a list of rows, each a `count` and a `step`, `[dx, dy, dz]`
  in metres: the part is drawn at every sum of one multiple k × step of
  each row, k from 0 to the row's count less one, as one instanced mesh,
  so a row of fins costs one draw call. The page refuses more than 4,096
  copies of a part. A `ring` is a
  sector of an annulus around the vertical axis through x = z = 0, from
  `start_deg` to `end_deg`, measured from +z toward +x, so its points are
  at x = r sin φ, z = r cos φ; it has no centre field, so it is
  concentric with the orbit by construction, and its arc, `end_deg` −
  `start_deg`, is more than 0° and less than 180°. Angles are taken
  modulo 360°, so an arc may cross 0°. `material` names the default
  material and `face_materials` overrides it per face: `+x`, `-x`, `+y`,
  `-y`, `+z`, `-z` for a box; `inner`, `outer`, `top`, `bottom`,
  `start`, `end` for a ring. The
  cabinet's parts reach the camera through the enclosure; a `box` solid
  of the room through the camera's bounds, which it stays outside; a
  `ring` through the elevation floor it sets (section 6.11).
- **`materials`**, one table for the cabinet's parts and one for the
  room's, so a name means one thing within each: `color` (sRGB,
  `#rrggbb`), `roughness` and `metalness` (0 to 1), and optionally a
  `clearcoat` with its `clearcoat_roughness` (0 to 1), a glossy layer
  over the base as lacquer lies over paint, and with it a
  `base_specular` (0 to 1) that scales the base's own specular
  reflection under the coat; a `transmittance` (0.01 to 1, the lower
  bound keeping the lights' radiance behind a sheet within half-float
  range, section 6.11), the share of the light behind the surface that
  passes through it, which makes the material a tinted sheet (section
  6.11);
  and a `pattern`. A pattern lies on a face's two texture axes u and v, in
  metres: on a box's ±x faces u is z and v is y, on its ±y faces u is x
  and v is z, on its ±z faces u is x and v is y; on a ring's curved faces
  u is the arc length from its start and v the height above `min_y`, and
  on its top and bottom u is x and v is z. A `stripes` pattern alternates
  the base color with `color` along u or v, `period_m` apart, `color`
  taking the share `fill` of each period; a `grid` pattern draws lines
  `line_m` wide in `color` around cells `cell_m` across, `[u, v]`; a
  `dots` pattern, perforated metal, draws round dots `diameter_m` across
  in `color`, `pitch_m` apart along u in rows √3/2 pitches apart along
  v, each row shifted half a pitch. A prism's faces take u and v by
  their normals' largest component, as a box's do. The page builds no
  emissive term from a material (P11).
- **`led`**: the lens's diameter, its lit color, sRGB, and
  `seen_through`, the cabinet material with a transmittance that the
  lights are seen through, the doors' window.
- **`room.box`**: the room's box, seen from inside, and its three
  materials. **`lamps`**: the ceiling's lamps, all of one size and
  radiance: rectangles `size_m` across, `[x, z]`, centred at `centers`
  just below the ceiling and facing down, of a constant `radiance` in
  linear units times `color`. They are drawn, and they light the scene
  through its environment (section 6.11). **`ambient`**: the share of
  the room's own colors in that environment. **`shadow_light`**: the one
  spot, its intensity in candela and its cone's `half_angle_deg` from
  its axis, above 0 and below 90, the one source of shadows.
- **`room.camera`**: the start view; the elevation range, and the
  azimuth over which an elevation floor ramps up before a ring's arc;
  the range of requested distances; the vertical field of view and the
  least horizontal field, which widens the vertical one on a narrow
  canvas (section 6.11); the margin m that the camera keeps from every
  surface; and the bounds, the
  box the camera stays in (section 6.11). The orbit's target is the
  enclosure's centre.

`readings`, the materials and every solid come from the two Ruby tables,
whose comments cite their sources. The document is at most 300 KB for
4,096 lights, the bound the viewer's test checks at 65,536 processors.
Format 4, the same document without `framebuffer`, `title`,
`configuration`, `symbols` and `statistics`, measured 249,520 bytes
there and 52,216 at 8,192 (section 12.2), its cabinet 14,403 bytes of
them and its room 2,782; format 5's four members add about 6 KB, the
28 statistics' entries about 5 KB of it and the configuration's 15
pairs about 400 bytes (estimate, from the fields' lengths), and format
6's `framebuffer` 19 or 20 bytes, by count.

### 5.6 The geometry table and the layout function

The geometry and the layout live in one Ruby file, `layout.rb`, as one
frozen table keyed by model and a few functions. Every value carries its
reading and label from section 5.2, and the unknowns are parameters, so
new evidence changes a value and the layout test, nothing else. Comments
name readings by their names, as `READINGS` does:

```ruby
# The details of the exterior below are read from the project owner's
# photographs of the CM-1 at the Computer History Museum (CM1PH,
# cited by image number) and checked against the CM-2's photographs
# (research survey 60); each says on which CM-2 photograph it is
# confirmed, or that it is carried over from the CM-1 as an inference,
# and where the two differ the CM-2's value is kept. Sizes are
# estimates measured on CM1PH 2710 with a door's 0.669 m height as the
# scale, or on a close-up scaled by a part measured there, but for the
# doors' bezel, the project owner's estimate. Metres.

# A door: its window runs edge to edge, inside a bezel of width
# bezel_width on all four edges (CM2ACC; research survey 60, finding
# 16). The bezel's face is the enclosure's, the window's face
# window_step behind it, and the bezel black lacquer: display
# choices, the step so that the two faces do not coincide. The doors'
# locks, on each door's side face toward the channel, are left out at
# the owner's choice.
DOOR = {
  bezel_width: 0.0012,               # the middle of the owner's
                                     # estimate, 1/32 to 1/16 in
                                     # (0.8 to 1.6 mm)
  window_step: 0.0005
}.freeze

# The band between the levels: thin fins perpendicular to the face,
# each deep at one end and slant shallower at the other, the next fin
# the other way up, so head-on they are vertical lines and seen from
# aside a zigzag; over a perforated mesh, between rails above and
# below, with a post at each corner (CM1PH 2712, 2714, 2715, 2716; the
# zigzag confirmed on ICMPH, SGIPH IHBKZJy and iAWfH9G, the vertical
# lines head-on on MIMMSPH). That the front edges slant in depth is an
# inference from how the zigzag grows with the angle of view.
BAND_FINS = {
  pitch: 0.012,                      # estimate, MIMMSPH; CM1PH 2709
  thickness: 0.0012,                 # display choice
  depth: 0.04,                       # from the mesh, at the deep end:
                                     # most of the band's recess
                                     # (inference)
  slant: 0.012,                      # how much shallower the other
                                     # end is (estimate, CM1PH 2716)
  rail: 0.011                        # the rails' height, leaving the
                                     # fin field 0.088 m tall
                                     # (estimate, research survey 53)
}.freeze

# The channels: vertical slats across each channel's face, in front
# of a perforated mesh crossed by bars at each segment's joint,
# running through the band's level from the plinth to drop below the
# top, where the subcubes' sides show their vents (CM1PH 2709, 2710,
# 2711, 2713; the slats, bars and drop confirmed on SGIPH IHBKZJy,
# ICMPH and MIMMSPH).
SLATS = {
  count: 8,                          # on the CM-1 (CM1PH 2709, 2711)
                                     # and on CHMPH -02, whose model
                                     # is unknown; on the CM-2 an
                                     # inference
  pitch: 0.0126,                     # estimate, CM1PH 2709
  thickness: 0.0025,                 # estimate, CM1PH 2709
  depth: 0.012,                      # out of the mesh (estimate of
                                     # low confidence, CM1PH 2713)
  drop: 0.09,                        # estimate: 0.093 m on CM1PH
                                     # 2710, 0.085 m on ICMPH
  bar_pitch: 0.127,                  # the segments' height
                                     # (estimate, CHMPH -02; 0.11 to
                                     # 0.13 m on CM1PH 2711)
  bar_height: 0.008,                 # estimate, CM1PH 2711
  bar_depth: 0.005                   # out of the mesh (display
                                     # choice: behind the slats)
}.freeze

# The upper subcubes' tops: a fine square-grid grating, recess below
# the top, inside a frame frame wide (CM1PH 2718, 2719; confirmed on
# MIMMSPH and THIELBW). The recess is a display choice, the frame's
# width an estimate of low confidence.
TOP = {
  recess: 0.003,
  frame: 0.015
}.freeze

# The vents: on each upper subcube's two sides facing the channels, a
# strip of vertical slots from the channels' top up to the grating,
# which shows above the slats (CM1PH 2710, 2718, 2719; confirmed on
# MIMMSPH, ICMPH and SGIPH IHBKZJy). The strip is a film standing
# standoff out of the side (display choice).
VENTS = {
  standoff: 0.0002
}.freeze

# The Status panel in the front channel (CM1PH 2705, 2706, 2709,
# 2710): under its heading, "Status", a 2 x 2 block of raised square
# tiles marked with Greek letters, a blank plate, and a 2 x 2 block of
# plates each holding a rotary switch with a bar knob and a small
# lamp, marked with the same letters in the same places. ICMPH
# confirms the layout of tiles, plate and switches on a CM-2 but
# resolves neither the heading, the letters nor the switches' lamps,
# so those are carried over from the CM-1 as an inference (research
# survey 60, findings 1 and 15). Every place is measured from the
# panel's top-left corner, across and down, on CM1PH 2705 and 2710,
# and fitted to the CM-2's height. Its eight lamps are the reading
# status-lamps: a switch's lamp, the red dome above its knob (CM1PH
# 2706), is lit while its sequencer is in the machine (the project
# owner's account of the CM-1), and each tile has a lamp behind it,
# unseen while dark (CM1PH 2705), lit while its sequencer runs
# (inference, after the owner's suggestion). THIELPH's seven lit
# points, the top left tile's dark, fit that (research survey 60,
# finding 15). Each proud is how far a part stands out of
# the surface under it, a display choice matched by eye to CM1PH 2706
# unless it says otherwise; the text's colour, fonts and weights are
# display choices matched by eye to CM1PH 2705.
STATUS_PANEL = {
  width: 0.074,                      # estimate, CM1PH 2710
  height: 0.13,                      # estimate, THIELBW; CM1PH 2710's
                                     # 0.135 m
  top: 0.29,                         # below the upper level's top
                                     # (estimate, THIELBW and
                                     # THIELPH; CM1PH 2710's panel
                                     # 0.03 m lower conflicting)
  setback: 0.016,                    # behind the enclosure's face, so
                                     # the knobs stay inside it
                                     # (display choice)
  text_color: "#e8e8e8",
  heading: { text: "Status", width: 0.0215, height: 0.0075,
             top: 0.0015, text_height: 0.0055, proud: 0.0005,
             font: "sans-serif", weight: "bold" },
  # The letters, by name, of the top left, top right, bottom left and
  # bottom right squares of each block.
  letters: [["alpha", "\u03B1"], ["delta", "\u03B4"],
            ["beta", "\u03B2"], ["gamma", "\u03B3"]].freeze,
  # The letter, by name, of sequencer x's tile and switch: the Greek
  # alphabet's order, so alpha is sequencer 0 (inference).
  sequencer_letters: %w[alpha beta gamma delta].freeze,
  letter_height: 0.004,              # estimate, CM1PH 2705
  letter_box: 1.5,                   # a letter's label, square, in
                                     # letter heights (display choice)
  letter_inset: [0.0035, 0.0035],    # the letter's centre from its
                                     # square's top-right corner
                                     # (estimate, CM1PH 2705)
  letter_font: "serif",
  letter_weight: "normal",
  tiles: { size: 0.022, pitch: 0.024, top: 0.0125, proud: 0.003 },
  blank: { top: 0.0595, height: 0.0135, proud: 0.002 },
  plates: { size: [0.0215, 0.0215], pitch: [0.024, 0.0235],
            top: 0.074, proud: 0.002 },
  # The knob's body, height tall, and its bar, bar_height tall on it:
  # display choices matched by eye to CM1PH 2706.
  knob: { diameter: 0.015, height: 0.006, below_centre: 0.0035,
          bar: [0.018, 0.005], bar_height: 0.006,
          bar_angle_deg: -55.0 },   # the bar's direction from the
                                     # horizontal, as photographed
  # The switch's lamp, centred across its plate (estimates, CM1PH
  # 2705 and 2706).
  lamp: { diameter: 0.0023, below_top: 0.0035, proud: 0.001 },
  # The lamp behind a tile: below_top an estimate from THIELPH's rows,
  # 0.007 to 0.009 m; centred across the tile and the switch lamp's
  # diameter, display choices.
  tile_lamp: { diameter: 0.0023, below_top: 0.008 }
}.freeze

# Below the strip, the emergency stop: a square push button marked
# EMERGENCY STOP SHUTDOWN, white with STOP in red-orange, in a square
# opening of a brushed-metal bezel standing in front of the channel's
# slats (CM1PH 2708, 2709). The button is the CM-2's square switch,
# where THIELBW, THIELPH and ICMPH place it; its bezel and marking are
# carried over from the CM-1 as an inference, ICMPH showing a lighter
# rectangle around a red-marked square. The colours, the font and the
# weight are display choices matched by eye to CM1PH 2708.
EMERGENCY_STOP = {
  center: 0.067,                     # above the upper level's foot
                                     # (estimate, THIELBW and THIELPH)
  bezel: [0.041, 0.064],             # estimate, CM1PH 2710
  bezel_proud: 0.021,                # in front of the channel's mesh
                                     # (display choice)
  opening: 0.027,                    # estimate, CM1PH 2708
  opening_proud: 0.0005,             # the opening's dark face, in
                                     # front of the bezel (display
                                     # choice)
  button: 0.022,                     # estimate, CM1PH 2708; THIELBW
  button_proud: 0.003,               # in front of the bezel (display
                                     # choice, CM1PH 2708)
  marking: 0.92,                     # the share of the button's side
                                     # the marking's label spans
                                     # (display choice)
  font: "serif",
  weight: "bold",
  lines: [["EMERGENCY", "#e8e8e8", 0.0028],
          ["STOP", "#e0502a", 0.0055],
          ["SHUTDOWN", "#e8e8e8", 0.0028]].freeze
}.freeze

# The CM-2 cabinet (reading cabinet-geometry; manual 11.4 and Appendix
# A). Dimensions in metres.
CM2_CABINET = {
  enclosure: [1.422, 1.422, 1.575],  # 56 x 56 x 62 in, width, depth, height
                                     # (CMSPEC91 p. 2; the order: inference;
                                     # MoMA's 62 x 58 x 57 in conflicting)
  subcubes: [2, 2, 2],               # TR88 p. 7; THIEL94 p. 15
  # The exterior (reading cabinet-exterior; manual 11.4,
  # "Appearance"). The shapes are read from photographs of several
  # machines (THIELPH; THIELBW; SGIPH VAHWDvV, iAWfH9G, IHBKZJy;
  # CHMPH -02; MIMMSPH; ICMPH), the details in the tables above
  # from a CM-1's (CM1PH; research survey 60); every size is an
  # estimate measured on photographs, since no drawing gives one.
  exterior: {
    plinth_height: 0.127,            # estimate, manual 11.4
    plinth_inset: 0.10,              # estimate, 0.08 to 0.12 m
                                     # (manual 11.4)
    band: 0.110,                     # between the levels; estimate,
                                     # manual 11.4
    channel: 0.117,                  # between the columns, and
                                     # between front and rear
                                     # (inference); estimate, manual
                                     # 11.4
    band_recess: 0.05,               # the fins behind the doors
                                     # (SGIPH VAHWDvV)
    channel_recess: 0.04,            # display choice: the channels'
                                     # mesh 10 mm in front of the
                                     # band's, so no two faces
                                     # coincide
    # The door's window: its outer face stands this far in front of
    # the dark interior behind it, where the lights are (display
    # choice; no source gives the window's thickness or how far
    # behind it the lenses stand).
    window_depth: 0.004,
    door: DOOR,
    band_fins: BAND_FINS,
    slats: SLATS,
    top: TOP,
    status: STATUS_PANEL,
    stop: EMERGENCY_STOP,
    vents: VENTS
  }.freeze,
  # Materials (reading cabinet-exterior). Black (THIEL94 p. 15), with
  # soft broad highlights in a museum (MIMMSPH), "matte" in ZKM's
  # words and glossy under studio light (THIELPH). Every value below
  # is a display choice. A clearcoat is a glossy layer over the base:
  # its strength and roughness, 0 to 1; base_specular scales the
  # base's own specular reflection under it, 0 to 1. A transmittance
  # is the share of the light behind a surface that passes through it;
  # such a surface is drawn as a tinted sheet over what lies
  # behind.
  materials: {
    # Black lacquer: a near-black base under a clear coat, so the
    # lamps show as soft highlights on a deep black. The paint under
    # the lacquer reflects almost nothing itself, the two having
    # nearly one refractive index, so the base has no specular.
    panel: { color: "#060607", roughness: 0.5, metalness: 0.0,
             clearcoat: 1.0, clearcoat_roughness: 0.1,
             base_specular: 0.0 },
    # The doors' window: dark and translucent, dark red from inside
    # (SGIPH a2yFC0S; HUDSONPH 33565162382), its face satin, like
    # frosted glass, its reflections of the room and lamps blurred
    # on every CM-2 and CM-1 photograph (MIMMSPH; ICMPH; HUDSONPH
    # 33337090920; CM1PH 2709, 2711, 2713, 2716) and to the project
    # owner's eye (CM1OBS), while the edges around it are glossy. Its
    # material is unknown: MoMA calls it plexiglass, second-hand, which
    # a satin sheet would fit, the record not saying it is clear or
    # glossy (research survey 60, finding 11). Drawn as a black-tinted
    # sheet, neutral in hue, so a lit light behind it keeps its red,
    # rough enough to blur what it reflects.
    window: { color: "#050505", roughness: 0.45, metalness: 0.0,
              transmittance: 0.2 },
    # Behind the window: the boards' edges and the lenses' black
    # housings (HUDSONPH 32878843504; CHMPH -03).
    interior: { color: "#0a0a0b", roughness: 0.8, metalness: 0.0 },
    plinth: { color: "#0b0b0c", roughness: 0.85, metalness: 0.0 },
    # The perforated mesh behind the band's fins and the channels'
    # slats: round holes, hexagonally packed (CM1PH 2711, 2712, 2715;
    # CHMPH -02); the holes' size and pitch are estimates.
    mesh: { color: "#141416", roughness: 0.6, metalness: 0.3,
            pattern: { kind: :dots, pitch_m: 0.0045,
                       diameter_m: 0.0032, color: "#030304" } },
    # The band's fins and the channels' slats: dark metal, whose edges
    # catch the light (CM1PH 2713, 2715).
    fins: { color: "#1a1a1c", roughness: 0.45, metalness: 0.4 },
    # The upper subcubes' tops: a fine square grating (CM1PH 2719;
    # MIMMSPH); the cell an estimate, about 6 mm on MIMMSPH.
    grating: { color: "#040405", roughness: 0.7, metalness: 0.2,
               pattern: { kind: :grid, cell_m: [0.006, 0.006],
                          line_m: 0.0012, color: "#1c1c1e" } },
    # The upper subcubes' sides facing the channels: a vent strip of
    # vertical slots along the top, which shows above the channels
    # (CM1PH 2710, 2718, 2719; MIMMSPH; ICMPH; SGIPH IHBKZJy); the
    # slots' pitch is an estimate.
    vents: { color: "#0e0e10", roughness: 0.6, metalness: 0.2,
             pattern: { kind: :stripes, axis: :u, period_m: 0.006,
                        fill: 0.5, color: "#020203" } },
    # The Status panel and its plates: dark grey, satin (CM1PH 2705,
    # 2706); its heading's label a lighter grey.
    strip: { color: "#1e1e20", roughness: 0.55, metalness: 0.0 },
    heading: { color: "#3c3c3e", roughness: 0.5, metalness: 0.0 },
    # The knobs: glossy black bodies under chrome bars (CM1PH 2706).
    knob: { color: "#050505", roughness: 0.2, metalness: 0.0 },
    chrome: { color: "#d8d8dc", roughness: 0.15, metalness: 1.0 },
    # The lamps, unlit: dark red domes (CM1PH 2705, 2706).
    lamp: { color: "#5a1410", roughness: 0.2, metalness: 0.0 },
    # The emergency stop's bezel, brushed metal, and its black button
    # (CM1PH 2708).
    bezel: { color: "#8c8a86", roughness: 0.45, metalness: 1.0 },
    button: { color: "#0c0c0d", roughness: 0.35, metalness: 0.0 },
    # The dark of an opening: the emergency stop's opening.
    recess: { color: "#020203", roughness: 0.9, metalness: 0.0 }
  }.freeze,
  # The lens: a red dome about 3 mm across, 0.24 of the 12.7 mm housing
  # pitch in CHMPH -03 (reading light-look; manual 11.4). Red (TR88 p. 7; THIEL94
  # p. 15); the shade is a display choice.
  led_diameter: 0.003,
  led_color: "#ff2412",
  # Left to right on a face seen from outside, in one photographed
  # machine (HUDSONPH 32907926133): nil marks a slot without lights.
  slots: [8, 9, 10, 11, 12, 13, 14, 15, nil, nil, nil, nil,
          7, 6, 5, 4, 3, 2, 1, 0],
  pitch_x: 0.020,                    # inference: about 20 mm (19.9 mm on
                                     # the tape); HUDSON's 1 in conflicting
  # The grid's centre lies this far from its door's centre toward the
  # channel between the columns (estimate, THIELPH and MIMMSPH;
  # manual 11.4).
  grid_offset: 0.055,
  # Each strip is a column of housings 0.5 in apart (HUDSONPH 33337079670),
  # 32 of them (inference). A housing has two LED places about 5 mm apart;
  # the lower holds the chip's light (inference); the upper places of the
  # top 11 hold LEDs that no chip drives (manual 11.4, "Other lights"),
  # which are not drawn. Offsets from the top of the strip, which is the
  # upper place of its first housing. The photographs give a grid about
  # 0.63 of the door's height, a pitch near 13.6 mm (conflicting; manual
  # 11.4); the tape's pitch is kept.
  chip_rows: Array.new(32) { |i| 0.005 + 0.0127 * i }.freeze,
  knobs: {
    strip_order: :top_first,         # unknown: chip 0 of a board at the top
    rear_mirrored: false,            # unknown
    # Unknown: the cabinet position of the subcube that chip-number bits
    # 11-9 name. Here bit 11 picks the back, bit 10 the upper level and
    # bit 9 the right column, as seen from the front.
    subcube_position: Array.new(8) do |s|
      { side: s[2] == 1 ? :rear : :front, level: s[1], column: s[0] }
    end.freeze
  }.freeze
}.freeze

GEOMETRY = { "cm-2" => CM2_CABINET, "cm-200" => CM2_CABINET }.freeze

# The position of the light of physical chip m (0 to 4,095): its face,
# its column among the face's slots and its row among the strip's chip
# lights (reading chip-to-light, an inference; the knobs are unknowns).
# Every caller places a light only through this function.
def self.light_position(model, m)
  g = GEOMETRY.fetch(model)
  raise ArgumentError, "chip out of range" unless (0...4096).cover?(m)
  k = g[:knobs]
  subcube = m >> 9
  board = (m >> 5) & 15
  place = m & 31
  where = k[:subcube_position][subcube]
  column = g[:slots].index(board)
  if where[:side] == :rear && k[:rear_mirrored]
    column = g[:slots].length - 1 - column
  end
  row = k[:strip_order] == :top_first ? place : 31 - place
  { face: subcube, column: column, row: row }
end
```

The cabinet's parts and the lights' faces derive from one function, so
the lights lie on their doors by construction:

```ruby
# The box of the subcube at a position (side, level, column, as seen
# from the front): the enclosure above the plinth, split in two on every
# axis, by the band between the levels and by the channels elsewhere.
def self.subcube_box(model, where)
  width, depth, height = geometry(model)[:enclosure]
  e = geometry(model)[:exterior]
  c = e[:channel] / 2
  b = e[:band] / 2
  x = where[:column] == 0 ? [-width / 2, -c] : [c, width / 2]
  z = where[:side] == :front ? [c, depth / 2] : [-depth / 2, -c]
  middle = e[:plinth_height] + ((height - e[:plinth_height]) / 2)
  y = where[:level] == 0 ? [e[:plinth_height], middle - b] :
                           [middle + b, height]
  { min: [x[0], y[0], z[0]], max: [x[1], y[1], z[1]] }
end
```

`cabinet_parts(model)` returns the cabinet's parts, each made by one
function, in this order:

- `subcube_parts()`: every subcube box split in two at the plane of its
  interior (`interior_z()`). The body's door face (`+z` in front, `-z`
  behind) is the `interior`; in the upper level its top (`+y`) is the
  `grating`, `top.recess` below the enclosure's top. In
  front of the body is the window, a slab `window_depth` deep in
  `panel`, its door face the `window`. The window's face lies
  `door.window_step` behind the enclosure's face (`window_z()`), so
  the door's bezel stands in front of its margin.
  The lights stand between the two door faces.
- `vent_parts()`: on each upper subcube's two sides facing the
  channels, a strip of `vents`, a film `vents.standoff` out of the side,
  from the channels' top, `slats.drop` below the cabinet's top, up to
  the grating, so the vents show above the slats and nowhere else.
- `door_bezel_parts()`: each door's bezel, from the window's face to
  the enclosure's: a strip `door.bezel_width` wide along each of its
  four edges, in `panel`.
- `top_frame_parts()`: the frame, `top.frame` wide, around each upper
  subcube's grating.
- `gap_parts()`: the plinth, the enclosure's footprint inset by
  `plinth_inset` on every side, from the floor to `plinth_height`; the
  band, the enclosure inset by `band_recess` on the four sides, filling
  the gap between the levels; and the two channels, each inset by
  `channel_recess`, one filling the gap between the columns and one the
  gap between front and rear, from the plinth to `slats.drop` below the
  top. The band's and channels' faces are the perforated `mesh`.
- `band_fin_parts()`: on each of the band's four faces, the fins
  `band_fins.pitch` apart, each `thickness` thick, standing `depth` out
  of the mesh at one end and `slant` less at the other, the next fin
  the other way up, between the rails; a face's fins are two prisms, the
  fins deep at the foot and those deep at the head, each repeated along
  the face and across the channel that meets it.
- `band_frame_parts()`: the band's rails, `rail` tall, along the fins'
  foot and head, and a post at each corner, as deep as the fins.
- `slat_parts()`: on each of the four faces where a channel meets the
  outside, `slats.count` slats `pitch` apart, centred across the
  channel, from the plinth to the channel's top; and behind them a bar
  across the channel at every `bar_pitch`.
- `status_panel_parts()`: in the front channel's upper level, the
  Status panel, `status.width` by `height`, its top `status.top` below
  the cabinet's top and its face `setback` behind the enclosure's
  face, standing out of the channel's mesh; on it the heading and its
  text, the four tiles, the blank plate and the four switch plates,
  each tile and plate with its letter, and on each plate its lamp,
  unlit, and its knob, a body under a `chrome` bar.
- `emergency_stop_parts()`: below the panel, `stop.center` above the
  upper level's foot, the bezel standing `bezel_proud` out of the
  channel's mesh, in front of the slats; on it the dark opening, in it
  the button and on the button its marking, three lines of text.

A part that recurs is one part with a `repeat`, and every mirror image
among its copies is made by one function, `mirrored(part, axis, about:)`,
from the part's own extent: it adds a row of two copies whose step moves
the span all the copies so far cover on the axis onto its mirror image
across the plane `about`. That move is the mirror image of each copy
because each part mirrored is symmetric across its own middle on the
axis, a box always and a prism when its profile is, which `mirrored()`
checks, and every repeat row is evenly spaced and moves either along
the axis alone or across it alone, which it checks too. So the eight
doors'
bezels are the front lower left door's, mirrored across
the band's middle, across the cabinet's middle to the right column and
across it to the rear, and no caller states where a mirror image lies.
With the table's values the subcubes are 0.6525 m wide and deep and
0.669 m tall, and the parts are 62: 41 boxes, 11 prisms and 10 labels.
Every copy of every part lies inside the enclosure, which the layout
test checks.

Faces are numbered by subcube, and `face_frame(model, subcube)` gives each
face's centre and directions from `subcube_position` and `subcube_box()`:
the centre of the subcube's door moved `grid_offset` toward the channel
between the columns, `FACE_STANDOFF` in front of the interior and so
`window_depth` − `FACE_STANDOFF`, 3 mm, behind the window's outer face,
where a lens stands a few millimetres behind the window; a front
face looks along +z with `right` +x, a rear face along −z with `right`
−x, so a rear face reads left to right for a viewer standing behind the
cabinet. With the table's values the front lower left door's centre is
at x = −0.38475, y = 0.4615, its window's face at z = 0.7105, and its
face's centre at x = −0.32975, z = 0.7075. The strips' grid, 0.38 m by
0.40 m, fits within
the door's 0.6525 m by 0.669 m around that centre, which the layout
test checks. A model with no row is refused
when HELLO arrives (section 9.1).

### 5.7 The room table

The room lives in `scene.rb`, one frozen table and one function,
`room_document()`, that turns it into the `room` part of `model.json`;
`model_document()` calls it, and the viewer loads `scene.rb` from its
own `lib/` as it loads `layout.rb`. Every value is a display choice
(reading `room`) unless its comment cites a source:

```ruby
# The machine room around the cabinet (reading room): a computer room of
# the period, with a raised floor, a suspended ceiling and fluorescent
# lamps, holding the arrangement of Thinking Machines' studio photograph
# (THIELPH). Metres, the cabinet's frame; y = 0 is the raised floor's top.
ROOM = {
  box: { min: [-6.0, 0.0, -3.6], max: [4.4, 2.75, 6.4],
         floor: :floor, walls: :wall, ceiling: :ceiling },
  materials: {
    # Square raised-floor tiles, near-white with dark seams (SGIPH
    # a2yFC0S); the 2-foot tile is the usual size (general knowledge).
    floor: { color: "#c9cac5", roughness: 0.5, metalness: 0.0,
             pattern: { kind: :grid, cell_m: [0.6096, 0.6096],
                        line_m: 0.006, color: "#2a2a2a" } },
    wall: { color: "#bebfba", roughness: 0.9, metalness: 0.0 },
    # A suspended ceiling of 2-by-4-foot panels, u along x and v along z
    # (general knowledge).
    ceiling: { color: "#e4e4e0", roughness: 0.95, metalness: 0.0,
               pattern: { kind: :grid, cell_m: [0.6096, 1.2192],
                          line_m: 0.024, color: "#c9c9c4" } },
    dv_body: { color: "#141416", roughness: 0.4, metalness: 0.0 },
    # Light grey in THIELPH, near-black in MIMMSPH (conflicting); the
    # owner's choice.
    dv_tiles: { color: "#c8cbd0", roughness: 0.55, metalness: 0.0 },
    dv_base: { color: "#0b0b0c", roughness: 0.85, metalness: 0.0 },
    monitor: { color: "#1b1b1d", roughness: 0.5, metalness: 0.0 },
    # The display's screen is dark glass: decoration shows no machine
    # state.
    screen: { color: "#06080b", roughness: 0.08, metalness: 0.0 },
    # A white desk and beige boxes, as one museum shows a period
    # workstation beside its CM-2 (ICMPH).
    desk: { color: "#d6d6d2", roughness: 0.6, metalness: 0.0 },
    front_end: { color: "#c2bba9", roughness: 0.6, metalness: 0.0 }
  },
  # The DataVault: a curved cabinet about three quarters of the cube's
  # height (manual 11.2), here a quarter ring around the cabinet's axis on
  # its right side, concave face tiled (THIELPH), on a recessed base. The
  # height lies within THIELPH's estimate of 1.13 m (MIMMSPH 1.19 m,
  # conflicting); depth, radius and arc are display choices.
  datavault: { inner_radius: 1.9, depth: 0.75, height: 1.10,
               start_deg: 15.0, end_deg: 105.0,
               base_height: 0.12, base_inset: 0.06,
               # The tiles of the concave face: columns along the arc,
               # rows up its height, and the lines between them.
               tile_columns: 10, tile_rows: 3,
               tile_line_m: 0.008, tile_line_color: "#303236" },
  boxes: [
    # The ledge by the right wall, behind the DataVault, and on it a
    # 19-inch colour monitor (TR88 p. 7), off, its screen toward the
    # cabinet: THIELPH's monitor on its ledge, placed where the start
    # view shows both.
    { name: "ledge", min: [3.8, 0.0, -1.8], max: [4.4, 1.25, 0.8],
      material: :wall },
    { name: "display", min: [3.84, 1.25, -0.75], max: [4.3, 1.68, -0.29],
      material: :monitor, face_materials: { "-x": :screen } },
    # The front end by the left wall, outside the start view: a deskside
    # cabinet, a desk, a console and a keyboard (TS90 Fig. 1 p. 6; the
    # look after ICMPH).
    { name: "desk", min: [-6.0, 0.0, -1.4], max: [-5.2, 0.72, 0.2],
      material: :desk },
    { name: "console", min: [-5.95, 0.72, -0.85], max: [-5.5, 1.12, -0.4],
      material: :front_end, face_materials: { "+x": :screen } },
    { name: "keyboard", min: [-5.45, 0.72, -0.9], max: [-5.28, 0.745, -0.35],
      material: :front_end },
    { name: "front end", min: [-6.0, 0.0, 0.35], max: [-5.45, 0.68, 0.95],
      material: :front_end }
  ],
  # Fluorescent lamps, each filling one panel of the ceiling's grid: a
  # lamp in every panel whose index along x is a multiple of 4 and along
  # z a multiple of 2, counting the panel with its corner at x = z = 0 as
  # (0, 0), where the panel lies wholly inside the room.
  lamps: { every: [4, 2], radiance: 6.0, color: "#eef2ff" },
  ambient: 0.3,
  # The lamp above the cabinet, as one spot: the shadows that set the
  # cabinet and the DataVault on the floor. The half angle is measured
  # from the spot's axis, as three.js's SpotLight.angle is, and is below
  # its bound of 90 degrees; at 50 degrees the cone reaches 3.2 m from
  # the axis on the floor, past the DataVault's outer radius.
  shadow_light: { position: [0.3048, 2.7, 0.6096], target: [0.0, 0.0, 0.0],
                  intensity_cd: 25.0, half_angle_deg: 50.0, penumbra: 0.9,
                  color: "#eef2ff" },
  # THIELPH's three-quarter view from the front left, a little above the
  # top (the tops' gratings show).
  camera: { start: { azimuth_deg: -38.0, elevation_deg: 10.0,
                     distance_m: 5.2 },
            elevation_deg: [-10.0, 60.0], elevation_ramp_deg: 10.0,
            distance_m: [0.5, 9.0], fov_deg: 40.0, margin_m: 0.1,
            # The least horizontal field: the start view shows the
            # display's screen up to 20.5 degrees right of its axis.
            min_hfov_deg: 48.0,
            # The box the camera stays in: the room brought in by the
            # margin, and clear by the margin of the ledge at the right
            # wall and the front end at the left.
            bounds: { min: [-5.1, 0.1, -3.5], max: [3.7, 2.65, 6.3] } }
}.freeze
```

`room_document()` emits the room's box, the materials, every box as a
`box` solid, and the DataVault as two `ring` solids: its body, from
`inner_radius` to `inner_radius + depth` and from `base_height` to
`height`, in `dv_body` with its inner face in `dv_tiles`; and its base,
inset by `base_inset` radially and by the angle `base_inset` subtends at
the base's inner radius at each end, from the floor to `base_height`, in
`dv_base`. It sizes the tiles to fit: the `dv_tiles` material it emits
carries a `grid` pattern whose cell is the inner arc's length over
`tile_columns` by the body's height over `tile_rows`, 0.2985 m by
0.3267 m here, with lines `tile_line_m` wide in `tile_line_color`. It
emits the lamps with the ceiling pattern's cell as their size, so a
lamp fills one panel of the drawn grid by construction: with the
table's values, 16 lamps in four columns, x = −4.572, −2.1336, 0.3048
and 2.7432 m, and four rows, z = −1.8288, 0.6096, 3.048 and 5.4864 m,
one of them above the cabinet.

From the start view the display and its ledge are in sight: a ray from
the camera to each of 121 points spread over the display's screen, and
to each of 41 points along the ledge's top inner edge, meets neither
the cabinet's enclosure nor the DataVault (computed with a scratch
script), and the screen appears in the right of the picture above the
DataVault, where THIELPH has its monitor, 17.7° to 20.5° right of the
view's axis and 6.7° to 9.9° above it. A horizontal field of at least
`min_hfov_deg`, 48°, keeps the whole screen in the frame at every
aspect (section 6.11), which the camera test checks; the manual check
of section 11.7 looks for both on the page.

**Layout conditions.** The camera's clamp (section 6.11) needs, for
every direction the controls reach, an interval between where its ray
leaves the cabinet and where it leaves the bounds, and needs every box
solid to stay outside the bounds. Let T be the enclosure's centre, m the
margin, and R the distance from T to a corner of the enclosure grown by
m on every side: 1.450 m here. A ray from T leaves the grown enclosure
within R. The interval is then never empty, and the clamp keeps clear of
every surface, if:

1. m is more than 0, and the bounds lie inside the room brought in by
   m on every side;
2. the bounds' four sides and top lie at least R from T (here the
   nearest is the top, 2.65 − 0.7875 = 1.8625 m);
3. T lies inside the bounds; the lowest elevation θ₀ keeps every
   downward ray leaving the grown enclosure through a side, above the
   bounds' floor: T_y + h·tan θ₀ ≥ the bounds' lowest y, where h is the
   horizontal half-diagonal of the grown enclosure (here 0.7875 +
   1.147 tan(−10°) = 0.585 m ≥ 0.1 m); the highest elevation is below
   90°; and `elevation_ramp_deg` is more than 0, so the floor's ramp is
   defined;
4. every box solid, grown by m, overlaps no interior point of the
   bounds (here the ledge's and the desk's faces lie exactly m from the
   bounds);
5. every ring lies in the domain of the floor's formula and of the
   clearance check: its inner radius more than 2m, so that
   δ = asin(m / (r₁ − m)) is defined and below 90°, its outer radius
   above its inner, its top above its foot, and its arc more than 0° and
   less than 180° (here the body's inner radius is 1.9 m and the base's
   1.96 m, against 0.2 m).

Rings need no other condition: within that domain the elevation floor
keeps every ray above them (section 6.11). `check_room()` returns the
conditions that fail, each as one line naming the condition and the
object, and the viewer's tests require it to return none (section
11.5). The floor needs no condition
beyond the third: a ray that reaches the bounds' floor does so after
leaving the cabinet.

### 5.8 Memory

| Holder | Size at 4,096 lights | Lifetime |
|---|---|---|
| lights model, current and staged; the step's light inputs | 66 KiB; 1.5 KiB | the array's |
| panel: previous totals, `uint64_t` per light | 32 KiB | the panel's |
| panel: sample buffer of `cm2_light_reading_t` | 64 KiB | the panel's |
| panel: outbox; the pending final frame's latches, final statistics sample and final state | 4,144 bytes; under 5.8 KiB | the panel's |
| panel: the catalogue, a statistics sample's values, a glimpse | about 2 KiB, at most 1,536 bytes, about 2.3 KiB | the panel's |
| `cm2-emu`: the parsed symbol file | the parser's, for a file of at most 1 MiB, with its index by code | the run's |
| the counters behind the statistics | as `design-panel-page.md` §5.7 gives them | the machine's |
| viewer: the catalogue, the latest statistics sample and the latest glimpse per sequencer, as messages and as events | under 48 KiB | the process's |
| panel, on a machine with a framebuffer: the pictures `current` and `sent`; the tiles' marks | 7,864,320 bytes; 160 bytes | the panel's |
| viewer: static content in memory | about 2.2 MB, three.js most of it | the process's |
| viewer: latest frame and state, per-client buffers | under 400 KiB for 32 connections | the process's |
| viewer, on a machine with a framebuffer: the tile table | at most 1,280 tiles of 4,096 base64 characters, 5.2 MB | the process's |
| page, on a machine with a framebuffer: the picture's canvas | 5.2 MB in RGBA | the page's |
| page: the scene's geometry, the lights' instances, patterns, the room's reflections and the shadow map | about 25 MB, the shadow map's 17 MB and the reflections' 6 MB most of it (estimate) | the page's |
| page: the drawing targets, the glow's source target among them | GPU memory in proportion to the drawing buffer's pixels, which the pixel budget caps (section 6.11) | resized with the window |

The lights' arrays are charged to the machine's budget (design §2.4); the
panel's are `cm2-emu`'s own, outside that budget, allocated once at
`panel_open()` and never grown.

## 6. Algorithms and behavior

### 6.1 The strobe

**Decode.** The decode table gives ENC-FLD-A code 2, whose owner is
`BUNDLE_OWNER_LIGHTS`, one action: it declares that it loads the lights'
items, drives nothing, raises no stop and no error, and is node-local in
its own section (`design-array.md` §5.2). The lights are a built-in
component of the array side, as the chips and the memory port are, not an
entry of `cm2_array_part_t`: they have no part state and no hooks a
caller supplies, so `cm2_array_params_t` is unchanged and a zeroed one
stays valid. Because the action is node-local and cannot stop, a strobing
cycle is eligible for the parallel path, and each shard runs the lights'
receive on its own blocks. It is never fused: LATCH-LED is a code the
lights own, so the cycle fails the owner test of `design-array.md`
§6.14, which keeps every owner but the chips and the memory port out of
fused runs because a loop over words cannot run another owner's receive
between two bundles' step functions. A strobing bundle therefore breaks
any fusable run it falls in and runs on the parallel path unfused. It
does take the packed engine's one-pass step when the chips take the rest
of the bundle alone (`design-array.md` §6.12). The lights have no
drive, rows or resolve hook, which is all the one pass leaves out, and
the one pass runs one bundle, which lets it call the lights' receive
after the chips' pass as the step bus by bus does.

**Who pays.** Only a range whose section's cycle includes the lights'
action does any of the following; every other bundle pays nothing. The
step driver clears the range's *light inputs* when the step begins,
three 64-bit words per block in which bit i stands for chip i of the
block. On the step bus by bus the chips' global-line drive writes them
beside each chip's pin; on the one-pass step the chips' pass writes the
same bits as it computes each word (`design-array.md` §§6.12, 6.18):

```c
/* What the chips give the lights for one block in one cycle. */
typedef struct array_light_inputs {
	uint64_t	term;		/* the global term this cycle, before
					   Global-Enable */
	uint64_t	global_latch;	/* the Global-latch before the step */
	uint64_t	led_enable;	/* Led-Enable before the step */
} array_light_inputs_t;
```

In a STORE, `term` is set where some processor has condition and carry
both 1, the term `design-array.md` §6.10 gives the pin; in a ROUTE, where
the chip has a message present: the chips' global drive reads the term
from the router's `value(MESSAGE_PRESENT)`, the OR of the chip's forward
message-present latches, through `array_step_part_value()`, and fills
`term` from it before Global-Enable gates the pin (`design-router.md`
§§6.15, 7.1); a ROUTE always takes the step bus by bus, because its
chips' drives read the router (`design-array.md` §6.12). In any other
cycle the chips drive no global pin, the inputs stay clear on both
steps, and `lights_lit_word()` gives a dark latch (L3). The inference
`router-message-present`, on which driving
the term onto the pin rests, is recorded where a chip drives its pin;
the lights' copy of the term is an observation and records nothing, as
the Global-latch and Led-Enable reads are. The step owns one
`array_light_inputs_t` per block, allocated
with the array; the reference engine fills them chip by chip and the
packed engine a block at a time, and on the parallel path a shard writes
only its own blocks. The inputs are raw facts of the chips; the readings
that turn them into a lit word live in one function of `lights.c`,
`lights_lit_word()`. In the receive phase, after every range's receives,
the step driver calls the lights' receive, on both of the packed
engine's steps and in the reference engine alike; in the commit phase,
the lights' commit, for the same ranges. The receive reads only the
inputs, the lights' own state and the bundle's cycle, and raises and
records nothing (P1), so its place among the receives changes no
result; it comes last because the one-pass step fills the inputs during
the chips' pass (`design-array.md` §§6.1, 6.12). A ROUTE with no
modeled router stops at decode, because its global drive is an
observable router action (`design-array.md` §7.2), so the lights never
read an undefined term.

**The receive**, for a range inside section s of bundle k:

```text
lights_receive(step, range):                    # only where the lights act
    k = array_step_bundle_cycle(step)            # below 2^63
    for each block b in range:
        elapsed = max(0, k - block[b].latched_at)   # 0 after a restore
        for each chip i of b:
            held = bit i of block[b].latch
            next_lit_before[64b + i] = min(lit_before[64b + i]
                                           + held * elapsed, 2^63 - 1)
        next_block[b].latch = lights_lit_word(array_step_cycle(step),
                              array_step_light_inputs(step, b))
        next_block[b].latched_at = k
lights_commit(range):  copy next_ to current for the blocks of range
lights_discard():      drop next_
```

`lights_lit_word()` is the one function that implements readings L1 to
L3:

```text
lights_lit_word(cycle, in):
    if cycle is a STORE: lit = in.led_enable & ~in.term       # L1, L2
    if cycle is a ROUTE: lit = in.led_enable & in.term        # L2
    otherwise:           lit = 0                              # L3
    return lit & the block's chip mask
```

Under the alternative of reading L1, a strobe would take the
Global-latch from before its STORE, `in.led_enable & in.global_latch`,
the latch holding the NOR the chip latched at its previous STORE, which
in the blinker holds the complement of the bit shown (manual §7.6,
§11.4). That is a change of one line, and the pinned display test of
section 11.3 tells the two apart.

Both operands of the sum are below 2^63 (`lit_before` by its width,
`elapsed` because the cycle count is, `design-array.md` §7.1), so the
sum cannot wrap and the cap is one comparison. In a state reached from
power-up the sum never exceeds k; the cap only keeps a restored,
inconsistent state defined. `array_step_bundle_cycle()` is a step
accessor that gives the executing bundle's cycle (section 7.1).

The strobe changes the latch in bundle k: the cycles from the previous
strobe to k − 1 count under the old latch, and cycle k onward under the
new one. A section without LATCH-LED in its record does not act in that
bundle, so sections strobe independently (reading L4). Nor does a
section the bundle does not clock, which gets no cycle
(`design-partitions.md` §6.11): its lights keep their latches, and
their lit cycles go on counting, since `elapsed` is measured in the
machine's cycles, as a latched LED stays lit (`design-partitions.md`
§7.12).

*Cost.* Per block, one subtraction, one lit word and 64 capped
multiply-adds; the commit copies the staged blocks and totals back. A
scratch kernel of the receive and commit loops, without the light inputs
and the per-block calls, takes 1.55 µs per strobe at 4,096 lights and
187 ns at 512 on the primary host (host-measurements.md §5); the
benchmark of section 12.4 measures the real path against N3's 2 µs.

### 6.2 Reading the lights

A view at cycle t reads light c of section s as:

```text
lit_cycles(c, t) = min(lit_before[c]
                       + latch(c) * max(0, t - latched_at[s]), 2^63 - 1)
lit(c, t)        = latch(c)
```

with `latched_at[s]` read from c's own block, which holds the section's
value (section 5.1). By P6's argument this is the exact count for any t at
or after the section's last strobe, and the view's cycle is always such a
t, since every bundle before it has executed. `cm2_array_read_lights()`
computes it for a run of lights in one call (section 7.1).

### 6.3 Frames

The panel keeps the previous frame's sample: its cycle `t0` and each
light's total `a0[c]`. When a frame is due (section 6.6) it takes a sample
at cycle t through the inspection handle and computes:

```text
take_frame(sample):
    if this is the first sample, or t < t0, or t - t0 >= 2^56:
        coverage = uncovered      # nothing covered yet; a restore went
                                  # back; a span no frame carries
    else if t == t0:
        coverage = stood still    # no cycle passed
    else:
        coverage = covered
        cycles = t - t0
        for each light c:
            a = sample.lit_cycles[c]
            delta = a >= a0[c] ? min(a - a0[c], cycles) : 0
            duty[c] = panel_duty(delta, cycles)
    remember the sample
    return coverage, and when covered (t, cycles, sample.time_ns, duty[])
```

A span of 2^56 cycles is over 300 years of modeled time at 7 MHz, so only
an inconsistent restored state produces one.

Every frame also carries the sequencers that run at the sample, the
sample's `running` (reading L6). What a sample offers follows from its
coverage alone (`panel_offer_sample()`):

- *Covered*: a frame of duties.
- *Stood still*: no cycle passed, so the lights hold their latches, and
  only a change of `running` is news. The sample offers a held frame,
  the latches as duties of 255 and 0 with `cycles` 0, when its `running`
  differs from the `running` of the last frame the channel took, and
  nothing otherwise. When the last running sequencer halts no cycle
  passes again, so this held frame is how the viewer learns that none
  runs; a machine that stays halted then sends nothing more.
- *Uncovered*: nothing, even when `running` changed; the next frame of
  duties carries it. A restore that goes back therefore sends no held
  frame.

A held frame offered during the run is a FRAME like any other: sent at
once or dropped and counted (section 6.4); only the final frame must
arrive. The channel's taking a frame, not its offer, sets what the
viewer shows, so a change whose frame is dropped for a full socket is
offered again at the next sample, as a held frame if that sample too
stands still, and `dropped` counts each time it is dropped. Frames are
taken only at delivery points (section 6.6): if the front end falls
silent after the last core halts, no sample is taken, and the tile
lamps stay lit until the run ends and the final frame arrives.

Quantization is one exact function:

```c
/*
 * The share of a frame's cycles in which a latch held "lit", 0 to 255,
 * rounded to nearest, ties up. The caller guarantees 0 < cycles < 2^56
 * and lit <= cycles, so 255 * lit + cycles / 2 is below
 * 255 * 2^56 + 2^55 < 2^64 and the division is exact integer arithmetic.
 */
static uint8_t
panel_duty(uint64_t lit, uint64_t cycles)
{
	return ((uint8_t)((255 * lit + cycles / 2) / cycles));
}
```

**Why a duty, not a level.** On an idle machine the display steps a
plane about every 51 ms of modeled time on a 7 MHz CM-2, 36 ms on a
10 MHz CM-200, and blink-sync about every 3.4 ms, or slower by forced
synchronizations and refreshes of unknown length (manual §11.4,
inferences); the I/O microcode strobes in every STORE that moves data;
and a run without pacing can be many times faster than real time. A
frame of 16.7 ms can then span many latch values. Sampling the latch
once per frame would show one of them at random, an alias of the pattern
against the frame rate; the duty is the share of each value, exact over
the frame's cycles (P6), which reading D2 turns into brightness.

**What a duty does not do.** A duty averages over one frame and nothing
longer, so the page adds no smoothing of its own: a plane that holds for
several frames shows at full brightness in each of them, a light the
microcode leaves alone stays as it is, and the frozen lights of a
program with short idle gaps (section 1.1) look frozen. Only the
speed of the run changes what a frame covers. With pacing (`-R`), a
frame covers 16.7 ms of modeled time and the page shows the lights as
the machine showed them, up to that frame period; without it, a frame
may cover many planes, and the page shows their average over the frame,
which no one could have seen on the machine. The page shows the speed
(section 6.10), so the user can tell the two apart.

**The picture step.** On a machine with a framebuffer the panel also
carries the framebuffer's picture, the image its monitor would show,
which `design-framebuffer.md` renders through two inspection functions
(its §7.4): `cm2_inspect_picture_generation()`, a count that changes
whenever the picture may have changed, and `cm2_inspect_picture()`, the
picture itself. A tile is `PANEL_TILE`, 32, pixels a side, so a picture
of the largest size, 1,280 × 1,024, has `PANEL_MAX_TILES`, 1,280,
tiles; tile ty · (width / 32) + tx holds the pixels from (32 tx, 32 ty).
The panel keeps two pictures of the largest size, `current`, the last
one rendered, and `sent`, what the viewer has, which starts with no
size, a mark per tile for the tiles to send, and a cursor. Each time a
frame is due, after the sample's offer, whatever it gave, the panel
takes one picture step (section 6.4, `observe`):

```text
picture_frame(panel, handle):
    if the picture has ended: return             # also when panel_open()
                                                 # could not allocate it
    if 8 frames have come due since the last check, or since panel_open():
        if cm2_inspect_picture_generation(handle, &g) fails:
            end the picture; return
        if no picture is rendered, or g differs from current's generation:
            if cm2_inspect_picture(handle, current) fails:
                end the picture; return
            remember g as current's generation
            if current's size differs from sent's:
                mark every tile
            else:
                mark each tile whose colours differ between the two
    for at most 640 marked tiles, in raster order from the cursor:
        if pump() is not EMPTY: return             # outbox or queue busy
        encode an RGB-TILE from current into the outbox with the next
            sequence number; copy the tile into sent; clear its mark;
            move the cursor past it
        if pump() == CLOSED: close the panel, warn once; return
```

- **Nothing in the emulator waits.** A tile enters only an empty outbox
  with an empty pending queue, so it never displaces a frame or a
  message that must arrive, and a tile that finds either busy keeps its
  mark for a later step; tiles are never dropped and never counted in
  `dropped`. A `pump()` that finds the viewer gone closes the panel and
  warns once, as for a frame (section 6.4).
- **No change is lost.** A message that enters the outbox reaches the
  viewer whole, since the outbox finishes every message it starts, so a
  cleared mark never hides a tile the viewer lacks. Once no mark is set,
  the tiles the viewer has give `current`'s colours exactly.
- **A colour-table change costs its tiles.** A change of the
  framebuffer's colour tables changes every tile that shows a changed
  entry, often all 1,280, which the panel sends as it sends a swap of
  buffers: at most one whole picture a check, the bound of the
  estimate in section 12.2 (`design-framebuffer.md` §15.14 weighs the
  indexed tiles that would make such a change one message).
- **The cursor** sends the marked tiles in turn, so a picture that
  changes faster than its tiles leave still reaches every tile.
- **A picture function that fails** ends the picture for the run. Its
  drain has left the array failed, which the run's own next step
  reports (section 7.2), so the panel sends no more tiles and adds no
  warning of its own; the lights go on.
- **The end of a run** sends no tile: the panel offers the final frame
  and state (section 6.5), the page keeps the tiles it has, and `-G`
  writes the exact final picture to a file (`design-framebuffer.md`
  §7.6).
- **Without a framebuffer** the panel allocates no picture, takes no
  picture step and sends no tile; HELLO's `flags` bit 1 is clear.

The interval between checks, every eighth frame, about 7.5 checks a
second, is the one constant that trades the picture's latency against
its cost on the emulation thread (section 12.2). With the cap of 640
tiles a frame, a whole picture is in the socket two frames after the
check that finds it changed, once the viewer has drained the one before
(section 6.4).

**Statistics and glimpses.** Each time a frame is due, after the lights
sample's offer and before the picture step, the panel takes a
statistics sample if `PANEL_STATS_PERIOD_NS`, 250 ms, of host time has
passed since its last one, scheduled from then as frames are, so at
most four a second:

```text
stats_frame(panel, handle):
    if 250 ms have not passed since the last statistics sample: return
    host_ns = max(cm2_host_monotonic_ns() - panel.opened_ns,
                  panel.last_host_ns + 1)
    if cm2_inspect_stats(handle, values, count, &at) fails: return
                                                 # the array failed; the
                                                 # run's next step says so
    panel.last_host_ns = host_ns
    offer a STATS (host_ns, at.time_ns, at.cycle, values)
    for each sequencer x:
        if cm2_inspect_microcode(handle, x, symbols, &glimpse) fails:
            return
        offer a MICROCODE (glimpse)
```

`opened_ns` is the clock at `panel_open()`, so a STATS tells how long
the run has been watched and not how long the host has been up, and
`host_ns` rises with every STATS whatever the clock's resolution. Each
offered STATS and MICROCODE is sent at once or dropped on its own, as a
frame is, and counted in the next STATS's `dropped`, not in a FRAME's;
so a MICROCODE may arrive whose STATS was dropped, and it stands alone.
The page's speed takes its numbers from whichever statistics samples
arrive (`design-panel-page.md` §6.2), and a glimpse's feed counts the
macroinstructions of a glimpse that was dropped (its §6.5). The
statistics sample runs at the same delivery point as the frame, so its
cycle is the frame's and its drain finds the queue empty. Without a
viewer that reads, every offer finds the outbox busy and costs one
`pump()`.

### 6.4 The outbox

The panel writes messages through an outbox that holds one message in
flight, and keeps the messages that must arrive, the final frame, the
final STATS and the final STATE, in a pending queue of at most three
until the outbox can take them:

```c
/* The one message being written to the channel, and how much has gone. */
typedef struct panel_outbox {
	uint8_t		bytes[PANEL_MESSAGE_MAX];	/* 4,144 */
	size_t		length;		/* 0: empty */
	size_t		sent;
} panel_outbox_t;
```

A pending message is kept as the values it needs (the final frame, its
latches copied; the final sample, its values copied; the state and its
reason) and is encoded only when it enters the outbox, so it takes the
next sequence number and the current `dropped` counts. Every other
FRAME, a held frame offered during the run included, and every other
STATS and every MICROCODE, is never pending: it is sent at once or
dropped.

```text
flush(outbox):                                   # never blocks
    while sent < length:
        n = send(fd, bytes + sent, length - sent, no SIGPIPE)
        if n > 0: sent += n; continue
        if EINTR: continue
        if EAGAIN, EWOULDBLOCK or ENOBUFS: return PENDING
        return CLOSED                            # EPIPE, ECONNRESET, ...
    length = sent = 0
    return EMPTY

pump(panel):                                     # never blocks
    loop:
        r = flush(outbox)
        if r != EMPTY: return r
        if pending is empty: return EMPTY
        move the first pending message into the outbox, encoded with the
        next sequence number

offer_frame(panel, frame):                       # from after_reply;
                                                 # true when taken
    if panel is closed: return false
    r = pump(panel)
    if r == CLOSED: close the panel, warn once; return false
    if r == PENDING:                             # outbox or queue busy
        dropped = min(dropped + 1, 2^32 - 1); return false
    encode the frame into the outbox with the next sequence number
    if pump(panel) == CLOSED: close the panel, warn once   # else a
                                                 # remainder waits
    return true

offer_end(panel, final_frame, final_stats, state):   # from ended
    if panel is closed: return
    append final_frame (if any), final_stats (if any), then state,
        to pending
    if pump(panel) == CLOSED: close the panel, warn once

observe(panel):                                  # every after_reply
    if panel is closed: return
    if pump(panel) == CLOSED: close the panel, warn once; return
    if a frame is due:
        take a sample and offer what it gives (section 6.3)
        stats_frame(panel, handle)               # section 6.3
        if the machine has a framebuffer:
            picture_frame(panel, handle)         # section 6.3
```

`offer_frame()` serves STATS and MICROCODE as well, with their own
`dropped` count; one function decides what is taken and what is
dropped.

Every `after_reply` pumps the outbox before it decides anything else,
whether or not a frame is due or the sample offers one. A frame the
channel took counts as shown (section 6.3), so what of it the socket
could not take goes as soon as the socket takes bytes again, not with
the next frame offered: a held frame that names no sequencer running,
refused once by a full socket, reaches the viewer at the next delivery
point though nothing changes after it.

`pump()` returns EMPTY only when the outbox and the queue are both empty,
so a frame offered while anything waits is dropped and counted, never
lost uncounted. The descriptor is nonblocking, so `send()` returns at
once with all of the message, part of it, or an error. A stream socket can
take part of a message (measured, host-measurements.md §5), and the outbox
writes the rest before any other byte, so the viewer always reads whole
messages (P7). `ENOBUFS`, which a local socket can return under memory
pressure, is treated like `EAGAIN`: the remainder waits.

`panel_open()` writes HELLO, the CATALOGUE and the first STATE,
`running`, into the empty socket before `cm2-emu` builds or restores the
machine (section 6.9); together they take at most 4,768 bytes, with a
catalogue of 48 entries, which an empty socket takes whole, so the
pending queue starts empty, and `panel_open()` fails if the flush leaves
any of them waiting. A viewer already gone is not a failure of
`panel_open()`: the panel closes as for a loss during the run (section
9.1), and the launcher, which watches the viewer, reports why it went
(section 6.9). `cm2-emu` raises its end's send buffer to 64 KiB, which
holds 15 whole frames of 4,144 bytes and part of a 16th (measured,
host-measurements.md §5). A viewer that falls further behind loses
frames, never the emulator's time.

**The send buffer on a machine with a framebuffer.** There `panel_open()`
asks for 4 MiB instead, reads the size back and keeps what the kernel
grants, at least 64 KiB as on every machine. A stream socket pair on the
primary host grants an `SO_SNDBUF` request up to `kern.ipc.maxsockbuf`,
8 MiB, and its writer takes within one message of the granted size
before a nonblocking write would block (measured, host-measurements.md
§26). 4 MiB holds a whole picture of RGB tiles, 1,280 × 3,096 =
3,962,880 bytes, with 231,424 bytes to spare, room for 55 frames of
lights. Linux caps the request at `net.core.wmem_max` (socket(7)), about
208 KiB on common distributions (recalled, not measured); there a whole
picture takes as many frames as the viewer needs to drain it. Either
way nothing in the emulator waits: a viewer slower than a burst of
tiles fills the buffer, frames are then dropped and counted, and tiles
keep their marks until it drains (section 6.3).

### 6.5 The end of a run

Every end, a modeled stop, a protocol error, QEMU's exit, the launcher's
`end` or the end of a recording, takes the same steps, in this order:

| Step | Who | Blocks |
|---|---|---|
| 1. The funnel ends the run, and the route sends the reply that carries the end, if there is one. | the route, in `cm2-emu` (`design-frontend.md` §6.5) | no |
| 2. The route calls the observer's `ended` once. The pacer drops its anchor. The panel takes a last sample and a last statistics sample through the handle and offers the final frame, a held frame of that sample, the final STATS and the final STATE (`offer_end`). | the route, the panel | no |
| 3. The route finishes: the felink session serves on until QEMU's BYE or the end of felink (`design-frontend.md` §6.5); replay returns. | the route | yes, on QEMU, as without the panel |
| 4. `cm2-emu` calls `panel_close()`: it pumps the outbox with `poll(POLLOUT)` until the queue is empty, the viewer is gone, or 1 s has passed, and closes the channel. It then reports its warnings and `end` (`serve`, `design-frontend.md` §6.5) or prints its verdict (`replay`, `design-frontend.md` §7.1), and exits. | `cm2-emu` | at most 1 s, after the route has finished |
| 5. The viewer reads end of file, writes each stream what it has not yet written, keeps accepting streams for 1 s, and exits 0 (section 6.8). | the viewer | nothing waits on it |
| 6. Once it has reaped `cm2-emu` and accepted the viewer's report, the launcher gives the viewer 2 s to exit, then sends SIGTERM, gives it 2 s more, then sends SIGKILL, and reaps it (section 6.9). | the launcher | at most 4 s, in its loop, after the later of the two |
| 7. Once QEMU, `cm2-emu` and the viewer have all been reaped, the launcher writes the result file with its `panel` line (section 6.9; `design-frontend.md` §5.5). | the launcher | no |

`cm2-launcher replay` takes the same steps but the last: it has no QEMU and no
result file.

The final frame gives each light 255 for a lit latch and 0 for a dark
one, with `cycles` 0 and the sample's cycle, time and running
sequencers. It reads only the latches, so it is defined whatever the
cycle, also after a restore that moved the cycle back. The final STATS
is a statistics sample like any other, taken whatever time has passed
since the last, so the page can show the run's average to its end
(`design-panel-page.md` §6.2). No glimpse follows it: the page keeps the
last glimpses it got, so the macroinstructions after the last periodic
sample show in the final count but not in the feed. If the array has
failed and cannot be read, the panel sends no final frame and no final
STATS, and the page keeps the last frame it drew. When `cm2-emu` ends
before any route has started, after `panel_open()` has succeeded (the
launcher's `end` before the stream began, because QEMU failed to start
or the viewer did not report its URL, for example), it calls `ended`
itself with no handle, and the panel offers the final STATE alone. Every
case in which nothing ran ends that way, with no handle and the reason
`not-begun`: a felink session that began no stream, a replay whose
recording was refused before its stream began, and a route that never
started. A replay cut short by a failure after its stream began reports
`interrupted`, with the handle. Should a route that started return
without calling `ended`, `panel_close()` offers the final STATE itself,
ended with the reason `interrupted`, so that every stream the viewer
reads ends with a final STATE. A signal that kills `cm2-emu`, the
launcher's SIGTERM to `cm2-emu replay` or the SIGKILL of the user's
second signal, takes none of these steps: the viewer reads end of file,
perhaps inside a message (section 5.4), and the launcher ends it as step
6 says.

QEMU holds its global lock while it waits for a reply (design D21). Steps
1 and 2 never block, step 4 runs once QEMU has said BYE or closed felink,
and the launcher's waits hold nothing of `cm2-emu`'s, so no wait on the
viewer falls inside QEMU's wait, and plan gate FR is unaffected.

### 6.6 Observers and pacing

An observer is a set of calls the route's loop makes on the emulation
thread (section 7.2):

- **The felink session** (`design-frontend.md` §6.5) calls
  `before_reply` after `fe_access()` or `fe_yield()` returns a reply and
  before it sends the REPLY frame, and `after_reply` once it has sent it,
  both with the funnel's last completion (`fe_last_completion()`), which
  is the reply's completion time for every reply but a DISCONNECT; a
  breach's DISCONNECT carries the breaching frame's unchecked stamp,
  which a breach never makes a completion. A posted write, which has no
  reply and is not a delivery point, gets no call. It calls `ended` once,
  as section 6.5 orders.
- **Replay** (`fe_replay()`, `design-frontend.md` §7.2) calls
  `before_reply` and then `after_reply` after each record whose reply it
  has computed, with the funnel's last completion as well, and `ended` at
  the end.

The pacer serves `before_reply`, because a sleep must delay the reply to
QEMU; the panel serves `after_reply`, so that taking a frame never adds
to QEMU's wait. Between the two calls the machine does not run, so the
frame shows the same point the reply was computed at. Each call first
pumps the panel's outbox (section 6.4). The panel then takes a sample if
at least `frame_period_ns` of host time has passed since the last one,
and offers the frame the sample gives, if any (section 6.3); it
schedules the next sample one period from then, not from the previous
schedule, so a slow stretch never causes a burst of frames.

**Pacing** keeps modeled time from running ahead of host time, at one
modeled second per host second:

```c
/* Pacing of modeled time to host time; a test supplies its own clock. */
typedef struct panel_pace {
	uint64_t	(*host_now_ns)(void);
	void		(*host_sleep_ns)(uint64_t);
	uint64_t	  anchor_host_ns;
	uint64_t	  anchor_time_ns;		/* modeled */
	bool		  anchored;
} panel_pace_t;
```

```text
pace_wait(pace, time_ns):                        # in before_reply
    now = host_now_ns()
    if not anchored, or time_ns < anchor_time_ns:
        anchor at (now, time_ns); return
    target = anchor_host_ns + (time_ns - anchor_time_ns)
    if now > target + PACE_LAG_MAX_NS:           # 100 ms behind
        anchor at (now, time_ns); return         # do not race to catch up
    while now < target:
        host_sleep_ns(target - now)
        now = host_now_ns()
```

`panel_pace_init_host()` binds the platform's host clock and sleep, so no
code outside `src/panel/` names them for pacing (P3); `panel_pace_init()`
takes a test's functions. When the emulator is faster than real time, each
delivery point sleeps until host time reaches the modeled time the
machine ran ahead to; when it is slower, pacing never sleeps, and after a
lag of 100 ms it re-anchors, so a slow stretch is not followed by a
burst. The page shows the speed it measures.

The wait re-reads the clock after every sleep, so a sleep that returns
early still ends the wait at its target. The loop ends because every
pass re-reads a monotonic clock that the sleep advances; a test clock
advances by each sleep it records. Nothing ends a wait early, and
nothing needs to. `cm2-emu serve` catches no signal and ends a run only
through the control channel (`design-frontend.md` §6.5), which it reads
once the wait has returned, at most one quantum plus one bus timeout
later (below). A signal that ends `cm2-emu replay`, such as the
launcher's SIGTERM at the user's first signal (`design-frontend.md`
§7.1), ends the process and its wait with it.

How long one wait can last depends on the route. In the full-system
route each completion is at most one quantum plus one bus timeout
after the previous reply's (design §10.2), and when a wait returns,
host time has reached its target, or the call re-anchored at host time,
so the next target lies at most that span ahead. Every wait is
therefore at most one quantum plus one bus timeout, about 1.2 ms with
the 1 ms quantum the front end's estimates use (`design-frontend.md`
§6.6), well inside plan gate FR's 100 ms (`design-frontend.md` §12.3),
by that argument and with no cap. Replay has no QEMU waiting on it and,
for a recording of the native API, no quantum (`design-frontend.md`
§5.1), so one wait lasts as long as the recording's modeled time
advanced at that point: a replay with `-R` takes as long as the session
it recorded, idle stretches included.

**Results.** P2 gives the argument: the observers run outside the funnel
and between advances, the panel holds only an inspection handle, and
pacing changes only when a reply is sent. One obligation follows for the
sequencer. An observer's drain makes every view the sequencer holds stale
(`design-array.md` §7.1), and a stale view is refused, so
`design-sequencer.md` re-observes after every return to the route's loop
instead of keeping a view across one; a sequencer that kept one would
fail loudly, never compute from old state.

A recording replays the lights exactly: their state is a function of the
bundle stream, so `cm2-launcher replay -P` shows a recorded session's
lights as they were, at real-time speed with `-R`.

### 6.7 Idle skipping and the display's wait

The lights add nothing that keeps the array busy. Their stored state
changes only in a strobe, and their totals advance between strobes in
closed form, which design §3 allows a quiescent component. A strobe's
action declares that it loads items, so it is an active bundle
(`design-array.md` §6.15), and at most three idle bundles after it the
array is quiescent again. A strobe also reads its bundle's cycle, through
`array_step_bundle_cycle()`. The argument of `cm2_array_repeat()` rests on
idle copies only: an idle bundle never strobes, so every idle copy still
executes the same step from the same state as the first, and the lit
cycles of the skipped copies are derived when read (section 6.2).

Idle skipping covers the blinking display's wait, which belongs to
`design-sequencer.md`, not to the lights. Between planes the display
counts down its programmed wait, after cold boot 120,000 counts of
three microwords, in a loop that also tests the input FIFO (manual
§11.4). The count changes on every pass, and the sequencer skips the
wait by a horizon over the counted wait in closed form, which design §3
allows for counters and which its idle-skipping pair proves equal to
stepping; the array side is quiescent during the wait, since the loop
issues idle bundles (`design-sequencer.md` §6.9). The counted wait then
costs about 750 slot calls a modeled millisecond instead of 6,750,
whether or not anything watches (estimated there). The benchmark
`fe-idle-blink` (section 12.4) measures it.

Between waits the display scans memory for the next row to show, one
address a pass, and the scans are where an idle machine spends nearly
all the slots it steps: 1.45 to 1.64 million a modeled second in the
replays of cold boot that host-measurements.md §18 records, nearly all
of them passes over rows that hold zero (`design-sequencer.md` §12;
research survey §65, finding 7). Active skipping covers those passes
and steps a pass over a row of ones (`design-sequencer.md` §6.17). A
skip ends before every strobe and lets the strobe run on the normal
path, since a strobe fails the owner test that every bundle of a quiet
window must pass (P6; `design-array.md` §6.17); the scan's one strobe
lies on the path that leaves the loop. Between
strobes the lights' stored state does not change and their totals grow
in closed form, so a frame taken at any delivery point, inside a skipped
stretch or not, reads what stepping gives. A skip changes no sequencer's
run state: its periods have no effect but their bundles and samples, so
no core halts or stops in one, every view of whether a sequencer runs
reads the same with active skipping on and off, and a sequencer inside a
skipped stretch is running. The benchmark `fe-idle-scan`
(`design-sequencer.md` §12) measures the scans.

### 6.8 The viewer's server

`cm2-panel` is a Ruby script, run with `--disable-gems` and loading code
only from its own `lib/`. Every limit below is a constant of `limits.rb`;
the viewer accepts `--limit NAME=VALUE` to shorten one, which the tests
use and the launcher never passes. It starts in seven steps, each of
which ends the process with a one-line diagnostic on its standard error
and status 1 on failure:

1. **Check its arguments and descriptors.** It takes `--channel-fd 3`,
   `--report-fd 4`, `--port PORT` and `--threejs-dir DIR`, each once
   (section 7.5). Descriptor 3 must be a stream socket
   (`BasicSocket.for_fd`, then its `SO_TYPE`), descriptor 4 the write end
   of a pipe (`File::Stat#pipe?`, and `O_WRONLY` in its `F_GETFL` flags;
   host-measurements.md §12), and PORT decimal 0 to 65,535 without
   leading zeros; the Ruby version must be 3.2 or later.
2. **Listen.** Bind a TCP socket to 127.0.0.1 at PORT, or at a port the
   system chooses for 0, and listen
   (`TCPServer.new("127.0.0.1", PORT)`); the port it reports from then
   on is the bound socket's own (`TCPServer#addr`; host-measurements.md
   §12). A port in use or not allowed ends the viewer here, with
   `cannot listen on 127.0.0.1:PORT: REASON`.
3. **Load the static content.** It reads the page's files, the
   `WEB_FILES` of `http.rb` (`index.html`, `panel.css`, `panel.js`,
   `stats.js`, `scene.js`, `orbit.js`, `shapes.js`, `picture.js` under
   `web/`), and
   the vendored
   files, its
   `THREEJS_FILES` (`three.module.js`, `three.core.js` and the four
   example modules by their release paths under `examples/jsm/`), each of
   which must have the SHA-256 that `third_party/threejs/SHA256SUMS`
   lists for it, into a frozen table keyed by the names of section 7.6.
   A name in `SHA256SUMS` is one or more segments separated by `/`, each
   segment of the characters `A-Z a-z 0-9 . _ -` not starting with a
   dot, so no segment is `.` or `..`, and no name appears twice: a line
   of another form, or a second line for a name, fails the start. The
   names the viewer reads come from its own table, never from a request
   or from `SHA256SUMS`, and `SHA256SUMS` only supplies their hashes.
   `NAMES`, the names a request may ask for, is derived: the keys of
   `WEB_FILES`, then `THREEJS_FILES`, then `model.json` and `events`;
   and so is each name's content type, from its extension (`.js`
   JavaScript, `.css` CSS, the empty name HTML, `model.json` JSON), by a
   table of extensions in which a name whose extension has no entry
   fails the start, so no file is served with a guessed type. No file is
   opened after this step (P9).
4. **Draw the token**: 16 bytes from Ruby's `SecureRandom`, which takes
   them from the operating system's random source through
   `Random.urandom` (Ruby 4.0.7, `lib/ruby/4.0.0/securerandom.rb` lines
   70-84; host-measurements.md §12), written as 32 lowercase hexadecimal
   digits.
5. **Read HELLO and the CATALOGUE** from the channel, validate them
   (section 5.4), look up the model's geometry, build `model.json`, and
   freeze it. The read after HELLO takes the CATALOGUE; any other
   message it gives, or end of file, is the first the channel loop
   relays.
6. **Report the URL**: write one line, `http://127.0.0.1:PORT/TOKEN/` and
   a line feed, with the bound port and the token, to descriptor 4, and
   close it (section 6.9). Nothing else is ever written there.
7. **Serve.** Start the acceptor's thread, and run the channel loop on
   the main thread.

**Threads.** The channel loop, on the viewer's main thread, reads one
message at a time, validates it, and stores the latest frame and the
latest state, each already rendered as an event, under one mutex, then
wakes every event stream through a condition variable. An RGB-TILE goes
into the tile table under the same mutex: the latest version of each
tile, keyed by its position, with its message's sequence number and its
`tile` event, the bytes base64-encoded once; a tile of another picture
size than the table's empties the table first, so the table never holds
more than one picture's 1,280 tiles. A STATS is stored as the latest
sample and a MICROCODE as its sequencer's latest glimpse, each rendered
as its event once, under the same mutex, so the viewer holds one sample
and at most four glimpses. A stream thread copies the latest frame,
sample, glimpses and state, and the tiles it has not written, under the
same mutex, so it never pairs a frame with another frame's state. The
acceptor admits at most 32 open connections, of which at most 8 are
event streams; it closes a connection beyond 32 at once, without reading
or answering it, and answers an event stream beyond 8 with 503 after
reading its head. A page load opens about fourteen short connections and
one stream, each short connection closing after its one response, and
browsers open about six at once to one host over HTTP/1.1 (recalled, not
checked), so the limits admit several tabs and reloads.

**The request reader** is a strict funnel; nothing else reads from a
connection:

- It reads the request head, up to the first CR LF CR LF, with a deadline
  of 5 s for the whole head and a limit of 8 KiB; a head that exceeds
  either gets 400, or no answer for a timeout, and the connection closes.
- Every byte of the head must be printable ASCII, space, tab, or a CR
  that the next byte, LF, follows; a bare CR or a bare LF is refused;
  there are at most 32 header lines; a line that starts with space or tab
  (an obsolete folded header) is refused; every header name is a token of
  RFC 9110 §5.6.2, followed directly by a colon.
- The request line is exactly `GET`, one space, a target, one space and
  `HTTP/1.1` or `HTTP/1.0`. Another method gets 405. The target is
  `/` + the run's 32-digit token + `/` + a name, compared with the token
  in constant time once its length matches; the name must be one of the
  fixed names exactly. No percent-decoding, query or fragment is accepted:
  anything else, a wrong token included, gets the same 404.
- There must be exactly one `Host` header, equal to `127.0.0.1:PORT` or
  `localhost:PORT`, the latter compared without case, or, when PORT is
  80, `127.0.0.1` or `localhost` alone, as browsers send it for the
  default port; anything else, a second `Host` included, gets 400. This
  refuses a page that reaches the port through a name the attacker
  controls (DNS rebinding).
- A request that carries `Content-Length` or `Transfer-Encoding` gets
  400: a GET has no body, and refusing one removes any doubt about where
  the next request would start.

Every response but the event stream carries `Connection: close` and ends
the connection, so each connection serves one request.

**Event streams.** A request for `events` gets status 200 with
`Content-Type: text/event-stream` and `retry: 1000`. From then on the
stream thread repeats one step: it copies the latest frame, sample,
glimpses and state under the mutex, writes the frame if this stream has
not written it, then every tile whose latest version this stream has not
written, then the sample and each glimpse if this stream has not written
them, then the state if this stream has not written it, and waits for
the next wake. Messages are told apart by their sequence numbers. The
final STATS arrives before the final STATE (section 6.5), so every
stream writes the final sample before the final state, as it writes the
final frame. A stream that
opens late or falls behind therefore receives the latest version of
each tile, once, never a tile's older versions. So a stream
always writes a frame before the state stored with it: when it starts,
when it was behind and coalesces, and at the end. `cm2-emu` sends the
final frame before the final STATE (section 6.5), and the channel loop
stores them in that order, so every stream writes the final frame before
the final state, and the page, which closes its stream on the final
state (section 6.10), has the final frame first. A stream that is behind
receives only the latest frame when it next writes, never a queue of old
ones. A write that cannot complete within 10 s ends the stream. A
comment line is written every 15 s to keep the connection alive. When
the channel reaches end of file, the server wakes every stream, which
writes what it has not yet written, the frame, then the tiles it lacks,
then the sample and glimpses, then the state; it keeps accepting streams
for 1 s, each of which receives the final frame, the tiles, the final
sample, the latest glimpses and the final state in that order, then
closes everything and exits 0.

### 6.9 Starting and ending the viewer

The launcher starts the viewer, takes its URL and ends it; `cm2-emu`
only writes to the channel it inherits (design D30; the project owner's
decision, `design-frontend.md` decision M14, §17.2). One module of the
launcher, `tools/frontend/lib/cm2fe/panel.rb`, holds the three parts,
for `cm2-launcher run`, `cm2-launcher restore` and `cm2-launcher replay`
given `-P port`, and spawns through the launcher's one spawn function,
`Process.spawn` with an argument vector and an exact descriptor map
(`design-frontend.md` §§3.5, 10.5). It takes the viewer's directory and
its time limits as arguments: the command passes the values of this
section, and the tests pass stand-in viewers and shortened limits (section
11.5).

**Start.** In the launch of `design-frontend.md` §6.8, the channels' step
and the machine's step (steps 8 and 9 there) do this with `-P`:

1. Create the channel, a socket pair (`UNIXSocket.pair`), and the report
   pipe (`IO.pipe`), close-on-exec, as Ruby makes every descriptor
   (host-measurements.md §§10, 12).
2. For a run, create `RUN/panel.log`, mode 0600, with `File::WRONLY |
   File::CREAT | File::EXCL | File::NOFOLLOW`. `cm2-launcher replay`,
   which has no run directory, gives the viewer its own standard error
   instead.
3. Spawn the viewer, before `cm2-emu`, as section 7.5 says, and close the
   launcher's copies of the viewer's channel end, the pipe's write end
   and `panel.log` at once. Every other child is spawned with
   `close_others: true`, so the viewer holds the pipe's only write end,
   and the pipe reads end of file once the viewer has closed descriptor 4
   or exited.
4. Spawn `cm2-emu serve` or `cm2-emu replay` with `-P 5` and its end of
   the channel as descriptor 5, and close the launcher's copy at once,
   whether the spawn succeeded, failed or was never tried, so the viewer
   reads end of file on the channel when `cm2-emu` closes it or exits,
   and at once when no `cm2-emu` holds it: a `machine.err` that cannot
   be opened, or a spawn that fails, leaves the viewer to read end of
   file before HELLO and exit by itself, and the launcher reaps it as it
   ends the run `launch-failed` (`design-frontend.md` §§6.8, 7.1).
   `cm2-emu` takes the channel and writes HELLO as soon as it has its
   configuration, which `serve -r` reads from the snapshot's identity
   row, before it builds or restores the machine (section 7.3), so the
   viewer's start never waits on a long restore.
5. Wait for the report in the loop, with the pipe's read end in the
   loop's `IO.select` beside the control channel (`design-frontend.md`
   §6.8, *The loop*). The launcher reads the pipe without blocking, keeps
   at most 128 bytes of it (*labelled choice:* more than twice the
   longest report, 57 bytes), and accepts the report when, within 10 s
   of the viewer's spawn, the pipe has given exactly one line,
   `http://127.0.0.1:PORT/TOKEN/` and a line feed, and then end of file.
   PORT is decimal 1 to 65,535 without leading zeros, and equal to `-P`'s
   port unless that was 0; TOKEN is 32 lowercase hexadecimal digits.
   "Within 10 s" is when the launcher reads the pipe, not when the viewer
   wrote it: a pass that comes after the limit fails the report before
   it reads, so a launcher descheduled past the limit never starts QEMU
   on a report it took late. The
   launcher then prints `cm2-launcher: panel at URL` on standard error and, for a
   run, writes the line it accepted to `RUN/panel.url`, mode 0600,
   created with `File::WRONLY | File::CREAT | File::EXCL |
   File::NOFOLLOW`. A run spawns QEMU only once it has both `ready` and
   the accepted report (`design-frontend.md` §6.8, step 9).

A report that fails ends the run before QEMU exists. The launcher acts
on it once the control channel has given `ready` or its end (below): it
sends SIGKILL to the viewer unless it has reaped it, reaps it, and ends
the run `launch-failed` through `end_run`, which sends `end` to
`cm2-emu` (`design-frontend.md` §6.8, *Failures before QEMU starts*),
with the machine's failure when the channel ended without `ready`, and
otherwise with one of four messages:

| What the launcher found | Message |
|---|---|
| no valid report from a viewer that exited by itself, as its reaped status shows | `panel: viewer exited during startup with status N; see panel.log` |
| no valid report from a viewer that a signal the launcher did not send ended, as its reaped status shows | `panel: viewer was killed by signal N during startup; see panel.log` |
| from a viewer still running: end of file without a valid line, a line not of the form, a second line or any byte after the first line, or more than 128 bytes | `panel: viewer did not report its URL; see panel.log` |
| no end of file within 10 s of the spawn | `panel: viewer not ready within 10 s` |

The line, not the close, is the proof that the viewer is ready: a close
alone means that it exited or failed before its sixth step (section
6.8), even when its exit has not been reaped yet, and the reaped status
tells an exit of its own from the launcher's SIGKILL. Signalling before
reaping is safe in every failing case, because the launcher signals only
children it has not reaped (`design-frontend.md` §6.8, *Signals*). The
launcher keeps the pipe's read end open until it has reaped the viewer:
closed at the decision, it would end a slow viewer's late report with
EPIPE, and that exit would hide the failure's real cause, such as the
10 s limit. A failed report that the launcher acts on while the run is
already ending, as after a signal before `ready`, leaves the run its own
cause: `end_run` changes nothing, and the launcher prints the viewer's
message once every child has been reaped, before the result file. A
report accepted while the run is already ending is printed and written
to `panel.url` all the same; that is harmless, since the viewer ends
with the run, and keeps the report's handling one rule. The
wait turns every startup failure of the viewer, an old Ruby, a port in
use, a vendored file whose hash does not match or a model without a
geometry row, into a failure of the run before QEMU starts, with the
viewer's line in `panel.log`. A failure of `cm2-emu` before `ready` is
the run's failure whatever the report says. One before HELLO, such as
settings it refuses, makes the viewer read end of file before HELLO and
fail only because `cm2-emu` went first (section 5.4); the launcher acts
on a failed report only once the control channel has given `ready` or
its end, which costs no time, since `cm2-emu` reads no request before
`ready`, so it sees the machine's end first (`design-frontend.md` §6.8,
*The loop*, step 5). One after HELLO, such as a recording file that
exists, ends `cm2-emu` in order: it offers the final STATE alone
(section 6.5), so the viewer reports, shows that state and exits 0. The
result then reads `launch-failed` with `panel ok`, and both are right:
the `panel` line says how the viewer ended, and the run's failure is in
the run's own lines (*Outcome*, below).

`cm2-launcher replay` has no QEMU and no result file. Its loop
(`design-frontend.md` §7.1) watches the pipe and the viewer by the same
rules, and acts on a failed report at once, since it has no control
channel: the viewer gets SIGKILL and `cm2-emu replay` SIGTERM, each
unless it has been reaped, the second as the user's first signal would
end it, and the command prints the message, less `; see panel.log`,
since the viewer's output is on its standard error, and exits 1 once
both have been reaped. A replay that fails before HELLO, such as on a
recording it refuses, makes the viewer fail for want of HELLO, so both
messages appear: the replay's own diagnostic names the cause, and the
viewer's follows from it. The replay runs while the launcher waits for
the report, a wait that holds nothing of the emulator (N2): the frames
the replay writes before the viewer reads them wait in the socket or are
dropped and counted (section 6.4), and a replay that ends first leaves
the viewer its whole 10 s, since the end wait begins only once the
viewer has reported (*End*, below).

**During the run.** The launcher reaps the viewer when it exits and
records its status, and prints nothing while the run goes on, since QEMU
may own the terminal. `cm2-emu` learns of the loss from a failed
`send()`, which raises no SIGPIPE (section 13): it stops writing for the
rest of the run, writes one line on its standard error (`machine.err` in
a run) and reports nothing on the control channel. Once every child has
been reaped, before the result file, the launcher prints one line for a
lost viewer, `cm2-launcher: panel: viewer exited with status N; see panel.log`
(`killed by signal S` in place of `exited with status N` when a signal
it did not send ended the viewer), and one for a viewer it had to signal
at the end, `cm2-launcher: panel: viewer did not exit after the run; see
panel.log`. There is no line for a viewer whose start failed, which has
had its message already, or whose machine failed first and gave the
run's message, nor for one that a second signal from the user killed,
since the user asked for that. A run directory that the launcher
created is kept, not removed after an exit status of 0, when the
`panel` word is `lost` or `killed`, so the `panel.log` the line names
is there to read (`design-frontend.md` §5.5). `cm2-launcher replay` leaves out
`; see panel.log`.

**End.** `cm2-emu` closes the channel as its run ends, after its last
flush (section 6.5, step 4). The viewer has one deadline at a time:
while its report is pending, the 10 s from its spawn (*Start*); once the
launcher has accepted the report and reaped `cm2-emu`, whichever comes
last, the end wait, which gives the viewer 2 s to exit by itself, then
sends SIGTERM, gives it 2 s more, counted from when SIGTERM went out, so
a pass that comes late never shortens them, then sends SIGKILL, and
reaps it. The loop's wait ends no later than the next deadline, so each is acted on
when it falls (`design-frontend.md` §6.8, *The loop*). A `cm2-emu` that
ends before the viewer has reported therefore takes nothing from the
viewer's start: its messages wait in the socket (section 6.4), the
viewer reads them once it serves, and the end wait begins at the report.
A second signal from the user sends SIGKILL to every child the launcher
has not reaped, the viewer included (`design-frontend.md` §6.8,
*Signals*). The run ends when QEMU, `cm2-emu` and the viewer have all
been reaped. A launcher that dies leaves the viewer running, in its own
process group, only until `cm2-emu` closes the channel or exits; the
viewer then serves 1 s more and exits (`design-frontend.md` §6.8, *When
the launcher dies*).

**Outcome.** The result's `panel` line comes from how the viewer ended,
never from the order in which the children exit: `none` without `-P`,
and whenever no viewer was started, as when the launch failed before
the viewer's spawn or the spawn itself failed; `ok` when the viewer
exited by itself with status 0, which it does only at end of file
between messages after HELLO (section 5.4); `lost` when it exited by
itself with another status, or died of a signal the launcher did not
send; `killed` when a signal the launcher sent ended it. The reaped
status decides: the viewer was killed when it died of a signal whose
number the launcher sent it. A signal that went out proves nothing by
itself, since `kill()` succeeds on a process that has exited and not
been reaped.
`cm2-emu` closes the channel before it reports its warnings and `end`
(section 6.5), with writes that block while the launcher does not read,
so a viewer that has served the end and exited 0 can be reaped first;
its line is still `ok`.

The launcher takes two things from the viewer, and passes neither to
`cm2-emu`: the report, which it accepts only in the fixed form above and
only prints and writes to `panel.url`, and the exit status, which sets
the `panel` word (P5).

### 6.10 The page

`index.html` holds no style of its own and one inline script, an import
map, before anything else that loads a module:

```html
<script type="importmap">{"imports":{"three":"./three.module.js"}}</script>
<script type="module" src="panel.js"></script>
```

It links `panel.css` and loads `panel.js` as an ES module. The vendored
example modules import three.js by the bare name `three`, as released;
the map resolves that name against the document's URL, `/TOKEN/`, to
`/TOKEN/three.module.js`, so the map's text is the same for every run
and its hash is a constant of the policy (sections 7.6, 10.2). The
page's own modules import by relative paths:

| Module | Imports |
|---|---|
| `panel.js`: start, the run's events, the page's layers and text | `./stats.js`, `./scene.js`, `./picture.js` |
| `stats.js`: the speed, rates, shares, formats and the feed, pure functions | nothing |
| `scene.js`: renderer, scene builders, lights, glow, controls | `./three.module.js`, `./examples/jsm/postprocessing/UnrealBloomPass.js`, `./orbit.js`, `./shapes.js` |
| `orbit.js`: the camera's placement, pure functions on arrays | nothing |
| `shapes.js`: the checks of the model's numbers, pure functions | nothing |
| `picture.js`: the framebuffer's card, with the tile events' checks and their conversion to RGBA as pure functions | nothing |
| `three.module.js` | `./three.core.js` |
| `UnrealBloomPass.js` | `three`, `./Pass.js`, `../shaders/CopyShader.js`, `../shaders/LuminosityHighPassShader.js` |
| `Pass.js`, `LuminosityHighPassShader.js` | `three` |
| `CopyShader.js`, `three.core.js` | nothing |

Every import of three.js, by the bare name or by the relative path,
resolves to the one URL `/TOKEN/three.module.js`, so the page and the
bloom pass share one instance of three.js. The page:

1. **Loads `model.json`** and refuses a document whose `format` is not
   `cm2-panel-model 6`, with a message.
2. **Builds its layers** over the view, the top bar, the strip, the
   drawer, the View popover and on a machine with a framebuffer the
   picture's card, as `design-panel-page.md` §6 specifies them: the
   identity and the configuration as text set through `textContent`,
   never as markup. The page has no knowledge of the CM-2 beyond what
   the document says.
3. **Creates the view** (section 6.11). A browser without WebGL 2 or
   without a colour-renderable floating-point format gets a message that
   names what is missing; the text and the run's numbers work without
   the view.
4. **Opens `EventSource("events")`.** A `frame` event's duties are
   decoded from base64 into a `Uint8Array`; a frame whose length is not
   `lights`, or whose `running` is not an integer from 0 to
   2^`sequencers` − 1, is ignored and counted. The duties and the
   running mask go to the view's `setFrame()`, its one entry for frames
   (P11), which turns duty d into the light's radiance (section 6.11;
   reading D2) and lights each tile lamp whose sequencer runs (reading
   L6). `stats` and `microcode` events go to `stats.js`, which derives
   every number the layers show (`design-panel-page.md` §§6.2-6.5, 7.2).
   The final `state` event closes the `EventSource`, so a tab left open
   never retries against a later run on the same port; the server writes
   the held frame and the final sample before it (section 6.8), so the
   page draws the held lights and the run's average first.
5. **Shows the framebuffer's picture** when `machine.framebuffer` is
   true, in a card over the view's corner (`design-panel-page.md`
   §6.8): a 2D canvas, created by
   `picture.js`, which needs no WebGL and is no part of the scene
   (P11). A `tile` event draws its 32 × 32 pixels with `putImageData()`,
   from RGBA bytes the page computes from the tile's colours. Before it
   resizes or draws, the page checks the event against fixed bounds:
   `w` and `h` one of the two picture sizes, `x` and `y` multiples of
   32 inside them, exactly 3,072 decoded bytes. An event that fails is
   ignored and counted, as a malformed frame is, so it costs one tile,
   never an allocation the bounds do not allow. A tile whose picture
   size differs from the canvas's resizes the canvas, clearing it. No
   byte of a tile reaches the document as text, markup or a URL, and a
   canvas filled from an array loads no image resource, so the policy's
   `img-src 'none'` stays (section 7.6).
6. **Renders on `requestAnimationFrame`** only when something has
   changed since the last render: a frame, the camera, a switch or the
   window's size. A paused or ended run costs no drawing.
7. **Takes input** on the canvas: drag to orbit, wheel to zoom,
   double-click to return to the start view. Two switches in the page's
   View popover, check boxes whose state the page reads at start since a
   browser may restore it on a reload: one tints each section's lights so
   a ganged machine's sections can be told apart, unchecked by default;
   one draws the glow, checked by default. The same popover says that the
   room, the DataVault, the display and the front end are decoration and
   show nothing of the machine, which only the lights and the Status
   panel's lamps show.
8. **Reports** the speed, the run's state and its reason, and in its
   Diagnostics tab the frames dropped, the last frame's sequence number,
   cycle and modeled time and whether it is held, the drawing buffer's
   size and pixel ratio, on a machine with a framebuffer the tiles drawn
   and the tile events ignored (`design-panel-page.md` §6.1); and a
   message when the view cannot be created, its graphics
   context is lost or drawing a frame throws. A lost context stops the
   drawing and asks for a reload, and a failed frame stops it and names
   the error; the page does not rebuild the scene itself. The "held" row
   reads "yes" at the end of a run and also during one, after a held
   frame of a change of the running sequencers, until the next frame of
   duties; "frames dropped" counts a change that the channel dropped and
   offered again once for each drop (section 6.3).

### 6.11 The scene

The view is built once from `model.json` and then changes in two ways
only: the lights' radiance, with each frame and the tint switch, and the
camera, with input. Every value below that is not in `model.json` is a
constant of `scene.js`, labelled as a display choice in its comment and
listed with its start value at the end of this section: the camera's
response, the resolution and the controls' speeds.

**The renderer.** The page creates the canvas's WebGL 2 context itself,
with `antialias`, `depth`, `stencil` and `alpha` false and
`powerPreference` `"high-performance"`, because the scene is drawn into
the renderer's own multisampled target and the canvas only receives the
final pass. It enables `EXT_color_buffer_float`, or failing that
`EXT_color_buffer_half_float`, the two extensions three.js itself enables
at its start and takes as support for half-float targets
(`three.module.js:4102-4105`, `:18051`). If `getContext("webgl2")`
returns null, or neither extension is available, it stops with the
message of section 6.10, step 3. Otherwise it installs the tone curve
(below) and creates
`new THREE.WebGLRenderer({ canvas, context, antialias: true, depth:
true, outputBufferType: THREE.HalfFloatType })`. With a half-float output
type, three.js r186 draws the scene into a half-float target with four
samples, runs the passes given to `setEffects()` on single-sampled
half-float targets, and applies the tone curve and the sRGB encoding in
one final pass to the canvas (`WebGLOutput`,
`third_party/threejs/three.module.js:4710-4960`). The page sets
`THREE.CustomToneMapping`, the exposure, sRGB output, and shadows with
`THREE.PCFShadowMap`, updated only on request. There is one rendering
path: every browser that draws the scene draws it this way, and no
reduced mode exists to test.

On every resize, and when the device's pixel ratio changes as the window
moves to another display (a `matchMedia` query on the resolution), the
page sets the pixel ratio to the smallest of the device's ratio,
`PIXEL_RATIO_MAX` and √(`PIXEL_BUDGET` / (width × height)) for the
canvas's size in CSS pixels, so the drawing buffer never exceeds the
budget, and sets the renderer's size, the camera's aspect, its vertical
field of view and its near plane. The vertical field is `verticalFov()`
of `orbit.js`: `fov_deg`, or more on a canvas so narrow that the
horizontal field would fall below `min_hfov_deg`, 2 · atan(tan(`min_hfov_deg`
/ 2) / aspect). On a wide canvas the picture is THIELPH's framing; on a
narrow one, such as a window whose information column leaves a tall
canvas, the view widens upward and downward and the display stays in
the picture.

**Materials and patterns.** Each entry of a `materials` table becomes
one `MeshStandardMaterial` with its color, roughness and metalness, or,
when it has a `clearcoat`, one `MeshPhysicalMaterial` that adds the
clear coat and its roughness over the same base, with the base's
`specularIntensity` its `base_specular`, and nothing else. The page
refuses, with a message, a clear coat without its roughness, which the
model format requires (three.js would warn and draw a mirror-smooth
coat, of roughness 0), a `clearcoat_roughness` or `base_specular`
without a clear coat, which a `MeshStandardMaterial` would silently
ignore, and any of the three outside 0 to 1. A
material with a `transmittance` t is a *tinted sheet*: each pixel it
covers becomes the light it reflects, computed as for any surface, plus
t times what was drawn there before it. three.js's own transparency
would scale the reflections by the opacity too, and dim the lamps'
reflections on the window, so the page sets the material transparent
with opacity 1 − t and `THREE.CustomBlending`, the source factor one and
the destination factor one minus the source alpha: the material writes
its reflected light whole and its alpha as 1 − t. A sheet costs what
any surface costs, one shading of its pixels (section 15.22). The page
refuses, with a message, a t outside `TRANSMITTANCE_MIN` = 0.01 to 1:
the lights behind the window are drawn at their radiance divided by t
into half-float targets, whose largest value is 65,504, and past it a
colour turns infinite and the tone curve makes it NaN; at the bound a
lit light draws `LED_RADIANCE` / 0.01 = 20,000, which leaves room for
light that adds up in a pixel. A
material with a pattern takes white as its color and a
`map` that the page computes into a `DataTexture`, in the sRGB color
space, from the two colors: a `stripes` pattern is 64 texels along its
axis and 1 across, the pattern's color filling the first `fill` × 64 of
them; a `grid` pattern is 256 by 256 texels, the pattern's color filling
a border on two adjacent sides, (`line_m` / cell) × 256 texels wide on
each axis, so the floor's 6 mm seams are 2.5 texels wide; a `dots`
pattern is one cell of the hexagonal packing, `DOT_TEXELS` = 64 texels
across one pitch and 64√3 texels down two rows, holding a dot at each
corner and one at its centre, each texel's share of the pattern's color
its coverage by the nearest dot. Textures wrap, are mipmapped and
filtered anisotropically at up to 8 times, so the fine mesh, the
gratings and the floor's seams do not shimmer, and repeat once per
`period_m`, per cell or per pitch and two rows of dots, on UVs that the
geometry builders give in metres (section 5.5). A `DataTexture` is built from a typed array, which the
policy's `img-src 'none'` does not touch (section 7.6). A material has
no emissive term (P11).

**Geometry.** Six builders, one per kind of part or solid, one for the
room's box and one for the lamps, and nothing else creates a mesh but
the lights' layer:

- **`box`**: a `BoxGeometry` of the box's size, moved to its centre, with
  one material per face in three.js's face order (+x, −x, +y, −y, +z,
  −z), each the face's entry of `face_materials` or the default; a box
  whose six faces share one material takes that material alone, so it
  draws in one call rather than six. Its UVs
  are rewritten in world metres, on the axes of section 5.5. Patterns
  therefore line up across adjacent parts, and two coplanar faces of one
  material draw the same texels, so where they coincide no flicker can
  show.
- **`prism`**: a `BufferGeometry` the page generates: the profile, made
  counter-clockwise, triangulated by three.js's `ShapeUtils` into the
  two caps, and one quad for each of its edges, whose normal points
  out of the profile; all of one material, so it draws in one call.
  Its UVs are world metres, each face taking the axes of the box face
  its normal is nearest to. Before building, the page refuses an
  unknown axis or material, a profile that is not a simple polygon of 3
  to `PRISM_POINTS_MAX` = 64 points (`profileProblem()` of `shapes.js`:
  each point two coordinates, no edge of no length, none doubling back
  on the one before it, no two edges that are not neighbours sharing
  any point, and an enclosed area), and a span that is not two
  coordinates in increasing order, whose caps would face inward. A
  coordinate, here and in a label's center and a repeat's step, is a
  finite number at most `COORDINATE_MAX` = 100 m from 0, so nothing
  the page derives from one overflows a 32-bit float.
- **`label`**: a plane of `size_m` facing its `facing`, whose material
  is a clone of the part's material with a `map` the page draws: a
  canvas of the label's proportions, `LABEL_HEIGHT_PX` = 256 pixels
  tall or, for a wide label, `LABEL_WIDTH_MAX` = 1,024 wide, filled
  with the material's colour, the lines stacked on it `LABEL_LINE_GAP`
  = 0.3 of a line's height apart and centred as a block, each centred
  across in its colour, font and weight, a line too wide for the label
  condensed to fit; the texture is in the sRGB colour space and the
  clone's colour is white, so the label shows the material's colour
  behind its text. The rectangle is never cut out around the text: a
  cut-out's coverage fades in the texture's smaller mipmaps until
  small text vanishes. The text is set with the canvas's `fillText`,
  never as markup. Before building, the page refuses an unknown facing,
  font or weight, a material with a pattern or a transmittance, a
  center that is not three coordinates, a size that is not two
  lengths above 0 and at most `LABEL_SIDE_MAX` = 1 m, and lines that
  are not a list of 1 to `LABEL_LINES_MAX` = 8, each a text of 1 to
  `LABEL_TEXT_MAX` = 64 characters, a colour `#rrggbb` and a height
  above 0 and within the label. The page looks up a part's kind, a
  prism's axis and a label's facing among its own tables' names
  only, through `Object.hasOwn`, so a name every object inherits,
  such as `constructor`, is unknown, not a lookup into the prototype,
  and it puts a document's value into a message as JSON unless it is a
  string, so a malformed value gives a `ViewError`, not a `TypeError`.
  A pattern is an object, each of its lengths a number from
  `LENGTH_MIN` = 0.1 mm to `COORDINATE_MAX`, a grid's `cell_m` exactly
  two of them, a stripe's fill from 0 to 1, and a `dots` pattern's
  diameter at most its pitch.
- **`ring`**: a `BufferGeometry` the page generates, with one group per
  face in the order inner, outer, top, bottom, start, end, and one
  segment per 2° of arc or less. At angle φ a point at radius r is at
  (r sin φ, y, r cos φ). The inner face's normals point to the axis, the
  outer face's away from it, the top's up, the bottom's down, and the end
  faces' along the arc's tangent, outward. Its UVs are those of section
  5.5, so the DataVault's tile grid starts at its start edge and its
  base.
- **The room**: the box builder on the room's box, with the floor's,
  the walls' and the ceiling's materials cloned with
  `side: THREE.BackSide`, so it is seen from inside; it receives shadows
  and casts none. The floor's and the ceiling's grids start at x = z =
  0, as every pattern does.
- **The lamps**: one `InstancedMesh` of a plane `size_m` across, one
  instance per entry of `centers`, 1 mm below the ceiling and facing
  down, with a `MeshBasicMaterial` of `color` times `radiance`, built
  once. A lamp fills one panel of the ceiling's grid, since
  `room_document()` sizes and places it from that grid (section 5.7).

A part with a `repeat` becomes one `InstancedMesh` of its geometry,
with one instance at each offset its rows give, after the page checks
that the rows are at most `REPEAT_ROWS_MAX` = 4, enough for a move and
a mirror image on each axis, every row's count a whole number from 1
and every step three coordinates, and that the copies number at most
`REPEAT_COPIES_MAX` = 4,096. Before building any part the page checks
the scene's budget: the cabinet's parts and the room's solids are
lists, together at most `PARTS_MAX` = 512, at most `LABELS_MAX` = 32 of
them labels, each a canvas. Every part and solid receives shadows, and
every one but a
label, a film on another surface, casts them. The cabinet's
enclosure and the camera's bounds are not drawn.

**Lighting.** Two sources, each doing what the other cannot:

- **The room's reflections**, for the soft, even light of a ceiling of
  lamps, and for the lamps' reflections in the glossy panels, windows
  and screens, which photographs of the machine under room lights show.
  At start, the page builds a second, small scene: the room's box seen
  from inside, each face a `MeshBasicMaterial` of its material's color
  times `ambient`, and the lamps as drawn. `PMREMGenerator.fromScene()`
  renders it from the orbit's target into a prefiltered environment map
  of `ENVIRONMENT_SIZE` texels a side, which becomes the main scene's
  `environment`; the small scene is then disposed. Every material takes
  its diffuse and specular light from it, and a clear coat its own
  sharper reflection.
- **The shadow light**, for the shadows that set the cabinet and the
  DataVault on the floor, which the environment cannot cast: one
  `SpotLight` with the table's position, target, color, intensity in
  candela and penumbra, and `angle` the table's `half_angle_deg` in
  radians (three.js measures it from the axis, bounds it by π/2 and
  gives the shadow camera twice it as its field of view, here 100°),
  and a shadow map of `SHADOW_MAP_SIZE`
  texels a side softened by `SHADOW_RADIUS`. Nothing in the scene moves,
  so the shadow map is drawn once, when the scene is built
  (`renderer.shadowMap.autoUpdate` false, `needsUpdate` set once).

There is no other light: no ambient or hemisphere light, and no light
from the LEDs onto their surroundings beyond the glow.

**The lights.** One `InstancedMesh` of discs `led.diameter_m` across,
16 segments, one instance per entry of `lights`, at its face's centre
plus `(columns_m[column] − mean(columns_m)) · right −
(rows_m[row] − mean(rows_m)) · up`, facing along the face's normal; the
face's centre lies `FACE_STANDOFF` in front of the dark interior and
3 mm behind the window's outer face (section 5.6). The disc carries a
vertex color, 1 at its centre and `LED_RIM` at its rim, for the dome's
brighter middle. Its `MeshBasicMaterial` uses vertex colors and additive
blending, and is transparent, without depth writes: three.js draws
transparent objects after the opaque ones, so each instance adds its
light to the interior already drawn behind it, and a disc still tests
depth, so the cabinet hides the lights of its far side. The mesh's
`renderOrder` is −1, so it draws first among the transparent objects
and the windows, tinted sheets, draw over it: each pixel of a window
shows the window's reflection of the room plus `transmittance` times
the lights and the interior behind it, so the lamps' reflections lie
over the lights, as on the window of a real door. Instance i takes, in
linear RGB,

```text
radiance_i = (LED_RADIANCE · (d_i / 255) · lit_i + unlit_i) / t
```

where `lit_i` is `led.color`, or with the tint on the color of the
light's section, `unlit_i` is 0, or with the tint on `TINT_UNLIT` times
the section's color, and t is the `transmittance` of the material that
`led.seen_through` names, the window. Through the window a light
therefore shows `LED_RADIANCE` times its duty and color, whatever the
tint: the window changes how dark the doors look and how the room
reflects in them, never a lit light's brightness, its core's red or its
halo, which the glow takes from the same radiance times t, the light
that passes the window. The page refuses a `seen_through` that names no
material with a transmittance, with a message. An instance of radiance
0 adds nothing to any pixel, so an unlit light is invisible by construction (reading D7),
with no unlit color to tune; a position the machine lacks has no
instance at all; and radiance is linear in duty (reading D2).
`setFrame()` records the duties and the running mask, and the next
render writes the instance colors, 4,096 × 3 floats at most, once per
animation frame.

**The Status lamps.** A second `InstancedMesh` of the same discs, one
instance per entry of `status_lamps`, the switches' and then the
tiles', each scaled to its `diameter_m`, at its `center` and facing +z.
No window lies in front of them, so the mesh is drawn with the glow's
material, whose color is t, in the scene and in the glow alike, on
layer 0 and `GLOW_LAYER`, `renderOrder` −1: lamp i takes, in linear
RGB,

```text
radiance_i = (on_i ? LED_RADIANCE : 0) · lit_i / t
```

where `lit_i` is `led.color`, or with the tint on the color of its
sequencer's section, and `on_i` is a switch lamp's `lit` or, for a tile
lamp, bit `sequencer` of the last frame's `running`. A lit lamp thus
shows the radiance of a fully lit chip light; an unlit lamp adds
nothing, so a tile lamp is unseen while dark and a switch lamp shows its
unlit dome (reading L6). The same function writes both meshes' instance
colors, so the light layer stays their only writer (P11). The page
refuses a `status_lamps` without its two lists, with more than four
lamps in either, or with a lamp whose sequencer, centre or diameter is
malformed, a switch lamp whose `lit` is not a boolean or a tile lamp
with a `lit`, with a message.

**The camera's response.** The glow is a blur of the lights and the
Status lamps alone, the lights as seen through their window. With it on,
the renderer's effects are two passes; with it off, none.

1. *The glow's source pass*, the page's own, draws into a half-float
   target of the drawing buffer's size, with a depth buffer and 4
   samples a pixel, as many as the scene's own target has
   (`three.module.js:4717`), so a disc smaller than a pixel covers the
   same share of each pixel in both. three.js resolves the samples into
   the target's texture at the end of each render into it
   (`three.module.js:17831-17836`), which is what the bloom reads; the
   depth is not resolved, since nothing reads it. The pass draws
   first the depth of the occluders, with a depth-only override
   material, then the lights' and the Status lamps' meshes with an
   override material, the glow's material: a copy of the lights'
   material whose color is the window's transmittance, so that each
   light's disc carries the radiance that passes the window, and each
   lamp, which the scene draws with the same material, the radiance the
   scene shows. Camera layers choose what each draw takes: every
   occluder is on layer 1 and the two meshes on layer 2, each as well as
   the default layer 0, which the scene's own pass draws. An occluder is a
   whole solid none of whose materials is a tinted sheet; the solids
   hide the lights they hide in the scene, the DataVault among them from
   some views, and the windows, which pass the lights, are left out of
   the depth. The rule works per mesh, not per face, so a window slab's
   panel rim, 4 mm deep, is left out with its door face: a light within
   a few millimetres of a door's edge, seen at a grazing angle past the
   rim, keeps its halo though the rim hides its disc in the scene. At
   such angles the discs, parallel to the door, are nearly edge-on, so
   the halo they leak is negligible.
2. *`UnrealBloomPass`*, constructed with `GLOW_STRENGTH` and
   `GLOW_RADIUS` (its threshold, 0, is unused), its high-pass material
   replaced by one of the page's own that copies the source target
   unchanged. The page reaches the material through the pass's
   `materialHighPassFilter`, an internal field, declared under the
   module's "internals" and read by its `render()` as the material of
   its first step, not part of the pass's documented interface. So the
   page refuses to start, with a message, unless the field holds a
   shader material when the pass is built, and a static test checks
   that `render()` assigns it to its quad exactly once (section 11.5): a
   release that renames the field fails loudly rather than blurring
   the whole picture. As r186 implements the rest
   (`examples/jsm/postprocessing/UnrealBloomPass.js`): five blur levels
   at half resolution and below, each half the size of the one before,
   with Gaussian kernels of radius 6 to 22 texels; their sum, weighted by
   factors from 1.0 down to 0.2 that the radius shifts toward the wider
   levels, times 3 × strength, is added (one, one) to the scene.

The pass is exactly linear in the lights' radiance: a light's glow is
proportional to its radiance and therefore to its duty, and the room,
its lamps included, adds nothing to it. Since the scene's blending is
additive and the source target has the scene's samples, the halo is
the one a blur of the whole picture would give the lights, to
half-float rounding and but for the window rims' leak above, without
the veil such a blur lays over everything else (section 15.15). The bloom writes back into the scene's multisampled
target, and then the final pass applies the exposure (`EXPOSURE`) and
the tone curve to the whole picture, as film would.

The tone curve is the page's own, installed as three.js's custom curve:
before it creates the renderer, the page replaces, in
`THREE.ShaderChunk.tonemapping_pars_fragment`, the chunk's one line
`vec3 CustomToneMapping( vec3 color ) { return color; }`
(`three.module.js:499`) with

```glsl
// Hue-preserving: scale the colour by its largest channel's Reinhard.
vec3 CustomToneMapping( vec3 color ) {
	color *= toneMappingExposure;
	return color / ( 1.0 + max( color.r, max( color.g, color.b ) ) );
}
```

and stops with a message if the line is not there. Dividing every
channel by the same number keeps their ratios, so a lit core stays the
LED's red at any radiance, as the colour photographs show it (reading
D2; manual §11.4, "Appearance"). The curves three.js ships fade bright
colours toward white: for `led.color` at radiance 60 and exposure 0.85,
AgX gives sRGB (255, 246, 238) and the neutral curve (255, 241, 241),
both nearly white, where this curve gives (253, 36, 18), the LED's red
(computed from the curves' shader code, `three.module.js:499`, with a
scratch transcription). The price is that nothing desaturates: a lamp
seen directly stays its own tint, and brightness above the curve's knee
shows only in the glow, so cores of duty 128 and 255 differ by under 1%
in the picture while their halos differ by a factor of two.

**The camera.** The orbit's state is an azimuth φ (from +z toward +x), an
elevation θ, and a requested distance; the target T is the enclosure's
centre. `placeCamera()` in `orbit.js`, a pure function of the state and
`model.json`'s geometry, returns the camera's position:

1. *Floor*: θ′ = max(θ, floor(φ)). For each `ring` with inner radius
   r₁, outer radius r₂, top y₂ and arc [s, e], let top = y₂ + m,
   δ = asin(m / (r₁ − m)), defined since r₁ > 2m (section 5.7,
   condition 5), and θ_r = atan((top − T_y) / ρ), with
   ρ = r₁ − m if top ≥ T_y and ρ = r₂ + m if not: the lowest elevation
   at which the ray from T passes above the ring grown by m at every
   radius it covers. Let a = max(0, |φ − c| − w), with c = (s + e) / 2
   the arc's centre, w = (e − s) / 2 + δ the grown arc's half-width, and
   |φ − c| the angle between φ and c around the circle, from 0° to
   180°, so that an arc may cross 0°: a is 0 over the grown arc and the
   angle to its nearer end outside it. The ring's
   floor is θ_r − (θ_r − θ₀) · min(1, a / `elevation_ramp_deg`), with θ₀
   the lowest elevation; floor(φ) is the greatest of θ₀ and every ring's
   floor.
2. u = (cos θ′ sin φ, sin θ′, cos θ′ cos φ), the unit ray from T.
3. *Leave*: where the ray leaves the enclosure grown by m on every side,
   the smallest positive (bound − T_k) / u_k over the three axes, taking
   the upper bound where u_k > 0 and the lower where u_k < 0.
4. *Stop*: where the ray leaves the bounds, computed as in step 3.
5. The distance is min(max(requested, leave), stop), and the position
   T + distance · u. The layout conditions of section 5.7 make leave
   smaller than stop for every reachable direction.

The grown box contains every point within m of the box, and the grown
sector contains every point within m of the ring, the angle δ covering
m at every radius from r₁ − m out. A ray at θ′ ≥ floor(φ) never enters
a grown ring: over the ring's grown arc its height at every radius the
grown ring covers is at least top, and outside the grown arc it does not
pass through the sector at all. A camera beyond leave is outside the
grown enclosure, and one inside the bounds is at least m from every box
solid and every wall (section 5.7, conditions 1 and 4). So the camera is
at least m from every surface. Each placement is a fixed sequence of
arithmetic, one floor per ring and two box exits, with no loop that
depends on the geometry beyond the rings, and runs only when the camera
moves.

The placement is continuous. The floor is continuous and piecewise
linear in φ, ramping over `elevation_ramp_deg` of azimuth from θ₀ to
θ_r; the distance at which a ray from a point inside a box leaves it is
continuous in the ray's direction; and min and max of continuous
functions are continuous. So orbiting toward the DataVault at a low
elevation raises the camera smoothly over its arc instead of pulling it
in front of it, and the camera comes back down past the arc, since the
requested elevation persists.

Input changes the state: a drag turns φ by `ORBIT_RADIANS_PER_PIXEL` per
pixel of horizontal motion and θ by the same per pixel of vertical
motion, θ clamped to `elevation_deg`; the wheel sets the requested
distance to the present distance times exp(`ZOOM_PER_WHEEL_UNIT` ×
deltaY), clamped to `distance_m`, so a zoom always moves the camera from
where it is; a double-click returns to `start`. The requested distance
and elevation persist while the camera orbits, so the camera comes back
out, and down, when what held it has passed. The near plane's distance
is 0.9 × m / √(1 + tan²(fov/2) · (1 + aspect²)), with fov the vertical
field `verticalFov()` gives, so its corners, the
farthest points of the near plane from the camera, stay within m of it;
the far plane is at 40 m, past the room's diagonal of 14.7 m.

The orbit keeps the cabinet in the middle of the picture, where THIELPH
has it left of centre; the start view matches the photograph's angle and
height, not its framing, since a target off the cabinet's axis would
break the closed forms above.

*Worked example*, with m = 0.1, T = (0, 0.7875, 0), the DataVault's
body (r₁ = 1.9, r₂ = 2.65, y₂ = 1.1, arc 15° to 105°) and the bounds of
section 5.7. For the body, top = 1.2 ≥ T_y, δ = 3.185°, θ_r =
atan(0.4125 / 1.8) = 12.907°, and the grown arc is 11.815° to
108.185°; the base, top 0.22, has θ_r = −11.913°, below θ₀ = −10°, and
never raises the floor. Values are given to three decimals.

| State | Floor; θ′ | Leave | Stop | Distance | What happens |
|---|---|---|---|---|---|
| start: φ = −38°, θ = 10°, 5.2 m | −10°; 10°; u = (−0.606, 0.174, 0.776) | 1.045 (through z, 0.811 / 0.776) | 8.118 (the bounds' front, 6.3 / 0.776) | 5.200 | THIELPH's view, the camera at (−3.153, 1.690, 4.035) |
| the same, zoomed out to 9 m | the same | 1.045 | 8.118 | 8.118 | stops 0.1 m short of the front wall, at (−4.922, 2.197, 6.300) |
| φ = 8°, θ = 0°, 5 m | 4.168° (a = 3.815°, 38% of the ramp); 4.168° | 0.821 | 6.379 | 5.000 | rising over the ramp, which reached θ = 0° at φ = 6.180°; the camera at (0.694, 1.151, 4.938) |
| φ = 60°, θ = 0°, 5 m | 12.907°; 12.907°; u = (0.844, 0.223, 0.487) | 0.961 (through x) | 4.383 (the bounds' right side, 3.7 / 0.844) | 4.383 | over the DataVault: at r = 1.8 the ray is at y = 1.200, the grown top; the camera at (3.700, 1.767, 2.136) |
| φ = 60°, θ = 30°, 5 m | 12.907°; 30°; u = (0.750, 0.500, 0.433) | 1.081 (through x) | 3.725 (the bounds' top, 1.8625 / 0.5) | 3.725 | below the ceiling, the camera at (2.794, 2.650, 1.613) |

**The page's constants**, display choices; those of the camera's
response are tuned by eye against the photographs with the procedure of
section 11.7, and the values are where tuning starts:

```js
// The look of a lit light and of the picture: display choices, tuned by
// eye against photographs of the machine.
const LED_RADIANCE = 200;        // a lit light's radiance seen through its
                                 // window, times its color
const LED_RIM = 0.35;            // the lens's rim against its centre
const SECTION_COLORS = [0xff2412, 0x2fd84a, 0x3a7cff, 0xffd21a];
const TINT_UNLIT = 0.05;         // an unlit light's radiance seen through
                                 // its window, tint on
const EXPOSURE = 0.85;
const GLOW_STRENGTH = 0.01;
const GLOW_RADIUS = 0.3;
const ENVIRONMENT_SIZE = 256;
const SHADOW_MAP_SIZE = 2048;
const SHADOW_RADIUS = 3;
const PIXEL_RATIO_MAX = 2;
const PIXEL_BUDGET = 3840 * 2160;
const ORBIT_RADIANS_PER_PIXEL = 0.006;
const ZOOM_PER_WHEEL_UNIT = 0.0015;
```

The glow's numbers interact with `LED_RADIANCE`: with these values, a
lit light seen from the start view covers about 1.8 by 1.8 pixels of the
drawing buffer at the budget, its core's red is 200 before the curve,
and its halo's peak about 0.1, spreading over a few pixels, and about
0.15 where a strip's halos overlap (estimate, from the pass's Gaussian
kernels, whose σ is a third of their radius, and its weights). The halo
lies on the dark window, whose own radiance, its reflection of the room
and a fifth of the near-black interior, is about a hundredth except
where a lamp reflects in it, so the halo shows there even where the
walls are brighter. If the halos are too weak or too strong,
`GLOW_STRENGTH` alone changes them; the cores, at the curve's knee,
barely change with `LED_RADIANCE`.

### 6.12 Worked example

One section, two lights A and B, power-up at cycle 0, latches dark.
Strobes come at cycles 100 (A lit, B dark), 160 (A dark, B lit) and 400
(both lit). The panel samples at 300 and 600.

| Event | `lit_before` A, B | latch A, B | `latched_at` |
|---|---|---|---|
| power-up | 0, 0 | dark, dark | 0 |
| strobe at 100: fold 100 cycles under dark, dark | 0, 0 | lit, dark | 100 |
| strobe at 160: fold 60 cycles under lit, dark | 60, 0 | dark, lit | 160 |
| read at 300 | totals 60 + 0, 0 + 140 | | |
| strobe at 400: fold 240 cycles under dark, lit | 60, 240 | lit, lit | 400 |
| read at 600 | totals 60 + 200, 240 + 200 | | |

The first sample (t = 300) gives no frame. The second covers 300 cycles:
A's total rose from 60 to 260, a share of 200/300, duty
(255 · 200 + 150) / 300 = 170; B's from 140 to 440, the whole frame, duty
255. A cycle-by-cycle count agrees: A was lit in cycles 100-159 and
400-599, B in 160-599.

### 6.13 A framebuffer view

The framebuffer (manual §11.3) is a part of the I/O system, which
`design-framebuffer.md` models, with a renderer that turns the board's
state into a picture between steps and inspection functions that serve
it through the handle (its §§6.12, 7.4). A view of it fits this
architecture with no change to the rules: the panel reads the picture
through the draining accessor, as it reads the lights, and compares it
with what it last sent, so nothing in the machine is cleared or marked
for the view.

The picture travels on this document's socket stream, as the tiles of
32 × 32 RGB pixels that changed, the project owner's choice
(`design-framebuffer.md` decision Q1, its §16.2). A 1,280 × 1,024 frame
in 32-bit colour is 5 MB, 150 MB/s at 30 frames a second, a rate at
which option B of section 15.1, a shared segment, would pay for its
mechanism; cm2 draws a framebuffer frame in seconds, not thirtieths of
one, so the changed tiles carry every change soon after it is made with
no second channel (`design-framebuffer.md` §§12.1, 15.7). As for the
lights, the emulator never waits, and the viewer has no data path into
the machine.

This document specifies the view: the RGB-TILE message and HELLO's
`flags` bit 1 (section 5.4), `model.json`'s `framebuffer` (section 5.5),
the picture step (section 6.3), the send buffer (section 6.4), the
viewer's tile table and `tile` events (sections 6.8, 7.6), the page's
card (section 6.10; `design-panel-page.md` §6.8), and their failures,
security, tests and costs
(sections 9.1, 10, 11, 12). `design-framebuffer.md` specifies the
picture, its renderer and its inspection functions (its §§6.12, 7.4),
and summarizes the view in its §7.5.

## 7. Interfaces

### 7.1 The array side

The lights are built into the array (`src/array/lights.c`). The step
driver calls their receive, commit and discard as section 6.1 orders, and
`cm2_array_create()` allocates and charges their state; no caller
supplies anything for them, and `cm2_array_params_t` does not change.

Two step functions serve them:

```c
/* The cycle of the bundle the step executes; below 2^63. */
uint64_t	array_step_bundle_cycle(const array_step_t *step);

/*
 * Block b's light inputs in the step's cycle (section 6.1), as the chips'
 * global drive wrote them. b must lie in the caller's range, which the
 * validator for a chip checks on the block's first chip; callable only
 * after the global lines resolve and only in a cycle that includes the
 * lights' action, which the phase check enforces. Bits beyond the
 * machine's last chip are 0.
 */
const array_light_inputs_t *array_step_light_inputs(
		    const array_step_t *step, uint32_t block);
```

`array_step_bundle_cycle()` is the one way a step function reads the
cycle count; the record functions use it to label records, and the lights'
receive is its only other caller. `array_step_read()` refuses the lights'
items to every caller through its validator, so no step function can read
a light (P1).

```c
/*
 * Read lights first .. first + count - 1, by chip index in the array,
 * at the view's cycle (section 6.2). Records nothing. Fails with
 * CM2_ERR_INVALID, filling nothing, for a stale view or a range beyond
 * the array's chips. The caller owns out[], of count entries.
 */
cm2_status_t	cm2_array_read_lights(const cm2_array_view_t *view,
		    uint32_t first, uint32_t count, cm2_light_reading_t *out,
		    cm2_error_t *error);
```

This is a read through a view, behind the one draining accessor (design
§4.2), and a restricted function: the import check lets only
`src/core/inspect.c`, the snapshot writer, the test-program runner and
the trace renderer call it (P1). It exists beside the item reads because
a frame reads every light, and 8,192 item reads would cost about ten
times as much as one pass (estimate, section 12.2).

The items of section 5.1 join the tables of `CM2_ARRAY_ITEM_CHIP` and
`CM2_ARRAY_ITEM_SECTION`, so `cm2_array_restore()`, the test-program
parser and the trace renderer reach them by name, as every element
(`design-array.md` §7.1, §5.8). They are read through
`cm2_array_read_observation()`, which serves the inspection functions
of `src/core/inspect.c` (a monitor command that names a light's item),
the snapshot writer, the test-program runner (`expect` lines) and the
trace renderer; the walk of the canonical state reaches them inside the
array for digests, comparisons and the `init` lines of traces
(`design-array.md` §7.8). `cm2_array_read()` refuses them (P1). A frame
reads the lights through `cm2_array_read_lights()` above, not item by
item.

### 7.2 Inspection and the observer hook

```c
/* Modeled time at the machine's current point. */
uint64_t	cm2_inspect_time_ns(const cm2_inspection_t *inspection);

/*
 * Observe the array, executing every queued bundle, and fill *sample:
 * its cycle, modeled time, every light of the machine and the
 * sequencers that run. Records nothing and changes no result (design
 * D3). sample->count must equal the
 * array's chips, else CM2_ERR_INVALID and nothing is filled. A drain
 * that fails leaves the array failed and returns its status, which the
 * run's own next step reports as well; an array already stopped is read
 * as it stands.
 */
cm2_status_t	cm2_inspect_lights(cm2_inspection_t *inspection,
		    cm2_lights_sample_t *sample, cm2_error_t *error);
```

The statistics and the glimpses (`design-panel-page.md` §§5.2, 6.4,
6.5):

```c
/*
 * A statistic's description: one catalogue entry, as CATALOGUE sends
 * it. Each enumeration's numbers are the codes CATALOGUE carries:
 * cm2_stat_unit_t CM2_STAT_UNIT_COUNT .. _STATE, cm2_stat_kind_t
 * CM2_STAT_TOTAL or CM2_STAT_LEVEL, cm2_stat_origin_t
 * CM2_STAT_ORIGIN_MACHINE, _COUNTED or _EMULATOR, and cm2_stat_group_t
 * CM2_STAT_GROUP_SEQUENCER .. _EVIDENCE.
 */
typedef struct cm2_stat_info {
	char			name[24];	/* [a-z0-9-]{1,23}, NUL-ended */
	char			title[32];	/* printable, 1 to 31 bytes */
	cm2_stat_unit_t		unit;
	cm2_stat_kind_t		kind;
	cm2_stat_origin_t	origin;
	cm2_stat_group_t	group;
	bool			per_sequencer;
	uint64_t		full_scale;	/* a level's, below 2^32, or 0 */
} cm2_stat_info_t;

/* The most entries a catalogue has, the channel's bound, and so the
 * most values a sample has. */
#define CM2_STAT_ENTRIES_MAX	48
#define CM2_STAT_VALUES_MAX \
	(CM2_STAT_ENTRIES_MAX * CM2_MACHINE_SEQUENCERS_MAX)

/*
 * Fill rows[0 .. *count - 1] with the catalogue, a function of the
 * build alone; rows holds CM2_STAT_ENTRIES_MAX. Pure.
 */
void		cm2_inspect_catalogue(cm2_stat_info_t *rows, uint32_t *count);

/*
 * The values a sample of the catalogue has on a machine of sequencers
 * sequencers, the count CATALOGUE carries. Pure.
 */
uint32_t	cm2_inspect_stat_values(uint32_t sequencers);

/* Where a statistics sample was taken. */
typedef struct cm2_stats_at {
	uint64_t	cycle;		/* every bundle before it executed */
	uint64_t	time_ns;
} cm2_stats_at_t;

/*
 * Observe the array and fill values[0 .. count - 1] in catalogue order,
 * an entry scoped per sequencer giving one value per sequencer, and *at.
 * Records nothing and changes no result. count must be
 * cm2_inspect_stat_values() of the machine's sequencers, else
 * CM2_ERR_INVALID and nothing is filled; a handle on no machine fails
 * the same way. A drain that fails returns its status, as
 * cm2_inspect_lights() does.
 */
cm2_status_t	cm2_inspect_stats(cm2_inspection_t *inspection,
		    uint64_t *values, uint32_t count, cm2_stats_at_t *at,
		    cm2_error_t *error);

/* The symbol file a glimpse names from, and its table entry. */
typedef struct cm2_inspect_symbols {
	const cm2_symbols_t	*symbols;	/* NULL: none given */
	const cm2_known_file_t	*known;		/* NULL: unknown or none */
} cm2_inspect_symbols_t;

/* A glimpse's flags, the bits of MICROCODE's flags. */
#define CM2_GLIMPSE_IDENTIFIED	0x01u	/* identified, unwritten since */
#define CM2_GLIMPSE_KNOWN	0x02u	/* a known image's layout */
#define CM2_GLIMPSE_OTHER_LAYOUT 0x04u	/* the layout the FPUs contradict */
#define CM2_GLIMPSE_NAMED	0x08u	/* routine holds a name */
#define CM2_GLIMPSE_OTHER_BUILD	0x10u	/* the file: another build */

/* One macroinstruction of a glimpse: its name, or else its code. */
typedef struct cm2_macro_entry {
	const char	*name;		/* the symbol file's, or NULL */
	uint16_t	 code;		/* with name NULL; 0 otherwise */
} cm2_macro_entry_t;

/* A glimpse of one sequencer and its store's word at the micro-address. */
typedef struct cm2_microcode_glimpse {
	uint64_t		 time_ns;
	cm2_seq_run_state_t	 run_state;
	uint16_t		 address;	/* micro-address bits 15:0 */
	uint32_t		 flags;		/* CM2_GLIMPSE_ bits */
	cm2_seq_identity_t	 identity;	/* when identified */
	const cm2_known_file_t	*image;		/* with CM2_GLIMPSE_KNOWN */
	/* The configuration's name for the image's model, with KNOWN. */
	const char		*model;
	const char		*layout;	/* "primary" or "alternate" */
	const char		*routine;	/* with CM2_GLIMPSE_NAMED */
	char			 word[CM2_MICROWORD_TEXT_MAX];
	uint64_t		 macros;	/* since built or restored */
	uint32_t		 feed;		/* entries kept, at most 8 */
	/* The newest macroinstructions, newest first; feed of them used. */
	cm2_macro_entry_t	 entry[CM2_SEQ_MACROS_RECENT];
} cm2_microcode_glimpse_t;

/*
 * Fill *glimpse for sequencer: its run state; bits 15:0 of its
 * micro-address register, the bank bits above selecting no word; the
 * description of the store's word there; its store's last
 * identification; its count of macroinstructions and the newest of
 * them that its ring keeps. When symbols names a file, also the name of
 * the routine whose range holds the address, in the identified image's
 * layout or else the configured FPUs', and the name of each
 * macroinstruction's code; when the store is a known image and the file
 * a known file of another build, also set CM2_GLIMPSE_OTHER_BUILD. An
 * entry without a name carries its code. The symbol file
 * is reached only through cm2_symbols_name_containing() and
 * cm2_symbols_name_of_code(). Reads committed state only and records
 * nothing. The names point into symbols, which must outlive their use.
 * CM2_ERR_INVALID for a sequencer the machine lacks or a handle on no
 * machine.
 */
cm2_status_t	cm2_inspect_microcode(cm2_inspection_t *inspection,
		    uint32_t sequencer, const cm2_inspect_symbols_t *symbols,
		    cm2_microcode_glimpse_t *glimpse, cm2_error_t *error);
```

`include/cm2/inspect.h` declares the handle and these functions, and
`src/core/inspect.c` implements them; only the route's loop creates a
handle, on its stack, from the machine it serves, and the handle is valid
for the duration of one observer call. The functions they read through
are `design-panel-page.md` §7.3's: `cm2_array_read_activity()` and
`cm2_array_opcode_name()`, `sprint_read_fpu_operations()`,
`cm2_machine_seq_macros()`, `cm2_machine_store_identified()`,
`cm2_machine_store_word()` and the pseudo-registers "ififo-words" and
"ofifo-words", the symbol reader's two name-only lookups, and
`cm2_known_file_by_hex()`. The glimpse carries the model's and the
layout's names, from cm2's own tables, so the panel's encoder writes
MICROCODE from the glimpse alone and reaches no function outside the
panel and the inspection layer, as the import check requires of
`src/panel/`.

```c
/*
 * Code outside the machine that watches a run (src/frontend/observer.h).
 * The route's loop calls, on the emulation thread and between machine
 * advances: before_reply after the funnel has computed a reply and
 * before the route sends it; after_reply once the route has sent it;
 * ended once, after the run has ended and the reply that carries the end,
 * if any, has been sent (design-panel.md section 6.5). ended may get a
 * null inspection when no route started. Any member may be null.
 * before_reply may sleep; after_reply and ended never block.
 */
typedef struct fe_observer {
	void	(*before_reply)(void *context, uint64_t time_ns);
	void	(*after_reply)(void *context, cm2_inspection_t *inspection,
		    uint64_t time_ns);
	void	(*ended)(void *context, cm2_inspection_t *inspection,
		    fe_end_t why, const char *reason);
	void	 *context;
} fe_observer_t;
```

`fe_replay()` takes an optional `const fe_observer_t *`, null for none,
and the felink session takes one at its start (`design-frontend.md` §6.5,
§7.2). `reason` is the stop reason's name for a modeled stop and the END
reason's name otherwise, from cm2's own tables.

### 7.3 The panel library

```c
typedef struct panel panel_t;

/* What HELLO carries, as plain values cm2-emu fills in (P10). */
typedef struct panel_identity {
	const char	*model;		/* the configuration's value names */
	const char	*chip;
	const char	*title;		/* cm2_model_display_name() */
	uint32_t	 processors;
	uint32_t	 sequencers;
	uint32_t	 first_chip;
	uint32_t	 clock_hz;
	uint32_t	 memory_bits;
	uint8_t		 config_sha256[32];
	const char	*config_text;	/* cm2_config_format()'s, NUL-ended */
	bool		 framebuffer;	/* io names a framebuffer board */
} panel_identity_t;

typedef struct panel_params {
	panel_identity_t	 identity;
	int			 fd;		/* the channel, from -P */
	bool			 paced;		/* reported in HELLO */
	/* From -y: the parsed file and its entry, NULL when none given. */
	cm2_inspect_symbols_t	 symbols;
	uint8_t			 symbols_sha256[32];
	uint32_t		 flush_ms;	/* 1,000; tests shorten it */
} panel_params_t;

/*
 * Take the channel on params->fd: check that it is an open stream
 * socket, shut it down for reading, make it nonblocking, suppress
 * SIGPIPE on it, raise its send buffer to 64 KiB, and write HELLO, the
 * CATALOGUE and the first STATE. The symbol file, if any, is the
 * caller's and must outlive the panel. With identity.framebuffer set,
 * ask for a send buffer of 4 MiB instead and keep what the kernel
 * grants, and allocate the picture step's two pictures; if that
 * allocation fails, warn once on standard error and go on without the
 * picture, HELLO's bit 1 still set. Spawns, binds and waits for nothing.
 * Fails with CM2_ERR_INVALID (a descriptor that is not an open stream
 * socket, a configuration text of 1,024 bytes or more, or an identity
 * the viewer refuses: a name outside the format, or a machine the
 * configuration does not accept), CM2_ERR_IO (a socket option that
 * cannot be set, or a first flush that leaves a message waiting) or
 * CM2_ERR_NOMEM; on failure the descriptor stays open, and the caller
 * exits. The caller owns *panelp and ends it with panel_close().
 */
cm2_status_t	panel_open(const panel_params_t *params, panel_t **panelp,
		    cm2_error_t *error);

/* The observer that paces (if pace is not null) and frames (if panel is
 * not null); either may be null, and both outlive the observer. */
void		panel_observer_init(fe_observer_t *observer, panel_t *panel,
		    panel_pace_t *pace);

/*
 * End the panel after the route has finished (section 6.5, step 4):
 * offer the final STATE, ended with the reason "interrupted", if no
 * ended call came; flush the pending messages for at most flush_ms,
 * close the channel and free the panel. Waits for no process.
 */
void		panel_close(panel_t *panel);

/* Bind pacing to the host clock and sleep, or to a test's (section 6.6). */
void		panel_pace_init_host(panel_pace_t *pace);
void		panel_pace_init(panel_pace_t *pace,
		    uint64_t (*host_now_ns)(void),
		    void (*host_sleep_ns)(uint64_t));
void		panel_pace_wait(panel_pace_t *pace, uint64_t time_ns);
```

`cm2-emu serve` and `cm2-emu replay` call `panel_open()` with `-P`'s
descriptor once they have the configuration, parsed and checked, and
before they build or restore the machine: `serve` from `-c` or `-s`, or,
with `-r` and neither, from the snapshot's identity row, which
`machine_restore_begin()` reads before anything is built
(`design-snapshot.md` §§6.2, 7.2); `replay` from the recording's header
(`design-frontend.md` §5.3). With `-y` they first load and check the
symbol file as `design-panel-page.md` §6.6 says, and keep it until
`panel_close()` has returned. They refuse to start, before `ready` or
the first record, when `panel_open()` or the symbol file's load fails,
with its diagnostic on standard error (`design-frontend.md` §7.1). The
check is the one `serve` makes of its own two channels: `fstat()` must
show a socket, and `getsockopt(SO_TYPE)` must give `SOCK_STREAM`. They
call `panel_close()` once the route has finished, `serve` before its
warnings and `end` (`design-frontend.md` §6.5). The panel never learns
what became of the viewer; the launcher does (section 6.9).

### 7.4 Commands and flags

The panel's three letters, in the launcher's commands and in the
emulator's; `design-frontend.md` §7.1 gives the full synopses:

```text
cm2-launcher run [-1FIRfil] ... [-P port] ... [-y symbols] -c config ...
cm2-launcher restore [-FRil] ... [-P port] ... [-y symbols]
cm2-launcher replay [-Rv] [-P port] [-c config] [-y symbols] recording
        [snapshot]
cm2-emu serve ... [-P fd] ... [-y symbols]
cm2-emu replay [-Rv] [-P fd] [-c config | -s key=value ...]
        [-y symbols] recording [snapshot]
```

| Flag | Meaning |
|---|---|
| `-P port`, in `cm2-launcher run`, `cm2-launcher restore` and `cm2-launcher replay` | show the front panel: the launcher starts the viewer, which listens on 127.0.0.1 at this port, 0 for any free one, and prints the page's URL; decimal 0 to 65,535 without leading zeros |
| `-P fd`, in `cm2-emu serve` and `cm2-emu replay` | write the lights to the front panel's channel on this inherited descriptor, an open stream socket; decimal, 5 or above, so never a standard descriptor or one of `serve`'s channels on 3 and 4 (section 7.3) |
| `-R` | pace modeled time to host time (section 6.6); the launcher passes it to `cm2-emu` |
| `-y symbols` | the symbol file from which the page names routines and macroinstructions, read and checked before `ready` or the first record (`design-panel-page.md` §6.6); in `cm2-emu serve` and `cm2-emu replay` only with `-P`. The launcher passes it to `cm2-emu` with its path made absolute. Its default: with `-P` and without `-y`, `cm2-launcher run` and `cm2-launcher restore` pass the `paris-ucode.mis` of the run's image directory, the one `-g` names or the session records, when that directory holds one, the copy `cm2-mkimage` makes of the symbol file beside the image the guest loads (`design-frontend.md` §§5.4, 6.9); a run on no image, and `cm2-launcher replay`, pass none. That file is the CM-2 runtime's: the full-system route runs only a CM-2, since the guest configuration generator maps no other model (`design-frontend.md` §6.9), so the default always meets a configuration of its model |

The letters keep these meanings in every command that takes them, as
`design-frontend.md` §7.1 asks of its letters: `-P` is the front panel,
a port where the user names it and a descriptor where the launcher hands
`cm2-emu` its end of the channel, `-R` is pacing, and `-y` is the symbol
file. `-P` and `-R` are
independent: `-R` alone gives a guest a clock that runs at real time, and
`-P` alone shows the lights at the emulator's speed; the project owner
chose two flags. `-y`, mnemonic for s*y*mbols, is free in every command
that takes it: `-s` is the emulator's configuration setting, and `-Y`
is the letter the held work on overlapped yields in `TODO.md` names for
exact yields. The user-facing documentation recommends `-P 0 -R` for
watching the lights: a port chosen afresh for each run shares its
browser origin with no other local web application (section 10.2).

`cm2-launcher run -P` and `cm2-launcher restore -P` start the viewer as
section 6.9 says, before `cm2-emu` and once the launcher has checked its
configuration and inputs, and spawn QEMU only after the viewer has
reported its URL (`design-frontend.md` §6.8, steps 8 and 9). They print
`cm2-launcher: panel at URL` on standard error before QEMU takes the terminal,
and write the URL's line to `panel.url` in the run directory, mode 0600,
created with `O_CREAT | O_EXCL | O_NOFOLLOW`, for harnesses. The
viewer's output goes to `panel.log` in the run directory, created the
same way. `cm2-launcher replay -P` prints the URL and gives the viewer its own
standard error. The result file has a line `panel`, with `none`, `ok`
(the viewer exited by itself with status 0, which it does only at end of
file after HELLO), `lost` (it exited by itself with another status, or
died of a signal the launcher did not send) or `killed` (the launcher
signalled it), whatever the order in which the children exit, so
harnesses can check it (section 6.9; `design-frontend.md` §5.5).
`cm2-emu` reports nothing about the panel on its control channel: there
is no `panel` report, and `end` carries no word for it
(`design-frontend.md` §5.9).

The launcher finds the viewer, `tools/panel/cm2-panel`, and three.js,
`third_party/threejs/`, from its own location in the tree, as it finds
its `lib/`; it resolves both directories with `File.realpath` and checks
that each is a directory before anything starts. The interpreter is the
one that runs the launcher, `RbConfig.ruby` from the standard library's
`rbconfig`, resolved the same way. No environment variable and no path
recorded at build time chooses any of them.

### 7.5 The viewer process

The launcher spawns the viewer through its one spawn function, with
`Process.spawn`, an argument vector and an exact descriptor map
(`design-frontend.md` §§6.8, 10.5); no C code spawns it:

| Descriptor | What |
|---|---|
| 0 | `/dev/null` |
| 1, 2 | `RUN/panel.log` for a run; the launcher's standard error for `cm2-launcher replay` |
| 3 | the viewer's end of the channel |
| 4 | the report pipe's write end, to which the viewer writes its URL's line and which it then closes |

Every other descriptor is closed (`close_others: true`): a child spawned
this way holds exactly the mapped descriptors (measured, host
measurements §10).

The argument vector is

```text
RUBY --disable-gems VIEWER_DIR/cm2-panel --channel-fd 3 --report-fd 4
    --port PORT --threejs-dir THREEJS_DIR
```

given to `Process.spawn` as the pair `[RUBY, RUBY]` and the arguments,
so no shell parses it (host measurements §10). PORT is `-P`'s port,
which the launcher has validated. The token is in neither the vector nor
the environment: the viewer draws it itself (section 6.8), so no other
user can read it from the process's arguments. The environment is
exactly `LC_ALL=C` (`unsetenv_others: true`), so no `RUBYOPT` or
`RUBYLIB` of the user's reaches the viewer. The viewer starts with an
empty signal mask and the default disposition of every signal the
launcher handles (host measurements §10; `design-frontend.md` §6.8, step
11), in a process group of its own (`pgroup: true`), so a terminal's
signals reach the launcher alone. The launcher keeps the viewer unreaped
until it has decided not to signal it, as it does every child
(`design-frontend.md` §6.8, *Signals*), so it never signals a reused
process ID.

The viewer exits 0 at end of file between messages after serving the
final state, and 1 on any failure, with a one-line diagnostic on its
standard error.

### 7.6 HTTP endpoints

Every path is `/TOKEN/` followed by a name; `TOKEN` is the viewer's own
token, 32 lowercase hexadecimal digits (section 6.8, step 4).

| Name | Content | Type |
|---|---|---|
| (empty) | `index.html` | `text/html; charset=utf-8` |
| `panel.css` | the page's style | `text/css; charset=utf-8` |
| `panel.js`, `stats.js`, `scene.js`, `orbit.js`, `shapes.js`, `picture.js` | the page's modules | `text/javascript; charset=utf-8` |
| `three.module.js`, `three.core.js` | three.js r186, as released | `text/javascript; charset=utf-8` |
| `examples/jsm/postprocessing/UnrealBloomPass.js`, `examples/jsm/postprocessing/Pass.js`, `examples/jsm/shaders/CopyShader.js`, `examples/jsm/shaders/LuminosityHighPassShader.js` | three.js r186's bloom pass and what it imports, as released, at their release paths (section 14) | `text/javascript; charset=utf-8` |
| `model.json` | section 5.5 | `application/json` |
| `events` | `frame`, `tile`, `stats`, `microcode` and `state` events | `text/event-stream` |

The names are `NAMES` of `http.rb`, derived from its two file tables
(section 6.8, step 3), and a request's name must equal one of them
exactly: a name with a `/` is matched as a whole string, never split or
resolved, so `/TOKEN/examples/jsm/../panel.js` is a 404 like any other
unknown name.

Responses other than 200: 400 (malformed request, bad or repeated Host, a
body), 404 (any other path, or a wrong token), 405 (a method other than
GET), 503 (too many event streams). Error bodies are fixed ASCII strings.
Every response carries:

```text
Content-Security-Policy: default-src 'none'; script-src 'self'
    'sha256-Fcxq/EgiXIjb6eYLjJxFCcWt2wBnkAFKKiE3Dvqa/uY=';
    style-src 'self'; connect-src 'self'; img-src 'none';
    base-uri 'none'; form-action 'none'; frame-ancestors 'none'
X-Content-Type-Options: nosniff
Referrer-Policy: no-referrer
Cross-Origin-Resource-Policy: same-origin
Cross-Origin-Opener-Policy: same-origin
Cache-Control: no-store
```

(The policy is one header line; it is wrapped here.) The hash is the
base64 SHA-256 of the import map's text in `index.html`, the 41 bytes
`{"imports":{"three":"./three.module.js"}}` between its tags (section
6.10), computed with `openssl dgst -sha256 -binary | openssl base64`.
A browser checks an inline import map against `script-src` as it checks
an inline script (WHATWG HTML, "prepare the script element", the step
that asks whether the element's inline behaviour is blocked by the
policy, with the policy type `script`), so the map runs and nothing else
inline does.

Each event's data is one line of JSON: a `frame`, a `tile`, a `stats`,
a `microcode` and a `state` event's, in that order below:

```text
{"seq":N,"cycle":"N","cycles":"N","time_ns":"N","held":B,
 "running":N,"dropped":N,"duty":"BASE64"}
{"seq":N,"w":N,"h":N,"x":N,"y":N,"rgb":"BASE64"}
{"seq":N,"host_ns":"N","time_ns":"N","cycle":"N","dropped":N,
 "values":["N",...]}
{"seq":N,"time_ns":"N","sequencer":N,"state":"running","address":N,
 "identified":B,"known":B,"other_layout":B,"named":B,"other_build":B,
 "digest":"HEX","image":"HEX","version":N,"dispatch_cycle":N,
 "model":"S","layout":"S","release":"S","routine":"S","word":"S",
 "macros":"N","feed":[{"name":"S"},{"code":N},...]}
{"state":"running|stopped|ended","reason":"NAME"}
```

(Each object is one line; they are wrapped here.) `running` is
the mask of sequencers that run, bit x for sequencer x. The 64-bit
counters, a sample's values among them, are decimal strings, since a
JavaScript number holds integers exactly only below 2^53. A tile's `w`,
`h`, `x` and `y` are its RGB-TILE's `width`, `height`, `x` and `y`, and
`rgb` its 3,072 bytes of pixels. A glimpse's `state` is its run state's
word (section 5.4), its booleans its flags' bits, its digests 64
lowercase hexadecimal digits or empty when zero, its strings its fields
without their padding, and `feed` its first `feed` entries, newest
first, each an object with `name` where the entry holds a name and with
`code` where it does not. The viewer writes the frame, tile, sample and
state objects itself, numbers and base64 only; a glimpse's object, whose
strings are printable ASCII the validator has checked, goes through
`JSON.generate`, which escapes its quotes and backslashes.

### 7.7 Other subsystems

| Subsystem | What changes |
|---|---|
| array (`design-array.md`) | the built-in lights, their items, `cm2_array_read_lights()`; the observation-only class of item, refused by `cm2_array_read()` and served by the restricted `cm2_array_read_observation()`, and `cm2_array_trace_attach()` restricted too; the canonical traversal derived from the item tables; the owner test `array_cycle_chips_only()` of fusion and the audits; the one-pass step's admission, under which the lights' action is off the buses, and the lights' receive after every range's receives on both steps; the step's light inputs and the two step functions; `array_step_read()` refuses the lights' items; LATCH-LED acts on the lights (§2.3, §6.10, §6.12, §6.14, §6.15, §7.1, §7.2, §7.8, §11.2, §11.4); the activity histogram, counted where `section_clocked()` advances a section's clock count, the skipped cycles, `cm2_array_read_activity()` and `cm2_array_opcode_name()` (`design-panel-page.md` §§5.3, 7.3) |
| router (`design-router.md`) | supplies the message-present term per chip through its `value` hook, `value(MESSAGE_PRESENT)`, which the chips' global drive in ROUTE reads and copies into the step's light inputs where the lights act (§6.15, §7.1) |
| frontend (`design-frontend.md`) | the observer hook in the session loop and in `fe_replay()`; `-P fd`, `-R` and `-y` on `cm2-emu serve` and `cm2-emu replay`; `-P port`, `-R` and `-y` on `cm2-launcher run`, `cm2-launcher restore` and `cm2-launcher replay`, and `-y`'s default from the image directory, whose `paris-ucode.mis` `cm2-mkimage` copies from the runtime it installs (section 7.4); the launcher's part, `panel.rb`: the viewer's spawn, the wait for its URL and its end; `panel.url`, `panel.log` and the result file's `panel` line (§3.5, §5.5, §6.5, §6.8, §7.1, §7.2, §7.3, §13) |
| sequencer (`design-sequencer.md`) | keeps no array view across a return to the route's loop (section 6.6; `design-sequencer.md` §6.14); idle skipping covers the display's counted wait (section 6.7; `design-sequencer.md` §6.9); the counts of FIFO words and macroinstructions at the slot commit, the effect `SEQ_FX_MACRO`, the identification cache, and `cm2_machine_seq_macros()`, `cm2_machine_store_identified()`, `cm2_machine_store_word()` and the two pseudo-registers that read them (`design-panel-page.md` §§5.5, 6.5, 7.3) |
| SPRINT and the FPU models (`design-sprint-fpu.md`, `design-fpu.md`) | the FPU operation count at the part's commit, from the weight `fpu_word()` returns, and `sprint_read_fpu_operations()` (`design-panel-page.md` §§5.4, 7.3) |
| platform | in `cm2-emu`, only what the panel's C side needs: `SIGPIPE` suppression on the channel and nonblocking sockets, which the felink session uses too; a host sleep (`cm2_host_sleep_ns()`, one `nanosleep` that returns early, without resuming, when a signal handler runs); and the monotonic clock, which exists. No spawn helper, loopback listener or host random bytes serves the panel |
| snapshot (`design-snapshot.md`) | nothing of its own: the lights' items are canonical array state, observation-only |
| core | the inspection functions (`src/core/inspect.c`), the statistics catalogue among them; design §1.2's observation-only state and decision D7's rule for it; decision D37's rule for counted statistics |
| load and assets | the symbol reader's two name-only lookups and its index by code, and `cm2_known_file_by_hex()` (`design-panel-page.md` §7.3); `cm2_input_load()` and `cm2_symbols_parse()` read the file as they are |
| FEBI, timing | nothing: the lights reach neither the FEBI nor modeled time |
| microword (`design-microword.md`) | nothing: LATCH-LED is a bundle member (§5.2), and `cm2_microword_describe()` describes a glimpse's word as it is |
| framebuffer (`design-framebuffer.md`) | the picture's renderer and inspection functions, which the picture step reads, and the configuration's `io` key, from which `cm2-emu` sets `panel_identity_t.framebuffer` (§§5.1, 6.12, 7.4); the tiles on this document's channel as the picture's transport, the project owner's choice (decision Q1), which its §7.5 summarizes and this document specifies (§§7.5, 16.2) |

## 8. Compatibility and migration

Nothing on disk changes meaning, and no persisted format gains a
version; the channel and the viewer's model description carry their
own (below):

- **Array state.** The canonical state gains three item fields
  (section 5.1). Test programs name items by field, so existing programs
  stay valid; a trace writes an `init` line for a lights element only when
  its value differs from power-up (`design-array.md` §5.9). The snapshot
  format carries canonical state through the item tables
  (`design-snapshot.md`), so it carries the lights with no field of its
  own, and an element a snapshot omits holds 0, which for the lights is
  the power-up value.
- **Behavior.** A strobe changes the lights' state instead of nothing, and
  it is an active bundle for idle skipping (section 6.7). No sense output,
  register, cost or inference changes, so no recorded stream, expectation
  of a result or inference record changes, and the cost model keeps its
  version (design §11.3).
- **Readings.** A change of a machine reading (L1 to L5) changes the
  lights' state, and so the lights' items in traces, snapshots and
  expectations, never a result. A change of a display reading or a knob
  changes only the picture.
- **Configuration.** No key: every CM-2 has its lights, and the
  framebuffer's picture follows the `io` key of `design-framebuffer.md`
  §5.1.
- **Commands.** `-P`, `-R` and `-y` are additions; a command line
  without them means what `design-frontend.md` §7.1 says it means.
- **The channel** carries a version in every header, and the viewer
  refuses any other; `cm2-emu` and the viewer ship together, so there is
  no compatibility promise beyond matching versions. Version 2 is
  version 1 with HELLO's `flags` bits 2 and 3, its `title`,
  `symbols_sha256` and `configuration`, which grow HELLO from 128 bytes
  to 1,184, and the CATALOGUE, STATS and MICROCODE messages of the
  statistics, the glimpses and their feeds (section 5.4;
  `design-panel-page.md`). Version 3 is version 2 with HELLO's `flags`
  bit 1 and the RGB-TILE message of the framebuffer's picture; in
  version 2, bit 1 is among the bits that must be 0. The message types
  follow the versions: 1 to 3 are version 1's, 4 to 6 version 2's and 7
  version 3's. A `cm2-emu` and a viewer of different versions refuse
  each other at HELLO, on every machine, with or without a framebuffer.
  A message type or field added to the format takes version 4; a
  statistic added to the catalogue changes no version, since the
  catalogue describes itself.
- **The report** has one fixed form and no version: the launcher and the
  viewer ship in one tree, and a change of the form changes both (section
  6.9).
- **`model.json`** carries `cm2-panel-model 6`; the page refuses another.
  The format describes the cabinet by its parts and materials, a
  material's optional clearcoat and transmittance among its fields, the
  lens and the material it is seen through, and the room, lists only
  the machine's lights, and says in `machine.framebuffer` whether the
  machine has a framebuffer: version 1's `boxes`, `extra_m` and `dark`
  have no counterpart. Format 5 is format 4 with `title`,
  `configuration`, `symbols` and the top-level `statistics`, and format
  6 is format 5 with `framebuffer`.
  The viewer and the page ship together, so no page reads an older
  version.
- **The vendored three.js** gains four files, and `SHA256SUMS` lists
  them; a tree whose `third_party/threejs/` lacks them fails the viewer's
  start with the missing name, like any other vendored file (section
  9.1).
- **The policy** gains one hash in `script-src`, the import map's
  (section 7.6). The framebuffer's card changes nothing in it: the page
  draws tiles into a canvas from arrays and loads no image (section
  6.10); nor do the page's layers, which write no `style` attribute
  (`design-panel-page.md` §6.9).
- **Recordings and snapshots.** The counters behind the statistics are
  not state, so neither gains a field (`design-panel-page.md` §8).
- **Machine identity.** A model without a geometry row is refused by the
  viewer (section 9.1).

## 9. Failure handling, diagnostics and debuggability

### 9.1 Failures

| Failure | Detected by | State left | Cleanup | What the user sees |
|---|---|---|---|---|
| the viewer's or three.js's directory missing | the launcher, before anything starts (section 7.4) | nothing started | none | `cm2-launcher: panel: ...` naming what is missing; result `launch-failed` |
| the channel, the pipe, `panel.log` or the viewer's spawn fails | the launcher (section 6.9) | `cm2-emu` not spawned | descriptors closed | `cm2-launcher: panel: ...` with the system error; result `launch-failed` |
| `-P` names a descriptor that is not an open stream socket, or `panel_open()` fails otherwise | `panel_open()` in `cm2-emu` | `cm2-emu` refuses to start, before `ready` or the first record | none | its diagnostic in `machine.err`; result `launch-failed` (`design-frontend.md` §9.1) |
| the viewer exits during startup (an old Ruby, a port in use or not allowed, a hash mismatch, a model with no geometry row) | the launcher's wait: end of file without a valid report | QEMU not started | SIGKILL if still there, reaped; `end` to `cm2-emu` | `cm2-launcher: panel: viewer exited during startup with status N; see panel.log`; its line in `panel.log`, such as `cannot listen on 127.0.0.1:PORT: ...`; result `launch-failed` |
| the viewer closes the pipe without a valid report, or writes a malformed line, a second line, bytes after the line or more than 128 bytes | the launcher's wait | QEMU not started | SIGKILL, reaped; `end` to `cm2-emu` | `cm2-launcher: panel: viewer did not report its URL; see panel.log`; result `launch-failed` |
| the viewer does not report in time | the launcher's 10 s wait | QEMU not started | SIGKILL, reaped; `end` to `cm2-emu` | `cm2-launcher: panel: viewer not ready within 10 s`; result `launch-failed` |
| the viewer exits during the run | the launcher reaps it; `cm2-emu`'s next `send()` fails with `EPIPE` or `ECONNRESET` | the panel closed; the run goes on | none | one line from `cm2-emu` in `machine.err`; after the run, `cm2-launcher: panel: viewer exited with status N; see panel.log`; result `panel lost` |
| the viewer is slow | `send()` returns `EAGAIN` or `ENOBUFS` | frames, samples and glimpses dropped; tiles keep their marks until the socket drains (section 6.3) | none | the page shows the counts of dropped frames and samples |
| on a machine with a framebuffer, the panel cannot allocate its two pictures | `panel_open()` | the panel without the picture; HELLO's bit 1 set, so the page's card stays empty | none | one warning from `cm2-emu` in `machine.err`; the lights work |
| the symbol file given with `-y` cannot be read, is too large or does not parse, or, under `serve`'s `-I`, is unknown or built for another model | `cm2-emu`'s load of it before `panel_open()` (`design-panel-page.md` §6.6) | nothing started | the input freed | its diagnostic without the path on standard error; result `launch-failed` |
| a statistics read or a glimpse fails | its status in `stats_frame()` (section 6.3) | the array failed; no more statistics or glimpses that time | none | nothing of the panel's own: the run's next step reports the array's failure (section 7.2) |
| a picture function fails in the picture step | the step's status (section 6.3) | the array failed; the panel sends no more tiles, and the lights go on | none | nothing of the panel's own: the run's next step reports the array's failure (section 7.2) |
| the viewer does not exit at the end | the end wait, 2 s from when the launcher has reaped `cm2-emu` and accepted the viewer's report, whichever comes last (section 6.9) | none | SIGTERM, then SIGKILL after 2 s more, then reaped | after the run, `cm2-launcher: panel: viewer did not exit after the run; see panel.log`; result `panel killed` |
| the pending messages cannot be flushed within 1 s at the end | `panel_close()` | the channel closed mid-message | none | the viewer logs `channel ended inside a message` and exits 1; the page keeps its last frame; result `panel lost` |
| a malformed channel message, or an RGB-TILE after a HELLO without `flags` bit 1 (a `cm2-emu` bug) | the viewer's validator | the viewer exits 1 | `cm2-emu` sees `EPIPE` | `panel.log` names the message's sequence number, field and value; then as for a viewer that exits during the run |
| a CATALOGUE, STATS or MICROCODE that breaks a rule, or a STATS before the CATALOGUE (a `cm2-emu` bug) | the viewer's validator | the message ignored; the viewer goes on | none | one line in `panel.log`; the page lacks that sample or glimpse |
| a malformed `tile` event (a viewer bug) | `picture.js`'s bounds (section 6.10) | the event not drawn | none | the page's count of tile events ignored |
| a malformed or refused request | the request reader | the connection closed | none | the browser shows 400, 404, 405 or 503 with a fixed body |
| a slow or silent client | the 5 s head deadline, the 10 s write limit | the connection closed | the thread ends | none |
| more than 32 connections | the acceptor | the connection closed unanswered | none | the browser reports a failed connection |
| WebGL 2 unavailable, or no colour-renderable float or half-float format | `scene.js`, before the renderer is created | no scene; the text and the run's numbers work | none: the canvas keeps the context it got, unused | the page names what is missing |
| `model.json` of another format, or with a solid, face or pattern of an unknown kind or a material it does not define (a viewer bug) | `panel.js`, `scene.js` while building | no scene | the partial scene is dropped | the page names the format, or the solid and the field |
| the tone curve's line missing from three.js's shader chunk (a vendored file other than r186's, which the hash check refuses first) | `scene.js`, before the renderer is created | no scene; the text works | none | the page names the missing line |
| a browser without import maps, or one whose policy refuses the map (a hash that does not match the map's text) | the browser: the bloom pass's import of `three` does not resolve, so no module of the page runs | the page's static headings only | none | the console names the unresolved specifier or the refused inline script; the viewer's test catches a hash mismatch first (section 11.5) |
| the graphics context lost (a GPU reset, the browser reclaiming memory) | the canvas's `webglcontextlost` event | drawing stops; frames still update the text | none | the page asks for a reload |
| drawing a frame throws (a bug, or a three.js failure inside an effect) | `scene.js`, around each frame's drawing | drawing stops, since the renderer may be left mid-frame; frames still update the text | the glow's source pass restores the render target, `autoClear`, the override material and the camera's layers in a `finally` | the page names the error |
| a frame takes longer than the display's refresh (a slow GPU, a window beyond the budget's pixel count on another host) | not detected; the browser drops animation frames | the picture lags; nothing is lost but smoothness | none | a slower picture; the glow switch makes each frame cheaper |
| an inconsistent restored state of the lights | the reads and the frame | totals capped; no frame across a cycle that went back or a span of 2^56 cycles | none | at most one missing frame |
| the run ends | the route's loop | the machine stopped | section 6.5 | the page shows `stopped: REASON` or `ended: REASON` with the lights held |
| pacing cannot keep up | `pace_wait()` | re-anchored after 100 ms of lag | none | the page shows a speed below 1 |

`cm2-launcher replay`, which has no result file, ends a startup failure
with the same message, less `; see panel.log`, and exit status 1.

A failure of the panel never ends a run once QEMU has started: the run's
outcome is its own (P2, P4). A panel the user asked for that cannot
start ends the run before QEMU starts, as `launch-failed`, because a run
without the view that was asked for is not what the user wanted, and
nothing has been done that a retry would repeat.

### 9.2 Diagnostics

- **The page** shows the machine's identity, the configuration and its
  hash, the speed, the run's state, and in its Diagnostics tab the
  frames and samples dropped, the channel's last sequence number, the
  last frame's cycle and modeled time and the statistics of group
  *emulator*
  (`design-panel-page.md` §6.1). A maintainer comparing two runs
  compares these numbers. For the picture it shows the drawing
  buffer's size and the pixel ratio it chose, and the glow switch lets a
  maintainer see the scene's radiance without the blur.
- **`panel.log`** holds the viewer's start line (its Ruby version and
  the bound port, never the token), each refused channel message, and
  each internal error, one line each, without backtraces. Request
  failures are counted, not logged, so a client cannot fill the log.
- **The lights' state** is inspectable like any element: `cm2-nano` test
  programs `expect` the lights' items, and `-v` traces show strobes as
  `enc latch-led` on their bundles (`design-array.md` §5.8).
- **The channel** can be read by `tools/panel/test-panel.rb`'s message
  decoder, which prints each message of a captured byte stream, for
  debugging the wire format.

## 10. Security

The panel is a local tool on the loopback interface, and its security is
in proportion: cheap measures against the attacks a local web server
meets, and a plain statement of what it leaves to the user, as the
project owner chose.

### 10.1 Trust boundaries

| Boundary | Input that crosses it | Defense |
|---|---|---|
| any local process, and any page in the user's browser, to the viewer's port | HTTP requests | 127.0.0.1 only; the request reader's limits; the token; the Host check; fixed responses; no request reaches a file or cm2 (sections 6.8, 10.2) |
| the viewer to the launcher | one URL line on the report pipe, and an exit status | at most 128 bytes read; accepted only as exactly one line of the fixed form followed by end of file; only printed and written to `panel.url`; the `panel` word set from the exit status the wait reads, never from bytes (section 6.9) |
| the viewer to `cm2-emu` | nothing | `cm2-emu` never reads the channel and shuts its end down for reading; it shares no other descriptor with the viewer and is not its parent (P5) |
| the launcher to the viewer | an argument vector, a descriptor map and the environment `LC_ALL=C` | `Process.spawn` with a vector, never a shell; the viewer checks its arguments and descriptors before anything else (sections 6.8, 7.5) |
| `cm2-emu` to the viewer | channel messages | validated field by field; the length checked before the payload is read; any violation ends the viewer (section 5.4) |
| the guest to the lights | the latch pattern, through microcode and Paris | numbers only; no guest-controlled string reaches the viewer or the page (section 5.4) |
| the guest to the glimpses | the micro-address's 16 bits that address the store, the control store's word there and the feed's codes, which the guest's microcode loads | numbers, and a description composed from cm2's own tables; the viewer checks every field's range and that the text is printable ASCII within its field (section 5.4) |
| the user's symbol file to `cm2-emu` and the page | up to 1 MiB of text, and the routines' and macroinstructions' names | the bounded reader and parser of `src/load/symbols.c`; the path reaches no message, only the file's SHA-256; names checked again by the viewer and shown through `textContent` (section 5.4; `design-panel-page.md` §6.6) |
| the guest to the framebuffer's picture | the picture the guest draws, through the framebuffer's renderer, as RGB-TILE pixels and `tile` events | colours only: the viewer checks each tile's sizes and place against closed sets and keeps at most one picture's tiles; the page checks each event against fixed bounds before it allocates or draws, and puts the bytes only into a canvas, never into the document as text, markup or a URL (sections 5.4, 6.8, 6.10) |
| the vendored three.js to the page | code running in the page: the library and the four example modules of its bloom pass | pinned by SHA-256, the release's own, checked at the viewer's start and by `make check`; the content security policy lets the page reach nothing but its own origin (section 10.2) |
| the viewer to the page | `model.json` | built by the viewer from HELLO, validated field by field (section 5.4), and from cm2's own tables; the page sets its text through `textContent`, a label's text through the canvas's `fillText`, and checks the scene's budget and each part's fields against fixed bounds before building it (section 6.11): what the page allocates from the document is bounded by those bounds, the 4,096 lights' instances, at most 512 parts and solids of at most 4,096 instances each, and at most 32 labels' canvases of at most 1,024 by 256 pixels |

Guest actions keep design §2.4's rule: no strobe pattern, rate or state can
cause host undefined behavior or an access outside memory the emulator
owns. Every index the lights form is a block of a range, checked by the
step's chip validator (`design-array.md` §7.2); a strobe's cost is bounded
by one pass over the lights; and nothing the guest does grows the lights'
memory.

### 10.2 What the viewer guards against

- **Other hosts.** The viewer binds its socket to 127.0.0.1, an address
  fixed in its code and taken from no argument, and the launcher accepts
  only a URL that names 127.0.0.1.
- **Other local users.** Anyone on the host can connect to 127.0.0.1. The
  token, 128 bits that the viewer draws from the operating system's
  random source (`SecureRandom`, section 6.8), is in the path of every
  request, compared in constant time, and absent from every place
  another user can see (the argument vector, the environment, file
  names). It passes from the viewer to the launcher on the report pipe,
  never through `cm2-emu`, and appears on the user's terminal, in
  `panel.url` (mode 0600 in a run directory of mode 0700) and in the
  browser's history.
- **Other web pages.** A page from elsewhere can send requests to
  127.0.0.1 but cannot read the responses without CORS, which the server
  never grants, and does not know the token. A page that rebinds its own
  name to 127.0.0.1 (DNS rebinding) sends its own name as Host, and the
  exact Host check refuses it. The page's origin is
  `http://127.0.0.1:PORT`, so a fixed port shared with another local web
  application shares its origin; a port chosen afresh for each run
  (`-P 0`) avoids that, and the user-facing documentation recommends it.
  The page closes its event stream on the final state, so an old tab
  does not keep requesting a later run's port.
- **Junk and slow clients.** A request head is at most 8 KiB and 32 lines
  and must arrive within 5 s; no body is accepted; at most 32
  connections and 8 event streams are open; a write that stalls 10 s
  ends its connection. One function reads and validates request heads;
  the responses are a fixed table loaded at start; no request byte
  reaches a path, a response header or the log (P9), so there is nothing
  to escape. No endpoint changes anything.
- **The page itself.** The content security policy of section 7.6 allows
  scripts and styles only from the viewer, connections only to it, and
  no images, frames, forms or base URL; nothing loads from another host.
  `index.html` has exactly one inline script, the import map, whose hash
  is in the policy, and no other inline script, no inline style and no
  event attribute, so the policy needs no `'unsafe-inline'`: an inline
  script added by any means other than editing that map, and the policy
  with it, does not run. The map is fixed text that names one file of
  the viewer's own origin, so it can send a module import nowhere else.
  Every text the page shows is set through `textContent`; the page never
  uses `innerHTML`, `eval` or `new Function`, and the vendored three.js
  has none of them (no occurrence in any of its six served files of
  r186). `Referrer-Policy: no-referrer` keeps the token out of any
  request the page might make elsewhere. The scene needs nothing else
  the policy forbids: its patterns are `DataTexture`s built from typed
  arrays, not images, and so is the framebuffer's card, a canvas filled
  through `putImageData()`, so `img-src 'none'` stays; and the page
  loads no worker, no `blob:` or `data:` URL and nothing by `fetch` but
  `model.json`.
- **The process boundary.** The launcher starts the viewer with
  `Process.spawn` and an argument vector, never through a shell, with the
  environment `LC_ALL=C`, an exact descriptor map and its own process
  group (section 7.5). The channel carries the configuration's text and
  hash and the symbol file's hash, never a path, and no byte of guest
  data except duties, running bits, the framebuffer's pixels and the
  glimpses' addresses, words and codes, rendered as numbers and cm2's
  own descriptions (section 5.4).

### 10.3 What it does not guard against

The viewer runs with the user's rights, like any local tool the user
starts; the project owner chose not to confine it (section 15.10). A bug
in its request reader, in Ruby or in its libraries that let a request
run code would give that code the user's rights: it could read the
user's files, the per-user key of design D13 among them, signal or kill
the launcher, `cm2-emu` and QEMU, change the run's files, and use the
network. It would still have no path into the machine through
`cm2-emu`, which reads nothing from the viewer, nor through the
launcher, which takes from it only a line of the fixed form and its
exit status (P5). The defenses between a local process or web page and
that code are the token, the Host check and the strict request reader
of section 10.2. This is a property of `-P`, stated here and in the
user-facing documentation, not a condition cm2 detects or reports at
run time.

Also outside the design: a local user who holds the viewer's
connections open, 5 s at a time, can deny the user the page, though not
the run; anyone who reads the user's terminal or browser history can
watch the lights for the length of one run; a browser extension or
another program with access to the user's browser can read the page, as
it can any page; and the vendored three.js runs in the page with the
page's rights, which are to draw and to talk to the viewer. A guest can
draw anything on the framebuffer, misleading text included, and the
card shows it as pixels, as the board's monitor would; a guest that
keeps the board busy costs the emulation thread at most a render and a
whole picture's sends per check (sections 6.3, 12.2), never a result.

## 11. Verification and testing

### 11.1 Map of requirements and invariants

| Requirement or invariant | Test |
|---|---|
| F1, L1-L5 | strobe unit tests; pinned tests (11.2, 11.3) |
| F2, P6 | integral oracle; idle-repeat test; engine pairs (11.4) |
| F3, P1 | refusal tests of `array_step_read()` and `cm2_array_read()`; the import check; source check; sense-output property test (11.2, 11.4) |
| F4 | frame, quantization and end-of-run tests (11.2) |
| F5, F8, P8 | viewer tests: `model.json`, layout with knobs; manual page checks (11.5, 11.7) |
| F6 | pacing tests with a test clock (11.2) |
| F7, N1, P2 | observer pair over every recorded stream with an erratic clock; felink session pair (11.4); the launcher's tests (11.5) |
| F9, N4, P9 | request-reader property tests; static checks of the page (11.5) |
| P3 | the import check; the observer pair with an erratic clock (11.2, 11.4) |
| P10 | the import check (11.2) |
| N2, P4, P5, P7 | outbox, end-of-run and channel tests with stand-in viewers (11.2); the launcher's tests with stand-in viewers (11.5) |
| N3 | benchmarks (section 12.4) |
| N7 | the suites' time, reported by the harness; every limit shortened through parameters (11.2, 11.5) |
| F10, F11, P11 | viewer tests: the cabinet's parts, the room's conditions, the static checks; manual checks of the picture against the photographs and of a duty ramp (11.5, 11.7) |
| F12, P12 | the room's layout conditions in the viewer's tests; the camera test of `placeCamera()` under JavaScriptCore; the manual camera walk (11.5, 11.7) |
| N8 | the manual performance check (11.7, 12.4) |
| N9 | the import map's hash test (11.5); the manual checks of the import map in three browsers and of the message with WebGL 2 turned off (11.7) |
| F13 | the picture step's and the RGB-TILE's unit tests (11.2); the viewer's tile tests, the wire agreement with tiles and the tests of `picture.js` (11.5); `design-framebuffer.md`'s guest scenarios G3 and G4 with a panel (its §11.5) |
| F14, F15 | the encoding and offer tests of CATALOGUE, STATS and MICROCODE (11.2); the viewer's channel, statistics and wire-agreement tests (11.5); `design-panel-page.md` §11 |

### 11.2 Unit tests (C, `tests/test_lights.c`, `tests/test_panel.c`)

- **Decode.** The lights act exactly when `enc_a` is 2, for all 16 codes;
  their action declares that it loads the lights' items, no bus, no stop,
  no error, node-local, own section. A zeroed `cm2_array_params_t` with
  the other fields set still creates an array.
- **P1.** `array_step_read()` with each lights item, called from a test
  part's drive and receive and from the chips' context, fails the array
  as a refused index. A source check: `src/array/lights.c` calls none of
  `array_raise()`, `array_raise_error()`, `array_record()`,
  `array_output()`, and only the step driver, the item tables and
  `cm2_array_read_lights()` call into it. The import check runs it on
  the compiled objects' symbols: `src/array/lights.o` references none of
  the four, and no object but `src/array/array.o`, which holds those
  three callers, references a symbol `lights.o` defines. A macro
  cannot hide a call from the symbols.
- **Import check.** `tests/check-imports.rb` with `tests/imports.txt`,
  run by `make check` (P1, P3, P10). Crafted objects must each fail it:
  one that imports `usleep`, one that imports `poll` and one that
  references `cm2_host_monotonic_ns`, each from a directory whose row
  does not list it; one outside the table that calls
  `cm2_array_read_lights()`, `cm2_array_read_observation()` or
  `cm2_array_trace_attach()`; a panel object that references an array
  function, and one that imports `posix_spawn`, `waitpid` or `bind`
  (P4); and a source file outside `src/platform/` with
  `__builtin_readcyclecounter()`, with `__builtin_ia32_rdtsc()` (on an
  x86-64 host) or with an `asm` statement. A source file that includes
  `<stdio.h>`, `<time.h>` and `<pthread.h>` and uses none of them must
  pass.
- **Strobe.** In test programs: a STORE with LATCH-LED lights each chip
  whose processors have no condition-and-carry, and darkens each chip
  where one has, with Led-Enable set; Led-Enable clear gives dark; a
  clear Global-Enable changes nothing (the inference of reading L2); a
  strobe in LOADA, READ, LOADI, RUG and NOP gives dark; a ROUTE strobe,
  with the test harness's router part supplying message-present terms,
  lights the chips with a message; in a machine of two sections, a
  strobe in one section's record leaves the other's latches and
  `latched_at` alone; power-up gives dark latches and zero totals; only
  ranges whose cycle includes the lights' action write light inputs or
  commit. Every case but the ROUTE's runs in both engines and in the
  packed engine with `array-chips-alone` on and off, so a strobing STORE
  that the chips take alone runs once on the one-pass step and once bus
  by bus, and the lights' items agree across the four runs; the
  chips-alone counter shows which step ran. A strobing STORE whose
  bundle keeps the step bus by bus for another reason, a test part
  acting in the same cycle whose action declares a bus in `may_drive`,
  strobes as well, and so does a strobing STORE under CUBE-CNTL 7,
  which latches and takes the one-pass step beside its cube bus
  (`design-array.md` §6.12). Each test cites the reading it pins and its
  section 5.2 entry.
- **The worked example** of section 6.12, step by step, through the items
  and through `cm2_array_read_lights()`.
- **Restore.** Every lights item restores alone, in every order, to the
  same state; out-of-range values are refused with the element named;
  `light-latched-at` restores every block of its section; reads of a state
  with `latched_at` above the cycle or totals near 2^63 are defined and
  capped.
- **Quantization.** `panel_duty()` against a reference that computes
  `255 · a + ⌊c/2⌋` exactly in two 64-bit halves and divides by long
  division: every `a ≤ c` for `c` from 1 to 1,000, random pairs with `c`
  up to 2^56 − 1, and every exact half-step for `c` up to 1,000; the
  result never exceeds 255.
- **Frames.** The first sample is uncovered; a sample at the same cycle
  stands still; one at an earlier cycle is uncovered and re-baselines,
  and so does a span of 2^56 cycles; a total below the previous one
  gives duty 0; a held frame gives 255 and 0 from the latches and
  `cycles` 0, also after the cycle went back.
- **Offered frames.** `panel_offer_sample()` on one end of a socket
  pair: the first sample offers nothing, even with a sequencer running;
  a covering sample a frame of duties naming the running sequencers; a
  sample that stands still nothing while they stay, and a held frame of
  the latches, once, when they change. A restore that goes back while
  they change offers nothing, so the page's "held" row does not flip,
  and the next frame of duties carries the change; a span of 2^56
  cycles offers nothing. With a stub `send` that returns `EAGAIN`, a
  frame of duties waits in the outbox, the held frame of a later change
  is dropped and counted, and `shown_running` keeps the frame of duties'
  sequencers; once sends succeed, the next sample offers the held frame
  again, and the reader receives the frame of duties and then the held
  frame, which carries the change and the drop.
- **Encoding.** Each message encoded by `channel.c` matches a byte-exact
  expectation written in the test, an RGB-TILE of each picture size at
  its first and last place among them; a frame's flags carry held in
  bit 0 and sequencer x's running in bit 1 + x; HELLO's flags carry
  bit 1 exactly when the identity names a framebuffer, and bits 2 and 3
  as the symbol file given and known; HELLO carries the title, the
  symbol file's hash and the configuration text padded to its field;
  the CATALOGUE carries the build's catalogue in order, `values`
  counting an entry scoped per sequencer once per sequencer; a STATS
  carries its values in catalogue order; a MICROCODE carries the
  glimpse's fields, its feed entries newest first, each a name or a
  code, and zeros after them;
  the largest frame is 4,144 bytes, an RGB-TILE 3,096, a MICROCODE 3,496
  and a STATS at most 1,584; sequence numbers are consecutive and wrap
  from 2^32 − 1 to 0.
- **Statistics samples.** With a test clock and the inspection of a
  small machine running a loop: no statistics sample before 250 ms of
  host time since the last; one
  after the frame and before the picture step; a STATS then one
  MICROCODE per sequencer; `host_ns` counts from `panel_open()`, and
  with the test clock standing still each STATS's is one more than the
  last; with a stub `send` that returns `EAGAIN`, the STATS and the
  glimpses are dropped and counted in the next STATS's `dropped`, never
  in a FRAME's; with a stub `send` that takes part of a FRAME, then
  returns `EAGAIN` for the STATS, then takes everything, the STATS is
  dropped and the MICROCODE offered next completes the FRAME and is
  sent; a statistics read that fails sends nothing more that time.
- **The picture step.** The step of section 6.3 with a stand-in
  inspection whose generation and picture the test sets, on one end of a
  socket pair: no render before the eighth frame due since the panel
  opened or since the last check, none while the generation stays; the
  first render sends every tile, 640 tiles a frame in raster order from
  the cursor; a render that changes no tile sends nothing, one that
  changes one tile sends that tile, a colour-table change sends exactly
  the tiles that show a changed entry, and a change of size sends every
  tile. With a stub `send` that returns `EAGAIN`, nothing enters a busy
  outbox, no frame or final message waits behind a tile, `dropped`
  counts no tile, and the marked tiles go once sends succeed. A reader
  that reads slowly, in random slices, makes the step stop at a busy
  outbox and resume. In every case the tiles the reader receives,
  applied in order, rebuild the stand-in's colours byte for byte. A
  picture function that fails ends the picture with no warning of the
  panel's, and the frames go on; the end of a run sends no tile; a
  machine without a framebuffer sends no tile and takes no picture step.
- **Running sequencers.** In `tests/test_machine.c`, the panel's
  observer on a 65,536-processor machine of four sequencers, its
  channel read as the viewer reads it: the fresh machine, whose cores
  are halted, passes no cycle and gives no frame; frames name all four
  sequencers running once the bring-up starts them on a loop, all but
  one once that one alone takes the halting reset, and one fewer once
  another is held in reset; once every core has halted, a held frame
  names none, and a further sample with nothing changed gives no frame
  (reading L6; section 6.3). With the socket refusing bytes when the
  last cores halt, the held frame that names none enters the outbox
  and the panel counts it as shown; once the socket takes bytes, the
  next observer call, whose sample offers nothing, writes it.
- **Outbox.** A socket pair whose reader never reads: the panel's end is
  nonblocking, 10,000 offered frames complete, no offer waits (a bound
  of 1 s, which a call that never waits meets on a loaded host, catches
  a wait added in the code), the frames are counted as dropped, a frame
  offered while the final frame, the final STATS or a STATE is pending
  is counted as dropped, and once the reader drains it receives the
  final frame, the final STATS and then the final STATE. A reader that
  reads in random slices of 1 to 200 bytes, with the send buffer set to
  one message, sees only whole messages in order (P7). A stub `send`
  that returns `EAGAIN`, `ENOBUFS`, `EINTR` and `EPIPE` checks the
  classification. A reader that closes: the next offer closes the panel,
  warns once, and the run goes on. A stand-in viewer that writes to the
  channel changes nothing (P5).
- **End of run.** With a fake route and a reader that never reads:
  `ended` returns without waiting, under the same bound, and
  `panel_close()` returns within `flush_ms`, shortened to 100 ms, and
  closes the channel. With a reader that reads, the final frame arrives,
  then the final STATS, then the final STATE, then end of file; with no
  `ended` call, `panel_close()` sends the final STATE, ended and
  `interrupted`. `panel_close()` waits for no process: the reader is a
  thread of the test.
- **Taking the channel.** `panel_open()` on one end of a socket pair:
  HELLO, the CATALOGUE and the first STATE arrive, byte for byte as the
  test writes them; a configuration text of 1,024 bytes is refused with
  `CM2_ERR_INVALID`; the end is nonblocking and shut down for reading,
  raises no SIGPIPE once its peer has closed, and has a send buffer of
  at least 64 KiB, which on a machine with a framebuffer reads back as
  what the kernel granted of the 4 MiB asked for. An allocation of the
  two pictures that fails gives one warning and no tile, and HELLO still
  sets bit 1. It fails with `CM2_ERR_INVALID` for a closed descriptor, a
  regular file, a pipe and a datagram socket, each leaving the
  descriptor as it was, and for an identity the viewer refuses: 32
  processors with one sequencer, 65,536 with two, a clock other than 7
  MHz and an unbuilt memory size; every partition the configuration
  accepts opens. A peer that has already closed fails nothing: the panel
  closes with one warning, and later offers return at once. A source
  check that `src/panel/` calls no `read`, `recv`, `recvfrom` or
  `recvmsg` (P5). `cm2-emu serve -r FILE -P 5`, with neither `-c` nor
  `-s` and with the session's synthetic sides holding the other ends,
  writes HELLO naming the snapshot's configuration hash before it builds
  the machine: a test hook that counts machine builds reads zero when
  HELLO arrives.
- **Pacing.** With a test clock and a recording sleep function: the first
  call anchors; a call 5 ms of modeled time ahead sleeps 5 ms; a call
  behind does not sleep; 150 ms behind re-anchors; a call 400 ms ahead
  returns with the clock at its target; a sleep function that returns
  early, as after a signal, still brings the clock to the target;
  modeled time that goes back re-anchors; a sequence of calls whose times
  advance by at most 1.2 ms each, as in the full-system route, never
  waits more than 1.2 ms in one call.

### 11.3 Pinned tests

- LED-CS in a STORE carries the Global-latch's output, gated by
  Led-Enable [BETA pp. 8, 16, 29; manual §7.6, §11.4], and a light is lit
  when every processor of its chip holds 0 [PARIS60 p. 307]: the STORE
  cases of section 11.2 cite them as reading L2.
- The display after cold boot. With the 1991 microcode and
  `coldboot-paris`, a machine left idle shows, from the self-address
  field that the scan covers first, four planes with every light dark,
  then one plane per chip-number bit lighting the chips whose bit is 0
  (manual §11.4, "Defaults", an inference). The test checks those planes
  in order and nothing after them, since whether cold boot leaves data
  above `0x600` that would add planes has not been checked (manual
  §11.4). It reads the image through a path variable and is skipped
  without it. It pins readings L1 and L2 together, since under the
  alternative of L1 the chip-number planes would show their complement,
  and it pins the layout once a photograph or video of that pattern is
  found (manual §22, question 27).

### 11.4 Differential and property tests

- **Engine pairs.** The lights' items are canonical, and the array's
  comparisons walk the canonical state from the item tables' flag
  (`design-array.md` §7.8), so its pairs compare them: scalar against
  packed at every bundle, sharded against one thread at every barrier
  and at every shard count, fused against unfused, idle skipping against
  stepping (design §12.1; `design-array.md` §11.4). The random bundle
  generator issues LATCH-LED in `enc_a` and RUG writes of the error
  register's Led-Enable bit, at rates that make strobes and enabled
  chips common. With `array-chips-alone` on, the packed engine takes a
  strobing STORE that the chips take alone in one pass while the
  reference engine takes it bus by bus, so the scalar-against-packed
  pair compares the lights' items across the two steps at every such
  bundle (`design-array.md` invariant I20). The fusion generator
  perturbs LLS and LILS runs in every field, ENC-FLD-A included, so
  some carry LATCH-LED in a STORE; such a
  run must run unfused, and the fused-against-unfused pair fails on the
  lights' items if it does not.
- **Coverage of the lights' fields.** For each of `light-latch`,
  `light-lit-before` and `light-latched-at`, at the first and the last
  chip or section of a machine of two sections, a restore to a different
  value changes the state digest, appears in the walk of the canonical
  state, is named by the state comparison of the differential runs as
  the first divergence from an unchanged copy, and appears as an `init`
  line in a trace attached afterwards, which replays to the same digest.
  The array's traversal test covers every canonical field this way
  (`design-array.md` §11.2); this one names the lights' fields so that a
  table edit that drops their flag fails here.
- **Integral oracle.** Random strobe schedules over random levels, with
  runs of idle bundles issued through `cm2_array_repeat()`, on machines of
  one to four sections; at random view cycles, every light's
  `lit_cycles` equals a count kept by an independent simulation that
  steps every cycle and keeps one latch per light. The oracle shares no
  code with the lights model.
- **Sense outputs.** The same random stream with LATCH-LED removed from
  every record gives the same sense outputs at every sample, the same
  state apart from the lights' items, and the same inference record (P1).
- **Observer pair.** Every recorded access stream in the suite replays
  with an observer that paces on a test clock returning erratic times and
  takes a frame, a statistics sample and the glimpses, with a symbol
  file, at every delivery point, writing to a stand-in viewer, and
  without one; both replays pass (every reply and END match the
  recording) and end in the same state and inference-record digests
  (P2). The felink session's test, which feeds frames from a recording
  over a socket pair, compares its reply bytes with and without the same
  observer.
- **Snapshot.** Restoring a snapshot and running on gives the lights'
  items the uninterrupted run gives (design §12.1's snapshot pair, with
  the lights in the compared state).

### 11.5 The viewer's and the launcher's tests

The viewer's tests, `tools/panel/test-panel.rb`, are Ruby with its
standard library, in the manner of the research tools' tests: each check
prints one line, and each run of the server is bounded, with its limits
shortened through `--limit`. They start the real server as the launcher
does, with a socket pair and a pipe it inherits, and drive it with a
client built on `Socket`, so no browser is needed.

- **Start.** Descriptor 3 a datagram socket or a regular file,
  descriptor 4 a regular file or a pipe's read end, a port with a
  leading zero or above 65,535, or a missing argument: exit 1 with one
  line, before anything is written to descriptor 4. With `--port 0` the
  server listens on a port the system chose, on 127.0.0.1 and no other
  address; with a port another socket holds, it exits 1 with
  `cannot listen on 127.0.0.1:PORT: ...`.
- **Report.** After HELLO, and not before, descriptor 4 yields exactly
  one line, `http://127.0.0.1:PORT/TOKEN/` with the bound port and 32
  lowercase hexadecimal digits, then end of file; the server answers at
  that URL. Two starts draw different tokens, and the token appears in no
  argument, no environment variable and no line of the server's
  standard error.
- **Channel.** A valid HELLO and frames give `model.json` and events
  with the expected content. Each rule of section 5.4 broken in turn
  (each header field, each HELLO field, a HELLO whose length is not 1,184,
  a FRAME before HELLO, a second HELLO, a sequence gap, a short payload,
  a length one too large, a nonzero reserved byte, a bad name, a frame
  running a sequencer the machine lacks, a frame flag beyond the
  running bits, a HELLO flag above bit 3, an RGB-TILE after a HELLO
  without bit 1, a tile with each field out of range, a width and height
  of different sizes, a tile whose length is not 3,080, a configuration
  text with a byte above 0x7e) ends the server with status 1 and one
  line naming the field. A second CATALOGUE, a STATS before the
  CATALOGUE, an entry code out of its table, a STATS of the wrong
  length and a MICROCODE for a sequencer the machine lacks are each ignored
  with one line in `panel.log`, and the server goes on; a MICROCODE with
  no STATS before it is taken as its sequencer's latest glimpse. A
  frame's event carries its running mask. A sequence that
  wraps from 2^32 − 1 to 0 is accepted. End of file before HELLO, or
  inside a message, ends it with status 1 and its line; between messages
  after HELLO, with 0.
- **Tiles.** The tile table keeps the latest version of each place, and
  a tile of the other picture size empties it; a stream that opens late
  receives every tile once, after the frame and before the state; a
  stream held behind while a place changes twice receives only its
  latest version; and at end of file each stream receives the frame,
  the tiles it lacks and then the state. `model.json` gives
  `framebuffer` from HELLO's bit 1, true and false.
- **Wire agreement.** A small C program built with the tests,
  `panel-feed`, writes HELLO, frames and states through the real
  `channel.c`; the server reads them, so the two sides of the format are
  checked against each other, frames and held frames with no sequencer,
  one, all but one, a random set and all of them running, and, after a
  HELLO with bit 1, tiles of both picture sizes at their first and last
  places; the catalogue, statistics samples at one and four sequencers
  with values at 0 and 2^64 − 1, and glimpses with feeds of 0 and 8
  entries, named and unnamed, which the server turns into `model.json`'s
  `statistics` and into `stats` and `microcode` events whose fields the
  test compares with what `panel-feed` wrote. It is a file of its own,
  `tools/panel/test-panel-wire.rb`, which the suite runs in every build
  variant, the sanitizer builds among them.
- **Requests, property tests.** Random heads (random bytes, random
  printable lines, random methods, targets, versions and headers),
  oversize heads and lines, more than 32 headers, a head sent one byte a
  second, bare CR and bare LF, folded headers, header names with
  separators, non-ASCII bytes, a body header, a missing, foreign or
  repeated Host, the port-less Host forms with and without port 80, a
  wrong token of the right length, and traversal and encoding attempts
  (`/TOKEN/../x`, `%2e%2e`, `/TOKEN/panel.js?x`, `//TOKEN/`,
  `/TOKEN/examples/jsm/../../panel.js`, `/TOKEN/examples/jsm/shaders/`,
  `/TOKEN/examples%2Fjsm/shaders/CopyShader.js`,
  `/TOKEN/examples//jsm/shaders/CopyShader.js`): each gets
  one of the fixed responses or a closed connection within the deadline,
  never a file's content other than the fixed table's, and the server
  keeps serving.
- **Headers.** Every response carries the policy and the other headers of
  section 7.6.
- **Limits.** A connection beyond the connections limit, lowered and
  held by event streams so no slot can expire, is closed unanswered;
  the ninth event stream gets 503; a client that stops reading its event
  stream is dropped after the write limit while the others keep
  receiving; a slow stream receives the latest frame, not a backlog. A
  request head or a write that keeps making progress past its deadline
  is cut off at the deadline all the same.
- **Order of frames and states.** Every event stream writes a frame
  before the state stored with it, in three cases: a stream that opens
  after a frame and a state have arrived receives the frame first; a
  stream held behind (its client stops reading while the channel
  delivers frames, the final frame and the final STATE, then reads
  again) receives the final frame, then the final state, and nothing
  else after; and a stream that opens in the second after end of file
  receives the final frame and then the final state. With no final
  frame (a run whose array failed), the final state alone.
- **End.** At end of file the server sends every stream what it has not
  written, frame before state, and exits 0 within 2 s.
- **Layout.** For every machine the configuration accepts (8K/1, 16K/1,
  16K/2, 32K/2, 32K/4, 64K/4), and for every combination of the knobs,
  `light_position()` gives each of the 4,096 chip numbers a distinct
  position inside its face, never a slot without chip lights, and
  `model.json` lists each of the machine's chips once and no other
  (P8). A model without a row is refused. `model.json` is at most
  300,000 bytes at 65,536 processors, carries `cm2-panel-model 6`,
  lists 14 readings, gives `title`, the configuration's pairs in
  canonical order, `symbols` from HELLO's bits 2 and 3, and the
  catalogue's entries as `statistics`, each field as its word.
- **The cabinet's parts.** The parts are 41 boxes, 11 prisms and 10
  labels; every copy of every part, its repeat's offsets computed by
  the test's own reading of the rows, lies inside the enclosure, and
  every part names a material the cabinet's table defines; the eight
  subcube boxes
  do not overlap and leave the gap between them on every axis; each
  subcube is drawn as its body and its window, which together fill its
  box and meet at its interior's plane, the body's door face the
  `interior` and the window's the `window`; each face's centre from
  `face_frame()` lies between the interior and the window's outer face,
  and `grid_offset` from the door's centre toward the channel between
  the columns, and the whole grid of slots and rows around it lies within
  the door's rectangle. The front lower left face's centre is pinned at
  (−0.32975, 0.4615, 0.7075), within 10⁻⁴. The window's face lies
  `window_step` behind the enclosure's; the upper subcubes' tops are
  the grating, `top.recess` down. The bezel is 1/32 to 1/16 inch, the
  owner's estimate; door by door, the copies in front of its window are
  its four bezel strips, `bezel_width` wide, the two of each pair on
  opposite edges and each spanning its edge, from the window's face to
  the enclosure's, 16 copies of each part, and no other part, so no
  fixture is drawn on a door. Each
  upper subcube's top has two frame rails along x and two along z within
  its footprint, from the grating to the top. Each band face has four
  rails, as many at the fins' foot as at their head, on the mesh, and a
  post the band's height stands at each corner. Each upper subcube's two
  sides facing the channels carry one vent strip each, from the
  channels' top to the grating, and no body face is vented. `mirrored()`
  refuses a prism whose profile is not symmetric along the mirror's
  axis and a repeat row that moves along the axis and across it at
  once. Each of the band's four faces has its fins, deep at the foot and
  at the head in turn, as their profiles show, every two neighbours a
  pitch apart of different kinds, inside the band, every neighbour a
  pitch apart but for one wide gap across the channel. Each of the four
  channel faces has `slats.count` slats, their top `slats.drop` below
  the cabinet's top and level with the channel's. The Status panel's
  parts lie inside the panel, each lamp and knob body on its switch
  plate's face and each knob's bar on its body, its
  four tiles, plates, lamps and knobs, its heading "Status" and its
  letters α, δ, β and γ at the top left, top right, bottom left and
  bottom right of each block. In `model.json`, sequencer x's switch
  lamp is centred on the dome of the plate its letter marks, α, β, γ
  and δ for x from 0 to 3, in front of it, and lit exactly when the
  machine has sequencer x, so one is lit at 8,192 processors and four
  at 65,536; its tile lamp lies within the tile its letter marks, in
  front of it and clear of the letter. The emergency stop's button and opening
  stand on its bezel, inside it, in front of the slats and below the
  panel, with its three lines and their colours. Every label's fonts
  and weights are among those `scene.js` lists, read from its text.
  In `model.json` parsed as
  JSON, as the page reads it, `led.seen_through` names a cabinet
  material whose transmittance is from `scene.js`'s
  `TRANSMITTANCE_MIN`, read from its text, to below 1, and the panel has
  a clear coat, its roughness and a base specular, each 0 to 1, and the
  window is rougher than the panel's clear coat, satin against gloss. Of
  every face of the cabinet's parts, the room's solids and the room's
  box, the eight windows' door faces are exactly the ones with a
  transmittance material, which the division of the lights' radiance
  by t and the glow's per-mesh occluder rule both rely on.
- **The room.** Every solid names a material the room's table defines,
  and the emitted lamps are the 16 of section 5.7, each inside the
  room. `check_room()` returns no failed condition for the table as
  built (section 5.7). Each condition is shown to bite, on a copy of the
  table changed in one place, which `check_room()` must report under
  that condition: the bounds' right side at 4.35 m, past the right wall
  brought in by m (condition 1); the bounds' top at 2.2 m, within R of
  the centre (condition 2); the lowest elevation at −40° (condition
  3); the ledge moved 0.05 m toward the cabinet, into the bounds grown
  by m (condition 4); the DataVault's inner radius at 0.15 m, where the
  floor's δ would be asin(2) (condition 5).
- **The camera.** Where JavaScriptCore's shell exists (the `jsc` path
  of the syntax check below), the tests write the `model.json` of a
  65,536-processor machine to a temporary file and run
  `tools/panel/test-orbit.js` with `jsc -m`, the file's path as its
  argument. The driver imports `web/orbit.js`, the page's own module,
  and runs `placeCamera()` over 72 azimuths 5° apart, 15 elevations
  from −10° to 60°, and the requested distances 0.5, 1, 2, 5.2 and 9 m,
  5,400 placements. Since the floor changes slope only at four azimuths
  per ring, s − δ − `elevation_ramp_deg`, s − δ, e + δ and e + δ +
  `elevation_ramp_deg` modulo 360°, it adds for each of them the same
  15 elevations and 5 distances at 0.025° below it, so that the step
  below crosses it: 600 placements for the DataVault's two rings, 6,000
  in all. It then repeats the run on a copy of the model whose rings are
  turned by −20°, the body's arc 355° to 85°, so that an arc and its
  ramps cross 0°: 12,000 placements. For each:
  - the position lies inside the room brought in by m, and at least m
    from the enclosure, from every box solid and from every ring, each
    distance computed without the clamp: to a box by clamping the point
    into it; to a ring by clamping the point's angle, measured around
    the circle from the arc's centre, to the ring's arc, its radius
    along that angle to the ring's radii and its height to the ring's
    heights, which is exact for an arc under 180°;
  - a step of Δ = 0.05° in elevation from that state moves the camera
    by at most K · Δ, and one in azimuth by at most K · (1 + s) · Δ, Δ in
    radians, where K = D · (1 + D / h), D is the greatest distance from
    T to a corner of the bounds, h the least distance from T to the
    plane of a face of the bounds or of the grown enclosure, and s the
    floor's steepest slope, the greatest (θ_r − θ₀) /
    `elevation_ramp_deg` over the rings. The bound follows from section
    6.11's steps: a camera at its requested distance d moves d · |Δu|;
    one held on a face at distance t from T, whose plane lies h_f from T,
    moves along the face by at most t · (1 + t / h_f) · |Δu|, which is at
    most K · |Δu|; and |Δu| is at most Δ for an elevation step, since θ′
    moves no more than θ, and at most (1 + s) · Δ for an azimuth step.
    With the table's values D = 8.317 m, h = 0.6875 m (the bounds' floor
    below T), K = 108.9 m per radian and s = 2.291, so the bounds are
    0.095 m and 0.313 m. Over a grid of azimuths 0.1° apart a scratch
    script found the largest steps to be 0.080 m in elevation, near
    φ = 321.5°, θ = −5° at 9 m, where the ray's exit passes from the
    bounds' floor to their side, and 0.114 m in azimuth. A jump of the
    kind a collider against the DataVault makes, 3.4 m in one step
    (section 15.20), fails at once.

  It also checks the five rows of section 6.11's worked example, printed
  there to three decimals, within 10⁻³; `nearPlane()` against its
  formula; and, at the start view with canvas aspects 0.5, 0.75, 1, 16/9
  and 3, that each of 121 points spread over the `display` solid's
  screen lies inside the camera's frustum with the vertical field
  `verticalFov()` gives. The driver prints one line per failure and
  `ok N` with N the placements checked; the Ruby test passes when the
  output is exactly `ok 12000`, and fails with the output otherwise, or
  after 30 s. Elsewhere the check is skipped with a
  message, as the syntax check is.
- **Static content.** The keys of the content table are exactly `NAMES`
  without `events`, which the event streams answer and which has no
  content (P9), derived as section 6.8 says; `SHA256SUMS` lists exactly
  `THREEJS_FILES` and `LICENSE`, each once, and every one of them,
  `LICENSE` included, has the hash it lists, which for every file is the
  release's (section 14); the viewer itself checks the served files and
  not `LICENSE`, which it does not serve. A copy of `SHA256SUMS` with a
  name repeated, and a page file whose extension the content-type table
  lacks, each fail the start. `index.html` has exactly one `<script>`
  with content, of `type="importmap"`, before every other `<script>`;
  the base64 SHA-256 of its content equals the one `'sha256-...'`
  source of the policy's `script-src` in `SECURITY_HEADERS`, and the map
  parsed as JSON is exactly `{"imports":{"three":"./three.module.js"}}`;
  it has no `<style>`, no `style=` and no `on...=` attribute. No served
  JavaScript file has `innerHTML`, `eval(`, `new Function` or `import(`;
  the page's own modules have no absolute URL, and `instanceColor`
  appears in one function of `scene.js` only (P11).
  `three.module.js` contains the line the tone curve replaces exactly
  once, and `UnrealBloomPass.js` the line of its `render()` that makes
  `materialHighPassFilter`, the internal field the glow replaces, the
  material of its first step, exactly once. `scene.js`'s
  `SCENE_SAMPLES` equals the samples `three.module.js` gives its scene
  target, on its one line that sets them.
- **The import graph.** In every served JavaScript file, every line that
  starts, at its first column, with `import`, `export` or `}` and names a
  module (`from '...'`, or `import '...'`) names either a relative path
  that resolves, against the file's own name, to a served name, or
  exactly `three`, which the import map resolves to `three.module.js`;
  no other name is bare. The page's own modules import exactly the edges
  of section 6.10's table, by relative paths. Comment lines, which start
  with whitespace or `*`, are not imports, so the example modules'
  documentation lines that mention `three/addons/...` are not read as
  imports.
- **The shapes.** Where `jsc` exists, the tests run
  `tools/panel/test-shapes.js` with `jsc -m`; it imports `web/shapes.js`,
  the page's own module, and checks that `profileProblem()` accepts a
  16-gon, a clockwise square and a triangle and refuses crossing edges,
  a retraced edge, a vertex touching an edge, overlapping edges that
  are not neighbours, edges of no length, three points on a line, too
  few or too many points, a string and a coordinate past the bound;
  and that the bounds on coordinates and lengths hold at and past their
  limits.
- **The picture's card.** Where `jsc` exists, the tests run
  `tools/panel/test-picture.js` with `jsc -m`; it imports
  `web/picture.js`, the page's own module, and checks its event checks
  and its conversion to RGBA, which are pure functions: tiles of each
  picture size at their first and last places are accepted and give
  the expected RGBA bytes; sizes outside the two, places that are not
  multiples of 32 or lie outside the picture, and lengths other than
  3,072 decoded bytes are refused.
- **Statistics.** Where `jsc` exists, the tests run
  `tools/panel/test-stats.js` with `jsc -m`, which tests `web/stats.js`
  as `design-panel-page.md` §11.2 says, and expect its exact count.
- **Syntax.** Every served JavaScript file and the four test drivers
  pass JavaScriptCore's `checkModuleSyntax` where `jsc` exists, as
  `panel.js` does; elsewhere the check is skipped with a message.

The launcher's part runs in the launcher's suite (`design-frontend.md`
§11.2), with that suite's fake machine and fake QEMU, and with stand-in
viewers: small Ruby scripts that take the viewer's arguments and
descriptors and behave as each test asks. `panel.rb` takes the viewer's
directory and its limits as arguments (section 6.9), so the tests pass a
stand-in's directory, a URL limit of 200 ms and end waits of 100 ms:

- **A valid report.** The launcher prints `cm2-launcher: panel at URL`, writes
  `panel.url` with the line, mode 0600, and spawns QEMU only once it has
  both the line and `ready`, in either order. With `-P 0` any valid port
  is accepted; with `-P N`, a line naming another port is refused.
- **A bad report.** A line with another host, a port with a leading zero
  or above 65,535, a token of 31 digits or with an uppercase hexadecimal
  digit, no line feed, a second line, a byte after the line, or 129
  bytes: `viewer did not report its URL`, the stand-in killed and
  reaped, `end` sent to the fake machine, QEMU never spawned, result
  `launch-failed`.
- **An early exit.** A stand-in that exits at once with status 1, with or
  without part of a line written: `viewer exited during startup with
  status 1`.
- **The machine first.** A fake machine that ends before `ready` without
  writing HELLO, with a stand-in that then exits 1 for want of it: the
  run's failure is the machine's, also when the stand-in's exit and the
  pipe's end of file are read before the control channel's end, since
  the launcher acts on a failed report only once that channel has given
  `ready` or its end. A `machine.err` that cannot be opened: the
  stand-in reads end of file at once and is reaped, and no stand-in
  outlives the launcher.
- **Silence.** A stand-in that never writes, or writes the line and keeps
  descriptor 4 open: `viewer not ready within 10 s`, here after 200 ms,
  the stand-in killed and reaped.
- **A loss.** A stand-in that reports and exits during the run, with
  status 1 or by a signal the test sends it: nothing is printed until
  every child has been reaped, then the line for a lost viewer, with the
  status or the signal; result `panel lost`; the fake machine's run is
  unaffected.
- **The end.** A stand-in that exits 0 at the channel's end of file:
  result `panel ok`, and no line, whether the stand-in is reaped before
  or after the fake machine, which the test orders by having the fake
  machine block on a full control channel after it closes the panel's.
  One that exits 1 at the end: `panel lost`. One that ignores end of
  file and SIGTERM: SIGTERM after the first wait, SIGKILL after the
  second, result `panel killed`, and its line. A second SIGINT during
  the end wait sends SIGKILL to the stand-in at once.
- **A late report.** A stand-in that reports only after the fake machine
  has ended and been reaped, within the URL limit: the report is
  accepted, and the end wait begins at the report, not at the machine's
  reaping, so the stand-in is not signalled before its first wait has
  passed.
- **The spawn.** A stand-in that writes its descriptors, argument vector,
  environment, signal mask and process group to a file: exactly 0 to 4,
  the vector of section 7.5 with no token, `LC_ALL=C` alone, an empty
  mask and a group of its own; the machine's stand-in holds its end of
  the channel as descriptor 5 and has `-P 5`.
- **Replay.** For `cm2-launcher replay -P`, a bad report sends the fake
  `cm2-emu replay` SIGTERM, and the command exits 1 once both have been
  reaped. A fake `cm2-emu replay` that finishes at once, with a stand-in
  that reports after 150 ms of a 200 ms limit: the report is accepted,
  the stand-in serves to its end of file and exits 0, and the command
  exits with the fake's status 0.

The panel's own files are ASCII. `tests/check-ascii.sh`, which checks
`.c`, `.h`, `.mk`, `.sh`, `.rb` and Makefiles, also covers `.js`, `.html`
and `.css` files, the import table `tests/imports.txt`, and extensionless
files that start with `#!`, such as `cm2-panel`; it skips
`third_party/threejs/`, whose release has non-ASCII bytes in 20 lines
of `three.core.js` and in `LICENSE`.

### 11.6 Sanitizers

`make check-asan` and `make check-ubsan` run the lights' and the panel's
C tests: the lights' indices and capped arithmetic, the quantization, the
encoder's bounds, the outbox, the channel's checks, the picture step's
comparison and tile copies at both picture sizes, and the final flush.
`make check-tsan` runs the sharded engine pair with strobes, where each
shard writes its own blocks of the lights' state and of the light
inputs.

### 11.7 Manual checks

On the primary host, in current Safari, Chrome and Firefox:

- **The import map, first.** The page loads; the console shows no
  policy violation and no unresolved module specifier; the network panel
  shows `three.module.js` fetched once and the four example modules
  fetched; the glow switch changes the picture, which shows the bloom
  pass loaded and runs on the shared three.js. If a browser on the
  primary host refuses the hashed map, the design falls back to the
  on-disk import patch of section 15.14, a design change recorded there.
- **The page.** It renders the scene; the console shows no three.js
  warning; with a test program or a cold-booted machine the lights
  change; dark positions and the middle slots are dark; the section
  tint distinguishes four sections; a stopped run shows its reason and
  the held lights, and the page stops
  requesting events.
- **The picture against the photographs**, from the reader's own copies
  of THIELPH, MIMMSPH and ICMPH, at the start view with a 64K machine on
  the blinking display: the cube of eight subcubes with its band of
  fins, its channels of slats, its doors, glass edge to edge in a thin
  bezel, and its plinth, and the
  Status panel and the emergency stop in the front channel; lit lights
  red dots, their cores red and not white, with halos merging along
  strips; unlit lights invisible; the DataVault curving around the
  right side with its tiled face; the dark display on its ledge in the
  right of the picture, and the ledge's top edge, in sight; the raised
  floor's tiles, the ceiling's grid and its lamps; the lamps' crisp
  reflections in the lacquered panels and frames, and their soft,
  blurred reflections in the satin windows lying over the lights, seen
  from a low view; no lettering on the doors. A close view of the front
  channel, from the owner's own copies of CM1PH and ICMPH: the panel's
  heading, letters, tiles and knobs, a lamp lit above the knob of each
  sequencer the machine has and on the tile of each sequencer that
  runs, and no lamp to be seen on the other tiles, the stop's bezel,
  button and marking, the slats and bars, the zigzag of the band's
  fins seen from aside; the round locks that MIMMSPH and ICMPH show at
  the doors' edges toward the channel are left out on purpose. The
  camera's response constants are tuned here, in the order exposure,
  `LED_RADIANCE` for the cores' edges, `GLOW_STRENGTH` for the halos,
  then `GLOW_RADIUS`.
- **A duty ramp.** `panel-feed` (section 11.5), in a mode that writes
  the same frame over and over, gives light m the duty 255 × (m mod 32)
  / 31, its place on its board: down every strip the halo grows steadily
  from an invisible first light to a full last one, and with the glow off
  the cores still grow, steeply at first, from invisible to the LED's
  full red within the first few lights.
- **The camera walk.** Orbit to the lowest and highest elevation all the
  way round; zoom out against each wall and the front, zoom in against
  the cabinet's faces, its corners and its top, and orbit at each limit;
  orbit at the lowest elevation into the DataVault's arc and out again:
  the camera rises over the DataVault and comes back down without a
  jump, never shows the inside of a solid or of the cabinet, never passes
  a wall, and never clips a nearby surface with its near plane.
- **Performance.** At the start view with the glow on, in a window
  filling the built-in display and in one filling a 4K or larger
  external display (where the budget caps the drawing buffer), the
  browser's frame timing tools (Safari's Timelines, Chrome's Performance
  panel, Firefox's Profiler) show 60 frames per second while the lights
  change. Chrome's Task Manager gives the GPU process's memory with the
  page open and with a blank tab. The numbers go into
  host-measurements.md (section 12.4).
- **No WebGL 2.** With WebGL turned off in the browser's settings, the
  page names the missing capability and still shows the machine and
  the run.

**An optional screenshot loop** helps the tuning and is not part of
`make check`: headless Chrome with SwiftShader renders the start view to
a PNG, slowly but without a GPU:

```text
"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" \
  --headless=new --user-data-dir=SCRATCH --no-first-run \
  --disable-background-networking --use-angle=swiftshader \
  --enable-unsafe-swiftshader --window-size=1400,900 --timeout=15000 \
  --screenshot=OUT.png URL
```

with URL the viewer's, fed by `panel-feed`. The screenshots are compared
by eye with the reader's own copies of the photographs; neither the
screenshots nor anything taken from the photographs is committed.

## 12. Performance

### 12.1 Cost model

| Work | Where | Cost per event | Events |
|---|---|---|---|
| a strobe | emulation thread or shards, inside the step, which is the one-pass step when the chips take the rest of the bundle alone (`design-array.md` §6.12) | the light inputs of the strobing ranges, one lit word per block, one pass over the section's lights | the guest's strobe rate |
| a frame | emulation thread, after a reply is sent | a drain (bundles that would execute anyway), one pass over the lights, one `send()` | at most 60 per host second |
| a statistics sample and its glimpses | emulation thread, after a frame due | about 100 reads, the activity histograms' sums, per sequencer a description and up to nine name lookups, `send()`s of up to 1,584 and 3,496 bytes (`design-panel-page.md` §12) | at most 4 per host second |
| a pacing check | emulation thread, before a reply is sent | one clock read; a sleep only when ahead | one per delivery point |
| the viewer | its own process | one validation and one base64 encoding per frame; one write per event stream | at most 60 per second |
| the picture step, on a machine with a framebuffer | emulation thread, after a frame is due | a generation read; at a check that finds it changed, a render of up to 1,280 × 1,024 pixels through the handle and a comparison of two pictures; one copy and one `send()` per tile | a check every eighth frame, at most 7.5 a second; at most 640 tiles a frame |
| the viewer's tiles | its own process | one validation and one base64 encoding per tile; one write per event stream | at most 38,400 tiles a second, in a burst |
| the page's tiles | the browser's main thread | one check, a conversion to RGBA and one `putImageData()` per tile | as the tiles arrive |
| the page's frame update | the browser's main thread | one radiance update of every instance, 4,096 × 3 floats, and their upload | at most once per animation frame |
| the page's drawing | the GPU | the scene into a 4-sample half-float target, the windows shaded a second time over the lights as tinted sheets, its resolve, with the glow on the glow's source pass (a depth-only draw of the solids and the lights into a 4-sample target, and its resolves), the glow's half-resolution passes, its blend back into the scene, the tone-curve pass; all proportional to the drawing buffer's pixels | once per animation frame in which something changed |
| the page's start | the browser | building about 75 meshes, 10 label textures, 4,096 light instances, 8 Status lamps and 16 lamps, compiling about a dozen shader programs, the room's reflections and the shadow map once | once |
| startup | the viewer's process, while the launcher waits, before QEMU starts | Ruby's start, binding, loading 2.2 MB and hashing it, the token, HELLO, the report | once |

The lights add nothing to a bundle in which they do not act: no light
inputs, no receive, no commit.

### 12.2 Numbers

Measured on the primary host (Apple M3 Max, macOS 27.0.1, Apple clang
21.0.0, `-O2 -std=c17`), with the scratch programs, outputs and
conditions recorded in host-measurements.md §5:

- **A strobe, scratch kernel.** The receive and commit loops of section
  6.1, with random lit words and without the light inputs or the
  per-block calls: 1.55 µs per strobe at 4,096 lights and 187 ns at 512,
  the median of five runs of 200,000 strobes. Without staging, the same
  fold took 1.50 µs with a `latched_at` per light and 0.62 µs with one
  per section, which is why the cycle is kept per block, not per light.
- **Sockets.** A nonblocking `AF_UNIX` stream socket pair whose reader
  never reads takes, from empty, one whole message of 4,144 bytes and
  4,048 bytes of the next with the default send buffer of 8,192 bytes,
  and 15 whole messages and 3,376 bytes of the 16th with a send buffer of
  64 KiB; a stream write can be partial. A datagram of 4,144 bytes fails
  with `EMSGSIZE` (`net.local.dgram.maxdgram` is 2,048), and
  `SOCK_SEQPACKET` socket pairs fail with `EPROTONOSUPPORT`.
- **`model.json`, format 4.** `JSON.generate` of `model_document()`,
  with a HELLO of a CM-2 and a 64-digit hash, gives 52,216 bytes at
  8,192 processors and 249,520 bytes at 65,536 (Ruby 4.0.7, 2026-10-29
  UTC, host-measurements.md §19).
  Format 5 adds its four members, about 6 KB by estimate, and format 6
  its `framebuffer` member, 19 or 20 bytes (section 5.5).

Estimates, not measurements:

- **Statistics and glimpses on the channel.** At four sequencers a
  statistics sample is a STATS of 16 + 32 + 8 × 94 = 800 bytes and four
  MICROCODE of 3,496 bytes, 14,784 bytes, about 59 KB a second at four a
  second; at one sequencer a STATS of 272 bytes and one MICROCODE, about
  15 KB a second; beside the lights' FRAME of 4,144 bytes 60 times a
  second, about 250 KB a second (by count, from section 5.4's layouts).
- **The page's drawing** costs in proportion to the drawing buffer's
  pixels, which the pixel budget caps at 3,840 × 2,160 = 8.29 million:
  the scene's multisampled half-float target, its resolve, the glow's
  passes at half resolution and below, and the final pass. With the
  glow on, its source pass adds a depth-only draw of the solids, which
  shades nothing, and a draw of the lights' discs, into a 4-sample
  half-float target with depth, and two resolves of its colour, one
  after each draw, the first of them wasted. The target holds 4 samples
  of colour (8 bytes each) and of depth (4 bytes each), the resolved
  texture (8 bytes) and the single-sampled depth buffer three.js
  attaches beside it (4 bytes): about 60 bytes a pixel, about 500 MB at
  the budget and 125 MB at 1,920 × 1,080 (estimate). It has the
  drawing buffer's full size and the scene's samples so that a disc of
  3 mm, a pixel or two across at the start view and smaller farther
  off, covers in it the same share of each pixel as in the scene:
  single-sampled, such a disc would light a pixel only where it covers
  the pixel's centre, losing its halo while its core shows and making
  the halo pop as the camera moves. The bloom's first step then reads
  the resolved texture at half resolution, each of its texels the
  linear filter's average of four. Turning the glow off stops its
  passes but frees none of its targets, which stay allocated once the
  glow has drawn a frame. The
  windows shade their pixels twice, once as the interior and once as
  the sheet over the lights, and the panels' clear coat adds a second
  specular lobe to their shading: at the start view the doors cover
  about a tenth of the picture and the panels about as much again, so
  together they add of the order of a tenth of one scene pass, with no
  further target (estimate). The page's GPU memory as a whole, the
  renderer's targets, the textures and the shadow map besides the
  glow's source target, and its memory traffic are not estimated here;
  the performance check of section 11.7 reads the memory from Chrome's
  Task Manager.
- **The scene's geometry**: about 75,000 triangles, 65,536 of them the
  lights' discs and about 8,000 the cabinet's 620 copies of its 65
  parts, in about 210 draw calls: one per face group of every solid of
  several materials, the 18 cabinet boxes and the 8 room solids with 6
  groups each, and one for each other part, a repeated part being one
  instanced mesh. The glow's source pass adds about 155 draw calls, one
  per face group of each occluder, every solid but the 8 windows, and
  one of the lights' 65,536 triangles again; its bloom adds 13
  full-screen passes, all but its blend back into the scene at half
  resolution and below. About 380 draw calls in all, a light load for
  any GPU of the last decade.
- **The labels' textures**: 10 canvases, the heading's 734 by 256
  pixels, the eight letters' and the stop's marking 256 by 256, about
  0.8 million texels, so about 3 MB in RGBA8 and 4 MB with their mipmaps
  (estimate, from the canvas sizes `drawLabelText()` computes). The
  patterns' `DataTexture`s, four grids of 256 by 256 texels among them,
  take about 1.4 MB with their mipmaps, the tops' grating 0.35 MB of it.
- **The page's start**: compiling about a dozen shader programs, the
  materials' variants and the glow's, takes the browser of the order of
  100 to 300 ms; the room's reflections, six renders of a box and 16
  lamps into 256-texel faces and their filtering, and the shadow map, a
  few milliseconds each.

- **A frame.** One pass over 4,096 readings to subtract, quantize and
  encode, about 10 to 20 µs (from the strobe kernel's cost per light, with
  a division per light), plus a `send()` of 4 KiB, a few µs: at 60 frames
  per second, under 0.2% of one core. Reading the lights through 8,192
  item calls instead would cost about 100 to 200 µs per frame, at the 10
  to 20 ns per checked call that a table-driven accessor costs, hence
  `cm2_array_read_lights()`.
- **The display's strobe rate.** One strobe per plane on an idle
  machine: about every 360,000 cycles on the blinking display and 24,000
  on blink-sync (manual §11.4: 120,000 counts of three microwords and
  12,000 of two, one array cycle per microword; forced synchronizations
  and refreshes lengthen the time of a count, not its cycles).
- **The transfers' strobe rate.** The I/O and framebuffer routines hold
  386 of the 405 strobing words, one in every STORE that moves data
  [research survey §25, finding 12]; the address spans of those words
  suggest one strobe in every two to seven words of a transfer (estimate:
  strobes per span of each routine's strobing words in the census of
  section 17, which ignores the routines' loops).
- **The packed engine.** About 2 µs per bundle at 65,536 processors and
  345 ns at 8,192, on one thread (measured, host-measurements.md §21;
  `design-array.md` §12.1).
- **The picture step**, estimated in `design-framebuffer.md` §12.1 from
  the renderer's work per pixel and the frame's send: a check that finds
  the picture changed costs 4 to 6 ms, the render 3 to 5 ms of it; each
  tile's send 2 to 5 µs, so a whole picture's 1,280 sends cost 2.6 to
  6.4 ms over two frames; a check that finds no change costs a
  generation read. TMC's demos double-buffer, so while one draws the
  panel renders at every check and sends a whole picture at each swap of
  buffers: 3% to 9% of the emulation thread at 8,192 processors and 3%
  to 4.5% at 65,536, where a frame takes seconds. The sends cost per
  message more than per byte. At most one whole picture goes out per
  check, so the channel carries at most 29.7 MB/s. The viewer's drain
  rate is unmeasured (section 12.4); a viewer slower than a burst holds
  the rest in the send buffer of section 6.4.

### 12.3 Budgets

- **A strobe** costs at most 2 µs at 4,096 lights in the packed engine
  (N3), measured by `lights-strobe` as the difference from the same mix
  without LATCH-LED. It costs about 1.5 µs at 4,096 lights and 0.2 µs
  at 512 (measured, host measurements §25). The budget holds only
  because a strobing STORE that the chips take alone stays on the
  one-pass step (`design-array.md` §6.12): bus by bus, the step costs
  about 17 µs at 8,192 processors and 135 to 140 µs at 65,536, with
  the lanes' fill as without it (`design-array.md` §12.1; host
  measurements §28.1), which a strobe in a bundle that keeps that
  step for another reason pays for that reason, not for the lights.
  Against the engine's own cost of about 1.55 µs a bundle at 65,536
  processors, the measured strobe every N bundles costs 1.5 µs / (N ×
  1.55 µs), at most 2% for N ≥ 49, and at 8,192 processors 0.2 µs /
  (N × 0.32 µs), at most 2% for N ≥ 32 (host measurements §25). The
  blinking display (N ≈ 360,000) and blink-sync (N ≈ 24,000) stay
  under 0.1%. The transfers, at N between 2 and 7, would cost 14 to 48%
  as much again as their bundles at 65,536 processors, 9 to 31% at
  8,192. `design-framebuffer.md` §12 owns the
  transfers' budget, in which such a loop also runs unfused
  (section 6.1). Three mitigations apply wherever strobes come more often
  than every 50 bundles: the sharded path divides the pass among shards, a
  block whose latch word is all dark skips its additions, and one whose
  word is all lit adds `elapsed` to every total without the multiply.
  The diagnostics' strobes come at the rate of their test loops.
- **Frames** cost at most 0.5% of one core.
- **Statistics and glimpses**, and the counting behind them, are
  measured before and after with `cm2-bench`, as `design-panel-page.md`
  §12.3 says; the one budget there is the activity histogram's.
- **The framebuffer's picture** costs at most 10% of the emulation
  thread while TMC's demos draw (`design-framebuffer.md` scenarios G3
  and G4), and nothing while the picture stays the same (N3). The
  estimate of section 12.2, up to 9% at 8,192 processors, is near the
  budget's edge; the interval between checks, one constant, is the
  lever if `io-picture-step` (section 12.4) shows it is exceeded.
- **Pacing** waits at most one quantum plus one bus timeout per delivery
  point in the full-system route, about 1.2 ms, inside plan gate FR's
  100 ms (section 6.6). In replay a wait lasts as long as the recording's
  modeled time advanced, and a signal that ends `cm2-emu replay` ends the
  wait with the process.
- **Startup** takes at most the launcher's limit of 10 s for the report;
  the viewer normally reports in well under a second (estimate: Ruby's
  start and the hashing of 2.2 MB). `cm2-emu` writes HELLO before it
  builds or restores the machine, so the machine's own start adds nothing
  to the viewer's (section 6.9).
- **The viewer** uses at most 5% of one core and 100 MB of memory with
  one browser connected (estimate: Ruby relaying 60 small events a
  second, and up to 20 statistics and glimpse events).
- **The page** draws 60 frames per second at the pixel budget, with the
  glow, on the primary host in each of the three browsers, and has the
  scene ready within 1 s of `model.json` (N8). The pixel budget is the
  lever if a browser misses the frame rate: halving it halves the
  drawing's work and memory. A second lever is the copy pass of section
  15.13, which lets the glow blend into a single-sampled target instead
  of the multisampled one; the design leaves it out unless the
  benchmark of section 12.4, or the bloom pass's behaviour, calls for
  it.

### 12.4 Benchmarks

- `cm2-bench lights-strobe`: the packed engine at 8,192 and 65,536
  processors, on a bundle mix with a STORE and LATCH-LED every N bundles
  (N = 2, 10, 100, 1,000, 24,000), against the same mix without LATCH-LED,
  the baseline; reported as nanoseconds per bundle, both engines, all
  fast paths on and the array's fast paths off in turn, with host, OS,
  compiler and version, flags, workload, fast-path set and shard count,
  the median of five runs, as `design-array.md` §12.4 reports its
  workloads.
- `cm2-bench panel-frame`: the cost of `cm2_inspect_lights()` and
  `take_frame()` at 512 and 4,096 lights on a quiescent array.
- `cm2-bench io-picture-step`: the picture step on a whole changed
  picture, with 8-bit and 24-bit pixels, into a socket pair whose other
  end a reader drains: the render, the comparison and the sends per
  check, against the budget of section 12.3; `design-framebuffer.md`
  §12.3 places it beside the renderer's own workload, `io-render`.
- **The viewer's drain rate**: the tiles a second the viewer validates,
  encodes and writes to one event stream, fed by `panel-feed` at 640
  tiles a frame, measured on the primary host and recorded in
  host-measurements.md beside the send buffer's record (§26). It decides
  whether the cap of 640 tiles a frame stays.
- `cm2-bench fe-idle-blink`: after cold boot, a recorded stream in which
  the guest idles for 10 s of modeled time; host time to replay it with
  the panel and without, and with idle skipping on and off. It measures
  the panel's cost and what the display's wait costs idle skipping
  (section 6.7).
- **The page**, by hand, as section 11.7's performance check: the start
  view with a 64K machine on the blinking display, the glow on and off,
  in a window filling the built-in display and one filling a 4K external
  display, in each of Safari, Chrome and Firefox; reported as frames per
  second and the 95th-percentile frame time from the browser's own
  tools, and the GPU process's memory in Chrome's Task Manager above a
  blank tab, with
  the browser's version, the display, the window's CSS size, the pixel
  ratio the page chose and the drawing buffer's size. The baseline is
  the same page with the glow off. No `make check` step runs it, because
  it needs a browser and a display.

## 13. Portability

| Concern | macOS | Linux |
|---|---|---|
| `cm2-emu`: the channel's check | `fstat`, `getsockopt(SO_TYPE)` (POSIX) | the same |
| `cm2-emu`: the channel nonblocking and shut down for reading | `fcntl`, `shutdown(SHUT_RD)` | the same |
| `cm2-emu`: no SIGPIPE on a closed peer | `SO_NOSIGPIPE` on its end | `MSG_NOSIGNAL` on each `send()` |
| `cm2-emu`: the send buffer | `SO_SNDBUF` 64 KiB, or 4 MiB on a machine with a framebuffer, granted up to `kern.ipc.maxsockbuf` (section 6.4) | the same, capped at `net.core.wmem_max` |
| `cm2-emu`: the final flush | `poll` for `POLLOUT` | the same |
| `cm2-emu`: the monotonic clock, sleeping | `clock_gettime(CLOCK_MONOTONIC_RAW)`, because macOS's `CLOCK_MONOTONIC` resolves only microseconds and follows time adjustments (`clock_gettime(3)`); `nanosleep` | `clock_gettime(CLOCK_MONOTONIC)`, `nanosleep` |
| the launcher: the channel, the report pipe, the spawn | `UNIXSocket.pair`, `IO.pipe`, `Process.spawn` (Ruby) | the same |
| the viewer: listening, the token | `TCPServer`, `SecureRandom` (Ruby) | the same |
| Ruby | Homebrew Ruby 3.2 or later; `--disable-gems` with only `socket`, `json`, `digest/sha2`, `securerandom` and `fcntl` | the distribution's Ruby 3.2 or later |
| the browser | Safari, Chrome, Firefox with import maps, WebGL 2 and `EXT_color_buffer_float` or `EXT_color_buffer_half_float` | Chrome, Firefox with the same |

The C side sits behind `src/platform/`, which `design-frontend.md` §13
gives nonblocking socket pairs and `SIGPIPE` suppression for the felink
session; the panel adds `cm2_host_sleep_ns()`. What differs between hosts
in starting and watching the viewer, in listening and in drawing the
token is Ruby's, whose standard library covers both hosts. On the page,
what differs between browsers and GPUs is behind WebGL 2 and three.js;
the page's one probe of the platform is the context and extension check
at the start of `scene.js` (section 6.11), and every browser that passes
it draws the same pipeline. That the three browsers on the primary host
expose `EXT_color_buffer_float` on WebGL 2, and accept an inline import
map that the policy allows by its hash, is expected and not checked
here; the first manual checks of section 11.7 confirm both.

## 14. Dependencies

One library, vendored, and one run-time need of `-P`; no gem:

| Dependency | Purpose | License | How it is used |
|---|---|---|---|
| three.js r186 | WebGL rendering of the scene in the page, and the bloom pass of its examples for the glow | MIT | vendored unmodified under `third_party/threejs/`: `three.module.js` and `three.core.js` from the release's `build/`, its `LICENSE`, and four modules of its `examples/jsm/` at their release paths (below); served by the viewer from memory after a SHA-256 check; never fetched at run time |
| Ruby 3.2 or later | the viewer, at run time with `-P` | Ruby License or BSD-2-Clause | the interpreter design §2.2 already lists, the same that runs the launcher; standard library only |

| File in `third_party/threejs/` | Release path | SHA-256 |
|---|---|---|
| `three.module.js` | `build/three.module.js` | `9052042d676cb0fdc1ddfefe193053f34b7ac0513a616fdac4535d49987812ea` |
| `three.core.js` | `build/three.core.js` | `9edde002b066a9a05676a6127f67735b62baf399bdea529f2f7e31657da769e6` |
| `LICENSE` | `LICENSE` | `8b378ebe60e2fe500158cb0ac71cb5e8b7d92953c2abcc63a0eb90499653b5bc` |
| `examples/jsm/postprocessing/UnrealBloomPass.js` | the same | `ba8f2fcadfa6588384c9473498f974d81d120f02f0e63a0e59c265202a006b5a` |
| `examples/jsm/postprocessing/Pass.js` | the same | `444b409c235ead986893c472e720da1b779a56985c7d10b279c7944b52bd61c5` |
| `examples/jsm/shaders/CopyShader.js` | the same | `a33057d5ac91c43304c186ac0e8816e62bb2ed471d3a00ff3018dfd5c0389718` |
| `examples/jsm/shaders/LuminosityHighPassShader.js` | the same | `5044f780b6e6cf863947f64c36fe1587132f7fbe395ada863cd1e5f0388dcf1e` |

Every file comes from the release tag r186 of 2026-09-24, fetched from
`https://raw.githubusercontent.com/mrdoob/three.js/r186/` followed by its
release path, and is stored byte for byte as released: the hashes above
are the release's. `SHA256SUMS`, cm2's own file in `sha256sum` format
with each file's name in the tree, lists all seven. The four are ASCII,
21,635 bytes. They
import three.js by the bare name `three`, which the page's import map
resolves (section 6.10); keeping their release paths keeps their own
relative imports, such as `./Pass.js` and `../shaders/CopyShader.js`,
resolving.

**Why these four.** The bloom pass needs `Pass.js` (its base class and
full-screen quad), `CopyShader.js` and `LuminosityHighPassShader.js`,
and nothing else. three.js r186's renderer runs passes itself when its
output buffer is half-float (`setEffects()`), with the scene's
multisampling and the tone curve built in, so the example's
`EffectComposer.js`, `RenderPass.js`, `OutputPass.js`, `ShaderPass.js`,
`MaskPass.js` and `OutputShader.js` are not needed; r186 warns when an
`OutputPass` is given to `setEffects()`, since the renderer does that
work (`three.module.js:16784-16810`). The four files are the bloom
addons the project owner asked to vendor; the composer's route, which
section 15.13 weighs, is the fallback if the pass misbehaves under
`setEffects()` and the copy pass described there does not cure it.

three.js pays for itself: a scene graph, a WebGL renderer with instancing,
color management, tone curves, shadows and prefiltered environments, in
two files that need no build step, from a project maintained since 2010;
the bloom pass is 15 KB of the same project's code, where a glow of
cm2's own would be a multi-level blur in shaders of its own. The
alternatives were raw WebGL, some thousands of lines of matrix, shader
and buffer code of cm2's own for the scene the page draws, and a 2D
canvas, which cannot show the cabinet in three dimensions. The release's
build has no minified files in r186, so the unminified files are
vendored, 2.1 MB together, which loads at once from the local host. Its
`OrbitControls` is not vendored: the page's camera must keep clear of
the room's solids, which `OrbitControls` does not do, and its own
control is a few dozen lines (section 6.11). The project owner agreed to
three.js with Ruby and JavaScript for the view, and asked for the bloom
pass from the same release.

The viewer uses only Ruby's `socket`, `json`, `digest/sha2`,
`securerandom` and `fcntl`, all in the standard library and all loadable
with `--disable-gems` (host-measurements.md §§5.1, 12); base64 comes from
`Array#pack("m0")` in Ruby's core, because `base64` does not load with
`--disable-gems` (host-measurements.md §5.1). The launcher's part adds
`rbconfig`, for the interpreter's path, to the launcher's libraries.
No development tool is added; the browser for manual checks is the
user's.

## 15. Alternatives considered

### 15.1 The transport between `cm2-emu` and the viewer

The project owner chose option A for the lights and for the
framebuffer's picture (section 6.13; `design-framebuffer.md` decision
Q1). Both options meet the requirements; they differ in mechanism and in
what they scale to.

**Option A, the socket stream (chosen).** The emulation thread takes each
frame between machine steps, through the draining accessor, so no step
runs while it copies and nothing can tear the frame; it writes the frame
with one nonblocking `send()` to its end of a socket pair, whose other
end the launcher gave the viewer, and drops it if the socket cannot take
it (section 6.4).

- *For:* no shared memory, no atomics, no thread in cm2; the viewer can
  be Ruby, because it reads a byte stream; the failure modes are a few
  error codes (`EAGAIN` or `ENOBUFS`: drop; `EPIPE`: the viewer is gone);
  the viewer has no way to write into cm2's memory; one platform
  mechanism, the socket pair, which the front end already uses.
- *Against:* one copy and one system call per frame, about 4 KiB and a
  few microseconds, 60 times a second; it does not scale to whole frames
  of megabytes, so the framebuffer's picture travels on it as the tiles
  that changed (section 6.13).

**Option B, shared memory with two or three buffers.** The emulation
thread writes each frame into one of several buffers in a segment the
viewer maps, and the viewer reads the latest without any system call on
either side. What it takes, checked:

- *The segment must be passed by descriptor.* An anonymous shared mapping
  (`MAP_ANONYMOUS | MAP_SHARED`) does not survive `execve`, which replaces
  the address space, so the viewer, a fresh program image, cannot
  inherit one. The segment is a descriptor, `shm_open` then `shm_unlink`
  on macOS and `memfd_create` on Linux, behind the platform layer, which
  `cm2-emu` would pass to the viewer over the channel in an `SCM_RIGHTS`
  message, since the launcher, not `cm2-emu`, starts the viewer. On the
  primary host `shm_open` sets close-on-exec, `ftruncate` sizes the
  object once and refuses a second size with `EINVAL`, and a child that
  inherits the descriptor can map it read-only and read-write (measured,
  host-measurements.md §5), so `cm2-emu` must never read the segment
  back, or must pass the viewer a descriptor reopened read-only before
  the unlink.
- *The reader needs acquire loads.* On ARM64's memory model a load can
  pass an earlier load, so a lock-free reader must order its reads with
  load-acquire or a barrier [Arm ARM, B2.3]. Ruby's core `IO::Buffer.map`
  can map the segment, but `IO::Buffer` has no method for atomic or
  ordered access (host-measurements.md §5.1). The reader is therefore
  C: a Ruby C extension, which puts compiled code into the server's
  process, or a helper process, which then hands frames to Ruby over a
  pipe, the socket stream again.
- *Two or three buffers alone do not prevent tearing.* The writer cannot
  know which buffer the reader is copying. With buffers written in turn, a
  reader slower than two frames is overwritten mid-copy. Two schemes are
  correct. A sequence count per buffer (a seqlock): the writer makes the
  count odd, writes, and makes it even with a release store; the reader
  loads the count with acquire, copies, fences, loads it again, and
  retries if it changed or was odd [Boehm 2012]. Or the classic triple
  buffer with an atomic exchange: one shared word holds the index of the
  middle buffer and a fresh bit; the writer, after filling its back
  buffer, exchanges it into the middle; the reader, when the bit is set,
  exchanges its front buffer for the middle. The second never retries and
  never tears, but both sides need atomic read-modify-write on the shared
  word, which only a C reader can do. In C11 the seqlock's data copy is
  formally a data race unless done with relaxed atomics, a known gap in
  the language's model that compilers do not exploit in practice [Boehm
  2012].
- *Tests.* ThreadSanitizer does not see accesses from another process, so
  a cross-process race shows up only in a stress test with a check value
  in every buffer.

For the lights, B costs a C component in the viewer, a platform
addition, a memory-ordering argument across processes with no sanitizer
to check it, and a writable mapping to keep one way, to save about 60
system calls a second on frames of at most 4,144 bytes, about 250 KB/s.
For a framebuffer, whose frames are a thousand times larger, it would
pay at 30 frames a second. cm2 draws a framebuffer frame in seconds, so
B would add a second channel, to secure and to keep in step with the
socket stream, for a rate the changed tiles meet on the stream
(`design-framebuffer.md` §§12.1, 15.7).

### 15.2 The lights exist only while a viewer is attached

The lights would be modeled in runs with a viewer and absent otherwise,
saving their cost when nobody looks. It lost because the machine would
then differ by whether it is watched: its canonical state, its snapshots
and traces, and which bundles are idle would depend on a command-line
flag, and "the machine is the same observed or not" would become a claim
to test in every mode instead of a fact of construction. The cost it
saves is under 0.1% on the display (section 12.3).

### 15.3 The integral kept outside the machine

The array would keep only the latches, the hardware's state, and offer a
sink to which each strobe reports its cycle and levels; the panel would
integrate. It needs no non-hardware state in the canonical state. It lost
because a sink called from inside a step runs on shard threads, or forces
strobing bundles onto the serial path; the integral would restart at every
snapshot restore, so readers would need a notice of restores; and tests
could not pin the integral through the item tables. The array already
keeps non-hardware canonical state where a later result depends on it
(the written bits, `design-array.md` §6.4); the integral is kept for the
same reason, a later frame depends on it.

### 15.4 The viewer connects to `cm2-emu`

`cm2-emu` would listen on a named Unix socket in a private directory,
and a viewer started by the user would connect, possibly to a run
already going. It lost because `cm2-emu` would accept connections and
need at least a hello to authenticate and version them, a parser of
input from a process that no one it knows started; the socket's path,
permissions and lifetime would be managed per run; and attaching late
would need the identity and the start of the integral to be resent. A
viewer the launcher spawns gets a descriptor that is its capability, with
nothing to parse and nothing to name, and `cm2-emu` gets the other end
the same way (section 6.9). Attaching late is a non-goal (section 2.3).

### 15.5 WebSocket instead of server-sent events

A WebSocket carries binary frames both ways and is the usual choice for
live data. It lost because it is two-way: the server would parse the
WebSocket handshake and masked client frames, a protocol whose only
purpose here would be a path from the browser that the design forbids.
Server-sent events are one-way by construction: the server reads one
request head and never reads again. The cost is base64, a third more
bytes, about 330 KB/s at 4,096 lights and 60 frames a second on the local
host. A control channel, if one is agreed, reopens this choice and
section 10.

### 15.6 An HTTP server inside `cm2-emu`

`cm2-emu` would serve the page itself, in C, with no second process. It
lost because a parser of browser input would sit in the process that
holds the machine, against design §2.4's split and decision D30, and in
C; and the emulation thread would multiplex browser connections. The
Ruby process isolates both, and Ruby's strings make the request reader
short and memory-safe. Sections 15.11 and 15.12 weigh who starts that
process and who binds its port.

### 15.7 A native window or a terminal view

A native window would need Objective-C or Swift on macOS, which the
language rules exclude, or a C binding to a GUI toolkit, a dependency with
its own port to Linux. A terminal view of characters is simple and has its
uses, but it is not the rendering asked for. The browser is on every host
and needs no dependency of cm2's beyond three.js.

### 15.8 Pacing in QEMU

QEMU can pace its own clock (`-icount align=on`, or `sleep=on`). It lost
because the clock options are part of the front end's identity (design
§1.3), so a paced run would be another configuration, and because it
covers only the full-system route, not replay. Pacing at cm2's delivery
points changes no argument, works for every route through the same hook,
and leaves QEMU's identity alone.

### 15.9 A polarity switch on the page

The page would offer the reverse polarity, lit when the chip asserts its
global term, beside the default. It lost once the sources were read
together: PARIS60 and the 1991 microcode agree that a light is lit when
every processor shows 0, and BETA's table admits a reading that agrees
(manual §11.4). A switch would only draw a machine the evidence
contradicts, and would add a mode to every check of the picture.

### 15.10 An OS sandbox for the viewer

The viewer would run inside an OS sandbox, `sandbox-exec` with a profile
on macOS and a Landlock and seccomp helper on Linux, so that a request
that compromised it would reach neither the user's files nor other
processes. It lost by the project owner's choice: the panel is a toy on
the loopback interface, and a sandbox needs a mechanism per operating
system, a way to notice when it cannot be applied, a second state to
report, and tests for each, while the token, the Host check and the
strict request reader already keep out the requests a local web server
meets (section 10). The viewer holds no machine state and has no path
into `cm2-emu`, so a sandbox would change only how the launcher spawns
the viewer.

### 15.11 `cm2-emu` spawns the viewer

`cm2-emu` would start the viewer itself, with `posix_spawn` and an exact
descriptor map; bind its port on 127.0.0.1 and pass it the listening
socket; draw the token from the host's random source and pass it in
HELLO; wait for an acknowledgement on a readiness pipe, at most 10 s,
before the machine starts; wait for the viewer's exit at the end; and
report what became of it on the control channel. The launcher would only
pass the port on. It lost because it puts process control, a port, a
token and a readiness wait in the emulator, against design D30, which
keeps `cm2-emu` to the machine and its one front-end interface: the
emulator would need a spawn helper, a loopback listener, host random
bytes, a wait for a child that does not reap it and its own escalation
from SIGTERM to SIGKILL, all in C behind the platform layer, and one more
report on the control channel. The launcher already spawns, watches and
reaps its children in one loop, with one spawn function and one rule for
signals (`design-frontend.md` §6.8), so the viewer is one more child
there, and `cm2-emu` keeps a single tie to the view: a descriptor it
writes. The project owner chose this split (`design-frontend.md`
decision M14, §17.2).

### 15.12 The launcher binds the port and passes the listening socket

The launcher would bind 127.0.0.1 at the requested port, hand the viewer
the listening socket as one more descriptor, and know the port without
being told, so the report would carry only the token, or nothing if the
launcher drew the token as well. It lost because the viewer can bind its
own socket and report the port it got in its URL: one descriptor fewer,
no check in the viewer of a socket someone else bound, and one line that
names everything the user needs. A token drawn by the launcher would
also have to reach the viewer on one more pipe, a second input for the
viewer to parse; drawn by the viewer, it crosses a process boundary only
in the report. A port in use then fails in the viewer, with its line in
`panel.log`, and the launcher reports it as any failure of the viewer's
start (section 6.9).

### 15.13 The examples' effect composer, and a copy pass before it

The page would vendor `EffectComposer.js` with `RenderPass.js` and
`OutputPass.js`, as three.js's own bloom example does: the composer owns
two half-float targets, the render pass draws the scene into one, the
bloom pass adds its glow, and the output pass applies the tone curve and
the sRGB encoding, with the renderer's output left at 8 bits. It is the
route the project owner named. It lost because r186's renderer does the
composer's work itself once its output buffer is half-float: it keeps
the multisampled scene target, the single-sampled targets for passes and
the final tone-curve pass, and runs the passes given to `setEffects()`.
The composer's route needs ten example files instead of four (the
composer, the render pass and the output pass, and what they import:
`ShaderPass.js`, `MaskPass.js` and `OutputShader.js`), and
multisampling there means the composer's second target, a clone of the
first, is multisampled too, for no gain in the picture.

Under `setEffects()` the bloom pass blends its glow back into the
target the renderer hands it as input, the multisampled scene target, a
use r186's own example does not make (section 16.1). If that
misbehaves, the cheaper cure comes before the composer: a pass of the
page's own, just before the bloom pass in the effects, that copies the
resolved scene into the single-sampled target the renderer hands it,
with `FullScreenQuad` from the vendored `Pass.js` and the vendored
`CopyShader`, and asks for a swap, so that the bloom pass reads and
blends into a single-sampled target. It is a dozen lines and no further
file; it also saves the second pass over the multisampled target, which
makes it the performance lever of section 12.3. The composer's route stays the fallback behind it.

### 15.14 Resolving three.js's bare name another way

The example modules import `'three'`, which a browser resolves only
through an import map. The design uses the page's inline map, allowed
by its hash; three other ways would do without one:

- *A patch on disk*: in each of `UnrealBloomPass.js`, `Pass.js` and
  `LuminosityHighPassShader.js`, the one line `} from 'three';` would
  become `} from '../../../three.module.js';`, which from the modules'
  place resolves to the vendored library, with a `PATCHES.txt` beside
  them and a test that reverses the change to recover the release's
  hashes. It keeps `index.html` free of inline script, but the vendored
  files would no longer be the release's bytes, and the tree would carry
  a second list of hashes and the reversal test to prove what changed.
  It is the named fallback if a browser on the primary host refuses the
  hashed map (section 11.7).
- *A rewrite at serve time*: the viewer would load the release's bytes,
  check their hash and serve them with the import line replaced. The
  tree would hold the release unchanged, but the viewer would gain code
  that edits JavaScript, and what the browser runs would match no file
  on disk.
- *Flattening the modules* into the token's root as `UnrealBloomPass.js`
  and so on, with plain names: the server's name rule would stay without
  `/`, but every relative import between the modules would need a patch
  too, and the release path of each file would become a table to keep.

The map costs one hash in the policy and one test that ties it to the
map's text (section 11.5), and leaves every vendored byte as released.
An import map in a file of its own would need no hash, but browsers do
not load one: the HTML standard fires an error at an import map with a
`src` and notes that external import maps are not supported (WHATWG
HTML, "prepare the script element").

### 15.15 A glow of the whole picture, or halo sprites

Two other ways would give the lights a glow:

- *A glow of the whole picture*: the bloom pass as released, reading the
  scene, with its threshold at −0.01, a full smoothing width below 0, so
  that its high pass keeps every pixel whole and stays linear. It needs
  no pass of the page's own and makes the lamps glow too. It lost
  because it blurs the room's light as well: at the constants of section
  6.11 it adds 3 × 0.01 × 3.0, 9%, of a blur of the bright room to every
  pixel, a veil that on the black cabinet rivalled or outweighed the
  cabinet's own light, about 0.006 to 0.015 in displayed linear light on
  its panels, windows, bands and plinth, and greyed it (estimate from
  screenshots of the start view with the glow on and off). A
  threshold would clear the room only at the price of a duty below which
  a light has no glow (reading D2).
- *Halo sprites*: a soft disc, several times the lens, drawn with each
  light, additive. It needs no post-processing and no float targets, but
  its halo would be sized in metres, growing and shrinking with the
  camera's distance as no lens's glare does.

The glow of the lights alone costs a depth pass of the solids and a draw
of the lights into one more 4-sample target, and keeps the duty's
proportion by construction, since its input is the lights' radiance.

### 15.16 The studio of the photograph

The room would be Thinking Machines' studio as THIELPH shows it: plain
stepped blue-grey walls, a matte floor shading into them, and soft light
from the left, lit by an invisible soft box. It is the one set the
picture's main photograph shows, and the fewest objects. It lost by the
project owner's choice of a machine room of the period, with THIELPH's
arrangement inside it, so that the machine stands where such machines
stood.

### 15.17 The room as constants of the page

The room, the solids, the lamps and the camera's limits would be
constants of the page's script, with `model.json` carrying only the
machine and the cabinet. It is a smaller document and one table fewer.
It lost because the camera's layout conditions would then be checkable
only in a browser; the display choices would live outside the labelled
tables, where each value carries its reading; and a correction of the
DataVault's size would change the page's code instead of a table. The
page keeps what is a camera's: exposure, tone curve and glow.

### 15.18 Lighting by analytic lights alone

The scene would be lit by a hemisphere light and the spot, or by a
rectangular area light for each lamp. Analytic point and spot lights
give a glossy panel small highlights where a ceiling of lamps puts a
row of bright rectangles in it. Rectangular area lights give those
reflections, but in r186 they need the `RectAreaLightUniformsLib`
example module and its tables, light only standard and physical
materials, cost every lit pixel a term per lamp, 16 here, and cast no
shadow, so the spot would still be needed. A prefiltered environment
from the core's `PMREMGenerator`, rendered once from the drawn lamps,
gives the reflections and the even fill with no further file.

### 15.19 Unlit lights as dark discs

Each unlit light would be a disc of a dark unlit color, which shows
where the lights are when all are off.
It lost because the photographs show no grid when the lights are off,
and on a reflective window an opaque disc reads darker than the window
around it. Additive discs make an unlit light invisible by construction,
with no unlit color to match against the window, and the section tint
still shows the machine's extent.

### 15.20 The DataVault as a collider

The camera's clamp would stop each ray where it first enters any grown
solid, the DataVault's ring included, by a slab test for boxes and a
closed form for rings, as a game's spring-arm camera does. It keeps the
camera clear of every solid as the chosen clamp does. It lost because
the camera jumps where a ray starts or stops meeting a solid: orbiting
right at θ = 10° and 5.2 m, the ray meets the DataVault's grown arc at
φ ≈ 11.8°, and the camera's distance drops from 5.2 m to 1.83 m in one
step, inside the DataVault's curve. The elevation floor passes over the
ring instead, continuously; and keeping box solids outside the bounds
removes the slab test, so the clamp is two box exits and the floor.

### 15.21 AgX or the neutral tone curve

The page would use one of three.js's curves, AgX or the Khronos neutral
curve, which keep strong colours from clipping to a flat hue by fading
them toward white. It lost because the lit cores are the brightest thing
in the picture by far, and both curves draw them nearly white (section
6.11), where the colour photographs show them red. The page's curve is
two lines of shader code in three.js's own hook for a custom curve.

### 15.22 The windows by three.js's physical transmission

The windows would be `MeshPhysicalMaterial`s with `transmission` and a
dark `attenuationColor`, which models a tinted slab by its thickness
and refracts what lies behind it. It lost on cost and gained nothing the
picture shows. In r186 any transmissive material makes the renderer draw
the opaque scene a second time each frame, into a four-sample
half-float target of the drawing buffer's size
(`transmissionResolutionScale` 1), and then resolve that target and
generate its mipmaps (`three.module.js:18050-18120`). At the pixel
budget that is a second scene pass and another target of 8.29 million
pixels, about doubling the drawing's work and memory. Transparent
objects, the lights among them, are not in that pass, so the lights
would not show through the window without more machinery. A 4 mm sheet
refracts by well under a pixel at any distance the camera allows. The
tinted sheet's blend gives the same two terms, the reflection and the
attenuated light behind, for one shading of the window's pixels.

### 15.23 Strobes kept off the one-pass step

A strobing bundle would take the packed engine's step bus by bus
whatever else it held, as the owner test of fusion decides, so that the
lights' receive ran only where every bus is resolved. It lost on cost
and gained no certainty. A strobe costs about 17 µs at 8,192
processors and 140 µs at 65,536 on the step bus by bus, against N3's
2 µs, and 0.2 and 1.5 µs on the one pass (`design-array.md` §12.1;
host measurements §25), and the lights need nothing it resolves: their receive reads
only the light inputs, which the one pass fills from the same words,
and raises nothing (P1). The one pass therefore runs it after the
chips' pass, under the rule that admits any bundle in which the step
bus by bus would call no rows, drive or resolve hook
(`design-array.md` §6.12, invariant I20), and the engine pairs compare
the two steps' lights at every strobe (section 11.4).

## 16. Risks and open questions

### 16.1 Risks

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| Reading L1 is wrong (the strobe captures the Global-latch from before its STORE), so the chip-number planes show their complements | medium | low: the picture only | one line of `lights_lit_word()`; the pinned display test (section 11.3) shows it at once |
| A board drawing or a closer look gives the strip another geometry (another housing count, or the chip light in the upper place) | low | low: the picture only | the strip's chip-light offsets and its other LEDs are table parameters (section 5.6) |
| The knobs' defaults put chips in the wrong places | high | low: the picture only | section 5.2 labels the knobs as unknown; a photograph of the display after cold boot settles them (section 1.6) |
| The display's counted wait keeps the machine busy while it waits, whether or not anything watches | low: `design-sequencer.md` §6.9 skips it | medium: batch runs pay for idle modeled time | the skip's eligibility belongs to `design-sequencer.md`; `fe-idle-blink` measures it (section 6.7) |
| Pacing's sleeps lengthen QEMU's wait per frame | low | low: a wait lasts at most one quantum plus one bus timeout, about 1.2 ms | the bound of section 6.6, which a pacing unit test checks; gate FR is measured with and without `-R` |
| A request-reader bug in the viewer that lets a request run code | low | high: the user's rights, as with any local tool (section 10.3) | property tests; the token and the Host check keep most requests out; Ruby is memory-safe |
| A compromised three.js release | low | medium: code in the page | pinned hash, checked at start and by `make check`; the policy confines the page to its own origin |
| Browsers differ in WebGL or in the policy's handling | low | low | manual checks in three browsers (section 11.7) |
| A browser on the primary host refuses the hashed inline import map, or resolves it against another base | low | high for that browser: no module runs | the first manual check (section 11.7); the on-disk import patch of section 15.14 as the fallback |
| The bloom pass misbehaves under the renderer's `setEffects()`, for which r186's own example does not use it: it writes back into the multisampled scene target, read here from the r186 source and not run | low | medium: no glow, or a wrong one | the glow switch; the first manual check; the copy pass of section 15.13 first, then the effect composer, at the cost of six more files |
| A browser on the primary host lacks a colour-renderable float format on WebGL 2 | low | high for that browser: no scene | the message of section 6.10; the manual checks; a reduced path would be a design change, not a switch |
| The page misses 60 frames per second at the budget in one browser | medium | low: a slower picture | the pixel budget, a constant; the copy pass of section 15.13; the glow switch |
| The look disappoints: the halos too weak against the lit room, or cores of one flat red that hide the duty | medium | low: the picture only | the camera's response constants and their tuning order (sections 6.11, 11.7); the halos carry the duty above the curve's knee by design |
| A lit core smaller than a pixel aliases: the samples are averaged before the tone curve, so a quarter-covered pixel of radiance 200 still saturates, and a moving camera makes the cores flicker | medium | low: the picture only | the glow spreads each core over several pixels; if the flicker shows, `LED_RADIANCE` goes down, or the disc grows to the lens's glow on the window, a display choice of reading D7 |
| New evidence changes the exterior's estimates, the DataVault's dimensions or the room's look, such as a photograph of a CM-2 in its machine room of the period | medium | low: the picture only | one table each, checked by the layout tests (sections 5.6, 5.7) |
| An implementer derives a texture or a shape by tracing a photograph | low | high: third-party material in the tree | every pattern is computed from the tables' numbers; the reviews check that no image or traced data enters the tree (CLAUDE.md, "Historical material and evidence") |

### 16.2 Open questions

Whether idle skipping covers the display's counted wait is answered by
`design-sequencer.md` §6.9: it does, by a horizon in closed form that the
idle-skipping pair proves equal to stepping (section 6.7).

The project owner has settled the transport of a framebuffer view: the
socket stream carries the picture as the tiles that changed (sections
5.4, 6.3), rather than option B of section 15.1 (section 6.13;
`design-framebuffer.md` decision Q1).

The project owner has settled the room's questions: the colour display
is off, a dark glassy screen; the Sun front end stays, by the left wall
outside the start view; the start view is THIELPH's three-quarter view;
the DataVault's tiles are light grey, as in THIELPH; the room is a
machine room of the period holding THIELPH's arrangement; and the bloom
addons are vendored, as the four files of section 14, with the composer
as the fallback. What remains open is evidence, not choice:

1. **The machine room's look.** No photograph of a CM-2 in a machine
   room of its time is in `historical/`. A brochure, a site-planning
   guide or a user's photograph of an installation would replace the
   general-knowledge sizes and colours of `ROOM`; until then they stay
   display choices.
2. **The look's constants.** The start values of section 6.11 are
   tuned by eye against the photographs (section 11.7); the tuned
   values replace them in `scene.js`.

## 17. References

- **Manual and companion.** [cm2-manual.md](cm2-manual.md) §5.8 (chip
  select and the processor boards), §7.1 and §16.4 (self-addresses and
  cold boot), §7.6 (the Global-latch and its term), §9.1 (ticks and the
  cycle's length), §11.3 (the framebuffer), §11.4 (front-panel lights:
  the drive, the value that lights a light, the routines that strobe,
  the modes, the display and its speed, the defaults, the cabinet, the
  strips and the mapping), §22 question 27 (what remains open), Appendix
  A (the lights' key numbers); and
  [cm2-manual-microcode.md](cm2-manual-microcode.md) §3.9 (ENC-FLD-A),
  §4.4 (the dispatch cycles).
  The manual's sources, as it cites them: BETA, the Beta chip
  specification, pp. 8-9, 16, 28-29; DEF5 pp. 8, 12; SEQSCH sheets 36,
  41; TS87 pp. 17, 23 and TS90 p. 85, the Connection Machine Technical
  Summaries of 1987 and 1990; TR88 p. 7, Tucker and Robertson,
  "Architecture and Applications of the Connection Machine", IEEE
  Computer, August 1988; CMSPEC91 pp. 1-2, TMC's product specifications
  of 1991; THIEL94 p. 15, Thiel, "The Design of the Connection Machine",
  Design Issues 10(1), 1994; HUDSON and HUDSONPH, Trammell Hudson's notes
  and photographs, of which HUDSONPH 32907926133, 32878843504 and
  33337079670 give the slots, the housings and the pitches; PARIS60
  pp. 68, 307, 591, the Paris reference manual; ARC61 tape 2,
  cm-optional, `paris/hardware/random/f6102/hodgepodge-uc.lisp`,
  `paris/hardware/random/f6102/hodgepodge.lisp`,
  `paris/hardware/common/f6101/blinking.lisp`,
  `boot/beta/f6101/setup-self.lisp`; ARC611 `etc.sun4/coldboot-paris`,
  `microcode-cm2/paris-ucode.cs`, `microcode-cm200/paris-ucode.cs`.
- **The strobe census.** Research survey §25, finding 12, and manual
  §11.4 give the 405 LATCH-LED words of each 6.1.04 image by routine,
  all in STOREs, with their cycle lengths; the word list is
  `historical/notes/front-panel-lights-2026-10-22/latch-led-words-6104.txt`.
  The transfer routines' strobe density of section 12.2 is computed from
  that list's word ranges.
- **Research records.** [research-survey.md](research-survey.md) §25
  (the front-panel lights, findings 1-18);
  [host-measurements.md](host-measurements.md) §1 (the packed engine's
  kernels), §5 (the measurements of this design), §5.1 (Ruby's
  standard library), §10 (Ruby's process control for the launcher), §12
  (Ruby facts for the viewer's start) and §15 (the model description's
  size); the research records
  `historical/notes/front-panel-lights-2026-10-22.md` §§5.2, 6, 7 (the
  cabinet's appearance, the window, the photographs) and
  `historical/notes/front-panel-appearance-2026-10-28.md` (the
  measurements made on the photographs, the LEDs' colour in them, the
  room in SGIPH a2yFC0S, and the search for a machine room of the
  period).
- **cm2 design documents.** [design.md](design.md) §1.2-§1.4, §2.1,
  §2.2, §2.4, §3, §4.2, §8.3, §10.2, §10.3, §11, §12.1, decisions D3,
  D7, D8, D13, D19, D21, D24, D30, D33, D37;
  [design-panel-page.md](design-panel-page.md), the page's layout and
  the statistics' meaning; [design-array.md](design-array.md)
  §1.3, §5.1, §5.2, §5.8, §5.9, §6.1, §6.4, §6.10, §6.13, §6.14, §6.15,
  §7.1, §7.2, §7.8, §11.4, §12, §16.2;
  [design-frontend.md](design-frontend.md) §3.5, §5.5, §5.9,
  §6.4-§6.8, §7.1-§7.3, §9.1, §10.5, §11.2, §12.3, §13, §17.2 (decision
  M14), invariant I12; [design-framebuffer.md](design-framebuffer.md)
  §§5.1, 6.12, 7.4, 7.5, 7.6, 12.1, 15.7, 15.14, 16.2 (decision Q1),
  R7 and scenarios G3 and G4;
  [style.md](style.md).
- **Code.** `src/array/array_tables.h` lines 51-57 (the owner kinds);
  `src/array/bundle_fields.c` lines 27-35; `src/platform/platform.h`
  lines 109-110; `src/core/config.c` lines 202-209 (the machines it
  accepts); `tests/check-ascii.sh`.
- **three.js.** mrdoob/three.js, release r186, tag of 2026-09-24,
  `https://github.com/mrdoob/three.js/tree/r186`, files
  `build/three.module.js`, `build/three.core.js`, `LICENSE` (MIT), and
  `examples/jsm/postprocessing/UnrealBloomPass.js`,
  `examples/jsm/postprocessing/Pass.js`,
  `examples/jsm/shaders/CopyShader.js`,
  `examples/jsm/shaders/LuminosityHighPassShader.js`; hashes in section
  14. Read in the vendored `three.module.js`: the extensions it enables
  at its start (lines 4102-4105) and takes as half-float support
  (18051), the shader chunk `tonemapping_pars_fragment` with AgX, the
  neutral curve and the empty `CustomToneMapping()` (499), `WebGLOutput`
  (4710-4960) and its tone-curve selection (4766-4780),
  `PMREMGenerator.fromScene()` (2722), the renderer's
  constructor options and context creation (16100-16160, 16415-16470,
  16595-16610), `setSize()` (16722-16738) and `setEffects()`
  (16784-16810), and the shadow map's PCF shader (the
  `shadowmap_pars_fragment` chunk, line 477); in the release's
  `UnrealBloomPass.js`, its constructor, `render()`, `setSize()` and
  composite shader, whose bloom is 3 × strength times the weighted sum
  of its five levels; in `LuminosityHighPassShader.js`, its smoothstep
  high pass; and the release's example
  `examples/webgl_postprocessing_unreal_bloom.html`, which uses the
  effect composer. The extensions `EXT_color_buffer_float` and
  `EXT_color_buffer_half_float` are the Khronos WebGL extension
  registry's (`https://registry.khronos.org/webgl/extensions/`), cited
  from memory.
- **The picture's sources.** Visual evidence for shapes, proportions,
  colours and the lights' look; none gives a dimension unless the text
  says how it was derived, and nothing taken from them enters cm2's tree.
  Each lies in the private `historical/` repository under `sources/`, with
  a `NOTE.md` that gives its URL, its download date and its SHA-256:
  - THIELPH: Thinking Machines' studio photograph of the CM-2 with a
    DataVault and a colour display, `tamikothiel-cm/img/CM2_HD_1024w.gif`
    (SHA-256 `f53016ed...`), and the sharper copy
    `forum-sgi-sh-cm2-maya/images/lCraIRs.jpg` (`3d002655...`); a small
    copy is `photo-gstatic-cm2-datavault-brochure/thumb.jpg`. Tamiko
    Thiel's pages and article are beside the first
    (`tamikothiel-cm/`, its `NOTE.md`).
  - THIELBW: a black-and-white photograph of a lit CM-2 and its Status
    panel, `tamikothiel-cm/img/CM2-BW_700w.jpg` (`bf2f6331...`).
  - SGIPH: photographs saved from the forums.sgi.sh thread on modelling
    the CM-2, `forum-sgi-sh-cm2-maya/images/`: `VAHWDvV.jpg` (an unlit
    machine at three-quarter view), `iAWfH9G.jpg` (the Computer History
    Museum's catalog photograph of X1124.93, one door open),
    `WTWcUer.jpg` (the lit front and the Status panel, the same picture
    as THIELBW), `IHBKZJy.jpg`
    (a door slid aside, the board cage, the channels and the band),
    `a2yFC0S.jpg`
    (the chassis from the rear, open, with its red inner panels); hashes
    in that directory's `NOTE.md`.
  - CHMPH: the Computer History Museum's close-ups of X1124.93, a
    Connection Machine whose model, CM-1 or CM-2, no source examined
    names (research survey §60),
    `photo-chm-x1124.93p-03/x1124.93p-03-02-w600.jpg` (the band and the
    channels, `716ef965...`) and `-03-03-w600.jpg` (the LEDs,
    `d2ff59bd...`), and its catalog record 102630798, "the five-foot
    cube", `chm-cm2-pages/catalog-102630798.html`.
  - MIMMSPH: a photograph of a lit CM-2 and a DataVault before a grey
    backdrop, `photo-wikimedia-cm2-datavault-mimms/cm2-datavault-mimms.webp`
    (`741f22ec...`), on which the research record
    `notes/front-panel-appearance-2026-10-28.md` measured the plinth,
    the bands and the DataVault's height.
  - ICMPH: a museum's lit CM-2 with its Status panel and a period front
    end, `photo-icm-museum-cm2/IMG_1139-Large.jpeg` (`90411f93...`).
  - CM1PH: the project owner's sixteen photographs of the Connection
    Machine CM-1 on exhibit at the Computer History Museum, cited by
    image number, whose location and hashes research survey §60 gives,
    on which that section measured the Status panel, the emergency
    stop, the channels, the band and the doors.
  - CM1OBS: the project owner's observation of that machine at the
    museum, that its doors look "almost like frosted glass" (research
    survey §60).
  - CM1ACC: the project owner's account of that machine's Status panel,
    given in words on 2026-10-29 from their visit and their close-up
    photograph of a switch: the lamp above each knob shows that the
    knob has turned its quarter of the machine on; and their
    suggestion, not an observation, that a lamp behind each tile shows
    whether its sequencer is active (research survey §60, finding 15).
  - CM2ACC: the project owner's statements of 2026-10-29 about the
    CM-2's and the CM-1's doors, with their reading of their own CM-1
    close-ups (CM1PH); what else they rest on is not recorded. The
    glass runs edge to edge in a bezel of about 1/32 to 1/16 inch, the
    locks sit on the door's side face toward the channel, and the
    channel's grilles lie about an inch behind the glass (research
    survey §60, finding 16).
  - MOMA: the Museum of Modern Art's record of its CM-2, work 200389,
    "Steel, plexiglass, and electronics. 62 x 58 x 57 in", as a search
    engine quoted it on 2026-10-27, the page itself refusing the
    download; `moma-cm2-200389/NOTE.md`. Second-hand.
  - ZKM: ZKM Karlsruhe's description of its CM-2, "4,096 red status LEDs
    ... shine through the matte-black, monolithic case",
    `web-cm2-cabinet-2026-10-22/zkm-cm2.html` (`3b497f72...`), quoted in
    the research record `notes/front-panel-lights-2026-10-22.md` §5.2.
    A description, not a witness.
  - Also cited for the DataVault and the system: TS90 p. vii
    (photograph), Fig. 1 p. 6, Fig. 11 p. 98, p. 97; TR88 Fig. 4 and
    p. 7.
- **HTTP and the web platform.** RFC 9110, *HTTP Semantics* (2022), §5.6.2
  (tokens), §7.2 (Host), §9.3.1 (GET); RFC 9112, *HTTP/1.1* (2022), §2.2
  (message parsing, bare CR and LF), §5.2 (obsolete line folding), §6.3
  (message body length); WHATWG *HTML Living Standard*, §9.2
  "Server-sent events", and the algorithm "prepare the script element",
  whose steps set an `importmap` type, check an inline element against
  the content security policy with the type `script`, and fire an error
  at an import map with a `src`, external import maps being unsupported,
  read at html.spec.whatwg.org/multipage/scripting.html on 2026-10-28; W3C *Content Security Policy Level 3* (Working
  Draft), directives `default-src`, `script-src`, `connect-src`,
  `frame-ancestors`; WHATWG *Fetch Standard*, CORS protocol. The section
  numbers of RFC 9110, RFC 9112 and the HTML Standard were checked
  against their published texts (rfc-editor.org; html.spec.whatwg.org).
- **POSIX and the hosts.** IEEE Std 1003.1-2024: `fstat`, `getsockopt`,
  `shutdown`, `send`, `sendmsg` (`SCM_RIGHTS`), `poll`, `socketpair`,
  `shm_open`, `clock_gettime`, `nanosleep`.
- **Memory ordering.** Arm Limited, *Arm Architecture Reference Manual for
  A-profile architecture*, section B2.3, "Definition of the Arm memory
  model"; Hans-J. Boehm, "Can Seqlocks Get Along With Programming Language
  Memory Models?", MSPC 2012. Both cited from memory.
- **Ruby.** Ruby 4.0.7's `BasicSocket.for_fd`, `Array#pack("m0")`,
  `Digest::SHA256`, `IO::Buffer.map` and `--disable-gems`, as
  host-measurements.md §5.1 records them; `Process.spawn` with an exact
  descriptor map, `close_others`, `pgroup` and `unsetenv_others`, and
  `UNIXSocket.pair`, as host-measurements.md §10 records them;
  `SecureRandom` (`lib/ruby/4.0.0/securerandom.rb`, lines 70-84, where
  it takes its bytes from `Random.urandom`), `TCPServer.new`,
  `TCPServer#addr`, `IO.pipe`, `File::Stat#pipe?`, `IO#fcntl` with the
  standard library's `fcntl`, and `RbConfig.ruby`, as
  host-measurements.md §12 records them.

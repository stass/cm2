# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The cabinet's geometry, the place of each light in it, the cabinet's
# drawn parts, and the model description the page draws from.
#
# Everything the picture of the cabinet rests on is here, in one table per
# model and a few functions. Each value carries its source and its label:
# established, inference, unknown, conflicting, an estimate measured on
# photographs, or a display choice. What the sources leave unknown is a
# knob, a parameter of the layout, so new evidence changes a value here
# and the layout test, nothing else. The page knows nothing of the CM-2
# beyond the document model_document() builds, which lists every reading
# that is not wholly established, from READINGS, and the knobs' settings,
# from the table, so its legend cannot drift from this file. The room
# around the cabinet is scene.rb's.
#
# Coordinates are metres, x to the right seen from the front, y up and z
# toward the front, with the raised floor's top at y = 0 and the
# cabinet's vertical axis at x = z = 0.

require_relative "failure"
require_relative "scene"

module Cm2panel
  module Layout
    FORMAT = "cm2-panel-model 5"

    # A model the geometry table has no row for.
    class UnknownModel < Failure
    end

    # Every reading the picture rests on that is not wholly established,
    # by its name, with its label and one sentence. The machine readings
    # (light-*) decide the lights' state in cm2-emu; the display readings
    # decide only the picture. Sources: manual 11.4 and Appendix A.
    READINGS = [
      { name: "light-capture", label: "inference",
        statement: "A strobe latches the value its own STORE puts in " \
                   "the chip's Global-latch, not the latch's value from " \
                   "before that STORE." },
      { name: "light-lit",
        label: "conflicting: the condition term; that Global-Enable " \
               "does not gate the light an inference; ROUTE unknown",
        statement: "In a STORE a light is lit when its chip's " \
                   "Led-Enable bit is set and no processor of the chip " \
                   "has condition and carry both 1, whatever the chip's " \
                   "Global-Enable bit, which gates only the global pin; " \
                   "in a ROUTE it is lit when Led-Enable is set and the " \
                   "chip has a message present." },
      { name: "light-undriven", label: "unknown",
        statement: "With Led-Enable clear, or in a cycle that is neither " \
                   "a STORE nor a ROUTE, a strobe darkens the light." },
      { name: "light-strobe-section",
        label: "established; the latch per chip an inference",
        statement: "Each sequencer's strobe latches its own section's " \
                   "lights, each processor board latching its own chips." },
      { name: "light-power-up", label: "unknown",
        statement: "Every light powers up dark." },
      { name: "status-lamps",
        label: "the switch lamps from the project owner's account of a " \
               "CM-1; on a CM-2 they, the tile lamps, what running means " \
               "and the letters' order inferences",
        statement: "On the Status panel, the lamp above each switch is " \
                   "lit while its sequencer is in the machine, and a " \
                   "lamp behind each tile is lit while its sequencer " \
                   "runs microcode, started and neither halted, reset " \
                   "nor held at a breakpoint; the letters alpha to delta " \
                   "name sequencers 0 to 3." },
      { name: "duty-cycles", label: "display choice",
        statement: "A frame weighs every machine cycle alike, whatever " \
                   "its length in clock ticks." },
      { name: "brightness", label: "display choice on an inference",
        statement: "A light lit for a share d of a frame's cycles emits " \
                   "d of its full radiance in linear light, as a light " \
                   "that switches faster than the eye resolves looks as " \
                   "bright as its average; the glow, a linear blur of " \
                   "the lights alone as seen through their window, " \
                   "grows in the same proportion, and the tone curve " \
                   "keeps the light's hue." },
      { name: "cabinet-geometry",
        label: "established, with inferred, unknown and conflicting parts",
        statement: "A 56 x 56 x 62 inch enclosure with one face of " \
                   "twenty slots per subcube and strips of 32 chip " \
                   "lights 0.5 inch apart; the order of the dimensions, " \
                   "one face per subcube, 32 housings to a strip and the " \
                   "20 mm slot pitch are inferences (HUDSON's 1 inch " \
                   "conflicts), the grid's place on its door is an " \
                   "estimate measured on photographs, whose row pitch " \
                   "near 13.6 mm conflicts with the board's, and what " \
                   "the 11 upper LEDs show is unknown, so they are not " \
                   "drawn." },
      { name: "chip-to-light", label: "inference; the knobs unknown",
        statement: "Physical chip m shows on the face of the subcube " \
                   "that bits 11-9 of m name, on the strip of slot CMb " \
                   "where b is bits 8-5, at place bits 4-0 along the " \
                   "strip, and section x of S starts at chip x times " \
                   "lights / S." },
      { name: "partial-machine",
        label: "inference; the 8K cabinet a display choice",
        statement: "The positions of chips outside the machine are " \
                   "dark, a CM-200 shows as a CM-2, and a machine of " \
                   "8,192 processors shows in the CM-2's cabinet with " \
                   "one subcube's face lit." },
      { name: "cabinet-exterior",
        label: "inferences from photographs, some of a CM-1, and the " \
               "doors' bezel from the project owner's account; every " \
               "size but the enclosure an estimate; the finish and the " \
               "tint's strength display choices; the window's material " \
               "unknown",
        statement: "Eight subcubes stand apart, with a band of zigzag " \
                   "fins and channels of slats, both over perforated " \
                   "mesh, recessed between them, on a recessed plinth, " \
                   "with the Status panel and the emergency stop in the " \
                   "front channel; the panels are black lacquer, each " \
                   "door a satin black-tinted window edge to edge in a " \
                   "thin bezel, the lights behind it, dark red where lit " \
                   "from inside; and the tops are gratings." },
      { name: "light-look",
        label: "inferences from photographs; the size an estimate; " \
               "the colour, radiance, depth behind the window, the " \
               "window's tint and finish and the glow display choices",
        statement: "A lit light is a red dome about 3 mm across, drawn " \
                   "as an emitting disc a few millimetres behind its " \
                   "door's window, brighter at its centre and seen " \
                   "through the tint with the room's blurred " \
                   "reflections over it; an unlit light emits nothing " \
                   "and so is invisible behind the window." },
      { name: "room", label: "display choice",
        statement: "The machine room, with its raised floor, suspended " \
                   "ceiling and fluorescent lamps, the DataVault curving " \
                   "around the cabinet's right side, the colour display, " \
                   "off, on its ledge and the front end by the left " \
                   "wall are decoration that shows nothing of the " \
                   "machine; the DataVault's height is an estimate and " \
                   "its tiles' colour conflicting." }
    ].freeze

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

    # The CM-2 cabinet (reading cabinet-geometry; manual 11.4 and
    # Appendix A). Dimensions in metres.
    CM2_CABINET = {
      enclosure: [1.422, 1.422, 1.575],  # 56 x 56 x 62 in: width, depth,
                                         # height (CMSPEC91 p. 2; the
                                         # order: inference; MoMA's
                                         # 62 x 58 x 57 in conflicting)
      subcubes: [2, 2, 2],               # TR88 p. 7; THIEL94 p. 15
      # The exterior (reading cabinet-exterior; manual 11.4,
      # "Appearance"). The shapes are read from photographs of several
      # machines (THIELPH; THIELBW; SGIPH VAHWDvV, iAWfH9G, IHBKZJy;
      # CHMPH -02; MIMMSPH; ICMPH), the details in the tables above
      # from a CM-1's (CM1PH; research survey 60) and the doors' bezel
      # from the project owner's account (CM2ACC); every size is an
      # estimate, measured on photographs but for the bezel, the owner's,
      # since no drawing gives one.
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
      # The lens: a red dome about 3 mm across, 0.24 of the 12.7 mm
      # housing pitch in CHMPH -03 (reading light-look; manual 11.4). Red
      # (TR88 p. 7; THIEL94 p. 15); the shade is a display choice.
      led_diameter: 0.003,
      led_color: "#ff2412",
      # Left to right on a face seen from outside, in one photographed
      # machine (HUDSONPH 32907926133): the board CMb in each slot, nil
      # for a slot without lights (I/O1, an unlabelled slot, UC0, I/O0).
      slots: [8, 9, 10, 11, 12, 13, 14, 15, nil, nil, nil, nil,
              7, 6, 5, 4, 3, 2, 1, 0].freeze,
      pitch_x: 0.020,                    # inference: about 20 mm (19.9 mm
                                         # on the tape); HUDSON's 1 in
                                         # conflicting
      # The grid's centre lies this far from its door's centre toward the
      # channel between the columns (estimate, THIELPH and MIMMSPH;
      # manual 11.4).
      grid_offset: 0.055,
      # Each strip is a column of housings 0.5 in apart (HUDSONPH
      # 33337079670), 32 of them (inference). A housing has two LED places
      # about 5 mm apart; the lower holds the chip's light (inference);
      # the upper places of the top 11 hold LEDs that no chip drives
      # (manual 11.4, "Other lights"), which are not drawn. Offsets from
      # the top of the strip, which is the upper place of its first
      # housing. The photographs give a grid about 0.63 of the door's
      # height, a pitch near 13.6 mm (conflicting; manual 11.4); the
      # tape's pitch is kept.
      chip_rows: Array.new(32) { |i| 0.005 + (0.0127 * i) }.freeze,
      knobs: {
        strip_order: :top_first,         # unknown: chip 0 of a board at
                                         # the top of its strip
        rear_mirrored: false,            # unknown
        # Unknown: the cabinet position of the subcube that chip-number
        # bits 11-9 name. Here bit 11 picks the back, bit 10 the upper
        # level and bit 9 the right column, as seen from the front.
        subcube_position: Array.new(8) do |s|
          { side: s[2] == 1 ? :rear : :front, level: s[1], column: s[0] }.freeze
        end.freeze
      }.freeze
    }.freeze

    # The 16K, 32K and 64K machines share one enclosure (CMSPEC91 p. 2),
    # and the CM-200 runs the same display microcode (reading
    # partial-machine). The CM-2a's arrangement of its lights is unknown,
    # so it has no row.
    GEOMETRY = { "cm-2" => CM2_CABINET, "cm-200" => CM2_CABINET }.freeze

    # Chip positions in a cabinet: eight subcubes of 512 chips, physical
    # chip numbers 0 to 4,095 (THIEL94 p. 15).
    CABINET_CHIPS = 4096
    CHIPS_PER_SUBCUBE = 512

    # How far a face's lights stand in front of the dark interior behind
    # its door's window, so they draw over it: a display choice. They
    # stand window_depth less this behind the window's outer face.
    FACE_STANDOFF = 0.001

    # The material of the doors' outer faces, the window the lights are
    # seen through.
    WINDOW_MATERIAL = :window

    def self.geometry(model)
      GEOMETRY.fetch(model) do
        raise UnknownModel, "model #{model} has no geometry row"
      end
    end

    # The position of the light of physical chip m (0 to 4,095): its face,
    # its column among the face's slots and its row among the strip's chip
    # lights (reading chip-to-light, an inference; the knobs are
    # unknowns). Faces are numbered by subcube. Every caller places a
    # light only through this function.
    def self.light_position(model, m, knobs = geometry(model)[:knobs])
      g = geometry(model)
      unless (0...CABINET_CHIPS).cover?(m)
        raise ArgumentError, "chip out of range"
      end

      subcube = m >> 9
      board = (m >> 5) & 15
      place = m & 31
      where = knobs[:subcube_position][subcube]
      column = g[:slots].index(board)
      if where[:side] == :rear && knobs[:rear_mirrored]
        column = g[:slots].length - 1 - column
      end
      row = knobs[:strip_order] == :top_first ? place : 31 - place
      { face: subcube, column: column, row: row }
    end

    # The section of light index chip of a machine whose sections hold
    # lights_per_section lights each: section x of S starts at physical
    # chip x * lights / S (an inference from the machine's placement of
    # ganged sections).
    def self.section_of(chip, lights_per_section)
      chip / lights_per_section
    end

    # The box of the subcube at a position (side, level, column, as seen
    # from the front): the enclosure above the plinth, split in two on
    # every axis, by the band between the levels and by the channels
    # elsewhere.
    def self.subcube_box(model, where)
      width, depth, height = geometry(model)[:enclosure]
      e = geometry(model)[:exterior]
      c = e[:channel] / 2
      b = e[:band] / 2
      x = where[:column].zero? ? [-width / 2, -c] : [c, width / 2]
      z = where[:side] == :front ? [c, depth / 2] : [-depth / 2, -c]
      middle = e[:plinth_height] + ((height - e[:plinth_height]) / 2)
      y = if where[:level].zero?
            [e[:plinth_height], middle - b]
          else
            [middle + b, height]
          end
      { min: [x[0], y[0], z[0]], max: [x[1], y[1], z[1]] }
    end

    # The plane of a subcube's door's window, its outer face, as a z
    # coordinate: the door's window_step behind the enclosure's face,
    # where the bezel's face lies.
    def self.window_z(model, where)
      box = subcube_box(model, where)
      inset = geometry(model)[:exterior][:door][:window_step]
      where[:side] == :front ? box[:max][2] - inset : box[:min][2] + inset
    end

    # The plane of a subcube's interior, the dark surface behind its
    # door's window, as a z coordinate: window_depth behind the window.
    def self.interior_z(model, where)
      depth = geometry(model)[:exterior][:window_depth]
      window = window_z(model, where)
      where[:side] == :front ? window - depth : window + depth
    end

    # The enclosure as a box: the orbit's target at its centre and the
    # camera's collider.
    def self.enclosure_box(model)
      width, depth, height = geometry(model)[:enclosure]
      { min: [-width / 2, 0.0, -depth / 2],
        max: [width / 2, height, depth / 2] }
    end

    # How far a label stands in front of the surface it marks, and a
    # Status lamp's disc in front of the surface it shows on, so the two
    # do not draw at one depth: display choices.
    LABEL_STANDOFF = 0.0002
    LAMP_STANDOFF = 0.0002

    # The cabinet's drawn parts, every one inside the enclosure: the eight
    # subcubes, each its body and its door's window, and the vents on the
    # upper subcubes' sides; the doors' bezels and the frames of the upper
    # subcubes' tops; the plinth, the band between the levels
    # and the two channels; the band's fins, rails and corner posts and
    # the channels' slats; and in the front channel the Status panel and
    # the emergency stop below it. A part is a box, a prism or a label,
    # and a part with a repeat stands for every copy its rows list
    # (repeat_row()).
    def self.cabinet_parts(model)
      subcube_parts(model) + vent_parts(model) + door_bezel_parts(model) +
        top_frame_parts(model) + gap_parts(model) + band_fin_parts(model) +
        band_frame_parts(model) + slat_parts(model) +
        status_panel_parts(model) + emergency_stop_parts(model)
    end

    # The planes the exterior's parts are placed against: the enclosure's
    # half width and depth and its height; the channels' half width c;
    # the front left subcubes' boxes in the two levels and the distance
    # between their feet; and, inset from the enclosure's faces by their
    # recesses, the faces of the band's mesh (band_x on the sides, band_z
    # front and rear) and of the channels' mesh (channel_x, channel_z).
    def self.planes(model)
      g = geometry(model)
      e = g[:exterior]
      width, depth, height = g[:enclosure]
      lower = subcube_box(model, { side: :front, level: 0, column: 0 })
      upper = subcube_box(model, { side: :front, level: 1, column: 0 })
      { half_width: width / 2, half_depth: depth / 2, height: height,
        c: e[:channel] / 2, lower: lower, upper: upper,
        level_step: upper[:min][1] - lower[:min][1],
        band_x: (width / 2) - e[:band_recess],
        band_z: (depth / 2) - e[:band_recess],
        channel_x: (width / 2) - e[:channel_recess],
        channel_z: (depth / 2) - e[:channel_recess] }
    end

    # One row of a part's repeat: count copies, each step, [dx, dy, dz],
    # from the last. A part is drawn at every sum of one multiple of each
    # row's step, so rows of 3 and 2 copies give six.
    def self.repeat_row(count, step)
      { count: count, step: step }
    end

    # The world axes by name, as an index into a point or a step.
    AXIS_INDEX = { x: 0, y: 1, z: 2 }.freeze
    # The two axes of a prism's profile points, in order, by its axis.
    PROFILE_AXES = { x: [:z, :y], y: [:x, :z], z: [:x, :y] }.freeze

    # The span [lo, hi] on axis that a box or a prism covers by itself,
    # before its repeat: a box's min and max; a prism's span on its own
    # axis and its profile's range on the other two.
    def self.own_extent(part, axis)
      k = AXIS_INDEX.fetch(axis)
      return [part[:min][k], part[:max][k]] if part[:kind] == "box"
      raise ArgumentError, "#{part[:name]}: no extent" unless
        part[:kind] == "prism"
      return part[:span] if part[:axis] == axis.to_s

      i = PROFILE_AXES.fetch(part[:axis].to_sym).index(axis)
      values = part[:profile].map { |point| point[i] }
      [values.min, values.max]
    end

    # The span on axis that every copy of part covers together: its own
    # extent moved by the least and the greatest of its copies' offsets.
    def self.copies_extent(part, axis)
      k = AXIS_INDEX.fetch(axis)
      offsets = (part[:repeat] || []).reduce([0.0]) do |sums, row|
        (0...row[:count]).flat_map do |n|
          sums.map { |sum| sum + (n * row[:step][k]) }
        end
      end
      lo, hi = own_extent(part, axis)
      [lo + offsets.min, hi + offsets.max]
    end

    # part with one more repeat row: count copies, each step on from the
    # last.
    def self.moved(part, count, step)
      part.merge(repeat: (part[:repeat] || []) + [repeat_row(count, step)])
    end

    # part and its mirror image across the plane where axis is about:
    # every copy so far, and every copy again, moved so that the span all
    # of them cover on axis lands on its mirror image. The move is the
    # mirror image of each copy because each part is symmetric across its
    # own middle on axis, a box always and a prism when its profile is,
    # which mirrored() checks, and every repeat row is evenly spaced and
    # moves either along axis alone or across it alone, which mirrored()
    # checks too: then the copies lie symmetrically within the span they
    # cover, and a copy's place across axis is the same in its image. A
    # row stepping along axis and across it at once would put the images
    # in the wrong places across it. Every mirrored copy of the cabinet's
    # parts is made here, from the part's own extent, so no caller states
    # where a mirror image lies.
    def self.mirrored(part, axis, about: 0.0)
      unless part[:kind] == "box" || part[:axis] == axis.to_s ||
             symmetric_profile?(part, axis)
        raise ArgumentError, "#{part[:name]}: its profile is not " \
                             "symmetric along #{axis}"
      end
      k = AXIS_INDEX.fetch(axis)
      diagonal = (part[:repeat] || []).find do |row|
        row[:step][k] != 0 &&
          row[:step].each_with_index.any? { |v, i| i != k && v != 0 }
      end
      unless diagonal.nil?
        raise ArgumentError, "#{part[:name]}: a repeat row moves along " \
                             "#{axis} and across it at once"
      end
      lo, hi = copies_extent(part, axis)
      step = [0.0, 0.0, 0.0]
      step[k] = (2 * about) - (lo + hi)
      moved(part, 2, step)
    end

    # Whether a prism's profile is its own mirror image across its
    # middle on axis, one of the profile's two axes: the same polygon,
    # edge for edge. A reflection reverses a polygon's winding, so the
    # images of the vertices, taken in reverse order, must be the
    # profile's own vertices in order, starting at one of them.
    def self.symmetric_profile?(part, axis)
      i = PROFILE_AXES.fetch(part[:axis].to_sym).index(axis)
      lo, hi = own_extent(part, axis)
      profile = part[:profile]
      images = profile.reverse.map do |point|
        image = point.dup
        image[i] = lo + hi - point[i]
        image
      end
      same = ->(a, b) { a.zip(b).all? { |u, v| (u - v).abs < 1e-9 } }
      profile.each_index.any? do |start|
        profile.each_with_index.all? do |point, j|
          same.call(images[(start + j) % images.length], point)
        end
      end
    end

    def self.box_part(name, min, max, material, face_materials: nil)
      part = { kind: "box", name: name, min: min, max: max,
               material: material }
      part[:face_materials] = face_materials unless face_materials.nil?
      part
    end

    # A prism: profile, a polygon in the two coordinates other than axis
    # (PROFILE_AXES), extruded along axis over span, [from, to].
    def self.prism_part(name, axis, profile, span, material)
      { kind: "prism", name: name, axis: axis, profile: profile,
        span: span, material: material }
    end

    # A label: lines of text the page draws on a rectangle size wide and
    # tall, centred at center and facing +z, in material's finish;
    # the rectangle takes the material's color behind the text, so on a
    # surface of that material the label shows only its text.
    # Each line is [text, color, height], the height the font's size.
    def self.label_part(name, center, size, material, lines, font:,
                        weight:)
      { kind: "label", name: name, center: center, facing: "+z",
        size_m: size, material: material,
        lines: lines.map do |text, color, height|
          { text: text, color: color, height_m: height, font: font,
            weight: weight }
        end }
    end

    # A circle of the given diameter around (u, v) as a polygon of sides
    # corners, for a prism's profile.
    def self.circle_profile(u, v, diameter, sides = 16)
      Array.new(sides) do |i|
        angle = 2 * Math::PI * i / sides
        [u + (diameter / 2 * Math.cos(angle)),
         v + (diameter / 2 * Math.sin(angle))]
      end
    end

    # Each subcube's box is split at its interior's plane into two parts:
    # the body, whose door face is the dark interior and, in the upper
    # level, whose top is the grating, set the top's recess below the
    # enclosure's top inside its frame (top_frame_parts()); and in front
    # of it the window, a slab window_depth deep whose outer face is the
    # window and whose rim is panel. The lights stand between the two door
    # faces (face_frame()), and the door's bezel lies in front of the
    # window's margin (door_bezel_parts()).
    def self.subcube_parts(model)
      g = geometry(model)
      recess = g[:exterior][:top][:recess]
      g[:knobs][:subcube_position].sort_by do |where|
        [where[:side] == :front ? 0 : 1, where[:level], where[:column]]
      end.flat_map do |where|
        front = where[:side] == :front
        upper = where[:level] == 1
        place = "#{where[:side]} #{upper ? 'upper' : 'lower'} " \
                "#{where[:column].zero? ? 'left' : 'right'}"
        box = subcube_box(model, where)
        interior = interior_z(model, where)
        window = window_z(model, where)
        door = front ? :"+z" : :"-z"
        body_faces = { door => :interior }
        body_faces[:"+y"] = :grating if upper
        body_top = upper ? box[:max][1] - recess : box[:max][1]
        body_z, window_span = if front
                                [[box[:min][2], interior], [interior, window]]
                              else
                                [[interior, box[:max][2]], [window, interior]]
                              end

        [box_part("subcube #{place}",
                  [box[:min][0], box[:min][1], body_z[0]],
                  [box[:max][0], body_top, body_z[1]],
                  :panel, face_materials: body_faces),
         box_part("window #{place}",
                  [box[:min][0], box[:min][1], window_span[0]],
                  [box[:max][0], box[:max][1], window_span[1]],
                  :panel, face_materials: { door => WINDOW_MATERIAL })]
      end
    end

    # The vents of the front left upper subcube's two sides facing the
    # channels, each a film standoff out of its side, from the channels'
    # top to the grating: on the side facing the channel between the
    # columns, along the body's depth; on the side facing the channel
    # between front and rear, along its width. Mirrored to the right
    # column and to the rear.
    def self.vent_parts(model)
      e = geometry(model)[:exterior]
      p = planes(model)
      c = p[:c]
      standoff = e[:vents][:standoff]
      x0 = p[:upper][:min][0]
      back = interior_z(model, { side: :front, level: 1, column: 0 })
      y = [p[:height] - e[:slats][:drop], p[:height] - e[:top][:recess]]
      [box_part("vents facing the channel between the columns",
                [-c, y[0], c], [-c + standoff, y[1], back], :vents),
       box_part("vents facing the channel between front and rear",
                [x0, y[0], c - standoff], [-c, y[1], c], :vents)]
        .map { |part| mirrored(mirrored(part, :x), :z) }
    end

    # The doors' bezels, built on the front lower left door: in front of
    # its window's margin, from the window's face to the enclosure's, a
    # strip bezel_width wide along each of its four edges, the strips along x
    # between those along y. Every other door is that door's mirror
    # image: across the band's middle to the upper level, across the
    # middle to the right column and across it to the rear.
    def self.door_bezel_parts(model)
      bezel = geometry(model)[:exterior][:door][:bezel_width]
      p = planes(model)
      x0, y0 = p[:lower][:min]
      x1, y1 = p[:lower][:max]
      band_middle = (y1 + p[:upper][:min][1]) / 2
      face = p[:half_depth]
      window_face = window_z(model, { side: :front, level: 0, column: 0 })

      along_x = moved(box_part("doors' bezels along x",
                               [x0 + bezel, y0, window_face],
                               [x1 - bezel, y0 + bezel, face], :panel),
                      2, [0.0, (y1 - y0) - bezel, 0.0])
      along_y = moved(box_part("doors' bezels along y", [x0, y0, window_face],
                               [x0 + bezel, y1, face], :panel),
                      2, [(x1 - x0) - bezel, 0.0, 0.0])

      [along_x, along_y].map do |part|
        mirrored(mirrored(mirrored(part, :y, about: band_middle), :x), :z)
      end
    end

    # The frame around the front left upper subcube's grating: rails
    # frame wide along its four edges, from the grating up to the
    # enclosure's top. The rails along x stand at the channel's edge and
    # just behind the window, those along z between them at the
    # subcube's two sides. Mirrored to the right column and to the rear.
    def self.top_frame_parts(model)
      t = geometry(model)[:exterior][:top]
      p = planes(model)
      w = t[:frame]
      c = p[:c]
      hw = p[:half_width]
      back = interior_z(model, { side: :front, level: 1, column: 0 })
      y = [p[:height] - t[:recess], p[:height]]

      along_x = moved(box_part("tops' frames along x", [-hw, y[0], c],
                               [-c, y[1], c + w], :panel),
                      2, [0.0, 0.0, back - w - c])
      along_z = moved(box_part("tops' frames along z", [-hw, y[0], c + w],
                               [-hw + w, y[1], back - w], :panel),
                      2, [hw - c - w, 0.0, 0.0])
      [along_x, along_z].map { |part| mirrored(mirrored(part, :x), :z) }
    end

    # The plinth, the band and the two channels. The band fills the gap
    # between the levels, the channels the gaps between the columns and
    # between front and rear, each set back from the enclosure's faces by
    # its recess, the faces of each the perforated mesh. The channels rise
    # from the plinth to the slats' drop below the top; above them the
    # channel is open between the upper subcubes' vented sides, and their
    # tops are the dark machinery below.
    def self.gap_parts(model)
      e = geometry(model)[:exterior]
      p = planes(model)
      c = p[:c]
      plinth_x = p[:half_width] - e[:plinth_inset]
      plinth_z = p[:half_depth] - e[:plinth_inset]
      channel_top = p[:height] - e[:slats][:drop]
      tops = { "+y": :interior }

      [box_part("plinth", [-plinth_x, 0.0, -plinth_z],
                [plinth_x, e[:plinth_height], plinth_z], :plinth),
       box_part("band", [-p[:band_x], p[:lower][:max][1], -p[:band_z]],
                [p[:band_x], p[:upper][:min][1], p[:band_z]], :mesh),
       box_part("channel between the columns",
                [-c, e[:plinth_height], -p[:channel_z]],
                [c, channel_top, p[:channel_z]], :mesh,
                face_materials: tops),
       box_part("channel between front and rear",
                [-p[:channel_x], e[:plinth_height], -c],
                [p[:channel_x], channel_top, c], :mesh,
                face_materials: tops)]
    end

    # The band's fins, face by face.
    def self.band_fin_parts(model)
      [:front, :rear, :right, :left].flat_map do |face|
        band_face_fins(model, face)
      end
    end

    # The fins of one face of the band, as two prisms: the fins deep at
    # the foot and those deep at the head. Each fin stands on the mesh,
    # depth deep at its deep end and slant less at the other, between the
    # rails. A face's fins run in two halves, one on each side of the
    # channel that meets it, from the corner post to the channel, pitch
    # apart, the kinds alternating from a fin deep at the foot by the
    # corner; the second half is the first moved across the channel.
    def self.band_face_fins(model, face)
      f = geometry(model)[:exterior][:band_fins]
      p = planes(model)
      outward = [:front, :right].include?(face) ? 1 : -1
      along_x = [:front, :rear].include?(face)
      along = along_x ? 0 : 2
      mesh = outward * (along_x ? p[:band_z] : p[:band_x])
      deep = mesh + (outward * f[:depth])
      shallow = deep - (outward * f[:slant])
      foot = p[:lower][:max][1] + f[:rail]
      head = p[:upper][:min][1] - f[:rail]
      half_run = along_x ? p[:band_x] : p[:band_z]
      fins_per_half = ((half_run - p[:c]) / f[:pitch]).floor
      first_centre = -half_run + (f[:pitch] / 2)
      next_fin = [0.0, 0.0, 0.0]
      next_fin[along] = 2 * f[:pitch]
      other_half = [0.0, 0.0, 0.0]
      other_half[along] = half_run + p[:c]
      kinds = [
        { kind: "deep at the foot", centre: first_centre,
          copies: (fins_per_half + 1) / 2,
          profile: [[mesh, foot], [deep, foot], [shallow, head],
                    [mesh, head]] },
        { kind: "deep at the head", centre: first_centre + f[:pitch],
          copies: fins_per_half / 2,
          profile: [[mesh, foot], [shallow, foot], [deep, head],
                    [mesh, head]] }
      ]

      kinds.map do |fin|
        span = [fin[:centre] - (f[:thickness] / 2),
                fin[:centre] + (f[:thickness] / 2)]
        prism = prism_part("band fins #{face}, #{fin[:kind]}",
                           along_x ? "x" : "z", fin[:profile], span, :fins)
        moved(moved(prism, fin[:copies], next_fin), 2, other_half)
      end
    end

    # The band's rails, rail tall along the fins' foot and, mirrored
    # across the band's middle, along their head, on every face, and its
    # corner posts, as deep as the fins. The front's rails run in two
    # halves, the left built and mirrored to the right; the right side's
    # likewise from front to rear. The rear's and left's are the front's
    # and right's mirrored, and the posts likewise.
    def self.band_frame_parts(model)
      f = geometry(model)[:exterior][:band_fins]
      p = planes(model)
      c = p[:c]
      bx = p[:band_x]
      bz = p[:band_z]
      foot = p[:lower][:max][1]
      head = p[:upper][:min][1]
      middle = (foot + head) / 2

      front = box_part("band rails front and rear", [-bx, foot, bz],
                       [-c, foot + f[:rail], bz + f[:depth]], :fins)
      side = box_part("band rails at the sides", [bx, foot, c],
                      [bx + f[:depth], foot + f[:rail], bz], :fins)
      posts = box_part("band corner posts", [bx, foot, bz],
                       [bx + f[:depth], head, bz + f[:depth]], :fins)
      [mirrored(mirrored(mirrored(front, :x), :y, about: middle), :z),
       mirrored(mirrored(mirrored(side, :z), :y, about: middle), :x),
       mirrored(mirrored(posts, :x), :z)]
    end

    # The channels' slats and bars, on each of the four faces where a
    # channel meets the outside: count slats pitch apart, centred across
    # the channel, standing depth out of the mesh, from the plinth to drop
    # below the top; and behind them, across the channel, a bar at every
    # segment's joint, bar_pitch apart from the plinth up. The front's
    # and right's are built and mirrored to the rear and the left.
    def self.slat_parts(model)
      e = geometry(model)[:exterior]
      s = e[:slats]
      p = planes(model)
      c = p[:c]
      row_width = ((s[:count] - 1) * s[:pitch]) + s[:thickness]
      first = [-row_width / 2, (-row_width / 2) + s[:thickness]]
      cz = p[:channel_z]
      cx = p[:channel_x]
      y = [e[:plinth_height], p[:height] - s[:drop]]
      bars = ((y[1] - y[0]) / s[:bar_pitch]).floor
      bar_y = [y[0] + s[:bar_pitch] - (s[:bar_height] / 2),
               y[0] + s[:bar_pitch] + (s[:bar_height] / 2)]
      up = [0.0, s[:bar_pitch], 0.0]

      front_slats = box_part("slats front and rear", [first[0], y[0], cz],
                             [first[1], y[1], cz + s[:depth]], :fins)
      side_slats = box_part("slats at the sides", [cx, y[0], first[0]],
                            [cx + s[:depth], y[1], first[1]], :fins)
      front_bars = box_part("channel bars front and rear",
                            [-c, bar_y[0], cz],
                            [c, bar_y[1], cz + s[:bar_depth]], :fins)
      side_bars = box_part("channel bars at the sides", [cx, bar_y[0], -c],
                           [cx + s[:bar_depth], bar_y[1], c], :fins)
      [mirrored(moved(front_slats, s[:count], [s[:pitch], 0.0, 0.0]), :z),
       mirrored(moved(side_slats, s[:count], [0.0, 0.0, s[:pitch]]), :x),
       mirrored(moved(front_bars, bars, up), :z),
       mirrored(moved(side_bars, bars, up), :x)]
    end

    # The Status panel in the front channel's upper level, its face
    # setback behind the enclosure's face, standing out of the channel's
    # mesh: its heading, a raised label; the 2 x 2 block of tiles, each
    # marked with its letter at its top right; the blank plate; and the
    # 2 x 2 block of switch plates, each with its letter, its lamp above
    # its knob, and its knob, a round body under a bar. Places on the
    # panel are given across and down from its top-left corner, and
    # corner() turns one into world x and y.
    def self.status_panel_parts(model)
      s = geometry(model)[:exterior][:status]
      p = planes(model)
      f = status_frame(model)
      top = f[:top]
      left = f[:left]
      face = f[:face]
      corner = f[:corner]

      heading = s[:heading]
      heading_size = [heading[:width], heading[:height]]
      heading_corner = corner.call((s[:width] - heading[:width]) / 2,
                                   heading[:top])
      heading_centre = [heading_corner[0] + (heading[:width] / 2),
                        heading_corner[1] - (heading[:height] / 2)]
      tiles = s[:tiles]
      tile_size = [tiles[:size], tiles[:size]]
      tile_pitch = [tiles[:pitch], tiles[:pitch]]
      tile_corner = f[:tile_corner]
      plates = s[:plates]
      plate_corner = f[:plate_corner]
      blank = s[:blank]

      [box_part("Status panel", [left, top - s[:height], p[:channel_z]],
                [left + s[:width], top, face], :strip),
       status_box("Status heading", corner: heading_corner,
                  size: heading_size, face: face, proud: heading[:proud],
                  material: :heading),
       label_part("Status heading's text",
                  [*heading_centre,
                   face + heading[:proud] + LABEL_STANDOFF],
                  heading_size, :heading,
                  [[heading[:text], s[:text_color], heading[:text_height]]],
                  font: heading[:font], weight: heading[:weight]),
       status_block(status_box("Status tiles", corner: tile_corner,
                               size: tile_size, face: face,
                               proud: tiles[:proud], material: :strip),
                    tile_pitch),
       status_box("Status blank plate",
                  corner: [tile_corner[0], top - blank[:top]],
                  size: [tiles[:pitch] + tiles[:size], blank[:height]],
                  face: face, proud: blank[:proud], material: :strip),
       status_block(status_box("Status switch plates",
                               corner: plate_corner, size: plates[:size],
                               face: face, proud: plates[:proud],
                               material: :strip),
                    plates[:pitch]),
       *status_letters(s, kind: "tile", first_square: tile_corner,
                       square: tile_size, pitch: tile_pitch,
                       surface: face + tiles[:proud]),
       *status_letters(s, kind: "switch", first_square: plate_corner,
                       square: plates[:size], pitch: plates[:pitch],
                       surface: face + plates[:proud]),
       *status_switches(s, first_plate: plate_corner,
                        surface: face + plates[:proud])]
    end

    # The Status panel's frame: its top edge's world y and left edge's x,
    # its face's z, corner(), which turns a place given across and down
    # from the panel's top-left corner into world [x, y], and the world
    # top-left corners of the two blocks' top-left squares, each block
    # centred across the panel.
    def self.status_frame(model)
      s = geometry(model)[:exterior][:status]
      p = planes(model)
      tiles = s[:tiles]
      plates = s[:plates]
      top = p[:height] - s[:top]
      left = -s[:width] / 2
      corner = ->(across, down) { [left + across, top - down] }
      tile_left = (s[:width] - tiles[:pitch] - tiles[:size]) / 2
      plate_left = (s[:width] - plates[:pitch][0] - plates[:size][0]) / 2
      { top: top, left: left, face: p[:half_depth] - s[:setback],
        corner: corner,
        tile_corner: corner.call(tile_left, tiles[:top]),
        plate_corner: corner.call(plate_left, plates[:top]) }
    end

    # The Status panel's eight lamps, as model.json lists them (reading
    # status-lamps), each a disc facing +z in front of the surface it
    # shows on, by sequencer: switches[x], on the dome above sequencer x's
    # knob, lit when the machine has sequencer x; and tiles[x], on
    # sequencer x's tile, which a frame lights while x runs. Sequencer x's
    # squares are those its letter marks, sequencer_letters[x].
    def self.status_lamps_document(hello)
      s = geometry(hello.model)[:exterior][:status]
      f = status_frame(hello.model)
      tiles = s[:tiles]
      plates = s[:plates]
      lamp = s[:lamp]
      tile_lamp = s[:tile_lamp]
      switch_z = f[:face] + plates[:proud] + lamp[:proud] + LAMP_STANDOFF
      tile_z = f[:face] + tiles[:proud] + LAMP_STANDOFF
      first_switch = switch_lamp_centre(s, f[:plate_corner])
      first_tile = tile_lamp_centre(s, f[:tile_corner])
      # The square of sequencer x in each block: the one its letter marks.
      squares = s[:sequencer_letters].map do |name|
        s[:letters].index { |letter_name, _| letter_name == name }
      end

      {
        switches: squares.each_with_index.map do |square, x|
          { sequencer: x, lit: x < hello.sequencers,
            diameter_m: lamp[:diameter],
            center: [*in_block_square(first_switch, square, plates[:pitch]),
                     switch_z] }
        end,
        tiles: squares.each_with_index.map do |square, x|
          { sequencer: x, diameter_m: tile_lamp[:diameter],
            center: [*in_block_square(first_tile, square,
                                      [tiles[:pitch], tiles[:pitch]]),
                     tile_z] }
        end
      }
    end

    # A box of the Status panel: size, [across, down], from its top-left
    # corner, a world [x, y], standing proud out of the panel's face.
    def self.status_box(name, corner:, size:, face:, proud:, material:)
      x0, y1 = corner
      box_part(name, [x0, y1 - size[1], face],
               [x0 + size[0], y1, face + proud], material)
    end

    # Where square i of a 2 x 2 block lies, as [column, row] from the top
    # left: top left, top right, bottom left, bottom right. It is the order
    # of the letters table and of status_block()'s copies.
    def self.block_square(i)
      [i % 2, i / 2]
    end

    # point, a world [x, y] in a 2 x 2 block's top-left square, moved to
    # the same place in square i, the squares pitch [across, down] apart.
    def self.in_block_square(point, i, pitch)
      column, row = block_square(i)
      [point[0] + (column * pitch[0]), point[1] - (row * pitch[1])]
    end

    # part, the top-left square of a 2 x 2 block, repeated over the block:
    # pitch [across, down] apart, the copies in block_square()'s order.
    def self.status_block(part, pitch)
      moved(moved(part, 2, [pitch[0], 0.0, 0.0]), 2, [0.0, -pitch[1], 0.0])
    end

    # The four letters of a 2 x 2 block of squares, square [across, down]
    # in size and pitch apart, whose top-left square's top-left corner is
    # first_square: each a label letter_height tall, centred letter_inset
    # from its square's top-right corner, on the squares' face at
    # surface.
    def self.status_letters(s, kind:, first_square:, square:, pitch:,
                            surface:)
      label_side = s[:letter_height] * s[:letter_box]
      first_centre = [first_square[0] + square[0] - s[:letter_inset][0],
                      first_square[1] - s[:letter_inset][1]]
      s[:letters].each_with_index.map do |(letter_name, letter), i|
        centre = in_block_square(first_centre, i, pitch)
        label_part("Status #{kind} letter #{letter_name}",
                   [*centre, surface + LABEL_STANDOFF],
                   [label_side, label_side], :strip,
                   [[letter, s[:text_color], s[:letter_height]]],
                   font: s[:letter_font], weight: s[:letter_weight])
      end
    end

    # The top-left switch plate's lamp and knob, whose top-left corner is
    # first_plate, repeated over the block: the lamp centred across the
    # plate below_top below its top; the knob's body centred on the
    # plate, below_centre below its middle, and its bar on the body, bar
    # long and wide at bar_angle_deg. Each stands on the plate's face at
    # surface.
    def self.status_switches(s, first_plate:, surface:)
      plates = s[:plates]
      knob = s[:knob]
      lamp = s[:lamp]
      plate_middle_x = first_plate[0] + (plates[:size][0] / 2)
      lamp_centre = switch_lamp_centre(s, first_plate)
      knob_centre = [plate_middle_x,
                     first_plate[1] - (plates[:size][1] / 2) -
                     knob[:below_centre]]
      body_top = surface + knob[:height]
      angle = knob[:bar_angle_deg] * Math::PI / 180
      along = [Math.cos(angle) * knob[:bar][0] / 2,
               Math.sin(angle) * knob[:bar][0] / 2]
      across = [-Math.sin(angle) * knob[:bar][1] / 2,
                Math.cos(angle) * knob[:bar][1] / 2]
      bar = [[1, 1], [-1, 1], [-1, -1], [1, -1]].map do |a, b|
        [knob_centre[0] + (a * along[0]) + (b * across[0]),
         knob_centre[1] + (a * along[1]) + (b * across[1])]
      end

      [prism_part("Status lamps", "z",
                  circle_profile(*lamp_centre, lamp[:diameter], 12),
                  [surface, surface + lamp[:proud]], :lamp),
       prism_part("Status knobs' bodies", "z",
                  circle_profile(*knob_centre, knob[:diameter]),
                  [surface, body_top], :knob),
       prism_part("Status knobs' bars", "z", bar,
                  [body_top, body_top + knob[:bar_height]], :chrome)]
        .map { |part| status_block(part, plates[:pitch]) }
    end

    # The world [x, y] of the lamp of the switch plate whose top-left
    # corner is plate: centred across the plate, below_top below its top.
    def self.switch_lamp_centre(s, plate)
      [plate[0] + (s[:plates][:size][0] / 2), plate[1] - s[:lamp][:below_top]]
    end

    # The world [x, y] of the lamp behind the tile whose top-left corner is
    # tile: centred across the tile, below_top below its top.
    def self.tile_lamp_centre(s, tile)
      [tile[0] + (s[:tiles][:size] / 2), tile[1] - s[:tile_lamp][:below_top]]
    end

    # The emergency stop near the upper level's foot: the bezel standing
    # bezel_proud out of the channel's mesh, in front of the slats; on
    # it the dark opening; in the opening the button, and on the button
    # its marking.
    def self.emergency_stop_parts(model)
      st = geometry(model)[:exterior][:stop]
      p = planes(model)
      y = p[:upper][:min][1] + st[:center]
      bezel_face = p[:channel_z] + st[:bezel_proud]
      button_face = bezel_face + st[:button_proud]
      square = lambda do |name, size, from, to, material|
        box_part(name, [-size[0] / 2, y - (size[1] / 2), from],
                 [size[0] / 2, y + (size[1] / 2), to], material)
      end
      opening = [st[:opening], st[:opening]]
      button = [st[:button], st[:button]]
      marking = button.map { |side| side * st[:marking] }

      [square.call("emergency stop's bezel", st[:bezel], p[:channel_z],
                   bezel_face, :bezel),
       square.call("emergency stop's opening", opening, bezel_face,
                   bezel_face + st[:opening_proud], :recess),
       square.call("emergency stop's button", button, bezel_face,
                   button_face, :button),
       label_part("emergency stop's marking",
                  [0.0, y, button_face + LABEL_STANDOFF], marking, :button,
                  st[:lines], font: st[:font], weight: st[:weight])]
    end

    # The face of a subcube: the centre of its grid of slots and its
    # directions. The centre is the subcube's door's centre moved
    # grid_offset toward the channel between the columns, FACE_STANDOFF
    # in front of the interior behind the door's window, and so behind
    # the window's outer face. A front face looks along +z with right +x; a
    # rear face looks along -z with right -x, so it reads left to right
    # for a viewer standing behind the cabinet.
    def self.face_frame(model, subcube, knobs = geometry(model)[:knobs])
      g = geometry(model)
      where = knobs[:subcube_position][subcube]
      box = subcube_box(model, where)
      front = where[:side] == :front
      door_x = (box[:min][0] + box[:max][0]) / 2
      toward_channel = where[:column].zero? ? 1 : -1
      x = door_x + (toward_channel * g[:grid_offset])
      y = (box[:min][1] + box[:max][1]) / 2
      outward = front ? 1 : -1
      z = interior_z(model, where) + (outward * FACE_STANDOFF)
      { subcube: subcube, side: where[:side].to_s,
        center: [x, y, z].map { |v| v.round(Scene::DECIMALS) },
        right: front ? [1, 0, 0] : [-1, 0, 0], up: [0, 1, 0] }
    end

    # The grid's offsets from a face's top-left corner: the slots' columns
    # left to right and the chip lights' rows top to bottom.
    def self.columns_m(model)
      g = geometry(model)
      Array.new(g[:slots].length) do |i|
        (i * g[:pitch_x]).round(Scene::DECIMALS)
      end
    end

    def self.rows_m(model)
      geometry(model)[:chip_rows].map { |v| v.round(Scene::DECIMALS) }
    end

    # The model description the viewer serves as model.json: the machine
    # HELLO names, the statistics the catalogue lists (none when no
    # CATALOGUE was taken), the readings, the knobs, the cabinet's enclosure,
    # materials and parts, the faces, the lens and the material it is seen
    # through, the grid's offsets, every light of the machine in chip
    # order (so entry i takes duty i of every frame), the Status panel's
    # lamps, and the room.
    # Positions of chips the machine lacks are not listed: a dark position
    # draws nothing. Raises UnknownModel for a model without a geometry
    # row.
    def self.model_document(hello, catalogue = nil)
      g = geometry(hello.model)

      lights = Array.new(hello.lights) do |chip|
        { chip: chip,
          section: section_of(chip, hello.lights_per_section),
          **light_position(hello.model, chip) }
      end

      {
        format: FORMAT,
        machine: {
          model: hello.model, processors: hello.processors,
          sequencers: hello.sequencers, first_chip: hello.first_chip,
          lights: hello.lights, lights_per_section: hello.lights_per_section,
          clock_hz: hello.clock_hz, memory_bits: hello.memory_bits,
          chip: hello.chip,
          configuration_sha256: hello.configuration_sha256,
          paced: hello.paced, frame_period_ns: hello.frame_period_ns,
          title: hello.title, configuration: hello.configuration,
          symbols: { given: hello.symbols_given, known: hello.symbols_known,
                     sha256: hello.symbols_sha256 }
        },
        statistics: catalogue.nil? ? [] : catalogue.entries,
        readings: READINGS,
        knobs: knobs_document(g[:knobs]),
        cabinet: cabinet_document(hello.model),
        faces: Array.new(CABINET_CHIPS / CHIPS_PER_SUBCUBE) do |subcube|
          face_frame(hello.model, subcube)
        end,
        led: { diameter_m: g[:led_diameter], color: g[:led_color],
               seen_through: WINDOW_MATERIAL },
        columns_m: columns_m(hello.model),
        rows_m: rows_m(hello.model),
        lights: lights,
        status_lamps: status_lamps_document(hello),
        room: Scene.room_document
      }
    end

    def self.cabinet_document(model)
      { enclosure: Scene.rounded_box(enclosure_box(model)),
        materials: geometry(model)[:materials],
        parts: cabinet_parts(model).map { |part| Scene.solid_document(part) } }
    end

    def self.knobs_document(knobs)
      { strip_order: knobs[:strip_order].to_s.tr("_", "-"),
        rear_mirrored: knobs[:rear_mirrored],
        subcube_position: knobs[:subcube_position].map do |where|
          { side: where[:side].to_s, level: where[:level],
            column: where[:column] }
        end }
    end
  end
end

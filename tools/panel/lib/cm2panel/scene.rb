# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The machine room around the cabinet, and the checks that keep the page's
# camera inside it.
#
# ROOM is one frozen table, every value a display choice (reading room)
# unless its comment cites a source. room_document() turns it into the
# "room" part of model.json: the room's box, its materials, its solids
# (boxes, and the DataVault as two rings), its lamps, the shadow light and
# the camera's limits. The page draws what the document says and nothing
# else, and none of it shows machine state.
#
# The page's camera keeps clear of the room by construction, in two ways
# (placeCamera() in web/orbit.js): it stays inside the camera's bounds, a
# box that every box solid lies outside, and it rises over every ring on
# an elevation floor. Those two means hold only if the table keeps five
# layout conditions, which check_room() tests and the viewer's tests
# require to hold; each is explained at check_room().
#
# Coordinates are metres in the cabinet's frame: x to the right seen from
# the front, y up, z toward the front, y = 0 the raised floor's top and
# x = z = 0 the cabinet's vertical axis. Angles are degrees, measured
# around that axis from +z toward +x, so a point at angle phi and radius r
# is at x = r sin(phi), z = r cos(phi).

module Cm2panel
  module Scene
    # The machine room around the cabinet (reading room): a computer room
    # of the period, with a raised floor, a suspended ceiling and
    # fluorescent lamps, holding the arrangement of Thinking Machines'
    # studio photograph (THIELPH).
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
        # A suspended ceiling of 2-by-4-foot panels, u along x and v along
        # z (general knowledge).
        ceiling: { color: "#e4e4e0", roughness: 0.95, metalness: 0.0,
                   pattern: { kind: :grid, cell_m: [0.6096, 1.2192],
                              line_m: 0.024, color: "#c9c9c4" } },
        dv_body: { color: "#141416", roughness: 0.4, metalness: 0.0 },
        # Light grey in THIELPH, near-black in MIMMSPH (conflicting); the
        # project owner's choice. room_document() adds the tiles' grid.
        dv_tiles: { color: "#c8cbd0", roughness: 0.55, metalness: 0.0 },
        dv_base: { color: "#0b0b0c", roughness: 0.85, metalness: 0.0 },
        monitor: { color: "#1b1b1d", roughness: 0.5, metalness: 0.0 },
        # The display's screen is dark glass: cm2 draws no framebuffer.
        screen: { color: "#06080b", roughness: 0.08, metalness: 0.0 },
        # A white desk and beige boxes, as one museum shows a period
        # workstation beside its CM-2 (ICMPH).
        desk: { color: "#d6d6d2", roughness: 0.6, metalness: 0.0 },
        front_end: { color: "#c2bba9", roughness: 0.6, metalness: 0.0 }
      },
      # The DataVault: a curved cabinet about three quarters of the cube's
      # height (manual 11.2), here a quarter ring around the cabinet's
      # axis on its right side, concave face tiled (THIELPH), on a
      # recessed base. The height lies within THIELPH's estimate of
      # 1.13 m (MIMMSPH 1.19 m, conflicting); depth, radius and arc are
      # display choices.
      datavault: { inner_radius: 1.9, depth: 0.75, height: 1.10,
                   start_deg: 15.0, end_deg: 105.0,
                   base_height: 0.12, base_inset: 0.06,
                   # The tiles of the concave face: columns along the
                   # arc, rows up its height.
                   tile_columns: 10, tile_rows: 3,
                   tile_line_m: 0.008, tile_line_color: "#303236" },
      boxes: [
        # The ledge by the right wall, behind the DataVault, and on it a
        # 19-inch colour monitor (TR88 p. 7), off, its screen toward the
        # cabinet: THIELPH's monitor on its ledge, placed where the start
        # view shows both.
        { name: "ledge", min: [3.8, 0.0, -1.8], max: [4.4, 1.25, 0.8],
          material: :wall },
        { name: "display", min: [3.84, 1.25, -0.75],
          max: [4.3, 1.68, -0.29],
          material: :monitor, face_materials: { "-x": :screen } },
        # The front end by the left wall, outside the start view: a
        # deskside cabinet, a desk, a console and a keyboard (TS90 Fig. 1
        # p. 6; the look after ICMPH).
        { name: "desk", min: [-6.0, 0.0, -1.4], max: [-5.2, 0.72, 0.2],
          material: :desk },
        { name: "console", min: [-5.95, 0.72, -0.85],
          max: [-5.5, 1.12, -0.4],
          material: :front_end, face_materials: { "+x": :screen } },
        { name: "keyboard", min: [-5.45, 0.72, -0.9],
          max: [-5.28, 0.745, -0.35], material: :front_end },
        { name: "front end", min: [-6.0, 0.0, 0.35], max: [-5.45, 0.68, 0.95],
          material: :front_end }
      ],
      # Fluorescent lamps, each filling one panel of the ceiling's grid: a
      # lamp in every panel whose index along x is a multiple of 4 and
      # along z a multiple of 2, counting the panel with its corner at
      # x = z = 0 as (0, 0), where the panel lies wholly inside the room.
      lamps: { every: [4, 2], radiance: 6.0, color: "#eef2ff" },
      ambient: 0.3,
      # The lamp above the cabinet, as one spot: the shadows that set the
      # cabinet and the DataVault on the floor. The half angle is measured
      # from the spot's axis, as three.js's SpotLight.angle is, and is
      # below its bound of 90 degrees; at 50 degrees the cone reaches
      # 3.2 m from the axis on the floor, past the DataVault's outer
      # radius.
      shadow_light: { position: [0.3048, 2.7, 0.6096],
                      target: [0.0, 0.0, 0.0],
                      intensity_cd: 25.0, half_angle_deg: 50.0,
                      penumbra: 0.9, color: "#eef2ff" },
      # THIELPH's three-quarter view from the front left, a little above
      # the top (the tops' gratings show).
      camera: { start: { azimuth_deg: -38.0, elevation_deg: 10.0,
                         distance_m: 5.2 },
                elevation_deg: [-10.0, 60.0], elevation_ramp_deg: 10.0,
                distance_m: [0.5, 9.0], fov_deg: 40.0, margin_m: 0.1,
                # The least horizontal field: the start view shows the
                # display's screen up to 20.5 degrees right of its axis.
                min_hfov_deg: 48.0,
                # The box the camera stays in: the room brought in by the
                # margin, and clear by the margin of the ledge at the
                # right wall and the front end at the left.
                bounds: { min: [-5.1, 0.1, -3.5], max: [3.7, 2.65, 6.3] } }
    }.freeze

    # Coordinates in model.json are rounded to 10 micrometres and angles
    # to a thousandth of a degree, far below anything drawn, so the
    # document stays short.
    DECIMALS = 5
    ANGLE_DECIMALS = 3

    # Tolerance of the layout conditions' comparisons, far below anything
    # drawn: the table's faces lie exactly the margin from the bounds, and
    # binary floating point must not turn equality into overlap.
    EPSILON = 1e-9

    # The "room" part of model.json, from a room table.
    def self.room_document(room = ROOM)
      { box: { **rounded_box(room[:box]), floor: room[:box][:floor],
               walls: room[:box][:walls], ceiling: room[:box][:ceiling] },
        materials: room_materials(room),
        solids: room_solids(room).map { |solid| solid_document(solid) },
        lamps: lamps_document(room),
        ambient: room[:ambient],
        shadow_light: room[:shadow_light],
        camera: room[:camera] }
    end

    # The room's materials, with the DataVault's tiles sized to fit its
    # concave face: tile_columns along the inner arc, tile_rows up the
    # body's height.
    def self.room_materials(room)
      dv = room[:datavault]
      arc_length = dv[:inner_radius] * radians(arc_degrees(dv[:start_deg],
                                                           dv[:end_deg]))
      body_height = dv[:height] - dv[:base_height]
      tiles = { kind: :grid,
                cell_m: [(arc_length / dv[:tile_columns]).round(DECIMALS),
                         (body_height / dv[:tile_rows]).round(DECIMALS)],
                line_m: dv[:tile_line_m], color: dv[:tile_line_color] }
      materials = room[:materials].dup
      materials[:dv_tiles] = materials[:dv_tiles].merge(pattern: tiles)
      materials
    end

    # Every solid of the room: its boxes, then the DataVault's body and
    # its base as rings. The base is inset radially by base_inset, and at
    # each end by the angle base_inset subtends at the base's inner radius.
    def self.room_solids(room)
      dv = room[:datavault]
      outer = dv[:inner_radius] + dv[:depth]
      base_inner = dv[:inner_radius] + dv[:base_inset]
      base_outer = outer - dv[:base_inset]
      base_end_inset = degrees(dv[:base_inset] / base_inner)

      boxes = room[:boxes].map { |box| { kind: "box", **box } }
      rings = [
        { name: "DataVault", kind: "ring",
          inner_radius_m: dv[:inner_radius], outer_radius_m: outer,
          min_y: dv[:base_height], max_y: dv[:height],
          start_deg: dv[:start_deg], end_deg: dv[:end_deg],
          material: :dv_body, face_materials: { inner: :dv_tiles } },
        { name: "DataVault base", kind: "ring",
          inner_radius_m: base_inner, outer_radius_m: base_outer,
          min_y: 0.0, max_y: dv[:base_height],
          start_deg: dv[:start_deg] + base_end_inset,
          end_deg: dv[:end_deg] - base_end_inset,
          material: :dv_base }
      ]
      boxes + rings
    end

    # The lamps, each the size of one panel of the ceiling's grid and
    # centred in it, so a lamp fills a drawn panel by construction.
    def self.lamps_document(room)
      cell_x, cell_z = room[:materials][room[:box][:ceiling]][:pattern][:cell_m]
      every_x, every_z = room[:lamps][:every]
      min_x, _, min_z = room[:box][:min]
      max_x, _, max_z = room[:box][:max]

      xs = panel_indices(min_x, max_x, cell_x, every_x).map do |i|
        ((i + 0.5) * cell_x).round(DECIMALS)
      end
      zs = panel_indices(min_z, max_z, cell_z, every_z).map do |j|
        ((j + 0.5) * cell_z).round(DECIMALS)
      end
      { size_m: [cell_x, cell_z], radiance: room[:lamps][:radiance],
        color: room[:lamps][:color], centers: xs.product(zs) }
    end

    # The indices of the panels of size cell, counted from 0 at the
    # origin, that lie wholly within [low, high] and are multiples of
    # every.
    def self.panel_indices(low, high, cell, every)
      first = (low / cell).ceil
      last = (high / cell).floor - 1
      (first..last).select { |i| (i % every).zero? }
    end

    # A solid or a cabinet part as model.json carries it, its lengths and
    # coordinates rounded: a box's corners, a ring's radii and heights, a
    # prism's profile and span, a label's centre, size and lines' heights,
    # and the steps of a repeat; a ring's angles to ANGLE_DECIMALS.
    # Symbols, such as material names, become strings when the document is
    # generated as JSON.
    def self.solid_document(solid)
      metres = ->(value) { round_lengths(value) }
      document = solid.dup
      [:min, :max, :inner_radius_m, :outer_radius_m, :min_y, :max_y,
       :profile, :span, :center, :size_m].each do |field|
        document[field] = metres.call(document[field]) if document.key?(field)
      end
      [:start_deg, :end_deg].each do |field|
        document[field] = document[field].round(ANGLE_DECIMALS) if
          document.key?(field)
      end
      if document.key?(:repeat)
        document[:repeat] = document[:repeat].map do |row|
          row.merge(step: metres.call(row[:step]))
        end
      end
      if document.key?(:lines)
        document[:lines] = document[:lines].map do |line|
          line.merge(height_m: metres.call(line[:height_m]))
        end
      end
      document
    end

    # A length, or an array of lengths nested to any depth, rounded to
    # DECIMALS.
    def self.round_lengths(value)
      return value.map { |v| round_lengths(v) } if value.is_a?(Array)

      value.round(DECIMALS)
    end

    def self.rounded_box(box)
      { min: box[:min].map { |v| v.round(DECIMALS) },
        max: box[:max].map { |v| v.round(DECIMALS) } }
    end

    # The arc of a ring from its start to its end. Angles are taken modulo
    # 360, so an arc from 355 to 85 degrees is 90 degrees.
    def self.arc_degrees(start_deg, end_deg)
      (end_deg - start_deg) % 360.0
    end

    def self.radians(deg)
      deg * Math::PI / 180
    end

    def self.degrees(rad)
      rad * 180 / Math::PI
    end

    # The layout conditions the page's camera needs, for a room table and
    # the cabinet's enclosure ({ min:, max: }). Returns the conditions that
    # fail, each as one line naming the condition and the object; none
    # when the camera keeps clear of every surface.
    #
    # The camera sits on a ray from T, the enclosure's centre, between
    # where the ray leaves the enclosure grown by the margin m and where
    # it leaves the bounds; it rises over each ring. A ray from T leaves
    # the grown enclosure within R, the distance from T to its corner.
    # Then the interval on every ray the controls reach is not empty, and
    # a camera in it is at least m from every surface, if:
    #
    # 1. the margin m is more than 0, and the bounds lie inside the room
    #    brought in by m, so the camera keeps m from every wall, the floor
    #    and the ceiling;
    # 2. the bounds' four sides and top lie at least R from T, so a ray
    #    leaves the grown enclosure before it leaves the bounds;
    # 3. T lies inside the bounds; the lowest elevation keeps a downward
    #    ray leaving the grown enclosure through a side, above the bounds'
    #    floor, which is not otherwise R from T; the highest elevation is
    #    below 90 degrees, so the azimuth means something; and the floor's
    #    ramp spans more than 0 degrees of azimuth, so it is defined;
    # 4. every box solid, grown by m, overlaps no interior point of the
    #    bounds, so a camera inside the bounds is m from every box;
    # 5. every ring lies in the domain of the elevation floor's formula:
    #    its inner radius more than 2m, so that asin(m / (r1 - m)) is
    #    defined and below 90 degrees; its outer radius above its inner;
    #    its top above its foot; and its arc more than 0 and less than 180
    #    degrees, where the floor's angle arithmetic is exact.
    def self.check_room(enclosure, room = ROOM)
      document = room_document(room)
      camera = document[:camera]
      m = camera[:margin_m]
      bounds = camera[:bounds]
      room_box = document[:box]
      centre = box_centre(enclosure)
      grown_half = (0..2).map do |k|
        ((enclosure[:max][k] - enclosure[:min][k]) / 2) + m
      end
      reach = Math.sqrt(grown_half.sum { |h| h * h })

      failures = []
      failures.concat(bounds_inside_room(bounds, room_box, m))
      failures.concat(bounds_beyond_reach(bounds, centre, reach))
      failures.concat(elevation_range(camera, bounds, centre, grown_half))
      document[:solids].each do |solid|
        case solid[:kind]
        when "box" then failures.concat(box_clear_of_bounds(solid, bounds, m))
        when "ring" then failures.concat(ring_in_domain(solid, m))
        else failures << "solid #{solid[:name]}: unknown kind #{solid[:kind]}"
        end
      end
      failures
    end

    def self.box_centre(box)
      (0..2).map { |k| (box[:min][k] + box[:max][k]) / 2 }
    end

    def self.bounds_inside_room(bounds, room_box, m)
      unless m.positive?
        return ["condition 1: camera: the margin #{m} m is not more than 0"]
      end

      (0..2).flat_map do |k|
        axis = "xyz"[k]
        problems = []
        if bounds[:min][k] < room_box[:min][k] + m - EPSILON
          problems << "condition 1: bounds: min #{axis} " \
                      "#{bounds[:min][k]} is within #{m} m of the room"
        end
        if bounds[:max][k] > room_box[:max][k] - m + EPSILON
          problems << "condition 1: bounds: max #{axis} " \
                      "#{bounds[:max][k]} is within #{m} m of the room"
        end
        problems
      end
    end

    # The four sides and the top; the floor is condition 3's.
    def self.bounds_beyond_reach(bounds, centre, reach)
      sides = { "min x" => centre[0] - bounds[:min][0],
                "max x" => bounds[:max][0] - centre[0],
                "min z" => centre[2] - bounds[:min][2],
                "max z" => bounds[:max][2] - centre[2],
                "max y" => bounds[:max][1] - centre[1] }
      sides.filter_map do |side, distance|
        next unless distance < reach - EPSILON

        "condition 2: bounds: #{side} lies #{distance.round(4)} m from the " \
          "centre, within R = #{reach.round(4)} m"
      end
    end

    def self.elevation_range(camera, bounds, centre, grown_half)
      lowest, highest = camera[:elevation_deg]
      half_diagonal = Math.hypot(grown_half[0], grown_half[2])
      exit_height = centre[1] + (half_diagonal * Math.tan(radians(lowest)))
      problems = []
      inside = (0..2).all? do |k|
        bounds[:min][k] < centre[k] && centre[k] < bounds[:max][k]
      end
      unless inside
        problems << "condition 3: camera: T #{centre.map { |v| v.round(4) }} " \
                    "lies outside the bounds"
      end
      if exit_height < bounds[:min][1] - EPSILON
        problems << "condition 3: camera: at the lowest elevation " \
                    "#{lowest} a ray leaves the grown enclosure at y = " \
                    "#{exit_height.round(4)}, below the bounds' floor " \
                    "#{bounds[:min][1]}"
      end
      unless highest < 90 && lowest <= highest
        problems << "condition 3: camera: the elevation range " \
                    "#{camera[:elevation_deg]} does not stay below 90 degrees"
      end
      unless camera[:elevation_ramp_deg].positive?
        problems << "condition 3: camera: the elevation ramp " \
                    "#{camera[:elevation_ramp_deg]} is not more than 0 degrees"
      end
      problems
    end

    def self.box_clear_of_bounds(solid, bounds, m)
      overlaps = (0..2).all? do |k|
        solid[:min][k] - m < bounds[:max][k] - EPSILON &&
          solid[:max][k] + m > bounds[:min][k] + EPSILON
      end
      return [] unless overlaps

      ["condition 4: solid #{solid[:name]}: grown by #{m} m it reaches " \
       "inside the camera's bounds"]
    end

    def self.ring_in_domain(solid, m)
      name = solid[:name]
      arc = arc_degrees(solid[:start_deg], solid[:end_deg])
      problems = []
      unless solid[:inner_radius_m] > 2 * m
        problems << "condition 5: solid #{name}: inner radius " \
                    "#{solid[:inner_radius_m]} is not more than 2m = #{2 * m}"
      end
      unless solid[:outer_radius_m] > solid[:inner_radius_m]
        problems << "condition 5: solid #{name}: outer radius is not " \
                    "above the inner"
      end
      unless solid[:max_y] > solid[:min_y]
        problems << "condition 5: solid #{name}: top is not above its foot"
      end
      unless arc.positive? && arc < 180
        problems << "condition 5: solid #{name}: arc #{arc.round(3)} is " \
                    "not more than 0 and less than 180 degrees"
      end
      problems
    end
  end
end

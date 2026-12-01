# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# modelsizeprobe.rb: the size of the front-panel viewer's model.json, as
# the viewer builds it, for every machine the configuration accepts.
#
# usage: ruby --disable-gems research/launcher/modelsizeprobe.rb
#
# It loads the viewer's layout code from tools/panel/lib of the tree it
# sits in, builds the model description for a HELLO of each machine (a
# CM-2 with the chip kind "beta" and a configuration hash of 64
# digits), and prints its size as JSON.generate writes it, which is how
# the viewer serves it. It reads no other file and writes nothing.
require "json"

$LOAD_PATH.unshift(File.expand_path("../../tools/panel/lib", __dir__))
require "cm2panel/layout"

Hello = Struct.new(:model, :processors, :sequencers, :first_chip, :lights,
                   :lights_per_section, :clock_hz, :memory_bits, :chip,
                   :configuration_sha256, :paced, :frame_period_ns, :title,
                   :configuration, :symbols_given, :symbols_known,
                   :symbols_sha256, keyword_init: true)

# The machines the configuration accepts: processors and sequencers.
MACHINES = [[8192, 1], [16_384, 1], [16_384, 2], [32_768, 2], [32_768, 4],
            [65_536, 4]].freeze

# The canonical configuration's lines as [key, value] pairs, as HELLO
# carries them, for a machine like those in tools/frontend/conf.
def configuration(processors, sequencers)
  [["model", "cm-2"], ["clock-hz", "7000000"],
   ["processors", processors.to_s], ["sequencers", sequencers.to_s],
   ["memory-bits", "65536"], ["chip", "beta"], ["sprint", "version-1"],
   ["fpu", "none"], ["io", "none"], ["microcontroller", "rev-4"],
   ["nexus", "rev-3"], ["febi", "sun-vme-rev-2"],
   ["febi-units", sequencers.to_s], ["febi-vme-base", "8388608"],
   ["febi-vme-am", "61"]]
end

MACHINES.each do |processors, sequencers|
  lights = processors / 16
  hello = Hello.new(model: "cm-2", processors: processors,
                    sequencers: sequencers, first_chip: 0, lights: lights,
                    lights_per_section: lights / sequencers,
                    clock_hz: 7_000_000, memory_bits: 65_536,
                    chip: "beta", configuration_sha256: "0" * 64,
                    paced: true, frame_period_ns: 16_666_667, title: "CM-2",
                    configuration: configuration(processors, sequencers),
                    symbols_given: false, symbols_known: false,
                    symbols_sha256: "")
  bytes = JSON.generate(Cm2panel::Layout.model_document(hello)).bytesize
  puts "#{processors} processors, #{sequencers} sequencers: #{bytes} bytes"
end

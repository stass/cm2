#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Cold boot end to end on the machine of one full section, the shipped
# cm2-16k.conf: 16,384 processors, 32 boards, on one sequencer and one
# FEBI unit. A plain "cmattach /usr/bin/env" tries single sequencers
# only, the highest-numbered free one first, and the generated
# configuration.lisp gives one :sizes entry, so it attaches sequencer 0
# and cold boots it (research survey section 52, finding 7; UG61 p. 41).
# Unlike the machine of 8,192 processors, this one fills its section.
# *Inference,* which the banner's 16,384 processors fits but does not
# pin, resting on the undriven bus of research survey section 52,
# finding 10: the cold boot's upward search for the highest chip
# (research survey section 52, finding 11) stops at board 32, chip
# 1,024, the first chip past the section, which reads the undriven bus.
# The control store at the run's end is the one cm2-emu's own loader
# builds (plan gate G2a). coldboot-support.rb gives the run, its checks
# and the inputs it needs:
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#     CM2_COLDBOOT_DISK=.../runs/cmsw/sd3.qcow2 \
#     CM2_RUNTIME_DIR=.../cmss611/extracted/cm-runtime-6104 \
#         ruby tests/frontend-tools/test-launcher-coldboot-16k.rb

require_relative "coldboot-support"

# The banner of a default attach on this machine, 16,384 processors on
# sequencer 0 (research survey section 52, finding 9).
run_cold_boot_scenario(
  ColdBootScenario.new(
    test_name: "test-launcher-coldboot-16k",
    config_path: File.join(TOOLS_DIR, "conf", "cm2-16k.conf"),
    attach_options: [],
    banner: "Attached to 16384 CM2 processors on sequencer 0, microcode " \
            "version 6104",
    memory_line: NO_FPU_MEMORY_LINE,
    attached_program: ATTACHED_ENV,
    attached_sequencers: [0]
  )
)

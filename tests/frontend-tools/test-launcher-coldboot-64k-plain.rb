#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# A plain cmattach on the whole machine, the shipped cm2-64k.conf: 65,536
# processors on four sequencers and one FEBI unit. With neither -p nor
# -S, cmattach asks for 512 to 65,536 processors and tries single
# sequencers only, the highest-numbered first, so "cmattach /usr/bin/env"
# attaches sequencer 3 alone and cold boots it: 16,384 processors
# (research survey section 52, finding 7; UG61 p. 41). Sequencers 0 to 2
# stay out of the attachment, and no control store reaches them; the
# attached sequencer's store at the run's end is the one cm2-emu's own
# loader builds (plan gate G2a). coldboot-support.rb gives the run, its
# checks and the inputs it needs:
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#     CM2_COLDBOOT_DISK=.../runs/cmsw/sd3.qcow2 \
#     CM2_RUNTIME_DIR=.../cmss611/extracted/cm-runtime-6104 \
#         ruby tests/frontend-tools/test-launcher-coldboot-64k-plain.rb

require_relative "coldboot-support"

# The banner of a default attach on this machine, 16,384 processors on
# sequencer 3 (research survey section 52, finding 9).
run_cold_boot_scenario(
  ColdBootScenario.new(
    test_name: "test-launcher-coldboot-64k-plain",
    config_path: File.join(TOOLS_DIR, "conf", "cm2-64k.conf"),
    attach_options: [],
    banner: "Attached to 16384 CM2 processors on sequencer 3, microcode " \
            "version 6104",
    memory_line: NO_FPU_MEMORY_LINE,
    attached_program: ATTACHED_ENV,
    attached_sequencers: [3]
  )
)

#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Cold boot end to end on the first machine, the shipped cm2-8k.conf: a
# plain "cmattach /usr/bin/env" attaches the one sequencer and cold boots
# it, and the control store it downloads equals the one cm2-emu's own
# loader builds (plan gate G2a). coldboot-support.rb gives the run, its
# checks and the inputs it needs:
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#     CM2_COLDBOOT_DISK=.../runs/cmsw/sd3.qcow2 \
#     CM2_RUNTIME_DIR=.../cmss611/extracted/cm-runtime-6104 \
#         ruby tests/frontend-tools/test-launcher-coldboot.rb

require_relative "coldboot-support"

# The banner of the shipped configuration's machine, 8,192 processors on
# sequencer 0 with the runtime's microcode version, 6104, as the console
# logs of historical/qemu/runs/coldboot-spike-1 and -4 hold it.
run_cold_boot_scenario(
  ColdBootScenario.new(
    test_name: "test-launcher-coldboot",
    config_path: File.join(TOOLS_DIR, "conf", "cm2-8k.conf"),
    attach_options: [],
    banner: "Attached to 8192 CM2 processors on sequencer 0, microcode " \
            "version 6104",
    memory_line: NO_FPU_MEMORY_LINE,
    attached_program: ATTACHED_ENV,
    attached_sequencers: [0]
  )
)

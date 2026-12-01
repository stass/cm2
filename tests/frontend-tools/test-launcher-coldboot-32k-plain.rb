#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# A plain cmattach on the machine of two full sections, the shipped
# cm2-32k.conf: 32,768 processors on sequencers 0 and 1 and one FEBI
# unit. With neither -p nor -S, cmattach asks for 512 to 65,536
# processors and tries single sequencers only, the highest-numbered
# first; the generated configuration.lisp gives two :sizes entries, so
# "cmattach /usr/bin/env" attaches sequencer 1 alone and cold boots it:
# 16,384 processors (research survey section 52, finding 7; UG61 p. 41).
# Sequencer 0 stays out of the attachment, and no control store reaches
# it; the attached sequencer's store at the run's end is the one
# cm2-emu's own loader builds (plan gate G2a).
#
# It differs from the plain attach on the machine of 65,536 processors,
# where the attached sequencer, 3, is on the Nexus's top port: here
# cmattach takes the machine's sequencer count from the two :sizes
# entries, and the attached sequencer, 1, is not on the Nexus's top
# port. On the larger machine the chip probe's upward search stops at
# chip select 4,096, which wraps to board 0's status register.
# *Inference,* which the banner's 16,384 processors fits but does not
# pin: here the cold boot's chip probe (research survey section 52,
# finding 11) finds section 1's first chip at 1,024 and stops at board
# 64, chip 2,048, the first chip of a section the machine lacks.
# coldboot-support.rb gives the run, its checks and the inputs it needs:
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#     CM2_COLDBOOT_DISK=.../runs/cmsw/sd3.qcow2 \
#     CM2_RUNTIME_DIR=.../cmss611/extracted/cm-runtime-6104 \
#         ruby tests/frontend-tools/test-launcher-coldboot-32k-plain.rb

require_relative "coldboot-support"

# The banner of a default attach on this machine, 16,384 processors on
# sequencer 1 (research survey section 52, finding 9).
run_cold_boot_scenario(
  ColdBootScenario.new(
    test_name: "test-launcher-coldboot-32k-plain",
    config_path: File.join(TOOLS_DIR, "conf", "cm2-32k.conf"),
    attach_options: [],
    banner: "Attached to 16384 CM2 processors on sequencer 1, microcode " \
            "version 6104",
    memory_line: NO_FPU_MEMORY_LINE,
    attached_program: ATTACHED_ENV,
    attached_sequencers: [1]
  )
)

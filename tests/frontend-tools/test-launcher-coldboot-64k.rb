#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Cold boot end to end on the whole machine, the shipped cm2-64k.conf:
# 65,536 processors on four sequencers and one FEBI unit. The guest's
# generated configuration.lisp gives four :sizes entries of 16,384, and
# "cmattach -p64k /usr/bin/env" attaches all four sequencers as one gang
# and cold boots them. A healthy machine of that size sizes as 65,536
# processors (research survey section 52, findings 11 and 12), and
# cmattach prints the banner of research survey section 52, finding 9.
# Each sequencer's control store at the run's end is the one cm2-emu's
# own loader builds (plan gate G2a).
#
# The cold boot's chip and memory probes read the gang without the
# Nexus's direct bit (research survey section 52, finding 11).
# *Inference,* of medium-high confidence (research survey section 52,
# finding 16): such a read is answered by the member whose section
# holds the chip, which its output word's quarter tag names. When the
# tag names a section outside the group, every member reads its
# undriven bus, and cm2-emu chooses the lowest member to answer. A
# lowest-member rule for every read would size section 0 alone, 16,384
# processors (research survey section 52, finding 12).
# coldboot-support.rb gives the run, its checks and the inputs it needs:
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#     CM2_COLDBOOT_DISK=.../runs/cmsw/sd3.qcow2 \
#     CM2_RUNTIME_DIR=.../cmss611/extracted/cm-runtime-6104 \
#         ruby tests/frontend-tools/test-launcher-coldboot-64k.rb

require_relative "coldboot-support"

# The gang's banner, which gives the processors the cold boot probed and
# the attached set, the plural "sequencers" and the set 0-3 (research
# survey section 52, finding 9).
run_cold_boot_scenario(
  ColdBootScenario.new(
    test_name: "test-launcher-coldboot-64k",
    config_path: File.join(TOOLS_DIR, "conf", "cm2-64k.conf"),
    attach_options: ["-p64k"],
    banner: "Attached to 65536 CM2 processors on sequencers 0-3, microcode " \
            "version 6104",
    memory_line: NO_FPU_MEMORY_LINE,
    attached_program: ATTACHED_ENV,
    attached_sequencers: [0, 1, 2, 3]
  )
)

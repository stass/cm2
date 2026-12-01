#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Cold boot end to end on the machine of two full sections, the shipped
# cm2-32k.conf: 32,768 processors on sequencers 0 and 1 and one FEBI
# unit. The guest's generated configuration.lisp gives two :sizes entries
# of 16,384, and "cmattach -p32k /usr/bin/env" asks for at least 32,768
# processors, which no single sequencer has, so it attaches the pair 0-1
# as one gang and cold boots it (research survey section 52, findings 7
# and 8; UG61 p. 233). A healthy machine of that size sizes as 32,768
# processors (derived from research survey section 52, finding 11,
# which derives the gang of four), and cmattach prints the banner of
# research survey section 52, finding 9. Each sequencer's control store
# at the run's end is the one cm2-emu's own loader builds (plan gate
# G2a).
#
# The cold boot's chip and memory probes read the gang without the
# Nexus's direct bit (research survey section 52, finding 11).
# *Inference,* of medium-high confidence (research survey section 52,
# finding 16): such a read is answered by the member whose section
# holds the chip, which its output word's quarter tag names. When the
# tag names a section outside the group, every member reads its
# undriven bus, and cm2-emu chooses the lowest member to answer. A
# lowest-member rule for every read would size section 0 alone, 16,384
# processors (research survey section 52, finding 12). *Inference,*
# which the banner's 32,768 processors fits but does not pin: unlike the
# gang of four, this gang's upward search for the highest chip stops at
# board 64, chip 2,048, whose tag names section 2, which the machine
# lacks, so sequencer 0 answers with its undriven bus.
# coldboot-support.rb gives the run, its checks and the inputs it needs:
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#     CM2_COLDBOOT_DISK=.../runs/cmsw/sd3.qcow2 \
#     CM2_RUNTIME_DIR=.../cmss611/extracted/cm-runtime-6104 \
#         ruby tests/frontend-tools/test-launcher-coldboot-32k.rb

require_relative "coldboot-support"

# The gang's banner, which gives the processors the cold boot probed and
# the attached set, the plural "sequencers" and the set 0-1 (research
# survey section 52, finding 9).
run_cold_boot_scenario(
  ColdBootScenario.new(
    test_name: "test-launcher-coldboot-32k",
    config_path: File.join(TOOLS_DIR, "conf", "cm2-32k.conf"),
    attach_options: ["-p32k"],
    banner: "Attached to 32768 CM2 processors on sequencers 0-1, microcode " \
            "version 6104",
    memory_line: NO_FPU_MEMORY_LINE,
    attached_program: ATTACHED_ENV,
    attached_sequencers: [0, 1]
  )
)

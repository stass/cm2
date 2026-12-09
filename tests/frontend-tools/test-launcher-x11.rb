#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Scenario "x11" end to end: in a single-user run with cm2-launcher run -N,
# OpenWindows 3's xdpyinfo in the guest reaches an X server on the host
# through the guest network, as Thinking Machines' graphical programs
# would. network-support.rb gives the session and its setup run, and the
# inputs every network scenario needs; this one also needs an X server:
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#     CM2_COLDBOOT_DISK=.../runs/cmsw/sd3.qcow2 \
#     CM2_TEST_X11_DISPLAY=0 \
#         ruby tests/frontend-tools/test-launcher-x11.rb
#
# CM2_TEST_X11_DISPLAY names the display number D of an X server on the
# host that listens on TCP port 6000 + D and admits connections from
# 127.0.0.1, where QEMU's user-mode network opens them, set up as
# README.md says. The test is skipped, with a message, when it is unset.
#
# The checks: "xdpyinfo -display host:D", run with
# LD_LIBRARY_PATH=/usr/openwin/lib, where OpenWindows keeps its shared
# libX11, exits 0 and prints its "vendor string:" line; the run ends
# cleanly with "network user" in its result file, its kernel prints the
# Ethernet address of the setup run, and its recording replays; no file
# of the disk's chain changes. The test settles the host settings an X
# server needs, not that the server offers the visual a program needs:
# the acceptance check for the programs the guest network exists for,
# julia.cs and one of *Lisp's graphics demos drawing on XQuartz, is
# manual.
#
# At the default scale the test's bounds come to less than
# test-launcher-network.rb's, which stay within make check's hour per
# job: its runs have no failing telnet, and xdpyinfo has
# COMMAND_LIMIT_S.

require_relative "network-support"

TEST_NAME = "test-launcher-x11"

# OpenWindows 3's X client and the directory of its shared libraries,
# where the research installation holds them, as SunOS's full
# installation puts them [SUNOS414-CD].
XDPYINFO = "/usr/openwin/bin/xdpyinfo"
OPENWIN_LIBRARIES = "/usr/openwin/lib"

# A display number of a local X server: TCP port 6000 + D must be a
# port, so D is at most 59535; the test takes up to three digits.
DISPLAY_NUMBER = /\A(?:0|[1-9][0-9]{0,2})\z/

finish_unless_runnable(
  TEST_NAME,
  NETWORK_INPUTS.merge("CM2_TEST_X11_DISPLAY" =>
                         "no X server on this host is named")
)
display = ENV.fetch("CM2_TEST_X11_DISPLAY")
unless display.match?(DISPLAY_NUMBER)
  check("CM2_TEST_X11_DISPLAY is a display number of up to three digits",
        false, Cm2fe.shown(display))
  finish(TEST_NAME)
end

Dir.mktmpdir("cm2-x11", SCRATCH_PARENT) do |scratch|
  files = generated_guest_files(scratch, configured_machine(NETWORK_CONFIG))
          &.slice(*NETWORK_FILES.keys)
  chain = chain_files(ENV.fetch("CM2_COLDBOOT_DISK"))
  finish(TEST_NAME) if files.nil? || chain.nil?
  before = fingerprints(chain)

  prepared = prepare_network_session(scratch, files)
  finish(TEST_NAME) if prepared.nil?

  printed = network_run(scratch, prepared.path, "x11", ["-N"],
                        "user") do |console|
    shown = console.run_command(
      "LD_LIBRARY_PATH=#{OPENWIN_LIBRARIES} #{XDPYINFO} -display " \
      "host:#{display}",
      timeout: time_bound(COMMAND_LIMIT_S)
    )
    check("xdpyinfo -display host:#{display} exits 0 and prints its " \
          "vendor string",
          shown.status.zero? && shown.output.match?(/^vendor string:/),
          "status #{shown.status}")
  end
  check_ethernet_address(prepared, "x11", printed)

  check("no file of the disk's chain has changed",
        fingerprints(chain) == before, chain)
end

finish(TEST_NAME)

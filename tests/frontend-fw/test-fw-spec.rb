#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# fw-spec, the first test of the firmware-level suite (design-frontend.md
# section 11.3): the cm2-qemu installation that CM2_QEMU names holds, as
# share/cm2-qemu/vme-remote.rst, a copy of the vme-remote specification
# equal to cm2's docs/vme-remote.rst byte for byte (section 5.2). A
# difference fails, naming both paths and the first line that differs, so
# a cm2 and a cm2-qemu that disagree on the protocol's text fail before
# any other firmware-level test runs. It starts no process. Without
# CM2_QEMU it checks only its own comparison and skips the rest, with a
# message.
#
#     CM2_QEMU=/path/to/cm2-qemu-install/REVISION \
#         ruby tests/frontend-fw/test-fw-spec.rb

require_relative "../frontend-tools/support"

SPEC = File.expand_path("../../docs/vme-remote.rst", __dir__)
INSTALLED_SPEC = "share/cm2-qemu/vme-remote.rst"

# The number, from 1, of the first line at which two texts differ, or nil
# when they are equal. A text that is the other's beginning differs at the
# line after its end.
def first_differing_line(ours, theirs)
  our_lines = ours.b.lines
  their_lines = theirs.b.lines
  count = [our_lines.size, their_lines.size].max
  index = (0...count).find { |i| our_lines[i] != their_lines[i] }
  index && index + 1
end

check("equal texts have no differing line",
      first_differing_line("a\nb\n", "a\nb\n").nil?)
check("the first differing line is found",
      first_differing_line("a\nb\nc\n", "a\nB\nC\n") == 2)
check("a text that ends early differs at the line after it",
      first_differing_line("a\n", "a\nb\n") == 2)
check("a missing final line feed is a difference",
      first_differing_line("a\nb\n", "a\nb") == 2)

qemu_dir = ENV.fetch("CM2_QEMU", "")
if qemu_dir.empty?
  puts "skip: CM2_QEMU is unset, so the installation's copy of " \
       "vme-remote.rst is not compared"
  finish("test-fw-spec")
end

installed = File.join(qemu_dir, INSTALLED_SPEC)
ours = File.binread(SPEC)
theirs = begin
  File.binread(installed)
rescue SystemCallError => e
  check("the installation holds #{installed}", false, e.message)
  finish("test-fw-spec")
end

line = first_differing_line(ours, theirs)
detail = if line
           "#{SPEC} and #{installed} differ first at line #{line}:\n" \
             "cm2:      #{ours.b.lines[line - 1].inspect}\n" \
             "cm2-qemu: #{theirs.b.lines[line - 1].inspect}"
         end
check("#{installed} equals #{SPEC} byte for byte", line.nil?, detail)

finish("test-fw-spec")

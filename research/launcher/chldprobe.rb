# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# chldprobe.rb: what an ignored SIGCHLD that Ruby inherits does to waiting
# for a child. Run under "fdprobe ignore-chld", so that Ruby starts with
# SIGCHLD ignored, it prints the disposition Ruby reports, whether
# Process.waitpid2 still gets a child's status, and whether resetting
# SIGCHLD to its system default first restores it. Scratch measurement
# for docs/host-measurements.md section 10, for docs/design-frontend.md
# 6.8 (Signals); outside the build and make check.
#
#   FDPROBE ignore-chld RUBY research/launcher/chldprobe.rb
#
# FDPROBE is research/launcher/fdprobe.c built as in that section; RUBY
# the absolute path of the Ruby to measure, which fdprobe execs without a
# PATH search. Prints one line per finding.

def disposition(signal)
  previous = Signal.trap(signal, "SYSTEM_DEFAULT")
  Signal.trap(signal, previous)
  previous.inspect
end

def child_status
  pid = Process.spawn("/usr/bin/true")
  sleep 0.2
  _, status = Process.waitpid2(pid)
  status.inspect
rescue SystemCallError => e
  "#{e.class}: #{e.message}"
end

puts "inherited SIGCHLD: #{disposition('CHLD')}"
puts "waitpid2 with it: #{child_status}"
Signal.trap("CHLD", "SYSTEM_DEFAULT")
puts "after trap(CHLD, SYSTEM_DEFAULT): #{disposition('CHLD')}"
puts "waitpid2 then: #{child_status}"

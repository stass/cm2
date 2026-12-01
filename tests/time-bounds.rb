# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The one scale of the wall-clock bounds in cm2's Ruby tests, which load
# this file with require_relative.
#
# A bound is the time a test gives an event it expects, such as a child's
# exit, a line of output or a file appearing, before it fails the check
# and kills what it waited on. Alone on the host each event comes well
# within its bound, but make check runs one job per CPU beside whatever
# else the host runs, and under heavy load a child can take many times
# as long as alone. time_bound(seconds) scales a bound written for an
# idle host by TIME_SCALE, so that load makes a passing case slower,
# never failed; a hung child is still killed and reported, only later.
#
# The helpers that wait (run_bounded, LauncherProcess#wait, wait_until,
# read_until, run_tool, pump and their kin) take the bound as written
# and scale it themselves; code that waits by its own deadline, select
# or Timeout calls time_bound. Durations a test is about are not bounds
# and are not scaled: a limit given to the code under test whose expiry
# the check observes, a pause the code must outlast, or a window in
# which nothing may happen. A test that checks that something ends
# before a stimulus would have ended it by itself scales the stimulus
# too, so the check still tells the two apart.
#
# TIME_SCALE is 10, enough for a load average near 150 on the 16-core
# primary host, unless CM2_TEST_TIME_SCALE gives another: a number of at
# least 1, so that no bound is tighter than written. An empty value
# counts as unset.
TIME_SCALE = begin
  text = ENV.fetch("CM2_TEST_TIME_SCALE", "")
  scale = text.empty? ? 10 : Float(text, exception: false)
  unless scale&.finite? && scale >= 1
    abort "CM2_TEST_TIME_SCALE must be a number of at least 1, " \
          "not #{text.inspect}"
  end
  scale
end

# The bound of seconds, written for an idle host, on this one; a whole
# number of seconds is an Integer, so messages read "50 s", not "50.0 s".
def time_bound(seconds)
  scaled = seconds * TIME_SCALE
  scaled == scaled.round ? scaled.round : scaled
end

# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The guest clock's rules.
#
# The guest's time of day at virtual time t is B + t, where B, the clock
# base, is whole seconds since 1970 in UTC, which QEMU takes as
# "-rtc base=YYYY-MM-DDTHH:MM:SS,clock=vm". SunOS keeps time in a signed
# 32-bit count, so every guest time stays below 2^31 - 1 s (January
# 2038).
#
# Each disk lineage carries a high-water mark H: an upper bound on every
# time the guest can have written to that disk, so that the next run can
# start at H and the guest's clock never goes backwards. cm2-emu knows no
# clock base; it reports the front end's virtual time t in nanoseconds,
# and the launcher turns those reports into marks:
#
#   1. a blank disk's lineage starts at EPOCH_S; an image is built on
#      such a disk, and its manifest's guest-clock-end records the mark
#      its lineage had reached when it was sealed;
#   2. a batch run, on a fresh overlay of a sealed image, starts at B =
#      the image's guest-clock-end and writes nothing back, so every
#      batch run of an image starts at the same time; a session made on
#      an image starts with H at guest-clock-end;
#   3. a session run starts at B = H; before QEMU starts the launcher
#      writes H = B + A, with the allowance A = ALLOWANCE_S, and at each
#      "time NS" report H = min(B + ceil(NS / 10^9) + A, LIMIT_S);
#   4. a clean end at QEMU's final clock F sets H = B + ceil(F / 10^9) + 1,
#      unless that reaches LIMIT_S, when the end counts as unclean;
#   5. an unclean end leaves H as last written, which leads the last
#      reported time by at least A less one report interval;
#   6. no run starts when B + A reaches LIMIT_S.
#
# Rule 7 (restored snapshots) belongs to runs this launcher does not
# make. Ruby's integers do not overflow, so no sum here can wrap.

module Cm2fe
  module Clock
    # Rule 1: 1995-06-01T12:00:00Z, the clock base of the research runs
    # that installed and booted SunOS 4.1.4 on QEMU's 600MP model. A
    # labelled choice: any time after SunOS 4.1.4's release and before
    # 2038 would do.
    EPOCH_S = 802_008_000

    # Rule 3: how far ahead of the last reported time a running session's
    # mark stays.
    ALLOWANCE_S = 86_400

    # SunOS's largest time: every guest time stays below it.
    LIMIT_S = (1 << 31) - 1

    NS_PER_S = 1_000_000_000

    # A clock base or mark the rules refuse.
    class Refused < StandardError
    end

    # Rule 6: refuse a run whose base leaves less than one allowance
    # before SunOS's limit.
    def self.check_base(base_s)
      return if base_s + ALLOWANCE_S < LIMIT_S

      raise Refused, "the guest clock would start at #{base_s} s, within a " \
                     "day of SunOS's limit of 2^31 - 1 s (January 2038)"
    end

    # Rule 3: the mark a session run writes before QEMU starts.
    def self.starting_mark(base_s)
      base_s + ALLOWANCE_S
    end

    # Rule 3: the mark written at a "time NS" report.
    def self.running_mark(base_s, reached_ns)
      [base_s + ceil_seconds(reached_ns) + ALLOWANCE_S, LIMIT_S].min
    end

    # Rule 4: the mark after a clean end at QEMU's final clock, or nil
    # when that mark would reach SunOS's limit and the end therefore
    # counts as unclean (rule 5).
    def self.clean_mark(base_s, final_ns)
      mark = base_s + ceil_seconds(final_ns) + 1
      mark < LIMIT_S ? mark : nil
    end

    # B as QEMU's -rtc option takes it, in UTC. Time#utc never consults
    # the host's time zone.
    def self.rtc_text(base_s)
      Time.at(base_s).utc.strftime("%Y-%m-%dT%H:%M:%S")
    end

    def self.ceil_seconds(time_ns)
      (time_ns + NS_PER_S - 1) / NS_PER_S
    end
  end
end

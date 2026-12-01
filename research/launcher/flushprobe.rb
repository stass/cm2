# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# flushprobe.rb: what a paired snapshot's copy costs when it flushes the
# staged file durably every N MiB. Copies TOTAL MiB in pieces of 1 MiB,
# hashing each piece with Digest::SHA256 and writing it to a fresh file,
# with F_FULLFSYNC (51 in the macOS SDK's sys/fcntl.h) through IO#fcntl
# after every N MiB and once at the end, for N = 0 (the end only), 256
# and 64; and the cost of an IO.select that does not wait, on one end of
# a socket pair that holds nothing, as the copy makes after each piece.
# Scratch measurement for docs/host-measurements.md section 11, for
# docs/design-snapshot.md 6.3 (The copy and the loop) and 12 and
# docs/design-frontend.md 6.8; outside the build and make check.
#
#   ruby research/launcher/flushprobe.rb SCRATCH [TOTAL_MIB]
#
# SCRATCH is an empty directory with room for TOTAL_MIB plus 256 MiB.
# TOTAL_MIB defaults to 2867, about 2.8 GiB. The source is 256 MiB of
# bytes from Random.new(1), read again from its start as often as the
# copy needs. Prints one line per measurement.

require "digest"
require "socket"

scratch = ARGV.fetch(0) { abort "usage: ruby flushprobe.rb SCRATCH [TOTAL_MIB]" }
total_mib = Integer(ARGV.fetch(1, "2867"))
PIECE = 1 << 20
SOURCE_MIB = 256

def clock
  Process.clock_gettime(Process::CLOCK_MONOTONIC)
end

source = File.join(scratch, "source")
File.open(source, File::CREAT | File::EXCL | File::WRONLY, 0o600) do |out|
  prng = Random.new(1)
  SOURCE_MIB.times { out.write(prng.bytes(PIECE)) }
end

# One copy of total_mib pieces with a durable flush after every
# every_mib pieces (never when 0) and at the end.
def copy(source, scratch, total_mib, every_mib)
  target = File.join(scratch, "target")
  sha = Digest::SHA256.new
  buf = String.new(capacity: PIECE)
  mid = 0.0
  mid_max = 0.0
  mid_count = 0
  start = clock
  File.open(source, File::RDONLY) do |inp|
    File.open(target, File::CREAT | File::EXCL | File::WRONLY, 0o600) do |out|
      total_mib.times do |i|
        inp.rewind if inp.eof?
        inp.read(PIECE, buf)
        sha.update(buf)
        out.write(buf)
        done = i + 1
        next unless every_mib.positive? && (done % every_mib).zero? &&
                    done < total_mib

        out.flush
        t = clock
        out.fcntl(51)
        d = clock - t
        mid += d
        mid_max = d if d > mid_max
        mid_count += 1
      end
      out.flush
      copied = clock
      out.fcntl(51)
      final = clock - copied
      printf("copy of %d MiB, flush every %s: %.3f s in all, of which " \
             "%d flushes during the copy %.3f s (longest %.4f s) and " \
             "the final flush %.4f s\n",
             total_mib, every_mib.zero? ? "end only" : "#{every_mib} MiB",
             clock - start, mid_count, mid, mid_max, final)
    end
  end
  File.unlink(target)
end

[0, 256, 64].each { |every| copy(source, scratch, total_mib, every) }
File.unlink(source)

# The look at the control channel: IO.select with a zero timeout on a
# socket pair's end that holds nothing.
a, _b = UNIXSocket.pair
count = 100_000
start = clock
count.times { IO.select([a], nil, nil, 0) }
printf("IO.select with timeout 0 on an empty socket pair: %.2f us a call " \
       "over %d calls\n", (clock - start) * 1e6 / count, count)

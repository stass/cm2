# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# sndbufprobe.rb: how many bytes the writing end of an AF_UNIX stream
# socket pair takes, without blocking and with nothing reading the other
# end, for each requested SO_SNDBUF and message size.
#
# usage: ruby --disable-gems research/launcher/sndbufprobe.rb
#
# For each requested SO_SNDBUF it makes a fresh pair, sets the option on
# one end, reads it back, and writes messages of 3,096 and 4,144 bytes to
# that end with nonblocking writes, while nothing reads the other end. It
# goes on through partial writes and stops at the first write that would
# block (EAGAIN), or after MAX_WRITES writes. It prints what setsockopt
# returned, the size read back, the bytes the end took, how many writes
# were partial, the bytes taken after the first partial write, and how
# the probe stopped. It reads no file and writes only to standard output.
require "socket"

REQUESTS = [65_536, 1 << 20, 2 << 20, 4 << 20, 8 << 20, 16 << 20].freeze
MESSAGES = [3_096, 4_144].freeze
MAX_WRITES = 1 << 16

Probe = Struct.new(:status, :granted, :taken, :partials, :after_partial,
                   :stopped)

def probe(request, message)
  writer, reader = Socket.pair(:UNIX, :STREAM)
  result = Probe.new("ok", 0, 0, 0, 0, "no EAGAIN in #{MAX_WRITES} writes")
  begin
    writer.setsockopt(Socket::SOL_SOCKET, Socket::SO_SNDBUF, request)
  rescue SystemCallError => e
    result.status = e.class.name
  end
  result.granted = writer.getsockopt(Socket::SOL_SOCKET, Socket::SO_SNDBUF).int
  chunk = "x" * message
  MAX_WRITES.times do
    n = writer.write_nonblock(chunk, exception: false)
    if n == :wait_writable
      result.stopped = "EAGAIN"
      break
    end
    result.after_partial += n if result.partials.positive?
    result.taken += n
    result.partials += 1 if n < message
  end
  result
ensure
  writer&.close
  reader&.close
end

REQUESTS.each do |request|
  MESSAGES.each do |message|
    r = probe(request, message)
    puts format("requested %9d, messages of %5d bytes: setsockopt %s, " \
                "read back %9d, taken %9d, partial writes %d, taken after " \
                "the first partial %d, stopped by %s", request, message,
                r.status, r.granted, r.taken, r.partials, r.after_partial,
                r.stopped)
  end
end

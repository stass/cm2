# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# dirsyncprobe.rb: whether Ruby opens a directory and flushes it with
# F_FULLFSYNC (51 in the macOS SDK's sys/fcntl.h) through IO#fcntl and
# with IO#fsync, as the session file's atomic rewrite needs. Scratch
# measurement for docs/host-measurements.md section 10, for
# docs/design-frontend.md 5.5 (the session file's flush) and 13; outside
# the build and make check.
#
#   ruby research/launcher/dirsyncprobe.rb SCRATCH
#
# SCRATCH is the directory to open and flush. Prints one line per
# finding.

scratch = ARGV.fetch(0) { abort "usage: ruby dirsyncprobe.rb SCRATCH" }

File.open(scratch, File::RDONLY) do |dir|
  printf("directory opened: %p\n", dir.stat.directory?)
  begin
    printf("IO#fcntl(51) on the directory: %p\n", dir.fcntl(51))
  rescue SystemCallError => e
    printf("IO#fcntl(51) on the directory: %s\n", e.class)
  end
  begin
    printf("IO#fsync on the directory: %p\n", dir.fsync)
  rescue SystemCallError => e
    printf("IO#fsync on the directory: %s\n", e.class)
  end
end

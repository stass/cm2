# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# What differs between the launcher's hosts: the durable flush and the
# limit on a Unix socket's path. Everything else in the library is
# portable Ruby.

module Cm2fe
  module Host
    MACOS = RUBY_PLATFORM.include?("darwin")

    # F_FULLFSYNC in macOS's <sys/fcntl.h>. macOS's fsync(2) stops at the
    # drive, whose cache can still lose the data; F_FULLFSYNC flushes the
    # cache too. Ruby reaches it through IO#fcntl, on files and
    # directories alike.
    F_FULLFSYNC = 51

    # The size of sockaddr_un's sun_path: 104 bytes on macOS, 108 on
    # Linux. A path must leave room for its terminating NUL.
    SOCKET_PATH_BYTES = MACOS ? 104 : 108

    # The errors with which F_FULLFSYNC says that the file system does not
    # support it, as some network file systems do not. Only these fall
    # back to fsync(2), so that an I/O error is raised rather than hidden
    # behind an fsync that succeeds after it. Inference: these are the
    # errors a file system gives for a control operation it lacks; which
    # one each file system gives has not been measured. On Linux ENOTSUP
    # and EOPNOTSUPP are one error, which the list then names twice.
    FULLFSYNC_UNSUPPORTED = [Errno::ENOTSUP, Errno::EOPNOTSUPP, Errno::ENOTTY,
                             Errno::EINVAL].freeze

    # Flush io's data, or a directory's entries, through the drive's
    # cache: first the bytes still in Ruby's own buffer, which neither
    # fsync(2) nor F_FULLFSYNC can see, then the system's. On macOS, a
    # file system without F_FULLFSYNC gets fsync(2), which reaches the
    # drive but not through its cache. Raises SystemCallError. Tests pass
    # macos: to exercise both ways of flushing on one host.
    def self.flush_durable(io, macos: MACOS)
      io.flush
      return io.fsync unless macos

      begin
        io.fcntl(F_FULLFSYNC)
      rescue *FULLFSYNC_UNSUPPORTED
        io.fsync
      end
    end

    # Whether path fits sun_path with its NUL.
    def self.socket_path_fits?(path)
      path.bytesize < SOCKET_PATH_BYTES
    end
  end
end

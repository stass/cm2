# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The launcher's file funnels: the one place the library opens a path.
#
# Every file the launcher reads (the launcher configuration, a session's
# file, lock and disk, the QEMU binary and the firmware it hashes, the
# exchange disk, the logs it quotes) is opened by open_input, without
# blocking and without taking a controlling terminal, and refused on the
# open descriptor unless it is a regular file within the caller's size
# limit. A FIFO without a writer therefore cannot hang the launcher, and
# a device or a directory in a file's place is refused before a byte is
# read.
#
# Every file the launcher creates (a session's lock, the run's logs, a
# session or result file before it takes its name) is created by
# create_exclusive, which never opens an existing file and never follows
# a symbolic link. publish writes a whole file under a temporary name and
# then gives it its name, so a reader sees all of it or none of it.
# open_append opens a log a host tool's diagnostics are appended to,
# creating it if it is missing, never through a symbolic link, and
# refuses anything but a regular file.
#
# A test parses every other file of the library and fails if it opens a
# path any other way.

require "digest"
require "securerandom"
require_relative "host"
require_relative "shown"

module Cm2fe
  module Files
    # A file the funnel will not read or append to. The message names
    # the path, escaped, and the rule. open_error is the SystemCallError
    # of a failed open, such as Errno::ENOENT for a missing file, and nil
    # when the file opened and a check on it refused it. Its own message
    # holds the path unescaped, so a caller tests its class and prints
    # it, if at all, only through Cm2fe.error_text.
    class Refused < StandardError
      attr_reader :open_error

      def initialize(message = nil, open_error: nil)
        @open_error = open_error
        super(message)
      end
    end

    # publish failed at step, one of "create", "write", "flush", "chmod",
    # "rename", "link" and "flush the directory", on path.
    class WriteFailed < StandardError
      attr_reader :step, :path

      def initialize(step, path, error)
        @step = step
        @path = path
        super("#{step} #{Cm2fe.shown_path(path)}: " \
              "#{Cm2fe.error_text(error)}")
      end
    end

    # The mode of every file the launcher creates: the user's alone.
    FILE_MODE = 0o600

    # The bytes hashed between two checks for an interrupting signal.
    HASH_PIECE_BYTES = 1 << 20

    # The longest prefix of a file sha256_input hands back: the part of
    # a disk image the image-header check reads.
    HEAD_BYTES = 104

    # Open path to read and yield the open file and its File::Stat, then
    # close it, also when the block raises. The open takes O_NONBLOCK, so
    # it returns at once for a FIFO without a writer, and O_NOCTTY, so a
    # terminal never becomes the launcher's controlling terminal; with
    # nofollow, a symbolic link is refused. The stat is that of the open
    # descriptor, so the file checked is the file read. Reads of a
    # regular file ignore O_NONBLOCK. Without a block, return the open
    # file and its stat instead, for a caller that keeps the file open
    # past its check, as cm2-launcher session-import keeps a chain's files for
    # qemu-img; that caller closes it. Raises Refused, with nothing left
    # open.
    def self.open_input(path, max_bytes:, nofollow: false)
      flags = File::RDONLY | File::NONBLOCK | File::NOCTTY
      flags |= File::NOFOLLOW if nofollow
      begin
        file = File.open(path, flags)
      rescue SystemCallError => e
        raise Refused.new("#{Cm2fe.shown_path(path)}: cannot open: " \
                          "#{Cm2fe.error_text(e)}", open_error: e)
      end

      begin
        stat = checked_input(file, path, max_bytes)
      rescue StandardError
        file.close
        raise
      end
      return [file, stat] unless block_given?

      begin
        yield file, stat
      ensure
        file.close
      end
    end

    # The stat of file, opened from path, once it is a regular file of at
    # most max_bytes. Raises Refused.
    def self.checked_input(file, path, max_bytes)
      file.binmode
      stat = file.stat
      unless stat.file?
        raise Refused, "#{Cm2fe.shown_path(path)}: not a regular file"
      end
      if stat.size > max_bytes
        raise Refused, "#{Cm2fe.shown_path(path)}: #{stat.size} bytes, " \
                       "more than the #{max_bytes}-byte limit"
      end
      stat
    end
    private_class_method :checked_input

    # The whole of a file of at most max_bytes, as binary. The read stops
    # one byte past the limit, so a file that grew after its size was
    # checked is refused, never read whole into memory.
    def self.read_input(path, max_bytes:)
      open_input(path, max_bytes: max_bytes) do |file, _stat|
        text = file.read(max_bytes + 1) || "".b
        refuse_growth(path, max_bytes) if text.bytesize > max_bytes
        text
      end
    end

    # Hash a file through the funnel (sha256_open). Returns the SHA-256
    # in lowercase hex, the file's first HEAD_BYTES bytes and the
    # File::Stat of the open descriptor hashed, for the file's size,
    # owner and mode.
    def self.sha256_input(path, max_bytes:, interrupt: -> {})
      open_input(path, max_bytes: max_bytes) do |file, stat|
        [*sha256_open(file, path, max_bytes: max_bytes, interrupt: interrupt),
         stat]
      end
    end

    # Hash file, which open_input opened from path within max_bytes, from
    # its start to its end in pieces of HASH_PIECE_BYTES, calling
    # interrupt after each piece so that a signal can end a long hash.
    # The bytes hashed are counted, so a file that grew past max_bytes
    # after its size was checked is refused. Returns the SHA-256 in
    # lowercase hex and the file's first HEAD_BYTES bytes (fewer for a
    # shorter file), taken from the bytes hashed. With copy_to, an IO
    # open for writing, each piece is also written to it, so that a copy
    # holds exactly the bytes hashed. Raises Refused, and SystemCallError
    # for a failed write.
    def self.sha256_open(file, path, max_bytes:, interrupt:, copy_to: nil)
      digest = Digest::SHA256.new
      head = "".b
      hashed_bytes = 0
      while (piece = file.read(HASH_PIECE_BYTES))
        hashed_bytes += piece.bytesize
        refuse_growth(path, max_bytes) if hashed_bytes > max_bytes
        if head.bytesize < HEAD_BYTES
          head << piece.byteslice(0, HEAD_BYTES - head.bytesize)
        end
        digest.update(piece)
        copy_to&.write(piece)
        interrupt.call
      end
      [digest.hexdigest, head]
    end

    def self.refuse_growth(path, max_bytes)
      raise Refused, "#{Cm2fe.shown_path(path)}: grew past the " \
                     "#{max_bytes}-byte limit while it was read"
    end
    private_class_method :refuse_growth

    # The last count lines of a log file, from the tail_bytes that ended
    # it when it was opened, read no further however it grows, each
    # escaped for a diagnostic; an empty list when the file
    # cannot be read, since a missing log is no reason to fail what
    # quotes it.
    def self.tail_lines(path, count: 5, tail_bytes: 4096)
      open_input(path, max_bytes: 1 << 40) do |file, stat|
        file.seek([stat.size - tail_bytes, 0].max)
        text = file.read(tail_bytes) || "".b
        text.split("\n").last(count).map { |line| Cm2fe.shown(line) }
      end
    rescue Refused
      []
    end

    # Create path, which must not exist, with mode (0600 by default),
    # never through a symbolic link, open for writing, or with access
    # File::RDWR for reading too. With a block, yield the file and close
    # it, also when the block raises; without one, return it open.
    # Raises SystemCallError.
    def self.create_exclusive(path, mode: FILE_MODE, access: File::WRONLY,
                              &block)
      flags = File::CREAT | File::EXCL | File::NOFOLLOW | File::BINARY |
              access
      File.open(path, flags, mode, &block)
    end

    # Open path to append to, as a log is, creating it with mode (0600 by
    # default) when it does not exist, never through a symbolic link. The
    # open takes O_NONBLOCK, so it fails at once for a FIFO without a
    # reader, and O_NOCTTY; anything but a regular file is refused on the
    # open descriptor before a byte is written. Writes to a regular file
    # ignore O_NONBLOCK, so a child given the file as its standard error
    # writes as it would to any file. With a block, yield the file and
    # close it, also when the block raises; without one, return it open.
    # Raises Refused, with nothing left open.
    def self.open_append(path, mode: FILE_MODE)
      flags = File::WRONLY | File::APPEND | File::CREAT | File::NOFOLLOW |
              File::NONBLOCK | File::NOCTTY | File::BINARY
      begin
        file = File.open(path, flags, mode)
      rescue SystemCallError => e
        raise Refused.new("#{Cm2fe.shown_path(path)}: cannot open: " \
                          "#{Cm2fe.error_text(e)}", open_error: e)
      end
      begin
        unless file.stat.file?
          raise Refused, "#{Cm2fe.shown_path(path)}: not a regular file"
        end
      rescue StandardError
        file.close
        raise
      end
      return file unless block_given?

      begin
        yield file
      ensure
        file.close
      end
    end

    # Write text as the file name in dir: under a temporary name in dir,
    # created by create_exclusive with mode (0600 by default), written,
    # flushed through the drive's cache and set to mode exactly, which the
    # umask may have narrowed at the create; then interrupt is called, the
    # last chance for a signal that came during the flush to stop the
    # publication; then the file is given its name; then the directory
    # flushed. With replace the file takes its name by rename(2), over
    # any file of that name, a symbolic link included; without, by
    # link(2), which fails if the name exists, and the temporary name is
    # removed. A failure before the file has its name, interrupt's
    # included, removes the temporary file and leaves dir as it was; only
    # a failed flush of the directory leaves the file in place. Raises
    # WriteFailed naming the step, or what interrupt raises.
    def self.publish(dir, name, text, replace:, mode: FILE_MODE,
                     interrupt: -> {})
      final = File.join(dir, name)
      temporary = File.join(dir, ".#{name}.#{SecureRandom.alphanumeric(8)}")
      write_temporary(temporary, text, mode)
      begin
        interrupt.call
      rescue StandardError
        remove_quietly(temporary)
        raise
      end
      give_name(temporary, final, replace)
      begin
        flush_directory(dir)
      rescue SystemCallError => e
        raise WriteFailed.new("flush the directory", dir, e)
      end
    end

    def self.write_temporary(temporary, text, mode)
      step = "create"
      create_exclusive(temporary, mode: mode) do |file|
        step = "write"
        file.write(text)
        step = "flush"
        Host.flush_durable(file)
        step = "chmod"
        file.chmod(mode)
      end
    rescue SystemCallError => e
      remove_quietly(temporary) unless step == "create"
      raise WriteFailed.new(step, temporary, e)
    end
    private_class_method :write_temporary

    def self.give_name(temporary, final, replace)
      if replace
        File.rename(temporary, final)
      else
        File.link(temporary, final)
        remove_quietly(temporary)
      end
    rescue SystemCallError => e
      remove_quietly(temporary)
      raise WriteFailed.new(replace ? "rename" : "link", final, e)
    end
    private_class_method :give_name

    # Remove one of publish's temporary files. A failure leaves a stray
    # dot-file and changes nothing else, so it is no error.
    def self.remove_quietly(path)
      File.unlink(path)
    rescue SystemCallError
      nil
    end
    private_class_method :remove_quietly

    # Flush a file another program wrote, such as a disk qemu-img made,
    # through the drive's cache, opening it through the input funnel
    # without following a symbolic link. Raises Refused or
    # SystemCallError.
    def self.flush_file(path, max_bytes:)
      open_input(path, max_bytes: max_bytes, nofollow: true) do |file, _stat|
        Host.flush_durable(file)
      end
    end

    # Flush directory path's entries to the drive, as a rename into it
    # needs to be durable. Raises SystemCallError.
    def self.flush_directory(path)
      File.open(path, File::RDONLY | File::NOFOLLOW) do |directory|
        Host.flush_durable(directory)
      end
    end
  end
end

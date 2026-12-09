# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Session directories: a guest disk's life across runs.
#
# A session directory is private to the user (mode 0700) and holds three
# files, each mode 0600:
#
# - "session", which records the session's image and its clock lineage
#   (format below);
# - "disk.qcow2", the guest's disk;
# - "lock", which a run holds with flock(2). The lock belongs to the
#   open file, so it lasts while the launcher, or the QEMU that inherits
#   the descriptor, lives: a launcher that dies leaves the lock to its
#   QEMU, and no second run can start a guest on a disk a QEMU still
#   writes.
#
# The session file is ASCII text with LF line endings, at most
# FILE_MAX_BYTES, holding no control byte. Its first line is
# "cm2-session 1"; each further line is a key, one space and a value,
# every key of KEYS exactly once and in that order:
#
#   image-dir     the image directory's absolute path, or "none" for a
#                 disk with no image under it; the one value that can
#                 hold a byte above 0x7e, since it keeps the host's bytes
#   image-sha256  the image's SHA-256 in lowercase hex, or "none" exactly
#                 when image-dir is
#   clock         the high-water mark H, decimal seconds since 1970
#   state         "running" from the start of a run until its clean end,
#                 "clean" otherwise
#
# The file is untrusted input, parsed with every byte checked; a failure
# names the line and the rule. The launcher rewrites it atomically
# (Files.publish), so a reader sees the old file or the new one, never a
# mixture.

require "fileutils"
require "securerandom"
require_relative "files"
require_relative "image"
require_relative "shown"

module Cm2fe
  module Session
    FILE_MAX_BYTES = 4096
    FILE_NAME = "session"
    DISK_NAME = "disk.qcow2"
    LOCK_NAME = "lock"

    # A session being created is made under this prefix and six random
    # characters, beside its final name, and takes that name only once it
    # is complete. A launcher killed before then leaves such a directory,
    # which holds no session.
    TEMPORARY_PREFIX = ".cm2-session."
    TEMPORARY_RANDOM_CHARACTERS = 6
    TEMPORARY_ATTEMPTS = 100

    VERSION_LINE = "cm2-session 1"
    KEYS = %w[image-dir image-sha256 clock state].freeze
    STATES = %w[running clean].freeze
    PRIVATE_MODE = 0o700
    FILE_MODE = Files::FILE_MODE

    # A session the launcher will not use: a malformed file, a directory
    # that is not private, a missing lock. The message names the rule.
    class Refused < StandardError
    end

    # Another process holds the session's lock.
    class Busy < Refused
    end

    # A rewrite of the session file failed at step, one of "create",
    # "write", "flush", "chmod", "rename" and "flush the directory".
    class WriteFailed < StandardError
      attr_reader :step, :path

      def initialize(failure)
        @step = failure.step
        @path = failure.path
        super("cannot rewrite the session file: #{failure.message}")
      end
    end

    # Undo could not remove a created session: step is "reserve a
    # temporary name", "rename" or "remove", and path what it acted on.
    # The session stays as the failed step left it, under its name when
    # the rename failed.
    class RemoveFailed < StandardError
      def initialize(step, path, error)
        super("cannot remove the unfinished session: #{step} " \
              "#{Cm2fe.shown_path(path)}: #{Cm2fe.error_text(error)}")
      end
    end

    # The session file's contents. image_dir and image_sha256 are nil for
    # "none".
    Record = Struct.new(:image_dir, :image_sha256, :clock_s, :state,
                        keyword_init: true)

    # A session open for a run or an import, which owns it through this
    # object: every change made to the session goes through it, and it
    # alone closes the lock, last. It knows the session's directory, its
    # lock, its file as last read or written and the file as found, and
    # its stage, which decides what undo does:
    #
    #   :found      an existing session whose file is as found; undo does
    #               nothing
    #   :rewritten  an existing session whose file a rewrite has begun to
    #               replace; undo puts back the file as found
    #   :unnamed    a created session, under its temporary name; undo
    #               removes it
    #   :named      a created session that has taken its final name; undo
    #               renames it away and removes it
    #
    # cm2-launcher run asks a session run's handle, as it asks a batch run's
    # Run::BatchOverlay, which has the same methods, for everything that
    # differs between the two: the clock base, the disk QEMU writes and
    # the one step 6 makes, the lock QEMU inherits, the clock marks, and
    # undo and release.
    class Handle
      attr_reader :dir, :record

      # Open a handle on the session in dir, locked by lock, its file
      # holding record: an existing session (:found), or one just created
      # under a temporary name (:unnamed), which takes the name final_dir
      # in take_name.
      def initialize(dir:, final_dir:, lock:, record:, stage:)
        unless %i[found unnamed].include?(stage)
          raise ArgumentError, "a session handle starts found or unnamed, " \
                               "not #{stage}"
        end

        @dir = dir
        @final_dir = final_dir
        @lock = lock
        @record = record
        @found_record = record
        @stage = stage
      end

      def created?
        %i[unnamed named].include?(@stage)
      end

      # The lock's open file, lent for a child's descriptor map so the
      # child inherits the lock; the caller never closes it, since only
      # release does.
      def lock_for_child
        @lock
      end

      # The clock base of a run that starts now: the session's mark
      # (rule 3).
      def clock_base
        @record.clock_s
      end

      # The disk QEMU writes, by the session's final path, which it has
      # by the time QEMU opens it. The run directory does not enter: only
      # a batch run's overlay lives there.
      def disk_path(_run_dir)
        File.join(@final_dir, DISK_NAME)
      end

      # Where step 6 makes the disk of a session being created, in its
      # temporary directory; nil for an existing session, whose disk
      # exists.
      def new_disk_path(_run_dir)
        @stage == :unnamed ? File.join(@dir, DISK_NAME) : nil
      end

      # Make the disk step 6 made at path the user's alone, mode 0600,
      # whatever mode qemu-img gave it, and flush it through the drive's
      # cache, before the session file that names it is written. Raises
      # SystemCallError or Files::Refused.
      def finish_new_disk(path)
        File.chmod(FILE_MODE, path)
        Files.flush_file(path, max_bytes: Image::DISK_MAX_BYTES)
      end

      # A session keeps its guest clock's lineage in its file.
      def keeps_clock?
        true
      end

      # Rewrite the session file with its mark set to clock_s and its
      # state to state, by default the state it has (rewrite).
      def rewrite_clock(clock_s, state: @record.state)
        record = @record.dup
        record.clock_s = clock_s
        record.state = state
        rewrite(record)
      end

      # Rewrite the session file with record, atomically. An existing
      # session counts as rewritten before the write is tried, so undo
      # puts back the file as found whichever step of the write failed.
      # Raises WriteFailed.
      def rewrite(record)
        @stage = :rewritten if @stage == :found
        Session.write(@dir, record)
        @record = record
      end

      # Give a session created under a temporary name its final name, and
      # flush the directory that holds it, so the name survives a crash; a
      # session that has its name keeps it. The rename fails if a
      # directory that is not empty has appeared there. A flush that fails
      # leaves the session named, and undo then removes it. Raises
      # SystemCallError.
      def take_name
        return unless @stage == :unnamed

        File.rename(@dir, @final_dir)
        @dir = @final_dir
        @stage = :named
        Files.flush_directory(File.dirname(@final_dir))
      end

      # Leave the session as it was found, with the lock still held: a
      # created session is removed, and an existing one that has been
      # rewritten gets back the file as found. Raises WriteFailed when
      # that file cannot be put back, RemoveFailed when the session cannot
      # be removed.
      def undo
        case @stage
        when :unnamed, :named
          remove
        when :rewritten
          Session.write(@dir, @found_record)
          @record = @found_record
        end
      end

      # Close the lock: the last thing done to the session.
      def release
        @lock.close unless @lock.closed?
      end

      private

      # A created session that has taken its name is first renamed to a
      # fresh temporary name, so that no run can open it by its name
      # while it goes; then it is removed. The lock is held throughout.
      # Each step that fails raises, and a session whose rename failed
      # stays whole under its name: it is never removed by that name.
      def remove
        rename_away if @stage == :named
        begin
          FileUtils.rm_r(@dir)
        rescue SystemCallError => e
          raise RemoveFailed.new("remove", @dir, e)
        end
      end

      # Rename the named session onto an empty directory reserved under a
      # fresh temporary name, which makes it unnamed again.
      def rename_away
        parent = File.dirname(@dir)
        begin
          reserved = Session.make_temporary_directory(parent)
        rescue SystemCallError => e
          raise RemoveFailed.new("reserve a temporary name", parent, e)
        end
        begin
          File.rename(@dir, reserved)
        rescue SystemCallError => e
          Session.remove_empty_directory(reserved)
          raise RemoveFailed.new("rename", @dir, e)
        end
        @dir = reserved
        @stage = :unnamed
      end
    end

    # The first record of a session with no image under its disk, with
    # its clock at clock_s: the front-end epoch for a blank disk (rule 1).
    def self.record_without_image(clock_s)
      Record.new(image_dir: nil, image_sha256: nil, clock_s: clock_s,
                 state: "clean")
    end

    # The first record of a session whose disk is an overlay on the image
    # whose SHA-256 is image_sha256, in the image directory image_dir, an
    # absolute path; its clock starts at clock_s, the image's
    # guest-clock-end. Raises Refused for a path the session file cannot
    # hold: one with a control byte.
    def self.record_on_image(image_dir, image_sha256, clock_s)
      if image_dir.b.match?(/[\x00-\x1f\x7f]/n)
        raise Refused, "image directory #{Cm2fe.shown_path(image_dir)} " \
                       "holds a control byte, which a session file cannot " \
                       "hold"
      end

      Record.new(image_dir: image_dir, image_sha256: image_sha256,
                 clock_s: clock_s, state: "clean")
    end

    # text as a Record, or Refused naming the line and the rule.
    def self.parse(text)
      text = text.b
      if text.bytesize > FILE_MAX_BYTES
        raise Refused, "session file is more than #{FILE_MAX_BYTES} bytes"
      end

      control = text.each_byte.find_index do |byte|
        (byte < 0x20 && byte != 0x0a) || byte == 0x7f
      end
      if control
        raise Refused, Kernel.format("session file holds the control " \
                                     "byte 0x%02x", text.getbyte(control))
      end
      unless text.end_with?("\n")
        raise Refused, "session file does not end with a line feed"
      end

      lines = text.split("\n", -1)
      lines.pop
      unless lines.first == VERSION_LINE
        raise Refused, "session file line 1 is not \"#{VERSION_LINE}\""
      end
      unless lines.size == KEYS.size + 1
        raise Refused, "session file has #{lines.size} lines, " \
                       "not #{KEYS.size + 1}"
      end

      values = KEYS.each_with_index.to_h do |key, index|
        found_key, value = lines[index + 1].split(/ /, 2)
        unless found_key == key && value
          raise Refused, "session file line #{index + 2} is not " \
                         "\"#{key} VALUE\""
        end
        [key, value]
      end
      record_from(values)
    end

    def self.record_from(values)
      image_dir = values["image-dir"]
      image_sha256 = values["image-sha256"]
      unless image_dir == "none" || image_dir.start_with?("/")
        raise Refused, "session file image-dir is neither \"none\" nor " \
                       "an absolute path"
      end
      unless image_sha256 == "none" ||
             image_sha256.match?(/\A[0-9a-f]{64}\z/)
        raise Refused, "session file image-sha256 is neither \"none\" " \
                       "nor 64 lowercase hex digits"
      end
      if (image_dir == "none") != (image_sha256 == "none")
        raise Refused, "session file image-sha256 must be \"none\" " \
                       "exactly when image-dir is"
      end

      clock = values["clock"]
      unless clock.match?(/\A(?:0|[1-9][0-9]{0,18})\z/) &&
             Integer(clock, 10) < (1 << 63)
        raise Refused, "session file clock is not a decimal number " \
                       "below 2^63"
      end
      state = values["state"]
      unless STATES.include?(state)
        raise Refused, "session file state is neither running nor clean"
      end

      Record.new(image_dir: image_dir == "none" ? nil : image_dir,
                 image_sha256: image_sha256 == "none" ? nil : image_sha256,
                 clock_s: Integer(clock, 10), state: state)
    end
    private_class_method :record_from

    # record as the session file's text, checked by parsing it back.
    # Raises ArgumentError for a record the format cannot hold, which
    # would be a launcher bug.
    def self.text(record)
      text = +"#{VERSION_LINE}\n"
      text << "image-dir #{record.image_dir || 'none'}\n"
      text << "image-sha256 #{record.image_sha256 || 'none'}\n"
      text << "clock #{record.clock_s}\n"
      text << "state #{record.state}\n"
      parse(text)
      text.b
    rescue Refused => e
      raise ArgumentError, "a session record the format cannot hold: " \
                           "#{e.message}"
    end

    # Raise Refused unless path is a directory of the user's own, mode
    # 0700, and not a symbolic link, as lstat sees it.
    def self.check_private_directory(path, what)
      stat = File.lstat(path)
      shown = "#{what} #{Cm2fe.shown_path(path)}"
      raise Refused, "#{shown} is a symbolic link" if stat.symlink?
      raise Refused, "#{shown} is not a directory" unless stat.directory?
      unless stat.uid == Process.euid
        raise Refused, "#{shown} is not owned by you"
      end
      unless (stat.mode & 0o7777) == PRIVATE_MODE
        raise Refused, Kernel.format("%s has mode %04o, not 0700", shown,
                                     stat.mode & 0o7777)
      end
    rescue SystemCallError => e
      raise Refused, "#{what} #{Cm2fe.shown_path(path)}: " \
                     "#{Cm2fe.error_text(e)}"
    end

    # Open the existing session at dir for a run: check that the
    # directory is private, take its lock without waiting, and read its
    # file. The lock file must exist, since only creating the session
    # makes it, so a missing one means a damaged session. Raises Busy
    # when another process holds the lock, Refused otherwise; nothing
    # stays open then.
    def self.open(dir)
      check_private_directory(dir, "session")
      lock = take_existing_lock(File.join(dir, LOCK_NAME))
      begin
        text = Files.read_input(File.join(dir, FILE_NAME),
                                max_bytes: FILE_MAX_BYTES)
        record = parse(text)
      rescue Files::Refused, Refused => e
        lock.close
        raise Refused, e.message
      end
      Handle.new(dir: dir, final_dir: dir, lock: lock, record: record,
                 stage: :found)
    end

    # Create the session final_dir under a temporary name beside it,
    # locked (see create_temporary), to hold record once it is written;
    # it takes its final name through Handle#take_name. Raises
    # SystemCallError.
    def self.create(final_dir, record)
      dir, lock = create_temporary(File.dirname(final_dir))
      Handle.new(dir: dir, final_dir: final_dir, lock: lock, record: record,
                 stage: :unnamed)
    end

    # The lock of an existing session, opened through the input funnel
    # without following a symbolic link: a link would make two names one
    # lock, or the lock another file. The funnel closes its file when its
    # block ends, so the block keeps a duplicate descriptor: the lock
    # belongs to the open file, which the duplicate shares, so the lock
    # taken on it outlives the funnel's close. The duplicate is closed on
    # every way out but success.
    def self.take_existing_lock(path)
      if File.symlink?(path)
        raise Refused, "session lock #{Cm2fe.shown_path(path)} is a " \
                       "symbolic link"
      end
      lock = Files.open_input(path, max_bytes: FILE_MAX_BYTES,
                                    nofollow: true) do |file, _|
        file.dup
      end
      begin
        taken = lock.flock(File::LOCK_EX | File::LOCK_NB)
      rescue SystemCallError => e
        lock.close
        raise Refused, "session lock #{Cm2fe.shown_path(path)}: " \
                       "#{Cm2fe.error_text(e)}"
      end
      unless taken
        lock.close
        raise Busy, "session is in use: another run, or a QEMU left by a " \
                    "launcher that died, holds #{Cm2fe.shown_path(path)}"
      end
      lock
    rescue Files::Refused => e
      raise Refused, "session lock: #{e.message}"
    end
    private_class_method :take_existing_lock

    # Make a session's directory in parent under a temporary name,
    # TEMPORARY_PREFIX and six random characters, mode 0700, with its
    # lock file created and locked before anything else is made there; no
    # other run can open the file before then, since only this one knows
    # the directory's name. Returns [directory, lock]. Raises
    # SystemCallError; nothing is left then.
    def self.create_temporary(parent)
      dir = make_temporary_directory(parent)
      begin
        lock = Files.create_exclusive(File.join(dir, LOCK_NAME),
                                      access: File::RDWR)
        # Nobody else knows the directory yet, so the lock is free.
        unless lock.flock(File::LOCK_EX | File::LOCK_NB)
          raise Errno::EAGAIN, "flock"
        end

        [dir, lock]
      rescue StandardError
        lock&.close
        FileUtils.rm_rf(dir)
        raise
      end
    end

    # An empty private directory in parent under a fresh temporary name.
    # mkdir(2) creates the directory or fails, so a name another process
    # took is never shared; a taken name draws another. Raises
    # SystemCallError.
    def self.make_temporary_directory(parent)
      attempts = 0
      begin
        random = SecureRandom.alphanumeric(TEMPORARY_RANDOM_CHARACTERS)
        dir = File.join(parent, "#{TEMPORARY_PREFIX}#{random}")
        Dir.mkdir(dir, PRIVATE_MODE)
      rescue Errno::EEXIST
        attempts += 1
        retry if attempts < TEMPORARY_ATTEMPTS
        raise
      end
      # mkdir applies the umask; the session is the user's alone.
      File.chmod(PRIVATE_MODE, dir)
      dir
    end

    # Remove an empty temporary directory that make_temporary_directory
    # made and nothing used. A failure leaves a stray directory under
    # TEMPORARY_PREFIX, which holds no session, so it is no error.
    def self.remove_empty_directory(dir)
      Dir.rmdir(dir)
    rescue SystemCallError
      nil
    end

    # Replace dir's session file with record atomically: Files.publish
    # writes it under a temporary name, flushes it, renames it over the
    # session file and flushes the directory. Before the rename a failure
    # leaves the session file as it was; a failed flush of the directory
    # leaves the new file in place. Raises WriteFailed naming the step.
    def self.write(dir, record)
      Files.publish(dir, FILE_NAME, text(record), replace: true)
    rescue Files::WriteFailed => e
      raise WriteFailed, e
    end
  end
end

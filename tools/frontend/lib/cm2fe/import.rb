# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# cm2-launcher session-import: make a session whose disk is a standalone
# copy of a qcow2 disk the user already has, such as a SunOS installation made
# before the launcher existed (design-frontend.md section 7.1).
#
# The source is untrusted: a qcow2 header can name other files, a
# backing file and an external data file, which qemu-img would open by
# those names and copy into the session's disk. The import follows a
# backing chain, but qemu-img opens only files the launcher resolved and
# checked:
#
# - Before the copy, the launcher walks the source's backing chain
#   (chain.rb), opening each file through the input funnel and checking
#   its header. Every level is qcow2, names no external data file and
#   only a plain local path as its backing file, and the chain neither
#   loops nor runs past 16 images. The import prints every file it will
#   read.
# - qemu-img gets the chain as one JSON name the launcher builds, a qcow2
#   node per file, the last node's backing null, each file named
#   /dev/fd/N, the descriptor of the file the walk checked, which
#   qemu-img inherits. It resolves no name a header holds, and a path
#   replaced after the walk cannot change what it reads.
#
# This holds unless the same user rewrites a file of the chain while the
# import runs: a header rewritten after its check to name an external
# data file would have that file opened, by its name (design section
# 10.6).
#
# The copy is made with "qemu-img convert", which only reads its source;
# it passes the session disk's header check (Image.check_header) and is
# flushed through the drive's cache before the session file is written,
# and the directory that holds the session is flushed once the session
# has its name, so a crash leaves no named session without its disk. The
# guest clock: the files on an imported disk
# were written at times the launcher cannot know, so the caller names the
# session's first mark, which must be later than every time the disk's
# guests wrote.
#
# The session is made under a temporary name beside its final one, with
# its lock taken first (Session.create), and takes its name only once
# its disk and file are complete, so a failed or interrupted import
# leaves nothing in the session's place. A signal that ends the import
# is acted on at every step until the session takes its name.

require_relative "chain"
require_relative "child"
require_relative "clock"
require_relative "files"
require_relative "image"
require_relative "session"
require_relative "shown"
require_relative "vector"

module Cm2fe
  # cm2-launcher session-import's arguments, as the command parsed them.
  ImportRequest = Struct.new(:session_dir, :qemu_dir, :disk, :clock_s,
                             keyword_init: true)

  class SessionImport
    # The import cannot go on; the message says why.
    class Failed < StandardError
    end

    # The refusals and failures the steps raise for input or a host the
    # import cannot use. Anything else that escapes a step is a launcher
    # bug.
    REFUSALS = [Failed, Interrupted, Vector::Refused, Clock::Refused,
                Files::Refused, Chain::Refused, Session::WriteFailed].freeze

    def initialize(request, env:, err: $stderr)
      @request = request
      @env = env
      @err = err
      @stderr_lost = false
    end

    # Import, and return the exit status. A refusal names its rule; any
    # other error is reported as a launcher error, escaped, as
    # cm2-launcher run reports one.
    def main
      @signals = Signals.new
      import
      0
    rescue *REFUSALS => e
      say "session-import: #{e.message}"
      1
    rescue StandardError => e
      say Cm2fe.launcher_error(e)
      1
    end

    private

    def import
      session_dir = File.expand_path(@request.session_dir)
      if File.exist?(session_dir) || File.symlink?(session_dir)
        raise Failed, "#{Cm2fe.shown_path(session_dir)} already exists"
      end

      check_clock(@request.clock_s)
      installation = locate_installation
      Chain.walk(@request.disk) do |chain|
        announce(chain)
        make_session(session_dir) do |session|
          disk = File.join(session.dir, Session::DISK_NAME)
          copy(installation.qemu_img, chain, disk)
          File.chmod(Session::FILE_MODE, disk)
          check_header(disk, "the copy")
          flush_copy(disk)
          @signals.check_ending!
          session.rewrite(session.record)
          @signals.check_ending!
          name_session(session, session_dir)
        end
      end
    end

    # Create the session under a temporary name and yield its handle; a
    # failure or a signal before the block returns removes it, with its
    # lock held until then, and the lock is closed last either way. An
    # undo that fails is reported, and the failure that made it is the
    # one raised.
    def make_session(session_dir)
      session = Session.create(session_dir,
                               Session.record_without_image(@request.clock_s))
    rescue SystemCallError => e
      raise Failed, "cannot create session " \
                    "#{Cm2fe.shown_path(session_dir)}: #{Cm2fe.error_text(e)}"
    else
      begin
        yield session
      rescue StandardError
        begin
          session.undo
        rescue Session::RemoveFailed => e
          say "session-import: #{e.message}"
        end
        raise
      ensure
        session.release
      end
    end

    # The rename fails, and so refuses the import, if a directory that
    # is not empty has appeared in the session's place meanwhile; then
    # the parent directory is flushed, so the name is durable.
    def name_session(session, session_dir)
      session.take_name
    rescue SystemCallError => e
      raise Failed, "cannot name the session " \
                    "#{Cm2fe.shown_path(session_dir)}: #{Cm2fe.error_text(e)}"
    end

    # The mark must lie at or after the front-end epoch, the earliest
    # time any guest of the launcher's lineage can have written, and pass
    # the 2038 rule as a run's base must.
    def check_clock(clock_s)
      if clock_s < Clock::EPOCH_S
        raise Failed, "the clock #{clock_s} is before the front-end " \
                      "epoch, #{Clock::EPOCH_S} " \
                      "(#{Clock.rtc_text(Clock::EPOCH_S)}Z)"
      end
      Clock.check_base(clock_s)
    end

    def locate_installation
      dir = @request.qemu_dir || @env["CM2_QEMU"]
      if dir.nil? || dir.empty?
        raise Failed, "no cm2-qemu installation: give -q or set CM2_QEMU"
      end

      Vector.locate_installation(dir)
    end

    # Every file the copy will read, before it reads them.
    def announce(chain)
      source, *backing = chain
      say "session-import reads #{Cm2fe.shown_path(source.path)}"
      backing.each do |link|
        say "  backed by #{Cm2fe.shown_path(link.path)}"
      end
    end

    # qemu-img gets the chain as the JSON name Chain.qemu_name builds and
    # the walk's open files as the descriptors that name gives, so it
    # reads the files the walk checked and opens no name a header holds.
    # QEMU's key=value form cannot say "no backing" (backing=null names a
    # node called null), so the JSON form it also accepts is used.
    def copy(qemu_img, chain, disk)
      args = ["convert", "-q", "-O", "qcow2", Chain.qemu_name(chain), disk]
      result = begin
        Child.run_short(qemu_img, args, signals: @signals,
                                        descriptors: Chain.descriptors(chain))
      rescue SystemCallError => e
        raise Failed, "cannot run #{Cm2fe.shown_path(qemu_img)}: " \
                      "#{Cm2fe.error_text(e)}"
      end
      return if result.status.success?

      diagnostic = result.stderr.split("\n").last(3).map do |line|
        Cm2fe.shown(line)
      end
      raise Failed, "qemu-img could not copy " \
                    "#{Cm2fe.shown_path(chain.first.path)}: " \
                    "#{diagnostic.join('; ')}"
    end

    # The header check every launch runs on a session's disk (section
    # 5.4), on bytes read through the input funnel; what names the file
    # for the diagnostic.
    def check_header(path, what)
      Files.open_input(path, max_bytes: Image::DISK_MAX_BYTES) do |file, stat|
        Image.check_header(file.read(Image::HEADER_BYTES) || "".b, stat.size)
      end
    rescue Image::Refused => e
      raise Failed, "#{what} fails the image-header check: #{e.message}"
    end

    # qemu-img writes its copy through the cache mode "unsafe", which
    # never flushes (qemu-img.c:2234), and QEMU's flush is fdatasync or
    # fsync, which on macOS stops short of the drive's cache
    # (util/osdep.c:614-621), so the copy is flushed here before the
    # session file that names it is written.
    def flush_copy(disk)
      Files.flush_file(disk, max_bytes: Image::DISK_MAX_BYTES)
    rescue SystemCallError => e
      raise Failed, "cannot flush the copy #{Cm2fe.shown_path(disk)}: " \
                    "#{Cm2fe.error_text(e)}"
    end

    # One line on standard error. A write that fails stops the printing
    # and nothing else.
    def say(message)
      return if @stderr_lost

      @err.write("cm2-launcher: #{message}\n")
    rescue SystemCallError, IOError
      @stderr_lost = true
    end
  end
end

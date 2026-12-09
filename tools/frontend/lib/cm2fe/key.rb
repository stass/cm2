# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The per-user key, its checks and its tags.
#
# The key is 32 random bytes in the file "key" of the user's cm2 state
# directory, with no header: $XDG_STATE_HOME/cm2 when XDG_STATE_HOME is
# an absolute path, otherwise $HOME/.local/state/cm2. It authenticates
# what only this user's launcher can have written: an image manifest
# and a paired snapshot's header each carry a tag under it.
#
# Every use loads the key, uses it and drops it. A load checks the
# directory with lstat (a directory of the user's own that no one else
# can write) and the key file on its open descriptor (a regular file of
# the user's own, mode 0600, exactly 32 bytes), so a key another user
# could have read or replaced is refused before a byte of it is
# believed. The file is opened through Files.open_input without
# following a symbolic link and without blocking, so a FIFO or a device
# in the key's place is refused at once.
#
# A use that may create the key makes a missing one: 32 bytes from the
# system's generator go into a temporary file created exclusively, which
# is then hard-linked to "key". link(2) never replaces a name, also on
# NFS, where O_EXCL on the final name is not reliable, so two first uses
# that race end with one key: the loser's link fails with EEXIST and it
# loads the winner's key. The creator then loads the key as any use
# does, so it also checks what it made.
#
# A tag is HMAC-SHA-256 under the key of a label, one NUL byte and the
# message. tag is the only function that computes one, and the label
# comes from LABELS by the use's symbol, so no caller can tag under a
# label of its own; the labels differ and hold no NUL, so a tag made for
# one use never verifies for another. tags_equal? compares tags in time
# independent of their contents, so a refusal says nothing about how much
# of a forged tag was right. No other file of the library calls
# OpenSSL::HMAC, which a test checks.
#
# The key's bytes stay in a Ruby string, which Ruby cannot reliably
# erase, until the process exits; no diagnostic ever contains them.

require "fileutils"
require "openssl"
require "securerandom"
require_relative "files"
require_relative "host"
require_relative "shown"

module Cm2fe
  module Key
    # A key that cannot be used. The message names the path and the rule
    # it breaks, never the key's bytes.
    class Error < StandardError
    end

    # The key, or its directory, does not exist and the use may not
    # create it, so the caller can say what would make one.
    class Missing < Error
    end

    # One label per use. No caller passes a label: a use that is not a
    # key here raises KeyError.
    LABELS = {
      image_manifest: "cm2 image manifest",
      snapshot: "cm2 snapshot"
    }.freeze

    KEY_BYTES = 32
    TAG_BYTES = 32

    FILE_NAME = "key"
    FILE_MODE = 0o600
    DIRECTORY_MODE = 0o700

    # A creator's temporary file: "key." and 16 random lowercase hex
    # digits, which temporary_name makes and TEMPORARY_NAME matches. One
    # older than STALE_TEMPORARY_S was left by a creator that died between
    # its create and its removal, and the next creation removes it; a
    # younger one may belong to a creator still running.
    TEMPORARY_HEX_DIGITS = 16
    TEMPORARY_NAME = /\A#{FILE_NAME}\.[0-9a-f]{#{TEMPORARY_HEX_DIGITS}}\z/
    STALE_TEMPORARY_S = 3600

    def self.temporary_name
      "#{FILE_NAME}.#{SecureRandom.hex(TEMPORARY_HEX_DIGITS / 2)}"
    end
    private_class_method :temporary_name

    # The user's cm2 state directory, which holds the key, as the XDG Base
    # Directory Specification gives the state directory: XDG_STATE_HOME
    # when it is an absolute path, since the specification tells programs
    # to ignore a relative one, otherwise HOME's .local/state. Raises
    # Error when HOME is needed and unset or relative.
    def self.directory(env = ENV)
      state_home = env["XDG_STATE_HOME"]
      return File.join(state_home, "cm2") if state_home&.start_with?("/")

      home = env["HOME"]
      if home.nil? || home.empty?
        raise Error, "HOME is not set, so the per-user key has no " \
                     "directory; set HOME or XDG_STATE_HOME"
      end
      unless home.start_with?("/")
        raise Error, "HOME #{Cm2fe.shown_path(home)} is not an absolute " \
                     "path, so the per-user key has no directory"
      end
      File.join(home, ".local", "state", "cm2")
    end

    # The key's 32 bytes. The key file is opened through
    # Files.open_input, without following a symbolic link, and refused
    # unless the open descriptor is a regular file of 32 bytes, owned by
    # the user, mode 0600, in a directory owned by the user and writable
    # by no one else. With create: true a missing key is made first,
    # through a temporary and a link, so two first uses end with one key;
    # a step after the link that fails, which cannot undo the key, is a
    # warning written to err. Raises Missing for a missing key without
    # create, and Error naming the path and the rule broken.
    def self.load(create:, env: ENV, err: $stderr)
      dir = directory(env)
      path = File.join(dir, FILE_NAME)
      begin
        read_key(dir, path)
      rescue Missing
        raise unless create

        create_key(dir, path, err)
        read_key(dir, path)
      end
    end

    # HMAC-SHA-256 under key of LABELS[use], a NUL byte and message, as
    # 32 bytes. Raises KeyError for an unknown use and ArgumentError for
    # a key that is not 32 bytes, both launcher bugs.
    def self.tag(key, use, message)
      label = LABELS.fetch(use)
      unless key.bytesize == KEY_BYTES
        raise ArgumentError, "a key is #{KEY_BYTES} bytes, not " \
                             "#{key.bytesize}"
      end
      OpenSSL::HMAC.digest("SHA256", key, "#{label}\0".b + message.b)
    end

    # Whether two 32-byte tags are equal, in time independent of their
    # contents (OpenSSL.fixed_length_secure_compare). A string of another
    # length is no tag and equals nothing; lengths are not secret.
    def self.tags_equal?(a, b)
      return false unless a.bytesize == TAG_BYTES && b.bytesize == TAG_BYTES

      OpenSSL.fixed_length_secure_compare(a, b)
    end

    # The key's bytes from path in dir, once the directory and the open
    # file have passed their checks. Raises Missing when either does not
    # exist, Error otherwise.
    def self.read_key(dir, path)
      check_directory(dir, Process.euid)
      begin
        Files.open_input(path, max_bytes: KEY_BYTES,
                               nofollow: true) do |file, stat|
          check_key_file(path, stat, Process.euid)
          bytes = file.read(KEY_BYTES)
          unless bytes&.bytesize == KEY_BYTES
            raise Error, "key #{Cm2fe.shown_path(path)} changed while " \
                         "it was read"
          end
          bytes.freeze
        end
      rescue Files::Refused => e
        raise refusal_of_open(path, e)
      end
    end
    private_class_method :read_key

    # The Error for a key file the input funnel refused: Missing when no
    # file has the name, a plain rule for a symbolic link (open with
    # O_NOFOLLOW fails with ELOOP), and the funnel's own rule otherwise.
    def self.refusal_of_open(path, refused)
      shown = "key #{Cm2fe.shown_path(path)}"
      case refused.open_error
      when Errno::ENOENT
        Missing.new("#{shown} does not exist")
      when Errno::ELOOP
        Error.new("#{shown} is a symbolic link")
      else
        Error.new("key #{refused.message}")
      end
    end
    private_class_method :refusal_of_open

    # Raise unless dir, as lstat sees it, is a directory owned by
    # owner_uid that no one else can write: Missing when it does not
    # exist, Error naming the rule otherwise.
    def self.check_directory(dir, owner_uid)
      shown = "key directory #{Cm2fe.shown_path(dir)}"
      begin
        stat = File.lstat(dir)
      rescue Errno::ENOENT
        raise Missing, "#{shown} does not exist"
      rescue SystemCallError => e
        raise Error, "#{shown}: #{Cm2fe.error_text(e)}"
      end
      raise Error, "#{shown} is a symbolic link" if stat.symlink?
      raise Error, "#{shown} is not a directory" unless stat.directory?
      raise Error, "#{shown} is not owned by you" unless stat.uid == owner_uid
      return if (stat.mode & 0o022).zero?

      raise Error, Kernel.format("%s is writable by others (mode %04o)",
                                 shown, stat.mode & 0o7777)
    end
    private_class_method :check_directory

    # Raise Error unless stat, of the open key file at path, is owned by
    # owner_uid, has mode 0600 exactly and holds 32 bytes. The input
    # funnel has already refused anything but a regular file of at most
    # 32 bytes.
    def self.check_key_file(path, stat, owner_uid)
      shown = "key #{Cm2fe.shown_path(path)}"
      raise Error, "#{shown} is not owned by you" unless stat.uid == owner_uid
      unless (stat.mode & 0o7777) == FILE_MODE
        raise Error, Kernel.format("%s has mode %04o, not %04o", shown,
                                   stat.mode & 0o7777, FILE_MODE)
      end
      return if stat.size == KEY_BYTES

      raise Error, "#{shown} is #{stat.size} bytes, not #{KEY_BYTES}"
    end
    private_class_method :check_key_file

    # Make a key at path in dir, which may not exist yet. Another process
    # may make one at the same time; whichever links first wins, and the
    # other's temporary never takes the name. Every removal of this
    # process's temporary happens here. Raises Error when no key could be
    # made; once a key has the name, whoever linked it, a failure to
    # remove the temporary or to flush the directory is only a warning.
    def self.create_key(dir, path, err)
      make_directory(dir)
      # The key's bytes go into this directory, so it must pass its check
      # first: another user who could write it could replace the key.
      check_directory(dir, Process.euid)
      remove_stale_temporaries(dir)

      temporary = File.join(dir, temporary_name)
      begin
        write_temporary(temporary)
        outcome = link_temporary(temporary, path)
      rescue Error
        # The name holds 64 random bits, so a file that has it is the one
        # this process's create made, if the create got that far.
        remove_quietly(temporary)
        raise
      end

      begin
        File.unlink(temporary)
      rescue SystemCallError => e
        warn_key_exists(err, "cannot remove", temporary, e)
      end
      # A name that was taken was linked by another process, which
      # flushes the directory after its own link.
      return if outcome == :taken

      begin
        Files.flush_directory(dir)
      rescue SystemCallError => e
        warn_key_exists(err, "cannot flush the directory", dir, e)
      end
    end
    private_class_method :create_key

    # Create dir and its missing parents with mode 0700. FileUtils.mkdir_p
    # sets the mode by chmod after each mkdir it makes, so the umask
    # cannot narrow it (Ruby 4.0.7 fileutils.rb, fu_mkdir). Raises Error.
    def self.make_directory(dir)
      FileUtils.mkdir_p(dir, mode: DIRECTORY_MODE)
    rescue SystemCallError => e
      raise Error, "cannot create the key directory " \
                   "#{Cm2fe.shown_path(dir)}: #{Cm2fe.error_text(e)}"
    end
    private_class_method :make_directory

    # Remove the user's own temporaries in dir older than an hour, which
    # their creators can no longer be linking. Each is checked by lstat,
    # so a symbolic link or another user's file of that name is left
    # alone; a removal that fails leaves a stray file and is no error.
    def self.remove_stale_temporaries(dir)
      oldest_kept = Time.now - STALE_TEMPORARY_S
      Dir.children(dir).each do |name|
        next unless TEMPORARY_NAME.match?(name)

        path = File.join(dir, name)
        begin
          stat = File.lstat(path)
          next unless stat.file? && stat.uid == Process.euid
          next unless stat.mtime < oldest_kept

          File.unlink(path)
        rescue SystemCallError
          next
        end
      end
    rescue SystemCallError
      nil
    end
    private_class_method :remove_stale_temporaries

    # Write 32 bytes from the system's generator to temporary, created
    # exclusively with mode 0600 (set again after the create, which the
    # umask may have narrowed), and flush them through the drive's cache.
    # Raises Error; the caller removes what the create left.
    def self.write_temporary(temporary)
      Files.create_exclusive(temporary) do |file|
        file.chmod(FILE_MODE)
        file.write(SecureRandom.random_bytes(KEY_BYTES))
        Host.flush_durable(file)
      end
    rescue SystemCallError => e
      raise Error, "cannot write the key's temporary file " \
                   "#{Cm2fe.shown_path(temporary)}: #{Cm2fe.error_text(e)}"
    end
    private_class_method :write_temporary

    # Give temporary the name path with link(2): :linked when this link
    # made the key, :taken when another process's key had the name first.
    # Raises Error for any other failure.
    def self.link_temporary(temporary, path)
      File.link(temporary, path)
      :linked
    rescue Errno::EEXIST
      :taken
    rescue SystemCallError => e
      raise Error, "cannot link the key #{Cm2fe.shown_path(path)}: " \
                   "#{Cm2fe.error_text(e)}"
    end
    private_class_method :link_temporary

    # Remove a temporary that never became the key. A failure leaves a
    # stray file the next creation removes once it is stale.
    def self.remove_quietly(path)
      File.unlink(path)
    rescue SystemCallError
      nil
    end
    private_class_method :remove_quietly

    # Write "cm2-launcher: warning:" and what failed on path to err, for a
    # step that failed once a key had its name. A warning that cannot be
    # written is dropped: the key exists either way.
    def self.warn_key_exists(err, what, path, error)
      err.write("cm2-launcher: warning: #{what} #{Cm2fe.shown_path(path)}: " \
                "#{Cm2fe.error_text(error)}\n")
    rescue SystemCallError, IOError
      nil
    end
    private_class_method :warn_key_exists
  end
end

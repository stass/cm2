# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The exchange disk: a raw disk image that carries one tar archive between
# the host and a SunOS 4.1.4 guest, which sees it as SCSI disk sd1.
#
# Layout. The disk has 512-byte sectors, 32 sectors per track and 8 heads,
# so one cylinder is 128 KiB, and two alternate cylinders at its end.
# Sector 0 holds a SunOS disk label. Partition a starts at cylinder 1 and
# covers the rest of the data cylinders, so the guest's "tar cf /dev/rsd1a"
# never overwrites the label; partition c covers every data cylinder. The
# archive starts at partition a's first byte, byte 131,072 of the image.
# SunOS 4.1.4 accepts this label and its tar reads and writes archives on
# partition a (research survey section 12).
#
# Writing. write_disk writes a fresh disk holding one archive in a subset of
# ustar: the "ustar" magic, names of at most 99 bytes with the prefix field
# unused, each directory before its contents, zero-padded octal fields,
# owner and group 0 and the front-end epoch as every modification time.
# Every byte after the archive is zero. A file's contents are either bytes
# in memory or a host file copied while the disk is written, so packing
# large files does not hold them in memory.
#
# Reading. unpack reads whatever the guest left on the disk, so every byte
# of the image is hostile, label included. It accepts the ustar subset above
# and the pre-POSIX headers SunOS's tar writes (no magic, a NUL type byte
# for files and directories alike, a directory marked by a trailing "/",
# octal fields led by spaces), and nothing else. It works in two passes:
#
#   1. read_archive walks the headers from the fixed archive offset, never
#      from the label, checks every rule and limit, and returns the entries.
#      Nothing is written to the host until the whole archive has passed.
#   2. extract_entries creates every directory and file itself, inside a
#      fresh private staging directory beside the destination, and the
#      staging directory becomes the destination only when every entry is
#      in place. On any failure the staging directory is removed.
#
# Because the reader creates every path component itself, in a directory
# no one else can write, and creates no links, no entry can land outside
# the destination, and no mode bit of the guest's (set-user-ID, for one)
# reaches the host: files are created 0600 and directories 0700.

require "fileutils"
require "set"
require "tmpdir"
require_relative "files"
require_relative "shown"

module Cm2fe
  module Xchg
    # Every failure the caller should report: a refused archive or member,
    # a disk that cannot be written, a destination that cannot be used.
    # The message starts with the file it is about (the disk, the
    # destination or a host file), then names the entry and the rule.
    class Error < StandardError
    end

    MIB = 1 << 20

    # Disk geometry and label.
    SECTOR_BYTES = 512
    SECTORS_PER_TRACK = 32
    HEADS = 8
    SECTORS_PER_CYLINDER = SECTORS_PER_TRACK * HEADS
    CYLINDER_BYTES = SECTOR_BYTES * SECTORS_PER_CYLINDER
    CYLINDERS_PER_MIB = MIB / CYLINDER_BYTES
    ALTERNATE_CYLINDERS = 2
    MAX_DATA_CYLINDERS = 8192
    ROTATION_RPM = 3600
    INTERLEAVE = 1
    LABEL_MAGIC = 0xDABE

    # Disk sizes in MiB. A disk of N MiB has 8N cylinders, two of them
    # alternates; the smallest leaves partition a five cylinders, the
    # largest keeps the data cylinders within MAX_DATA_CYLINDERS.
    MIN_DISK_MIB = 1
    MAX_DISK_MIB = (MAX_DATA_CYLINDERS + ALTERNATE_CYLINDERS) / CYLINDERS_PER_MIB

    # Partition a, which holds the archive, starts at cylinder 1.
    ARCHIVE_OFFSET = CYLINDER_BYTES

    # The front-end epoch, 1995-06-01T12:00:00Z in seconds since 1970: the
    # modification time of every member the host writes.
    EPOCH = 802_008_000

    # The reader's limits. MAX_ENTRIES bounds both the headers read and the
    # files and directories created, implied parent directories included,
    # so a few deep names cannot make the reader create many directories.
    # The writer keeps the same limits and also refuses two names that
    # differ only in case, so whatever the host writes the host can read
    # back, on a case-insensitive file system too.
    MAX_ENTRIES = 10_000
    MAX_FILE_BYTES = 256 * MIB
    MAX_TOTAL_BYTES = 1024 * MIB
    MAX_DEPTH = 32

    # The tar header: a 512-byte block of fixed fields.
    BLOCK_BYTES = 512
    END_BLOCK = ("\0" * BLOCK_BYTES).b.freeze
    NAME_FIELD = 0...100
    MODE_FIELD = 100...108
    UID_FIELD = 108...116
    GID_FIELD = 116...124
    SIZE_FIELD = 124...136
    MTIME_FIELD = 136...148
    CHECKSUM_FIELD = 148...156
    TYPE_OFFSET = 156
    MAGIC_FIELD = 257...263
    VERSION_FIELD = 263...265
    PREFIX_FIELD = 345...500
    MAX_NAME_BYTES = NAME_FIELD.size - 1 # the field keeps a NUL after it

    # A numeric field as either form writes it: octal digits, optionally
    # after leading spaces (zeros are digits), ended by a space or a NUL;
    # anything after the end is spaces or NULs.
    OCTAL_FIELD = /\A *([0-7]+)[ \0][ \0]*\z/
    PRINTABLE_ASCII = /\A[ -~]*\z/

    # Members for the writer, each with a relative path without a trailing
    # "/": a directory; a regular file whose bytes are in data; or a file
    # copied from host_path, which must still hold size bytes when the disk
    # is written.
    Directory = Data.define(:path, :mode)
    RegularFile = Data.define(:path, :mode, :data)
    HostFile = Data.define(:path, :mode, :host_path, :size)

    # One accepted entry of an archive read back: its path components, and
    # for a file the byte offset and size of its contents in the image.
    Entry = Data.define(:components, :directory, :content_offset, :size) do
      def path = components.join("/")

      # The directories the entry needs, outermost first, as relative
      # paths: its parents, and itself if it is a directory.
      def directories_needed
        depth = directory ? components.size : components.size - 1
        (1..depth).map { |count| components.first(count).join("/") }
      end
    end

    # ---- Paths and headers, shared by the writer and the reader -------

    # Why path (an archive name without its trailing "/") is not a safe
    # relative path, or nil when it is one: printable ASCII, not absolute,
    # at most MAX_DEPTH components, none of them empty, "." or "..".
    def self.path_problem(path)
      return "is empty" if path.empty?
      return "is not printable ASCII" unless path.b.match?(PRINTABLE_ASCII)
      return "is absolute" if path.start_with?("/")

      components = path.split("/", -1)
      if components.size > MAX_DEPTH
        return "has more than #{MAX_DEPTH} components"
      end
      if components.any? { |c| c.empty? || c == "." || c == ".." }
        return "has an empty, \".\" or \"..\" component"
      end

      nil
    end

    # The checksum of a header block: the unsigned sum of its 512 bytes
    # with the checksum field counted as eight spaces.
    def self.header_checksum(header)
      field = header.byteslice(CHECKSUM_FIELD)
      header.sum(32) - field.sum(32) + (" ".ord * CHECKSUM_FIELD.size)
    end

    def self.padded_bytes(size)
      (size + BLOCK_BYTES - 1) / BLOCK_BYTES * BLOCK_BYTES
    end

    # The C library's message for a system error, without Ruby's detail.
    def self.strerror(error)
      SystemCallError.new(nil, error.errno).message
    end

    # ---- The disk label -----------------------------------------------

    # The SunOS disk label of a disk of disk_mib MiB: 512 big-endian bytes.
    def self.disk_label(disk_mib)
      physical_cylinders = disk_mib * CYLINDERS_PER_MIB
      data_cylinders = physical_cylinders - ALTERNATE_CYLINDERS
      label = String.new("\0" * SECTOR_BYTES, encoding: Encoding::BINARY)

      text = "cm2 exchange cyl #{data_cylinders} alt #{ALTERNATE_CYLINDERS} " \
             "hd #{HEADS} sec #{SECTORS_PER_TRACK}"
      label[0, text.bytesize] = text
      label[420, 2] = [ROTATION_RPM].pack("n")
      label[422, 2] = [physical_cylinders].pack("n")
      label[430, 2] = [INTERLEAVE].pack("n")
      label[432, 2] = [data_cylinders].pack("n")
      label[434, 2] = [ALTERNATE_CYLINDERS].pack("n")
      label[436, 2] = [HEADS].pack("n")
      label[438, 2] = [SECTORS_PER_TRACK].pack("n")

      # Eight partition entries {first cylinder, sectors}: a, b unused, c.
      partition_a = [1, (data_cylinders - 1) * SECTORS_PER_CYLINDER]
      partition_c = [0, data_cylinders * SECTORS_PER_CYLINDER]
      label[444, 8] = partition_a.pack("N2")
      label[444 + (2 * 8), 8] = partition_c.pack("N2")

      label[508, 2] = [LABEL_MAGIC].pack("n")
      checksum = label.byteslice(0, 510).unpack("n255").reduce(0, :^)
      label[510, 2] = [checksum].pack("n")
      label
    end

    # The bytes partition a of a disk_mib MiB disk can hold.
    def self.partition_a_bytes(disk_mib)
      data_cylinders = (disk_mib * CYLINDERS_PER_MIB) - ALTERNATE_CYLINDERS
      (data_cylinders - 1) * CYLINDER_BYTES
    end

    # The smallest disk, in MiB, whose partition a holds archive_bytes.
    def self.smallest_disk_mib(archive_bytes)
      disk_mib = MIN_DISK_MIB
      disk_mib += 1 while disk_mib <= MAX_DISK_MIB &&
                          partition_a_bytes(disk_mib) < archive_bytes
      if disk_mib > MAX_DISK_MIB
        raise Error, "an archive of #{archive_bytes} bytes does not fit " \
                     "on the largest exchange disk (#{MAX_DISK_MIB} MiB)"
      end

      disk_mib
    end

    # ---- The writer ---------------------------------------------------

    # The bytes of contents a member has.
    def self.member_size(member)
      case member
      when Directory then 0
      when RegularFile then member.data.bytesize
      when HostFile then member.size
      end
    end

    # Check members against the rules the writer keeps, which are the
    # reader's: safe names that fit the name field, each directory before
    # its contents, no path twice (nor two that differ only in case), and
    # the reader's limits. Returns the archive's size in bytes, end blocks
    # included.
    def self.plan_archive(members)
      if members.size > MAX_ENTRIES
        raise Error, "#{members.size} members; at most #{MAX_ENTRIES}"
      end

      directories = Set.new
      folded_paths = Set.new
      archive_bytes = 2 * BLOCK_BYTES
      total_file_bytes = 0
      members.each do |member|
        check_member(member, directories, folded_paths)
        folded_paths << member.path.downcase
        directories << member.path if member.is_a?(Directory)
        total_file_bytes += member_size(member)
        archive_bytes += BLOCK_BYTES + padded_bytes(member_size(member))
      end
      if total_file_bytes > MAX_TOTAL_BYTES
        raise Error, "#{total_file_bytes} bytes of files; " \
                     "at most #{MAX_TOTAL_BYTES}"
      end

      archive_bytes
    end

    # One member's rules. directories holds the directory paths before it,
    # folded_paths every path before it in lowercase.
    def self.check_member(member, directories, folded_paths)
      path = member.path
      name = "member #{Cm2fe.shown(path)}"
      problem = path_problem(path)
      raise Error, "#{name} #{problem}" if problem

      field_name = member.is_a?(Directory) ? "#{path}/" : path
      if field_name.bytesize > MAX_NAME_BYTES
        raise Error, "#{name}: its name is longer than #{MAX_NAME_BYTES} bytes"
      end
      unless member.mode.is_a?(Integer) && member.mode.between?(0, 0o7777)
        raise Error, "#{name}: mode #{member.mode.inspect} is not between " \
                     "0 and 07777"
      end
      if member_size(member) > MAX_FILE_BYTES
        raise Error, "#{name}: #{member_size(member)} bytes; at most " \
                     "#{MAX_FILE_BYTES}"
      end
      if folded_paths.include?(path.downcase)
        raise Error, "#{name} repeats an earlier member's path (names " \
                     "that differ only in case count as one)"
      end

      parent = File.dirname(path)
      return if parent == "." || directories.include?(parent)

      raise Error, "#{name} comes before its directory #{Cm2fe.shown(parent)}"
    end

    # A zero-padded octal field of width bytes: digits, then a NUL. The
    # members' checks keep every value within its field.
    def self.octal_field(value, width)
      digits = value.to_s(8).rjust(width - 1, "0")
      raise ArgumentError, "#{value} overflows a #{width}-byte field" if digits.size >= width

      "#{digits}\0"
    end

    # The ustar header of one member.
    def self.ustar_header(member)
      directory = member.is_a?(Directory)
      name = directory ? "#{member.path}/" : member.path
      header = String.new(END_BLOCK, encoding: Encoding::BINARY)

      header[NAME_FIELD.begin, name.bytesize] = name
      header[MODE_FIELD] = octal_field(member.mode, MODE_FIELD.size)
      header[UID_FIELD] = octal_field(0, UID_FIELD.size)
      header[GID_FIELD] = octal_field(0, GID_FIELD.size)
      header[SIZE_FIELD] = octal_field(member_size(member), SIZE_FIELD.size)
      header[MTIME_FIELD] = octal_field(EPOCH, MTIME_FIELD.size)
      header[TYPE_OFFSET] = directory ? "5" : "0"
      header[MAGIC_FIELD] = "ustar\0"
      header[VERSION_FIELD] = "00"

      # Written as six digits, a NUL and a space, as both forms do.
      header[CHECKSUM_FIELD] = format("%06o\0 ", header_checksum(header))
      header
    end

    # Copy a HostFile's contents to io, refusing a file that is no longer
    # a regular file of the size planned.
    def self.copy_host_file(io, member)
      flags = File::RDONLY | File::NOFOLLOW | File::NONBLOCK | File::BINARY
      File.open(member.host_path, flags) do |source|
        # The size is checked before and after the copy, on the open file:
        # copy_stream copies at most member.size bytes, so a file that grew
        # during the copy would otherwise be cut silently.
        check_host_file_size(source, member)
        copied = IO.copy_stream(source, io, member.size)
        refuse_changed_host_file(member) if copied != member.size
        check_host_file_size(source, member)
      end
    rescue SystemCallError => e
      raise Error, "#{Cm2fe.shown_path(member.host_path)}: #{strerror(e)}"
    end

    def self.check_host_file_size(source, member)
      stat = source.stat
      return if stat.file? && stat.size == member.size

      refuse_changed_host_file(member)
    end

    def self.refuse_changed_host_file(member)
      raise Error, "#{Cm2fe.shown_path(member.host_path)}: changed while " \
                   "the disk was being written"
    end

    # Write planned members to io: each header, its contents padded to
    # whole blocks, then the two end blocks.
    def self.write_members(io, members)
      members.each do |member|
        io.write(ustar_header(member))
        case member
        when Directory then next
        when RegularFile then io.write(member.data)
        when HostFile then copy_host_file(io, member)
        end
        size = member_size(member)
        io.write("\0" * (padded_bytes(size) - size))
      end
      io.write(END_BLOCK, END_BLOCK)
    end

    # Write members to io as one archive, end blocks included.
    def self.write_archive(io, members)
      plan_archive(members)
      write_members(io, members)
    end

    # Write a fresh exchange disk at disk_path holding members, which are
    # written in order. disk_mib is the disk's size, or nil for the smallest
    # that fits. disk_path must not exist; on failure nothing is left there.
    def self.write_disk(disk_path, members, disk_mib: nil)
      archive_bytes = plan_archive(members)
      disk_mib ||= smallest_disk_mib(archive_bytes)
      unless disk_mib.between?(MIN_DISK_MIB, MAX_DISK_MIB)
        raise Error, "a disk of #{disk_mib} MiB: the size must be between " \
                     "#{MIN_DISK_MIB} and #{MAX_DISK_MIB}"
      end
      if partition_a_bytes(disk_mib) < archive_bytes
        raise Error, "an archive of #{archive_bytes} bytes does not fit " \
                     "on a disk of #{disk_mib} MiB"
      end

      create_disk(disk_path) do |disk|
        disk.truncate(disk_mib * MIB)
        disk.write(disk_label(disk_mib))
        disk.seek(ARCHIVE_OFFSET)
        write_members(disk, members)
      end
    end

    # Create disk_path, which must not exist (O_EXCL is the check that
    # counts), and yield it open for writing; remove it if the block fails.
    def self.create_disk(disk_path)
      begin
        disk = Files.create_exclusive(disk_path, mode: 0o666)
      rescue Errno::EEXIST
        raise Error, "#{Cm2fe.shown_path(disk_path)}: already exists"
      rescue SystemCallError => e
        raise Error, "#{Cm2fe.shown_path(disk_path)}: #{strerror(e)}"
      end

      completed = false
      begin
        yield disk
        disk.close
        completed = true
      rescue SystemCallError => e
        raise Error, "#{Cm2fe.shown_path(disk_path)}: #{strerror(e)}"
      ensure
        unless completed
          disk.close unless disk.closed?
          remove_partial_disk(disk_path)
        end
      end
    end

    # Remove a disk whose writing failed. A failure to remove it is not
    # reported over the failure that caused it.
    def self.remove_partial_disk(disk_path)
      File.unlink(disk_path)
    rescue SystemCallError
      nil
    end

    # ---- The reader, pass 1: the archive ------------------------------

    # A rule broken by one header; read_archive adds where it is.
    class HeaderError < StandardError
    end

    # length bytes of the image at offset, or Error if the image ends
    # first, also when it shrank after its size was taken.
    def self.read_image(disk, length, offset)
      bytes =
        begin
          disk.pread(length, offset)
        rescue EOFError
          nil
        end
      return bytes if bytes && bytes.bytesize == length

      raise Error, "the image ended early at byte #{offset}"
    end

    # The value of one numeric header field, or HeaderError.
    def self.octal_value(header, field, what)
      digits = OCTAL_FIELD.match(header.byteslice(field))
      raise HeaderError, "its #{what} field is not an octal number" unless digits

      Integer(digits[1], 8)
    end

    # The entry one header describes, with its contents at content_offset,
    # or HeaderError naming the rule the header breaks.
    def self.parse_header(header, content_offset)
      stored_checksum = octal_value(header, CHECKSUM_FIELD, "checksum")
      checksum = header_checksum(header)
      if stored_checksum != checksum
        raise HeaderError, "its checksum is #{stored_checksum}, " \
                           "but its bytes sum to #{checksum}"
      end

      # Validate the fields the reader does not use, so that only the two
      # known forms pass.
      octal_value(header, MODE_FIELD, "mode")
      octal_value(header, UID_FIELD, "owner")
      octal_value(header, GID_FIELD, "group")
      octal_value(header, MTIME_FIELD, "modification time")
      size = octal_value(header, SIZE_FIELD, "size")
      unless header.byteslice(PREFIX_FIELD).delete("\0").empty?
        raise HeaderError, "its prefix field is not empty"
      end

      name_field = header.byteslice(NAME_FIELD)
      name_end = name_field.index("\0")
      unless name_end
        raise HeaderError, "its name is not NUL-terminated within its field"
      end
      name = name_field.byteslice(0, name_end)
      unless name.match?(PRINTABLE_ASCII)
        raise HeaderError, "its name is not printable ASCII"
      end

      directory =
        case header.byteslice(TYPE_OFFSET)
        when "\0", "0" then name.end_with?("/")
        when "5" then true
        else
          type = header.getbyte(TYPE_OFFSET)
          raise HeaderError, format("its type byte 0x%02x is not a regular " \
                                    "file or a directory", type)
        end
      path = name.delete_suffix("/")
      problem = path_problem(path)
      raise HeaderError, "its name #{problem}" if problem

      if directory && size != 0
        raise HeaderError, "it is a directory of size #{size}"
      end
      if size > MAX_FILE_BYTES
        raise HeaderError, "its size #{size} is over #{MAX_FILE_BYTES}"
      end

      Entry.new(components: path.split("/"), directory:,
                content_offset:, size:)
    end

    # The block of the image at offset, or Error if the image ends first.
    def self.read_block(disk, offset, image_bytes)
      if offset + BLOCK_BYTES > image_bytes
        raise Error, "the archive runs past the end of the image " \
                     "at byte #{offset}"
      end

      read_image(disk, BLOCK_BYTES, offset)
    end

    # Every entry of the archive on disk, checked against every rule and
    # limit, or Error naming the first entry that breaks one. The archive
    # ends at the first all-zero block, which must be followed by a second.
    def self.read_archive(disk, image_bytes)
      entries = []
      directories_needed = Set.new # every directory extraction will create
      file_count = 0
      total_file_bytes = 0
      offset = ARCHIVE_OFFSET
      loop do
        header = read_block(disk, offset, image_bytes)
        if header == END_BLOCK
          if read_block(disk, offset + BLOCK_BYTES, image_bytes) != END_BLOCK
            raise Error, "the end block at byte #{offset} is not followed " \
                         "by a second"
          end
          return entries
        end

        where = "entry #{entries.size + 1} at byte #{offset}"
        if entries.size == MAX_ENTRIES
          raise Error, "#{where}: the archive has more than " \
                       "#{MAX_ENTRIES} entries"
        end
        begin
          entry = parse_header(header, offset + BLOCK_BYTES)
        rescue HeaderError => e
          name = header.byteslice(NAME_FIELD).sub(/\0.*/m, "")
          raise Error, "#{where} #{Cm2fe.shown(name)}: #{e.message}"
        end
        where = "#{where} #{Cm2fe.shown(entry.path)}"

        directories_needed.merge(entry.directories_needed)
        file_count += 1 unless entry.directory
        if directories_needed.size + file_count > MAX_ENTRIES
          raise Error, "#{where}: the archive would create more than " \
                       "#{MAX_ENTRIES} files and directories"
        end
        total_file_bytes += entry.size
        if total_file_bytes > MAX_TOTAL_BYTES
          raise Error, "#{where}: the files add up to more than " \
                       "#{MAX_TOTAL_BYTES} bytes"
        end
        next_offset = entry.content_offset + padded_bytes(entry.size)
        if next_offset > image_bytes
          raise Error, "#{where}: its contents run past the end of the image"
        end

        entries << entry
        offset = next_offset
      end
    end

    # ---- The reader, pass 2: the files --------------------------------

    COPY_BYTES = MIB # bytes copied per read

    # Create the directory relative (to staging) unless the reader made it
    # already. A path that exists otherwise is refused (EEXIST).
    def self.make_directory(staging, relative, made_directories)
      return if made_directories.include?(relative)

      Dir.mkdir(File.join(staging, relative), 0o700)
      made_directories << relative
    end

    # Copy one file's contents from the image into a file the reader
    # creates; a path that exists already is refused (EEXIST).
    def self.make_file(disk, staging, entry)
      Files.create_exclusive(File.join(staging, entry.path)) do |file|
        copied = 0
        while copied < entry.size
          length = [COPY_BYTES, entry.size - copied].min
          file.write(read_image(disk, length, entry.content_offset + copied))
          copied += length
        end
      end
    end

    # Create every entry inside staging, making each directory it needs
    # first. A failure of the archive is reported against disk_path, a
    # failure of the host file system against destination.
    def self.extract_entries(disk, entries, staging, disk_path:, destination:)
      made_directories = Set.new
      entries.each_with_index do |entry, index|
        where = "entry #{index + 1} #{Cm2fe.shown(entry.path)}"
        entry.directories_needed.each do |relative|
          make_directory(staging, relative, made_directories)
        end
        make_file(disk, staging, entry) unless entry.directory
      rescue Errno::EEXIST, Errno::ENOTDIR
        # staging is a fresh directory, mode 0700, that only this reader
        # writes, so a path in it that exists already was made by an
        # earlier entry: the archive names it twice (or names a file as a
        # directory, or differs only in case on a case-insensitive host).
        raise Error, "#{Cm2fe.shown_path(disk_path)}: #{where}: the path already exists " \
                     "in the archive"
      rescue Error => e # the image ended early
        raise Error, "#{Cm2fe.shown_path(disk_path)}: #{where}: #{e.message}"
      rescue SystemCallError => e
        raise Error, "#{Cm2fe.shown_path(destination)}: #{where}: #{strerror(e)}"
      end
    end

    # Extract the archive on the exchange disk at disk_path into a new
    # directory destination, which must not exist; its parent must.
    def self.unpack(disk_path, destination)
      refuse_existing(destination)
      open_disk(disk_path) do |disk|
        entries = reporting_against_disk(disk_path) do
          read_archive(disk, disk.size)
        end

        staging = make_staging(destination)
        published = false
        begin
          extract_entries(disk, entries, staging, disk_path:, destination:)
          publish(staging, destination)
          published = true
        ensure
          FileUtils.rm_rf(staging) unless published
        end
      end
    end

    # Yield the disk at disk_path open for reading, if it is a regular
    # file. O_NONBLOCK keeps a FIFO named as the disk from blocking the
    # open; it changes nothing for a regular file.
    def self.open_disk(disk_path)
      flags = File::RDONLY | File::NONBLOCK | File::BINARY
      begin
        disk = File.open(disk_path, flags)
      rescue SystemCallError => e
        raise Error, "#{Cm2fe.shown_path(disk_path)}: #{strerror(e)}"
      end

      begin
        raise Error, "#{Cm2fe.shown_path(disk_path)}: not a regular file" unless disk.stat.file?

        yield disk
      ensure
        disk.close
      end
    end

    # Run the block, which reads the disk alone, and report its failures
    # against disk_path.
    def self.reporting_against_disk(disk_path)
      yield
    rescue Error => e
      raise Error, "#{Cm2fe.shown_path(disk_path)}: #{e.message}"
    rescue SystemCallError => e
      raise Error, "#{Cm2fe.shown_path(disk_path)}: #{strerror(e)}"
    end

    def self.refuse_existing(destination)
      return unless File.exist?(destination) || File.symlink?(destination)

      raise Error, "#{Cm2fe.shown_path(destination)}: already exists"
    end

    # A fresh private directory (mode 0700) beside destination, so the
    # final rename stays within one file system.
    def self.make_staging(destination)
      parent = File.dirname(destination)
      Dir.mktmpdir(".#{File.basename(destination)}.xchg-", parent)
    rescue SystemCallError => e
      raise Error, "#{Cm2fe.shown_path(parent)}: #{strerror(e)}"
    end

    # Rename the finished staging directory to destination. rename(2)
    # would replace an empty directory, so a destination that appeared
    # during the extraction is refused here. A race remains: a process of
    # the same user can create an empty directory at destination between
    # this check and the rename, and the rename replaces it. Ruby offers no
    # rename that refuses an existing target (RENAME_EXCL, RENAME_NOREPLACE).
    def self.publish(staging, destination)
      refuse_existing(destination)
      File.rename(staging, destination)
    rescue SystemCallError => e
      raise Error, "#{Cm2fe.shown_path(destination)}: #{strerror(e)}"
    end
  end
end

# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The qcow2 header checks: the one part of a guest disk the launcher
# parses. A disk is untrusted input.
#
# A qcow2 header can name other files for QEMU to open: a backing file,
# and an external data file holding the guest's clusters, which
# incompatible feature bit 2 turns on. QEMU opens either by its name, so a
# hostile disk could show the guest any file the user can read. The
# fields read are big-endian, at fixed offsets [QEMU docs/interop/qcow2.rst]:
#
#   bytes   0-3    magic, "QFI\xfb"
#   bytes   4-7    version, 2 or 3
#   bytes   8-15   backing-file name offset
#   bytes  16-19   backing-file name size
#   bytes  20-23   cluster bits: a cluster is 2^bits bytes
#   bytes  24-31   virtual size, at most 2^63 - 1
#   bytes  72-79   incompatible features (version 3)
#   bytes 100-103  header length, at least 104 and within the file
#                  (version 3)
#
# A version 2 header ends at byte 72, before the fields version 3 adds:
# it has no feature bits, which QEMU takes as 0, so it cannot name an
# external data file, and its length is 72 (QEMU 11.1.2 block/qcow2.c,
# qcow2_do_open, lines 1460-1466).
#
# Two checks share the fixed fields:
#
# - check_header, for a disk the launcher hands QEMU (an image or a
#   session's disk): version 3, and a header that names no other file,
#   decided from the first HEADER_BYTES bytes. The backing name's offset
#   and size must be 0 and no incompatible feature bit may be set.
# - check_layer, for one layer of a backing chain that cm2-launcher
#   session-import copies (chain.rb): version 2 or 3, and the header may
#   name a backing file, which it returns, but no external data file and
#   no incompatible feature QEMU does not know. The backing name and the
#   header extensions lie in the first cluster, which the check reads with
#   the bounds QEMU 11.1.2 applies (block/qcow2.c, qcow2_do_open and
#   qcow2_read_extensions).
#
# The image directory. An image directory holds the guest disk
# "image.qcow2" and its "manifest", both mode 0444, besides files no
# program reads. The manifest is ASCII text with LF line endings, at most
# MANIFEST_MAX_BYTES, holding printable ASCII and LF only:
#
#   cm2-image 1
#   image-sha256 HEX           the SHA-256 of image.qcow2
#   guest-config-sha256 HEX    the hash of the guest files the image holds
#                              (GuestConfig.files_sha256)
#   guest-clock-end SECONDS    the image's guest-clock high-water mark,
#                              decimal, below 2^31
#   tag HEX                    HMAC-SHA-256 under the per-user key of the
#                              label "cm2 image manifest", a NUL byte and
#                              every byte before this line
#
# HEX is 64 lowercase hex digits; every line appears exactly once, in this
# order, and any other line fails the parse. The manifest is untrusted
# input: a hostile image reaches QEMU's qcow2 parser, so the launcher
# boots only an image whose manifest this user's key tagged. Reading one
# therefore takes two stages, and the first must pass before the second
# looks at a value:
#
# 1. split_tag checks the bytes and the size, and splits off the last
#    line, which must be the tag line, so the bytes the tag covers are
#    known without reading any other line;
# 2. verify_manifest checks the tag over those bytes in constant time
#    (Key.tags_equal?) and only then parses the values (parse_values).
#    cm2-launcher image-seal -a, which adopts an image from elsewhere, parses
#    without believing the tag (parse_unverified_manifest).
#
# Each image is hashed in the same read that checks its header
# (hash_image), at sealing, at adoption and at every launch, so the bytes
# whose hash the manifest records are bytes that passed the header check.
# The same checks refuse an image, or an image directory, that another
# user owns or can write: the residual risk that the image changes
# between its check and QEMU's open is then the same user's alone.
#
# cm2-launcher image-seal (image_seal.rb) writes manifests through this
# module.

require_relative "files"
require_relative "key"
require_relative "shown"

module Cm2fe
  module Image
    HEADER_BYTES = 104
    MAGIC = "QFI\xfb".b.freeze
    EXTERNAL_DATA_FILE_BIT = 2

    # The version of every disk the launcher hands QEMU, and the versions
    # a layer of a chain may have.
    VERSION = 3
    LAYER_VERSIONS = [2, 3].freeze

    # The length of a version 2 header. Version 2 has no header-length
    # field; its header is the 72 bytes before the fields version 3 adds.
    VERSION_2_HEADER_BYTES = 72

    # The largest disk the launcher opens: far above any guest disk.
    DISK_MAX_BYTES = 1 << 44

    # The incompatible feature bits QEMU 11.1.2 knows (block/qcow2.h,
    # QCOW2_INCOMPAT_MASK): 0 dirty, 1 corrupt, 2 external data file,
    # 3 compression type, 4 extended L2 entries. A chain's layer may set
    # any of them but bit 2.
    LAYER_FEATURE_BITS = [0, 1, 3, 4].freeze

    # A cluster is 2^9 to 2^21 bytes (block/qcow2.h, MIN_CLUSTER_BITS
    # and MAX_CLUSTER_BITS); check_layer reads at most the largest.
    CLUSTER_BITS = (9..21)
    LAYER_BYTES = 1 << CLUSTER_BITS.max

    # QEMU refuses a backing name longer than 1,023 bytes and a backing
    # format of 16 bytes or more (block/qcow2.c).
    BACKING_NAME_MAX = 1023
    BACKING_FORMAT_MAX = 15

    # The header extension that names the backing file's format, and the
    # one that ends the list.
    EXTENSION_BACKING_FORMAT = 0xe279_2aca
    EXTENSION_END = 0

    # The image directory's two files, read-only once written.
    IMAGE_NAME = "image.qcow2"
    MANIFEST_NAME = "manifest"
    SEALED_FILE_MODE = 0o444

    MANIFEST_MAX_BYTES = 4096
    MANIFEST_VERSION_LINE = "cm2-image 1"
    # The keys the tag covers, in their order; the tag line follows them.
    MANIFEST_KEYS = %w[image-sha256 guest-config-sha256
                       guest-clock-end].freeze
    TAG_LINE = /\Atag ([0-9a-f]{64})\z/
    HEX_SHA256 = /\A[0-9a-f]{64}\z/
    # guest-clock-end is below 2^31 s, SunOS's limit: at most ten digits,
    # with no sign and no leading zero.
    CLOCK_END_TEXT = /\A(?:0|[1-9][0-9]{0,9})\z/
    CLOCK_END_LIMIT_S = 1 << 31

    # A disk whose header breaks a rule; the message names the field and
    # the rule.
    class Refused < StandardError
    end

    # A manifest the launcher will not believe: one that breaks a rule of
    # its format, whose tag does not verify, or whose image or guest
    # files differ from what it records; or an image directory that lacks
    # its manifest or is not private; or a disk the launcher hands QEMU
    # (the image, a session's disk) that another user owns or can write,
    # or that is a symbolic link. The message names the line and the
    # rule, both values, the missing file, the link, or the owner or mode.
    class ManifestRefused < StandardError
    end

    # A manifest whose tag does not verify under this user's key: an
    # image from elsewhere, or a manifest changed since it was tagged.
    class ForeignTag < ManifestRefused
    end

    # What a manifest records: the image's SHA-256 and the guest files'
    # hash, in lowercase hex, and the clock's high-water mark in seconds.
    Manifest = Struct.new(:image_sha256, :guest_config_sha256,
                          :guest_clock_end_s, keyword_init: true)

    # An image directory that passed a launch's checks: its real path,
    # the image's real path, SHA-256 and virtual size, and its manifest.
    SealedImage = Struct.new(:dir, :path, :sha256, :virtual_size, :manifest,
                             keyword_init: true)

    # One layer of a backing chain: its virtual size, the backing name its
    # header holds (nil when it names none) and the backing format its
    # header extension names (nil when it has none). The name is bytes,
    # as the header holds them.
    Layer = Struct.new(:virtual_size, :backing_name, :backing_format)

    # The fields both checks read first, once checked: the version, the
    # virtual size and the header's length in bytes.
    FixedFields = Struct.new(:version, :virtual_size, :header_length)
    private_constant :FixedFields

    # Check the header of a disk of file_size bytes whose first bytes are
    # head (the whole file when it is shorter than HEADER_BYTES). Returns
    # the disk's virtual size in bytes, the size of every overlay made on
    # it. Raises Refused.
    def self.check_header(head, file_size)
      head = head.b
      fields = check_fixed_fields(head, file_size, [VERSION])

      backing_offset = head.byteslice(8, 8).unpack1("Q>")
      unless backing_offset.zero?
        raise Refused, "image header names a backing file: its offset " \
                       "(bytes 8-15) is #{backing_offset}, not 0"
      end
      backing_size = head.byteslice(16, 4).unpack1("N")
      unless backing_size.zero?
        raise Refused, "image header names a backing file: its size " \
                       "(bytes 16-19) is #{backing_size}, not 0"
      end

      incompatible = head.byteslice(72, 8).unpack1("Q>")
      unless incompatible.zero?
        lowest = (0..63).find { |bit| incompatible[bit] == 1 }
        data_file = ""
        data_file = ", among them bit 2, an external data file" \
          if incompatible[EXTERNAL_DATA_FILE_BIT] == 1
        raise Refused, format("image header sets incompatible feature bit %d " \
                              "(bytes 72-79 are 0x%016x)%s; none may be set",
                              lowest, incompatible, data_file)
      end

      fields.virtual_size
    end

    # Check the header of one layer of a backing chain, a file of
    # file_size bytes whose first bytes are head (its first LAYER_BYTES,
    # or the whole file when it is shorter). Returns its Layer. Raises
    # Refused.
    def self.check_layer(head, file_size)
      head = head.b
      fields = check_fixed_fields(head, file_size, LAYER_VERSIONS)

      cluster_bits = head.byteslice(20, 4).unpack1("N")
      unless CLUSTER_BITS.cover?(cluster_bits)
        raise Refused, "image header cluster bits (bytes 20-23) are " \
                       "#{cluster_bits}, outside #{CLUSTER_BITS.min} to " \
                       "#{CLUSTER_BITS.max}"
      end
      cluster_size = 1 << cluster_bits
      if fields.header_length > cluster_size
        raise Refused, "image header length (bytes 100-103) is " \
                       "#{fields.header_length}, more than the " \
                       "#{cluster_size}-byte cluster"
      end
      # A version 2 header has no feature bits: bytes 72-79 begin its
      # extensions.
      if fields.version == 3
        check_layer_features(head.byteslice(72, 8).unpack1("Q>"))
      end

      backing_offset = head.byteslice(8, 8).unpack1("Q>")
      backing_name = nil
      unless backing_offset.zero?
        backing_name = backing_name(head, backing_offset, cluster_size)
      end
      # The extensions run from the header's end to the backing name, or
      # to the first cluster's end when there is none. Past the file's
      # end they read as zeros, which end the list, as QEMU's reads do.
      extensions_end = backing_name ? backing_offset : cluster_size
      area = head.byteslice(0, extensions_end).ljust(extensions_end, "\0")
      Layer.new(fields.virtual_size, backing_name,
                backing_format(area, fields.header_length))
    end

    # The checks of the magic, the version, which must be one of
    # versions, the virtual size and the header length that both checks
    # make. Returns the FixedFields.
    def self.check_fixed_fields(head, file_size, versions)
      if head.bytesize < HEADER_BYTES
        raise Refused, "image is #{head.bytesize} bytes, shorter than the " \
                       "#{HEADER_BYTES}-byte qcow2 header"
      end
      unless head.byteslice(0, 4) == MAGIC
        raise Refused, "image header magic (bytes 0-3) is not qcow2's " \
                       "\"QFI\\xfb\""
      end

      version = head.byteslice(4, 4).unpack1("N")
      unless versions.include?(version)
        raise Refused, "image header version (bytes 4-7) is #{version}, " \
                       "not #{versions.join(' or ')}"
      end

      virtual_size = head.byteslice(24, 8).unpack1("Q>")
      if virtual_size > (1 << 63) - 1
        raise Refused, "image header virtual size (bytes 24-31) is " \
                       "#{virtual_size}, more than 2^63 - 1"
      end

      header_length = if version == 2
                        VERSION_2_HEADER_BYTES
                      else
                        version_3_header_length(head)
                      end
      if header_length > file_size
        raise Refused, "image header length (bytes 100-103) is " \
                       "#{header_length}, longer than the " \
                       "#{file_size}-byte file"
      end

      FixedFields.new(version, virtual_size, header_length)
    end
    private_class_method :check_fixed_fields

    # The length a version 3 header records, at least HEADER_BYTES.
    def self.version_3_header_length(head)
      header_length = head.byteslice(100, 4).unpack1("N")
      if header_length < HEADER_BYTES
        raise Refused, "image header length (bytes 100-103) is " \
                       "#{header_length}, less than #{HEADER_BYTES}"
      end
      header_length
    end
    private_class_method :version_3_header_length

    def self.check_layer_features(incompatible)
      if incompatible[EXTERNAL_DATA_FILE_BIT] == 1
        raise Refused, "image header sets incompatible feature bit 2 " \
                       "(bytes 72-79), an external data file"
      end
      unknown = (0..63).find do |bit|
        incompatible[bit] == 1 && !LAYER_FEATURE_BITS.include?(bit)
      end
      return unless unknown

      raise Refused, format("image header sets incompatible feature bit %d " \
                            "(bytes 72-79 are 0x%016x), which QEMU does " \
                            "not know", unknown, incompatible)
    end
    private_class_method :check_layer_features

    # The backing name at offset: 1 to BACKING_NAME_MAX bytes, within the
    # first cluster and the bytes read, holding no NUL, which QEMU would
    # take as the name's end.
    def self.backing_name(head, offset, cluster_size)
      size = head.byteslice(16, 4).unpack1("N")
      if offset > cluster_size
        raise Refused, "image header backing name offset (bytes 8-15) is " \
                       "#{offset}, past the #{cluster_size}-byte cluster"
      end
      if size.zero? || size > [BACKING_NAME_MAX, cluster_size - offset].min
        raise Refused, "image header backing name size (bytes 16-19) is " \
                       "#{size}, not 1 to #{BACKING_NAME_MAX} bytes within " \
                       "the first cluster"
      end
      if offset + size > head.bytesize
        raise Refused, "image header backing name (bytes #{offset} to " \
                       "#{offset + size - 1}) runs past the file's end"
      end

      name = head.byteslice(offset, size)
      raise Refused, "image header backing name holds a NUL byte" \
        if name.include?("\0")

      name
    end
    private_class_method :backing_name

    # The backing format the header extensions in area name, from
    # header_length on, or nil. Each extension is a type, a length and
    # data padded to 8 bytes; one that does not fit the area is refused,
    # as QEMU refuses it. Each step moves at least 8 bytes, so the walk
    # ends within the area.
    def self.backing_format(area, header_length)
      offset = header_length
      format = nil
      while offset < area.bytesize
        if area.bytesize - offset < 8
          raise Refused, "image header extension at byte #{offset} runs " \
                         "past the extensions' end"
        end
        type, length = area.byteslice(offset, 8).unpack("NN")
        offset += 8
        if length > area.bytesize - offset
          raise Refused, "image header extension at byte #{offset - 8} " \
                         "is #{length} bytes, past the extensions' end"
        end
        break if type == EXTENSION_END

        if type == EXTENSION_BACKING_FORMAT
          if length > BACKING_FORMAT_MAX
            raise Refused, "image header backing format extension is " \
                           "#{length} bytes, more than #{BACKING_FORMAT_MAX}"
          end
          format = area.byteslice(offset, length)
        end
        offset += (length + 7) & ~7
      end
      format
    end
    private_class_method :backing_format

    # manifest as a manifest's text, tagged under key. Raises
    # ArgumentError for values the format cannot hold, a launcher bug.
    def self.manifest_text(manifest, key)
      tagged = +"#{MANIFEST_VERSION_LINE}\n"
      tagged << "image-sha256 #{manifest.image_sha256}\n"
      tagged << "guest-config-sha256 #{manifest.guest_config_sha256}\n"
      tagged << "guest-clock-end #{manifest.guest_clock_end_s}\n"
      begin
        parse_values(tagged.b)
      rescue ManifestRefused => e
        raise ArgumentError, "a manifest the format cannot hold: #{e.message}"
      end
      with_tag(tagged.b, key)
    end

    # The Manifest text records, once its tag verifies under key; no
    # value is read before then. Raises ForeignTag for a tag that does
    # not verify, ManifestRefused for any other rule broken.
    def self.verify_manifest(text, key)
      tagged, tag = split_tag(text)
      unless Key.tags_equal?(Key.tag(key, :image_manifest, tagged), tag)
        raise ForeignTag, "its tag does not verify under your per-user " \
                          "key: the image comes from elsewhere, or the " \
                          "manifest was changed; cm2-launcher image-seal " \
                          "-a adopts an image from elsewhere, leaving its " \
                          "contents unchecked"
      end
      parse_values(tagged)
    end

    # The Manifest text records, its tag not checked, for cm2-launcher
    # image-seal -a, which writes the manifest again under its own tag.
    # The format has one spelling of each value, so manifest_text gives
    # back the same bytes before the tag line. Raises ManifestRefused.
    def self.parse_unverified_manifest(text)
      tagged, = split_tag(text)
      parse_values(tagged)
    end

    # Run the block, adding the manifest's path to the message of a
    # ManifestRefused it raises.
    def self.naming_manifest(path)
      yield
    rescue ManifestRefused => e
      raise e.class, "manifest #{Cm2fe.shown_path(path)}: #{e.message}"
    end

    # tagged, the bytes before the tag line, followed by the tag line
    # under key.
    def self.with_tag(tagged, key)
      tag = Key.tag(key, :image_manifest, tagged)
      "#{tagged}tag #{tag.unpack1('H*')}\n".b
    end
    private_class_method :with_tag

    # The first stage of reading a manifest: check its size and its bytes
    # and split off its last line, the tag line. Returns the bytes before
    # that line, which the tag covers, and the tag's 32 bytes. No value
    # is read here. Raises ManifestRefused.
    def self.split_tag(text)
      text = text.b
      if text.bytesize > MANIFEST_MAX_BYTES
        raise ManifestRefused, "it is #{text.bytesize} bytes, more than " \
                               "#{MANIFEST_MAX_BYTES}"
      end
      offending = text.each_byte.find_index do |byte|
        byte != 0x0a && (byte < 0x20 || byte > 0x7e)
      end
      if offending
        line = text.byteslice(0, offending).count("\n") + 1
        raise ManifestRefused, Kernel.format("line %d holds the byte 0x%02x; " \
                                             "a manifest holds printable " \
                                             "ASCII and line feeds only",
                                             line, text.getbyte(offending))
      end
      raise ManifestRefused, "it does not end with a line feed" \
        unless text.end_with?("\n")

      body = text.byteslice(0, text.bytesize - 1)
      tag_line_start = (body.rindex("\n") || -1) + 1
      tag_match = TAG_LINE.match(body.byteslice(tag_line_start..))
      unless tag_match
        raise ManifestRefused, "its last line is not \"tag\", one space and " \
                               "64 lowercase hex digits"
      end
      [text.byteslice(0, tag_line_start), [tag_match[1]].pack("H*")]
    end
    private_class_method :split_tag

    # The second stage: the Manifest the bytes before the tag line hold,
    # the version line and then each key of MANIFEST_KEYS, once and in
    # order, each value by its own rule. Raises ManifestRefused naming
    # the line and the rule.
    def self.parse_values(tagged)
      lines = tagged.split("\n", -1)
      # tagged ends in a line feed, which leaves an empty last element.
      lines.pop
      unless lines.first == MANIFEST_VERSION_LINE
        raise ManifestRefused, "line 1 is not \"#{MANIFEST_VERSION_LINE}\""
      end
      unless lines.size == MANIFEST_KEYS.size + 1
        raise ManifestRefused, "it has #{lines.size} lines before its tag " \
                               "line, not #{MANIFEST_KEYS.size + 1}"
      end

      values = MANIFEST_KEYS.each_with_index.to_h do |key, index|
        found_key, value = lines[index + 1].split(/ /, 2)
        unless found_key == key && value
          raise ManifestRefused, "line #{index + 2} is not \"#{key} VALUE\""
        end
        [key, value]
      end
      manifest_from(values)
    end
    private_class_method :parse_values

    def self.manifest_from(values)
      %w[image-sha256 guest-config-sha256].each do |key|
        next if values[key].match?(HEX_SHA256)

        raise ManifestRefused, "#{key} is not 64 lowercase hex digits"
      end
      clock = values["guest-clock-end"]
      unless clock.match?(CLOCK_END_TEXT) &&
             Integer(clock, 10) < CLOCK_END_LIMIT_S
        raise ManifestRefused, "guest-clock-end is not decimal seconds " \
                               "below 2^31, without sign or leading zeros"
      end

      Manifest.new(image_sha256: values["image-sha256"],
                   guest_config_sha256: values["guest-config-sha256"],
                   guest_clock_end_s: Integer(clock, 10))
    end
    private_class_method :manifest_from

    # The image directory dir as an absolute path without symbolic links,
    # once this user owns it and it is private: no one else may read,
    # search or write it, since the image holds Thinking Machines
    # software and only its owner may change it between its check and
    # QEMU's open. Raises ManifestRefused.
    def self.real_directory(dir)
      real_dir = File.realpath(dir)
      what = "image directory #{Cm2fe.shown_path(real_dir)}"
      # A real path holds no symbolic link, so lstat sees the directory.
      stat = File.lstat(real_dir)
      check_user_owns(stat, what)
      unless (stat.mode & 0o077).zero?
        raise ManifestRefused, Kernel.format("%s is not private (mode " \
                                             "%04o); run chmod 700 on it",
                                             what, stat.mode & 0o7777)
      end
      real_dir
    rescue SystemCallError => e
      raise ManifestRefused, "image directory #{Cm2fe.shown_path(dir)}: " \
                             "#{Cm2fe.error_text(e)}"
    end

    # Raise ManifestRefused, naming what (the image or its directory),
    # unless stat belongs to this user and no one else can write it, so
    # that only the same user can change the image between its check and
    # QEMU's open.
    def self.check_user_owns(stat, what)
      raise ManifestRefused, "#{what} is not owned by you" \
        unless stat.uid == Process.euid
      return if (stat.mode & 0o022).zero?

      raise ManifestRefused, Kernel.format("%s is writable by others " \
                                           "(mode %04o)", what,
                                           stat.mode & 0o7777)
    end
    private_class_method :check_user_owns

    # The path of the image in the image directory dir, a real directory
    # (real_directory): the path hashed and the one QEMU is given. The
    # disk funnel (open_disk) refuses it if it is a symbolic link.
    def self.image_path(dir)
      File.join(dir, IMAGE_NAME)
    end

    # Open the disk at path, which QEMU opens after this check, and yield
    # the open file and its File::Stat; what names the disk in a refusal.
    # The disk must be a file of its own directory: the open does not
    # follow a symbolic link, which could name a file in a directory
    # others can change. The open descriptor must be this user's,
    # writable by no one else (check_user_owns). Raises ManifestRefused,
    # or Files::Refused.
    def self.open_disk(path, what, &block)
      Files.open_input(path, max_bytes: DISK_MAX_BYTES,
                             nofollow: true) do |file, stat|
        check_user_owns(stat, what)
        block.call(file, stat)
      end
    rescue Files::Refused => e
      raise unless e.open_error.is_a?(Errno::ELOOP)

      raise ManifestRefused, "#{what} is a symbolic link; a disk must be " \
                             "a file of its own directory"
    end
    private_class_method :open_disk

    # Check a session's disk at path before QEMU opens it: the disk
    # funnel's rules (open_disk) and the image header check. Raises
    # Refused naming the disk, ManifestRefused, or Files::Refused.
    def self.check_session_disk(path)
      what = "session disk #{Cm2fe.shown_path(path)}"
      open_disk(path, what) do |file, stat|
        check_header(file.read(HEADER_BYTES) || "".b, stat.size)
      end
    rescue Refused => e
      raise Refused, "#{what}: #{e.message}"
    end

    # The manifest's text in the image directory dir, read through the
    # input funnel, which refuses a file of more than MANIFEST_MAX_BYTES
    # before reading it. A missing manifest names the tools that write
    # one. Raises ManifestRefused, or Files::Refused.
    def self.read_manifest(dir)
      Files.read_input(File.join(dir, MANIFEST_NAME),
                       max_bytes: MANIFEST_MAX_BYTES)
    rescue Files::Refused => e
      raise unless e.open_error.is_a?(Errno::ENOENT)

      raise ManifestRefused, "image directory #{Cm2fe.shown_path(dir)} has " \
                             "no manifest: cm2-mkimage builds and seals " \
                             "images, and cm2-launcher image-seal seals one"
    end

    # Hash the image at path and check its header, in the same read, so
    # the bytes hashed are the bytes checked, on a file the disk funnel
    # opened (open_disk); interrupt is called after each piece hashed.
    # Returns the image's SHA-256 and its virtual size. Raises Refused
    # naming the image, ManifestRefused for a link, its owner or mode, or
    # Files::Refused.
    def self.hash_image(path, interrupt:)
      open_disk(path, "image #{Cm2fe.shown_path(path)}") do |file, stat|
        sha256, head = Files.sha256_open(file, path, max_bytes: DISK_MAX_BYTES,
                                                     interrupt: interrupt)
        [sha256, check_header(head, stat.size)]
      end
    rescue Refused => e
      raise Refused, "image #{Cm2fe.shown_path(path)}: #{e.message}"
    end

    # Hash the image at path and check its header (hash_image), and check
    # that it is the image manifest records. Returns its virtual size.
    # Raises ManifestRefused naming both hashes, or as hash_image does.
    def self.check_recorded_image(path, manifest, interrupt:)
      sha256, virtual_size = hash_image(path, interrupt: interrupt)
      return virtual_size if sha256 == manifest.image_sha256

      raise ManifestRefused, "image #{Cm2fe.shown_path(path)} has sha256 " \
                             "#{sha256}, but its manifest records " \
                             "#{manifest.image_sha256}"
    end

    # The image directory dir, checked as every launch checks it before
    # QEMU sees its image, each step only after the one before passed:
    # the manifest's tag under the per-user key, which must exist, before
    # any other line of the manifest is read; the image's hash against
    # the manifest's and its header, in one read; and the guest files'
    # hash against the manifest's. guest_config_sha256 is called for that
    # hash only then, so generating the files the launcher configuration
    # describes, which can fail, never hides a fault of the image. The
    # image is booted only with the guest files it was built for. env
    # locates the key; interrupt is called after each piece of the image
    # hashed. Returns the SealedImage. Raises ManifestRefused, Refused,
    # Files::Refused, Key::Error, or what guest_config_sha256 raises.
    def self.check_for_launch(dir, guest_config_sha256:, env:, interrupt:)
      real_dir = real_directory(dir)
      manifest_path = File.join(real_dir, MANIFEST_NAME)
      text = read_manifest(real_dir)
      key = load_launch_key(env)
      manifest = naming_manifest(manifest_path) { verify_manifest(text, key) }

      path = image_path(real_dir)
      virtual_size = check_recorded_image(path, manifest, interrupt: interrupt)
      generated_sha256 = guest_config_sha256.call
      unless manifest.guest_config_sha256 == generated_sha256
        raise ManifestRefused, "image #{Cm2fe.shown_path(path)} was built " \
                               "for guest files with hash " \
                               "#{manifest.guest_config_sha256}, but the " \
                               "launcher configuration generates " \
                               "#{generated_sha256}; rebuild the image " \
                               "with cm2-mkimage for this configuration"
      end

      SealedImage.new(dir: real_dir, path: path, sha256: manifest.image_sha256,
                      virtual_size: virtual_size, manifest: manifest)
    end

    # A launch reads the key and never creates one: a key made now could
    # verify no manifest.
    def self.load_launch_key(env)
      Key.load(create: false, env: env)
    rescue Key::Missing => e
      raise Key::Missing, "#{e.message}: images must be sealed or adopted " \
                          "first, with cm2-launcher image-seal"
    end
    private_class_method :load_launch_key
  end
end

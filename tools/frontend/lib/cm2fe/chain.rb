# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The backing chain of a disk that cm2-launcher session-import copies
# (design-frontend.md section 7.1).
#
# A qcow2 disk can name a backing file, which can name another, and
# qemu-img would open each by the name a header holds. The launcher walks
# the chain itself instead, keeps each file it checked open, and hands
# qemu-img the whole chain as one JSON name whose nodes name those open
# files as /dev/fd/N, descriptors qemu-img inherits, the last node's
# backing null. qemu-img then resolves no name a header holds, and reads
# the files the walk checked even if a path is replaced after the check.
#
# Each level, the source being level 0, is reached by a name: the source's
# as the user gave it, then each backing name resolved as QEMU resolves
# it. The name is resolved to a real path, which follows symbolic links;
# a path that is not a regular file is refused before it is opened, so a
# hostile backing name cannot make the walk open a device; the path is
# opened through the input funnel without following a link, so a link
# that appears there after the resolution is refused, and checked again
# on the open file. Its header is checked (Image.check_layer): qcow2,
# version 2 or 3, no external data file and no incompatible feature QEMU
# does not know. A backing name must be a plain local path, and is
# resolved as QEMU resolves it: an absolute name as it stands, a relative
# one against the directory of the name the image that holds it was
# reached by, the text before its last slash, with nothing collapsed
# (QEMU 11.1.2 block.c, path_combine). A backing format other than qcow2
# is refused, and every level must be qcow2 by its magic, so no raw file
# joins a chain. The same file twice, by device and inode, is a loop; a
# chain of more than LEVELS_MAX images is refused.

require "json"
require_relative "files"
require_relative "image"
require_relative "shown"

module Cm2fe
  module Chain
    LEVELS_MAX = 16

    # The descriptor at which qemu-img gets the source's file; each level
    # below it gets the next.
    FIRST_DESCRIPTOR = 3

    # One image of the chain: the name the walk reached it by, which the
    # next level's relative name is resolved against; its real path, for
    # the user to read; and the file the walk opened and checked, which
    # qemu-img reads.
    Link = Struct.new(:reached_name, :path, :file)

    # A chain the import will not copy; the message names the level, the
    # file and the reason.
    class Refused < StandardError
    end

    # Walk the chain from source, a path as the user gave it, and yield
    # its Links, source first, each file open; return the block's value.
    # Every file the walk opened is closed when the block ends, and when
    # the walk refuses the chain. Raises Refused.
    def self.walk(source)
      links = []
      collect(source, links)
      yield links
    ensure
      links.each { |link| link.file.close unless link.file.closed? }
    end

    # The JSON name that hands qemu-img the chain of links: a qcow2 node
    # per image, each with its file, the descriptor `descriptors` gives
    # it, and its backing, the next image's node. The nodes are built
    # from the last image up: its backing is null, and each image before
    # it takes the node built so far as its backing.
    def self.qemu_name(links)
      node = nil
      (links.size - 1).downto(0) do |index|
        file = { "driver" => "file",
                 "filename" => "/dev/fd/#{FIRST_DESCRIPTOR + index}" }
        node = { "driver" => "qcow2", "file" => file, "backing" => node }
      end
      "json:#{JSON.generate(node)}"
    end

    # The descriptors qemu-img gets: the source's file at
    # FIRST_DESCRIPTOR, each level below at the next.
    def self.descriptors(links)
      links.each_with_index.to_h do |link, index|
        [FIRST_DESCRIPTOR + index, link.file]
      end
    end

    # Append to links each level of the chain from source, its file open.
    def self.collect(source, links)
      # Names are bytes: a header's name has no encoding.
      reached_name = source.b
      unless reached_name.start_with?("/")
        reached_name = File.join(Dir.pwd.b, reached_name).b
      end
      seen = {}
      loop do
        level = links.size
        path = real_path(reached_name, level)
        file, stat = open_level(path, level)
        # Appended before any check of the level can refuse it, so that
        # walk closes this file too.
        links << Link.new(reached_name, path, file)
        identity = [stat.dev, stat.ino]
        if seen.key?(identity)
          raise Refused, "#{where(level, path)}: the chain loops: it is " \
                         "the file of level #{seen[identity]} again"
        end

        seen[identity] = level
        layer = read_layer(file, stat, level, path)
        return unless layer.backing_name

        if links.size == LEVELS_MAX
          raise Refused, "#{where(level, path)}: names a backing file, " \
                         "and a chain may hold at most #{LEVELS_MAX} images"
        end
        check_backing(layer, level, path)
        reached_name = resolve_backing_name(reached_name, layer.backing_name)
      end
    end
    private_class_method :collect

    def self.where(level, path)
      "level #{level} of the chain, #{Cm2fe.shown_path(path)}"
    end
    private_class_method :where

    def self.real_path(reached_name, level)
      File.realpath(reached_name)
    rescue SystemCallError => e
      raise Refused, "level #{level} of the chain, " \
                     "#{Cm2fe.shown_path(reached_name)}: " \
                     "#{Cm2fe.error_text(e)}"
    end
    private_class_method :real_path

    # The file at path, open, and its stat. A path that is not a regular
    # file is refused before open(2), which a device can act on; the
    # funnel opens without following a link and checks the open file
    # again, since the path can change between the two looks.
    def self.open_level(path, level)
      begin
        regular = File.lstat(path).file?
      rescue SystemCallError => e
        raise Refused, "#{where(level, path)}: #{Cm2fe.error_text(e)}"
      end
      raise Refused, "#{where(level, path)}: not a regular file" unless regular

      Files.open_input(path, max_bytes: Image::DISK_MAX_BYTES, nofollow: true)
    rescue Files::Refused => e
      raise Refused, "level #{level} of the chain: #{e.message}"
    end
    private_class_method :open_level

    # The checked header of file. The read leaves the file's offset where
    # it began, at 0, for qemu-img.
    def self.read_layer(file, stat, level, path)
      head = file.read(Image::LAYER_BYTES) || "".b
      file.rewind
      Image.check_layer(head, stat.size)
    rescue Image::Refused => e
      raise Refused, "#{where(level, path)}: fails the image-header " \
                     "check: #{e.message}"
    end
    private_class_method :read_layer

    # Refuse the backing file that layer, the header of the file at path,
    # names unless the walk may follow it: its name must be a plain local
    # path and its format, when the header names one, qcow2. QEMU takes a
    # colon before the first slash as a protocol prefix (block.c,
    # path_has_protocol), json: among them.
    def self.check_backing(layer, level, path)
      name = layer.backing_name
      colon = name.index(":")
      slash = name.index("/")
      if colon && (slash.nil? || colon < slash)
        kind = if name.start_with?("json:")
                 "a json: name"
               else
                 "a name with the protocol prefix " \
                   "#{Cm2fe.shown(name[0..colon])}"
               end
        raise Refused, "#{where(level, path)}: its backing name " \
                       "#{Cm2fe.shown(name)} is #{kind}, not a plain " \
                       "local path"
      end
      return if layer.backing_format.nil? || layer.backing_format == "qcow2"

      raise Refused, "#{where(level, path)}: names its backing file's " \
                     "format #{Cm2fe.shown(layer.backing_format)}, not qcow2"
    end
    private_class_method :check_backing

    # The name the next level is reached by: backing_name, held by the
    # image reached by reached_name, resolved as QEMU resolves it.
    def self.resolve_backing_name(reached_name, backing_name)
      return backing_name if backing_name.start_with?("/")

      reached_name[0..reached_name.rindex("/")] + backing_name
    end
    private_class_method :resolve_backing_name
  end
end

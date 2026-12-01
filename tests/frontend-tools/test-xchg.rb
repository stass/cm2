#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests for the exchange disk (tools/frontend/lib/cm2fe/xchg.rb) and its
# command, cm2-xchg:
#
# - fixed archives in both header forms, the pre-POSIX one laid out as
#   SunOS 4.1.4's tar was measured to write it (research survey section
#   12), and one case for each rule the strict reader enforces;
# - the writer's disk read back by the reader, and its label and headers
#   checked field by field;
# - property tests over random archives (random headers, ".." components,
#   links, huge sizes, duplicate paths, a missing end block, a rewritten
#   label): the reader never writes outside its staging directory, creates
#   nothing but regular files and directories, accepts every archive a
#   simple model of the rules accepts, with the model's contents, and
#   refuses every other;
# - cm2-xchg run as a command, including where it loads its library from.
#
# The archives are built here field by field, independently of the
# library's writer. CM2_XCHG_SEED and CM2_XCHG_CASES set the property
# tests' seed and number of cases.
#
#     ruby tests/frontend-tools/test-xchg.rb

require_relative "support"
require "cm2fe/xchg"
require "fileutils"
require "open3"
require "rbconfig"
require "tmpdir"

Xchg = Cm2fe::Xchg
XCHG_TOOL = File.join(TOOLS_DIR, "cm2-xchg")
EPOCH = 802_008_000 # 1995-06-01T12:00:00Z
BLOCK = 512
END_BLOCKS = ("\0" * (2 * BLOCK)).b.freeze

# ---- Fixtures ---------------------------------------------------------

# A tar header built field by field. form :pre_posix lays it out as SunOS
# 4.1.4's tar was measured to: no magic, octal fields led by spaces and
# ended by a space and a NUL (mode, owner, group) or by a space (size,
# time), the checksum as six characters, a NUL and a space, and bytes 257
# to 511 zero; the type byte is NUL. form :ustar lays it out as POSIX
# ustar: zero-padded octal fields ended by a NUL, the magic "ustar\0" and
# version "00"; the type byte is "0". overrides maps a byte offset to raw
# bytes written over the fields before the checksum is computed; checksum
# replaces the computed one.
def tar_header(name, size: 0, type: nil, mode: 0o644, form: :pre_posix,
               overrides: {}, checksum: nil)
  header = String.new("\0" * BLOCK, encoding: Encoding::BINARY)
  put = ->(offset, bytes) { header[offset, bytes.bytesize] = bytes.b }

  put.(0, name)
  if form == :pre_posix
    put.(100, format("%6o \0", mode))
    put.(108, format("%6o \0", 0))
    put.(116, format("%6o \0", 0))
    put.(124, format("%11o ", size))
    put.(136, format("%11o ", EPOCH))
    put.(156, type || "\0")
  else
    put.(100, format("%07o\0", mode))
    put.(108, format("%07o\0", 0))
    put.(116, format("%07o\0", 0))
    put.(124, format("%011o\0", size))
    put.(136, format("%011o\0", EPOCH))
    put.(156, type || "0")
    put.(257, "ustar\0")
    put.(263, "00")
  end
  overrides.each { |offset, bytes| put.(offset, bytes) }

  put.(148, " " * 8)
  put.(148, format("%6o\0 ", checksum || header.bytes.sum))
  header
end

# A file's header and its contents, padded to whole blocks.
def file_blocks(name, data, form: :pre_posix, **header_options)
  padding = "\0" * ((BLOCK - (data.bytesize % BLOCK)) % BLOCK)
  tar_header(name, size: data.bytesize, form:, **header_options) + data.b + padding
end

# A directory's header: a pre-POSIX one marks it by the trailing "/"
# alone, a ustar one also by type "5".
def directory_block(name, form: :pre_posix)
  tar_header(name, mode: 0o755, form:, type: form == :ustar ? "5" : nil)
end

# An image holding archive at the archive offset, with label (or zeros) in
# sector 0 and trailing after the archive.
def disk_image(archive, label: nil, trailing: "")
  image = String.new("\0" * Xchg::ARCHIVE_OFFSET, encoding: Encoding::BINARY)
  image[0, label.bytesize] = label if label
  image << archive.b << trailing.b
end

# What a directory holds, as a hash from relative path to :directory or
# the file's contents; anything else is recorded as its file type.
def tree(root)
  result = {}
  Dir.glob("**/*", File::FNM_DOTMATCH, base: root).sort.each do |path|
    next if File.basename(path) == "." || File.basename(path) == ".."

    stat = File.lstat(File.join(root, path))
    result[path] =
      if stat.directory? then :directory
      elsif stat.file? then File.binread(File.join(root, path))
      else stat.ftype.to_sym
      end
  end
  result
end

# Paths under root whose file type or mode the reader must never create:
# anything but a 0600 file or a 0700 directory.
def bad_modes(root)
  Dir.glob("**/*", base: root).filter_map do |path|
    stat = File.lstat(File.join(root, path))
    mode = stat.mode & 0o7777
    ok = (stat.file? && mode == 0o600) || (stat.directory? && mode == 0o700)
    "#{path} #{stat.ftype} #{format('%o', mode)}" unless ok
  end
end

# What unpacking one image did: the Xchg::Error raised (or nil), the tree
# extracted (nil if none), the paths in it with a mode or type the reader
# must never create, and the names left beside the disk.
UnpackResult = Data.define(:error, :tree, :wrong_modes, :left)

# Unpack image as dir/disk into dir/out, then remove dir/out again, so dir
# can be reused for the next image.
def unpack_in(dir, image)
  disk = File.join(dir, "disk")
  File.binwrite(disk, image)
  destination = File.join(dir, "out")
  error = raised(Xchg::Error) { Xchg.unpack(disk, destination) }
  extracted = File.directory?(destination) ? tree(destination) : nil
  wrong_modes = extracted ? bad_modes(destination) : []
  left = Dir.children(dir).sort - ["disk"]
  FileUtils.rm_rf(destination)
  UnpackResult.new(error:, tree: extracted, wrong_modes:, left:)
end

# Unpack image in a fresh directory of its own under work.
def unpack_image(work, image)
  Dir.mktmpdir("case-", work) { |dir| unpack_in(dir, image) }
end

work = Dir.mktmpdir("test-xchg-")
at_exit { FileUtils.rm_rf(work) }

# ---- The pre-POSIX form, as SunOS writes it ----------------------------

# "tar cvf /dev/rsd1a out" over three nested directories and two files, one
# of 1,501 bytes two directories down, wrote five headers, the directories
# first (research survey section 12). tar pads the archive to its
# 10,240-byte record; after it, the disk still holds what the host wrote
# there before, and the label sector holds whatever the guest left.
long_file = (0...1501).map { |i| (i * 7 % 251).chr }.join.b
sunos_archive =
  directory_block("out/") + directory_block("out/a/") +
  directory_block("out/a/b/") + file_blocks("out/a/b/long", long_file) +
  file_blocks("out/short", "hello\n") + END_BLOCKS
record_padding = "\0" * ((10_240 - (sunos_archive.bytesize % 10_240)) % 10_240)
stale_bytes = "stale archive from the host " * 400
result = unpack_image(work, disk_image(sunos_archive + record_padding,
                                       label: "\xff".b * 512,
                                       trailing: stale_bytes))
expected = {"out" => :directory, "out/a" => :directory,
            "out/a/b" => :directory, "out/a/b/long" => long_file,
            "out/short" => "hello\n"}
check("pre-POSIX archive from SunOS's tar extracts", result.error.nil? &&
      result.tree == expected,
      "error #{result.error&.message.inspect}, tree #{result.tree.inspect}")

# The fixture itself, checked against the measurement: a mode field of
# digits led by spaces and ended by a space and a NUL, a size field ended
# by a space, the checksum as six characters, a NUL and a space, a NUL
# type byte and zeros from byte 257 on.
header = tar_header("out/short", size: 6)
check("fixture: pre-POSIX fields as measured",
      header.byteslice(100, 8) == "   644 \0" &&
      header.byteslice(124, 12) == "          6 " &&
      header.byteslice(148, 8).match?(/\A[ 0-7]{6}\0 \z/) &&
      header.byteslice(156) == "\0" &&
      header.byteslice(257, 255) == "\0" * 255,
      header.inspect)

# ---- The ustar form ----------------------------------------------------

ustar_archive =
  directory_block("top/", form: :ustar) +
  file_blocks("top/data", "\x00\x01\xfe\xff".b * 200, form: :ustar) +
  directory_block("top/empty/", form: :ustar) +
  tar_header("top/empty-file", form: :ustar) + END_BLOCKS
result = unpack_image(work, disk_image(ustar_archive))
check("ustar archive extracts", result.error.nil? && result.tree == {
  "top" => :directory, "top/data" => "\x00\x01\xfe\xff".b * 200,
  "top/empty" => :directory, "top/empty-file" => ""
}, "error #{result.error&.message.inspect}, tree #{result.tree.inspect}")

# Directories marked one way only: type 5 without a trailing "/", and a
# ustar type 0 entry with one.
result = unpack_image(work, disk_image(
  tar_header("bare", mode: 0o755, form: :ustar, type: "5") +
  tar_header("slashed/", mode: 0o755, form: :ustar, type: "0") + END_BLOCKS
))
check("type 5 without a slash and type 0 with one are directories",
      result.error.nil? &&
      result.tree == {"bare" => :directory, "slashed" => :directory},
      "error #{result.error&.message.inspect}, tree #{result.tree.inspect}")

# A file whose parent directory has no entry: the reader makes it.
result = unpack_image(work, disk_image(file_blocks("p/q/r", "x") + END_BLOCKS))
check("missing parent directories are made", result.error.nil? &&
      result.tree == {"p" => :directory, "p/q" => :directory, "p/q/r" => "x"},
      result.error&.message)

# A directory entry for a directory the reader made, implicitly or by an
# earlier entry, is accepted.
result = unpack_image(work, disk_image(file_blocks("d/f", "1") +
                                       directory_block("d/") +
                                       directory_block("d/") + END_BLOCKS))
check("directory entries for directories already made", result.error.nil? &&
      result.tree == {"d" => :directory, "d/f" => "1"}, result.error&.message)

check("an empty archive extracts to an empty directory",
      unpack_image(work, disk_image(END_BLOCKS)).tree == {})

# A set-user-ID mode in the archive never reaches the host.
Dir.mktmpdir("modes-", work) do |dir|
  disk = File.join(dir, "disk")
  File.binwrite(disk, disk_image(directory_block("d/", form: :ustar) +
                                 file_blocks("d/x", "1", mode: 0o4755) +
                                 END_BLOCKS))
  destination = File.join(dir, "out")
  Xchg.unpack(disk, destination)
  wrong = bad_modes(destination)
  top_mode = File.stat(destination).mode & 0o7777
  check("files come out 0600 and directories 0700, whatever the archive says",
        wrong.empty? && top_mode == 0o700, [wrong, top_mode].inspect)
end

# ---- One case per rule of the strict reader -----------------------------

# Whether the host file system under work folds case, as macOS's usually
# does: there, names that differ only in case collide.
case_insensitive = Dir.mktmpdir("case-", work) do |dir|
  File.write(File.join(dir, "probe"), "")
  File.exist?(File.join(dir, "PROBE"))
end

# Each case: a name, the image, and a fragment of the diagnostic, which
# must name the rule broken. Nothing may be left behind.
deep_name = (["a"] * 33).join("/")
refusals = [
  ["a symbolic link", file_blocks("link", "", type: "2"), "type byte 0x32"],
  ["a hard link", file_blocks("link", "", type: "1"), "type byte 0x31"],
  ["a character device", file_blocks("dev", "", type: "3"), "type byte 0x33"],
  ["a block device", file_blocks("dev", "", type: "4"), "type byte 0x34"],
  ["a FIFO", file_blocks("fifo", "", type: "6"), "type byte 0x36"],
  ["a pax extension header", file_blocks("x", "", form: :ustar, type: "x"),
   "type byte 0x78"],
  ["a GNU long name", file_blocks("x", "", form: :ustar, type: "L"),
   "type byte 0x4c"],
  ["a \"..\" component", file_blocks("a/../b", "x"), "component"],
  ["a leading \"..\"", file_blocks("../escape", "x"), "component"],
  ["a \".\" component", file_blocks("a/./b", "x"), "component"],
  ["an empty component", file_blocks("a//b", "x"), "component"],
  ["two trailing slashes", directory_block("a//"), "component"],
  ["an absolute name", file_blocks("/tmp/escape", "x"), "absolute"],
  ["an empty name", file_blocks("", "x"), "empty"],
  ["a name of \"/\"", directory_block("/"), "empty"],
  ["33 components", file_blocks(deep_name, "x"), "more than 32"],
  ["a name filling its field", file_blocks("n" * 100, "x"),
   "not NUL-terminated"],
  ["a control byte in a name", file_blocks("a\nb", "x"), "printable"],
  ["a high byte in a name", file_blocks("caf\xe9".b, "x"), "printable"],
  ["a directory with contents", tar_header("d/", size: 512) + ("\0" * 512),
   "directory of size 512"],
  ["a type 5 directory with contents",
   tar_header("d", size: 1, form: :ustar, type: "5") + ("\0" * 512),
   "directory of size 1"],
  ["a bad checksum", tar_header("f", checksum: 1), "checksum"],
  ["a signed checksum",
   tar_header("caf\xe9", checksum: tar_header("caf\xe9").bytes.sum - 256),
   "checksum"],
  ["a non-octal size",
   tar_header("f", overrides: {124 => "         9x "}), "size field"],
  ["a size field without an end",
   tar_header("f", overrides: {124 => "000000000000"}), "size field"],
  ["an empty mode field", tar_header("f", overrides: {100 => "\0" * 8}),
   "mode field"],
  ["text after a numeric field's end",
   tar_header("f", overrides: {108 => "   0 \0x"}), "owner field"],
  ["a non-empty prefix",
   tar_header("f", form: :ustar, overrides: {345 => "dir"}), "prefix"],
  ["a file over 256 MiB",
   tar_header("big", size: Xchg::MAX_FILE_BYTES + 1), "over"],
  ["a duplicate file", file_blocks("f", "1") + file_blocks("f", "2"),
   "already exists"],
  ["a directory over a file", file_blocks("f", "1") + directory_block("f/"),
   "already exists"],
  ["a file under a file", file_blocks("f", "1") + file_blocks("f/g", "2"),
   "already exists"],
  ["a file over a directory", directory_block("d/") + file_blocks("d", "1"),
   "already exists"],
  ["names that differ only in case, on a case-insensitive host",
   file_blocks("f", "1") + file_blocks(case_insensitive ? "F" : "f", "2"),
   "already exists"]
]
refusals.each do |name, entries, fragment|
  result = unpack_image(work, disk_image(entries + END_BLOCKS))
  check("refuses #{name}", result.error&.message&.include?(fragment) &&
        result.left.empty?,
        "error #{result.error&.message.inspect}, left #{result.left}")
end

# The end of the archive.
result = unpack_image(work, disk_image(file_blocks("f", "1") + ("\0" * BLOCK)))
check("refuses an archive whose image ends after one end block",
      result.error&.message&.include?("past the end of the image"),
      result.error&.message)
result = unpack_image(work, disk_image(file_blocks("f", "1") + ("\0" * BLOCK) +
                                       file_blocks("g", "2") + END_BLOCKS))
check("refuses an end block not followed by a second",
      result.error&.message&.include?("not followed by a second"),
      result.error&.message)
result = unpack_image(work, disk_image(file_blocks("f", "1")))
check("refuses an archive with no end blocks",
      result.error&.message&.include?("past the end of the image"),
      result.error&.message)
truncated = disk_image(file_blocks("f", "x" * 2000) + END_BLOCKS)
result = unpack_image(work, truncated.byteslice(0, Xchg::ARCHIVE_OFFSET + 1024))
check("refuses contents running past the end of the image",
      result.error&.message&.include?("contents run past the end"),
      result.error&.message)
result = unpack_image(work, "\0".b * 4096)
check("refuses an image shorter than the archive offset",
      result.error&.message&.include?("past the end of the image"),
      result.error&.message)

# The entry limit, read without extracting: exactly MAX_ENTRIES pass, one
# more is refused before anything is written.
many = tar_header("e") * Xchg::MAX_ENTRIES
Dir.mktmpdir("limits-", work) do |dir|
  disk = File.join(dir, "disk")
  File.binwrite(disk, disk_image(many + END_BLOCKS))
  entries = File.open(disk, "rb") { |io| Xchg.read_archive(io, io.size) }
  check("reads #{Xchg::MAX_ENTRIES} entries", entries.size == Xchg::MAX_ENTRIES)

  File.binwrite(disk, disk_image(many + tar_header("e") + END_BLOCKS))
  error = raised(Xchg::Error) { Xchg.unpack(disk, File.join(dir, "out")) }
  check("refuses #{Xchg::MAX_ENTRIES + 1} entries",
        error&.message&.include?("more than #{Xchg::MAX_ENTRIES} entries") &&
        Dir.children(dir) == ["disk"], error&.message)
end

# Directories that no entry names count against the entry limit too: 400
# files, each 32 components deep under a top directory of its own, would
# create 12,800 files and directories. Nothing is written.
deep_files = (0...400).map do |i|
  tar_header((["t#{format('%03d', i)}"] + (["d"] * 30) + ["f"]).join("/"))
end
Dir.mktmpdir("implied-", work) do |dir|
  disk = File.join(dir, "disk")
  File.binwrite(disk, disk_image(deep_files.join + END_BLOCKS))
  error = raised(Xchg::Error) { Xchg.unpack(disk, File.join(dir, "out")) }
  check("refuses an archive implying more than #{Xchg::MAX_ENTRIES} " \
        "files and directories, before writing anything",
        error&.message&.include?("would create more than") &&
        Dir.children(dir) == ["disk"], error&.message)
end

# The total limit, on a sparse image: four files of 256 MiB reach 1 GiB,
# and a fifth byte goes over. The headers alone are read.
Dir.mktmpdir("total-", work) do |dir|
  disk = File.join(dir, "disk")
  File.open(disk, "wb") do |io|
    offset = Xchg::ARCHIVE_OFFSET
    4.times do |i|
      io.pwrite(tar_header("big#{i}", size: Xchg::MAX_FILE_BYTES), offset)
      offset += BLOCK + Xchg::MAX_FILE_BYTES
    end
    io.pwrite(file_blocks("one-more", "x") + END_BLOCKS, offset)
  end
  error = raised(Xchg::Error) { Xchg.unpack(disk, File.join(dir, "out")) }
  check("refuses files adding up to more than 1 GiB",
        error&.message&.include?("add up to more than") &&
        Dir.children(dir) == ["disk"], error&.message)
end

# An image that shrinks after its size was taken: a short read and a read
# past the end both become the "ended early" diagnostic.
Dir.mktmpdir("shrunk-", work) do |dir|
  disk = File.join(dir, "disk")
  File.binwrite(disk, "x" * 100)
  errors = File.open(disk, "rb") do |io|
    [raised(Xchg::Error) { Xchg.read_image(io, 512, 0) },
     raised(Xchg::Error) { Xchg.read_image(io, 512, 4096) }]
  end
  check("a short image is reported as ended early, never as EOFError",
        errors.all? { |e| e&.message&.include?("ended early") },
        errors.map { |e| e&.message }.inspect)
end

# Where failures are reported: a rule of the archive against the disk, a
# failure of the host file system against the destination.
Dir.mktmpdir("blame-", work) do |dir|
  disk_path = File.join(dir, "disk")
  File.binwrite(disk_path, disk_image(file_blocks("d/f", "1") + END_BLOCKS))
  destination = File.join(dir, "out")
  staging = File.join(dir, "staging")
  Dir.mkdir(staging, 0o500) # mkdir inside it fails with EACCES
  error = File.open(disk_path, "rb") do |disk|
    entries = Xchg.read_archive(disk, disk.size)
    raised(Xchg::Error) do
      Xchg.extract_entries(disk, entries, staging, disk_path:, destination:)
    end
  end
  File.chmod(0o700, staging)
  check("a host file system failure names the destination",
        error&.message&.start_with?("#{destination}: entry 1 \"d/f\": ") &&
        error.message.include?("Permission denied"), error&.message)

  result = unpack_in(dir, disk_image(file_blocks("f", "1") +
                                     file_blocks("f", "2") + END_BLOCKS))
  check("an archive naming a path twice names the disk",
        result.error&.message&.start_with?("#{disk_path}: entry 2 \"f\": "),
        result.error&.message)
end

# The destination and the disk.
Dir.mktmpdir("destination-", work) do |dir|
  disk = File.join(dir, "disk")
  File.binwrite(disk, disk_image(file_blocks("f", "1") + END_BLOCKS))
  existing = File.join(dir, "existing")
  Dir.mkdir(existing)
  error = raised(Xchg::Error) { Xchg.unpack(disk, existing) }
  check("refuses an existing destination, even an empty directory",
        error&.message&.include?("already exists") &&
        Dir.empty?(existing), error&.message)

  File.symlink("nowhere", File.join(dir, "dangling"))
  error = raised(Xchg::Error) { Xchg.unpack(disk, File.join(dir, "dangling")) }
  check("refuses a dangling symbolic link as the destination",
        error&.message&.include?("already exists"), error&.message)

  error = raised(Xchg::Error) { Xchg.unpack(disk, File.join(dir, "no/out")) }
  check("refuses a destination whose parent is missing", !error.nil?)

  error = raised(Xchg::Error) { Xchg.unpack(dir, File.join(dir, "out")) }
  check("refuses a directory as the disk",
        error&.message&.include?("not a regular file") ||
        error&.message&.include?("Is a directory"), error&.message)

  fifo = File.join(dir, "fifo")
  File.mkfifo(fifo)
  error = raised(Xchg::Error) { Xchg.unpack(fifo, File.join(dir, "out")) }
  check("refuses a FIFO as the disk without blocking",
        error&.message&.include?("not a regular file"), error&.message)
end

# ---- The writer --------------------------------------------------------

binary = (0..255).map(&:chr).join.b * 3
members = [
  Xchg::Directory.new(path: "top", mode: 0o755),
  Xchg::RegularFile.new(path: "top/empty", mode: 0o644, data: ""),
  Xchg::RegularFile.new(path: "top/block", mode: 0o644, data: "b" * 512),
  Xchg::RegularFile.new(path: "top/block-and-one", mode: 0o755,
                        data: "c" * 513),
  Xchg::RegularFile.new(path: "binary", mode: 0o600, data: binary),
  Xchg::RegularFile.new(path: "n" * 99, mode: 0o644, data: "long name"),
  Xchg::Directory.new(path: "n" * 98, mode: 0o755)
]
(1..32).each do |depth|
  members << Xchg::Directory.new(path: (["d"] * depth).join("/"), mode: 0o755)
end
Dir.mktmpdir("writer-", work) do |dir|
  disk = File.join(dir, "disk")
  Xchg.write_disk(disk, members)
  image = File.binread(disk)

  check("the writer chose the smallest disk, 1 MiB",
        image.bytesize == Xchg::MIB, image.bytesize)

  label = image.byteslice(0, 512)
  words = label.unpack("n256")
  check("label: magic 0xDABE and an XOR checksum",
        words[254] == 0xDABE && words.reduce(0, :^).zero?)
  check("label: 8 physical cylinders, 6 data, 2 alternate, 8 heads, " \
        "32 sectors, 3600 rpm, interleave 1",
        label.unpack1("n", offset: 422) == 8 &&
        label.unpack1("n", offset: 432) == 6 &&
        label.unpack1("n", offset: 434) == 2 &&
        label.unpack1("n", offset: 436) == 8 &&
        label.unpack1("n", offset: 438) == 32 &&
        label.unpack1("n", offset: 420) == 3600 &&
        label.unpack1("n", offset: 430) == 1)
  check("label: partition a from cylinder 1 to the end, c the whole disk",
        label.unpack("N16", offset: 444) ==
          [1, 5 * 256, 0, 0, 0, 6 * 256] + ([0] * 10))
  check("label: its text names the geometry",
        label.byteslice(0, 128).delete("\0") ==
          "cm2 exchange cyl 6 alt 2 hd 8 sec 32")
  check("the disk between the label and the archive is zero",
        image.byteslice(512, Xchg::ARCHIVE_OFFSET - 512).count("\0") ==
          Xchg::ARCHIVE_OFFSET - 512)

  first = image.byteslice(Xchg::ARCHIVE_OFFSET, BLOCK)
  check("ustar header: name, magic, version, owner, group, mode, time, type",
        first.byteslice(0, 100).delete("\0") == "top/" &&
        first.byteslice(257, 8) == "ustar\x0000" &&
        first.byteslice(100, 8) == "0000755\0" &&
        first.byteslice(108, 8) == "0000000\0" &&
        first.byteslice(116, 8) == "0000000\0" &&
        first.byteslice(136, 12) == format("%011o\0", EPOCH) &&
        first.byteslice(156) == "5" &&
        first.byteslice(345, 155) == "\0" * 155,
        first.inspect)
  stored = first.byteslice(148, 8)
  summed = first.bytes.sum - stored.bytes.sum + (8 * 32)
  check("ustar header: checksum as six digits, a NUL and a space",
        stored == format("%06o\0 ", summed), stored.inspect)

  archive_bytes = Xchg.plan_archive(members)
  archive_end = Xchg::ARCHIVE_OFFSET + archive_bytes
  check("every byte after the archive is zero",
        image.byteslice(archive_end - 1024, 1024) == END_BLOCKS &&
        image.byteslice(archive_end..).count("\0") ==
          image.bytesize - archive_end)

  # bsdtar, as research survey section 12 used it, is a second reader of
  # the writer's archive, independent of this library.
  archive_file = File.join(dir, "archive.tar")
  File.binwrite(archive_file, image.byteslice(Xchg::ARCHIVE_OFFSET,
                                              archive_bytes))
  listing, status = Open3.capture2e("tar", "-tf", archive_file)
  names = members.map do |m|
    m.is_a?(Xchg::Directory) ? "#{m.path}/" : m.path
  end
  check("tar lists the writer's archive", status.success? &&
        listing.lines.map(&:chomp) == names, listing.lines.first(3))

  destination = File.join(dir, "out")
  Xchg.unpack(disk, destination)
  expected = members.to_h do |m|
    [m.path, m.is_a?(Xchg::Directory) ? :directory : m.data]
  end
  check("writer to reader: the tree comes back as written",
        tree(destination) == expected,
        (tree(destination).to_a - expected.to_a).first(3).inspect)
end

# The smallest disk: partition a of a 1 MiB disk holds 655,360 bytes, so a
# file of 653,824 bytes (plus its header and the two end blocks) fills it.
fits = 655_360 - (3 * BLOCK)
[[fits, 1], [fits + 1, 2]].each do |size, disk_mib|
  member = Xchg::RegularFile.new(path: "f", mode: 0o644, data: "x" * size)
  check("an archive with a #{size}-byte file needs #{disk_mib} MiB",
        Xchg.smallest_disk_mib(Xchg.plan_archive([member])) == disk_mib)
end

writer_refusals = [
  ["a member twice",
   [Xchg::RegularFile.new(path: "f", mode: 0o644, data: ""),
    Xchg::RegularFile.new(path: "f", mode: 0o644, data: "")], "repeats"],
  ["two files whose names differ only in case",
   [Xchg::RegularFile.new(path: "Foo", mode: 0o644, data: ""),
    Xchg::RegularFile.new(path: "foo", mode: 0o644, data: "")], "case"],
  ["two directories whose names differ only in case",
   [Xchg::Directory.new(path: "x", mode: 0o755),
    Xchg::Directory.new(path: "X", mode: 0o755)], "case"],
  ["a member before its directory",
   [Xchg::RegularFile.new(path: "d/f", mode: 0o644, data: ""),
    Xchg::Directory.new(path: "d", mode: 0o755)], "before its directory"],
  ["a \"..\" component",
   [Xchg::RegularFile.new(path: "../f", mode: 0o644, data: "")], "component"],
  ["a name of 100 bytes",
   [Xchg::RegularFile.new(path: "n" * 100, mode: 0o644, data: "")],
   "longer than 99"],
  ["a directory whose name with its slash has 100 bytes",
   [Xchg::Directory.new(path: "n" * 99, mode: 0o755)], "longer than 99"],
  ["a mode over 07777",
   [Xchg::RegularFile.new(path: "f", mode: 0o10000, data: "")], "mode"],
  ["a file over 256 MiB, before opening it",
   [Xchg::HostFile.new(path: "f", mode: 0o644, host_path: "/nonexistent",
                       size: Xchg::MAX_FILE_BYTES + 1)],
   "at most"]
]
writer_refusals.each do |name, refused_members, fragment|
  Dir.mktmpdir("writer-refusal-", work) do |dir|
    disk = File.join(dir, "disk")
    error = raised(Xchg::Error) { Xchg.write_disk(disk, refused_members) }
    check("the writer refuses #{name}",
          error&.message&.include?(fragment) && !File.exist?(disk),
          error&.message)
  end
end

Dir.mktmpdir("writer-size-", work) do |dir|
  disk = File.join(dir, "disk")
  big = [Xchg::RegularFile.new(path: "f", mode: 0o644, data: "x" * 700_000)]
  error = raised(Xchg::Error) { Xchg.write_disk(disk, big, disk_mib: 1) }
  check("the writer refuses an archive too large for the disk asked for",
        error&.message&.include?("does not fit") && !File.exist?(disk),
        error&.message)

  Xchg.write_disk(disk, big, disk_mib: 3)
  check("the writer makes a disk of the size asked for",
        File.size(disk) == 3 * Xchg::MIB)
  error = raised(Xchg::Error) { Xchg.write_disk(disk, big) }
  check("the writer refuses an existing disk and leaves it alone",
        error&.message&.include?("already exists") &&
        File.size(disk) == 3 * Xchg::MIB, error&.message)
end

# A host file is copied when the disk is written; one that no longer has
# the size planned fails the write halfway, and the disk is removed.
Dir.mktmpdir("writer-host-", work) do |dir|
  host_file = File.join(dir, "host")
  File.binwrite(host_file, "h" * 3000)
  disk = File.join(dir, "disk")
  members = [Xchg::RegularFile.new(path: "first", mode: 0o644, data: "1"),
             Xchg::HostFile.new(path: "host", mode: 0o644,
                                host_path: host_file, size: 3000)]
  Xchg.write_disk(disk, members)
  result = unpack_in(dir, File.binread(disk))
  check("a host file is copied into the disk",
        result.tree == {"first" => "1", "host" => "h" * 3000},
        result.error&.message)

  File.unlink(disk)
  File.binwrite(host_file, "h" * 10)
  error = raised(Xchg::Error) { Xchg.write_disk(disk, members) }
  check("a disk whose writing fails halfway is removed",
        error&.message&.include?("changed while") && !File.exist?(disk),
        error&.message)

  File.binwrite(host_file, "h" * 5000)
  error = raised(Xchg::Error) { Xchg.write_disk(disk, members) }
  check("a host file that grew is refused too",
        error&.message&.include?("changed while") && !File.exist?(disk),
        error&.message)

  # A file that grows while it is being copied: the copy itself takes the
  # planned size, so only the size checked afterwards can tell. The test
  # wraps IO.copy_stream to append to the file right after the copy,
  # inside the writer's copy step.
  File.binwrite(host_file, "h" * 3000)
  growing = true
  IO.singleton_class.prepend(Module.new do
    define_method(:copy_stream) do |*arguments|
      copied = super(*arguments)
      File.write(host_file, "appended", mode: "a") if growing
      copied
    end
  end)
  begin
    error = raised(Xchg::Error) { Xchg.write_disk(disk, members) }
  ensure
    growing = false # the wrapper stays, inert, for the rest of the run
  end
  check("a host file that grows during the copy is refused",
        error&.message&.include?("changed while") && !File.exist?(disk),
        error&.message)
end

# ---- Property tests over random archives -------------------------------

# The model: an independent statement of which archives the reader accepts
# and what it extracts. Every random choice is either good, from a pool
# that keeps every rule, or bad, breaking one rule on purpose. An archive
# with a bad choice must be refused; one without must extract to exactly
# the model's tree. The good names use lowercase components only, so a
# case-insensitive host file system cannot make two of them collide.
GOOD_COMPONENTS = %w[a b c d long-name_1 x.y].freeze
BAD_TYPES = %w[1 2 3 4 6 7 x g L K S A V].freeze

ArchiveCase = Data.define(:image, :bad, :tree)

# A random path for a fresh entry, as its components and a prefix ("/"
# for an absolute name); a bad choice adds its reason to bad. Some bad
# names aim at escape_targets, names that would land in the canary
# directory outside the case's directory.
def random_path(rng, bad, escape_targets)
  components = Array.new(1 + rng.rand(3)) { GOOD_COMPONENTS.sample(random: rng) }
  prefix = ""
  case rng.rand(100)
  when 0...5 then components[rng.rand(components.size)] = ".."
                  bad << "a .. component"
  when 5...7 then components[rng.rand(components.size)] = "."
                  bad << "a . component"
  when 7...9 then components[rng.rand(components.size)] = ""
                  bad << "an empty component"
  when 9...11 then prefix = "/"
                   bad << "an absolute name"
  when 11...13 then components[0] = "x#{rng.rand(2).zero? ? "\x01" : "\xff"}"
                    bad << "an unprintable name"
  when 13...14 then components = ["a"] * 33
                    bad << "33 components"
  when 14...15 then components = ["n" * 100]
                    bad << "a name filling its field"
  when 15...19 then target = escape_targets.sample(random: rng)
                    prefix = target.start_with?("/") ? "/" : ""
                    components = target.delete_prefix("/").split("/", -1)
                    bad << "a name aimed outside"
  end
  [components, prefix]
end

# One random entry appended to blocks, with the model updated: bad
# collects the reasons the archive must be refused, model the directories
# and files a good archive extracts.
def random_entry(rng, blocks, bad, model, history, escape_targets)
  form = rng.rand(2).zero? ? :pre_posix : :ustar
  # Now and then repeat an earlier entry's path, which only two
  # directories may share; a bad earlier path has made the archive bad
  # already.
  if !history.empty? && rng.rand(100) < 8
    components, directory = history.sample(random: rng)
    prefix = ""
  else
    directory = rng.rand(10) < 3
    components, prefix = random_path(rng, bad, escape_targets)
  end
  path = prefix + components.join("/")
  name = directory ? "#{path}/" : path

  size = directory ? 0 : rng.rand(0..1500)
  data = Random.new(rng.rand(1 << 30)).bytes(size)
  type = nil
  type = "5" if directory && form == :ustar
  overrides = {}
  wrong_checksum = false
  case rng.rand(100)
  when 0...6 then type = BAD_TYPES.sample(random: rng)
                  bad << "type #{type}"
  when 6...8 then size = Xchg::MAX_FILE_BYTES + 1 + rng.rand(1 << 30)
                  data = ""
                  bad << "a huge size"
  when 8...9 then size = 1 + rng.rand(100)
                  data = "z" * size
                  bad << "a directory with contents" if directory
  when 9...11 then wrong_checksum = true
                   bad << "a bad checksum"
  when 11...12 then overrides[100] = "  9 \0\0\0\0"
                    bad << "a non-octal mode"
  when 12...13 then overrides[345] = "p"
                    bad << "a prefix"
  end
  header = tar_header(name.b.byteslice(0, 100), size:, type:, form:,
                      overrides:)
  if wrong_checksum
    right = header.byteslice(148, 6).to_i(8)
    header = tar_header(name.b.byteslice(0, 100), size:, type:, form:,
                        overrides:, checksum: right + 1 + rng.rand(1000))
  end
  blocks << header << data.b << ("\0" * ((BLOCK - (data.bytesize % BLOCK)) % BLOCK))
  history << [components, directory]

  # The model of a good entry: parents become directories, a path already
  # taken by the other kind (or a second file) is a collision.
  (1...components.size).each do |depth|
    parent = components.first(depth).join("/")
    bad << "a file as a parent" if model[parent].is_a?(String)
    model[parent] = :directory
  end
  if directory
    bad << "a directory over a file" if model[path].is_a?(String)
    model[path] = :directory
  else
    bad << "a path twice" if model.key?(path)
    model[path] = data
  end
end

def random_case(rng, escape_targets)
  bad = []
  model = {}
  history = []
  blocks = []
  rng.rand(0..10).times do
    random_entry(rng, blocks, bad, model, history, escape_targets)
  end
  archive = blocks.join.b

  trailing = ""
  case rng.rand(100)
  when 0...80 then archive << END_BLOCKS
                   trailing = Random.new(rng.rand(1 << 30)).bytes(rng.rand(0..3000))
  when 80...87 then archive << ("\0" * BLOCK) << ("\xaa".b * BLOCK)
                    bad << "one end block"
  when 87...94 then bad << "no end blocks"
  else
    archive << END_BLOCKS
    archive = archive.byteslice(0, rng.rand(archive.bytesize))
    bad << "a truncated image"
  end
  label = rng.rand(10) < 3 ? Random.new(rng.rand(1 << 30)).bytes(512) : nil
  ArchiveCase.new(image: disk_image(archive, label:, trailing:), bad:,
                  tree: model)
end

# Each case unpacks in work/case; work/canary stands for everything
# outside it. The escape targets are names that would reach the canary:
# absolute, and through one or more "..".
seed = Integer(ENV.fetch("CM2_XCHG_SEED", "20261025"), 10)
cases = Integer(ENV.fetch("CM2_XCHG_CASES", "100"), 10)
rng = Random.new(seed)
canary = File.join(work, "canary")
case_dir = File.join(work, "case")
Dir.mkdir(canary)
Dir.mkdir(case_dir)
File.write(File.join(canary, "file"), "canary")
escape_targets = ["../canary/planted", "../../canary/planted",
                  "../../../planted", "a/../../canary/file",
                  "#{canary}/planted", "#{canary}/file"].select do |target|
  target.bytesize <= Xchg::MAX_NAME_BYTES
end

property_failures = []
accepted = 0
cases.times do |index|
  archive_case = random_case(rng, escape_targets)
  result =
    begin
      unpack_in(case_dir, archive_case.image)
    rescue StandardError => e
      property_failures << "case #{index}: #{e.class}: #{e.message}"
      next
    end
  outside = Dir.children(work).sort - %w[canary case]
  if !outside.empty? || tree(canary) != {"file" => "canary"}
    property_failures << "case #{index}: wrote outside its directory: " \
                         "#{outside.inspect} #{tree(canary).keys}"
  end
  unless result.wrong_modes.empty?
    property_failures << "case #{index}: created #{result.wrong_modes}"
  end
  if result.error
    unless result.left.empty?
      property_failures << "case #{index}: left #{result.left.inspect}"
    end
    if archive_case.bad.empty?
      property_failures << "case #{index}: refused a good archive: " \
                           "#{result.error.message}"
    end
    next
  end

  accepted += 1
  if !archive_case.bad.empty?
    property_failures << "case #{index}: accepted an archive with " \
                         "#{archive_case.bad.join(', ')}"
  elsif result.tree != archive_case.tree
    property_failures << "case #{index}: extracted #{result.tree.keys} " \
                         "instead of #{archive_case.tree.keys}"
  end
  if result.left != ["out"]
    property_failures << "case #{index}: left #{result.left.inspect}"
  end
end
check("#{cases} random archives (seed #{seed}): only refusals or the " \
      "model's tree, only 0600 files and 0700 directories, nothing " \
      "outside, nothing left on failure",
      property_failures.empty?, property_failures.first(5).join("\n"))
check("the random archives include accepted ones (#{accepted} of #{cases})",
      accepted >= cases / 20)

# ---- cm2-xchg ----------------------------------------------------------

# Run cm2-xchg with argv in dir, under the Ruby running this test;
# returns its output and status.
def run_tool(dir, *argv)
  Open3.capture3(RbConfig.ruby, XCHG_TOOL, *argv, chdir: dir)
end

# A failed run prints one diagnostic line, never an exception trace.
def one_line_diagnostic?(stderr)
  stderr.lines.size == 1 && stderr.start_with?("cm2-xchg: ") &&
    !stderr.include?(".rb:")
end

Dir.mktmpdir("tool-", work) do |dir|
  source = File.join(dir, "source")
  FileUtils.mkdir_p(File.join(source, "sub", "deeper"))
  File.write(File.join(source, "sub", "deeper", "file"), "inside\n")
  File.write(File.join(source, "script"), "#!/bin/sh\n")
  File.chmod(0o755, File.join(source, "script"))
  File.write(File.join(dir, "loose"), "loose\n")

  # Code planted in the current directory under the library's own name
  # must never load.
  FileUtils.mkdir_p(File.join(dir, "cm2fe"))
  File.write(File.join(dir, "cm2fe", "xchg.rb"), "abort 'PLANTED'\n")

  _, err, status = run_tool(dir, "pack", "-o", "disk", "source", "loose")
  check("cm2-xchg pack succeeds and loads no planted code",
        status.success? && err.empty?, err)

  image = File.binread(File.join(dir, "disk"))
  names_and_modes = []
  offset = Xchg::ARCHIVE_OFFSET
  loop do
    block = image.byteslice(offset, BLOCK)
    break if block == "\0" * BLOCK

    size = block.byteslice(124, 12).to_i(8)
    names_and_modes << [block.byteslice(0, 100).delete("\0"),
                        block.byteslice(100, 8).to_i(8)]
    offset += BLOCK + (((size + BLOCK - 1) / BLOCK) * BLOCK)
  end
  check("pack stores each argument under its last component, " \
        "directories first, executables 0755, other files 0644",
        names_and_modes == [["source/", 0o755], ["source/script", 0o755],
                            ["source/sub/", 0o755],
                            ["source/sub/deeper/", 0o755],
                            ["source/sub/deeper/file", 0o644],
                            ["loose", 0o644]],
        names_and_modes.inspect)

  _, err, status = run_tool(dir, "unpack", "disk", "out")
  check("cm2-xchg unpack extracts what pack wrote",
        status.success? && tree(File.join(dir, "out")) == {
          "loose" => "loose\n", "source" => :directory,
          "source/script" => "#!/bin/sh\n", "source/sub" => :directory,
          "source/sub/deeper" => :directory,
          "source/sub/deeper/file" => "inside\n"
        }, err)

  _, err, status = run_tool(dir, "pack", "-B", "2", "-o", "disk2", "loose")
  check("pack -B sets the disk's size",
        status.success? && File.size(File.join(dir, "disk2")) == 2 * Xchg::MIB,
        err)

  File.symlink("loose", File.join(dir, "link"))
  _, err, status = run_tool(dir, "pack", "-o", "disk3", "link")
  check("pack refuses a symbolic link", status.exitstatus == 1 &&
        one_line_diagnostic?(err) && err.include?("not a regular file") &&
        !File.exist?(File.join(dir, "disk3")), err)

  _, err, status = run_tool(dir, "pack", "-o", "disk", "loose")
  check("pack refuses an existing disk", status.exitstatus == 1 &&
        one_line_diagnostic?(err) && err.include?("already exists"), err)
  _, err, status = run_tool(dir, "pack", "-o", "disk", "missing")
  check("pack refuses an existing disk before looking at the files",
        status.exitstatus == 1 && err.include?("disk: already exists"), err)

  FileUtils.mkdir_p([File.join(dir, "upper"), File.join(dir, "lower")])
  File.write(File.join(dir, "upper", "Name"), "1")
  File.write(File.join(dir, "lower", "name"), "2")
  _, err, status = run_tool(dir, "pack", "-o", "disk7", "upper/Name",
                            "lower/name")
  check("pack refuses names that differ only in case",
        status.exitstatus == 1 && one_line_diagnostic?(err) &&
        err.include?("case") && !File.exist?(File.join(dir, "disk7")), err)

  # Run once through the script's own "#!/usr/bin/env ruby" line, with
  # this test's Ruby first on PATH.
  path = "#{File.dirname(RbConfig.ruby)}:#{ENV.fetch('PATH', '')}"
  _, err, status = Open3.capture3({"PATH" => path}, XCHG_TOOL, "pack", "-o",
                                  "disk8", "loose", chdir: dir)
  check("cm2-xchg runs through its #! line", status.success?, err)

  _, err, status = run_tool(dir, "pack", "-o", "disk4", "loose", "./loose")
  check("pack refuses two arguments with one last component",
        status.exitstatus == 1 && one_line_diagnostic?(err), err)
  _, err, status = run_tool(dir, "pack", "-o", "disk4", "missing")
  check("pack names a missing file", status.exitstatus == 1 &&
        one_line_diagnostic?(err) && err.include?("missing: No such file"), err)
  _, err, status = run_tool(dir, "pack", "-o", "disk4", "bad\nname\e[2J")
  check("pack escapes control bytes of a path in its diagnostic",
        status.exitstatus == 1 && one_line_diagnostic?(err) &&
        err.include?('"bad\x0aname\x1b[2J": ') && !err.include?("\e"),
        err.inspect)
  Dir.mkdir(File.join(dir, "taken\nforged: ok"))
  _, err, status = run_tool(dir, "unpack", "disk", "taken\nforged: ok")
  check("unpack escapes control bytes of the destination",
        status.exitstatus == 1 && one_line_diagnostic?(err) &&
        err.include?('"taken\x0aforged: ok": already exists'), err.inspect)

  [["-B", "0"], ["-B", "1025"], ["-B", "1x"], ["-B", "1_0"],
   ["-B", " 2"]].each do |option|
    _, err, status = run_tool(dir, "pack", *option, "-o", "disk5", "loose")
    check("pack refuses #{option.join(' ').inspect}", status.exitstatus == 1 &&
          one_line_diagnostic?(err) && !File.exist?(File.join(dir, "disk5")),
          err)
  end
  _, err, status = run_tool(dir, "pack", "-B", "1", "-o", "disk5", "source", "disk")
  check("pack refuses an archive too large for -B", status.exitstatus == 1 &&
        one_line_diagnostic?(err) && err.include?("does not fit"), err)

  [[], ["pack"], ["pack", "-o", "disk6"], ["pack", "-x", "-o", "d", "f"],
   ["pack", "-o"], ["unpack", "disk"], ["unpack", "a", "b", "c"],
   ["list"]].each do |argv|
    _, err, status = run_tool(dir, *argv)
    check("usage error for #{argv.inspect}", status.exitstatus == 1 &&
          err.start_with?("usage: cm2-xchg pack"), err)
  end

  # Under a Ruby older than 3.2, such as macOS's /usr/bin/ruby, the
  # script still parses and says what it needs.
  old_ruby = "/usr/bin/ruby"
  old_version = nil
  if File.executable?(old_ruby)
    old_version, = Open3.capture2e(old_ruby, "-e", "print RUBY_VERSION")
  end
  if old_version && Gem::Version.new(old_version) < Gem::Version.new("3.2")
    _, err, status = Open3.capture3(old_ruby, XCHG_TOOL, "pack", "-o", "d9",
                                    "loose", chdir: dir)
    check("under Ruby #{old_version} the version guard explains the failure",
          status.exitstatus == 1 && err.include?("needs Ruby 3.2 or later"),
          err)
  else
    puts "skip: no Ruby older than 3.2 at #{old_ruby}"
  end

  hostile = disk_image(file_blocks("../escape", "x") + END_BLOCKS)
  File.binwrite(File.join(dir, "hostile"), hostile)
  _, err, status = run_tool(dir, "unpack", "hostile", "out2")
  check("unpack refuses a hostile disk with one line naming the entry " \
        "and the rule", status.exitstatus == 1 && one_line_diagnostic?(err) &&
        err.include?("entry 1 at byte 131072 \"../escape\"") &&
        err.include?("component") && !File.exist?(File.join(dir, "out2")) &&
        !File.exist?(File.join(dir, "escape")), err)

  File.binwrite(File.join(dir, "garbage"), Random.new(1).bytes(300_000))
  _, err, status = run_tool(dir, "unpack", "garbage", "out3")
  check("unpack refuses random bytes", status.exitstatus == 1 &&
        one_line_diagnostic?(err), err)
end

finish("test-xchg")

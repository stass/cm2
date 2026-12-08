# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of cm2-mkimage's payload library, cm2fe/payload.rb, without QEMU
# and without the archives: the SIMH tape reader on synthetic images
# (records, tape marks, failed reads, a truncated image, a wrong length),
# the base programs' checks and their addition to the runtime tree on a
# synthetic tar archive the host's tar extracts, the conf.c blocks'
# extraction and pin check on synthetic text, and the payload's modes
# and files. test-mkimage-build.rb builds a real image.

require_relative "support"
require "cm2fe/guest_config"
require "cm2fe/payload"
require "digest"
require "fileutils"
require "stringio"
require "tmpdir"

Payload = Cm2fe::Payload
Failed = Payload::Failed

# ---- the tape reader -------------------------------------------------------

# Items of a synthetic SIMH image.
def word(value) = [value].pack("V")
def record(fill) = word(512) + (fill * 512).b + word(512)
def tape_mark = word(0)
def failed_read = word(0xFFFF) * 2

# Copy tape file index of image; returns the bytes copied and the copy,
# or the Failed it raised.
def copy_tape(image, index: 2, max_bytes: 1 << 20)
  output = StringIO.new("".b)
  copied = Payload.copy_tape_file(StringIO.new(image.b), output,
                                  index:, max_bytes:)
  [copied, output.string]
rescue Failed => e
  e
end

image = record("a") + tape_mark + record("b") + tape_mark +
        record("c") + failed_read + record("d") + tape_mark +
        "anything after the file is not read"
copied, data = copy_tape(image)
check("tape file 2 is copied, a failed read as 512 zero bytes",
      copied == 1536 && data == ("c" * 512) + ("\0" * 512) + ("d" * 512),
      [copied, data&.bytesize].inspect)
copied, data = copy_tape(image, index: 0)
check("tape file 0 is copied alone", copied == 512 && data == "a" * 512,
      copied.inspect)
copied, data = copy_tape(record("a") + tape_mark + tape_mark + record("c") +
                         tape_mark, index: 1)
check("an empty tape file copies nothing", copied.zero? && data.empty?,
      copied.inspect)

{
  "an image that ends inside the file" =>
    [record("a") + tape_mark + tape_mark + record("c"), "ends at offset 1048"],
  "an image that ends before the file" =>
    [record("a") + tape_mark, "ends at offset 524"],
  "a record cut short" =>
    [tape_mark + tape_mark + word(512) + ("c" * 100), "offset 8 is cut short"],
  "a record without its closing length" =>
    [tape_mark + tape_mark + word(512) + ("c" * 512) + word(511),
     "offset 8 is cut short or lacks its closing length"],
  "a failed read without its second word" =>
    [tape_mark + tape_mark + word(0xFFFF) + word(512),
     "failed read at offset 8 lacks its second word"],
  "a record of another length" =>
    [tape_mark + tape_mark + word(1024) + ("c" * 1024) + word(1024),
     "holds a word other than a 512-byte record, a tape mark or a failed " \
     "read at offset 8"]
}.each do |name, (bad_image, message)|
  error = copy_tape(bad_image)
  check("#{name} is refused", error.is_a?(Failed) && error.message.include?(message),
        error.inspect)
end

error = copy_tape(tape_mark + tape_mark + record("c") + record("d") + tape_mark,
                  max_bytes: 1023)
check("a file that would pass its length is refused before the append",
      error.is_a?(Failed) && error.message.include?("passes 1023 bytes"),
      error.inspect)
error = copy_tape(tape_mark + tape_mark + record("c") + failed_read + tape_mark,
                  max_bytes: 1000)
check("a failed read's zero bytes count toward the length",
      error.is_a?(Failed) && error.message.include?("passes 1000 bytes"),
      error.inspect)

# ---- the conf.c blocks -------------------------------------------------------

conf_text = (1..10).map { |n| "line #{n}\n" }.join
lines_3_to_5 = "line 3\nline 4\nline 5\n"
block = Payload::ConfBlock.new(name: "the test block", first: 3, last: 5,
                               sha256: Digest::SHA256.hexdigest(lines_3_to_5))
check("a block is lines first to last, line feeds included",
      Payload.conf_block(conf_text, block) == lines_3_to_5)
error = raised(Failed) { Payload.conf_block(conf_text.sub("line 4", "line X"), block) }
check("a block whose hash differs is refused, by name",
      error&.message == "the driver kit's conf.c: lines 3 to 5 are not the " \
                        "test block", error.inspect)
error = raised(Failed) { Payload.conf_block("line 1\n", block) }
check("a block past the file's end is refused", !error.nil?, error.inspect)
check("the real blocks are pinned to their line ranges",
      [Payload::CONF_DECLARATIONS, Payload::CONF_CDEVSW_ENTRY].map do |pinned|
        [pinned.first, pinned.last]
      end == [[799, 811], [1345, 1349]])

entry = "    {\n\tcmopen,\t/*105*/\n    },\n"
check("the entry is renumbered 110",
      Payload.renumbered_entry(entry) == "    {\n\tcmopen,\t/*110*/\n    },\n")
error = raised(Failed) { Payload.renumbered_entry(entry.sub("105", "104")) }
check("an entry not commented 105 is refused", !error.nil?, error.inspect)

# ---- the base programs and the layout ------------------------------------------

Dir.mktmpdir("mkimage-payload-") do |dir|
  # A synthetic runtime file, written by the host's tar from files
  # named as the tape's are, with a leading "./".
  source = File.join(dir, "source")
  FileUtils.mkdir_p([File.join(source, "bin.sun4"), File.join(source, "etc.sun4")])
  File.write(File.join(source, "bin.sun4", "prog"), "a program\n")
  File.write(File.join(source, "etc.sun4", "daemon"), "a daemon\n")
  File.write(File.join(source, "etc.sun4", "other"), "not listed\n")
  archive = File.join(dir, "runtime-file.tar")
  Payload.run_tool("tar", ["-cf", archive, "-C", source, "./bin.sun4/prog",
                           "./etc.sun4/daemon", "./etc.sun4/other"],
                   log: File.join(dir, "tar.log"))
  members = [
    Payload::BaseMember.new(path: "bin.sun4/prog", mode: 0o755, bytes: 10,
                            sha256: Digest::SHA256.hexdigest("a program\n")),
    Payload::BaseMember.new(path: "etc.sun4/daemon", mode: 0o555, bytes: 9,
                            sha256: Digest::SHA256.hexdigest("a daemon\n"))
  ]

  base = File.join(dir, "base")
  Dir.mkdir(base)
  Payload.run_tool("tar", ["-xf", archive, "-C", base,
                           *members.map { |member| "./#{member.path}" }],
                   log: File.join(dir, "tar.log"))
  check("the host's tar extracts only the listed members",
        Dir.glob("**/*", base: base).sort ==
          %w[bin.sun4 bin.sun4/prog etc.sun4 etc.sun4/daemon])
  check("an extracted member of its size and hash passes",
        raised(Failed) { Payload.check_member(File.join(base, "bin.sun4/prog"), members[0]) }.nil?)

  {
    "a member of another size" =>
      [members[0].with(bytes: 11), "not a regular file of 11 bytes"],
    "a member with another hash" =>
      [members[0].with(sha256: "0" * 64), "its SHA-256 is not the recipe's #{'0' * 64}"],
    "a member the archive lacks" =>
      [members[0].with(path: "bin.sun4/missing"), "not in the runtime file"]
  }.each do |name, (member, message)|
    error = raised(Failed) { Payload.check_member(File.join(base, member.path), member) }
    check("#{name} is refused",
          error&.message == "base program #{member.path}: #{message}",
          error.inspect)
  end
  link = File.join(dir, "link")
  File.symlink(File.join(base, "bin.sun4/prog"), link)
  error = raised(Failed) { Payload.check_member(link, members[0]) }
  check("a symbolic link to the right bytes is refused",
        error&.message&.include?("not a regular file"), error.inspect)

  runtime = File.join(dir, "runtime")
  FileUtils.mkdir_p([File.join(runtime, "bin.sun4"), File.join(runtime, "etc.sun4"),
                     File.join(runtime, "include")])
  File.write(File.join(runtime, "bin.sun4", "prog"), "the runtime's own\n")
  error = raised(Failed) { Payload.add_base_members(base, runtime, members) }
  check("a base program the runtime tree holds too is refused, and " \
        "nothing moves",
        error&.message == "base program bin.sun4/prog is in the runtime " \
                          "tree too" &&
          File.exist?(File.join(base, "etc.sun4/daemon")), error.inspect)

  File.delete(File.join(runtime, "bin.sun4", "prog"))
  Payload.add_base_members(base, runtime, members)
  check("the base programs join the runtime tree",
        File.read(File.join(runtime, "bin.sun4", "prog")) == "a program\n" &&
          File.read(File.join(runtime, "etc.sun4", "daemon")) == "a daemon\n")

  File.write(File.join(runtime, "include", "header.h"), "/* a header */\n")
  File.chmod(0o777, File.join(runtime, "include", "header.h"))
  File.chmod(0o700, File.join(runtime, "include"))
  Payload.set_runtime_modes(runtime)
  modes = %w[bin.sun4/prog etc.sun4/daemon include/header.h include].to_h do |path|
    [path, File.stat(File.join(runtime, path)).mode & 0o7777]
  end
  check("programs are executable, other files not, directories 0755",
        modes == { "bin.sun4/prog" => 0o755, "etc.sun4/daemon" => 0o755,
                   "include/header.h" => 0o644, "include" => 0o755 },
        modes.inspect)
  File.write(File.join(runtime, "include", ".hidden"), "a dotfile\n")
  File.chmod(0o777, File.join(runtime, "include", ".hidden"))
  Payload.set_runtime_modes(runtime)
  check("a dotfile gets its mode too",
        (File.stat(File.join(runtime, "include", ".hidden")).mode & 0o777) == 0o644)
  File.symlink("header.h", File.join(runtime, "include", "link.h"))
  error = raised(Failed) { Payload.set_runtime_modes(runtime) }
  check("a runtime tree with a symbolic link is refused",
        error&.message&.include?("include/link.h"), error.inspect)

  check("base-modes lists each program's mode and path",
        Payload.base_modes(members) == "0755 bin.sun4/prog\n0555 etc.sun4/daemon\n")
  check("base-modes covers the recipe's 41 programs",
        Payload.base_modes.lines.size == 41 &&
          Payload::BASE_MEMBERS.map(&:path).uniq.size == 41)

  # The design's table of the base programs (design-frontend.md section
  # 6.9) and the recipe's must agree row for row.
  design = File.read(File.expand_path("../../docs/design-frontend.md", __dir__))
  table = design.scan(/^\| `((?:bin|etc)\.sun4\/[^`]+)` \| (0[0-7]{3}) \| ([\d,]+) \| `(\h{64})` \|$/)
                .map do |path, mode, bytes, sha256|
    Payload::BaseMember.new(path:, mode: Integer(mode, 8),
                            bytes: Integer(bytes.delete(","), 10), sha256:)
  end
  check("the design's table of base programs is the recipe's",
        table == Payload::BASE_MEMBERS, "#{table.size} rows in the design")

  config = File.join(dir, "config")
  files = [Cm2fe::GuestConfig::GuestFile.new("units", "cm0\n"),
           Cm2fe::GuestConfig::GuestFile.new("hostname", "cmfe\n")]
  Payload.write_guest_files(config, files)
  check("the guest files are written under their names, mode 0644",
        Dir.children(config).sort == %w[hostname units] &&
          File.read(File.join(config, "units")) == "cm0\n" &&
          (File.stat(File.join(config, "hostname")).mode & 0o777) == 0o644)

  error = raised(Failed) { Payload.run_tool("tar", ["-xf", File.join(dir, "missing.tar")], log: File.join(dir, "tar.log")) }
  check("a host tool that fails is reported, its diagnostics logged",
        error&.message&.start_with?("tar -xf failed") &&
          File.size(File.join(dir, "tar.log")).positive?, error.inspect)
  error = raised(Failed) { Payload.run_tool("cm2-no-such-tool", [], log: File.join(dir, "tar.log")) }
  check("a host tool that cannot start is reported",
        error&.message&.start_with?("cannot run cm2-no-such-tool"), error.inspect)

  listed = File.join(dir, "listed")
  Payload.run_tool("tar", ["-tf", archive], out: listed, log: File::NULL)
  check("a host tool's output goes to a new file of mode 0600",
        File.read(listed).lines.size == 3 &&
          (File.stat(listed).mode & 0o777) == 0o600)
  error = raised(Failed) { Payload.run_tool("tar", ["-tf", archive], out: listed, log: File::NULL) }
  check("an output file that exists is refused, and left as it was",
        error&.message&.include?("cannot create") &&
          File.read(listed).lines.size == 3, error.inspect)
  log_link = File.join(dir, "log-link")
  File.symlink(File.join(dir, "elsewhere.log"), log_link)
  error = raised(Failed) { Payload.run_tool("tar", ["-tf", archive], log: log_link) }
  check("a log that is a symbolic link is refused, and nothing is " \
        "written through it",
        error&.message&.include?("cannot open") &&
          !File.exist?(File.join(dir, "elsewhere.log")), error.inspect)
  error = raised(Failed) { Payload.check_member(File.join(base, "bin.sun4"), members[0]) }
  check("a directory in a base program's place is refused",
        error&.message&.include?("not a regular file"), error.inspect)
end

finish("test-mkimage-payload")

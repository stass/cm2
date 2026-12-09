# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of cm2-mkimage's payload library, cm2fe/payload.rb, without QEMU
# and without the archives: the SIMH tape reader on synthetic images
# (records, tape marks, failed reads, a truncated image, a wrong length),
# the base members' checks and their addition to the runtime tree on a
# synthetic tar archive the host's tar extracts, the conf.c blocks'
# extraction and pin check on synthetic text, the trees' modes and
# their merge, the recipe's tables, the drivers' templates and the
# resource file edit of the optional packages, and the payload's files.
# test-mkimage-build.rb builds a real image.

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
  FileUtils.mkdir_p([File.join(source, "bin.sun4"), File.join(source, "etc.sun4"),
                     File.join(source, "include", "cm")])
  File.write(File.join(source, "bin.sun4", "prog"), "a program\n")
  File.write(File.join(source, "etc.sun4", "daemon"), "a daemon\n")
  File.write(File.join(source, "etc.sun4", "other"), "not listed\n")
  File.write(File.join(source, "include", "cm", "head.h"), "/* the base */\n")
  archive = File.join(dir, "runtime-file.tar")
  Payload.run_tool("tar", ["-cf", archive, "-C", source, "./bin.sun4/prog",
                           "./etc.sun4/daemon", "./etc.sun4/other",
                           "./include/cm/head.h"],
                   log: File.join(dir, "tar.log"))
  members = [
    Payload::BaseMember.new(path: "bin.sun4/prog", mode: 0o755, bytes: 10,
                            sha256: Digest::SHA256.hexdigest("a program\n")),
    Payload::BaseMember.new(path: "etc.sun4/daemon", mode: 0o555, bytes: 9,
                            sha256: Digest::SHA256.hexdigest("a daemon\n")),
    Payload::BaseMember.new(path: "include/cm/head.h", mode: 0o644, bytes: 15,
                            sha256: Digest::SHA256.hexdigest("/* the base */\n"))
  ]

  base = File.join(dir, "base")
  Dir.mkdir(base)
  Payload.run_tool("tar", ["-xf", archive, "-C", base,
                           *members.map { |member| "./#{member.path}" }],
                   log: File.join(dir, "tar.log"))
  check("the host's tar extracts only the listed members",
        Dir.glob("**/*", base: base).sort ==
          %w[bin.sun4 bin.sun4/prog etc.sun4 etc.sun4/daemon include include/cm
             include/cm/head.h])
  check("an extracted member of its size and hash passes",
        raised(Failed) { Payload.check_member(File.join(base, "bin.sun4/prog"), members[0], "tape 1's runtime file") }.nil?)

  {
    "a member of another size" =>
      [members[0].with(bytes: 11), "not a regular file of 11 bytes"],
    "a member with another hash" =>
      [members[0].with(sha256: "0" * 64), "its SHA-256 is not the recipe's #{'0' * 64}"],
    "a member the archive lacks" =>
      [members[0].with(path: "bin.sun4/missing"), "missing"]
  }.each do |name, (member, message)|
    error = raised(Failed) { Payload.check_member(File.join(base, member.path), member, "tape 1's runtime file") }
    check("#{name} is refused",
          error&.message == "#{member.path} of tape 1's runtime file: #{message}",
          error.inspect)
  end
  link = File.join(dir, "link")
  File.symlink(File.join(base, "bin.sun4/prog"), link)
  error = raised(Failed) { Payload.check_member(link, members[0], "tape 1's runtime file") }
  check("a symbolic link to the right bytes is refused",
        error&.message&.include?("not a regular file"), error.inspect)

  runtime = File.join(dir, "runtime")
  FileUtils.mkdir_p([File.join(runtime, "bin.sun4"), File.join(runtime, "etc.sun4"),
                     File.join(runtime, "include")])
  File.write(File.join(runtime, "bin.sun4", "prog"), "the runtime's own\n")
  error = raised(Failed) { Payload.add_base_members(base, runtime, members) }
  check("a base program the runtime tree holds too is refused, and " \
        "nothing moves",
        error&.message == "base member bin.sun4/prog is in the runtime " \
                          "tree too" &&
          File.exist?(File.join(base, "etc.sun4/daemon")), error.inspect)

  File.delete(File.join(runtime, "bin.sun4", "prog"))
  Payload.add_base_members(base, runtime, members)
  check("the base members join the runtime tree, a header of the tape's " \
        "include/cm/ in the tree's include/",
        File.read(File.join(runtime, "bin.sun4", "prog")) == "a program\n" &&
          File.read(File.join(runtime, "etc.sun4", "daemon")) == "a daemon\n" &&
          File.read(File.join(runtime, "include", "head.h")) == "/* the base */\n")

  File.write(File.join(runtime, "include", "header.h"), "/* a header */\n")
  File.chmod(0o777, File.join(runtime, "include", "header.h"))
  File.chmod(0o700, File.join(runtime, "include"))
  Payload.set_tree_modes(runtime, Payload::PROGRAM_DIRS)
  modes = %w[bin.sun4/prog etc.sun4/daemon include/header.h include].to_h do |path|
    [path, File.stat(File.join(runtime, path)).mode & 0o7777]
  end
  check("programs are executable, other files not, directories 0755",
        modes == { "bin.sun4/prog" => 0o755, "etc.sun4/daemon" => 0o755,
                   "include/header.h" => 0o644, "include" => 0o755 },
        modes.inspect)
  File.write(File.join(runtime, "include", ".hidden"), "a dotfile\n")
  File.chmod(0o777, File.join(runtime, "include", ".hidden"))
  Payload.set_tree_modes(runtime, Payload::PROGRAM_DIRS)
  check("a dotfile gets its mode too",
        (File.stat(File.join(runtime, "include", ".hidden")).mode & 0o777) == 0o644)
  File.symlink("header.h", File.join(runtime, "include", "link.h"))
  error = raised(Failed) { Payload.set_tree_modes(runtime, Payload::PROGRAM_DIRS) }
  check("a runtime tree with a symbolic link is refused",
        error&.message&.include?("include/link.h"), error.inspect)

  check("base-modes lists each member's mode and path in the tree",
        Payload.base_modes(members) ==
          "0755 bin.sun4/prog\n0555 etc.sun4/daemon\n0644 include/head.h\n")
  check("base-modes covers the recipe's 41 programs and 31 headers",
        Payload::BASE_PROGRAMS.size == 41 && Payload::BASE_HEADERS.size == 31 &&
          Payload.base_modes.lines.size == 72 &&
          Payload::BASE_MEMBERS.map { |member| Payload.tree_path(member.path) }.uniq.size == 72 &&
          Payload::BASE_HEADERS.all? { |member| member.path.start_with?("include/cm/") })

  # The design's tables of the base programs and headers
  # (design-frontend.md section 6.9) and the recipe's must agree row for
  # row.
  design = File.read(File.expand_path("../../docs/design-frontend.md", __dir__))
  table = design.scan(/^\| `((?:bin\.sun4|etc\.sun4|include\/cm)\/[^`]+)` \| (0[0-7]{3}) \| ([\d,]+) \| `(\h{64})` \|$/)
                .map do |path, mode, bytes, sha256|
    Payload::BaseMember.new(path:, mode: Integer(mode, 8),
                            bytes: Integer(bytes.delete(","), 10), sha256:)
  end
  check("the design's tables of base programs and headers are the recipe's",
        table == Payload::BASE_MEMBERS, "#{table.size} rows in the design")

  # set_tree_modes on a tree of read-only directories, as the tapes'
  # tar archives make them: every directory, the top one included,
  # becomes 0755 and every file 0644 when no directory holds programs.
  tree = File.join(dir, "tree")
  FileUtils.mkdir_p(File.join(tree, "sub", "deeper"))
  File.write(File.join(tree, "sub", "deeper", "file.lisp"), "(the base)\n")
  File.write(File.join(tree, "top.lisp"), "(the top)\n")
  File.chmod(0o555, File.join(tree, "sub", "deeper"))
  File.chmod(0o555, File.join(tree, "sub"))
  File.chmod(0o555, tree)
  Payload.set_tree_modes(tree)
  modes = ["", "sub", "sub/deeper", "sub/deeper/file.lisp", "top.lisp"].to_h do |path|
    [path, File.stat(File.join(tree, path)).mode & 0o7777]
  end
  check("set_tree_modes opens read-only directories, the top one too",
        modes == { "" => 0o755, "sub" => 0o755, "sub/deeper" => 0o755,
                   "sub/deeper/file.lisp" => 0o644, "top.lisp" => 0o644 },
        modes.inspect)

  # merge_tree: a patch tree over the tree, as ARC611's copy goes over a
  # base release's.
  patch = File.join(dir, "patch")
  FileUtils.mkdir_p([File.join(patch, "sub", "deeper"), File.join(patch, "new", "dir")])
  File.write(File.join(patch, "sub", "deeper", "file.lisp"), "(the patch)\n")
  File.write(File.join(patch, "sub", "added.lisp"), "(added)\n")
  File.write(File.join(patch, "new", "dir", "file"), "(new)\n")
  Payload.merge_tree(patch, tree)
  check("merge_tree puts the patch's files over the tree's, adds the " \
        "others, and moves a new directory whole",
        File.read(File.join(tree, "sub", "deeper", "file.lisp")) == "(the patch)\n" &&
          File.read(File.join(tree, "sub", "added.lisp")) == "(added)\n" &&
          File.read(File.join(tree, "new", "dir", "file")) == "(new)\n" &&
          File.read(File.join(tree, "top.lisp")) == "(the top)\n" &&
          Dir.children(patch).sort == %w[sub] &&
          Dir.glob("**/*", base: patch).none? { |path| File.file?(File.join(patch, path)) })
  clash = File.join(dir, "clash")
  FileUtils.mkdir_p(File.join(clash, "top.lisp"))
  error = raised(Failed) { Payload.merge_tree(clash, tree) }
  check("merge_tree refuses a directory in a file's place",
        error&.message&.include?("\"top.lisp\": a file and a directory") &&
          File.file?(File.join(tree, "top.lisp")), error.inspect)
  File.symlink("top.lisp", File.join(patch, "link"))
  error = raised(Failed) { Payload.merge_tree(patch, tree) }
  check("merge_tree refuses a symbolic link",
        error&.message&.include?("\"link\", neither a file nor a directory") &&
          !File.symlink?(File.join(tree, "link")), error.inspect)

  # The tape files: each tape's image is in the table, each name is
  # given once, and the files the layout reads are there.
  check("each tape file names a tape image of the table, and a name once",
        Payload::TAPE_FILES.all? do |file|
          Payload::TAPE_IMAGES.any? { |tape| tape.number == file.tape }
        end && Payload::TAPE_FILES.map(&:name).uniq.size == Payload::TAPE_FILES.size &&
          %w[runtime-file cm-required examples bands cm-optional].all? do |name|
            Payload::TAPE_FILES.any? { |file| file.name == name }
          end)
  check("the bands are the four of research survey section 17.1, programs",
        Payload::BANDS.map(&:path) == %w[starlisp starlisp-ts starlisp-simulator lisp-paris] &&
          Payload::BANDS.all? { |band| band.mode == 0o755 })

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
        File.read(listed).lines.size == 4 &&
          (File.stat(listed).mode & 0o777) == 0o600)
  error = raised(Failed) { Payload.run_tool("tar", ["-tf", archive], out: listed, log: File::NULL) }
  check("an output file that exists is refused, and left as it was",
        error&.message&.include?("cannot create") &&
          File.read(listed).lines.size == 4, error.inspect)
  log_link = File.join(dir, "log-link")
  File.symlink(File.join(dir, "elsewhere.log"), log_link)
  error = raised(Failed) { Payload.run_tool("tar", ["-tf", archive], log: log_link) }
  check("a log that is a symbolic link is refused, and nothing is " \
        "written through it",
        error&.message&.include?("cannot open") &&
          !File.exist?(File.join(dir, "elsewhere.log")), error.inspect)
  error = raised(Failed) { Payload.check_member(File.join(base, "bin.sun4"), members[0], "tape 1's runtime file") }
  check("a directory in a base program's place is refused",
        error&.message&.include?("not a regular file"), error.inspect)
end

# ---- the optional packages ---------------------------------------------------

# Templates: each symbol is replaced wherever it occurs, a symbol that
# is the start of a longer one's name leaves the longer one alone, and a
# template that lacks a symbol is refused.
template = "set a=$A_SYM\nset ab=$AB_SYM\necho $A_SYM-$AB_SYM\n"
check("fill_template replaces each symbol wherever it occurs",
      Payload.fill_template(template, { "$A_SYM" => "/x", "$AB_SYM" => "y" }) ==
        "set a=/x\nset ab=y\necho /x-y\n")
error = raised(Failed) { Payload.fill_template(template, { "$C_SYM" => "z" }) }
check("fill_template refuses a template that lacks a symbol",
      error&.message == "the template lacks $C_SYM", error.inspect)
check("the C* and Prism drivers' symbols are TMC's, with the trees' paths",
      Payload::CSTAR_SYMBOLS.keys.sort ==
        %w[$ARCH_SYM $COMPILER_SYM $CSRTDIR_SYM $CSRT_SYM $CSTARH_SYM
           $CSVERSION_SYM $PARISDIR_SYM $PARISH_SYM $PARIS_SYM
           $PRISMDIR_SYM].sort &&
        Payload::CSTAR_SYMBOLS["$COMPILER_SYM"] == "/home/cs/bin/cstar" &&
        Payload::PRISM_SYMBOLS.keys.sort ==
          %w[$PRISM_DEFAULT_SYM $PRISM_DIR_SYM $X_DIR_SYM] &&
        Payload::PRISM_SYMBOLS["$PRISM_DIR_SYM"] == "/home/prism/prism_dir")

# Resources: the one line that sets the resource is replaced whole, and
# every other line is kept, a longer resource name and an X comment
# (a line starting with "!") included; a file that sets it on no line
# or on two is refused.
resources = "Prism.textFont:\t\t8x13\nPrism.helpDir:\t\t/proj/sde/doc/help\n" \
            "!Prism.helpDir:\t/old\nPrism.helpDirs:\tx\n"
check("set_resource replaces the resource's line alone",
      Payload.set_resource(resources, "Prism.helpDir", "/home/prism/help") ==
        "Prism.textFont:\t\t8x13\nPrism.helpDir: /home/prism/help\n" \
        "!Prism.helpDir:\t/old\nPrism.helpDirs:\tx\n")
error = raised(Failed) { Payload.set_resource(resources, "Prism.editor", "vi") }
check("set_resource refuses a file without the resource",
      error&.message == "the resource file sets Prism.editor on 0 lines, not 1",
      error.inspect)
error = raised(Failed) do
  Payload.set_resource("#{resources}Prism.helpDir: y\n", "Prism.helpDir", "z")
end
check("set_resource refuses a file that sets the resource twice",
      error&.message == "the resource file sets Prism.helpDir on 2 lines, not 1",
      error.inspect)
check("Prism's help directory is the image's support directory's help/",
      Payload::PRISM_HELP_DIR == "/home/prism/prism_dir1.2/help" &&
        Payload::PRISM_RESOURCES.path == "prism_dir1.2/app-defaults/Prism")

# The tapes' files: Bitsavers' burst members, by number, each pinned.
check("the optional tapes' files are their zips' burst members, each pinned",
      [Payload::CSTAR_FILES, Payload::PRISM_FILES].all? do |files|
        files.values.each_with_index.all? do |member, index|
          member.path.end_with?(format("/burst/%05d", index + 1)) &&
            member.sha256.match?(/\A\h{64}\z/) && (member.bytes % 512).zero?
        end
      end && Payload::GRAPHICS_RUNTIME.path == "graphics20/burst2/00002")
check("the Graphics members are the whole part's less two manual pages, " \
      "with the 20 CMSR headers",
      Payload::GRAPHICS_MEMBERS.size == 41 &&
        Payload::GRAPHICS_MEMBERS.uniq.size == 41 &&
        Payload::GRAPHICS_HEADERS.size == 20 &&
        (Payload::GRAPHICS_HEADERS - Payload::GRAPHICS_MEMBERS).empty? &&
        Payload::GRAPHICS_MEMBERS.none? { |path| path.include?("2tiff") ||
                                                 path.include?("tiff2") })
check("package-dirs names the trees, the X directory the drivers name " \
      "and the examples' directory",
      Payload.package_dirs == "/home/cs /home/cm-viz-rts-2005 /home/prism " \
                              "/usr/local/lib/X11R4 /home/examples\n" &&
        Payload.package_dirs.split.first == Payload::CSTAR_SYMBOLS["$CSRTDIR_SYM"].delete_suffix("/lib") &&
        Payload.package_dirs.split[3] == Payload::PRISM_SYMBOLS["$X_DIR_SYM"])
check("the C* header links are in the headers' release directory",
      Payload::CSTAR_HEADER_LINKS.all? { |path, _| path.start_with?("cs/6.0.3/") })

Dir.mktmpdir("mkimage-optional-") do |dir|
  # copy_tar_head: the head of an archive, ended by two zero records,
  # which the host's tar lists in full; an input shorter than the head is
  # refused, and so is one past its limit.
  source = File.join(dir, "source")
  Dir.mkdir(source)
  File.write(File.join(source, "first"), "kept\n")
  File.write(File.join(source, "second"), "cut\n")
  archive = File.join(dir, "whole.tar")
  Payload.run_tool("tar", ["-cf", archive, "--format", "ustar", "-C", source,
                           "./first", "./second"], log: File::NULL)
  head = File.join(dir, "head.tar")
  Payload.copy_tar_head(archive, head, 1024, max_bytes: File.size(archive))
  listed = File.join(dir, "listed")
  Payload.run_tool("tar", ["-tf", head], out: listed, log: File::NULL)
  check("copy_tar_head keeps the head and ends it as a tar archive",
        File.size(head) == 2048 && File.binread(head, 1024) == File.binread(archive, 1024) &&
          File.read(listed) == "./first\n")
  error = raised(Failed) do
    Payload.copy_tar_head(archive, File.join(dir, "long.tar"), File.size(archive) + 512,
                          max_bytes: File.size(archive))
  end
  check("copy_tar_head refuses an input shorter than the head",
        error&.message&.include?("holds fewer than"), error.inspect)
  error = raised(Failed) do
    Payload.copy_tar_head(archive, File.join(dir, "big.tar"), 512, max_bytes: 512)
  end
  check("copy_tar_head refuses an input past its limit",
        error.is_a?(Failed) && !File.exist?(File.join(dir, "big.tar")), error.inspect)

  # move_new_files moves every file, or none when a target exists.
  from = File.join(dir, "from")
  into = File.join(dir, "into")
  [from, into].each { |path| Dir.mkdir(path) }
  %w[a b].each { |name| File.write(File.join(from, name), name) }
  File.write(File.join(into, "b"), "kept")
  moves = %w[a b].map do |name|
    Payload::Move.new(from: File.join(from, name), to: File.join(into, name),
                      shown_name: "into/#{name}")
  end
  error = raised(Failed) { Payload.move_new_files(moves) }
  check("move_new_files moves nothing when a target exists",
        error&.message == "\"into/b\" is in the payload already" &&
          Dir.children(from).sort == %w[a b] && File.read(File.join(into, "b")) == "kept",
        error.inspect)
  File.delete(File.join(into, "b"))
  Payload.move_new_files(moves)
  check("move_new_files moves every file when no target exists",
        Dir.children(from).empty? && Dir.children(into).sort == %w[a b])

  # set_tree_modes with keep_executable keeps a program executable and
  # makes every other file 0644, whatever its other bits.
  tree = File.join(dir, "tree")
  FileUtils.mkdir_p(File.join(tree, "bin"))
  File.write(File.join(tree, "bin", "prog"), "")
  File.write(File.join(tree, "bin", "data"), "")
  File.chmod(0o700, File.join(tree, "bin", "prog"))
  File.chmod(0o666, File.join(tree, "bin", "data"))
  Payload.set_tree_modes(tree, keep_executable: true)
  check("set_tree_modes keeps the owner's executable bit with keep_executable",
        (File.stat(File.join(tree, "bin", "prog")).mode & 0o7777) == 0o755 &&
          (File.stat(File.join(tree, "bin", "data")).mode & 0o7777) == 0o644)
  Payload.set_tree_modes(tree)
  check("set_tree_modes makes every file 0644 without it",
        (File.stat(File.join(tree, "bin", "prog")).mode & 0o7777) == 0o644)
end

finish("test-mkimage-payload")

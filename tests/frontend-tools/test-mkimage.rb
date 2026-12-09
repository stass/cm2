# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of cm2-mkimage's command line, media directory, verify checks
# and build-info, without QEMU: the flag parser, take_media and
# copy_input, loaded from the tool itself, with small synthetic files
# identified against synthetic media; the verify step's reading of the
# guest's output, on synthetic console text; the inputs, cm2-qemu
# revision and hashes build-info records, from a synthetic installation;
# and the tool run as a program, which must refuse a bad command line, a
# media directory that lacks an input, an existing output and an output
# in a directory other users can change before it leaves anything beside
# the output. test-mkimage-payload.rb tests the payload library, and
# test-mkimage-build.rb builds a real image.

require_relative "support"
require "digest"
require "fileutils"
require "open3"
require "rbconfig"
require "stringio"
require "tmpdir"

MKIMAGE = File.join(TOOLS_DIR, "cm2-mkimage")
load MKIMAGE

CONFIG = File.join(TOOLS_DIR, "conf", "cm2-8k.conf")

# Run cm2-mkimage with argv in dir, under the Ruby running this test;
# returns its standard error and status.
def run_mkimage(dir, *argv)
  _, err, status = Open3.capture3(RbConfig.ruby, MKIMAGE, *argv, chdir: dir)
  [err, status]
end

# ---- the command line ----------------------------------------------------

request = parse_arguments(%w[-c conf -o out -m media -q qemu])
check("every option's value lands in the request",
      request == Request.new(config_path: "conf", output: "out",
                             qemu_dir: "qemu", media_dir: "media",
                             inputs: {}),
      request.inspect)

request = parse_arguments(%w[-cconf -oout -mmedia])
check("values may be attached to their letters",
      request.config_path == "conf" && request.output == "out" &&
        request.media_dir == "media" && request.qemu_dir.nil?,
      request.inspect)

{
  %w[-o out -m media] => "-c is required",
  %w[-c conf -m media] => "-o is required",
  %w[-c conf -o out] => "-m is required",
  %w[-c conf -o out -m media -x y] => "unknown option -x",
  %w[-c conf -o out -m media -C cd] => "unknown option -C",
  %w[-c conf -o out -m media -c again] => "-c given more than once",
  %w[-c conf -o out -m] => "-m needs a value",
  %w[-c conf -o out -m media extra] => "cm2-mkimage takes no operands",
  %w[-c conf -o out -m media --] => "unknown option --",
  ["-c", "conf", "-o", "out", "-m", "media", "-\xff".b] => 'unknown option -\xff',
  ["-c", "conf", "-o", "", "-m", "media"] => "-o names no directory",
  ["-c", "conf", "-o", "out", "-m", ""] => "-m names no directory"
}.each do |argv, message|
  error = raised(UsageError) { parse_arguments(argv) }
  check("#{Cm2fe.escaped(argv.join(' '))}: refused with #{message.inspect}",
        error&.message == message, error.inspect)
end

# ---- the verify step's checks ------------------------------------------------

# A Build whose guest files are those of a machine with two units, in the
# generator's form.
def two_unit_build
  build = Build.new(nil, "cmfe", "/nonexistent")
  files = [
    Cm2fe::GuestConfig::GuestFile.new(
      "kernel-config",
      "device\t\tcm0 at vme24d32 ? csr 0x800000 priority 3 vector cmintr 0x83\n" \
      "device\t\tcm1 at vme24d32 ? csr 0x810000 priority 3 vector cmintr 0x85\n"
    ),
    Cm2fe::GuestConfig::GuestFile.new("units", "cm0\ncm1\n")
  ]
  build.instance_variable_set(:@guest_files,
                              Cm2fe::GuestConfig::GuestFiles.new(files: files, sha256: "0"))
  build
end

# A console that answers run_command with output and status 0.
FakeDialogue = Struct.new(:output) do
  def run_checked(_command, _what, _limit_s = nil) = output
end

build = two_unit_build
boot = "SunOS Release 4.1.4 (CMFE) #1\r\r\nzs1 at  obio 0x0 pri 12\r\r\n" \
       "cm0 at vme24d32 0x800000 vec 0x83 \r\r\r\n" \
       "cm1 at vme24d32 0x810000 vec 0x85 \r\r\r\nroot on sd0a\r\n"
check("the attach lines of every unit pass",
      raised(Failed) { build.send(:check_attach_lines, boot) }.nil?)
error = raised(Failed) { build.send(:check_attach_lines, boot.sub("0x85", "0x87")) }
check("an attach line with another vector fails",
      error&.message&.include?("cm1 at 0x810000 vec 0x87"), error.inspect)
error = raised(Failed) do
  build.send(:check_attach_lines, boot.sub(/cm1 at[^\n]*\n/, ""))
end
check("a missing unit fails", !error.nil?, error.inspect)
check("only the last boot's attach lines count, after a reboot",
      raised(Failed) do
        build.send(:check_attach_lines, "#{boot}rebooting...\r\n#{boot}")
      end.nil?)
error = raised(Failed) { build.send(:check_attach_lines, "no banner\n") }
check("a boot without a banner fails",
      error&.message == "the boot printed no SunOS banner", error.inspect)

nodes = %w[cm cm00 cmi0 cmx0 cmi1 cmx1].map do |name|
  "crw-rw-rw-  1 root     110,   0 Jun  1 12:56 /dev/#{name}"
end
check("the device nodes of every unit pass",
      raised(Failed) do
        build.send(:check_device_nodes, FakeDialogue.new(nodes.join("\n")))
      end.nil?)
error = raised(Failed) do
  build.send(:check_device_nodes,
             FakeDialogue.new(nodes.join("\n").sub("110,   0 Jun  1 12:56 /dev/cmx1",
                                                   "111,   0 Jun  1 12:56 /dev/cmx1")))
end
check("a node of another major fails", !error.nil?, error.inspect)
error = raised(Failed) do
  build.send(:check_device_nodes, FakeDialogue.new(nodes.first(4).join("\n")))
end
check("a unit without nodes fails", !error.nil?, error.inspect)
error = raised(Failed) do
  build.send(:check_device_nodes, FakeDialogue.new("x" * 100_000))
end
check("a diagnostic shows a bounded tail of the guest's output",
      error && error.message.bytesize < 1000, error&.message&.bytesize.inspect)

check("cmlist listing the machine passes",
      raised(Failed) { build.send(:check_cmlist, FakeDialogue.new("CM2EMU\n")) }.nil?)
check("cmlist listing another machine fails",
      !raised(Failed) { build.send(:check_cmlist, FakeDialogue.new("OTHER\n")) }.nil?)

# ---- the media directory --------------------------------------------------

# Run the block and return what it wrote to $stderr.
def capture_stderr
  saved = $stderr
  $stderr = StringIO.new
  yield
  $stderr.string
ensure
  $stderr = saved
end

# A medium of the test's own: a file of contents, published as file.
def test_medium(name, file, contents, required:, known_bad: {})
  Cm2fe::Media::Medium.new(name: name, file: file, what: "the test's #{name}",
                           installs: "the test's #{name} software",
                           bytes: contents.bytesize,
                           sha256: Digest::SHA256.hexdigest(contents),
                           required: required,
                           url: "https://media.invalid/#{file}",
                           known_bad: known_bad)
end

# take_media over media in dir, copying into a new inputs directory:
# the copies it returned or the Failed it raised, what it printed, and
# the inputs directory.
def take_test_media(dir, media)
  inputs = Dir.mktmpdir("inputs-", File.dirname(dir))
  result = nil
  printed = capture_stderr do
    result = take_media(dir, inputs, media)
  rescue Failed => e
    result = e
  end
  [result, printed, inputs]
end

Dir.mktmpdir("mkimage-media-") do |tmp|
  root = File.realpath(tmp)
  originals = File.join(root, "originals")
  Dir.mkdir(originals)
  {
    "cd.iso" => "the CD's bytes\n", "base.zip" => "the base release's tapes\n",
    "extra.zip" => "an optional package\n", "bad.iso" => "the CD's bytez\n",
    "worse.iso" => "the CD's bytey\n", "notes.txt" => "something else entirely\n"
  }.each { |name, text| File.write(File.join(originals, name), text) }
  cd = test_medium("cd", "cd.iso", "the CD's bytes\n", required: true,
                   known_bad: { Digest::SHA256.hexdigest("the CD's bytez\n") =>
                                  "is the damaged copy" })
  base = test_medium("base", "base.zip", "the base release's tapes\n",
                     required: true)
  extra = test_medium("extra", "extra.zip", "an optional package\n",
                      required: false)
  media = [cd, base, extra]

  # The required inputs under other names, one through a symbolic link,
  # an unknown file, a directory and a dangling link; no optional input.
  dir = File.join(root, "one")
  Dir.mkdir(dir)
  File.symlink(File.join(originals, "cd.iso"), File.join(dir, "my-cd"))
  FileUtils.cp(File.join(originals, "base.zip"), File.join(dir, "tapes"))
  FileUtils.cp(File.join(originals, "notes.txt"), dir)
  Dir.mkdir(File.join(dir, "subdir"))
  File.symlink(File.join(root, "nowhere"), File.join(dir, "dangling"))
  found, printed, inputs = take_test_media(dir, media)
  check("inputs are known by size and hash, under any name and through " \
        "a symbolic link, and copied under their media's names",
        found.is_a?(Hash) && found.keys.sort == %w[base cd] &&
          File.read(found["cd"]) == "the CD's bytes\n" &&
          File.read(found["base"]) == "the base release's tapes\n" &&
          found.values.all? { |path| File.dirname(path) == inputs } &&
          Dir.children(inputs).sort == %w[base cd] &&
          (File.stat(found["cd"]).mode & 0o777) == 0o600,
        [found, printed])
  check("every other entry is ignored with one line that says why",
        printed.lines.grep(/ignoring/).sort ==
          ["cm2-mkimage: ignoring dangling: No such file or directory\n",
           "cm2-mkimage: ignoring notes.txt: not an input this tool knows\n",
           "cm2-mkimage: ignoring subdir: not a regular file\n"] &&
          printed.include?("cm2-mkimage: my-cd: the test's cd\n"),
        printed)
  check("an optional input the directory lacks is left out",
        !found.key?("extra") &&
          media_summary(found, media) ==
            ["installed from cd.iso: the test's cd software",
             "installed from base.zip: the test's base software",
             "not installed: the test's extra software, from extra.zip, " \
             "which the media directory lacks; it comes from " \
             "https://media.invalid/extra.zip"],
        media_summary(found, media).inspect)

  # A second copy, an optional input, a known bad copy beside the good
  # one, and a file of the right size and another hash.
  dir = File.join(root, "two")
  Dir.mkdir(dir)
  %w[cd.iso base.zip extra.zip bad.iso].each do |name|
    FileUtils.cp(File.join(originals, name), dir)
  end
  # Before cd.iso in name order, so that it is hashed first.
  FileUtils.cp(File.join(originals, "worse.iso"), File.join(dir, "a-worse.iso"))
  FileUtils.cp(File.join(originals, "base.zip"), File.join(dir, "copy.zip"))
  found, printed, inputs = take_test_media(dir, media)
  check("an optional input the directory holds is taken",
        found.is_a?(Hash) && found.keys.sort == %w[base cd extra] &&
          Dir.children(inputs).sort == %w[base cd extra],
        [found, printed])
  worse = Digest::SHA256.hexdigest("the CD's bytey\n")
  check("a second copy, a known bad copy and a file of another hash are " \
        "ignored, each with its reason, and their copies removed",
        printed.include?("ignoring copy.zip: the test's base came from base.zip " \
                         "already\n") &&
          printed.include?("ignoring bad.iso: is the damaged copy\n") &&
          printed.include?("ignoring a-worse.iso: #{cd.bytes} bytes, the size " \
                           "of the test's cd, but SHA-256 #{worse}, not its " \
                           "#{cd.sha256}\n"),
        printed)

  # A required input missing: refused before anything is copied, naming
  # its file, size, hash and address, and the cm2-fetch command.
  dir = File.join(root, "three")
  Dir.mkdir(dir)
  FileUtils.cp(File.join(originals, "cd.iso"), dir)
  error, printed, inputs = take_test_media(dir, media)
  check("a missing required input is refused before anything is copied, " \
        "with its file name, size, SHA-256 and address, and the cm2-fetch " \
        "command that downloads it",
        error.is_a?(Failed) &&
          error.message == "-m #{dir} lacks the inputs the build needs:\n" \
                           "  base.zip, the test's base: #{base.bytes} bytes, " \
                           "SHA-256 #{base.sha256}; from " \
                           "https://media.invalid/base.zip\n" \
                           "#{FETCH} -b #{dir} downloads them (without -b, " \
                           "the optional media too)" &&
          Dir.children(inputs).empty? && !printed.include?("cd.iso: "),
        [error, printed])

  # Only a known bad copy of a required input: refused once hashed.
  dir = File.join(root, "four")
  Dir.mkdir(dir)
  %w[bad.iso base.zip].each { |name| FileUtils.cp(File.join(originals, name), dir) }
  error, printed, inputs = take_test_media(dir, media)
  check("a required input whose only copy is bad is refused, its copy removed",
        error.is_a?(Failed) && error.message.include?("  cd.iso, the test's cd") &&
          printed.include?("ignoring bad.iso: is the damaged copy") &&
          Dir.children(inputs) == ["base"],
        [error, printed])

  # A file of a medium's size that cannot be opened is ignored, and the
  # medium taken from another file.
  dir = File.join(root, "five")
  Dir.mkdir(dir)
  FileUtils.cp(File.join(originals, "base.zip"), dir)
  FileUtils.cp(File.join(originals, "bad.iso"), File.join(dir, "a-locked.iso"))
  File.chmod(0o000, File.join(dir, "a-locked.iso"))
  FileUtils.cp(File.join(originals, "cd.iso"), dir)
  found, printed, = take_test_media(dir, media)
  File.chmod(0o600, File.join(dir, "a-locked.iso"))
  check("a file of a medium's size that cannot be opened is ignored with " \
        "the reason",
        found.is_a?(Hash) && found.keys.sort == %w[base cd] &&
          printed.include?("ignoring a-locked.iso: cannot open: Permission denied\n"),
        [found, printed])

  error = raised(ArgumentError) { take_media(dir, root, [cd, cd.with(name: "twin")]) }
  check("a table with two media of one size is refused before anything is read",
        error&.message == "two media of one size", error.inspect)

  error, = take_test_media(File.join(root, "missing"), media)
  check("a media directory that cannot be listed is refused",
        error&.message == "-m #{File.join(root, 'missing')}: cannot list: " \
                          "No such file or directory",
        error.inspect)

  check("the table names each input's file, size, hash and address, " \
        "needs the CD and the three archives, and has a stage for each " \
        "optional tape and an example directory for each third-party file",
        MEDIA.select(&:required).map(&:name) == %w[sunos-cd cmss61 cmss611 cmss612] &&
          MEDIA.reject(&:required).map(&:name) ==
            OPTIONAL_LAYOUTS.keys + Cm2fe::Payload::EXAMPLES.keys &&
          OPTIONAL_LAYOUTS.values.all? { |stage| Build.private_method_defined?(stage) } &&
          MEDIA.all? { |medium| medium.sha256.match?(/\A\h{64}\z/) && medium.bytes.positive? } &&
          MEDIA.map(&:bytes).uniq.size == MEDIA.size)
end

# ---- the steps' inputs and a failed build's directory --------------------

# The steps read only required media; an optional one has a stage of its
# own that checks for it.
build = Build.new(Request.new(config_path: nil, output: nil, qemu_dir: nil,
                              media_dir: nil, inputs: { "cmss61" => "copy" }),
                  "cmfe", "/nonexistent")
check("a step reads a required medium's copy",
      build.send(:input, "cmss61") == "copy")
error = raised(ArgumentError) { build.send(:input, "no-such-medium") }
check("a step cannot read a medium the table does not mark required",
      error&.message == "no-such-medium is not a required medium", error.inspect)

# The third-party programs: each file of the table goes to its own
# path, under its published name, and comes from an https address.
example_media = MEDIA.select { |medium| Cm2fe::Payload::EXAMPLES.key?(medium.name) }
check("each third-party file has its own path and an https address",
      example_media.map { |medium| [Cm2fe::Payload::EXAMPLES[medium.name], medium.file] }
                   .uniq.size == example_media.size &&
        example_media.all? do |medium|
          medium.url.start_with?("https://") && medium.url.end_with?("/#{medium.file}")
        end)

# add_example: a file is copied under its published name, an archive
# extracted, both into the program's directory of the payload's
# examples/; an archive's program keeps its executable bit, and nothing
# replaces a file already there.
Dir.mktmpdir("mkimage-examples-") do |tmp|
  work = File.join(tmp, "work")
  %w[logs scratch payload source].each { |dir| FileUtils.mkdir_p(File.join(work, dir)) }
  source = File.join(work, "source")
  FileUtils.mkdir_p(File.join(source, "PROG", "sub"))
  File.write(File.join(source, "PROG", "sub", "a.cs"), "a\n")
  File.write(File.join(source, "PROG", "run"), "#!/bin/sh\n")
  File.chmod(0o700, File.join(source, "PROG", "run"))
  archive = File.join(work, "prog.tgz")
  system("tar", "-czf", archive, "-C", source, "PROG", exception: true)
  plain = File.join(work, "plain-copy")
  File.write(plain, "text\n")
  File.chmod(0o600, plain)
  build = Build.new(nil, "cmfe", work)
  payload = File.join(work, "payload")
  scratch = File.join(work, "scratch")
  medium = ->(name) { MEDIA.find { |known| known.name == name } }
  build.send(:add_example, scratch, payload, medium.("starsim"), archive)
  build.send(:add_example, scratch, payload, medium.("starlisp-ts-guide"), plain)
  dir = File.join(payload, "examples", "starsim")
  mode = ->(path) { File.stat(File.join(dir, path)).mode & 0o7777 }
  check("add_example extracts an archive and copies a file into one directory",
        Dir.children(dir).sort == %w[PROG usrguide.txt] &&
          File.read(File.join(dir, "PROG", "sub", "a.cs")) == "a\n" &&
          File.read(File.join(dir, "usrguide.txt")) == "text\n" &&
          File.exist?(plain),
        Dir.children(dir).inspect)
  check("add_example gives files 0644, programs and directories 0755",
        mode.("usrguide.txt") == 0o644 && mode.("PROG/sub/a.cs") == 0o644 &&
          mode.("PROG/run") == 0o755 && mode.("PROG/sub") == 0o755 &&
          (File.stat(dir).mode & 0o7777) == 0o755,
        [mode.("usrguide.txt"), mode.("PROG/run")].inspect)
  File.write(File.join(dir, "PROG", "sub", "a.cs"), "kept\n")
  FileUtils.rm_rf(File.join(scratch, "example-starsim"))
  error = raised(Cm2fe::Payload::Failed) do
    build.send(:add_example, scratch, payload, medium.("starsim"), archive)
  end
  check("add_example refuses an archive entry the directory holds already",
        error&.message == "\"examples/starsim/PROG\" is in the payload already" &&
          File.read(File.join(dir, "PROG", "sub", "a.cs")) == "kept\n",
        error.inspect)
  FileUtils.rm_rf(File.join(scratch, "example-starlisp-ts-guide"))
  error = raised(Cm2fe::Payload::Failed) do
    build.send(:add_example, scratch, payload, medium.("starlisp-ts-guide"), plain)
  end
  check("add_example refuses a file the directory holds already",
        error&.message == "\"examples/starsim/usrguide.txt\" is in the payload already",
        error.inspect)
end

# A failed build's directory with the tapes' read-only directories, and a
# symbolic link to a directory outside it, which must keep its mode.
Dir.mktmpdir("mkimage-failed-") do |tmp|
  work = File.join(tmp, "work")
  FileUtils.mkdir_p(File.join(work, "prepare", "cm-optional", "deep"))
  outside = File.join(tmp, "outside")
  Dir.mkdir(outside, 0o500)
  File.symlink(outside, File.join(work, "prepare", "link"))
  File.chmod(0o555, File.join(work, "prepare", "cm-optional", "deep"))
  File.chmod(0o555, File.join(work, "prepare", "cm-optional"))
  make_removable(work)
  FileUtils.rm_rf(File.join(work, "prepare"))
  check("make_removable leaves a failed build's directory removable, and " \
        "follows no link",
        !File.exist?(File.join(work, "prepare")) &&
          (File.stat(outside).mode & 0o777) == 0o500)
  File.chmod(0o700, outside)
end

# ---- copy_input ----------------------------------------------------------

Dir.mktmpdir("mkimage-copy-") do |tmp|
  dir = File.realpath(tmp)
  good = File.join(dir, "good")
  File.write(good, "the pinned contents\n")
  copy = File.join(dir, "copy")
  sha256 = copy_input(good, File.size(good), copy)
  check("copy_input copies the file and returns the hash of what it copied",
        sha256 == Digest::SHA256.file(good).hexdigest &&
          File.binread(copy) == File.binread(good) &&
          (File.stat(copy).mode & 0o777) == 0o600)
  error = raised(Failed) { copy_input(good, File.size(good) + 1, File.join(dir, "c2")) }
  check("a file whose size changed since the listing is refused",
        error&.message == "#{good}: 20 bytes, not the 21 it had when the " \
                          "media directory was listed",
        error.inspect)
  error = raised(Failed) { copy_input(good, File.size(good) - 1, File.join(dir, "c3")) }
  check("a file that grew past its size is refused by the funnel's limit",
        error&.message&.include?("more than the 19-byte limit"), error.inspect)
  read_only = File.join(dir, "read-only")
  Dir.mkdir(read_only, 0o500)
  error = raised(Failed) { copy_input(good, File.size(good), File.join(read_only, "copy")) }
  check("a copy that cannot be written fails, naming the input",
        error&.message == "#{good}: cannot copy: Permission denied",
        error.inspect)
  File.chmod(0o700, read_only)
end

# ---- the tool as a program ---------------------------------------------------

# Under /tmp, since the tool refuses an output whose runs' socket paths
# would be too long, as they can be under macOS's TMPDIR. The tool names
# an output by its directory's real path, so the test does too.
Dir.mktmpdir("mkimage-", "/tmp") do |tmp|
  dir = File.realpath(tmp)
  # A media directory with one file of the CD's size and another hash:
  # it is ignored, and the build refused for want of every input.
  media = File.join(dir, "media")
  Dir.mkdir(media)
  missing = File.join(dir, "missing")
  lacks = "-m #{media} lacks the inputs the build needs:"

  # Every refusal is one diagnostic (and the usage for a bad command
  # line), exit status 1, and nothing beside the output.
  output = File.join(dir, "out", "image")
  Dir.mkdir(File.dirname(output))
  [
    [[], "-c is required"],
    [["-c", CONFIG, "-o", output, "-m", missing], "-m #{missing}: cannot list"],
    [["-c", CONFIG, "-o", output, "-m", media], lacks],
    [["-c", missing, "-o", output, "-m", media], "-c #{missing}: cannot open"],
    [["-c", CONFIG, "-o", File.join(dir, "o" * 100), "-m", media],
     "#{File.join(dir, "o" * 100)} is too long a name"]
  ].each do |argv, message|
    err, status = run_mkimage(dir, *argv)
    check("cm2-mkimage #{argv.join(' ')}: refused with #{message.inspect}",
          status.exitstatus == 1 &&
            err.start_with?("cm2-mkimage: #{message}") &&
            !err.include?(".rb:") &&
            Dir.children(File.dirname(output)).empty?,
          err)
  end
  err, = run_mkimage(dir, "-c", CONFIG, "-o", output, "-m", media)
  check("the refusal names each input the build needs, with its file, " \
        "size, SHA-256 and address, and no optional one",
        MEDIA.all? do |medium|
          err.include?("  #{medium.file}, #{medium.what}: #{medium.bytes} " \
                       "bytes, SHA-256 #{medium.sha256}; from #{medium.url}\n") ==
            medium.required
        end, err)
  check("the refusal ends with the cm2-fetch command that downloads them",
        err.end_with?("\n#{FETCH} -b #{media} downloads them (without -b, " \
                      "the optional media too)\n"),
        err)

  Dir.mkdir(output)
  err, status = run_mkimage(dir, "-c", CONFIG, "-o", output, "-m", media)
  check("an existing output is refused before the inputs are read",
        status.exitstatus == 1 &&
          err == "cm2-mkimage: #{output} exists\n" &&
          Dir.children(File.dirname(output)) == ["image"],
        err)

  # The output's directory, and each above it, must be one no other user
  # can change: the user's or root's, and writable by no one else unless
  # it is sticky, as /tmp is.
  shared = File.join(dir, "shared")
  Dir.mkdir(shared)
  File.chmod(0o777, shared)
  inner = File.join(shared, "inner")
  Dir.mkdir(inner, 0o700)
  [File.join(shared, "image"), File.join(inner, "image")].each do |out|
    err, status = run_mkimage(dir, "-c", CONFIG, "-o", out, "-m", media)
    check("an output under a directory others can write is refused: #{out}",
          status.exitstatus == 1 &&
            err == "cm2-mkimage: #{shared}: writable by other users " \
                   "(mode 0777), so the build's files in it would not be " \
                   "private\n" &&
            Dir.children(shared) == ["inner"] && Dir.children(inner).empty?,
          err)
  end
  File.chmod(0o1777, shared)
  err, status = run_mkimage(dir, "-c", CONFIG, "-o", File.join(shared, "image"),
                            "-m", media)
  check("an output in a sticky directory others can write is accepted",
        status.exitstatus == 1 && err.start_with?("cm2-mkimage: #{lacks}") &&
          Dir.children(shared) == ["inner"],
        err)
  linked = File.join(dir, "linked")
  File.symlink(inner, linked)
  err, status = run_mkimage(dir, "-c", CONFIG, "-o", File.join(linked, "image"),
                            "-m", media)
  check("an output is named by its directory's real path",
        status.exitstatus == 1 && err.start_with?("cm2-mkimage: #{lacks}") &&
          private_output(File.join(linked, "image")) == File.join(inner, "image"),
        err)
end

# ---- build-info ---------------------------------------------------------------

# build-info names the cm2-qemu revision only as the installation's
# REVISION gives it: one line of at most 25 lowercase letters, digits
# and hyphens, read through the file funnel within a small limit;
# anything else is recorded as unknown.
Dir.mktmpdir("mkimage-info-") do |work|
  share = File.join(work, "installation")
  Dir.mkdir(share)
  qemu = File.join(share, "qemu")
  firmware = File.join(share, "firmware")
  File.write(qemu, "the QEMU binary\n")
  File.write(firmware, "the firmware\n")
  File.write(File.join(work, SYMBOL_FILE), "the symbols\n")
  info_build = two_unit_build
  info_build.instance_variable_set(:@work, work)
  info_build.instance_variable_set(
    :@request, Request.new(config_path: CONFIG, output: nil, qemu_dir: nil,
                           media_dir: nil,
                           inputs: MEDIA.drop(1).to_h { |medium| [medium.name, "copy"] })
  )
  revision = File.join(share, "REVISION")
  {
    "bc0119c073b8\n" => "bc0119c073b8",
    "bc0119c073b8-dirty\n" => "bc0119c073b8-dirty",
    "unknown\n" => "unknown",
    "bc0119c073b8\nsecond line\n" => "unknown",
    "BC0119C073B8\n" => "unknown",
    "bc0119c073b8 \n" => "unknown",
    "#{'a' * 26}\n" => "unknown",
    "#{'a' * 100}\n" => "unknown",
    "" => "unknown",
    :missing => "unknown"
  }.each_with_index do |(contents, recorded), index|
    FileUtils.rm_f([revision, File.join(work, BUILD_INFO)])
    File.binwrite(revision, contents) unless contents == :missing
    installation = Cm2fe::Vector::Installation.new(
      dir: share, qemu: qemu, firmware: firmware, revision: revision
    )
    error = nil
    stderr = capture_stderr do
      error = raised(StandardError) { info_build.send(:write_build_info, installation) }
    end
    lines = error ? [] : File.read(File.join(work, BUILD_INFO)).lines(chomp: true)
    check("REVISION #{contents.inspect} is recorded as #{recorded}",
          error.nil? && lines.grep(/\Acm2-qemu /) == ["cm2-qemu #{recorded}"] &&
            lines.include?("qemu-sha256 #{Digest::SHA256.file(qemu).hexdigest}") &&
            lines.include?("firmware-sha256 " \
                           "#{Digest::SHA256.file(firmware).hexdigest}") &&
            (recorded != "unknown" || contents == "unknown\n" ||
             stderr.start_with?("cm2-mkimage: ")),
          "#{error.inspect} #{lines.inspect} #{stderr.inspect}")
    next unless index.zero?

    # The inputs, as the copies taken name them; one left out here.
    expected = ["not-installed sunos-cd solaris112sparc.iso",
                *MEDIA.drop(1).map { |medium| "input #{medium.name} #{medium.sha256} #{medium.file}" }]
    check("build-info names each input taken by its hash and file, and " \
          "each left out",
          lines.grep(/\A(?:input|not-installed) /) == expected, lines.inspect)
  end
end

finish("test-mkimage")

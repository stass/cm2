# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of cm2-mkimage's command line, input checks, verify checks and
# build-info, without QEMU: the flag parser and copy_input, loaded from
# the tool itself, with small synthetic files copied and checked against
# synthetic pins; the verify step's reading of the guest's output, on
# synthetic console text; the cm2-qemu revision and hashes build-info
# records, from a synthetic installation; and the tool run as a program,
# which must refuse a bad command line, a missing or wrong input, an
# existing output and an output in a directory other users can change
# before it leaves anything beside the output. test-mkimage-payload.rb
# tests the payload library, and test-mkimage-build.rb builds a real
# image.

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

request = parse_arguments(%w[-c conf -o out -C cd -q qemu -b b -t t -d d])
check("every option's value lands in the request",
      request == Request.new(config_path: "conf", output: "out",
                             qemu_dir: "qemu",
                             inputs: { "C" => "cd", "b" => "b", "t" => "t",
                                       "d" => "d" }),
      request.inspect)

request = parse_arguments(%w[-cconf -oout -Ccd -bb -tt -dd])
check("values may be attached to their letters",
      request.config_path == "conf" && request.output == "out" &&
        request.inputs == { "C" => "cd", "b" => "b", "t" => "t", "d" => "d" } &&
        request.qemu_dir.nil?,
      request.inspect)

ARCHIVES = %w[-b b -t t -d d].freeze
{
  %w[-o out -C cd] + ARCHIVES => "-c is required",
  %w[-c conf -C cd] + ARCHIVES => "-o is required",
  %w[-c conf -o out] + ARCHIVES => "-C is required",
  %w[-c conf -o out -C cd -t t -d d] => "-b is required",
  %w[-c conf -o out -C cd -b b -d d] => "-t is required",
  %w[-c conf -o out -C cd -b b -t t] => "-d is required",
  %w[-c conf -o out -C cd -x y] + ARCHIVES => "unknown option -x",
  %w[-c conf -o out -C cd -c again] + ARCHIVES => "-c given more than once",
  ARCHIVES + %w[-c conf -o out -C] => "-C needs a value",
  %w[-c conf -o out -C cd extra] + ARCHIVES => "cm2-mkimage takes no operands",
  %w[-c conf -o out -C cd --] + ARCHIVES => "unknown option --",
  ["-c", "conf", "-o", "out", "-C", "cd", "-\xff".b] => 'unknown option -\xff',
  ["-c", "conf", "-o", "", "-C", "cd", *ARCHIVES] => "-o names no directory"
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

# ---- the input checks ----------------------------------------------------

# Under /tmp, since the tool refuses an output whose runs' socket paths
# would be too long, as they can be under macOS's TMPDIR. The tool names
# an output by its directory's real path, so the test does too.
Dir.mktmpdir("mkimage-", "/tmp") do |tmp|
  dir = File.realpath(tmp)
  copies = File.join(dir, "copies")
  Dir.mkdir(copies)
  copy_count = 0
  # copy_input of path into a new file of copies: the Failed it raised,
  # or nil, and the copy's path.
  take = lambda do |letter, path, pin|
    copy_count += 1
    copy = File.join(copies, copy_count.to_s)
    [raised(Failed) { copy_input(letter, path, pin, copy) }, copy]
  end

  good = File.join(dir, "good")
  File.write(good, "the pinned contents\n")
  pin = Pin.new(what: "the test's file", bytes: File.size(good),
                sha256: Digest::SHA256.file(good).hexdigest,
                known_bad: {})

  error, copy = take.call("C", good, pin)
  check("the pinned file passes, and its copy holds its bytes",
        error.nil? && File.binread(copy) == File.binread(good) &&
          (File.stat(copy).mode & 0o777) == 0o600,
        error.inspect)

  link = File.join(dir, "link")
  File.symlink(good, link)
  error, = take.call("C", link, pin)
  check("a symbolic link to the pinned file is refused",
        error&.message == "-C #{link}: a symbolic link; give the file itself",
        error.inspect)

  same_size = File.join(dir, "same-size")
  File.write(same_size, "the pinned contentz\n")
  error, = take.call("C", same_size, pin)
  check("a file of the right size and another hash is refused",
        error&.message&.include?("SHA-256 " \
                                 "#{Digest::SHA256.file(same_size).hexdigest}" \
                                 ", not the #{pin.sha256} of the test's file"),
        error.inspect)

  bad_pin = pin.with(known_bad: {
                       Digest::SHA256.file(same_size).hexdigest =>
                         "is the known damaged copy"
                     })
  error, = take.call("C", same_size, bad_pin)
  check("a known bad copy is refused with its reason",
        error&.message == "-C #{same_size} is the known damaged copy",
        error.inspect)

  shorter = File.join(dir, "shorter")
  File.write(shorter, "short\n")
  error, = take.call("b", shorter, pin)
  check("a shorter file is refused by its size",
        error&.message == "-b #{shorter}: 6 bytes, not the #{pin.bytes} " \
                          "of the test's file",
        error.inspect)

  longer = File.join(dir, "longer")
  File.write(longer, "the pinned contents, and more\n")
  error, = take.call("t", longer, pin)
  check("a longer file is refused by its size",
        error&.message&.start_with?("-t #{longer}: ") &&
          error.message.include?("more than the #{pin.bytes}-byte limit"),
        error.inspect)

  missing = File.join(dir, "missing")
  error, = take.call("d", missing, pin)
  check("a missing file is refused",
        error&.message == "-d #{missing}: cannot open: No such file or " \
                          "directory",
        error.inspect)

  error, = take.call("C", dir, pin)
  check("a directory is refused",
        error&.message == "-C #{dir}: not a regular file", error.inspect)

  read_only = File.join(dir, "read-only")
  Dir.mkdir(read_only, 0o500)
  error = raised(Failed) do
    copy_input("C", good, pin, File.join(read_only, "copy"))
  end
  check("a copy that cannot be written fails, naming the input",
        error&.message == "-C #{good}: cannot copy: Permission denied",
        error.inspect)
  File.chmod(0o700, read_only)

  # The tool itself: every refusal is one diagnostic line (and the usage
  # for a bad command line), exit status 1, and nothing beside the output.
  output = File.join(dir, "out", "image")
  Dir.mkdir(File.dirname(output))
  # Each archive option names the short file. The inputs are checked in
  # the order -C, -b, -t, -d, so a refusal of -C comes first.
  archives = ["-b", shorter, "-t", shorter, "-d", shorter]
  [
    [[], "-c is required"],
    [["-c", CONFIG, "-o", output, "-C", missing, *archives],
     "-C #{missing}: cannot open"],
    [["-c", CONFIG, "-o", output, "-C", shorter, *archives],
     "-C #{shorter}: 6 bytes, not the #{PINNED['C'].bytes}"],
    [["-c", missing, "-o", output, "-C", shorter, *archives],
     "-c #{missing}: cannot open"],
    [["-c", CONFIG, "-o", File.join(dir, "o" * 100), "-C", shorter, *archives],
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

  Dir.mkdir(output)
  err, status = run_mkimage(dir, "-c", CONFIG, "-o", output, "-C", shorter,
                            *archives)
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
    err, status = run_mkimage(dir, "-c", CONFIG, "-o", out, "-C", missing,
                              *archives)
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
                            "-C", missing, *archives)
  check("an output in a sticky directory others can write is accepted",
        status.exitstatus == 1 &&
          err.start_with?("cm2-mkimage: -C #{missing}: cannot open") &&
          Dir.children(shared) == ["inner"],
        err)
  linked = File.join(dir, "linked")
  File.symlink(inner, linked)
  err, status = run_mkimage(dir, "-c", CONFIG, "-o", File.join(linked, "image"),
                            "-C", missing, *archives)
  check("an output is named by its directory's real path",
        status.exitstatus == 1 && err.start_with?("cm2-mkimage: -C ") &&
          private_output(File.join(linked, "image")) == File.join(inner, "image"),
        err)
end

# ---- build-info ---------------------------------------------------------------

# Run the block and return what it wrote to $stderr.
def capture_stderr
  saved = $stderr
  $stderr = StringIO.new
  yield
  $stderr.string
ensure
  $stderr = saved
end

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
                           inputs: {})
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
  }.each do |contents, recorded|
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
  end
end

finish("test-mkimage")

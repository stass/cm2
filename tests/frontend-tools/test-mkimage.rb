# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of cm2-mkimage's command line, input checks and verify checks,
# without QEMU: the flag parser and check_input, loaded from the tool
# itself, with small synthetic files checked against synthetic pins; the
# verify step's reading of the guest's output, on synthetic console text;
# and the tool run as a program, which must refuse a bad command line, a
# missing or wrong input and an existing output before it makes anything
# beside the output. test-mkimage-payload.rb tests the payload library,
# and test-mkimage-build.rb builds a real image.

require_relative "support"
require "digest"
require "fileutils"
require "open3"
require "rbconfig"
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

request = parse_arguments(%w[-c conf -o out -s cd -q qemu -b b -t t -d d])
check("every option's value lands in the request",
      request == Request.new(config_path: "conf", output: "out",
                             qemu_dir: "qemu",
                             inputs: { "s" => "cd", "b" => "b", "t" => "t",
                                       "d" => "d" }),
      request.inspect)

request = parse_arguments(%w[-cconf -oout -scd -bb -tt -dd])
check("values may be attached to their letters",
      request.config_path == "conf" && request.output == "out" &&
        request.inputs == { "s" => "cd", "b" => "b", "t" => "t", "d" => "d" } &&
        request.qemu_dir.nil?,
      request.inspect)

ARCHIVES = %w[-b b -t t -d d].freeze
{
  %w[-o out -s cd] + ARCHIVES => "-c is required",
  %w[-c conf -s cd] + ARCHIVES => "-o is required",
  %w[-c conf -o out] + ARCHIVES => "-s is required",
  %w[-c conf -o out -s cd -t t -d d] => "-b is required",
  %w[-c conf -o out -s cd -b b -d d] => "-t is required",
  %w[-c conf -o out -s cd -b b -t t] => "-d is required",
  %w[-c conf -o out -s cd -x y] + ARCHIVES => "unknown option -x",
  %w[-c conf -o out -s cd -c again] + ARCHIVES => "-c given more than once",
  ARCHIVES + %w[-c conf -o out -s] => "-s needs a value",
  %w[-c conf -o out -s cd extra] + ARCHIVES => "cm2-mkimage takes no operands",
  %w[-c conf -o out -s cd --] + ARCHIVES => "unknown option --",
  ["-c", "conf", "-o", "out", "-s", "cd", "-\xff".b] => 'unknown option -\xff',
  ["-c", "conf", "-o", "", "-s", "cd", *ARCHIVES] => "-o names no directory"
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
# would be too long, as they can be under macOS's TMPDIR.
Dir.mktmpdir("mkimage-", "/tmp") do |dir|
  good = File.join(dir, "good")
  File.write(good, "the pinned contents\n")
  pin = Pin.new(what: "the test's file", bytes: File.size(good),
                sha256: Digest::SHA256.file(good).hexdigest,
                known_bad: {})

  check("the pinned file passes",
        raised(Failed) { check_input("s", good, pin) }.nil?)

  same_size = File.join(dir, "same-size")
  File.write(same_size, "the pinned contentz\n")
  error = raised(Failed) { check_input("s", same_size, pin) }
  check("a file of the right size and another hash is refused",
        error&.message&.include?("SHA-256 " \
                                 "#{Digest::SHA256.file(same_size).hexdigest}" \
                                 ", not the #{pin.sha256} of the test's file"),
        error.inspect)

  bad_pin = pin.with(known_bad: {
                       Digest::SHA256.file(same_size).hexdigest =>
                         "is the known damaged copy"
                     })
  error = raised(Failed) { check_input("s", same_size, bad_pin) }
  check("a known bad copy is refused with its reason",
        error&.message == "-s #{same_size} is the known damaged copy",
        error.inspect)

  shorter = File.join(dir, "shorter")
  File.write(shorter, "short\n")
  error = raised(Failed) { check_input("b", shorter, pin) }
  check("a shorter file is refused by its size",
        error&.message == "-b #{shorter}: 6 bytes, not the #{pin.bytes} " \
                          "of the test's file",
        error.inspect)

  longer = File.join(dir, "longer")
  File.write(longer, "the pinned contents, and more\n")
  error = raised(Failed) { check_input("t", longer, pin) }
  check("a longer file is refused by its size",
        error&.message&.start_with?("-t #{longer}: ") &&
          error.message.include?("more than the #{pin.bytes}-byte limit"),
        error.inspect)

  missing = File.join(dir, "missing")
  error = raised(Failed) { check_input("d", missing, pin) }
  check("a missing file is refused",
        error&.message == "-d #{missing}: cannot open: No such file or " \
                          "directory",
        error.inspect)

  error = raised(Failed) { check_input("s", dir, pin) }
  check("a directory is refused",
        error&.message == "-s #{dir}: not a regular file", error.inspect)

  # The tool itself: every refusal is one diagnostic line (and the usage
  # for a bad command line), exit status 1, and nothing beside the output.
  output = File.join(dir, "out", "image")
  Dir.mkdir(File.dirname(output))
  # Each archive option names the short file. The inputs are checked in
  # the order -s, -b, -t, -d, so a refusal of -s comes first.
  archives = ["-b", shorter, "-t", shorter, "-d", shorter]
  [
    [[], "-c is required"],
    [["-c", CONFIG, "-o", output, "-s", missing, *archives],
     "-s #{missing}: cannot open"],
    [["-c", CONFIG, "-o", output, "-s", shorter, *archives],
     "-s #{shorter}: 6 bytes, not the #{PINNED['s'].bytes}"],
    [["-c", missing, "-o", output, "-s", shorter, *archives],
     "-c #{missing}: cannot open"],
    [["-c", CONFIG, "-o", File.join(dir, "o" * 100), "-s", shorter, *archives],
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
  err, status = run_mkimage(dir, "-c", CONFIG, "-o", output, "-s", shorter,
                            *archives)
  check("an existing output is refused before the inputs are read",
        status.exitstatus == 1 &&
          err == "cm2-mkimage: #{output} exists\n" &&
          Dir.children(File.dirname(output)) == ["image"],
        err)
end

finish("test-mkimage")

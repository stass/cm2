# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Tests of cm2-mkimage's command line and input checks, without QEMU:
# the flag parser and check_input, loaded from the tool itself, with
# small synthetic files checked against synthetic pins; and the tool run
# as a program, which must refuse a bad command line, a missing or wrong
# input and an existing output before it makes anything beside the
# output. test-mkimage-install.rb runs the real installation.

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

request = parse_arguments(%w[-cconf -oout -scd])
check("values may be attached to their letters",
      request.config_path == "conf" && request.output == "out" &&
        request.inputs == { "s" => "cd" } && request.qemu_dir.nil?,
      request.inspect)

{
  %w[-o out -s cd] => "-c is required",
  %w[-c conf -s cd] => "-o is required",
  %w[-c conf -o out] => "-s is required",
  %w[-c conf -o out -s cd -x y] => "unknown option -x",
  %w[-c conf -o out -s cd -c again] => "-c given more than once",
  %w[-c conf -o out -s] => "-s needs a value",
  %w[-c conf -o out -s cd extra] => "cm2-mkimage takes no operands",
  %w[-c conf -o out -s cd --] => "unknown option --",
  ["-c", "conf", "-o", "out", "-s", "cd", "-\xff".b] => 'unknown option -\xff',
  ["-c", "conf", "-o", "", "-s", "cd"] => "-o names no directory"
}.each do |argv, message|
  error = raised(UsageError) { parse_arguments(argv) }
  check("#{Cm2fe.escaped(argv.join(' '))}: refused with #{message.inspect}",
        error&.message == message, error.inspect)
end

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
  [
    [[], "-c is required"],
    [["-c", CONFIG, "-o", output, "-s", missing],
     "-s #{missing}: cannot open"],
    [["-c", CONFIG, "-o", output, "-s", shorter],
     "-s #{shorter}: 6 bytes, not the #{PINNED['s'].bytes}"],
    [["-c", CONFIG, "-o", output, "-s", shorter, "-b", shorter],
     "-s #{shorter}: 6 bytes"],
    [["-c", missing, "-o", output, "-s", shorter],
     "-c #{missing}: cannot open"],
    [["-c", CONFIG, "-o", File.join(dir, "o" * 100), "-s", shorter],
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
  err, status = run_mkimage(dir, "-c", CONFIG, "-o", output, "-s", shorter)
  check("an existing output is refused before the inputs are read",
        status.exitstatus == 1 &&
          err == "cm2-mkimage: #{output} exists\n" &&
          Dir.children(File.dirname(output)) == ["image"],
        err)
end

finish("test-mkimage")

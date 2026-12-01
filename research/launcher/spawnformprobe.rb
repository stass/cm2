# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# spawnformprobe.rb: whether Process.spawn hands a command to a shell. A
# command given as the pair [path, argv0] followed by its arguments
# reaches the child as given, with argv0 as the child's argv[0]: here
# with one argument holding shell metacharacters, with no argument and
# metacharacters in argv0, and with a path holding a space and a
# semicolon. The child is fdprobe with FDPROBE_ARGS set, which prints its
# whole argument vector. As the contrast, a lone string that holds
# metacharacters goes to the shell: "echo a; echo b", "echo $0", and the
# same path as a lone string. Scratch measurement for
# docs/host-measurements.md section 10, for docs/design-frontend.md 10.5
# (the spawn form) and invariant I6 of section 4; outside the build and
# make check.
#
#   ruby research/launcher/spawnformprobe.rb FDPROBE SCRATCH
#
# FDPROBE is research/launcher/fdprobe.c built as in that section;
# SCRATCH an empty directory for a copy of FDPROBE under a name that holds
# a space and a semicolon. Prints, for each spawn, the lines the child
# wrote to its standard output, joined by " | ".

require "fileutils"

fdprobe, scratch = ARGV
abort "usage: ruby spawnformprobe.rb FDPROBE SCRATCH" unless fdprobe && scratch

PRINT_ARGUMENTS = { "FDPROBE_ARGS" => "1" }.freeze

# Spawns COMMAND, Process.spawn's arguments, with its standard output on
# a pipe and its standard error on /dev/null, waits for it and returns
# its output.
def output_of(*command)
  reader, writer = IO.pipe
  pid = Process.spawn(*command, out: writer, err: File::NULL)
  writer.close
  text = reader.read
  reader.close
  Process.wait(pid)
  text.lines.map(&:chomp).join(" | ")
end

odd_path = File.join(scratch, "fd probe;echo INJECTED")
FileUtils.cp(fdprobe, odd_path)
File.chmod(0o700, odd_path)

puts "ruby #{RUBY_VERSION}"
puts "[fdprobe, \"custom-argv0\"], \"a;echo INJECTED\": " +
     output_of(PRINT_ARGUMENTS, [fdprobe, "custom-argv0"], "a;echo INJECTED")
puts "[fdprobe, \"custom-argv0\"], \"$(echo X)\": " +
     output_of(PRINT_ARGUMENTS, [fdprobe, "custom-argv0"], "$(echo X)")
puts "[fdprobe, \"argv0;echo INJECTED\"], no argument: " +
     output_of(PRINT_ARGUMENTS, [fdprobe, "argv0;echo INJECTED"])
puts "[\"SCRATCH/fd probe;echo INJECTED\", \"custom-argv0\"]: " +
     output_of(PRINT_ARGUMENTS, [odd_path, "custom-argv0"])
puts "the lone string \"echo a; echo b\": " + output_of("echo a; echo b")
puts "the lone string \"echo $0\": " + output_of("echo $0")
puts "the lone string \"SCRATCH/fd probe;echo INJECTED\": " +
     output_of(odd_path)

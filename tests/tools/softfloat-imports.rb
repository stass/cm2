#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The FPU models' SoftFloat import check, run by "make check" as
#
#     ruby tests/tools/softfloat-imports.rb BUILD_DIR
#
# Only the two reference wrappers, src/fpu/wtl3132_arith.o and
# src/fpu/wtl3164_arith.o, may call SoftFloat (docs/design-fpu.md,
# invariant I8): SoftFloat keeps its rounding mode and flags in
# thread-local state, which the wrappers set on every call and restore
# on exit. check-softfloat-includes holds the sources to that; this
# check holds the objects to it, so a declaration written by hand, or a
# macro that expands to a SoftFloat call, cannot slip past.
#
# SoftFloat's symbols are the ones its library, BUILD_DIR's
# libsoftfloat.a, defines. No object of libcm2 other than the wrappers
# may import one, and each wrapper must import some, or the check would
# pass on objects it no longer sees.
#
# nm runs through an argument vector (NM in the environment names
# another), and any failure of it, or an object it lists nothing for,
# fails the check.

require "open3"
require "set"

WRAPPERS = Set["wtl3132_arith.o", "wtl3164_arith.o"].freeze

# The nm types of an import: undefined, and weak undefined (w, v).
IMPORT_TYPES = Set["U", "w", "v"].freeze

def fail_check(message)
  warn("softfloat-imports: #{message}")
  exit(1)
end

# Every global symbol of a file as { imports:, defines: }, from nm's
# POSIX format ("name type value size"); an archive's member headers,
# which end in a colon, are skipped.
def symbols_of(file)
  nm = ENV.fetch("NM", "nm")
  output, errors, status = Open3.capture3(nm, "-g", "-P", file,
                                          stdin_data: "")
  unless status.success?
    fail_check("#{nm} -g -P #{file} failed (#{status}): #{errors.strip}")
  end
  imports = Set.new
  defines = Set.new
  output.each_line do |line|
    name, type = line.split
    next if name.nil? || name.end_with?(":")
    fail_check("#{nm} printed a line without a type: #{line.inspect}") if type.nil?
    (IMPORT_TYPES.include?(type) ? imports : defines) << name
  end
  fail_check("#{nm} listed no symbols for #{file}") if imports.empty? && defines.empty?
  { imports: imports, defines: defines }
rescue SystemCallError => e
  fail_check("cannot run #{nm}: #{e.message}")
end

fail_check("usage: ruby #{$PROGRAM_NAME} build-dir") unless ARGV.length == 1
build = ARGV[0]
library = File.join(build, "libsoftfloat.a")
fail_check("#{library} is missing") unless File.file?(library)
softfloat = symbols_of(library)[:defines]

# An object whose source is not in the tree is no part of the library:
# removing or renaming a source leaves its object behind.
root = File.expand_path("../..", __dir__)
objects = Dir.glob("src/**/*.o", base: build).sort.filter_map do |relative|
  next unless File.file?(File.join(root, relative.delete_suffix(".o") + ".c"))

  File.join(build, relative)
end
fail_check("no objects under #{File.join(build, 'src')}") if objects.empty?
failed = false
wrappers_seen = 0
objects.each do |object|
  called = symbols_of(object)[:imports] & softfloat
  if WRAPPERS.include?(File.basename(object))
    wrappers_seen += 1
    if called.empty?
      warn("softfloat-imports: #{object} imports no SoftFloat symbol")
      failed = true
    end
  elsif !called.empty?
    warn("softfloat-imports: #{object} imports SoftFloat: " \
         "#{called.to_a.sort.join(', ')}")
    failed = true
  end
end
if wrappers_seen != WRAPPERS.size
  fail_check("found #{wrappers_seen} of the #{WRAPPERS.size} wrapper objects")
end
exit(1) if failed
puts("softfloat-imports: ok (#{objects.length} objects)")

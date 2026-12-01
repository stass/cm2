#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The sequencer's import check, run by "make check" as
#
#     ruby tests/tools/seq-imports.rb BUILD_DIR
#
# Two checks keep the slot's computation pure.
#
# 1. No object of src/seq/ imports cm2_inference_exercise or
#    cm2_array_record_inference: the sequencer marks readings, and the
#    array and the FEBI record them.
#
# 2. The slot's computation, src/seq/seq_step.o, imports only the
#    functions on the allowlist below: the microword decoder and
#    formation, the sequencer's pure units, the C library functions it
#    formats and copies with, cm2_fatal, and the toolchain's and the
#    sanitizers' runtime (a sanitizer build registers its module
#    destructor through __cxa_atexit). The check covers the closure: every
#    object of src/seq/ that defines an allowlisted symbol seq_step.o
#    reaches is held to the same list, and so on until no object is
#    added, so an allowlisted unit that called a writer would fail too. A
#    function that writes the machine (a commit, a FIFO push or pop, a
#    store write) is not on the list. An import outside the list fails,
#    for review: either it is pure and joins the list, or the slot must
#    not call it. The check sees imports between objects; a writer that
#    an allowlisted function calls inside its own file is the review's.
#
# The FIFO rings and the control store need no check of their own: their
# structs are defined only in src/seq/seq_fifo.c and src/seq/seq_store.c,
# so no other file compiles a use of their members.
#
# nm runs through an argument vector (NM in the environment names
# another), and any failure of it, or an object it lists nothing for,
# fails the check: a check that cannot see the symbols passes nothing.

require "open3"
require "set"

# The slot closure's permitted imports, by name.
ALLOWED_NAMES = Set[
  "microword_defined", "microword_explain", "microword_fields",
  "microword_decode", "microword_field_value",
  "microword_written_register",
  "microword_form", "microword_requires_rules", "microword_zero_rules",
  "seq_alu", "seq_2910", "seq_branch_test", "seq_maddr_lines",
  "seq_maddr_rows_differ", "seq_bounds_check", "seq_fifo_count",
  "seq_fifo_peek", "seq_ofifo_count", "seq_quarter_tag",
  "seq_core_running", "seq_counted_errors",
  "seq_group_error", "seq_lines_equal", "seq_lines_form",
  "cm2_fatal", "bzero", "memcpy", "memset", "vsnprintf",
  "__memcpy_chk", "__memset_chk", "__vsnprintf_chk",
  "__stack_chk_fail", "__stack_chk_guard",
  "__cxa_atexit", "__dso_handle", "__chkstk_darwin"
].freeze

# The permitted families: the formation's tables and the sanitizers'
# runtime.
ALLOWED_PATTERNS = [
  /\Amicroword_form_[a-z_]+\z/,
  /\A_?_(asan|ubsan|tsan|msan|sanitizer)_/
].freeze

# The symbols no object of the sequencer may import.
INFERENCE_RECORDS = Set["cm2_inference_exercise",
                        "cm2_array_record_inference"].freeze

def fail_check(message)
  warn("seq-imports: #{message}")
  exit(1)
end

def allowed?(symbol)
  ALLOWED_NAMES.include?(symbol) ||
    ALLOWED_PATTERNS.any? { |pattern| pattern.match?(symbol) }
end

# Mach-O prefixes every C symbol with an underscore; ELF does not.
STRIP_UNDERSCORE = RUBY_PLATFORM.include?("darwin")

def c_name(symbol)
  STRIP_UNDERSCORE ? symbol.delete_prefix("_") : symbol
end

# The nm types of an import: undefined, and weak undefined (w, v).
IMPORT_TYPES = Set["U", "w", "v"].freeze

# An object's global symbols as { imports:, defines: }, from nm's POSIX
# format ("name type value size").
def symbols_of(object)
  nm = ENV.fetch("NM", "nm")
  output, errors, status = Open3.capture3(nm, "-g", "-P", object,
                                          stdin_data: "")
  unless status.success?
    fail_check("#{nm} -g -P #{object} failed (#{status}): #{errors.strip}")
  end
  imports = Set.new
  defines = Set.new
  output.each_line do |line|
    name, type = line.split
    next if name.nil?
    fail_check("#{nm} printed a line without a type: #{line.inspect}") if type.nil?
    (IMPORT_TYPES.include?(type) ? imports : defines) << c_name(name)
  end
  if imports.empty? && defines.empty?
    fail_check("#{nm} listed no symbols for #{object}")
  end
  { imports: imports, defines: defines }
rescue SystemCallError => e
  fail_check("cannot run #{nm}: #{e.message}")
end

fail_check("usage: ruby #{$PROGRAM_NAME} build-dir") unless ARGV.length == 1
object_dir = File.join(ARGV[0], "src", "seq")
step_object = File.join(object_dir, "seq_step.o")
fail_check("#{step_object} is missing") unless File.file?(step_object)

# An object whose source is not in the tree is no part of the library:
# removing or renaming a source leaves its object behind.
source_dir = File.expand_path("../../src/seq", __dir__)
objects = Dir.glob(File.join(object_dir, "*.o")).sort.select do |object|
  File.file?(File.join(source_dir, File.basename(object, ".o") + ".c"))
end
symbols = objects.to_h { |object| [object, symbols_of(object)] }
failed = false

# 1. No inference records.
symbols.each do |object, table|
  recorded = table[:imports] & INFERENCE_RECORDS
  next if recorded.empty?

  warn("seq-imports: #{object} records an inference: #{recorded.to_a.sort.join(", ")}")
  failed = true
end

# 2. The slot's closure imports only the allowlist.
closure = Set[step_object]
pending = [step_object]
until pending.empty?
  object = pending.shift
  imports = symbols[object][:imports]
  stray = imports.reject { |symbol| allowed?(symbol) }
  unless stray.empty?
    warn("seq-imports: #{object}, in the slot's closure, imports beyond " \
         "the slot's units:")
    stray.sort.each { |symbol| warn(symbol) }
    failed = true
  end
  reached = imports.select { |symbol| allowed?(symbol) }
  symbols.each do |definer, table|
    next if closure.include?(definer)
    next if (table[:defines] & reached).empty?

    closure << definer
    pending << definer
  end
end

exit(1) if failed
puts("seq-imports: ok (#{closure.size} objects in the slot's closure)")

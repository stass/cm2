#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# Invariant I4 of docs/design-frontend.md: every FEBI access goes through
# fe_access() and is recorded there. The front-end port
# (src/frontend/port.h) reaches the machine's accessors directly, so only
# the funnel that implements the contract (src/frontend/funnel.c) and the
# machine code that builds a port (src/febi/ and src/core/machine.c) may
# include it; every route, the session and replay included, sees only
# src/frontend/frontend.h. The stand-in write of replay's synchronous
# transform (src/frontend/standin.h) is for funnel.c and replay.c alone.
# The I/O part's interface (src/io/io.h) is for the part, the machine
# that builds it, the test runner and the generator, which cm2-bench
# drives. Its private headers, which hold the board's writable state and
# the schema's generated types and hooks, are for src/io/ alone, so
# nothing else can change the board but the part's own hooks. The
# renderer's header (src/io/fb_picture.h), the one reader of the display
# state, is for the renderer itself, the inspection functions and
# cm2-bench's io-render, so no file of the step hooks can call it. Tests
# may include anything.
#
# The check reads the dependency files the compiler wrote (-MMD) for the
# objects of src/ and tools/, so it sees every header a translation unit
# really opened, however the include was spelled (a relative path, a
# macro, a comment inside the directive) and however indirectly (through
# another header): what the compiler read is what is checked.
#
#     ruby tests/check-frontend-includes.rb DEPENDENCY-FILE...
#
# make check-frontend-includes builds the objects and passes their files.

ROOT = File.expand_path("..", __dir__)

# Each guarded header and the files and directories that may include it.
GUARDED = {
  "src/frontend/port.h" => ["src/frontend/funnel.c", "src/febi/", "src/core/machine.c"],
  "src/frontend/standin.h" => ["src/frontend/funnel.c", "src/frontend/replay.c"],
  "src/io/io.h" => ["src/io/", "src/core/machine.c", "src/array/testrun.c",
                    "src/array/generator.c", "tools/cm2-bench.c"],
  "src/io/io_impl.h" => ["src/io/"],
  "src/io/io_context.h" => ["src/io/"],
  "src/io/io_state_gen.h" => ["src/io/"],
  "src/io/io_state_types_gen.h" => ["src/io/"],
  "src/io/fb_picture.h" => ["src/io/fb_picture.c", "src/core/inspect.c", "tools/cm2-bench.c"]
}.freeze

# A path from a dependency file, relative to the tree's root, as the file
# it names; the compiler writes paths as they were reached ("a/../b").
def real(path)
  full = File.expand_path(path, ROOT)
  File.exist?(full) ? File.realpath(full) : full
end

def relative(path) = path.delete_prefix("#{ROOT}/")

# The prerequisites of a dependency file's first rule: the source and every
# file it included. The empty rules -MP adds after it are not read. A space
# inside a path is escaped with a backslash.
def prerequisites(text)
  rule = text.gsub("\\\n", " ").lines.first.to_s
  _target, list = rule.split(/:\s/, 2)
  (list || "").split(/(?<!\\)\s+/).reject(&:empty?).map { |path| path.gsub("\\ ", " ") }
end

def allowed?(includer, allowed)
  allowed.any? { |entry| entry.end_with?("/") ? includer.start_with?(entry) : includer == entry }
end

if ARGV.empty?
  warn "usage: check-frontend-includes.rb DEPENDENCY-FILE..."
  exit 2
end

failures = []
guarded = {}
GUARDED.each do |header, allowed|
  path = File.join(ROOT, header)
  if File.file?(path)
    guarded[File.realpath(path)] = [header, allowed]
  else
    failures << "#{header} is missing"
  end
end

ARGV.each do |depfile|
  unless File.file?(depfile)
    failures << "#{depfile} is missing: build the objects first"
    next
  end
  paths = prerequisites(File.read(depfile)).map { |path| real(path) }
  source = paths.find { |path| path.end_with?(".c") }
  if source.nil?
    failures << "#{depfile} names no C source"
    next
  end
  includer = relative(source)
  paths.each do |path|
    header, allowed = guarded[path]
    next if header.nil? || allowed?(includer, allowed)

    failures << "#{includer} includes #{header}"
  end
end

if failures.empty?
  puts "check-frontend-includes: ok"
else
  failures.uniq.each { |failure| puts "check-frontend-includes: #{failure}" }
  exit 1
end

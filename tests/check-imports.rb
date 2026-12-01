#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The import check of libcm2, run by "make check" as
#
#     ruby tests/check-imports.rb [-r ROOT] [-t TABLE] BUILD_DIR CC [FLAG...]
#
# ROOT is the source tree (by default the one this script is in), TABLE
# the import table (by default ROOT/tests/imports.txt), BUILD_DIR the
# build directory whose objects are checked, and CC with FLAGs the
# preprocessor the build uses. It checks five things.
#
# 1. Imports. Every symbol a libcm2 object leaves undefined that no
#    libcm2 object and no vendored library of the build defines comes
#    from the C library or the toolchain. It must be allowed for the
#    object: by an "import" line of the table's section for the object's
#    directory or for the object itself, or as the toolchain's and the
#    sanitizers' runtime (RUNTIME_PATTERNS below). So any new import of
#    the C library, a clock, a sleep or a timed wait among them, fails
#    until a reviewed edit of the table allows it, with its reason.
#
# 2. Restricted symbols. The table's "restricted" lines name libcm2
#    symbols, functions and data objects, that only some code may
#    reference: the host clock and sleep, the array's reads of
#    observation-only state, and the sequencer's host operation, its host
#    batch and the port table that reaches them. An object references one
#    only where a "use" line of its directory's or its own section allows
#    it. The object that defines a symbol does not reference it.
#
# 3. The panel's reach. Every symbol an object of src/panel/ leaves
#    undefined that an object of the build defines must be defined by an
#    object of src/panel/ or src/platform/, by src/core/error.o or by
#    src/core/inspect.o. The allowed set follows from where the symbols
#    are defined, so it needs no list of functions. And whatever the
#    table says, src/panel/ imports none of PANEL_DENIED: the panel never
#    reads its channel, and spawns, waits for, signals, listens for and
#    connects to no process.
#
# 4. Time without a symbol. In the preprocessed sources of libcm2 outside
#    src/platform/, the lines that come from cm2's own files hold no asm
#    statement and no cycle-counter builtin (TIME_TOKEN), which would
#    read time without importing anything. The preprocessor's line
#    markers tell which file each line comes from; system headers and
#    vendored code are left out, since system headers carry asm labels
#    that name symbols. A macro from a system header expands in the cm2
#    line that uses it, so it is still seen.
#
# 5. The lights. src/array/lights.o, the front-panel lights' model,
#    references none of LIGHTS_DENIED, the step functions that stop,
#    raise an error, record an inference or produce a sense output; and
#    only LIGHTS_CALLERS, the step driver's object, which also holds the
#    item reads, restore and cm2_array_read_lights(), reference what
#    lights.o defines. The check reads the compiled objects, so neither a
#    macro nor an inline function hides a call. A build without lights.o
#    fails it, since the check would otherwise pass on a tree it no
#    longer looks at.
#
# The table's format: "#" starts a comment, which runs to the end of the
# line; a line "[SECTION]" starts the section of a directory of the build
# ("src/array") or of one object ("src/core/inspect.o"); in a section,
# "import NAME..." allows C library imports and "use NAME..." restricted
# symbols; before any section, "restricted NAME..." names restricted
# symbols. Names are C names, without the underscore Mach-O adds.
#
# nm and the preprocessor run through argument vectors, the program as
# [path, argv0], so that no call reaches a shell (NM in the environment
# names another nm), and any failure of either, or an object
# nm lists nothing for, fails the check: a check that cannot see the
# symbols passes nothing.

require "etc"
require "open3"
require "set"

ROOT_DEFAULT = File.expand_path("..", __dir__)

# The toolchain's and the sanitizers' runtime, allowed everywhere: the
# stack protector, the stack probe of large frames, the exit-time
# registration a sanitizer build adds, compiler-rt's integer helpers
# (division, shifts, comparisons and the bit counts a builtin may become
# on a target without the instruction) and the sanitizers' entry points.
RUNTIME_PATTERNS = [
  /\A__stack_chk_(fail|guard)\z/,
  /\A__chkstk_darwin\z/,
  /\A__cxa_atexit\z/,
  /\A__dso_handle\z/,
  /\A__(u?div|u?mod|u?divmod|mul|ashl|ashr|lshr|neg|u?cmp)[sdt]i[234]\z/,
  /\A__(popcount|clz|ctz|ffs|parity|bswap)[sdt]i2\z/,
  /\A_?_(asan|ubsan|tsan|msan|lsan|sanitizer)_/
].freeze

# Host spellings of C library names, reduced to the name the table uses:
# a fortified call (__memcpy_chk, glibc's __open_2) is the call it
# checks, glibc's POSIX variant of a function (__xpg_strerror_r) is the
# function, and the errno accessor and the standard streams have a name
# per C library. Reducing them keeps one table entry per function, so a
# fortified read is still a read.
HOST_SPELLINGS = [
  [/\A__(\w+)_chk\z/, '\1'],
  [/\A__(open|openat)(?:64)?_2\z/, '\1'],
  [/\A__xpg_(\w+)\z/, '\1'],
  [/\A__isoc(?:99|23)_(\w+)\z/, '\1'],
  [/\A__(?:error|errno_location)\z/, "errno"],
  [/\A__std(in|out|err)p\z/, 'std\1'],
  [/\A__(tolower|toupper)\z/, '\1'],
  [/\A__ctype_(tolower|toupper)_loc\z/, '\1']
].freeze

# What the panel never imports, whatever the table says: a read of the
# channel; and a spawn, a wait for or a signal to a process, or a socket
# it would listen on or connect.
PANEL_DENIED = [
  /\A(read|readv|pread|preadv|recv|recvfrom|recvmsg)\z/,
  /\A(posix_spawn\w*|fork|vfork|exec\w*|system|popen)\z/,
  /\A(wait|waitpid|wait3|wait4|waitid|kill|killpg)\z/,
  /\A(socket|bind|listen|accept|accept4|connect)\z/
].freeze

PANEL_DIRECTORY = "src/panel"

# Where the panel's references to objects of the build may go: its
# own objects, the platform layer, the error functions and the
# inspection functions. A directory ends in "/", anything else names one
# object.
PANEL_REACH = ["src/panel/", "src/platform/", "src/core/error.o",
               "src/core/inspect.o"].freeze
PANEL_REACH_TEXT = "the panel reaches only its own objects, the platform " \
                   "layer, the error functions and the inspection functions"

# The lights' model, what it never calls, and the one object that calls
# into it.
LIGHTS_OBJECT = "src/array/lights.o"
LIGHTS_DENIED = Set["array_raise", "array_raise_error", "array_record",
                    "array_output"].freeze
LIGHTS_CALLERS = ["src/array/array.o"].freeze

# The preprocessed sources' check skips the platform layer, which
# implements the host clock and reads the floating-point control
# registers with asm.
PLATFORM_DIRECTORY = "src/platform"

# The asm keywords and the counter-reading builtins, matched as families
# so that a builtin a later compiler adds (readsteadycounter beside
# readcyclecounter, rsr beside rsr64) is caught without an edit: clang's
# generic counter reads, the AArch64 system-register reads, the x86 rd*
# builtins and the intrinsics that wrap them.
TIME_TOKEN_FAMILIES = [
  "asm", "__asm", "__asm__",
  "__builtin_read[A-Za-z0-9_]*counter",
  "__builtin_arm_rsr[A-Za-z0-9_]*",
  "__builtin_ia32_rd[A-Za-z0-9_]+",
  "__rdtsc[A-Za-z0-9_]*",
  "__rdpmc"
].freeze
TIME_TOKEN = /(?<![A-Za-z0-9_$])(#{TIME_TOKEN_FAMILIES.join("|")})
              (?![A-Za-z0-9_$])/x

# The nm types of an import: undefined, and weak undefined (w, v).
IMPORT_TYPES = Set["U", "w", "v"].freeze

# Mach-O prefixes every C symbol with an underscore; ELF does not.
STRIP_UNDERSCORE = RUBY_PLATFORM.include?("darwin")

$failures = []

def fail_check(message)
  warn("check-imports: #{message}")
  exit(1)
end

def failure(message)
  $failures << message
end

def c_name(symbol)
  STRIP_UNDERSCORE ? symbol.delete_prefix("_") : symbol
end

def host_name(symbol)
  HOST_SPELLINGS.each do |pattern, replacement|
    return symbol.sub(pattern, replacement) if pattern.match?(symbol)
  end
  symbol
end

def runtime?(symbol)
  RUNTIME_PATTERNS.any? { |pattern| pattern.match?(symbol) }
end

# A file's global symbols as { imports:, defines: }, from nm's POSIX
# format ("name type value size"); an archive's member headers, which end
# in a colon, are skipped.
def symbols_of(file)
  nm = ENV.fetch("NM", "nm")
  output, errors, status = Open3.capture3([nm, nm], "-g", "-P", file,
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
    (IMPORT_TYPES.include?(type) ? imports : defines) << c_name(name)
  end
  fail_check("#{nm} listed no symbols for #{file}") if imports.empty? && defines.empty?
  { imports: imports, defines: defines }
rescue SystemCallError => e
  fail_check("cannot run #{nm}: #{e.message}")
end

# The table as { restricted: Set, sections: { name => { import:, use: } } }.
def read_table(path)
  restricted = Set.new
  sections = {}
  current = nil
  File.readlines(path, chomp: true).each_with_index do |raw, index|
    where = "#{path}:#{index + 1}"
    fail_check("#{where}: a byte above 0x7f") unless raw.ascii_only?
    line = raw.sub(/#.*/, "").strip
    next if line.empty?

    if (header = line[/\A\[([A-Za-z0-9_.\/-]+)\]\z/, 1])
      fail_check("#{where}: section #{header} appears twice") if sections.key?(header)
      current = sections[header] = { import: Set.new, use: Set.new }
      next
    end
    keyword, *names = line.split
    fail_check("#{where}: #{keyword} names nothing") if names.empty?
    bad = names.find { |name| !name.match?(/\A[A-Za-z_][A-Za-z0-9_]*\z/) }
    fail_check("#{where}: #{bad.inspect} is not a C name") if bad
    case keyword
    when "restricted"
      fail_check("#{where}: restricted belongs before the sections") if current
      restricted.merge(names)
    when "import", "use"
      fail_check("#{where}: #{keyword} outside a section") if current.nil?
      current[keyword.to_sym].merge(names)
    else
      fail_check("#{where}: unknown statement #{keyword.inspect}")
    end
  end
  sections.each_value do |section|
    stray = section[:use] - restricted
    fail_check("#{path}: use names symbols that are not restricted: " \
               "#{stray.to_a.sort.join(", ")}") unless stray.empty?
  end
  { restricted: restricted, sections: sections }
end

# The libcm2 objects of a build: one directory level under src/, as the
# Makefile builds them, and the vendored SHA-256 objects the library
# holds. An object under src/ whose .c is not in the tree is left out:
# removing or renaming a source leaves its object behind, and the
# library, which the Makefile archives afresh from the tree's sources,
# does not hold it.
def library_objects(build, root)
  objects = Dir.glob("src/*/*.o", base: build).select do |relative|
    File.file?(File.join(root, relative.delete_suffix(".o") + ".c"))
  end
  objects += Dir.glob("freebsd-sha2/*.o", base: build)
  fail_check("#{build} holds no libcm2 objects: build first") if objects.empty?
  objects.sort.to_h { |relative| [relative, File.join(build, relative)] }
end

# The symbols the build's vendored libraries define, which libcm2 calls
# but which are no C library imports: SoftFloat, whose callers
# tests/tools/softfloat-imports.rb checks.
def vendored_definitions(build)
  archive = File.join(build, "libsoftfloat.a")
  return Set.new unless File.file?(archive)

  symbols_of(archive)[:defines]
end

def allowed_by(sections, relative, kind)
  [File.dirname(relative), relative].sum(Set.new) do |name|
    sections.fetch(name, { kind => Set.new })[kind]
  end
end

def panel_reach?(definer)
  PANEL_REACH.any? do |entry|
    entry.end_with?("/") ? definer.start_with?(entry) : definer == entry
  end
end

# What every rule reads: each libcm2 object's symbols, the objects that
# define each name, and the names the vendored libraries define.
def read_build(build, root)
  objects = library_objects(build, root)
            .transform_values { |path| symbols_of(path) }
  definers = Hash.new { |hash, name| hash[name] = [] }
  objects.each do |relative, symbols|
    symbols[:defines].each { |name| definers[name] << relative }
  end
  { objects: objects, definers: definers,
    vendored: vendored_definitions(build) }
end

# An import that no object of the build and no vendored library
# defines: the C library's or the toolchain's.
def outside_import?(found, symbol)
  !found[:definers].key?(symbol) && !found[:vendored].include?(symbol)
end

# Rule 1: every import from outside the build is allowed for its object.
def check_library_imports(found, sections)
  found[:objects].each do |relative, symbols|
    allowed = allowed_by(sections, relative, :import)
    symbols[:imports].sort.each do |symbol|
      next unless outside_import?(found, symbol)
      next if runtime?(symbol)

      name = host_name(symbol)
      next if allowed.include?(name)

      shown = name == symbol ? symbol : "#{symbol} (#{name})"
      failure("#{relative} imports #{shown}, which no import line of " \
              "[#{File.dirname(relative)}] or [#{relative}] allows")
    end
  end
end

# Rule 2: a restricted symbol is referenced only where a use line
# allows it.
def check_restricted(found, table)
  found[:objects].each do |relative, symbols|
    uses = allowed_by(table[:sections], relative, :use)
    (symbols[:imports] & table[:restricted]).sort.each do |symbol|
      next if uses.include?(symbol) || !found[:definers].key?(symbol)

      failure("#{relative} references the restricted symbol " \
              "#{symbol}, which no use line of " \
              "[#{File.dirname(relative)}] or [#{relative}] allows")
    end
  end
end

# Rule 3: the panel's objects reach only PANEL_REACH within the build,
# no vendored library, and none of PANEL_DENIED outside it.
def check_panel_reach(found)
  found[:objects].each do |relative, symbols|
    next unless File.dirname(relative) == PANEL_DIRECTORY

    symbols[:imports].sort.each do |symbol|
      definers = found[:definers].fetch(symbol, [])
      if !definers.empty?
        next if definers.any? { |definer| panel_reach?(definer) }

        failure("#{relative} references #{symbol}, defined by " \
                "#{definers.join(", ")}: #{PANEL_REACH_TEXT}")
      elsif found[:vendored].include?(symbol)
        failure("#{relative} references #{symbol} of a vendored " \
                "library: #{PANEL_REACH_TEXT}")
      elsif PANEL_DENIED.any? { |pattern| pattern.match?(host_name(symbol)) }
        failure("#{relative} imports #{symbol}: the panel never reads " \
                "its channel and never spawns, waits for, signals, " \
                "listens for or connects to a process")
      end
    end
  end
end

# Rules 1, 2, 3 and 5, which read the compiled objects; returns how many
# objects they read.
def check_objects(build, root, table)
  found = read_build(build, root)
  check_library_imports(found, table[:sections])
  check_restricted(found, table)
  check_panel_reach(found)
  check_lights(found[:objects])
  found[:objects].size
end

def check_lights(symbols)
  lights = symbols[LIGHTS_OBJECT]
  if lights.nil?
    failure("#{LIGHTS_OBJECT} is missing: the lights' check has nothing to read")
    return
  end
  (lights[:imports] & LIGHTS_DENIED).sort.each do |symbol|
    failure("#{LIGHTS_OBJECT} references #{symbol}: the lights stop, raise, " \
            "record and output nothing")
  end
  symbols.each do |relative, table_of|
    next if relative == LIGHTS_OBJECT || LIGHTS_CALLERS.include?(relative)

    (table_of[:imports] & lights[:defines]).sort.each do |symbol|
      failure("#{relative} references #{symbol}, defined by " \
              "#{LIGHTS_OBJECT}: only #{LIGHTS_CALLERS.join(", ")} calls " \
              "into the lights")
    end
  end
end

# The libcm2 sources the preprocessed check reads: src/*/*.c, as the
# Makefile builds them, but the platform layer's.
def checked_sources(root)
  Dir.glob(File.join(root, "src", "*", "*.c")).sort.reject do |path|
    File.dirname(path) == File.join(root, PLATFORM_DIRECTORY)
  end
end

# A file named by a line marker is cm2's own when it lies in the tree,
# outside the vendored code and the build directories.
def own_file?(root, marker_path)
  path = File.expand_path(marker_path, root)
  return false unless path.start_with?("#{root}/")

  relative = path.delete_prefix("#{root}/")
  !relative.start_with?("third_party/", "build/")
end

# A line without its string and character literals, whose contents are
# no tokens.
def code_of(line)
  line.gsub(/"(?:[^"\\]|\\.)*"/, '""').gsub(/'(?:[^'\\]|\\.)*'/, "''")
end

# The lines of one source's preprocessed text that come from cm2's own
# files and hold a time token, each as a failure "file:line: token ...";
# or the preprocessor's failure, which fails the check too.
def time_tokens_in(root, source, compiler)
  program, *flags = compiler
  output, errors, status = Open3.capture3([program, program], *flags,
                                          "-E", "-I#{root}/include",
                                          "-I#{root}/src", source,
                                          stdin_data: "", chdir: root)
  unless status.success?
    return ["#{source}: the preprocessor failed (#{status}): #{errors.strip}"]
  end
  found = []
  file = source
  own = true
  number = 0
  output.each_line do |line|
    if (marker = line.match(/\A#\s*(?:line\s+)?(\d+)\s+"((?:[^"\\]|\\.)*)"/))
      number = marker[1].to_i
      file = marker[2].gsub(/\\(.)/, '\1')
      own = own_file?(root, file)
      next
    end
    if own && (token = code_of(line)[TIME_TOKEN, 1])
      found << "#{file.delete_prefix("#{root}/")}:#{number}: #{token}: " \
               "time read without a symbol (an asm statement or a " \
               "cycle-counter builtin) outside the platform layer"
    end
    number += 1
  end
  found
end

def check_sources(root, compiler)
  sources = checked_sources(root)
  queue = Queue.new
  sources.each { |source| queue << source }
  results = Queue.new
  workers = Array.new([Etc.nprocessors, 8, sources.size].min) do
    Thread.new do
      loop do
        source = begin
          queue.pop(true)
        rescue ThreadError
          break
        end
        results << time_tokens_in(root, source, compiler)
      end
    end
  end
  workers.each(&:join)
  results.pop.each { |found| failure(found) } until results.empty?
  sources.size
rescue SystemCallError => e
  fail_check("cannot run #{compiler.first}: #{e.message}")
end

def usage
  fail_check("usage: ruby #{$PROGRAM_NAME} [-r root] [-t table] build-dir " \
             "cc [flag...]")
end

root = ROOT_DEFAULT
table_path = nil
arguments = ARGV.dup
while (option = arguments.first) && %w[-r -t].include?(option)
  arguments.shift
  value = arguments.shift or usage
  option == "-r" ? root = File.expand_path(value) : table_path = value
end
usage if arguments.length < 2
build, *compiler = arguments
table_path ||= File.join(root, "tests", "imports.txt")
fail_check("#{build} is not a directory") unless File.directory?(build)

table = read_table(table_path)
object_count = check_objects(build, root, table)
source_count = check_sources(root, compiler)

unless $failures.empty?
  $failures.each { |message| warn("check-imports: #{message}") }
  exit(1)
end
puts("check-imports: ok (#{object_count} objects, #{source_count} sources)")

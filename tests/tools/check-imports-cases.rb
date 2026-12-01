#!/usr/bin/env ruby
# frozen_string_literal: true
# SPDX-License-Identifier: BSD-2-Clause
#
# The import check's own tests, run by "make check" as
#
#     ruby tests/tools/check-imports-cases.rb CC BUILD_FLAG... -- CHECK_FLAG...
#
# with the build's compiler, the flags the build compiles libcm2 with,
# and the flags it gives the import check. Run with no arguments, it
# uses CC from the environment (cc by default) and -std=c17 for both.
# Each case builds a small tree laid out like cm2's, src/DIR/NAME.c
# compiled with the build's flags to build/src/DIR/NAME.o, with a table
# of its own, and runs tests/check-imports.rb on it with the check's
# flags. The base tree passes: a platform layer that implements the host
# clock with clock_gettime and asm, an array that defines the restricted
# reads, the error and inspection functions, a panel that reaches only
# those, a sequencer that defines a restricted function (the host batch)
# and a restricted data object (the port table), each referenced only by
# the object its table allows, and a source that includes <stdio.h>,
# <time.h> and <pthread.h> and uses none of them. Each failing case adds
# one file to a copy of it and must make the check fail, naming the
# file and the reason. An object left behind by a removed source is no
# part of the library, so the copy that keeps a failing case's object
# without its source passes. The optimized case reads the cycle counter
# only under __OPTIMIZE__: it applies when the build's flags optimize,
# and fails when the check's flags would preprocess the source otherwise
# than the build compiles it.

require "fileutils"
require "open3"
require "rbconfig"
require "tmpdir"

CHECKER = File.expand_path("../check-imports.rb", __dir__)

# The compiler, the build's flags and the check's flags.
def split_arguments(arguments)
  return [ENV.fetch("CC", "cc"), ["-std=c17"], ["-std=c17"]] if arguments.empty?

  separator = arguments.index("--")
  if separator.nil? || separator.zero?
    abort("usage: ruby #{$PROGRAM_NAME} [CC BUILD_FLAG... -- CHECK_FLAG...]")
  end
  [arguments[0], arguments[1...separator], arguments[(separator + 1)..]]
end

CC, BUILD_FLAGS, CHECK_FLAGS = split_arguments(ARGV).map(&:freeze)

TABLE = <<~TABLE
  restricted cm2_host_monotonic_ns cm2_host_sleep_ns
  restricted cm2_array_read_lights cm2_array_read_observation
  restricted cm2_array_trace_attach
  restricted seq_host_batch seq_febi_ops

  [src/seq/hostops.o]
  use seq_host_batch

  [src/core/machine.o]
  use seq_febi_ops

  [src/platform]
  import clock_gettime nanosleep

  [src/core/inspect.o]
  use cm2_array_read_lights

  [src/panel]
  import poll
  # Allowed here only to show that the checker refuses them anyway.
  import posix_spawn waitpid bind read
  use cm2_host_monotonic_ns cm2_host_sleep_ns

  [src/other]
  import usleep
TABLE

BASE = {
  "src/platform/time.c" => <<~C,
    #include <stdint.h>
    #include <time.h>
    uint64_t cm2_host_monotonic_ns(void);
    void cm2_host_sleep_ns(uint64_t ns);
    uint64_t
    cm2_host_monotonic_ns(void)
    {
    	struct timespec now;
    	(void)clock_gettime(CLOCK_MONOTONIC, &now);
    	__asm__ volatile("" : : : "memory");
    	return ((uint64_t)now.tv_nsec);
    }
    void
    cm2_host_sleep_ns(uint64_t ns)
    {
    	struct timespec request = { 0, (long)(ns % 1000000000) };
    	(void)nanosleep(&request, NULL);
    }
  C
  "src/array/array.c" => <<~C,
    int cm2_array_read_lights(int x);
    int cm2_array_read_observation(int x);
    int cm2_array_trace_attach(int x);
    int cm2_array_observe(int x);
    int cm2_array_read_lights(int x) { return (x + 1); }
    int cm2_array_read_observation(int x) { return (x + 2); }
    int cm2_array_trace_attach(int x) { return (x + 3); }
    int cm2_array_observe(int x) { return (x + 4); }
    int array_record(int x);
    int array_record(int x) { return (x + 5); }
    int array_lights_receive(int x);
    int array_step(int x);
    int array_step(int x) { return (array_lights_receive(x)); }
  C
  "src/array/lights.c" => <<~C,
    int array_lights_receive(int x);
    int array_lights_receive(int x) { return (x * 3); }
  C
  "src/core/error.c" => <<~C,
    int cm2_error_set(int x);
    int cm2_error_set(int x) { return (x); }
  C
  "src/seq/seq.c" => <<~C,
    int seq_host_batch(int x);
    extern const int seq_febi_ops[2];
    int seq_host_batch(int x) { return (x + 6); }
    const int seq_febi_ops[2] = { 1, 2 };
  C
  "src/seq/hostops.c" => <<~C,
    int seq_host_batch(int x);
    int seq_commit(int x);
    int seq_commit(int x) { return (seq_host_batch(x)); }
  C
  "src/core/machine.c" => <<~C,
    extern const int seq_febi_ops[2];
    int machine_port(int x);
    int machine_port(int x) { return (seq_febi_ops[x & 1]); }
  C
  "src/core/inspect.c" => <<~C,
    int cm2_array_read_lights(int x);
    int cm2_inspect_lights(int x);
    int cm2_inspect_lights(int x) { return (cm2_array_read_lights(x)); }
  C
  "src/panel/panel.c" => <<~C,
    #include <poll.h>
    #include <stdint.h>
    uint64_t cm2_host_monotonic_ns(void);
    void cm2_host_sleep_ns(uint64_t ns);
    int cm2_inspect_lights(int x);
    int cm2_error_set(int x);
    int panel_frame(int fd);
    int
    panel_frame(int fd)
    {
    	struct pollfd p = { .fd = fd, .events = POLLOUT };
    	cm2_host_sleep_ns(cm2_host_monotonic_ns());
    	return (poll(&p, 1, 1000) + cm2_inspect_lights(fd) +
    	    cm2_error_set(fd));
    }
  C
  "src/good/clean.c" => <<~C
    #include <pthread.h>
    #include <stdio.h>
    #include <time.h>
    int good_clean(int x);
    int good_clean(int x) { return (x * 2); }
  C
}.freeze

# The compiled case whose object, left without its source, must pass.
STALE_CASE = "src/good/sleep.c"

# Each failing case: its file, its source, the text the check must print,
# and whether it is compiled (a source-only case tests the preprocessed
# check alone).
CASES = [
  ["src/good/sleep.c", <<~C, "src/good/sleep.o imports usleep", true],
    #include <unistd.h>
    int good_sleep(void);
    int good_sleep(void) { return (usleep(10)); }
  C
  ["src/good/wait.c", <<~C, "src/good/wait.o imports poll", true],
    #include <poll.h>
    #include <stddef.h>
    int good_wait(void);
    int good_wait(void) { return (poll(NULL, 0, 5)); }
  C
  ["src/good/clock.c", <<~C, "src/good/clock.o references the restricted symbol cm2_host_monotonic_ns", true],
    #include <stdint.h>
    uint64_t cm2_host_monotonic_ns(void);
    uint64_t good_clock(void);
    uint64_t good_clock(void) { return (cm2_host_monotonic_ns()); }
  C
  ["src/other/lights.c", <<~C, "src/other/lights.o references the restricted symbol cm2_array_read_lights", true],
    int cm2_array_read_lights(int x);
    int other_lights(int x);
    int other_lights(int x) { return (cm2_array_read_lights(x)); }
  C
  ["src/other/observation.c", <<~C, "src/other/observation.o references the restricted symbol cm2_array_read_observation", true],
    int cm2_array_read_observation(int x);
    int other_observation(int x);
    int other_observation(int x) { return (cm2_array_read_observation(x)); }
  C
  ["src/other/trace.c", <<~C, "src/other/trace.o references the restricted symbol cm2_array_trace_attach", true],
    int cm2_array_trace_attach(int x);
    int other_trace(int x);
    int other_trace(int x) { return (cm2_array_trace_attach(x)); }
  C
  ["src/other/batch.c", <<~C, "src/other/batch.o references the restricted symbol seq_host_batch", true],
    int seq_host_batch(int x);
    int other_batch(int x);
    int other_batch(int x) { return (seq_host_batch(x)); }
  C
  ["src/other/ops.c", <<~C, "src/other/ops.o references the restricted symbol seq_febi_ops", true],
    extern const int seq_febi_ops[2];
    int other_ops(int x);
    int other_ops(int x) { return (seq_febi_ops[x & 1]); }
  C
  ["src/panel/reach.c", <<~C, "src/panel/reach.o references cm2_array_observe, defined by src/array/array.o", true],
    int cm2_array_observe(int x);
    int panel_reach(int x);
    int panel_reach(int x) { return (cm2_array_observe(x)); }
  C
  ["src/panel/spawn.c", <<~C, "src/panel/spawn.o imports posix_spawn", true],
    #include <spawn.h>
    #include <stddef.h>
    int panel_spawn(char **argv);
    int
    panel_spawn(char **argv)
    {
    	pid_t pid;
    	return (posix_spawn(&pid, argv[0], NULL, NULL, argv, NULL));
    }
  C
  ["src/panel/reap.c", <<~C, "src/panel/reap.o imports waitpid", true],
    #include <sys/wait.h>
    #include <stddef.h>
    int panel_reap(int pid);
    int panel_reap(int pid) { return (waitpid(pid, NULL, 0)); }
  C
  ["src/panel/listen.c", <<~C, "src/panel/listen.o imports bind", true],
    #include <sys/socket.h>
    int panel_listen(int fd, const struct sockaddr *address);
    int
    panel_listen(int fd, const struct sockaddr *address)
    {
    	return (bind(fd, address, sizeof(*address)));
    }
  C
  ["src/panel/reader.c", <<~C, "src/panel/reader.o imports read", true],
    #include <unistd.h>
    long panel_reader(int fd, char *bytes);
    long panel_reader(int fd, char *bytes) { return (read(fd, bytes, 1)); }
  C
  ["src/array/lights.c", <<~C, "src/array/lights.o references array_record", true],
    int array_record(int x);
    int array_lights_receive(int x);
    #define LIGHTS_NOTE(x) array_record(x)
    int array_lights_receive(int x) { return (LIGHTS_NOTE(x)); }
  C
  ["src/array/engine.c", <<~C, "src/array/engine.o references array_lights_receive, defined by src/array/lights.o", true],
    int array_lights_receive(int x);
    int array_engine(int x);
    int array_engine(int x) { return (array_lights_receive(x)); }
  C
  ["src/good/cycles.c", <<~C, "src/good/cycles.c:3: __builtin_readcyclecounter", false],
    unsigned long long good_cycles(void);
    unsigned long long good_cycles(void) {
    	return (__builtin_readcyclecounter());
    }
  C
  ["src/good/steady.c", <<~C, "src/good/steady.c:3: __builtin_readsteadycounter", false],
    unsigned long long good_steady(void);
    unsigned long long good_steady(void) {
    	return (__builtin_readsteadycounter());
    }
  C
  ["src/good/asm.c", <<~C, "src/good/asm.c:3: __asm__", false]
    void good_asm(void);
    void good_asm(void) {
    	__asm__ volatile("" : : : "memory");
    }
  C
].freeze

OPTIMIZED_CASE = ["src/good/optimized.c", <<~C, "src/good/optimized.c:4: __builtin_readcyclecounter", true].freeze
  unsigned long long good_optimized(void);
  unsigned long long good_optimized(void) {
  #ifdef __OPTIMIZE__
  	return (__builtin_readcyclecounter());
  #else
  	return (0);
  #endif
  }
C

X86_CASE = ["src/good/rdtsc.c", <<~C, "src/good/rdtsc.c:3: __builtin_ia32_rdtsc", false].freeze
  unsigned long long good_rdtsc(void);
  unsigned long long good_rdtsc(void) {
  	return (__builtin_ia32_rdtsc());
  }
C

$checks = 0
$failures = 0

def fail_case(message)
  puts("FAIL check-imports-cases: #{message}")
  $failures += 1
end

def write_source(root, path, text)
  full = File.join(root, path)
  FileUtils.mkdir_p(File.dirname(full))
  File.write(full, text)
end

def compile(root, path)
  object = File.join(root, "build", path.sub(/\.c\z/, ".o"))
  FileUtils.mkdir_p(File.dirname(object))
  _output, errors, status = Open3.capture3([CC, CC], *BUILD_FLAGS, "-c",
                                           File.join(root, path), "-o", object,
                                           stdin_data: "")
  return if status.success?

  abort("check-imports-cases: #{CC} could not compile #{path}: #{errors}")
end

def run_checker(root)
  Open3.capture3([RbConfig.ruby, "ruby"], CHECKER, "-r", root, "-t",
                 File.join(root, "imports.txt"), File.join(root, "build"),
                 CC, *CHECK_FLAGS, stdin_data: "")
end

# Whether the build's flags optimize, which decides whether code under
# __OPTIMIZE__ enters its objects.
def build_optimizes?
  output, errors, status = Open3.capture3([CC, CC], *BUILD_FLAGS, "-dM", "-E",
                                          "-x", "c", File::NULL,
                                          stdin_data: "")
  abort("check-imports-cases: #{CC} -dM -E failed: #{errors}") unless status.success?
  output.match?(/^#define __OPTIMIZE__ /)
end

def x86_64?
  output, _errors, status = Open3.capture3([CC, CC], "-dumpmachine",
                                           stdin_data: "")
  status.success? && output.start_with?("x86_64")
end

Dir.mktmpdir("cm2-check-imports") do |scratch|
  base = File.join(scratch, "base")
  File.write(File.join(scratch, "table"), TABLE)
  BASE.each do |path, text|
    write_source(base, path, text)
    compile(base, path)
  end
  FileUtils.cp(File.join(scratch, "table"), File.join(base, "imports.txt"))

  $checks += 1
  output, errors, status = run_checker(base)
  unless status.success? && output.include?("check-imports: ok")
    fail_case("the base tree does not pass: #{errors}#{output}")
  end

  # An object whose source was removed: alone, its import of usleep
  # fails the check; without its source it is no part of the library.
  stale = File.join(scratch, "stale")
  FileUtils.cp_r(base, stale)
  _, stale_text, = CASES.assoc(STALE_CASE)
  write_source(stale, STALE_CASE, stale_text)
  compile(stale, STALE_CASE)
  File.delete(File.join(stale, STALE_CASE))
  $checks += 1
  output, errors, status = run_checker(stale)
  unless status.success? && output.include?("check-imports: ok")
    fail_case("an object without its source fails the check: " \
              "#{errors}#{output}")
  end

  cases = CASES.dup
  cases << X86_CASE if x86_64?
  if build_optimizes?
    cases << OPTIMIZED_CASE
  else
    puts("check-imports-cases: the optimized case skipped: the build's " \
         "flags do not optimize")
  end
  cases.each_with_index do |(path, text, expected, compiled), index|
    root = File.join(scratch, "case#{index}")
    FileUtils.cp_r(base, root)
    write_source(root, path, text)
    compile(root, path) if compiled
    $checks += 1
    _output, errors, status = run_checker(root)
    if status.success?
      fail_case("#{path}: the check passed")
    elsif !errors.include?(expected)
      fail_case("#{path}: expected #{expected.inspect} in:\n#{errors}")
    end
  end
end

if $failures.positive?
  puts("check-imports-cases: #{$failures} of #{$checks} checks failed")
  exit(1)
end
puts("check-imports-cases: ok (#{$checks} checks)")

# SPDX-License-Identifier: BSD-2-Clause
#
# Build and test cm2. Needs GNU make 3.81 or later (macOS ships 3.81).
#
#   make              libcm2, the tools and the tests, in build/default
#   make check        build, then run the whole suite and every check of
#                     the tree, side by side (see check-run)
#   make check-asan   the suite under AddressSanitizer with leak detection
#   make check-ubsan  the suite under UndefinedBehaviorSanitizer
#   make check-tsan   the suite under ThreadSanitizer
#   make check-lsan   the suite under standalone LeakSanitizer (Linux only)
#   make check-msan   the suite under MemorySanitizer (Linux only)
#   make check-differential
#                     the engines' differential suite at five times its
#                     make check length
#   make bench        the array benchmarks, every workload and baseline
#   make fuzz         build the libFuzzer targets
#   make fuzz-run     run each fuzz target on its corpus for FUZZ_SECONDS
#   make install      install the tools into PREFIX (/usr/local), under
#                     DESTDIR when it is set
#   make uninstall    remove what make install wrote
#   make clean        remove build/
#
# Each configuration builds into its own directory, build/$(VARIANT).
# Sanitizer and fuzz builds use LLVM's clang ($(LLVM_CC)): Apple clang has
# no libFuzzer and no leak detection on macOS. Install it with
# "brew install llvm" if it is missing.
#
# Tests that need recovered Thinking Machines files read them from
# CM2_RUNTIME_DIR, the cm-runtime-6104 directory of the cmss611 archive,
# and CM2_CMSS61_F6104_DIR, the macrocode/cm2/paris/f6104 directory from
# file 2 of tape 2 of the cmss61 archive. The router testers' cases read
# TMC's component testers from CM2_CMSS61_OPTIONAL_DIR, the x-optional
# directory of tape 2 of the cmss61 archive. The replay of cold boot's
# macroinstructions also needs CM2_COLDBOOT_FIXTURE_DIR, the directory of
# the cold-boot tables research survey 22 records. The front end's
# end-to-end test boots SunOS on a copy of the disk CM2_AUTOTEST_DISK
# names, a SunOS 4.1.4 installation with the CMFE kernel and the FEBI
# round-trip test (research methods 6.2), which it never writes; its
# cold-boot test cold boots the machine from a copy of the disk
# CM2_COLDBOOT_DISK names, one with the CMSS 6.1.1 runtime installed
# (research survey 11), and also needs CM2_RUNTIME_DIR; its Lisp cold
# boot, scenario coldboot-lisp, needs CM2_STARLISP_BAND in its place, the
# user's copy of TMC's *Lisp band "starlisp" for the sun4. The image
# builder's end-to-end test builds an image from the media directory
# CM2_MEDIA_DIR names, which holds the Internet Archive dump of the
# SunOS 4.1.4 CD (research survey 10) and Bitsavers' cmss61.zip,
# cmss611.zip and cmss612.zip, or symbolic links to them, and never
# writes them; with the optional cstar603.zip, graphics20.zip and
# prism12.zip there too it also checks C*, CMSR and Prism, and with
# CM2_XVFB naming an Xvfb program it checks the pictures a CMSR program
# and a *Graphics demo draw on a private 8-bit Xvfb server it starts.
# Each group is
# skipped with a message when its variable is unset. They reach
# the tests through the environment, never through a recipe's command
# line.
# The known-file table's firmware entry is checked against QEMU's own
# file when CM2_OPENBIOS_SPARC32 names the pc-bios/openbios-sparc32 of
# QEMU 11.1.2. check-separation compares cm2's tree with the historical
# checkout that CM2_HISTORICAL_DIR names, or else the one the gitignored
# .research link points at, and with CM2_REQUIRE_HISTORICAL=1 fails when
# neither names one.
export CM2_RUNTIME_DIR
export CM2_CMSS61_F6104_DIR
export CM2_CMSS61_OPTIONAL_DIR
export CM2_COLDBOOT_FIXTURE_DIR
export CM2_AUTOTEST_DISK
export CM2_COLDBOOT_DISK
export CM2_STARLISP_BAND
export CM2_MEDIA_DIR
export CM2_XVFB
export CM2_OPENBIOS_SPARC32
export CM2_HISTORICAL_DIR
export CM2_REQUIRE_HISTORICAL

VARIANT		?= default
BUILD		:= build/$(VARIANT)

UNAME_S		:= $(shell uname -s)

LLVM_PREFIX	?= $(shell brew --prefix llvm 2>/dev/null)
ifeq ($(UNAME_S),Darwin)
LLVM_CC		?= $(LLVM_PREFIX)/bin/clang
else
LLVM_CC		?= clang
endif

FUZZ_SECONDS	?= 60
# fuzz_seq_restore is slow: it puts a 1 MiB control store of zero words
# into each input per core, and runs 16 to 22 inputs a second in the
# fuzz build (Apple M3 Max, Homebrew clang 23.1.4, ASan, UBSan and
# libFuzzer, 30 s from the seed corpus at load average 50), so
# FUZZ_SECONDS gives it about a thousand inputs.
# Longest fuzz input: past CM2_CONFIG_MAX_BYTES (65536), so the fuzzer
# reaches the size limit. A target that needs other inputs names its own
# limit in tests/fuzz/NAME.max_len.
FUZZ_MAX_LEN	?= 66000

OPTIMIZE	?= -O2 -g
WARNINGS	:= -Wall -Wextra -Wpedantic -Werror -Wconversion -Wshadow \
		    -Wstrict-prototypes -Wmissing-prototypes -Wswitch-enum \
		    -Wformat=2 -Wundef -Wcast-qual -Wvla -Wimplicit-fallthrough
SAN_FLAGS	?=

# Platform differences stay here and in src/platform/.
ifeq ($(UNAME_S),Linux)
PLATFORM_CPPFLAGS := -D_DEFAULT_SOURCE
PLATFORM_LDLIBS	:= -pthread
else
PLATFORM_CPPFLAGS :=
PLATFORM_LDLIBS	:=
endif

# cm2's own code. SoftFloat's headers are not on its include path:
# src/fpu/softfloat_cm2.h reaches softfloat.h by a relative path and
# defines THREAD_LOCAL first, so it is the only way to include it.
# CM2_CODE_FLAGS are the flags that decide the code: the language,
# optimization, sanitizers, macros and include paths. The import check
# preprocesses with them too, so it reads each source as it compiles.
CM2_CODE_FLAGS	= -std=c17 $(OPTIMIZE) $(SAN_FLAGS) $(PLATFORM_CPPFLAGS) \
		    $(SHA2_FEATURES) -Iinclude -Isrc $(CFLAGS)
CM2_CFLAGS	= $(CM2_CODE_FLAGS) $(WARNINGS) -MMD -MP
LINK_FLAGS	= $(SAN_FLAGS) $(LDFLAGS)

# FreeBSD's SHA-256 (sys/crypto/sha2 of release/15.1.0), vendored
# unmodified. sha256c.c is compiled once with its portable transform and,
# for arm64 targets, once more with the ARMv8 SHA-2 transform; the glue
# headers rename each copy's functions and stand in for the FreeBSD
# headers macOS and glibc lack (see third_party/freebsd-sha2-cm2/
# sha256_variants.h). src/core/sha256.c is the only cm2 file that sees
# the FreeBSD headers.
SHA2_DIR	:= third_party/freebsd-sha2
SHA2_GLUE	:= third_party/freebsd-sha2-cm2
SHA2_CFLAGS	= -std=c17 $(OPTIMIZE) -w $(SAN_FLAGS) $(PLATFORM_CPPFLAGS) \
		    -I$(SHA2_GLUE)/system -I$(SHA2_GLUE) -I$(SHA2_DIR) -MMD -MP
SHA2_OBJS	:= $(BUILD)/freebsd-sha2/sha256c_portable.o
# The compiler's target, not the host, decides: a cross or x86-64
# compiler on an arm64 Mac gets no ARMv8 code. CFLAGS take part, so
# "-target" or "-arch" there changes the answer.
TARGET_MACHINE	:= $(shell $(CC) $(CFLAGS) -dumpmachine)
# Whether this build has the hardware copy; check-sha256-builds.sh is told,
# so a renamed object cannot switch its check off.
SHA2_HARDWARE	:= no
ifneq ($(filter arm64-% aarch64-%,$(TARGET_MACHINE)),)
SHA2_HARDWARE	:= yes
SHA2_OBJS	+= $(BUILD)/freebsd-sha2/sha256c_arm64_build.o \
		    $(BUILD)/freebsd-sha2/sha256c_arm64.o
SHA2_FEATURES	:= -DCM2_HAVE_SHA256_ARM64
ifeq ($(UNAME_S),Linux)
SHA2_ARM64_ARCH	:= -march=armv8-a+crypto
endif
endif

# Every file in these places is built; adding one needs no Makefile edit.
LIB_SRCS	:= $(wildcard src/*/*.c)
LIB_OBJS	:= $(patsubst %.c,$(BUILD)/%.o,$(LIB_SRCS)) $(SHA2_OBJS)
LIB		:= $(BUILD)/libcm2.a

TOOL_SRCS	:= $(wildcard tools/*.c)
TOOLS		:= $(patsubst tools/%.c,$(BUILD)/bin/%,$(TOOL_SRCS))
# The cm2-emu command is built from every file in tools/cm2-emu/, one per
# command and the dispatch that selects among them.
CM2_EMU_SRCS	:= $(wildcard tools/cm2-emu/*.c)
CM2_EMU_OBJS	:= $(patsubst tools/%.c,$(BUILD)/tools/%.o,$(CM2_EMU_SRCS))
TOOLS		+= $(BUILD)/bin/cm2-emu

TEST_SRCS	:= $(wildcard tests/test_*.c)
TESTS		:= $(patsubst tests/%.c,$(BUILD)/tests/%,$(TEST_SRCS))
HARNESS_OBJ	:= $(BUILD)/tests/harness.o
# tests/support/ holds code that tests and fuzz targets share and the
# library must not contain, such as the front end's stand-in machine.
TEST_SUPPORT_SRCS := $(wildcard tests/support/*.c)
TEST_SUPPORT_OBJS := $(patsubst tests/%.c,$(BUILD)/tests/%.o,$(TEST_SUPPORT_SRCS))
TEST_SUPPORT_LIB := $(BUILD)/libcm2test.a
TOOL_TESTS	:= $(wildcard tests/tools/*.sh)
# panel-feed writes the front-panel viewer's channel through the panel
# code cm2-emu uses, for the viewer's wire-agreement test in
# tools/panel/test-panel-wire.rb, which runs it from CM2_PANEL_FEED.
PANEL_FEED	:= $(BUILD)/tests/panel-feed
PANEL_FEED_OBJ	:= $(BUILD)/tests/panel-feed.o
# binary-trace writes the snapshots and recordings with which
# tests/tools/cm2-emu.sh tests cm2-emu replay's snapshot operand.
BINARY_TRACE	:= $(BUILD)/tests/binary-trace
BINARY_TRACE_OBJ := $(BUILD)/tests/binary-trace.o

# The microword generator writes the C that depends on the microword
# format from the field table. Its output is committed; make generate
# rewrites it and make check-generated compares a fresh generation with
# it. The generator links nothing from libcm2, so it builds when the
# generated files are stale or missing, and no ordinary build runs it.
GEN_SRCS	:= tools/gen/microword-gen.c tools/gen/field_table.c \
		    tools/gen/declared.c
GEN_OBJS	:= $(patsubst tools/%.c,$(BUILD)/tools/%.o,$(GEN_SRCS))
MICROWORD_GEN	:= $(BUILD)/gen/microword-gen
FIELD_TABLE	:= research/microword-fields.txt
GENERATED	:= include/cm2/bundle_gen.h src/seq/microword_gen.h \
		    src/seq/microword_gen.c src/seq/microword_form_gen.h \
		    src/seq/microword_form_gen.c

# The state schema generator writes owners' structs and functions from
# each schema file, checking the schema with the Datalog rules of
# tools/gen/state.dl, which the vendored awklog evaluates in an awk
# subprocess (docs/design-state-schema.md). Like the microword
# generator's, its output is committed and no ordinary build runs it.
# The files each schema writes are the ones its output line names.
STATE_GEN_SRCS	:= tools/gen/state-gen.c tools/gen/state_schema.c \
		    tools/gen/state_emit.c tools/gen/declared.c
STATE_GEN_OBJS	:= $(patsubst tools/%.c,$(BUILD)/tools/%.o,$(STATE_GEN_SRCS))
STATE_GEN	:= $(BUILD)/gen/state-gen
STATE_SCHEMAS	:= src/core/timing.schema src/core/machine.schema \
		   src/febi/state.schema tests/support/state.schema \
		   src/net/router.schema src/sprint/state.schema \
		   src/seq/state.schema src/frontend/funnel.schema \
		   src/io/io.schema
# The generated files include each other by their paths under the
# include directories, tests/ among them for tests/support/.
STATE_GEN_FLAGS	:= -I tests

# tests/fuzz/fuzz_NAME.c is the fuzz target for one parser and
# tests/fuzz/corpus/NAME/ its seed corpus. Every build replays the corpus
# through the target with a plain driver; the fuzz build links libFuzzer.
FUZZ_NAMES	:= $(patsubst tests/fuzz/fuzz_%.c,%,$(wildcard tests/fuzz/fuzz_*.c))
REPLAYS		:= $(patsubst %,$(BUILD)/fuzz/replay_%,$(FUZZ_NAMES))
FUZZERS		:= $(patsubst %,$(BUILD)/fuzz/fuzz_%,$(FUZZ_NAMES))

# Berkeley SoftFloat 3e and TestFloat 3e, vendored. TestFloat is
# unmodified; SoftFloat carries the local patches listed in
# third_party/softfloat/PATCHES.txt.
include third_party/softfloat.mk
include third_party/testfloat.mk

SOFTFLOAT_DIR	:= third_party/softfloat/source
# The specialization decides SoftFloat's NaN results: which NaN an
# invalid operation produces and how NaN operands propagate. 8086-SSE is
# the distribution's default for its Linux-x86_64-GCC build and was taken
# for that reason only. No specialization gives the guest's NaN
# behavior: the WTL3132 generates no NaN from arithmetic, its diadic
# "ALU only" functions and fabs clamp NaN operands to infinity, and
# other NaN operands are undefined (WTL3132 data sheet pp. 14, 43);
# the controller data sheet that describes the WTL3164 shows a NaN, all
# ones below the sign, that no specialization returns (NS32580 data
# sheet pp. 4-5). The NaN results belong to the FPU models' wrappers
# (design-sprint-fpu.md, one of the feature designs docs/design.md
# lists); TODO.md tracks what the sources leave open.
SOFTFLOAT_SPECIALIZE ?= 8086-SSE
# Per-thread rounding mode and exception flags. SoftFloat and TestFloat
# get the definition here; cm2's code gets the same one from
# src/fpu/softfloat_cm2.h.
SOFTFLOAT_DEFINES := -DTHREAD_LOCAL=_Thread_local
SOFTFLOAT_CFLAGS = -std=c17 $(OPTIMIZE) -w $(SAN_FLAGS) $(SOFTFLOAT_DEFINES) \
		    -DSOFTFLOAT_FAST_INT64 -DSOFTFLOAT_ROUND_ODD \
		    -DINLINE_LEVEL=5 -DSOFTFLOAT_FAST_DIV32TO16 \
		    -DSOFTFLOAT_FAST_DIV64TO32 -Ithird_party/softfloat-cm2 \
		    -I$(SOFTFLOAT_DIR)/$(SOFTFLOAT_SPECIALIZE) \
		    -I$(SOFTFLOAT_DIR)/include -MMD -MP
SOFTFLOAT_LIB	:= $(BUILD)/libsoftfloat.a
SOFTFLOAT_OBJS	:= \
		    $(patsubst %,$(BUILD)/softfloat/%.o,$(SOFTFLOAT_GENERIC_NAMES)) \
		    $(patsubst %,$(BUILD)/softfloat/spec/%.o,$(SOFTFLOAT_SPECIALIZED_NAMES))

TESTFLOAT_DIR	:= third_party/testfloat/source
TESTFLOAT_CFLAGS = -std=c17 $(OPTIMIZE) -w $(SAN_FLAGS) $(SOFTFLOAT_DEFINES) \
		    -DFLOAT16 -DFLOAT64 -DEXTFLOAT80 -DFLOAT128 \
		    -DFLOAT_ROUND_ODD -Ithird_party/testfloat-cm2 \
		    -I$(TESTFLOAT_DIR)/subj-C -I$(TESTFLOAT_DIR) \
		    -I$(SOFTFLOAT_DIR)/include -MMD -MP
TESTFLOAT_LIB	:= $(BUILD)/libtestfloat.a
TESTFLOAT_OBJS	:= $(patsubst %,$(BUILD)/testfloat/%.o,$(TESTFLOAT_LIB_NAMES))
TESTFLOAT_PROGRAM_OBJS := $(patsubst %,$(BUILD)/testfloat/%.o,\
		    $(TESTSOFTFLOAT_NAMES) $(TESTFLOAT_GEN_NAMES))
TESTSOFTFLOAT	:= $(BUILD)/testfloat/testsoftfloat
TESTFLOAT_GEN	:= $(BUILD)/testfloat/testfloat_gen

# The SoftFloat functions testsoftfloat checks, each against TestFloat's
# own slow reference implementation, in every run of the suite: the
# single- and double-precision operations and conversions the Weitek FPU
# models will use, and the half-precision and 80-bit extended ones, whose
# runs under the sanitizers keep the local patches in
# third_party/softfloat/PATCHES.txt covered. The quadruple-precision
# functions are left out: no model uses them and no patch touches them.
TESTFLOAT_FUNCTIONS := \
	ui32_to_f32 ui32_to_f64 ui64_to_f32 ui64_to_f64 \
	i32_to_f32 i32_to_f64 i64_to_f32 i64_to_f64 \
	f32_to_ui32 f32_to_ui64 f32_to_i32 f32_to_i64 \
	f32_to_ui32_r_minMag f32_to_ui64_r_minMag f32_to_i32_r_minMag \
	f32_to_i64_r_minMag f32_to_f64 f32_roundToInt f32_add f32_sub \
	f32_mul f32_div f32_rem f32_sqrt f32_eq f32_le f32_lt \
	f32_eq_signaling f32_le_quiet f32_lt_quiet \
	f64_to_ui32 f64_to_ui64 f64_to_i32 f64_to_i64 \
	f64_to_ui32_r_minMag f64_to_ui64_r_minMag f64_to_i32_r_minMag \
	f64_to_i64_r_minMag f64_to_f32 f64_roundToInt f64_add f64_sub \
	f64_mul f64_div f64_rem f64_sqrt f64_eq f64_le f64_lt \
	f64_eq_signaling f64_le_quiet f64_lt_quiet \
	ui32_to_f16 ui64_to_f16 i32_to_f16 i64_to_f16 \
	f16_to_ui32 f16_to_ui64 f16_to_i32 f16_to_i64 \
	f16_to_ui32_r_minMag f16_to_ui64_r_minMag f16_to_i32_r_minMag \
	f16_to_i64_r_minMag f16_to_f32 f16_to_f64 f32_to_f16 f64_to_f16 \
	f16_roundToInt f16_add f16_sub f16_mul f16_div f16_rem f16_sqrt \
	f16_eq f16_le f16_lt f16_eq_signaling f16_le_quiet f16_lt_quiet \
	ui32_to_extF80 ui64_to_extF80 i32_to_extF80 i64_to_extF80 \
	extF80_to_ui32 extF80_to_ui64 extF80_to_i32 extF80_to_i64 \
	extF80_to_ui32_r_minMag extF80_to_ui64_r_minMag extF80_to_i32_r_minMag \
	extF80_to_i64_r_minMag f16_to_extF80 f32_to_extF80 f64_to_extF80 \
	extF80_to_f16 extF80_to_f32 extF80_to_f64 extF80_roundToInt \
	extF80_add extF80_sub extF80_mul extF80_div extF80_rem extF80_sqrt \
	extF80_eq extF80_le extF80_lt extF80_eq_signaling extF80_le_quiet \
	extF80_lt_quiet

# Three-operand functions have so many cases that all rounding modes take
# about 30 s each; they are checked in round-to-nearest-even, the mode the
# FPU models use most.
TESTFLOAT_NEAR_EVEN_FUNCTIONS := f16_mulAdd f32_mulAdd f64_mulAdd

# The strict sanitizer settings the project requires: leaks,
# use-after-return and initialization order fail the run, allocations may
# return NULL, and the first report stops the program.
ASAN_STRICT	:= detect_leaks=1:detect_stack_use_after_return=1:check_initialization_order=1:strict_init_order=1:allocator_may_return_null=1:strict_string_checks=1:halt_on_error=1:abort_on_error=0
UBSAN_STRICT	:= print_stacktrace=1:halt_on_error=1
TSAN_STRICT	:= halt_on_error=1:second_deadlock_stack=1:allocator_may_return_null=1
LSAN_STRICT	:= allocator_may_return_null=1
MSAN_STRICT	:= halt_on_error=1:allocator_may_return_null=1

# A report must fail the suite whatever exit status the test expects, and
# tool tests expect status 1 from refused input. Under check-VARIANT a
# report that stops the program exits with status 86, which no cm2
# program uses; but a leak found at exit keeps a nonzero status the
# program chose, so the status alone cannot tell. check-run therefore
# also sends every report to a file in SAN_REPORT_DIR instead of stderr,
# by adding log_path to each sanitizer's options, and fails when a file
# there holds a report, and prints it. A report thus fails the suite
# even where a test expects status 1, accepts any nonzero status or
# discards the output. The directory check-run empties, the one the
# sanitizers write to and the one it scans are all SAN_REPORT_DIR,
# under the BUILD that check-run builds in, whatever sets BUILD.
#
# A report names its sanitizer followed by a colon ("ERROR:
# LeakSanitizer:", "WARNING: ThreadSanitizer:") or says "runtime error:".
# The files may also hold the warning ASan prints for an allocation it
# refuses under allocator_may_return_null, which tests of allocation
# failure cause on purpose and which is not a report. fuzz-run keeps
# reports on stderr, since libFuzzer stops at the first.
SAN_REPORT_DIR	= $(BUILD)/sanitizer-reports
SAN_EXIT	:= exitcode=86

# The objects of programs, named here so make keeps them between builds
# instead of deleting them as intermediate files of the link rules.
PROGRAM_OBJS	:= $(patsubst tools/%.c,$(BUILD)/tools/%.o,$(TOOL_SRCS)) $(CM2_EMU_OBJS) \
		    $(patsubst tests/%.c,$(BUILD)/tests/%.o,$(TEST_SRCS)) \
		    $(patsubst %,$(BUILD)/tests/fuzz/fuzz_%.o,$(FUZZ_NAMES)) \
		    $(BUILD)/tests/fuzz/replay.o $(PANEL_FEED_OBJ) \
		    $(BINARY_TRACE_OBJ)

.PHONY: all build-all check check-run check-headers check-ascii \
	generate check-generated \
	check-ruby check-research check-frontend-tools check-frontend-fw \
	check-panel \
	check-separation \
	check-engine-sources check-symbol-names check-softfloat-includes \
	check-frontend-includes check-imports \
	check-asan check-ubsan check-tsan check-lsan check-msan \
	check-differential bench require-llvm fuzz fuzz-run install uninstall \
	clean

all: build-all

build-all: $(LIB) $(TOOLS) $(TESTS) $(PANEL_FEED) $(BINARY_TRACE) $(REPLAYS) \
	    $(PROGRAM_OBJS) \
	    $(TESTSOFTFLOAT) $(TESTFLOAT_GEN)

# --- libcm2, tools and tests -------------------------------------------

$(BUILD)/src/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(CM2_CFLAGS) -c $< -o $@

$(BUILD)/src/core/sha256.o: CM2_CFLAGS += -I$(SHA2_GLUE) -I$(SHA2_DIR)

# The FPU models' host fast path rounds every operation on its own: no
# multiply and add may fuse (docs/design-fpu.md 6.4).
$(BUILD)/src/fpu/fpu_fast.o: CM2_CFLAGS += -ffp-contract=off

$(LIB): $(LIB_OBJS)
	@mkdir -p $(@D)
	rm -f $@
	$(AR) rcs $@ $(LIB_OBJS)

$(BUILD)/tools/%.o: tools/%.c
	@mkdir -p $(@D)
	$(CC) $(CM2_CFLAGS) -c $< -o $@

# cm2-bench prints the flags its build used.
$(BUILD)/tools/cm2-bench.o: CM2_CFLAGS += \
    -DCM2_BUILD_FLAGS='"$(strip $(OPTIMIZE) $(SAN_FLAGS) $(CFLAGS))"'

# libcm2's FPU models call SoftFloat (src/fpu/wtl3132_arith.c,
# wtl3164_arith.c), so every program that links libcm2 links it too.
$(BUILD)/bin/%: $(BUILD)/tools/%.o $(LIB) $(SOFTFLOAT_LIB)
	@mkdir -p $(@D)
	$(CC) $(LINK_FLAGS) $< $(LIB) $(SOFTFLOAT_LIB) $(PLATFORM_LDLIBS) -o $@

$(BUILD)/bin/cm2-emu: $(CM2_EMU_OBJS) $(LIB) $(SOFTFLOAT_LIB)
	@mkdir -p $(@D)
	$(CC) $(LINK_FLAGS) $(CM2_EMU_OBJS) $(LIB) $(SOFTFLOAT_LIB) \
	    $(PLATFORM_LDLIBS) -o $@

$(BUILD)/tests/%.o: tests/%.c
	@mkdir -p $(@D)
	$(CC) $(CM2_CFLAGS) -c $< -o $@

# Tests and fuzz targets include tests/support/ headers as "support/...".
$(BUILD)/tests/%.o: CM2_CFLAGS += -Itests

$(TEST_SUPPORT_LIB): $(TEST_SUPPORT_OBJS)
	@mkdir -p $(@D)
	rm -f $@
	$(AR) rcs $@ $(TEST_SUPPORT_OBJS)

# The harness object is named only in the pattern rule below, so make would
# take it for an intermediate file and delete it after every build.
.SECONDARY: $(HARNESS_OBJ)

$(PANEL_FEED): $(PANEL_FEED_OBJ) $(LIB) $(SOFTFLOAT_LIB)
	$(CC) $(LINK_FLAGS) $(PANEL_FEED_OBJ) $(LIB) $(SOFTFLOAT_LIB) \
	    $(PLATFORM_LDLIBS) -o $@

$(BINARY_TRACE): $(BINARY_TRACE_OBJ) $(TEST_SUPPORT_LIB) $(LIB) \
	    $(SOFTFLOAT_LIB)
	$(CC) $(LINK_FLAGS) $(BINARY_TRACE_OBJ) $(TEST_SUPPORT_LIB) $(LIB) \
	    $(SOFTFLOAT_LIB) $(PLATFORM_LDLIBS) -o $@

$(BUILD)/tests/test_%: $(BUILD)/tests/test_%.o $(HARNESS_OBJ) \
	    $(TEST_SUPPORT_LIB) $(LIB) $(SOFTFLOAT_LIB)
	$(CC) $(LINK_FLAGS) $< $(HARNESS_OBJ) $(TEST_EXTRA_OBJS) \
	    $(TEST_SUPPORT_LIB) $(LIB) $(SOFTFLOAT_LIB) $(PLATFORM_LDLIBS) -o $@

# The FPU models' arithmetic tests compare the wrappers with TestFloat's
# slowfloat, a reference independent of SoftFloat (design-fpu.md 11.2).
# The test declares the slowfloat functions it calls itself, so no
# TestFloat header joins cm2's include path.
TEST_FPU_ARITH_EXTRA := $(BUILD)/testfloat/slowfloat.o $(TESTFLOAT_LIB)
$(BUILD)/tests/test_fpu_arith: $(TEST_FPU_ARITH_EXTRA)
$(BUILD)/tests/test_fpu_arith: TEST_EXTRA_OBJS = $(TEST_FPU_ARITH_EXTRA)

$(BUILD)/fuzz/replay_%: $(BUILD)/tests/fuzz/fuzz_%.o \
	    $(BUILD)/tests/fuzz/replay.o $(TEST_SUPPORT_LIB) $(LIB) \
	    $(SOFTFLOAT_LIB)
	@mkdir -p $(@D)
	$(CC) $(LINK_FLAGS) $^ $(PLATFORM_LDLIBS) -o $@

# The field-table fuzz target exercises the generator's reader, which is
# not part of libcm2.
$(BUILD)/fuzz/replay_field_table $(BUILD)/fuzz/fuzz_field_table: \
	    $(BUILD)/tools/gen/field_table.o

# --- The microword generator --------------------------------------------

$(MICROWORD_GEN): $(GEN_OBJS)
	@mkdir -p $(@D)
	$(CC) $(LINK_FLAGS) $(GEN_OBJS) -o $@

$(STATE_GEN): $(STATE_GEN_OBJS)
	@mkdir -p $(@D)
	$(CC) $(LINK_FLAGS) $(STATE_GEN_OBJS) -o $@

# Rewrite the generated files in the tree from the field table and the
# state schemas.
generate: $(MICROWORD_GEN) $(STATE_GEN)
	$(MICROWORD_GEN) -o . $(FIELD_TABLE)
	@for schema in $(STATE_SCHEMAS); do \
		echo "$(STATE_GEN) $(STATE_GEN_FLAGS) -o . $$schema"; \
		$(STATE_GEN) $(STATE_GEN_FLAGS) -o . $$schema || exit 1; \
	done

# Generate into the build directory and compare with the tree, naming
# every file that differs; and check that each private include has
# exactly one includer, the owning file its schema names. Like each
# check of the tree, its command is a variable that its target and
# check-run's job list both run.
CHECK_GENERATED	= sh tests/check-generated.sh $(BUILD)/generated \
		    $(MICROWORD_GEN) $(FIELD_TABLE) '$(GENERATED)' \
		    $(STATE_GEN) '$(STATE_GEN_FLAGS)' '$(STATE_SCHEMAS)'

check-generated: $(MICROWORD_GEN) $(STATE_GEN)
	@$(CHECK_GENERATED)

# --- FreeBSD SHA-256 ----------------------------------------------------

$(BUILD)/freebsd-sha2/sha256c_portable.o: $(SHA2_DIR)/sha256c.c
	@mkdir -p $(@D)
	$(CC) $(SHA2_CFLAGS) -include sha256_portable.h -c $< -o $@

$(BUILD)/freebsd-sha2/sha256c_arm64_build.o: $(SHA2_DIR)/sha256c.c
	@mkdir -p $(@D)
	$(CC) $(SHA2_CFLAGS) -DARM64_SHA2 -include sha256_arm64.h -c $< -o $@

$(BUILD)/freebsd-sha2/sha256c_arm64.o: $(SHA2_DIR)/sha256c_arm64.c
	@mkdir -p $(@D)
	$(CC) $(SHA2_CFLAGS) $(SHA2_ARM64_ARCH) -DARM64_SHA2 -include compat.h \
	    -c $< -o $@

# --- SoftFloat and TestFloat --------------------------------------------

$(BUILD)/softfloat/%.o: $(SOFTFLOAT_DIR)/%.c
	@mkdir -p $(@D)
	$(CC) $(SOFTFLOAT_CFLAGS) -c $< -o $@

$(BUILD)/softfloat/spec/%.o: $(SOFTFLOAT_DIR)/$(SOFTFLOAT_SPECIALIZE)/%.c
	@mkdir -p $(@D)
	$(CC) $(SOFTFLOAT_CFLAGS) -c $< -o $@

$(SOFTFLOAT_LIB): $(SOFTFLOAT_OBJS)
	rm -f $@
	$(AR) rcs $@ $(SOFTFLOAT_OBJS)

$(BUILD)/testfloat/%.o: $(TESTFLOAT_DIR)/%.c
	@mkdir -p $(@D)
	$(CC) $(TESTFLOAT_CFLAGS) -c $< -o $@

$(TESTFLOAT_LIB): $(TESTFLOAT_OBJS)
	rm -f $@
	$(AR) rcs $@ $(TESTFLOAT_OBJS)

$(TESTSOFTFLOAT): $(patsubst %,$(BUILD)/testfloat/%.o,$(TESTSOFTFLOAT_NAMES)) \
	    $(TESTFLOAT_LIB) $(SOFTFLOAT_LIB)
	$(CC) $(LINK_FLAGS) $^ -lm -o $@

$(TESTFLOAT_GEN): $(patsubst %,$(BUILD)/testfloat/%.o,$(TESTFLOAT_GEN_NAMES)) \
	    $(TESTFLOAT_LIB) $(SOFTFLOAT_LIB)
	$(CC) $(LINK_FLAGS) $^ -lm -o $@

# --- Running the suite --------------------------------------------------

# Run everything and report every failure before failing: the check that
# each SHA-256 build holds its own transform, the unit tests (each under
# every fast-path set), the fuzz-corpus replays, the tool tests, the
# panel viewer's wire agreement with the build's panel-feed, TestFloat's
# check of the SoftFloat build, and the check that no program wrote a
# sanitizer report. make check sets CHECK_TREE, which adds the checks of
# the tree, whose targets also run them on their own: check-ascii,
# check-headers, check-generated, check-separation, each test of
# check-research and check-frontend-tools, the panel viewer's other
# tests (check-panel), check-engine-sources, check-symbol-names,
# check-softfloat-includes and check-frontend-includes. Each such check's
# command is one variable (CHECK_ASCII and so on, beside its target),
# which the target and the job list below both run.
#
# Each of those programs, each SoftFloat function and each check is a job
# of its own, and tests/run-jobs.rb runs CHECK_JOBS jobs at a time: by
# default one per host CPU; CHECK_JOBS=1 runs them one after another. It
# prints each job's output whole, in the order of the job list below, and
# names each job that fails. The jobs are independent by rule: a job
# writes only to its own output file and to temporary files and
# directories it creates for itself (mkstemp, mkdtemp, mktemp -d), and a
# sanitizer appends its process ID to the name of its report file, so no
# two jobs write the same file and every report reaches SAN_REPORT_DIR.
# check-generated writes $(BUILD)/generated, which no other job reads;
# the generators it runs are built before any job starts.
#
# Two kinds of test are not plain jobs, and the rule for each is:
#
# - Split a suite (CHECK_SPLIT_TESTS) when its run under every fast-path
#   set would by itself outlast the rest of the job list, so the list
#   would wait on it. It then runs once per set, each set a job of its
#   own. The sets are the ones the suite lists itself
#   (CM2_TEST_LIST_FASTPATH_SETS, tests/harness.h), so the jobs cover
#   exactly the sets one run would; a suite whose listing fails runs as
#   one job under every set. A split suite whose cases compare one set
#   with another computes the other itself (harness.h). Six suites
#   qualify. test_coldboot_replay takes about 640 s under every set,
#   against 52 s for the next longest of the other suites (default build,
#   16 jobs, the primary host at a load average near 50); without its
#   inputs it skips at once, and then runs as one job, so it says so
#   once. test_snapshot_continue takes about 330 s, each case saving and
#   restoring 35 MB snapshots (default build, run alone under every set,
#   the primary host at a one-minute load average of 11 to 16).
#   test_seq_pairs takes about 490 s, its pairs comparing machines of up
#   to 65,536 processors at every access; its longest set, all fast
#   paths, takes about 62 s (default build, run alone under every set,
#   the primary host at a one-minute load average of 35 to 175).
#   test_seq_scan takes about 57 s, each set booting the recovered image
#   on up to three machines and walking two arrays of 65,536-bit memory
#   (default build, run alone under every set, the primary host at a
#   one-minute load average near 5); without CM2_RUNTIME_DIR it skips at
#   once and runs as one job. test_seq_active takes about 133 s, its
#   longest set, all fast paths, about 26 s, each pair comparing a
#   stepping rig's array state with a skipping one's at every limit
#   (default build, run alone under every set, the primary host at a
#   one-minute load average near 5). test_router_send takes about 125 s,
#   each set booting the recovered image on an 8,192-processor machine
#   of each chip kind (default build, run alone under every set, the
#   primary host at a one-minute load average of 9 to 12); without
#   CM2_RUNTIME_DIR it skips at once and runs as one job.
# - Run a test alone, after the job list (CHECK_ALONE_TEST), when it
#   relies on host timing that load from other jobs could break and that
#   no bound absorbs; the Ruby tests' bounds leave room for load through
#   tests/time-bounds.rb. tests/frontend-tools/test-console.rb requires,
#   for one, that a line its stand-in guest printed 0.1 s earlier be in
#   the socket already.
#
# make keeps the harness's two variables out of every recipe (unexport,
# below), so a stray one in the user's environment cannot empty or
# shrink the suite; the job list sets them where it means to.
CHECK_JOBS	?= $(shell sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 1)
CHECK_OUTPUT_DIR = $(BUILD)/check-output
CHECK_SPLIT_TESTS := test_seq_pairs test_snapshot_continue test_seq_active \
		     $(if $(and $(CM2_COLDBOOT_FIXTURE_DIR),$(CM2_RUNTIME_DIR)),test_coldboot_replay) \
		     $(if $(CM2_RUNTIME_DIR),test_seq_scan test_router_send)
CHECK_ALONE_TEST := tests/frontend-tools/test-console.rb
unexport CM2_TEST_LIST_FASTPATH_SETS CM2_TEST_FASTPATH_SET

# The job list, CHECK_JOB_LIST, is one job per line: its name, a tab, and
# a shell command with no newline in it; job NAME COMMAND writes one
# line. The list is written by a subshell under set -e whose last act is
# the line "end of jobs", and the runner starts only if that subshell
# succeeded; the runner itself refuses a list without the line. So a
# list whose making failed part way never runs as if it were whole. The
# subshell is a statement of its own, not an if condition, where the
# shell would ignore set -e.
#
# CHECK_JOB_TIMEOUT is the seconds a job may run before it is stopped
# and fails. The slowest job is a set of test_coldboot_replay without
# the packed engine: 349 s under AddressSanitizer with the eleven sets
# side by side, the primary host at a load average near 40. An hour
# leaves room for a host twice as loaded and for ThreadSanitizer's
# slower runs, and still ends a hung job.
CHECK_JOB_LIST	= $(BUILD)/check-jobs
CHECK_JOB_TIMEOUT ?= 3600

check-run: check-ruby build-all $(MICROWORD_GEN) $(STATE_GEN)
	@rm -rf $(SAN_REPORT_DIR) $(CHECK_OUTPUT_DIR) $(CHECK_JOB_LIST)
	@mkdir -p $(SAN_REPORT_DIR) $(CHECK_OUTPUT_DIR)
	@failed=0; \
	log=log_path=$(abspath $(SAN_REPORT_DIR))/report; \
	export ASAN_OPTIONS="$${ASAN_OPTIONS:+$$ASAN_OPTIONS:}$$log" \
	    UBSAN_OPTIONS="$${UBSAN_OPTIONS:+$$UBSAN_OPTIONS:}$$log" \
	    TSAN_OPTIONS="$${TSAN_OPTIONS:+$$TSAN_OPTIONS:}$$log" \
	    LSAN_OPTIONS="$${LSAN_OPTIONS:+$$LSAN_OPTIONS:}$$log" \
	    MSAN_OPTIONS="$${MSAN_OPTIONS:+$$MSAN_OPTIONS:}$$log"; \
	tool_env="CC='$(CC)' CM2_WARNINGS='$(WARNINGS)'"; \
	tool_env="$$tool_env CM2_CPPFLAGS='$(PLATFORM_CPPFLAGS)'"; \
	testfloat="sh tests/testsoftfloat.sh $(TESTSOFTFLOAT)"; \
	job() { printf '%s\t%s\n' "$$1" "$$2"; }; \
	( \
		set -e; \
		if [ '$(CHECK_TREE)' = yes ]; then \
			job check-ascii "$(CHECK_ASCII)"; \
			job check-headers "$(CHECK_HEADERS)"; \
			job check-generated "$(CHECK_GENERATED)"; \
			job check-separation "$(CHECK_SEPARATION)"; \
			for test in $(RESEARCH_TESTS); do \
				job "$$test" "$(RUN_RESEARCH_TEST) $$test"; \
			done; \
			for test in $(FRONTEND_TOOL_TESTS); do \
				[ "$$test" = $(CHECK_ALONE_TEST) ] && continue; \
				job "$$test" "$(RUN_FRONTEND_TOOL_TEST) $$test"; \
			done; \
			for test in $(PANEL_TESTS); do \
				job "$$test" "$(RUN_PANEL_TEST) $$test"; \
			done; \
			job check-engine-sources "$(CHECK_ENGINE_SOURCES)"; \
			job check-symbol-names "$(CHECK_SYMBOL_NAMES)"; \
			job check-softfloat-includes \
			    "$(CHECK_SOFTFLOAT_INCLUDES)"; \
			job check-frontend-includes "$(CHECK_FRONTEND_INCLUDES)"; \
		fi; \
		job check-sha256-builds \
		    "sh tests/check-sha256-builds.sh $(BUILD) $(SHA2_HARDWARE)"; \
		for test in $(TESTS); do \
			name=$${test##*/}; \
			sets=; \
			case " $(CHECK_SPLIT_TESTS) " in \
			*" $$name "*) \
				sets=$$(CM2_TEST_LIST_FASTPATH_SETS=1 $$test) || sets= ;; \
			esac; \
			if [ -z "$$sets" ]; then \
				job "$$name" "$$test"; \
				continue; \
			fi; \
			printf '%s\n' "$$sets" | while IFS= read -r set; do \
				job "$$name [$$set]" \
				    "CM2_TEST_FASTPATH_SET='$$set' $$test"; \
			done; \
		done; \
		for name in $(FUZZ_NAMES); do \
			job "replay_$$name" \
			    "$(BUILD)/fuzz/replay_$$name tests/fuzz/corpus/$$name/*"; \
		done; \
		for script in $(TOOL_TESTS); do \
			job "$$script" "$$tool_env sh $$script $(BUILD)"; \
		done; \
		job $(PANEL_WIRE_TEST) "$(RUN_PANEL_WIRE_TEST)"; \
		job seq-imports "ruby tests/tools/seq-imports.rb $(BUILD)"; \
		job check-imports "$(CHECK_IMPORTS)"; \
		job check-imports-cases "ruby tests/tools/check-imports-cases.rb \
		    $(CC) $(CM2_CODE_FLAGS) -- $(CHECK_IMPORTS_FLAGS)"; \
		job softfloat-imports \
		    "ruby tests/tools/softfloat-imports.rb $(BUILD)"; \
		for function in $(TESTFLOAT_FUNCTIONS); do \
			job "testsoftfloat $$function" "$$testfloat $$function"; \
		done; \
		for function in $(TESTFLOAT_NEAR_EVEN_FUNCTIONS); do \
			job "testsoftfloat $$function" \
			    "$$testfloat -rnear_even $$function"; \
		done; \
		echo 'end of jobs'; \
	) > $(CHECK_JOB_LIST); \
	made=$$?; \
	if [ $$made -eq 0 ]; then \
		ruby tests/run-jobs.rb '$(CHECK_JOBS)' '$(CHECK_JOB_TIMEOUT)' \
		    $(CHECK_OUTPUT_DIR) < $(CHECK_JOB_LIST) || failed=1; \
	else \
		echo "check-run: the job list could not be made"; \
		failed=1; \
	fi; \
	if [ '$(CHECK_TREE)' = yes ]; then \
		$(RUN_FRONTEND_TOOL_TEST) $(CHECK_ALONE_TEST) || failed=1; \
	fi; \
	reports=$$(grep -l -E 'Sanitizer:|runtime error:' \
	    $(SAN_REPORT_DIR)/* 2> /dev/null); \
	if [ -n "$$reports" ]; then \
		for report in $$reports; do \
			echo "sanitizer report $$report:"; \
			cat "$$report"; \
		done; \
		failed=1; \
	fi; \
	if [ $$failed -ne 0 ]; then echo "check ($(VARIANT)): FAILED"; \
	else echo "check ($(VARIANT)): ok"; fi; \
	exit $$failed

# make check is check-run with the checks of the tree, in one job list.
check: CHECK_TREE = yes
check: check-run

# Every byte of cm2's own sources and build files is ASCII.
CHECK_ASCII	= sh tests/check-ascii.sh

check-ascii:
	@$(CHECK_ASCII)

# make check needs Ruby 3.2 or later for the checks below and the
# research tools' tests.
check-ruby:
	@ruby -e 'exit(Gem::Version.new(RUBY_VERSION) >= Gem::Version.new("3.2"))' \
	    2>/dev/null || { echo "make check needs Ruby 3.2 or later" \
	    "(brew install ruby)" >&2; exit 1; }

# The research tools' own tests, research/test-*.rb and
# research/*/test-*.rb. They use crafted inputs only. tests/ruby-test.sh
# shows a test's output only when it fails.
RESEARCH_TESTS	:= $(sort $(wildcard research/test-*.rb research/*/test-*.rb))
RUN_RESEARCH_TEST = sh tests/ruby-test.sh check-research

check-research:
	@for test in $(RESEARCH_TESTS); do \
		$(RUN_RESEARCH_TEST) $$test || exit 1; \
	done; echo "check-research: ok"

# The front-end tools' tests (tools/frontend/): the exchange disk's writer
# and strict reader, with property tests over random archives, cm2-xchg,
# the console driver, and cm2-launcher (test-launcher-*.rb:
# its configuration, its library's parts, its per-user key, its guest
# configuration generator against golden files, and its runs, signals,
# session-import, image manifests, cm2-launcher image-seal, runs on a
# sealed image and runs with the front panel's viewer, a stand-in or the
# real tools/panel/cm2-panel, against fake cm2-emu, QEMU and qemu-img
# programs). They use crafted inputs only; test-launcher-qemu.rb and
# test-launcher-image.rb also run the real patched QEMU when CM2_QEMU
# names an installation, and skip that part otherwise.
# test-launcher-e2e.rb runs the front end end to end, the real QEMU with
# the build's cm2-emu, when CM2_QEMU is set: the firmware reads the FEBI,
# and with CM2_AUTOTEST_DISK, a SunOS disk with the FEBI round-trip test,
# SunOS boots on a copy of that disk and runs the test.
# test-launcher-coldboot.rb, with CM2_QEMU, CM2_COLDBOOT_DISK and
# CM2_RUNTIME_DIR, boots a copy of a SunOS disk with the CM software,
# cold boots the machine of 8,192 processors with cmattach, and checks
# plan gate G2a. The other test-launcher-coldboot-*.rb do the same on
# the larger shipped machines: test-launcher-coldboot-16k.rb on the
# machine of 16,384 processors; test-launcher-coldboot-32k-plain.rb and
# test-launcher-coldboot-64k-plain.rb on the machines of 32,768 and
# 65,536 processors, where a plain cmattach attaches the highest
# sequencer, 1 or 3, alone; and test-launcher-coldboot-32k.rb and
# test-launcher-coldboot-64k.rb, which attach the whole machine as one
# gang with cmattach -p32k or -p64k. test-launcher-coldboot-wtl3132.rb
# cold boots the machine of 8,192 processors with WTL3132 FPUs by
# running a Paris program it compiles in the guest, and checks the
# program's floating-point results bit for bit.
# test-launcher-coldboot-lisp.rb, with CM2_QEMU, CM2_COLDBOOT_DISK and
# CM2_STARLISP_BAND, cold boots the machine of 8,192 processors from
# TMC's *Lisp band, which loads its own control store, and checks a
# router send after it, which never returns with the front end at 16 ns
# an instruction rather than its machine's 64 ns. test-launcher-network.rb,
# with CM2_QEMU and CM2_COLDBOOT_DISK, gives a copy of that disk the
# guest network's files and opens a TCP connection from the guest to a
# listener on the host with cm2-launcher run -N, and fails to without it;
# test-launcher-x11.rb, with CM2_TEST_X11_DISPLAY naming an X server on
# the host as well, runs OpenWindows's xdpyinfo against it.
# test-fetch.rb runs cm2-fetch over synthetic media with a stand-in curl,
# without the network: good, short, long, altered and known bad
# downloads, files already present, -n, -r, a rerun and an interrupted
# download.
# test-mkimage.rb checks cm2-mkimage's command line and media directory
# with crafted files, and test-mkimage-payload.rb its payload library:
# the tape reader, the base members' checks, the conf.c blocks and the
# payload's layout, on synthetic inputs. test-mkimage-build.rb, with
# CM2_QEMU and CM2_MEDIA_DIR, builds an image with cm2-mkimage, boots
# it, runs a Paris program it compiles in the guest under cmattach, and
# starts *Lisp and runs TMC's cellular automaton example; with the
# optional tapes it runs TMC's C* maze example, links CMSR's julia.cs
# and a C* program for Prism, and starts Prism, and with CM2_XVFB it
# checks the pictures julia and a *Graphics demo draw.
# test-install.rb runs make install into a staging DESTDIR, checks the
# layout, runs the installed commands with none of cm2's variables set,
# and runs make uninstall.
FRONTEND_TOOL_TESTS := $(sort $(wildcard tests/frontend-tools/test-*.rb))
RUN_FRONTEND_TOOL_TEST = sh tests/ruby-test.sh check-frontend-tools

check-frontend-tools:
	@for test in $(FRONTEND_TOOL_TESTS); do \
		$(RUN_FRONTEND_TOOL_TEST) $$test || exit 1; \
	done; echo "check-frontend-tools: ok"

# The front-panel viewer's tests, tools/panel/test-*.rb: the real viewer,
# started as the launcher starts it, fed by a fake channel producer and
# driven by a socket client; its start and refusals, the channel's
# rules, the endpoints and request refusals, the limits, the order of
# events, the end of a run, the layout, and the static content with the
# vendored three.js's hashes. They need no emulator and no browser. The
# wire agreement, test-panel-wire.rb, feeds the same viewer from
# panel-feed, which writes through cm2's own panel code; since it runs a
# program of the build, check-run runs it in every variant, and the
# others, which are Ruby alone, only with the checks of the tree.
PANEL_WIRE_TEST	:= tools/panel/test-panel-wire.rb
PANEL_TESTS	:= $(filter-out $(PANEL_WIRE_TEST), \
		    $(sort $(wildcard tools/panel/test-*.rb)))
RUN_PANEL_TEST	= sh tests/ruby-test.sh check-panel
RUN_PANEL_WIRE_TEST = CM2_PANEL_FEED=$(PANEL_FEED) \
		    sh tests/ruby-test.sh check-panel $(PANEL_WIRE_TEST)

check-panel: $(PANEL_FEED)
	@for test in $(PANEL_TESTS); do \
		$(RUN_PANEL_TEST) $$test || exit 1; \
	done; $(RUN_PANEL_WIRE_TEST) || exit 1; echo "check-panel: ok"

# The firmware-level end-to-end suite (docs/design-frontend.md 11.3),
# tests/frontend-fw/test-*.rb. It needs the cm2-qemu installation that
# CM2_QEMU names and no proprietary input, and each test skips, with a
# message, when CM2_QEMU is unset. make check, which takes no external
# input (design-frontend.md 11.2), does not run the suite.
FRONTEND_FW_TESTS := $(sort $(wildcard tests/frontend-fw/test-*.rb))
RUN_FRONTEND_FW_TEST = sh tests/ruby-test.sh check-frontend-fw

check-frontend-fw:
	@for test in $(FRONTEND_FW_TESTS); do \
		$(RUN_FRONTEND_FW_TEST) $$test || exit 1; \
	done; if test -z "$(FRONTEND_FW_TESTS)"; then \
		echo "check-frontend-fw: no tests"; else \
		echo "check-frontend-fw: ok"; fi

# No file cm2 tracks has the content of a file in the historical checkout
# (CM2_HISTORICAL_DIR, or else the .research link's target), cm2's index
# holds no submodule and nothing under historical/ or .research, and no
# code names historical/ outside a comment (CLAUDE.md, "Historical
# material and evidence"). Without a checkout the content part is skipped,
# unless CM2_REQUIRE_HISTORICAL=1. The checker runs only once its own test
# has passed.
CHECK_SEPARATION = sh tests/ruby-test.sh check-separation \
		    tests/tools/test-check-separation.rb && \
		    ruby tests/check-separation.rb

check-separation:
	@$(CHECK_SEPARATION)

# The array engines take decoded cycles, never bundle fields.
CHECK_ENGINE_SOURCES = sh tests/check-engine-sources.sh

check-engine-sources:
	@$(CHECK_ENGINE_SOURCES)

# The inspection layer and the panel reach the user's symbol file only by
# name.
CHECK_SYMBOL_NAMES = sh tests/check-symbol-names.sh

check-symbol-names:
	@$(CHECK_SYMBOL_NAMES)

# What libcm2 imports from the C library, who references the host clock
# and the restricted reads, what the panel reaches, and that no source
# outside the platform layer reads time with asm or a cycle counter
# (tests/imports.txt). The preprocessor runs with the build's compiler
# and the flags that decide its code, CM2_CODE_FLAGS, so that code under
# __OPTIMIZE__ or a sanitizer's macros is read as it compiles; the
# vendored SHA-256's include directories serve src/core/sha256.c and
# change no other file. Every variant's objects are checked, since a
# sanitizer build imports its own runtime. check-imports-cases compiles
# its trees with CM2_CODE_FLAGS and checks them with these flags.
CHECK_IMPORTS_FLAGS = $(CM2_CODE_FLAGS) -I$(SHA2_GLUE) -I$(SHA2_DIR)
CHECK_IMPORTS	= ruby tests/check-imports.rb $(BUILD) $(CC) \
		    $(CHECK_IMPORTS_FLAGS)

check-imports: $(LIB) $(SOFTFLOAT_LIB)
	@$(CHECK_IMPORTS)

# Only the FPU models' arithmetic wrappers, the tests and the research
# programs include SoftFloat (docs/design-fpu.md, invariant I8).
CHECK_SOFTFLOAT_INCLUDES = sh tests/check-softfloat-includes.sh

check-softfloat-includes:
	@$(CHECK_SOFTFLOAT_INCLUDES)

# Only the funnel and the FEBI model reach the front-end port (invariant I4
# of docs/design-frontend.md), and only src/io/ includes the I/O part's
# private headers, so nothing else can change the board. The check reads
# the compiler's dependency files, so it sees every header each object of
# src/ and tools/ included.
INCLUDE_CHECK_OBJS := $(filter $(BUILD)/src/%,$(LIB_OBJS)) \
		    $(patsubst tools/%.c,$(BUILD)/tools/%.o,$(TOOL_SRCS)) $(CM2_EMU_OBJS)
CHECK_FRONTEND_INCLUDES = ruby tests/check-frontend-includes.rb \
		    $(INCLUDE_CHECK_OBJS:.o=.d)

check-frontend-includes: $(INCLUDE_CHECK_OBJS)
	@$(CHECK_FRONTEND_INCLUDES)

# Public headers stand alone, are strict C11, and compile as C++.
CHECK_HEADERS	= sh tests/check-headers.sh '$(CC)'

check-headers:
	@$(CHECK_HEADERS)

# The differential suite of design-array.md section 11.4 at its full
# length: 10^6 bundles under the default fast paths and 10^5 under each
# other set, five times what make check runs.
check-differential: build-all
	@CM2_DIFFERENTIAL_SCALE=5 $(BUILD)/tests/test_array_differential

# The cm2-bench workloads of design-array.md section 12.4, each under the
# default fast paths and every baseline, at 8,192 and 65,536 processors.
# It takes a long time: at 65,536 processors each baseline that runs the
# step bus by bus spends about a minute filling each workload's memory.
bench: build-all
	@$(BUILD)/bin/cm2-bench -a

require-llvm:
	@if [ ! -x "$(LLVM_CC)" ] && ! command -v "$(LLVM_CC)" >/dev/null; then \
		echo "LLVM clang not found at $(LLVM_CC);" \
		    "install it with: brew install llvm" >&2; \
		exit 1; \
	fi

check-asan: require-llvm
	@ASAN_OPTIONS='$(ASAN_STRICT):$(SAN_EXIT)' \
	    $(MAKE) --no-print-directory VARIANT=asan CC='$(LLVM_CC)' \
	    SAN_FLAGS='-fsanitize=address -fno-omit-frame-pointer' check-run

check-ubsan: require-llvm
	@UBSAN_OPTIONS='$(UBSAN_STRICT):$(SAN_EXIT)' \
	    $(MAKE) --no-print-directory VARIANT=ubsan CC='$(LLVM_CC)' \
	    SAN_FLAGS='-fsanitize=undefined -fno-sanitize-recover=all -fno-omit-frame-pointer' \
	    check-run

check-tsan: require-llvm
	@TSAN_OPTIONS='$(TSAN_STRICT):$(SAN_EXIT)' \
	    $(MAKE) --no-print-directory VARIANT=tsan CC='$(LLVM_CC)' \
	    SAN_FLAGS='-fsanitize=thread' check-run

ifeq ($(UNAME_S),Linux)
check-lsan: require-llvm
	@LSAN_OPTIONS='$(LSAN_STRICT):$(SAN_EXIT)' \
	    $(MAKE) --no-print-directory VARIANT=lsan CC='$(LLVM_CC)' \
	    SAN_FLAGS='-fsanitize=leak' check-run

check-msan: require-llvm
	@MSAN_OPTIONS='$(MSAN_STRICT):$(SAN_EXIT)' \
	    $(MAKE) --no-print-directory VARIANT=msan CC='$(LLVM_CC)' \
	    SAN_FLAGS='-fsanitize=memory -fsanitize-memory-track-origins -fno-omit-frame-pointer' \
	    check-run
else
check-lsan check-msan:
	@echo "$@: skipped, not available on $(UNAME_S)"
endif

# --- Fuzzing ------------------------------------------------------------

# The fuzz build instruments everything for coverage and links libFuzzer
# into one program per target. fuzz-run starts each from its seed corpus,
# writes what it discovers to build/fuzz/corpus/NAME (never into the tree)
# and stops at the first crash, leak or sanitizer report.
FUZZ_SAN	:= -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer

fuzz: require-llvm
	@$(MAKE) --no-print-directory VARIANT=fuzz CC='$(LLVM_CC)' \
	    SAN_FLAGS='$(FUZZ_SAN) -fsanitize=fuzzer-no-link' fuzz-targets

.PHONY: fuzz-targets
fuzz-targets: $(FUZZERS)

$(BUILD)/fuzz/fuzz_%: $(BUILD)/tests/fuzz/fuzz_%.o $(TEST_SUPPORT_LIB) \
	    $(LIB) $(SOFTFLOAT_LIB)
	@mkdir -p $(@D)
	$(CC) $(LINK_FLAGS) -fsanitize=fuzzer $^ $(PLATFORM_LDLIBS) -o $@

fuzz-run: fuzz
	@failed=0; \
	for name in $(FUZZ_NAMES); do \
		mkdir -p build/fuzz/corpus/$$name build/fuzz/artifacts; \
		echo "fuzz_$$name: $(FUZZ_SECONDS) s"; \
		dictionary=; \
		if [ -f tests/fuzz/$$name.dict ]; then \
			dictionary=-dict=tests/fuzz/$$name.dict; \
		fi; \
		max_len=$(FUZZ_MAX_LEN); \
		if [ -f tests/fuzz/$$name.max_len ]; then \
			max_len=$$(cat tests/fuzz/$$name.max_len); \
		fi; \
		ASAN_OPTIONS='$(ASAN_STRICT)' UBSAN_OPTIONS='$(UBSAN_STRICT)' \
		    LSAN_OPTIONS=suppressions=tests/fuzz/lsan-libfuzzer.supp \
		    build/fuzz/fuzz/fuzz_$$name -max_total_time=$(FUZZ_SECONDS) \
		    -max_len=$$max_len \
		    -artifact_prefix=build/fuzz/artifacts/$$name- $$dictionary \
		    build/fuzz/corpus/$$name tests/fuzz/corpus/$$name || failed=1; \
	done; \
	exit $$failed

# make install copies cm2 into PREFIX, with DESTDIR before every path it
# writes (docs/design-frontend.md section 7.7):
#
#   bin              the native tools of the default build, stripped of
#                    the debugging map that names the build's objects,
#                    and relative links to the user commands in libexec
#   libexec/cm2      the Ruby tools in the tree's own layout, by which
#                    they find their files, and revision, the tree's
#                    revision, which marks the copy as installed
#   share/cm2/conf   the shipped launcher configurations
#   share/doc/cm2    the README, the licence, and the notices of the
#                    third-party code linked into the native tools
#
# make uninstall removes the files these lists name, and then the
# directories of cm2's own left empty; it reads nothing from the
# installed copy to decide what to remove. Only PREFIX, an absolute
# path, DESTDIR and STRIP are settable: the links and the tools' own
# lookups rely on the directories keeping their places under PREFIX.
PREFIX		?= /usr/local
DESTDIR		?=
STRIP		?= strip
override INSTALL_ROOT	= $(DESTDIR)$(PREFIX)
override INSTALL_BIN	= $(INSTALL_ROOT)/bin
override INSTALL_LIBEXEC = $(INSTALL_ROOT)/libexec/cm2
override INSTALL_CONF	= $(INSTALL_ROOT)/share/cm2/conf
override INSTALL_DOC	= $(INSTALL_ROOT)/share/doc/cm2
INSTALL_COMMANDS := cm2-launcher cm2-mkimage cm2-fetch cm2-xchg
INSTALL_SCRIPTS	:= $(addprefix tools/frontend/,$(INSTALL_COMMANDS)) \
		   tools/panel/cm2-panel
INSTALL_FILES	:= $(sort $(wildcard tools/frontend/lib/cm2fe/*.rb \
		   tools/panel/lib/cm2panel/*.rb tools/panel/web/* \
		   third_party/threejs/*.js third_party/threejs/LICENSE \
		   third_party/threejs/SHA256SUMS \
		   third_party/threejs/examples/jsm/*/*.js)) \
		   tools/frontend/guest/setup.sh
INSTALL_CONFS	:= $(sort $(wildcard tools/frontend/conf/*.conf))
INSTALL_DOCS	:= README.md LICENSE
# The FreeBSD SHA-256 sources carry their notices in their headers;
# install copies each header comment into one file.
INSTALL_SHA2_NOTICES := third_party/freebsd-sha2/sha256c.c \
		   third_party/freebsd-sha2/sha256c_arm64.c
INSTALL_NOTICES	:= softfloat-COPYING.txt freebsd-sha2-NOTICE.txt

# PREFIX and DESTDIR reach the recipes' shell inside double quotes, so
# each must be one word of letters, digits and . _ + - /, which the shell
# reads as itself, and hold no ".." component, so that DESTDIR$(PREFIX)
# stays below DESTDIR; PREFIX must be absolute.
INSTALL_PATH_CHARS := a b c d e f g h i j k l m n o p q r s t u v w x y z \
	A B C D E F G H I J K L M N O P Q R S T U V W X Y Z \
	0 1 2 3 4 5 6 7 8 9 . _ + - /
install_strip = $(if $(2),$(call install_strip,$(subst $(firstword $(2)),,$(1)),$(wordlist 2,$(words $(2)),$(2))),$(1))
install_unsafe = $(or $(call install_strip,$(1),$(INSTALL_PATH_CHARS)),$(filter-out 0 1,$(words $(1))),$(findstring /../,/$(1)/))

ifneq ($(filter install uninstall,$(MAKECMDGOALS)),)
ifneq ($(VARIANT),default)
$(error make install takes the default build, not VARIANT=$(VARIANT))
endif
ifneq ($(words $(PREFIX)) $(filter /%,$(PREFIX)),1 $(PREFIX))
$(error PREFIX must be an absolute path, not "$(PREFIX)")
endif
ifneq ($(call install_unsafe,$(PREFIX))$(call install_unsafe,$(DESTDIR)),)
$(error PREFIX and DESTDIR may hold only letters, digits, . _ + - and /, and no .. component)
endif
endif

# cm2's own directories under PREFIX, those its files are in and every
# one between them and libexec/cm2. Install and uninstall refuse one
# that is a symbolic link, which would take their writes and removals
# somewhere else.
override CHECK_OWN_DIRS = \
	for dir in libexec/cm2 share/cm2 share/cm2/conf share/doc/cm2; do \
		if [ -L "$(INSTALL_ROOT)/$$dir" ]; then \
			echo "make: $(INSTALL_ROOT)/$$dir is a symbolic link" >&2; \
			exit 1; \
		fi; \
	done; \
	for file in $(INSTALL_SCRIPTS) $(INSTALL_FILES); do \
		child=$$file; parent=$${file%/*}; \
		while [ "$$parent" != "$$child" ]; do \
			if [ -L "$(INSTALL_LIBEXEC)/$$parent" ]; then \
				echo "make: $(INSTALL_LIBEXEC)/$$parent is a symbolic" \
				    "link" >&2; \
				exit 1; \
			fi; \
			child=$$parent; parent=$${parent%/*}; \
		done; \
	done

install: $(TOOLS)
	@set -e; umask 022; \
	$(CHECK_OWN_DIRS); \
	install -d "$(INSTALL_BIN)" "$(INSTALL_LIBEXEC)" "$(INSTALL_CONF)" \
	    "$(INSTALL_DOC)"; \
	for tool in $(notdir $(TOOLS)); do \
		install -m 0755 "$(BUILD)/bin/$$tool" "$(INSTALL_BIN)/$$tool"; \
		$(STRIP) -S "$(INSTALL_BIN)/$$tool"; \
		chmod 0755 "$(INSTALL_BIN)/$$tool"; \
	done; \
	for file in $(INSTALL_SCRIPTS) $(INSTALL_FILES); do \
		install -d "$(INSTALL_LIBEXEC)/$${file%/*}"; \
	done; \
	for file in $(INSTALL_SCRIPTS); do \
		install -m 0755 "$$file" "$(INSTALL_LIBEXEC)/$$file"; \
	done; \
	for file in $(INSTALL_FILES); do \
		install -m 0644 "$$file" "$(INSTALL_LIBEXEC)/$$file"; \
	done; \
	for command in $(INSTALL_COMMANDS); do \
		ln -sf "../libexec/cm2/tools/frontend/$$command" \
		    "$(INSTALL_BIN)/$$command"; \
	done; \
	for file in $(INSTALL_CONFS); do \
		install -m 0644 "$$file" "$(INSTALL_CONF)/$${file##*/}"; \
	done; \
	for file in $(INSTALL_DOCS); do \
		install -m 0644 "$$file" "$(INSTALL_DOC)/$$file"; \
	done; \
	install -m 0644 third_party/softfloat/COPYING.txt \
	    "$(INSTALL_DOC)/softfloat-COPYING.txt"; \
	tmp=$$(mktemp "$${TMPDIR:-/tmp}/cm2-install.XXXXXX"); \
	for file in $(INSTALL_SHA2_NOTICES); do \
		echo "$$file:"; sed -n '1,/\*\//p' "$$file"; echo; \
	done > "$$tmp"; \
	install -m 0644 "$$tmp" "$(INSTALL_DOC)/freebsd-sha2-NOTICE.txt"; \
	revision=unknown; \
	if top=$$(git rev-parse --show-toplevel 2>/dev/null) && \
	    [ "$$top" = "$$(pwd -P)" ]; then \
		revision=$$(git describe --always --dirty --abbrev=40) || \
		    revision=unknown; \
	fi; \
	printf '%s\n' "$${revision:-unknown}" > "$$tmp"; \
	install -m 0644 "$$tmp" "$(INSTALL_LIBEXEC)/revision"; \
	rm -f "$$tmp"; \
	echo "installed cm2 in $(INSTALL_ROOT)"

# The walk from each file's directory up to the top of libexec/cm2 tries
# every directory on the way; rmdir fails harmlessly until a directory's
# last entry is gone, and the walk for that entry then finds it empty.
uninstall:
	@set -e; \
	$(CHECK_OWN_DIRS); \
	for tool in $(notdir $(TOOLS)) $(INSTALL_COMMANDS); do \
		rm -f "$(INSTALL_BIN)/$$tool"; \
	done; \
	for file in $(INSTALL_SCRIPTS) $(INSTALL_FILES) revision; do \
		rm -f "$(INSTALL_LIBEXEC)/$$file"; \
	done; \
	for file in $(INSTALL_CONFS); do \
		rm -f "$(INSTALL_CONF)/$${file##*/}"; \
	done; \
	for file in $(INSTALL_DOCS) $(INSTALL_NOTICES); do \
		rm -f "$(INSTALL_DOC)/$$file"; \
	done; \
	for file in $(INSTALL_SCRIPTS) $(INSTALL_FILES); do \
		child=$$file; parent=$${file%/*}; \
		while [ "$$parent" != "$$child" ]; do \
			rmdir "$(INSTALL_LIBEXEC)/$$parent" 2>/dev/null || :; \
			child=$$parent; parent=$${parent%/*}; \
		done; \
	done; \
	for dir in "$(INSTALL_LIBEXEC)" "$(INSTALL_CONF)" \
	    "$(INSTALL_ROOT)/share/cm2" "$(INSTALL_DOC)"; do \
		rmdir "$$dir" 2>/dev/null || :; \
	done; \
	echo "removed cm2 from $(INSTALL_ROOT)"

clean:
	rm -rf build

-include $(LIB_OBJS:.o=.d) $(patsubst %,%.d,$(TESTS)) $(HARNESS_OBJ:.o=.d) \
    $(TEST_SUPPORT_OBJS:.o=.d) \
    $(patsubst tools/%.c,$(BUILD)/tools/%.d,$(TOOL_SRCS)) $(CM2_EMU_OBJS:.o=.d) \
    $(patsubst %,$(BUILD)/tests/fuzz/fuzz_%.d,$(FUZZ_NAMES)) \
    $(BUILD)/tests/fuzz/replay.d $(SOFTFLOAT_OBJS:.o=.d) \
    $(TESTFLOAT_OBJS:.o=.d) $(TESTFLOAT_PROGRAM_OBJS:.o=.d) $(GEN_OBJS:.o=.d) \
    $(STATE_GEN_OBJS:.o=.d) $(PANEL_FEED_OBJ:.o=.d) $(BINARY_TRACE_OBJ:.o=.d)

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * cm2-bench: time the array's engines, the cost model and the sequencer
 * on fixed workloads.
 *
 * Each workload is an endless sequence of bundles on a machine of the
 * engine-test configuration (no SPRINT, FPU or I/O system; the router
 * and the cube wires; the direct path present without a model; the
 * matrix boards with their bounded model), first chip 0:
 *
 *   array-lls       32-bit adds over 1,024 address pairs: LOADB, LOADA,
 *                   STORE per bit, unconditional, flippers at the identity
 *   array-lils      the same with a constant operand: LOADA, LOADI,
 *                   LOADB, STORE per bit
 *   array-random    the differential generator's legal stream
 *   array-flip      array-lls over 64 pairs with random flip registers
 *   array-parity    array-lls over 64 pairs with PMODE set and the STOREs
 *                   writing one half, the odd flip-flop alternating
 *   array-clear     LOADI then RUG-R-C over every row, twice, on a fresh
 *                   machine for each run: page commits, then steady writes
 *   array-sections  in four sections, array-lls with each section's chip
 *                   select at its own offset, after every add a time-
 *                   sharing copy of 16 words: a LOADI with each section's
 *                   own INSTR and a STORE per word
 *   array-nop       idle NOPs over successive rows, issued one by one:
 *                   the cost of issuing a bundle that executes nothing
 *   array-context   array-lls over the first 4 address pairs only, so
 *                   that the rows stay in the caches, with each LOADB's
 *                   COND from flag 1, a context loaded once: one
 *                   random 16-bit word, the same in every chip and
 *                   neither all zeros nor all ones; the cache-resident
 *                   loop of conditional adds, checked to be conditional
 *                   before the runs
 *   lights-strobe   array-lls's adds over 64 pairs with a STORE that
 *                   writes no flag or memory every N bundles, N = 2,
 *                   10, 100, 1,000 and 24,000: lights-base/N without
 *                   LATCH-LED, the baseline, and lights-strobe/N with
 *                   it, so the difference is the front-panel lights'
 *                   strobe
 *   cube-swap       a 32-bit field swapped between the cube groups, per
 *                   bit a LOADB into R and two NOPs exchanging R[0..11]
 *                   on every wire (codes 2 and 3, WDS and WDR 18)
 *   news-shift      one NEWS shift of a 32-bit field along dimension 0,
 *                   per bit a LOADB into R and a STORE per processor
 *                   loading its cube-select, sending and latching, under
 *                   code 2 and then code 3 (design-router.md 6.3)
 *   router-wires    LOADBs under WDS 19 with a busy heart, the codes
 *                   alternating 2 and 3: the resolution and the wire
 *                   outputs (design-router.md 12.4)
 *   router-wires-backward
 *                   router-wires on router-route's busy router turned
 *                   backward: the backward wire outputs, each through
 *                   the entry's folds (design-router.md 6.9, 12.4)
 *   router-route    forward ROUTEs with a busy router: the heart, the
 *                   messages, the requests and the combiner random, the
 *                   cycle field stepping and the check and snarf codes
 *                   drawn, the cost of one ROUTE (design-router.md 12.4)
 *   router-llsr     the 1991 llsr's four bundles on the same router: a
 *                   LOADB under code 2, a LOADA with BSEL, a STORE under
 *                   code 3 and a ROUTE, under WDS 19 and WDR 18, with no
 *                   row delivering, the baseline for changes to the
 *                   ejector
 *   router-llsr-deliver
 *                   router-llsr with every combining row delivering, so
 *                   that each LOADA reads the bus over busy stages
 *
 * The SPRINT workloads (design-sprint-fpu.md 12.3) run on the same
 * configuration with SPRINT version 2, and no FPUs but where named:
 *
 *   sprint-constant the Paris constant's words over successive
 *                   addresses: LBL and LBH of a constant, then an SOP
 *                   that stores the bypass at the address
 *   sprint-transpose 32 SOPs that write transposer A's rows from
 *                   successive rows of memory, then 32 that store its
 *                   columns to the next 32 rows, both with post-add
 *   sprint-fpu-add  with WTL3132s in the production mode, batches of
 *                   32 single-precision adds per node in the five
 *                   steps of the 1987 manual's pipelined macro, the
 *                   memory bus and the float bus working in the same
 *                   words: MB loads of A into a transposer; MB loads of
 *                   B beside FB reads of A under dynamic floads; FB
 *                   reads of B, each dynamic word loading B and adding
 *                   it to its A, beside status captures; stores beside
 *                   FB writes; MB stores of the sums; operands 1.0 and
 *                   2.0, which the FPU fast path takes; every chip's
 *                   sums in the first batch are checked against the
 *                   reference wrapper before the runs
 *   sprint-fpu-dadd the same with WTL3164s after cold boot's status
 *                   loads, double-precision adds whose halves cross the
 *                   float bus one at a time, B's through Y; its first
 *                   batch checked too
 *   sprint-fpu-edges sprint-fpu-add with an operand of exponent
 *                   field 255, which sends every lane to the wrapper
 *
 * The I/O workloads run on the same configuration with SPRINT version 2,
 * no FPUs, and the I/O system, with a framebuffer of number 1 in
 * backplane 1 or with none:
 *
 *   io-superword    TMC's superword loops over the board's two banks,
 *                   after XFERCNTL, START-ADDRESS, WIDTH 0, OFFSET 0 and
 *                   SET-XFER-GO: io-superword/write, the write loop's
 *                   pairs, a STORE that strobes the lights and a LOADA
 *                   with WRITE-BLOCK, and io-superword/read, the read
 *                   loop's pairs, a STORE with READ-BLOCK and a LOADA;
 *                   array-lls at the same size is the baseline, whose
 *                   pairs carry no I/O command and no strobe
 *   io-status-poll  a 37-word vertical-sync poll, NOPs but its two
 *                   READ-REGs, of STATUS at word 4 and of the readback
 *                   register at word 15, where TMC's read routine has
 *                   them: io-status-poll/board on the machine with a
 *                   board, whose READ-REGs take the step bus by bus,
 *                   and io-status-poll/none on the machine without one,
 *                   whose READ-REGs take the one pass
 *   io-render       the renderer on a whole high-resolution picture shown
 *                   with the overlay, set up through register writes:
 *                   every pixel of the three buffers and the overlay's
 *                   four planes and the colour tables pseudo-random,
 *                   io-render/8-bit with red tags and io-render/24-bit
 *                   with tags of all three buffers;
 *                   nanoseconds per picture, the median and the minimum
 *                   of the runs, on the machine with a board at 8,192
 *                   processors under the default set, since the renderer
 *                   reads the board alone
 *
 * The memories of array-lls, array-lils, array-sections and array-context
 * are filled with random words first, through the array (a LOADI and a
 * RUG-R-C per row), so their reads find committed rows; a workload's own
 * start comes after the fill. The fill is not timed, but for the first
 * three it is 131,072 bundles: at 65,536 processors the reference engine
 * (-F, and the sets of -a without array-packed or array-chips-alone)
 * spends about a minute on it per workload.
 *
 * Each workload runs at 8,192 and 65,536 processors (-p picks one size),
 * in as many sections as a machine of that size needs if the workload
 * names fewer, every section taking the same records, under the default
 * fast-path set; -F runs it with none (the reference
 * engine), -n removes one fast path, and -a runs the default set, none,
 * and the default without each array fast path in turn. A run issues
 * enough bundles to take about a quarter second (-b fixes the count) and
 * drains; the report is the median of -r runs, 5 by default. Each line
 * gives the workload, processors, sections, fast-path set, shard count,
 * bundles per run, nanoseconds per bundle and millions of bundles per
 * second, after a header naming the host's CPU and OS, the compiler and
 * the build's flags.
 *
 * The cost model's workloads take no processor count or fast-path set:
 *
 *   timing-slot     cm2_timing_slot() over a fixed mix of 4,096 records of
 *                   a synthetic loop (every defined cycle length, page
 *                   faults, synchronization, refresh allowed and
 *                   forbidden), in one section and in four with every
 *                   section clocked: nanoseconds per slot
 *   timing-period   the period advance over one modeled second at 7 MHz
 *                   of the blinking display's three-word wait (4-tick
 *                   words, the first two synchronized, refresh allowed),
 *                   against stepping the same second slot by slot as the
 *                   baseline: nanoseconds per refresh request passed
 *
 * Each reports the median of -r runs.
 *
 * The sequencer's workloads but seq-host and seq-host-group run their
 * streams on a booted machine (the streams are described where they are
 * built, below). The machine is that of a full-system configuration:
 * 8,192 processors on one sequencer, or with -g 2 or -g 4 a gang of
 * 32,768 processors on two sequencers or 65,536 on four, which the
 * loader starts in the same slot and host 0 drives as one group. -p
 * sizes only the array's workloads, and -g only the booted machine;
 * seq-host and seq-host-group build a gang of their own. These
 * workloads read the user's control-store image, -i, and its symbol
 * file, -s, for the stream that issues a macroinstruction by name; a
 * stream whose file is not given is skipped, with a line saying so:
 *
 *   seq-step            seq_compute() and the commit's whole-core copy
 *                       replayed over 4,096 recorded slot inputs of each
 *                       stream, with no formation, cost model or array,
 *                       under the default fetch and with
 *                       microword-predecode off: nanoseconds per core per
 *                       slot
 *   seq-slot            whole slots of each stream, formation, the cost
 *                       model and the array included,
 *                       with every fast path but seq-idle-skip and
 *                       seq-active-skip, so that every slot is stepped,
 *                       with every fast path but seq-idle-skip, which
 *                       adds active skipping's attempts, and with none:
 *                       nanoseconds per slot
 *   seq-runahead-depth  each stream with run-ahead and in lockstep, both
 *                       stepping every slot: the bundles issued per
 *                       drain of the array's queue and the drains per
 *                       hundred slots
 *   fe-idle-blink       ten modeled seconds of the dispatch wait, with
 *                       the default set and stepping every slot, each
 *                       with the front panel taking frames at every
 *                       millisecond's delivery point and without it:
 *                       host milliseconds
 *   fe-idle-scan        one modeled second of the blinking display's
 *                       address scan over memory that holds nothing,
 *                       with dispatch cycle 15 and the scratch words
 *                       cold boot writes (research survey 65), without
 *                       either skipping fast path, the baseline,
 *                       without seq-active-skip (idle skipping alone),
 *                       with the default set, and without
 *                       array-quiet-repeat: host milliseconds, the
 *                       slots, those stepped, the active periods
 *                       applied and the applications that named a
 *                       refusal (a failed evaluation, or a check before
 *                       one: another advance, a host operation, a token
 *                       not valid), and the nanoseconds per stepped
 *                       slot of a choice that applies no period or the
 *                       microseconds per applied period of one that
 *                       does; it needs the
 *                       symbol file (-s) for the scratch writes
 *   seq-host            10^6 host operations, PUSH, POP, a UCSR0 READ and
 *                       a UCSR0 WRITE in turn, on a gang of four
 *                       sequencers over an 8,192-processor array, each
 *                       running a copy loop the host loads, the reads
 *                       naming core 0 by the direct bit: nanoseconds per
 *                       operation; it needs none of the user's files,
 *                       and -b sets its operations per run instead
 *   seq-host-group      seq-host with the reads made without the direct
 *                       bit, so that each POP's answering member comes
 *                       from the quarter tag
 *
 * The SHA-256 workload takes no processor count or fast-path set either:
 *
 *   sha256          SHA-256 over 64 bytes and over 1 MiB, in one call
 *                   and in pieces of 4 KiB, under the default fast paths
 *                   and with none: nanoseconds per hash and megabytes
 *                   per second
 *
 * The FPU models' kernels (docs/design-fpu.md 12.3) take no processor
 * count or fast-path set either:
 *
 *   fpu-host-kernel     a stream of WTL3132 dynamic words, each deciding
 *                       an fadd of registers 1 and 2, or an fmac of them
 *                       with ABin 0.0 (a multiply), into register 3,
 *                       through fpu_settle(), fpu_word() and fpu_commit()
 *                       over 256 and 2,048 nodes, with normal operands
 *                       near 1 that the fast path takes, under fpu-host
 *                       and without it
 *   fpu-wrapper-kernel  the same with denormal operands, which every lane
 *                       sends to the wrapper
 *
 * The kernels drive the model without SPRINT's step, so nothing is
 * recorded: a receive's readings cost one array_record() call each,
 * which they leave out.
 *
 * Each reports the median and the minimum of -r runs in nanoseconds per
 * node and instruction.
 *
 * Exit status: 0 if every workload ran, 1 otherwise.
 */

#include <sys/utsname.h>

#include <err.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/array.h>
#include <cm2/assets.h>
#include <cm2/budget.h>
#include <cm2/bundle.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inspect.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "array/array_tables.h"
#include "array/array_types.h"
#include "array/generator.h"
#include "array/part.h"
#include "core/config_keys.h"
#include "core/inspect_impl.h"
#include "core/machine_impl.h"
#include "core/machine_sizes.h"
#include "core/schema.h"
#include "core/timing_impl.h"
#include "core/timing_state_gen.h"
#include "fpu/fpu_arith.h"
#include "fpu/fpu_state.h"
#include "fpu/wtl3132_fields.h"
#include "frontend/frontend.h"
#include "frontend/observer.h"
#include "io/fb_picture.h"
#include "net/net.h"
#include "panel/panel.h"
#include "platform/platform.h"
#include "platform/socket.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_units.h"

#define RUNS_DEFAULT		5
#define RUNS_MAX		101
#define RUN_TARGET_NS		250000000ULL	/* a quarter second */
#define BUNDLES_MIN		1024
#define BUNDLES_MAX		(UINT64_C(1) << 26)
#define SETS_MAX		(2 + CM2_FASTPATH_COUNT)
#define CHUNK_BUNDLES		4096	/* made untimed, then issued */

/* The compiler flags of this build, which the Makefile passes in. */
#ifndef CM2_BUILD_FLAGS
#define CM2_BUILD_FLAGS		"unknown"
#endif

/*
 * The truth tables of a full adder, and the table whose output is A, bit
 * n of a table being the output for n = 4A + 2B + F [BETA pp. 4-5].
 */
#define SUM_TABLE		0x96
#define CARRY_TABLE		0xe8
#define A_TABLE			0xf0

/* Flag 7 is no flag: it reads as 0, and a STORE to it writes no flag. */
#define FLAG_NONE		7

/* array-context: its address pairs, and the flag that holds the context. */
#define CONTEXT_PAIRS		4
#define CONTEXT_FLAG		1

/*
 * The I/O workloads' commands. IO-CNTL's codes [companion 3.11]; the
 * select of board number 1 in backplane 1, bit 2 and number 1 (manual
 * 11.1); the registers and XFERCNTL's superword transfer of eight planes
 * of the red buffer, bit 10 for a write [constants.lisp; research survey
 * 58, findings 6 and 8].
 */
#define IO_READ_REG		1
#define IO_WRITE_REG		2
#define IO_READ_BLOCK(bank)	((uint8_t)(3u + 2u * (bank)))
#define IO_WRITE_BLOCK(bank)	((uint8_t)(4u + 2u * (bank)))
#define IO_SELECT_BOARD		0x005u
#define IO_REG_SYSCNTL		0x00u
#define IO_REG_XFERCNTL		0x01u
#define IO_REG_OFFSET		0x02u
#define IO_REG_WIDTH		0x04u
#define IO_REG_START		0x05u
#define IO_REG_LOAD_START	0x06u
#define IO_REG_XFER_GO		0x0au
#define IO_REG_LUT_GO		0x0bu
#define IO_REG_STATUS		0x0fu
#define IO_REG_AUTOINC		0x20u
#define IO_REG_READBACK		0x30u
#define IO_REG_VMEM		0x57u
#define IO_REG_SCRATCH		0x60u
#define IO_XFER_SUPERWORD	0x0800u
#define IO_XFER_WRITE		0x0400u
#define IO_XFER_RED		0x0000u		/* buffer, bits 7:6 */
#define IO_XFER_EIGHT_PLANES	0x003fu		/* planes 7 to 0 */

/* io-status-poll's words, and where its two READ-REGs are. */
#define POLL_WORDS		37
#define POLL_STATUS_WORD	4
#define POLL_READBACK_WORD	15

/* Where a workload's sequence is. */
typedef struct bench {
	array_gen_machine_t	 machine;
	array_gen_stream_t	 stream;	/* array-random */
	array_gen_random_t	 random;
	uint32_t		 pairs;		/* address pairs of the adds */
	uint32_t		 pair;
	uint32_t		 bit;
	uint32_t		 phase;		/* bundle within the bit */
	uint32_t		 row;		/* array-clear, array-nop */
	bool			 odd;
	uint8_t			 cond_flag;	/* the adds' COND: its flag */
	uint8_t			 cond_invert;	/* and LOADB's INV */
	uint16_t		 constant;	/* array-lils: the bit's word */
	/* lights-strobe: its mix's, and the bundles since a STORE. */
	uint32_t		 store_every;
	bool			 strobe;
	uint32_t		 since_store;
} bench_t;

/* The machine a workload runs on. */
typedef enum bench_machine {
	BENCH_ENGINE_TEST,		/* the engine-test configuration */
	BENCH_SPRINT,			/* with SPRINT version 2, no FPUs */
	BENCH_SPRINT_WTL3132,		/* with SPRINT version 2 and WTL3132s */
	BENCH_SPRINT_WTL3164,		/* with SPRINT version 2 and WTL3164s */
	BENCH_IO_BOARD,			/* SPRINT 2, a board at backplane 1 */
	BENCH_IO_NONE			/* SPRINT 2, the I/O system, no board */
} bench_machine_t;

typedef struct workload {
	const char	*name;
	bench_machine_t	 machine;
	uint32_t	 memory_bits;
	uint32_t	 sections;
	bool		 fill;		/* random words in every row first */
	/* Each run on a fresh machine, of this many bundles per row. */
	uint32_t	 fresh_bundles_per_row;
	void		(*start)(bench_t *bench);
	void		(*next)(bench_t *bench, cm2_bundle_t *bundle);
	const struct lights_mix *lights;	/* lights-strobe's, or null */
	const char	*label;		/* the report's name, or null: name */
} workload_t;

/*
 * A lights-strobe mix: a STORE every store_every bundles, with LATCH-LED
 * if strobe, and the name its report line gives.
 */
typedef struct lights_mix {
	uint32_t	 store_every;
	bool		 strobe;
	const char	*label;
} lights_mix_t;

/* A fast-path set and its label. */
typedef struct fastpath_choice {
	cm2_fastpath_set_t	 set;
	char			 label[48];
} fastpath_choice_t;

/* The user's files, from -i and -s, and the symbol file parsed. */
typedef struct seq_files {
	const char	*image_path;
	const char	*symbols_path;
	cm2_symbols_t	*symbols;
} seq_files_t;

static seq_files_t seq_files;

/* The booted machine's partition: seq_partition() of -g, or of 1. */
static cm2_partition_t seq_machine;

/* seq-host's operations per run: -b, or HOST_OPERATIONS. */
static uint32_t host_operations;

/* A cost-model workload: it prints its own lines and reports success. */
typedef struct timing_workload {
	const char	*name;
	bool		(*run)(const char *name, uint32_t runs);
} timing_workload_t;

static uint8_t	carry_in(const bench_t *bench);
static void	check_context(bench_t *bench, uint16_t context);
static void	fill_memory(bench_t *bench);
static uint32_t	machine_sections(const workload_t *workload,
		    uint32_t processors);
static void	issue(bench_t *bench, const cm2_bundle_t *bundle);
static cm2_bundle_t record_bundle(const bench_t *bench, array_op_t op,
		    uint16_t instr, uint32_t maddr, uint8_t we_cntl);
static void	next_clear(bench_t *bench, cm2_bundle_t *bundle);
static void	next_lils(bench_t *bench, cm2_bundle_t *bundle);
static void	next_lights(bench_t *bench, cm2_bundle_t *bundle);
static void	next_lls(bench_t *bench, cm2_bundle_t *bundle);
static void	next_nop(bench_t *bench, cm2_bundle_t *bundle);
static void	next_parity(bench_t *bench, cm2_bundle_t *bundle);
static void	next_random(bench_t *bench, cm2_bundle_t *bundle);
static void	next_sections(bench_t *bench, cm2_bundle_t *bundle);
static void	next_sprint_constant(bench_t *bench, cm2_bundle_t *bundle);
static void	next_sprint_transpose(bench_t *bench, cm2_bundle_t *bundle);
static void	next_sprint_fpu(bench_t *bench, cm2_bundle_t *bundle);
static uint32_t	parse_count(const char *text, uint32_t limit,
		    const char *what);
static bool	run_workload(const workload_t *workload, uint32_t processors,
		    const fastpath_choice_t *choice, uint32_t runs,
		    uint64_t fixed_bundles);
static void	start_adds(bench_t *bench);
static void	start_context(bench_t *bench);
static void	start_flip(bench_t *bench);
static void	start_random(bench_t *bench);
static void	start_cube_swap(bench_t *bench);
static void	start_news(bench_t *bench);
static void	start_wires(bench_t *bench);
static void	start_wires_backward(bench_t *bench);
static void	start_route(bench_t *bench);
static void	start_llsr(bench_t *bench);
static void	start_llsr_deliver(bench_t *bench);
static void	start_sprint_fpu_add(bench_t *bench);
static void	start_sprint_fpu_dadd(bench_t *bench);
static void	start_sprint_fpu_edges(bench_t *bench);
static void	next_cube_swap(bench_t *bench, cm2_bundle_t *bundle);
static void	next_news(bench_t *bench, cm2_bundle_t *bundle);
static void	next_wires(bench_t *bench, cm2_bundle_t *bundle);
static void	next_route(bench_t *bench, cm2_bundle_t *bundle);
static void	next_llsr(bench_t *bench, cm2_bundle_t *bundle);
static void	start_io_write(bench_t *bench);
static void	start_io_read(bench_t *bench);
static void	next_io_write(bench_t *bench, cm2_bundle_t *bundle);
static void	next_io_read(bench_t *bench, cm2_bundle_t *bundle);
static void	next_io_poll(bench_t *bench, cm2_bundle_t *bundle);
static bool	run_fe_idle_blink(const char *name, uint32_t runs);
static bool	run_fe_idle_scan(const char *name, uint32_t runs);
static bool	run_seq_host(const char *name, uint32_t runs);
static bool	run_seq_host_group(const char *name, uint32_t runs);
static bool	run_host_workload(const char *name, uint32_t runs,
		    bool direct);
static bool	run_seq_runahead_depth(const char *name, uint32_t runs);
static bool	run_seq_slot(const char *name, uint32_t runs);
static bool	run_seq_step(const char *name, uint32_t runs);
static bool	run_fpu_kernel(const char *name, uint32_t runs);
static bool	run_io_render(const char *name, uint32_t runs);
static bool	run_sha256(const char *name, uint32_t runs);
static bool	run_timing_period(const char *name, uint32_t runs);
static bool	run_timing_slot(const char *name, uint32_t runs);
static void	load_seq_symbols(void);
static cm2_partition_t seq_partition(uint32_t sequencers);
static void	usage(void) CM2_NORETURN;
static bool	workload_chosen(const char *name, int argc, char *argv[]);

static const timing_workload_t timing_workloads[] = {
	{ "timing-slot", run_timing_slot },
	{ "timing-period", run_timing_period },
};

/* The sequencer's workloads, which print their own lines too. */
static const timing_workload_t seq_workloads[] = {
	{ "seq-step", run_seq_step },
	{ "seq-slot", run_seq_slot },
	{ "seq-runahead-depth", run_seq_runahead_depth },
	{ "fe-idle-blink", run_fe_idle_blink },
	{ "fe-idle-scan", run_fe_idle_scan },
	{ "seq-host", run_seq_host },
	{ "seq-host-group", run_seq_host_group },
};

/*
 * The host kernels, which time themselves and print their own lines: SHA-256,
 * the FPU kernels and the renderer.
 */
static const timing_workload_t kernel_workloads[] = {
	{ "sha256", run_sha256 },
	{ "fpu-host-kernel", run_fpu_kernel },
	{ "fpu-wrapper-kernel", run_fpu_kernel },
	{ "io-render", run_io_render },
};

/* lights-strobe's mixes: at each N its baseline, then the same strobing. */
static const lights_mix_t lights_mixes[] = {
	{ 2, false, "lights-base/2" },
	{ 2, true, "lights-strobe/2" },
	{ 10, false, "lights-base/10" },
	{ 10, true, "lights-strobe/10" },
	{ 100, false, "lights-base/100" },
	{ 100, true, "lights-strobe/100" },
	{ 1000, false, "lights-base/1000" },
	{ 1000, true, "lights-strobe/1000" },
	{ 24000, false, "lights-base/24000" },
	{ 24000, true, "lights-strobe/24000" },
};

/* The adds' memory is filled, as array-lls's is. */
#define LIGHTS_STROBE(mix)						\
	{ "lights-strobe", BENCH_ENGINE_TEST, 4096, 1, true, 0,		\
	    start_adds, next_lights, &lights_mixes[(mix)], NULL }

static const workload_t workloads[] = {
	{ "array-lls", BENCH_ENGINE_TEST, 65536, 1, true, 0, start_adds,
	    next_lls, NULL, NULL },
	{ "array-lils", BENCH_ENGINE_TEST, 65536, 1, true, 0, start_adds,
	    next_lils, NULL, NULL },
	{ "array-random", BENCH_ENGINE_TEST, 4096, 1, false, 0, start_random,
	    next_random, NULL, NULL },
	{ "array-flip", BENCH_ENGINE_TEST, 4096, 1, false, 0, start_flip,
	    next_lls, NULL, NULL },
	{ "array-parity", BENCH_ENGINE_TEST, 4096, 1, false, 0, start_adds,
	    next_parity, NULL, NULL },
	{ "array-clear", BENCH_ENGINE_TEST, 65536, 1, false, 4, start_adds,
	    next_clear, NULL, NULL },
	{ "array-sections", BENCH_ENGINE_TEST, 65536, 4, true, 0, start_adds,
	    next_sections, NULL, NULL },
	{ "array-nop", BENCH_ENGINE_TEST, 4096, 1, false, 0, start_adds,
	    next_nop, NULL, NULL },
	{ "array-context", BENCH_ENGINE_TEST, 4096, 1, true, 0, start_context,
	    next_lls, NULL, NULL },
	LIGHTS_STROBE(0),
	LIGHTS_STROBE(1),
	LIGHTS_STROBE(2),
	LIGHTS_STROBE(3),
	LIGHTS_STROBE(4),
	LIGHTS_STROBE(5),
	LIGHTS_STROBE(6),
	LIGHTS_STROBE(7),
	LIGHTS_STROBE(8),
	LIGHTS_STROBE(9),
	{ "cube-swap", BENCH_ENGINE_TEST, 4096, 1, false, 0, start_cube_swap,
	    next_cube_swap, NULL, NULL },
	{ "news-shift", BENCH_ENGINE_TEST, 4096, 1, false, 0, start_news,
	    next_news, NULL, NULL },
	{ "router-wires", BENCH_ENGINE_TEST, 4096, 1, false, 0, start_wires,
	    next_wires, NULL, NULL },
	{ "router-wires-backward", BENCH_ENGINE_TEST, 4096, 1, false, 0,
	    start_wires_backward, next_wires, NULL, NULL },
	{ "router-route", BENCH_ENGINE_TEST, 4096, 1, false, 0, start_route,
	    next_route, NULL, NULL },
	{ "router-llsr", BENCH_ENGINE_TEST, 4096, 1, false, 0, start_llsr,
	    next_llsr, NULL, NULL },
	{ "router-llsr-deliver", BENCH_ENGINE_TEST, 4096, 1, false, 0,
	    start_llsr_deliver, next_llsr, NULL, NULL },
	{ "sprint-constant", BENCH_SPRINT, 4096, 1, false, 0, start_adds,
	    next_sprint_constant, NULL, NULL },
	{ "sprint-transpose", BENCH_SPRINT, 4096, 1, true, 0, start_adds,
	    next_sprint_transpose, NULL, NULL },
	{ "sprint-fpu-add", BENCH_SPRINT_WTL3132, 4096, 1, false, 0,
	    start_sprint_fpu_add, next_sprint_fpu, NULL, NULL },
	{ "sprint-fpu-dadd", BENCH_SPRINT_WTL3164, 4096, 1, false, 0,
	    start_sprint_fpu_dadd, next_sprint_fpu, NULL, NULL },
	{ "sprint-fpu-edges", BENCH_SPRINT_WTL3132, 4096, 1, false, 0,
	    start_sprint_fpu_edges, next_sprint_fpu, NULL, NULL },
	{ "io-superword", BENCH_IO_BOARD, 4096, 1, true, 0, start_io_write,
	    next_io_write, NULL, "io-superword/write" },
	{ "io-superword", BENCH_IO_BOARD, 4096, 1, true, 0, start_io_read,
	    next_io_read, NULL, "io-superword/read" },
	{ "io-status-poll", BENCH_IO_BOARD, 4096, 1, false, 0, start_adds,
	    next_io_poll, NULL, "io-status-poll/board" },
	{ "io-status-poll", BENCH_IO_NONE, 4096, 1, false, 0, start_adds,
	    next_io_poll, NULL, "io-status-poll/none" },
};

int
main(int argc, char *argv[])
{
	fastpath_choice_t choices[SETS_MAX];
	bool removed[CM2_FASTPATH_COUNT];
	uint32_t sizes[2] = { 8192, 65536 }, size_count = 2;
	uint32_t runs = RUNS_DEFAULT, choice_count = 0;
	uint64_t fixed_bundles = 0;
	bool all_sets = false, no_fastpaths = false, all_ran = true;
	bool array_header_printed = false;
	bool any_removed = false;
	size_t labelled = 0;	/* bytes of the label "without ..." so far */
	struct utsname host;
	char cpu[128], os[64];
	int option;

	bzero(removed, sizeof(removed));
	seq_machine = seq_partition(1);
	while ((option = getopt(argc, argv, "Fab:g:i:n:p:r:s:")) != -1) {
		switch (option) {
		case 'F':
			no_fastpaths = true;
			break;
		case 'a':
			all_sets = true;
			break;
		case 'b':
			fixed_bundles = parse_count(optarg, UINT32_MAX,
			    "bundles");
			host_operations = (uint32_t)fixed_bundles;
			break;
		case 'g':
			seq_machine = seq_partition(parse_count(optarg, 4,
			    "sequencers"));
			if (!cm2_partition_valid(seq_machine.processors,
			    seq_machine.sequencers))
				errx(1, "sequencers: %s is not 1, 2 or 4",
				    optarg);
			break;
		case 'i':
			seq_files.image_path = optarg;
			break;
		case 'n':
			for (int f = 0; f <= CM2_FASTPATH_COUNT; f++) {
				if (f == CM2_FASTPATH_COUNT)
					errx(1, "-n %s: no such fast path",
					    optarg);
				if (strcmp(optarg, cm2_fastpath_info(
				    (cm2_fastpath_t)f)->name) == 0) {
					removed[f] = true;
					break;
				}
			}
			break;
		case 'p':
			sizes[0] = parse_count(optarg,
			    CM2_ARRAY_MAX_PROCESSORS, "processors");
			size_count = 1;
			break;
		case 'r':
			runs = parse_count(optarg, RUNS_MAX, "runs");
			break;
		case 's':
			seq_files.symbols_path = optarg;
			break;
		default:
			usage();
		}
	}
	argc -= optind;
	argv += optind;
	for (int f = 0; f < CM2_FASTPATH_COUNT; f++)
		any_removed |= removed[f];
	if ((no_fastpaths || all_sets) && (any_removed ||
	    (no_fastpaths && all_sets)))
		usage();
	load_seq_symbols();

	/* The fast-path sets to run: one, or with -a the baselines too. */
	choices[0].set = no_fastpaths ? cm2_fastpath_set_none() :
	    cm2_fastpath_set_default();
	(void)snprintf(choices[0].label, sizeof(choices[0].label),
	    no_fastpaths ? "none" : "default");
	for (int f = 0; f < CM2_FASTPATH_COUNT; f++) {
		int written;

		if (!removed[f])
			continue;
		choices[0].set = cm2_fastpath_set_without(choices[0].set,
		    (cm2_fastpath_t)f);
		written = snprintf(choices[0].label + labelled,
		    sizeof(choices[0].label) - labelled, "%s%s",
		    labelled == 0 ? "without " : ",",
		    cm2_fastpath_info((cm2_fastpath_t)f)->name);
		if (written < 0 ||
		    (size_t)written >= sizeof(choices[0].label) - labelled)
			errx(1, "-n: too many fast paths to name");
		labelled += (size_t)written;
	}
	choice_count = 1;
	if (all_sets) {
		choices[choice_count].set = cm2_fastpath_set_none();
		(void)snprintf(choices[choice_count].label,
		    sizeof(choices[0].label), "none");
		choice_count++;
		for (int f = 0; f < CM2_FASTPATH_COUNT; f++) {
			const char *name = cm2_fastpath_info(
			    (cm2_fastpath_t)f)->name;

			if (strncmp(name, "array-", 6) != 0 ||
			    !cm2_fastpath_enabled(cm2_fastpath_set_default(),
			    (cm2_fastpath_t)f))
				continue;
			choices[choice_count].set = cm2_fastpath_set_without(
			    cm2_fastpath_set_default(), (cm2_fastpath_t)f);
			(void)snprintf(choices[choice_count].label,
			    sizeof(choices[0].label), "without %s", name);
			choice_count++;
		}
	}

	if (uname(&host) != 0)
		err(1, "uname");
	cm2_platform_cpu_name(cpu, sizeof(cpu));
	cm2_platform_os_version(os, sizeof(os));
	printf("# host %s, OS %s (%s %s %s)\n", cpu, os, host.sysname,
	    host.release, host.machine);
	printf("# compiler %s, flags %s\n", __VERSION__, CM2_BUILD_FLAGS);
	printf("# median of %u runs, 1 shard\n", runs);
	for (size_t w = 0; w < CM2_NITEMS(workloads); w++) {
		if (!workload_chosen(workloads[w].name, argc, argv))
			continue;
		if (!array_header_printed) {
			printf("# %-18s %10s %4s %-26s %6s %10s %10s %10s\n",
			    "workload", "processors", "sec", "fast paths",
			    "shards", "bundles", "ns/bundle", "Mbundles/s");
			array_header_printed = true;
		}
		for (uint32_t z = 0; z < size_count; z++) {
			for (uint32_t c = 0; c < choice_count; c++) {
				if (!run_workload(&workloads[w], sizes[z],
				    &choices[c], runs, fixed_bundles))
					all_ran = false;
			}
		}
	}
	for (size_t w = 0; w < CM2_NITEMS(timing_workloads); w++) {
		if (!workload_chosen(timing_workloads[w].name, argc, argv))
			continue;
		if (!timing_workloads[w].run(timing_workloads[w].name, runs))
			all_ran = false;
	}
	for (size_t w = 0; w < CM2_NITEMS(seq_workloads); w++) {
		if (!workload_chosen(seq_workloads[w].name, argc, argv))
			continue;
		if (!seq_workloads[w].run(seq_workloads[w].name, runs))
			all_ran = false;
	}
	for (size_t w = 0; w < CM2_NITEMS(kernel_workloads); w++) {
		if (!workload_chosen(kernel_workloads[w].name, argc, argv))
			continue;
		if (!kernel_workloads[w].run(kernel_workloads[w].name, runs))
			all_ran = false;
	}
	for (int i = 0; i < argc; i++) {
		bool known = false;

		for (size_t w = 0; w < CM2_NITEMS(workloads); w++)
			known |= strcmp(argv[i], workloads[w].name) == 0;
		for (size_t w = 0; w < CM2_NITEMS(timing_workloads); w++)
			known |= strcmp(argv[i], timing_workloads[w].name) == 0;
		for (size_t w = 0; w < CM2_NITEMS(seq_workloads); w++)
			known |= strcmp(argv[i], seq_workloads[w].name) == 0;
		for (size_t w = 0; w < CM2_NITEMS(kernel_workloads); w++)
			known |= strcmp(argv[i], kernel_workloads[w].name) == 0;
		if (!known) {
			warnx("%s: no such workload", argv[i]);
			all_ran = false;
		}
	}
	if (fflush(stdout) != 0 || ferror(stdout)) {
		warnx("cannot write standard output");
		all_ran = false;
	}
	return (all_ran ? 0 : 1);
}

static int
compare_u64(const void *a, const void *b)
{
	uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;

	return (x < y ? -1 : x > y);
}

static int
compare_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;

	return (x < y ? -1 : x > y);
}

static bool
open_bench(bench_t *bench, const workload_t *workload, uint32_t processors,
    const fastpath_choice_t *choice)
{
	static const cm2_io_config_t io_board = { true, 1, 1 };
	static const cm2_io_config_t io_none = { false, 0, 0 };
	array_gen_shape_t shape = {
		.processors = processors,
		.memory_bits = workload->memory_bits,
		.sections = machine_sections(workload, processors),
		.chip_kind = CM2_CHIP_BETA,
	};
	cm2_error_t error;
	cm2_status_t status;

	bzero(bench, sizeof(*bench));
	array_gen_seed(&bench->random, 1);
	/*
	 * The adds' COND: flag 7 inverted, 1 everywhere, unless the
	 * workload's start function sets a context.
	 */
	bench->cond_flag = FLAG_NONE;
	bench->cond_invert = 1;
	if (workload->lights != NULL) {
		bench->store_every = workload->lights->store_every;
		bench->strobe = workload->lights->strobe;
	}
	if (workload->machine == BENCH_SPRINT)
		status = array_gen_machine_create_sprint(&bench->machine,
		    &shape, CM2_SPRINT_VERSION_2, choice->set, &error);
	else if (workload->machine == BENCH_SPRINT_WTL3132 ||
	    workload->machine == BENCH_SPRINT_WTL3164)
		status = array_gen_machine_create_sprint_fpu(&bench->machine,
		    &shape, CM2_SPRINT_VERSION_2,
		    workload->machine == BENCH_SPRINT_WTL3132 ?
		    CM2_FPU_WTL3132 : CM2_FPU_WTL3164, choice->set, &error);
	else if (workload->machine == BENCH_IO_BOARD ||
	    workload->machine == BENCH_IO_NONE)
		status = array_gen_machine_create_io(&bench->machine, &shape,
		    CM2_SPRINT_VERSION_2, workload->machine == BENCH_IO_BOARD ?
		    &io_board : &io_none, choice->set, &error);
	else
		status = array_gen_machine_create(&bench->machine, &shape,
		    choice->set, &error);
	if (status != CM2_OK) {
		warnx("%s at %u processors: %s", workload->name, processors,
		    error.message);
		return (false);
	}
	if (workload->fill)
		fill_memory(bench);
	workload->start(bench);
	return (cm2_array_run_state(bench->machine.array) ==
	    CM2_ARRAY_RUNNING);
}

/*
 * Issue count bundles and drain; the nanoseconds the array took. The
 * bundles are made a chunk at a time outside the timed spans, so the
 * workload's own generator is not counted.
 */
static uint64_t
timed_run(bench_t *bench, const workload_t *workload, uint64_t count)
{
	static cm2_bundle_t chunk[CHUNK_BUNDLES];
	cm2_array_view_t view;
	cm2_error_t error;
	uint64_t spent = 0, start;

	for (uint64_t done = 0; done < count; ) {
		uint64_t n = count - done < CHUNK_BUNDLES ? count - done :
		    CHUNK_BUNDLES;

		for (uint64_t i = 0; i < n; i++)
			workload->next(bench, &chunk[i]);
		start = cm2_host_monotonic_ns();
		for (uint64_t i = 0; i < n; i++)
			issue(bench, &chunk[i]);
		spent += cm2_host_monotonic_ns() - start;
		done += n;
	}
	start = cm2_host_monotonic_ns();
	if (cm2_array_observe(bench->machine.array, CM2_ARRAY_NOW, &view,
	    &error) != CM2_OK)
		errx(1, "%s: %s", workload->name, error.message);
	return (spent + cm2_host_monotonic_ns() - start);
}

/*
 * Time one workload at one size under one fast-path set: calibrate the
 * bundle count on a short run unless -b fixed it, then take the median of
 * the runs. A workload that needs a fresh machine per run gets one, with
 * its fixed length.
 */
static bool
run_workload(const workload_t *workload, uint32_t processors,
    const fastpath_choice_t *choice, uint32_t runs, uint64_t fixed_bundles)
{
	uint64_t times[RUNS_MAX];
	uint64_t count = fixed_bundles, median;
	bench_t bench;
	bool fresh = workload->fresh_bundles_per_row != 0;
	uint32_t sections = machine_sections(workload, processors);

	if (processors / sections < 1024 && sections > 1) {
		warnx("%s: %u processors cannot form %u sections",
		    workload->name, processors, sections);
		return (false);
	}
	if (fresh)
		count = (uint64_t)workload->fresh_bundles_per_row *
		    workload->memory_bits;
	if (!open_bench(&bench, workload, processors, choice))
		return (false);
	if (count == 0) {
		uint64_t probe = BUNDLES_MIN, spent;

		spent = timed_run(&bench, workload, probe);
		count = spent == 0 ? BUNDLES_MAX : RUN_TARGET_NS * probe /
		    spent;
		if (count < BUNDLES_MIN)
			count = BUNDLES_MIN;
		if (count > BUNDLES_MAX)
			count = BUNDLES_MAX;
	}

	for (uint32_t r = 0; r < runs; r++) {
		if (fresh && r > 0) {
			array_gen_machine_destroy(&bench.machine);
			if (!open_bench(&bench, workload, processors, choice))
				return (false);
		}
		times[r] = timed_run(&bench, workload, count);
		if (cm2_array_run_state(bench.machine.array) !=
		    CM2_ARRAY_RUNNING) {
			warnx("%s at %u processors: the array stopped",
			    workload->name, processors);
			array_gen_machine_destroy(&bench.machine);
			return (false);
		}
	}
	array_gen_machine_destroy(&bench.machine);

	qsort(times, runs, sizeof(times[0]), compare_u64);
	median = times[runs / 2];
	printf("%-20s %10u %4u %-26s %6u %10" PRIu64 " %10.1f %10.3f\n",
	    workload->lights != NULL ? workload->lights->label :
	    workload->label != NULL ? workload->label : workload->name,
	    processors, sections, choice->label, 1U,
	    count, (double)median / (double)count,
	    (double)count * 1e3 / (double)median);
	return (true);
}

/*
 * The workload's sections, or more where a section would hold more than
 * its 16,384 processors: then every section takes the same records.
 */
static uint32_t
machine_sections(const workload_t *workload, uint32_t processors)
{
	uint32_t needed = (processors + CM2_ARRAY_MAX_SECTION_PROCESSORS - 1) /
	    CM2_ARRAY_MAX_SECTION_PROCESSORS;

	return (needed > workload->sections ? needed : workload->sections);
}

/*
 * A bundle that clocks every section, all holding one cycle, each
 * selecting its first chip.
 */
static cm2_bundle_t
record_bundle(const bench_t *bench, array_op_t op, uint16_t instr,
    uint32_t maddr, uint8_t we_cntl)
{
	const cm2_array_params_t *params = &bench->machine.params;
	uint32_t chips_per_section = params->processors / 16 / params->sections;
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = (uint8_t)((1U << params->sections) - 1);
	cm2_bundle_set_one_group(&bundle);
	for (uint32_t s = 0; s < params->sections; s++) {
		cm2_cycle_fields_t *fields = &bundle.section[s].fields;

		fields->cm_op = (uint8_t)op;
		fields->instr = instr;
		fields->maddr = maddr;
		fields->we_cntl = we_cntl;
		fields->odd = bench->odd;
		bundle.section[s].chip_select = (uint16_t)(params->first_chip +
		    s * chips_per_section);
	}
	return (bundle);
}

static void
issue(bench_t *bench, const cm2_bundle_t *bundle)
{
	cm2_array_issued_t issued;
	cm2_error_t error;

	if (cm2_array_issue(bench->machine.array, bundle, &issued,
	    &error) != CM2_OK)
		errx(1, "issue: %s", error.message);
}

/* A LOADI of a word, then a RUG-R-C of the sink writing it to a row. */
static void
write_row(bench_t *bench, uint32_t row, uint16_t word)
{
	cm2_bundle_t bundle;
	uint16_t instr;

	bundle = record_bundle(bench, ARRAY_OP_LOADI, word, row, 0);
	issue(bench, &bundle);
	instr = instr_put(0, INSTR_RUG_RW, 1);
	instr = instr_put(instr, INSTR_RUG_REG, RUG_REG_SINK);
	bundle = record_bundle(bench, ARRAY_OP_RUG, instr, row, 1);
	issue(bench, &bundle);
}

static void
fill_memory(bench_t *bench)
{
	cm2_array_view_t view;
	cm2_error_t error;

	for (uint32_t row = 0; row < bench->machine.params.memory_bits; row++)
		write_row(bench, row, (uint16_t)array_gen_next(&bench->random));
	if (cm2_array_observe(bench->machine.array, CM2_ARRAY_NOW, &view,
	    &error) != CM2_OK)
		errx(1, "fill: %s", error.message);
}

/* The adds use every address pair the memory holds, up to 1,024. */
static void
start_adds(bench_t *bench)
{
	bench->pairs = bench->machine.params.memory_bits / 64;
	if (bench->pairs > 1024)
		bench->pairs = 1024;
}

/* Execute every bundle issued so far, and a view of the result. */
static cm2_array_view_t
observe_all(bench_t *bench, const char *what)
{
	cm2_array_view_t view;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (cm2_array_observe(bench->machine.array, CM2_ARRAY_NOW, &view,
	    &error) != CM2_OK)
		errx(1, "%s: %s", what, error.message);
	return (view);
}

/* One element through a current view. */
static uint64_t
read_element(const cm2_array_view_t *view, cm2_array_item_t item,
    const char *what)
{
	cm2_error_t error;
	uint64_t value;

	cm2_error_clear(&error);
	if (cm2_array_read(view, &item, &value, &error) != CM2_OK)
		errx(1, "%s: %s", what, error.message);
	return (value);
}

/*
 * array-context: the adds over the first CONTEXT_PAIRS address pairs,
 * under a context. The fill has run, so the row after the pairs holds a
 * random 16-bit word, the same in every chip. A LOADA under the table
 * whose output is A loads that row into A, a LOADB loads COND with 1
 * everywhere, and two STOREs that write no memory store A into the
 * context flag and into flag 0.
 *
 * Both flags must be written before the adds read them: reading an item
 * whose written bit is clear records power-up-zero on every bundle, which
 * would time that record instead of the adds. Each STORE has COND
 * everywhere, so it covers its whole flag, and the adds' LOADAs, which
 * read flag 0 though their STOREs never write all of it, read a written
 * flag. A context of all zeros or all ones would take one side of every
 * conditional STORE, so the bench refuses it, and check_context() then
 * checks that the timed bundles are conditional.
 */
static void
start_context(bench_t *bench)
{
	cm2_array_item_t flag = {
		.kind = CM2_ARRAY_ITEM_PLANE,
		.field = CM2_ARRAY_PLANE_FLAG1,
		.chip = 0,
	};
	uint32_t context_row = CONTEXT_PAIRS * 64;
	cm2_array_view_t view;
	cm2_bundle_t bundle;
	uint64_t context;
	uint16_t instr;

	bench->pairs = CONTEXT_PAIRS;
	bench->cond_flag = CONTEXT_FLAG;
	bench->cond_invert = 0;
	if (context_row >= bench->machine.params.memory_bits)
		errx(1, "array-context: %u rows hold no context row",
		    bench->machine.params.memory_bits);

	instr = instr_put(0, INSTR_LOADA_FLAGR, FLAG_NONE);
	instr = instr_put(instr, INSTR_LOADA_ALUC, A_TABLE);
	bundle = record_bundle(bench, ARRAY_OP_LOADA, instr, context_row, 0);
	issue(bench, &bundle);
	instr = instr_put(0, INSTR_LOADB_COND, FLAG_NONE);
	instr = instr_put(instr, INSTR_LOADB_INV, 1);
	bundle = record_bundle(bench, ARRAY_OP_LOADB, instr, context_row, 0);
	issue(bench, &bundle);
	bundle = record_bundle(bench, ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, CONTEXT_FLAG), 0, 0);
	issue(bench, &bundle);
	bundle = record_bundle(bench, ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, 0), 0, 0);
	issue(bench, &bundle);

	view = observe_all(bench, "array-context");
	context = read_element(&view, flag, "array-context");
	if (context == 0 || context == 0xffff)
		errx(1, "array-context: the context 0x%04" PRIx64 " is uniform",
		    context);
	check_context(bench, (uint16_t)context);
}

/*
 * Untimed, before the runs: that the timed bundles of array-context are
 * conditional on a written context.
 *
 * - The adds' LOADB takes COND from the context flag, uninverted, in
 *   every section.
 * - Flags 0 and 1 are written in every section, so the adds' reads of
 *   them record no power-up-zero.
 * - One triple at the first address pair, taken from next_lls() itself,
 *   stores a's bit plus b's bit (no carry comes in at bit 0) where the
 *   context is 1 and keeps a's bit where it is 0, as chip 0's row shows;
 *   every row holds one word in every chip, so chip 0 stands for all.
 *
 * The timed stream then starts again at the first bit, over that row.
 */
static void
check_context(bench_t *bench, uint16_t context)
{
	cm2_array_item_t row = {
		.kind = CM2_ARRAY_ITEM_MEMORY,
		.field = CM2_ARRAY_MEMORY_DATA,
		.chip = 0,
	};
	cm2_array_item_t written = { .kind = CM2_ARRAY_ITEM_WRITTEN };
	uint32_t sections = bench->machine.params.sections;
	uint32_t a_row, b_row;
	cm2_bundle_t triple[3];
	cm2_array_view_t view;
	uint64_t a, b, stored, expected;

	for (int i = 0; i < 3; i++)
		next_lls(bench, &triple[i]);
	bench->phase = bench->bit = bench->pair = 0;
	for (uint32_t s = 0; s < sections; s++) {
		const cm2_cycle_fields_t *fields = &triple[0].section[s].fields;
		uint16_t instr = fields->instr;

		if (fields->cm_op != ARRAY_OP_LOADB ||
		    instr_get(instr, INSTR_LOADB_COND) != CONTEXT_FLAG ||
		    instr_get(instr, INSTR_LOADB_INV) != 0)
			errx(1, "array-context: the adds' LOADB in section %u "
			    "does not take COND from the context", s);
	}

	view = observe_all(bench, "array-context");
	for (written.section = 0; written.section < sections;
	    written.section++) {
		written.field = CM2_ARRAY_WRITTEN_FLAG0;
		if (read_element(&view, written, "array-context") == 0)
			errx(1, "array-context: flag 0 is not written in "
			    "section %u", written.section);
		written.field = CM2_ARRAY_WRITTEN_FLAG1;
		if (read_element(&view, written, "array-context") == 0)
			errx(1, "array-context: flag 1 is not written in "
			    "section %u", written.section);
	}
	b_row = triple[0].section[0].fields.maddr;
	a_row = triple[2].section[0].fields.maddr;
	row.row = a_row;
	a = read_element(&view, row, "array-context");
	row.row = b_row;
	b = read_element(&view, row, "array-context");

	for (int i = 0; i < 3; i++)
		issue(bench, &triple[i]);
	view = observe_all(bench, "array-context");
	row.row = a_row;
	stored = read_element(&view, row, "array-context");
	expected = ((context & (a ^ b)) | (~(uint64_t)context & a)) & 0xffff;
	if (stored != expected)
		errx(1, "array-context: one triple stored 0x%04" PRIx64
		    " at row %u where the context 0x%04x gives 0x%04" PRIx64,
		    stored, a_row, context, expected);
}

/* Every chip's flip registers random, restored element by element. */
static void
start_flip(bench_t *bench)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_CHIP };
	cm2_error_t error;

	start_adds(bench);
	for (item.chip = 0; item.chip < bench->machine.params.processors / 16;
	    item.chip++) {
		item.field = CM2_ARRAY_CHIP_FLIP0;
		if (cm2_array_restore(bench->machine.array, &item,
		    (uint16_t)array_gen_next(&bench->random), &error) != CM2_OK)
			errx(1, "flip0: %s", error.message);
		item.field = CM2_ARRAY_CHIP_FLIP1;
		if (cm2_array_restore(bench->machine.array, &item,
		    (uint16_t)array_gen_next(&bench->random), &error) != CM2_OK)
			errx(1, "flip1: %s", error.message);
	}
}

static void
start_random(bench_t *bench)
{
	array_gen_shape_t shape = {
		.processors = bench->machine.params.processors,
		.memory_bits = bench->machine.params.memory_bits,
		.sections = bench->machine.params.sections,
		.chip_kind = CM2_CHIP_BETA,
	};

	array_gen_stream_init(&bench->stream, &shape, 1, true);
}

/* Step to the next bit of the adds, and to the next pair after bit 31. */
static void
advance_bit(bench_t *bench, uint32_t bundles_per_bit)
{
	if (++bench->phase < bundles_per_bit)
		return;
	bench->phase = 0;
	if (++bench->bit < 32)
		return;
	bench->bit = 0;
	bench->pair = (bench->pair + 1) % bench->pairs;
}

/*
 * The flag an add's LOADA reads as its carry in: flag 7, which reads 0,
 * for the add's first bit, so no carry crosses from the previous add, and
 * flag 0, where the previous bit's STORE left its carry, after that.
 */
static uint8_t
carry_in(const bench_t *bench)
{
	return (bench->bit == 0 ? FLAG_NONE : 0);
}

/*
 * One bundle of the bit-serial add a += b, carry in flag 0: LOADB at b's
 * bit with COND from bench->cond_flag inverted by bench->cond_invert
 * (flag 7 inverted, 1 everywhere, unless a context is set), and the sum
 * table; LOADA at a's
 * bit with the carry flag and the carry table; STORE at a's bit writing
 * the carry back to flag 0 [BETA p. 11]. Where COND is 0 the STORE
 * writes C, a's bit as the LOADA loaded it, and keeps flag 0.
 */
static cm2_bundle_t
lls_bundle(bench_t *bench, bool pmode, uint8_t we_cntl)
{
	uint32_t a = bench->pair * 64 + bench->bit;
	uint32_t b = a + 32;
	uint16_t instr = 0;

	switch (bench->phase) {
	case 0:
		instr = instr_put(instr, INSTR_LOADB_COND, bench->cond_flag);
		instr = instr_put(instr, INSTR_LOADB_INV, bench->cond_invert);
		instr = instr_put(instr, INSTR_LOADB_ALUS, SUM_TABLE);
		instr = instr_put(instr, INSTR_LOADB_PMODE, pmode ? 1 : 0);
		return (record_bundle(bench, ARRAY_OP_LOADB, instr, b, 0));
	case 1:
		instr = instr_put(instr, INSTR_LOADA_FLAGR, carry_in(bench));
		instr = instr_put(instr, INSTR_LOADA_ALUC, CARRY_TABLE);
		instr = instr_put(instr, INSTR_LOADA_PMODE, pmode ? 1 : 0);
		return (record_bundle(bench, ARRAY_OP_LOADA, instr, a, 0));
	default:
		instr = instr_put(instr, INSTR_STORE_FLAGW, 0);
		instr = instr_put(instr, INSTR_STORE_PMODE, pmode ? 1 : 0);
		return (record_bundle(bench, ARRAY_OP_STORE, instr, a,
		    we_cntl));
	}
}

static void
next_lls(bench_t *bench, cm2_bundle_t *bundle)
{
	*bundle = lls_bundle(bench, false, 1);
	advance_bit(bench, 3);
}

/*
 * lights-strobe: the adds, and every store_every bundles instead a STORE
 * that writes no flag (FLAGW 7) and no memory, which leaves the adds'
 * carry in flag 0 alone. In the strobing variant every section's record
 * carries LATCH-LED under ENC-FLD-A [DEF5 pp. 8, 12]; nothing else
 * differs from the baseline.
 */
static void
next_lights(bench_t *bench, cm2_bundle_t *bundle)
{
	if (++bench->since_store < bench->store_every) {
		next_lls(bench, bundle);
		return;
	}
	bench->since_store = 0;
	*bundle = record_bundle(bench, ARRAY_OP_STORE,
	    instr_put(0, INSTR_STORE_FLAGW, FLAG_NONE), 0, 0);
	if (!bench->strobe)
		return;
	for (uint32_t s = 0; s < bench->machine.params.sections; s++)
		bundle->section[s].fields.enc_a = ENC_A_LATCH_LED;
}

/* Put an I/O command to the board into every section's record. */
static void
put_io(const bench_t *bench, cm2_bundle_t *bundle, uint8_t code,
    uint32_t reg, uint16_t value)
{
	for (uint32_t s = 0; s < bench->machine.params.sections; s++) {
		bundle->section[s].fields.io_cntl = code;
		bundle->section[s].fields.io_select = IO_SELECT_BOARD;
		if (code == IO_READ_REG || code == IO_WRITE_REG) {
			bundle->section[s].fields.maddr = reg;
			bundle->section[s].fields.instr = value;
		}
	}
}

/* A register write to the board, in a NOP. */
static void
issue_register_write(bench_t *bench, uint32_t reg, uint16_t value)
{
	cm2_bundle_t bundle = record_bundle(bench, ARRAY_OP_NOP, 0, 0, 0);

	put_io(bench, &bundle, IO_WRITE_REG, reg, value);
	issue(bench, &bundle);
}

/*
 * A superword transfer over the whole of video memory, as TMC's library
 * sets one up: XFERCNTL, START-ADDRESS 0, WIDTH 0 (65,536 accesses a
 * row), OFFSET 0, then SET-XFER-GO.
 */
static void
start_io_transfer(bench_t *bench, uint16_t xfercntl)
{
	start_adds(bench);
	issue_register_write(bench, IO_REG_XFERCNTL, xfercntl);
	issue_register_write(bench, IO_REG_START, 0);
	issue_register_write(bench, IO_REG_WIDTH, 0);
	issue_register_write(bench, IO_REG_OFFSET, 0);
	issue_register_write(bench, IO_REG_XFER_GO, 0);
	(void)observe_all(bench, "io-superword");
}

static void
start_io_write(bench_t *bench)
{
	start_io_transfer(bench, IO_XFER_SUPERWORD | IO_XFER_WRITE |
	    IO_XFER_RED | IO_XFER_EIGHT_PLANES);
}

static void
start_io_read(bench_t *bench)
{
	start_io_transfer(bench, IO_XFER_SUPERWORD | IO_XFER_RED |
	    IO_XFER_EIGHT_PLANES);
}

/*
 * The superword loops' pairs over successive rows, the banks alternating
 * by pair: a STORE that writes no flag or memory, then a LOADA. The
 * write loop's STORE strobes the lights and its LOADA carries the
 * WRITE-BLOCK, the read loop's STORE the READ-BLOCK (the loops of the
 * listing of research survey 67).
 */
static void
next_io_pair(bench_t *bench, cm2_bundle_t *bundle, bool write)
{
	uint8_t bank = (uint8_t)(bench->row % 2);

	if (bench->phase == 0) {
		*bundle = record_bundle(bench, ARRAY_OP_STORE,
		    instr_put(0, INSTR_STORE_FLAGW, FLAG_NONE), bench->row, 0);
		if (write) {
			for (uint32_t s = 0; s < bench->machine.params.sections;
			    s++)
				bundle->section[s].fields.enc_a =
				    ENC_A_LATCH_LED;
		} else {
			put_io(bench, bundle, IO_READ_BLOCK(bank), 0, 0);
		}
		bench->phase = 1;
		return;
	}
	*bundle = record_bundle(bench, ARRAY_OP_LOADA,
	    instr_put(0, INSTR_LOADA_FLAGR, FLAG_NONE), bench->row, 0);
	if (write)
		put_io(bench, bundle, IO_WRITE_BLOCK(bank), 0, 0);
	bench->phase = 0;
	bench->row = (bench->row + 1) % bench->machine.params.memory_bits;
}

static void
next_io_write(bench_t *bench, cm2_bundle_t *bundle)
{
	next_io_pair(bench, bundle, true);
}

static void
next_io_read(bench_t *bench, cm2_bundle_t *bundle)
{
	next_io_pair(bench, bundle, false);
}

/*
 * io-status-poll: POLL_WORDS bundles, NOPs but a READ-REG of STATUS and
 * one of the readback register at the words TMC's read routine has
 * them. The poll's other words are the sequencer's, which reach the
 * array as NOPs.
 */
static void
next_io_poll(bench_t *bench, cm2_bundle_t *bundle)
{
	*bundle = record_bundle(bench, ARRAY_OP_NOP, 0, 0, 0);
	if (bench->phase == POLL_STATUS_WORD)
		put_io(bench, bundle, IO_READ_REG, IO_REG_STATUS, 0);
	else if (bench->phase == POLL_READBACK_WORD)
		put_io(bench, bundle, IO_READ_REG, IO_REG_READBACK, 0);
	bench->phase = (bench->phase + 1) % POLL_WORDS;
}

/* An idle NOP at the next row. */
static void
next_nop(bench_t *bench, cm2_bundle_t *bundle)
{
	*bundle = record_bundle(bench, ARRAY_OP_NOP, 0, bench->row, 0);
	bench->row = (bench->row + 1) % bench->machine.params.memory_bits;
}

/* PMODE everywhere, and STOREs of one half, the odd flip-flop alternating. */
static void
next_parity(bench_t *bench, cm2_bundle_t *bundle)
{
	*bundle = lls_bundle(bench, true, 2);
	if (bench->phase == 2)
		bench->odd = !bench->odd;
	advance_bit(bench, 3);
}

/*
 * a = b + k for a constant k, per bit: LOADA of the carry flag with the
 * carry table; LOADI of k's bit as a word of ones or zeros, which loads C
 * from a's bit; LOADB of b's bit with COND everywhere and the sum table;
 * STORE at a's bit [BETA p. 12; CMIS p. 19].
 */
static void
next_lils(bench_t *bench, cm2_bundle_t *bundle)
{
	uint32_t a = bench->pair * 64 + bench->bit;
	uint32_t b = a + 32;
	uint16_t instr = 0;

	switch (bench->phase) {
	case 0:
		bench->constant = (array_gen_next(&bench->random) & 1) != 0 ?
		    0xffff : 0;
		instr = instr_put(instr, INSTR_LOADA_FLAGR, carry_in(bench));
		instr = instr_put(instr, INSTR_LOADA_ALUC, CARRY_TABLE);
		*bundle = record_bundle(bench, ARRAY_OP_LOADA, instr, a, 0);
		break;
	case 1:
		*bundle = record_bundle(bench, ARRAY_OP_LOADI, bench->constant,
		    a, 0);
		break;
	case 2:
		instr = instr_put(instr, INSTR_LOADB_COND, FLAG_NONE);
		instr = instr_put(instr, INSTR_LOADB_INV, 1);
		instr = instr_put(instr, INSTR_LOADB_ALUS, SUM_TABLE);
		*bundle = record_bundle(bench, ARRAY_OP_LOADB, instr, b, 0);
		break;
	default:
		instr = instr_put(instr, INSTR_STORE_FLAGW, 0);
		*bundle = record_bundle(bench, ARRAY_OP_STORE, instr, a, 1);
		break;
	}
	advance_bit(bench, 4);
}

static void
next_random(bench_t *bench, cm2_bundle_t *bundle)
{
	array_gen_bundle(&bench->stream, bundle);
}

/* Every chip's Which-Dims-Send and Which-Dims-Receive. */
static void
set_which_dims(bench_t *bench, uint8_t wds, uint8_t wdr)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_CHIP };
	cm2_error_t error;

	for (item.chip = 0; item.chip < bench->machine.params.processors / 16;
	    item.chip++) {
		item.field = CM2_ARRAY_CHIP_WDS;
		if (cm2_array_restore(bench->machine.array, &item, wds,
		    &error) != CM2_OK)
			errx(1, "wds: %s", error.message);
		item.field = CM2_ARRAY_CHIP_WDR;
		if (cm2_array_restore(bench->machine.array, &item, wdr,
		    &error) != CM2_OK)
			errx(1, "wdr: %s", error.message);
	}
}

/* A bundle with a cube code in every section. */
static cm2_bundle_t
cube_bundle(const bench_t *bench, array_op_t op, uint16_t instr,
    uint32_t maddr, uint8_t code)
{
	cm2_bundle_t bundle = record_bundle(bench, op, instr, maddr, 0);

	for (uint32_t s = 0; s < bench->machine.params.sections; s++)
		bundle.section[s].fields.cube_cntl = code;
	return (bundle);
}

/* Step to the next bit of a 32-bit field after bundles_per_bit. */
static void
advance_field_bit(bench_t *bench, uint32_t bundles_per_bit)
{
	if (++bench->phase < bundles_per_bit)
		return;
	bench->phase = 0;
	bench->bit = (bench->bit + 1) % 32;
}

static void
start_cube_swap(bench_t *bench)
{
	set_which_dims(bench, 18, 18);
}

static void
next_cube_swap(bench_t *bench, cm2_bundle_t *bundle)
{
	if (bench->phase == 0)
		*bundle = record_bundle(bench, ARRAY_OP_LOADB, 0, bench->bit,
		    0);
	else
		*bundle = cube_bundle(bench, ARRAY_OP_NOP, 0, bench->bit,
		    bench->phase == 1 ? 2 : 3);
	advance_field_bit(bench, 3);
}

static void
start_news(bench_t *bench)
{
	set_which_dims(bench, 0, 0);
}

/*
 * Phase 0 loads the bit into R; phases 1-16 store with CUBE p under code
 * 2, phases 17-32 under code 3, p the processor.
 */
static void
next_news(bench_t *bench, cm2_bundle_t *bundle)
{
	uint32_t p = (bench->phase - 1) % 16;

	if (bench->phase == 0)
		*bundle = record_bundle(bench, ARRAY_OP_LOADB, 0, bench->bit,
		    0);
	else
		*bundle = cube_bundle(bench, ARRAY_OP_STORE,
		    instr_put(0, INSTR_STORE_CUBE, (uint16_t)p), bench->bit,
		    bench->phase <= 16 ? 2 : 3);
	advance_field_bit(bench, 33);
}

/*
 * The heart busy on every chip: random valves, merges and cells within a
 * Beta's five rows, and a random last cycle, so that every wire output
 * walks every row.
 */
static void
start_wires(bench_t *bench)
{
	router_state_t *state = router_current(bench->machine.net.router);

	set_which_dims(bench, CUBE_ROUTER_WIRES, 18);
	for (uint32_t chip = 0; chip < bench->machine.params.processors / 16;
	    chip++) {
		router_live_t *live = &state->chip[chip].live;

		for (uint32_t d = 0; d < 12; d++) {
			live->dimension[d] =
			    (uint16_t)(array_gen_next(&bench->random) & 0x3ff);
			live->cell_s[d] =
			    (uint8_t)(array_gen_next(&bench->random) & 0x1f);
			live->cell_h[d] =
			    (uint8_t)(array_gen_next(&bench->random) & 0x1f);
		}
		live->bwd_entry = (uint8_t)(array_gen_next(&bench->random) &
		    0x1f);
		live->last_cycle = (uint8_t)(array_gen_next(&bench->random) &
		    0x3f);
	}
}

static void
next_wires(bench_t *bench, cm2_bundle_t *bundle)
{
	*bundle = cube_bundle(bench, ARRAY_OP_LOADB, 0, bench->row,
	    bench->phase == 0 ? 2 : 3);
	bench->phase ^= 1;
	bench->row = (bench->row + 1) % bench->machine.params.memory_bits;
}

/*
 * A busy router on every chip of the engine-test machine's Betas, five
 * rows and four combining rows: router-wires' heart, and random
 * messages, requests, match boxes and combiner state, with a parity
 * command below 8, so every stage of a forward ROUTE has bits to move.
 */
static void
start_route(bench_t *bench)
{
	router_state_t *state = router_current(bench->machine.net.router);
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_PLANE, .field = CM2_ARRAY_PLANE_FLAG6,
	};
	cm2_error_t error;

	start_wires(bench);
	for (uint32_t chip = 0; chip < bench->machine.params.processors / 16;
	    chip++) {
		router_chip_t *router = &state->chip[chip];
		uint64_t draw = array_gen_next(&bench->random);

		router->live.empty_p = (uint8_t)(draw & 0x1f);
		router->live.eject_p = (uint8_t)(draw >> 5 & 0x0f);
		router->live.fwd_msgp = (uint8_t)(draw >> 9 & 0x1f);
		router->live.inject_p = (uint8_t)(draw >> 14 & 0x0f);
		router->live.desperate = (uint8_t)(draw >> 18 & 0x1f);
		router->live.match_box = (uint16_t)(draw >> 23 & 0x3f);
		router->live.fop = (uint8_t)(draw >> 29 & 0x3);
		router->live.matched = (draw >> 31 & 1) != 0;
		router->live.checking = (uint8_t)(draw >> 32 & 0x0f);
		router->live.deliver_p = (uint8_t)(draw >> 36 & 0x0f);
		for (uint32_t k = 0; k < 4; k++)
			router->live.cell_address[k] =
			    (uint8_t)(draw >> (40 + 4 * k) & 0xf);
		router->deferred.rbi = (uint8_t)(draw >> 56 & 0xff);
		router->deferred.heart_out = (uint8_t)(draw >> 8 & 0x1f);
		router->deferred.parity_cmd = (uint8_t)(draw >> 20 & 0x7);
		item.chip = chip;
		if (cm2_array_restore(bench->machine.array, &item,
		    array_gen_next(&bench->random) & 0xffff, &error) != CM2_OK)
			errx(1, "flag 6: %s", error.message);
	}
}

/*
 * A forward ROUTE per bundle: the cycle field steps through 0 to 63, the
 * check and snarf codes are drawn (snarf 4, which stops, excepted) and
 * the buffer word steps through the rows, its half alternating.
 */
static void
next_route(bench_t *bench, cm2_bundle_t *bundle)
{
	uint64_t draw = array_gen_next(&bench->random);
	uint16_t snarf = (uint16_t)(draw & 7);
	uint16_t instr;

	if (snarf == ROUTE_SNARF_RESERVED)
		snarf = ROUTE_SNARF_NONE;
	instr = instr_put(0, INSTR_ROUTE_CYCLE, (uint16_t)(bench->phase % 64));
	instr = instr_put(instr, INSTR_ROUTE_CHECK, (uint16_t)(draw >> 3 & 3));
	instr = instr_put(instr, INSTR_ROUTE_SNARF, snarf);
	*bundle = record_bundle(bench, ARRAY_OP_ROUTE, instr, bench->row, 0);
	bench->phase++;
	bench->row = (bench->row + 1) % bench->machine.params.memory_bits;
	if (bench->row == 0)
		bench->odd = !bench->odd;
}

/* router-route's busy router on every chip, turned backward. */
static void
start_wires_backward(bench_t *bench)
{
	router_state_t *state = router_current(bench->machine.net.router);

	start_route(bench);
	for (uint32_t chip = 0; chip < bench->machine.params.processors / 16;
	    chip++)
		state->chip[chip].live.backward = true;
}

/*
 * router-route's busy router under WDS 19 and WDR 18, with no row
 * delivering: the llsr's LOADA reads the route bus, and its ROUTEs,
 * whose snarf code is 0, latch nothing, so no row ever delivers.
 */
static void
start_llsr(bench_t *bench)
{
	router_state_t *state;

	start_route(bench);
	set_which_dims(bench, CUBE_ROUTER_WIRES, 18);
	state = router_current(bench->machine.net.router);
	for (uint32_t chip = 0; chip < bench->machine.params.processors / 16;
	    chip++)
		state->chip[chip].live.deliver_p = 0;
}

/*
 * router-llsr's router with every combining row of the Betas
 * delivering, which its ROUTEs leave so, so that the ejector's stages
 * fill with the busy combiner's output and each LOADA reads them.
 */
static void
start_llsr_deliver(bench_t *bench)
{
	router_state_t *state;

	start_llsr(bench);
	state = router_current(bench->machine.net.router);
	for (uint32_t chip = 0; chip < bench->machine.params.processors / 16;
	    chip++)
		state->chip[chip].live.deliver_p = 0x0f;
}

/*
 * The llsr: a LOADB under code 2, the even chips sending their wire
 * outputs and the odd chips latching; a LOADA with BSEL, under code 1,
 * which latches nothing; a STORE under code 3, the odd chips sending and
 * the even chips latching, its CUBE field the parity command 0; and a
 * ROUTE of the schedule's next cycle.
 */
static void
next_llsr(bench_t *bench, cm2_bundle_t *bundle)
{
	uint32_t step = bench->phase % 4;
	uint32_t cycle = bench->phase / 4 % 64;

	switch (step) {
	case 0:
		*bundle = cube_bundle(bench, ARRAY_OP_LOADB, 0, bench->row, 2);
		break;
	case 1:
		*bundle = cube_bundle(bench, ARRAY_OP_LOADA,
		    instr_put(0, INSTR_LOADA_BSEL, 1), bench->row, 1);
		break;
	case 2:
		*bundle = cube_bundle(bench, ARRAY_OP_STORE,
		    instr_put(0, INSTR_STORE_FLAGW, FLAG_NONE), bench->row, 3);
		for (uint32_t s = 0; s < bench->machine.params.sections; s++)
			bundle->section[s].fields.we_cntl = 1;
		break;
	default:
		*bundle = record_bundle(bench, ARRAY_OP_ROUTE,
		    instr_put(instr_put(0, INSTR_ROUTE_CYCLE, (uint16_t)cycle),
		    INSTR_ROUTE_CHECK, 3), bench->row, 0);
		bench->row = (bench->row + 1) %
		    bench->machine.params.memory_bits;
		break;
	}
	bench->phase++;
}

/* LOADI of a random word, then RUG-R-C writing it, row after row. */
static void
next_clear(bench_t *bench, cm2_bundle_t *bundle)
{
	uint32_t row = bench->row / 2;
	uint16_t instr;

	if (bench->row % 2 == 0) {
		*bundle = record_bundle(bench, ARRAY_OP_LOADI,
		    (uint16_t)array_gen_next(&bench->random), row, 0);
	} else {
		instr = instr_put(0, INSTR_RUG_RW, 1);
		instr = instr_put(instr, INSTR_RUG_REG, RUG_REG_SINK);
		*bundle = record_bundle(bench, ARRAY_OP_RUG, instr, row, 1);
	}
	bench->row = (bench->row + 1) % (2 * bench->machine.params.memory_bits);
}

/*
 * array-lls in four sections with each section's chip select at its own
 * offset, a chip of its own, and after each add a copy of 16 words in
 * which each section's LOADI carries its own word, so that the records
 * differ, and a STORE writes it.
 */
static void
next_sections(bench_t *bench, cm2_bundle_t *bundle)
{
	const cm2_array_params_t *params = &bench->machine.params;
	uint32_t chips_per_section = params->processors / 16 / params->sections;
	uint32_t copy_phase;

	if (bench->bit < 32) {
		*bundle = lls_bundle(bench, false, 1);
		if (++bench->phase == 3) {
			bench->phase = 0;
			bench->bit++;
		}
	} else {
		copy_phase = bench->phase;
		if (copy_phase % 2 == 0) {
			*bundle = record_bundle(bench, ARRAY_OP_LOADI, 0,
			    params->memory_bits - 16 + copy_phase / 2, 0);
			for (uint32_t s = 0; s < params->sections; s++)
				bundle->section[s].fields.instr = (uint16_t)
				    array_gen_next(&bench->random);
		} else {
			*bundle = record_bundle(bench, ARRAY_OP_STORE,
			    instr_put(0, INSTR_STORE_FLAGW, FLAG_NONE),
			    params->memory_bits - 16 + copy_phase / 2, 1);
		}
		if (++bench->phase == 32) {
			bench->phase = 0;
			bench->bit = 0;
			bench->pair = (bench->pair + 1) % bench->pairs;
		}
	}
	for (uint32_t s = 0; s < params->sections; s++)
		bundle->section[s].chip_select = (uint16_t)(params->first_chip +
		    s * chips_per_section + (bench->pair % chips_per_section));
}

/* SPRINT-OP values, INSTR fields and devices (design-sprint-fpu.md 6.1). */
#define BENCH_SPRINT_OP_LBL	2
#define BENCH_SPRINT_OP_LBH	3
#define BENCH_SPRINT_OP_SOP	1
#define SOP_MB_READ		(1U << 10)
#define SOP_MB_POST_ADD		(1U << 11)
#define SOP_MB_BYPASS		(1U << 13)
#define SOP_MB_TA		(3U << 13)

/* A bundle of one SPRINT word in every section, the chips idle. */
static cm2_bundle_t
sprint_bundle(const bench_t *bench, uint8_t sprint_op, uint16_t instr,
    uint32_t maddr, uint8_t we_cntl)
{
	cm2_bundle_t bundle = record_bundle(bench, ARRAY_OP_NOP, instr, maddr,
	    we_cntl);

	for (uint32_t s = 0; s < bench->machine.params.sections; s++)
		bundle.section[s].fields.sprint_op = sprint_op;
	return (bundle);
}

/*
 * The Paris constant's words (design-sprint-fpu.md 6.13): LBL and LBH
 * load a constant into the bypass, and an SOP stores it at the address,
 * which advances after each store.
 */
static void
next_sprint_constant(bench_t *bench, cm2_bundle_t *bundle)
{
	uint32_t constant = UINT32_C(0x12345678) + bench->row;

	switch (bench->phase) {
	case 0:
		*bundle = sprint_bundle(bench, BENCH_SPRINT_OP_LBL,
		    (uint16_t)constant, 0, 0);
		break;
	case 1:
		*bundle = sprint_bundle(bench, BENCH_SPRINT_OP_LBH,
		    (uint16_t)(constant >> 16), 0, 0);
		break;
	default:
		*bundle = sprint_bundle(bench, BENCH_SPRINT_OP_SOP,
		    SOP_MB_READ | SOP_MB_BYPASS, bench->row, 1);
		bench->row = (bench->row + 1) %
		    bench->machine.params.memory_bits;
		break;
	}
	bench->phase = (bench->phase + 1) % 3;
}

/*
 * A transpose through transposer A (design-sprint-fpu.md 12.3): 32 MB
 * writes with post-add fill its rows from rows a to a + 31, then 32 MB
 * reads with post-add store its columns to rows a + 32 to a + 63; a then
 * advances by 64.
 */
static void
next_sprint_transpose(bench_t *bench, cm2_bundle_t *bundle)
{
	uint32_t row = bench->row + bench->phase;

	if (bench->phase < 32)
		*bundle = sprint_bundle(bench, BENCH_SPRINT_OP_SOP,
		    SOP_MB_TA | SOP_MB_POST_ADD, row, 0);
	else
		*bundle = sprint_bundle(bench, BENCH_SPRINT_OP_SOP,
		    SOP_MB_TA | SOP_MB_POST_ADD | SOP_MB_READ, row, 1);
	if (++bench->phase < 64)
		return;
	bench->phase = 0;
	bench->row = (bench->row + 64) % bench->machine.params.memory_bits;
}

/* --- The SPRINT FPU streams --------------------------------------------- */

/*
 * The streams sprint-fpu-add, sprint-fpu-edges and sprint-fpu-dadd: cm2's
 * own construction, not TMC's code, from the pipelined pattern the 1987
 * manual's PVO macro implements [VAS87 p. 26] and the CM-2's
 * architecture paper tabulates for a multiply [HA88-1 p. 14, Table 3].
 * A batch adds 32 elements per node, one per processor, every processor
 * holding the same operands, in five steps, each a word per row of the
 * transposers it fills or empties, the memory bus and the float bus
 * working in the same words:
 *
 * 1. memory bus: A's rows into a transposer, which turns each
 *    processor's bits into its word; float bus idle;
 * 2. memory bus: B's rows into a second transposer; float bus: A's
 *    words into the FPU's registers;
 * 3. float bus: B's words into the FPU, each added to its A in the same
 *    word, the sum back into the register; memory bus idle;
 * 4. float bus: the sums out of the registers into a transposer;
 * 5. memory bus: that transposer's rows, the sums, into memory.
 *
 * Status captures sit beside the adds' later words. A few words between
 * steps change the FPU's static field or close a run of dynamic words;
 * memory work does not cross them. Each batch works in its own region of
 * memory, the next region after it; the overlap between batches that
 * the paper shows for many virtual processors [HA88-1 p. 17, Table 4]
 * is not built.
 *
 * On a WTL3132 [WTL3132 pp. 9, 16, 22-23; wtl3132-stall] the instruction
 * a dynamic word forms executes when the next word is dynamic, so a run
 * of dynamic words ends with the do-nothing word W32_NOP_DYN, and a
 * static word comes only after it. An fload takes the bus of its own
 * word. In step 3 one dynamic word loads B into R[k] and adds R[k], the
 * old A, to it: under input bypass, mode bit M3, an instruction that
 * loads its A register takes the bus word as A in the same word, as the
 * production mode sets it [wtl3132-init-uc.lisp; manual 6.3]; the sum
 * lands at the end of the word two after the deciding word, and its
 * flags are captured four words after its own. An fstore's word is on
 * the bus two words after its own, where an FB write of transposer C
 * latches it.
 *
 * On a WTL3164 [WTL3164 pp. 18-20, 47] a double crosses the bus as two
 * halves, each load landing at the end of its word, so A's and B's low
 * and high halves take the four transposers. In step 3 B's low half
 * goes to Y, then its high half with the add of R[k] and Y, which
 * reads Y as its own word's load leaves it, the order of Weitek's
 * examples and of CMIS's double add [WTL3164 p. 19; CMIS p. 30]; the
 * low half's word issues the add too, a dummy whose result the second
 * overwrites, as TMC's double operations let their first dynamic do
 * [ARC61 tape 2, cm-optional paris/hardware/fp/wtl3164/f6101/
 * basics.lisp]. The sum lands two words after the second issue and its
 * status code is captured three words after it. Each stored half is on
 * the bus two words after its word, and transposers A and B, emptied in
 * step 2, take the sums' low and high halves.
 */

/* SOP fields beyond those above. */
#define SOP_FB_READ		(1U << 0)
#define SOP_SB_WRITE		(1U << 1)
#define SOP_SB_POST_ADD		(1U << 2)
#define SOP_FB_POST_ADD		(1U << 7)
#define SOP_FB_BYPASS		(1U << 4)
#define SOP_FB_TA		(3U << 4)
#define SOP_FB_TB		(4U << 4)
#define SOP_FB_TC		(5U << 4)
#define SOP_FB_TD		(6U << 4)
#define SOP_MB_TB		(4U << 13)
#define SOP_MB_TC		(5U << 13)
#define SOP_MB_TD		(6U << 13)
#define SOP_CAPTURE		(SOP_SB_WRITE | SOP_SB_POST_ADD)
#define BENCH_SPRINT_OP_NOP	0

/* A transposer's 32 rows, a batch's elements per node. */
#define BATCH_ROWS		32
#define BATCH_WORDS_MAX		512

/*
 * The WTL3132's words: fadd with the C write off, which moves words and
 * writes nothing, and with it on; a dynamic word without a temporary;
 * the do-nothing dynamic word, which names fabs by Badd and adds 0.0.
 */
#define W32_IO_STATIC							\
	((uint32_t)STATIC_F_FADD << STATIC_F_SHIFT | STATIC_CWEN_N)
#define W32_FADD_STATIC	((uint32_t)STATIC_F_FADD << STATIC_F_SHIFT)
#define W32_MISC_STATIC	((uint32_t)STATIC_F_MISC << STATIC_F_SHIFT |	\
			    STATIC_CWEN_N)
#define W32_DYN(aadd, badd, cadd, ioct, abin)				\
	((uint32_t)(aadd) << DYNAMIC_AADD_SHIFT |			\
	    (uint32_t)(badd) << DYNAMIC_BADD_SHIFT |			\
	    (uint32_t)(cadd) << DYNAMIC_CADD_SHIFT |			\
	    (uint32_t)(ioct) << DYNAMIC_IOCT_SHIFT | DYNAMIC_ADST1 |	\
	    DYNAMIC_ADST0 | (uint32_t)(abin))
#define W32_MISC_FABS	4
#define W32_MISC_FMODE	3
#define W32_NOP_DYN	W32_DYN(0, W32_MISC_FABS, 0, IOCT_NOP, ABIN_ZERO)
/*
 * The production mode, 0x5B8: input and output bypass, FPEX enabled and
 * active high, the reserved M7 and M10 set [wtl3132-init-uc.lisp;
 * manual 6.3].
 */
#define W32_MODE_PRODUCTION	0x05b8

/*
 * The WTL3164's words [ARC61 tape 2, cm-optional
 * defs/beta/f6101/wtl3164-spec.sbin4]: the static field's FUNC 8:4 and
 * selects ABIN 3, AAIN 2, MAIN 1, MBIN 0; the dynamic field's AADDR
 * 23:19, EFADDR 18:14, CDADDR 13:9, BADDR 8:4 and XCNT 3:0.
 */
#define W64_STATIC(func, selects)	((uint32_t)(func) << 4 | (selects))
#define W64_DYN(aaddr, efaddr, cdaddr, baddr, xcnt)			\
	((uint32_t)(aaddr) << 19 | (uint32_t)(efaddr) << 14 |		\
	    (uint32_t)(cdaddr) << 9 | (uint32_t)(baddr) << 4 |		\
	    (uint32_t)(xcnt))
#define W64_FUNC_DFADDSUB	12
#define W64_FUNC_MONADIC	31
#define W64_SELECT_AAIN		4
#define W64_SELECT_MAIN		2
#define W64_GROUP_NOP		0
#define W64_GROUP_STATUS_LOAD	3
#define W64_XCNT_NONE		0
#define W64_XCNT_STORE_LOW	1
#define W64_XCNT_STORE_HIGH	2
#define W64_XCNT_Y_LOW		4
#define W64_XCNT_Y_HIGH		8
#define W64_XCNT_LOAD_LOW	9
#define W64_XCNT_LOAD_HIGH	10
/*
 * The MONADIC static whose group-0 code is NOP, and the double add of
 * R[AADDR], AAIN set, and Y, ABIN clear [WTL3164 p. 152].
 */
#define W64_MONADIC_NOP		W64_STATIC(W64_FUNC_MONADIC, 0)
#define W64_DFADD_Y		W64_STATIC(W64_FUNC_DFADDSUB,		\
				    W64_SELECT_AAIN)

/* One word of a batch: its row an offset into the batch's region. */
typedef struct batch_word {
	uint8_t		sprint_op;
	uint16_t	instr;
	uint16_t	row;
	uint8_t		we_cntl;
	bool		ld_stat;
	bool		dynamic;
	uint32_t	fp;
} batch_word_t;

/*
 * A batch and where the stream stands in it: the word it issues next,
 * and the region of memory the batch works in.
 */
typedef struct batch {
	batch_word_t	words[BATCH_WORDS_MAX];
	uint32_t	count;
	uint32_t	region_rows;
	uint32_t	next_word;
	uint32_t	region;
} batch_t;

/* The batch the SPRINT FPU stream of the running workload issues. */
static batch_t fpu_batch;

static void
put_word(batch_t *batch, uint8_t sprint_op, uint16_t instr, uint16_t row,
    uint8_t we_cntl, bool ld_stat, bool dynamic, uint32_t fp)
{
	if (batch->count == BATCH_WORDS_MAX)
		errx(1, "a SPRINT FPU batch holds more than %u words",
		    BATCH_WORDS_MAX);
	batch->words[batch->count++] = (batch_word_t){
		.sprint_op = sprint_op, .instr = instr, .row = row,
		.we_cntl = we_cntl, .ld_stat = ld_stat, .dynamic = dynamic,
		.fp = fp,
	};
}

/* A word with no memory row. */
static void
put_fpu(batch_t *batch, uint8_t sprint_op, uint16_t instr, bool ld_stat,
    bool dynamic, uint32_t fp)
{
	put_word(batch, sprint_op, instr, 0, 0, ld_stat, dynamic, fp);
}

/* A static FPU word, or a dynamic one, with no SPRINT operation. */
static void
put_static(batch_t *batch, uint32_t fp)
{
	put_fpu(batch, BENCH_SPRINT_OP_NOP, 0, true, false, fp);
}

static void
put_dynamic(batch_t *batch, uint32_t fp)
{
	put_fpu(batch, BENCH_SPRINT_OP_NOP, 0, false, true, fp);
}

/* 32 MB writes of a transposer from the rows from first on. */
static void
put_transposer_load(batch_t *batch, uint16_t mb_device, uint16_t first)
{
	for (uint16_t k = 0; k < BATCH_ROWS; k++)
		put_word(batch, BENCH_SPRINT_OP_SOP,
		    (uint16_t)(mb_device | SOP_MB_POST_ADD),
		    (uint16_t)(first + k), 0, false, false, 0);
}

/* 32 MB reads of a transposer into memory, the rows from first on. */
static void
put_transposer_store(batch_t *batch, uint16_t mb_device, uint16_t first)
{
	for (uint16_t k = 0; k < BATCH_ROWS; k++)
		put_word(batch, BENCH_SPRINT_OP_SOP,
		    (uint16_t)(mb_device | SOP_MB_POST_ADD | SOP_MB_READ),
		    (uint16_t)(first + k), 1, false, false, 0);
}

/*
 * A status capture beside the word at index: an SOP gains the capture,
 * a NOP becomes an SOP that captures.
 */
static void
add_capture(batch_t *batch, uint32_t index)
{
	batch_word_t *word;

	if (index >= batch->count)
		errx(1, "a SPRINT FPU batch captures past its %u words",
		    batch->count);
	word = &batch->words[index];
	if (word->sprint_op == BENCH_SPRINT_OP_NOP) {
		word->sprint_op = BENCH_SPRINT_OP_SOP;
		word->instr = 0;
	}
	if (word->sprint_op != BENCH_SPRINT_OP_SOP)
		errx(1, "a SPRINT FPU batch captures beside a word that is "
		    "no SOP");
	word->instr |= SOP_CAPTURE;
}

/*
 * A WTL3132 batch, its region rows 0 to 31 A, 32 to 63 B and 64 to 95
 * the sums; element k's A goes to R[k], and its sum replaces it.
 */
#define W32_A_ROWS	0
#define W32_B_ROWS	BATCH_ROWS
#define W32_SUM_ROWS	(2 * BATCH_ROWS)

static void
build_w32_batch(batch_t *batch)
{
	uint32_t adds;

	bzero(batch, sizeof(*batch));
	batch->region_rows = 3 * BATCH_ROWS;

	/* 1: A's rows into transposer A. */
	put_transposer_load(batch, SOP_MB_TA, W32_A_ROWS);
	put_static(batch, W32_IO_STATIC);

	/* 2: B's rows into transposer B beside A's floads. */
	for (uint16_t k = 0; k < BATCH_ROWS; k++)
		put_word(batch, BENCH_SPRINT_OP_SOP, (uint16_t)(SOP_MB_TB |
		    SOP_MB_POST_ADD | SOP_FB_READ | SOP_FB_TA |
		    SOP_FB_POST_ADD), (uint16_t)(W32_B_ROWS + k), 0, false,
		    true, W32_DYN(0, 0, k, IOCT_FLOAD, ABIN_ZERO));
	put_dynamic(batch, W32_NOP_DYN);
	put_static(batch, W32_FADD_STATIC);

	/* 3: each B loaded into R[k] and added to the A there. */
	adds = batch->count;
	for (uint32_t k = 0; k < BATCH_ROWS; k++)
		put_fpu(batch, BENCH_SPRINT_OP_SOP, (uint16_t)(SOP_FB_READ |
		    SOP_FB_TB | SOP_FB_POST_ADD), false, true, W32_DYN(k, k, k,
		    IOCT_FLOAD, ABIN_B_BUS) | DYNAMIC_ENCN);
	put_dynamic(batch, W32_NOP_DYN);
	put_static(batch, W32_IO_STATIC);

	/* 4: each sum stored, latched into transposer C two words on. */
	for (uint32_t w = 0; w < BATCH_ROWS + 2; w++) {
		uint8_t op = BENCH_SPRINT_OP_NOP;
		uint16_t instr = 0;

		if (w >= 2) {
			op = BENCH_SPRINT_OP_SOP;
			instr = (uint16_t)(SOP_FB_TC | SOP_FB_POST_ADD);
		}
		if (w < BATCH_ROWS)
			put_fpu(batch, op, instr, false, true, W32_DYN(0, 0, w,
			    IOCT_FSTORE, ABIN_ZERO));
		else if (w == BATCH_ROWS)
			put_fpu(batch, op, instr, false, true, W32_NOP_DYN);
		else
			put_fpu(batch, op, instr, false, false, 0);
	}

	/* 5: transposer C's rows, the sums, into memory. */
	put_transposer_store(batch, SOP_MB_TC, W32_SUM_ROWS);

	/* Each add's flags, captured four words after its own. */
	for (uint32_t k = 0; k < BATCH_ROWS; k++)
		add_capture(batch, adds + k + 4);
}

/*
 * A WTL3164 batch, its region rows 0 to 31 A's low halves, 32 to 63 its
 * high halves, 64 to 127 B's the same, 128 to 159 the sums' low halves
 * and 160 to 191 their high halves; element k's A goes to R[k], and its
 * sum replaces it.
 */
#define W64_A_LOW_ROWS		0
#define W64_A_HIGH_ROWS		BATCH_ROWS
#define W64_B_LOW_ROWS		(2 * BATCH_ROWS)
#define W64_B_HIGH_ROWS		(3 * BATCH_ROWS)
#define W64_SUM_LOW_ROWS	(4 * BATCH_ROWS)
#define W64_SUM_HIGH_ROWS	(5 * BATCH_ROWS)

static void
build_w64_batch(batch_t *batch)
{
	uint32_t adds;

	bzero(batch, sizeof(*batch));
	batch->region_rows = 6 * BATCH_ROWS;

	/* 1: A's halves into transposers A and B. */
	put_transposer_load(batch, SOP_MB_TA, W64_A_LOW_ROWS);
	put_transposer_load(batch, SOP_MB_TB, W64_A_HIGH_ROWS);
	put_static(batch, W64_MONADIC_NOP);

	/*
	 * 2: B's 64 rows, word w loading row w, the low halves' into
	 * transposer C and the high halves' into D, beside A's halves, low
	 * then high, into R[k]: word w reads element w / 2's half w % 2.
	 */
	for (uint16_t w = 0; w < 2 * BATCH_ROWS; w++) {
		uint32_t k = w / 2;
		bool high = w % 2 != 0;
		uint16_t mb = w < BATCH_ROWS ? SOP_MB_TC : SOP_MB_TD;
		uint16_t fb = high ? SOP_FB_TB : SOP_FB_TA;

		put_word(batch, BENCH_SPRINT_OP_SOP, (uint16_t)(mb |
		    SOP_MB_POST_ADD | SOP_FB_READ | fb | SOP_FB_POST_ADD),
		    (uint16_t)(W64_B_LOW_ROWS + w), 0, false, true,
		    W64_DYN(0, k, 0, W64_GROUP_NOP, high ? W64_XCNT_LOAD_HIGH :
		    W64_XCNT_LOAD_LOW));
	}
	put_static(batch, W64_DFADD_Y);

	/*
	 * 3: B's low half into Y with the dummy issue, then its high half
	 * into Y with the add of R[k] and Y into R[k].
	 */
	adds = batch->count;
	for (uint32_t k = 0; k < BATCH_ROWS; k++) {
		put_fpu(batch, BENCH_SPRINT_OP_SOP, (uint16_t)(SOP_FB_READ |
		    SOP_FB_TC | SOP_FB_POST_ADD), false, true, W64_DYN(k, 0, k,
		    0, W64_XCNT_Y_LOW));
		put_fpu(batch, BENCH_SPRINT_OP_SOP, (uint16_t)(SOP_FB_READ |
		    SOP_FB_TD | SOP_FB_POST_ADD), false, true, W64_DYN(k, 0, k,
		    0, W64_XCNT_Y_HIGH));
	}
	put_static(batch, W64_MONADIC_NOP);

	/*
	 * 4: each sum's halves stored, low then high, each latched two
	 * words on into transposer A or B.
	 */
	for (uint32_t w = 0; w < 2 * BATCH_ROWS + 2; w++) {
		bool store = w < 2 * BATCH_ROWS, latch = w >= 2;
		bool high = w % 2 != 0;	/* the half stored, and latched */
		uint8_t op = BENCH_SPRINT_OP_NOP;
		uint16_t instr = 0;
		uint32_t fp = 0;

		if (latch) {
			op = BENCH_SPRINT_OP_SOP;
			instr = (uint16_t)((high ? SOP_FB_TB : SOP_FB_TA) |
			    SOP_FB_POST_ADD);
		}
		if (store)
			fp = W64_DYN(0, w / 2, 0, W64_GROUP_NOP, high ?
			    W64_XCNT_STORE_HIGH : W64_XCNT_STORE_LOW);
		put_fpu(batch, op, instr, false, store, fp);
	}

	/* 5: transposers A and B, the sums' halves, into memory. */
	put_transposer_store(batch, SOP_MB_TA, W64_SUM_LOW_ROWS);
	put_transposer_store(batch, SOP_MB_TB, W64_SUM_HIGH_ROWS);

	/* Each add's status code, captured three words after its issue. */
	for (uint32_t k = 0; k < BATCH_ROWS; k++)
		add_capture(batch, adds + 2 * k + 1 + 3);
}

/* A bundle of one batch word in every section, the FPU fields beside. */
static cm2_bundle_t
batch_bundle(const bench_t *bench, const batch_word_t *word, uint32_t base)
{
	cm2_bundle_t bundle = sprint_bundle(bench, word->sprint_op,
	    word->instr, base + word->row, word->we_cntl);

	for (uint32_t s = 0; s < bench->machine.params.sections; s++) {
		cm2_cycle_fields_t *fields = &bundle.section[s].fields;

		fields->fp_ld_stat = word->ld_stat;
		fields->fp_dynamic = word->dynamic;
		fields->fp_instr = word->fp & 0xffffff;
	}
	return (bundle);
}

/* The batch's words, region after region. */
static void
next_sprint_fpu(bench_t *bench, cm2_bundle_t *bundle)
{
	uint32_t regions = bench->machine.params.memory_bits /
	    fpu_batch.region_rows;

	*bundle = batch_bundle(bench, &fpu_batch.words[fpu_batch.next_word],
	    fpu_batch.region * fpu_batch.region_rows);
	fpu_batch.next_word++;
	if (fpu_batch.next_word < fpu_batch.count)
		return;
	fpu_batch.next_word = 0;
	fpu_batch.region = (fpu_batch.region + 1) % regions;
}

/* Issue one word outside a batch: the FPUs' set-up. */
static void
issue_fpu_word(bench_t *bench, uint8_t sprint_op, uint16_t instr,
    bool ld_stat, bool dynamic, uint32_t fp)
{
	batch_word_t word = {
		.sprint_op = sprint_op, .instr = instr, .ld_stat = ld_stat,
		.dynamic = dynamic, .fp = fp,
	};
	cm2_bundle_t bundle = batch_bundle(bench, &word, 0);

	issue(bench, &bundle);
}

/* Load the bypass with a word, by LBL and LBH. */
static void
issue_bypass(bench_t *bench, uint32_t value)
{
	issue_fpu_word(bench, BENCH_SPRINT_OP_LBL, (uint16_t)value, false,
	    false, 0);
	issue_fpu_word(bench, BENCH_SPRINT_OP_LBH, (uint16_t)(value >> 16),
	    false, false, 0);
}

/*
 * Every region's operand rows: row j of an operand's 32 holds bit j of
 * its word in every processor, so the transposer gives every processor
 * the word. The operands' rows are the region's first, in order.
 */
static void
fill_operands(bench_t *bench, const uint32_t *operands, uint32_t count)
{
	uint32_t regions = bench->machine.params.memory_bits /
	    fpu_batch.region_rows;

	for (uint32_t r = 0; r < regions; r++) {
		for (uint32_t o = 0; o < count; o++) {
			for (uint32_t j = 0; j < BATCH_ROWS; j++)
				write_row(bench, r * fpu_batch.region_rows +
				    o * BATCH_ROWS + j,
				    (operands[o] >> j & 1) != 0 ? 0xffff : 0);
		}
	}
}

/* Run the first batch untimed; the timed stream starts it again. */
static cm2_array_view_t
run_first_batch(bench_t *bench, const char *what)
{
	cm2_bundle_t bundle;

	for (uint32_t w = 0; w < fpu_batch.count; w++) {
		next_sprint_fpu(bench, &bundle);
		issue(bench, &bundle);
	}
	fpu_batch.next_word = 0;
	fpu_batch.region = 0;
	return (observe_all(bench, what));
}

/*
 * The first batch's 32 rows from first on must hold word in every
 * processor: row j each chip's 16 bits of bit j, all ones or all zeros.
 */
static void
check_word_rows(bench_t *bench, const cm2_array_view_t *view,
    uint32_t first, uint32_t word, const char *what)
{
	uint32_t chips = bench->machine.params.processors / 16;

	for (uint32_t j = 0; j < BATCH_ROWS; j++) {
		uint64_t expected = (word >> j & 1) != 0 ? 0xffff : 0;

		for (uint32_t chip = 0; chip < chips; chip++) {
			cm2_array_item_t item = {
				.kind = CM2_ARRAY_ITEM_MEMORY,
				.field = CM2_ARRAY_MEMORY_DATA,
				.chip = chip,
				.row = first + j,
			};
			uint64_t stored = read_element(view, item, what);

			if (stored != expected)
				errx(1, "%s: the first batch stored 0x%04"
				    PRIx64 " in chip %u at row %u, where the "
				    "word 0x%08x gives 0x%04" PRIx64, what,
				    stored, chip, first + j, word, expected);
		}
	}
}

/*
 * A WTL3132 stream of a + b: the production mode, then one batch, whose
 * sums' rows must hold the reference wrapper's sum in every processor.
 * The add takes B, the bus word under input bypass, on the A bus and A,
 * from the register, as ABin.
 */
static void
start_w32_stream(bench_t *bench, uint32_t a, uint32_t b, const char *what)
{
	uint32_t operands[2] = { a, b };
	w32_operands_t in = { .a = b, .m = a, .b = a };
	w32_outcome_t out;
	cm2_array_view_t view;

	build_w32_batch(&fpu_batch);
	fill_operands(bench, operands, 2);
	issue_fpu_word(bench, BENCH_SPRINT_OP_NOP, 0, true, false,
	    W32_MISC_STATIC);
	issue_fpu_word(bench, BENCH_SPRINT_OP_NOP, 0, false, true,
	    W32_DYN(W32_MODE_PRODUCTION & 31, W32_MISC_FMODE,
	    (W32_MODE_PRODUCTION >> 5) & 31, IOCT_NOP,
	    (W32_MODE_PRODUCTION >> 10) & 7));
	issue_fpu_word(bench, BENCH_SPRINT_OP_NOP, 0, false, true,
	    W32_NOP_DYN);
	w32_arith(W32_FADD, &in, &out);
	view = run_first_batch(bench, what);
	check_word_rows(bench, &view, W32_SUM_ROWS, out.value, what);
}

/* 1.0 + 2.0, normal operands the FPU fast path takes. */
static void
start_sprint_fpu_add(bench_t *bench)
{
	start_w32_stream(bench, UINT32_C(0x3f800000), UINT32_C(0x40000000),
	    "sprint-fpu-add");
}

/*
 * A, 0x7FC00001, with exponent field 255, which takes every lane outside
 * the fast path's domain to the wrapper, and B, 0xFF400000, -1.5 x 2^127
 * with exponent field 254: the WTL3132 takes A as neither a NaN nor an
 * infinity but as 2^128 [WTL3132 pp. 14, 43; the inference
 * wtl3132-special-operands], and 2^128 less 1.5 x 2^127 is 2^126,
 * 0x7E800000, which no sum row left zero, or holding B as its fload
 * left the register had the add not landed, can match.
 */
static void
start_sprint_fpu_edges(bench_t *bench)
{
	start_w32_stream(bench, UINT32_C(0x7fc00001), UINT32_C(0xff400000),
	    "sprint-fpu-edges");
}

/*
 * A WTL3164 stream of 1.0 + (2.0 + 2^-51 0x12345678), whose exact sum is
 * 0x4008000012345678: cold boot's three status loads [wtl3164-init-uc.lisp;
 * manual 6.3], SR1 bypass and I/O mode 8, SR0 FAST mode and round to
 * nearest, SR2 its traps, each a MONADIC static naming the register and
 * a STATUS-LOAD from the bypass's bits 31:24; then one batch, whose sum
 * rows must hold each half in every processor.
 */
static void
start_sprint_fpu_dadd(bench_t *bench)
{
	static const struct {
		uint32_t	selects;	/* the MONADIC static's */
		uint8_t		byte;
	} status_loads[] = {
		{ W64_SELECT_MAIN, 0x48 },	/* SR1 */
		{ 0, 0x01 },			/* SR0 */
		{ W64_SELECT_AAIN, 0x28 },	/* SR2 */
	};
	/* A's low and high halves, then B's. */
	static const uint32_t operands[4] = {
		0, UINT32_C(0x3ff00000), UINT32_C(0x12345678),
		UINT32_C(0x40000000)
	};
	const char *what = "sprint-fpu-dadd";
	cm2_array_view_t view;

	build_w64_batch(&fpu_batch);
	fill_operands(bench, operands, 4);
	for (size_t i = 0; i < CM2_NITEMS(status_loads); i++) {
		issue_bypass(bench, (uint32_t)status_loads[i].byte << 24);
		issue_fpu_word(bench, BENCH_SPRINT_OP_NOP, 0, true, false,
		    W64_STATIC(W64_FUNC_MONADIC, status_loads[i].selects));
		issue_fpu_word(bench, BENCH_SPRINT_OP_SOP, SOP_FB_READ |
		    SOP_FB_BYPASS, false, true, W64_DYN(0, 0, 0,
		    W64_GROUP_STATUS_LOAD, W64_XCNT_NONE));
	}
	view = run_first_batch(bench, what);
	check_word_rows(bench, &view, W64_SUM_LOW_ROWS, UINT32_C(0x12345678),
	    what);
	check_word_rows(bench, &view, W64_SUM_HIGH_ROWS, UINT32_C(0x40080000),
	    what);
}

#define TIMING_MIX_RECORDS	4096
#define TIMING_CLOCK_HZ		7000000u
/* One modeled second: four ticks per period of the 7 MHz CM clock. */
#define TIMING_SECOND_TICKS	(UINT64_C(4) * TIMING_CLOCK_HZ)

/* Where timed results go, so the compiler keeps the work that made them. */
static volatile uint64_t timing_sink;

/*
 * The mix of timing-slot, one record per section per slot: 4-tick words
 * most often, as in the microcode [IMP p. 19], every other defined code
 * too, one word in 8 forbidding refresh, one in 16 synchronized and one
 * in 8 opening a DRAM row.
 */
static void
make_timing_mix(cm2_timing_record_t
    mix[TIMING_MIX_RECORDS][CM2_ARRAY_MAX_SECTIONS])
{
	static const uint8_t codes[] = {
		0, 0, 0, 0, 0, 0, 4, 5, 7, 7, 8, 10, 12, 13, 14, 15,
	};
	array_gen_random_t random;

	array_gen_seed(&random, 7);
	for (uint32_t i = 0; i < TIMING_MIX_RECORDS; i++) {
		for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
			cm2_timing_record_t *record = &mix[i][s];

			record->clk_cntl = codes[array_gen_below(&random,
			    CM2_NITEMS(codes))];
			record->ref_cntl = array_gen_one_in(&random, 8);
			record->sync_cntl = array_gen_one_in(&random, 16);
			record->new_page = array_gen_one_in(&random, 8);
		}
	}
}

static bool
start_timing(const char *name, uint32_t sections, cm2_timing_state_t *state,
    const cm2_timing_profile_t **profile)
{
	cm2_error_t error;

	if (cm2_timing_init(state, CM2_COST_MODEL_VERSION, TIMING_CLOCK_HZ,
	    sections, profile, &error) != CM2_OK) {
		warnx("%s: %s", name, error.message);
		return (false);
	}
	return (true);
}

/*
 * cm2_timing_slot() over the mix, in one section and in four: the slot
 * count is calibrated on a short run to take about a quarter second.
 */
static bool
run_timing_slot(const char *name, uint32_t runs)
{
	static cm2_timing_record_t mix[TIMING_MIX_RECORDS]
	    [CM2_ARRAY_MAX_SECTIONS];
	static const uint32_t section_counts[] = { 1, 4 };
	const cm2_timing_profile_t *profile;
	cm2_timing_state_t state;
	cm2_timing_slot_t slot;
	uint64_t times[RUNS_MAX];

	make_timing_mix(mix);
	printf("# %-14s %4s %12s %12s\n", "workload", "sec", "slots",
	    "ns/slot");
	for (size_t c = 0; c < CM2_NITEMS(section_counts); c++) {
		uint32_t sections = section_counts[c];
		uint8_t clocked = (uint8_t)((1u << sections) - 1);
		uint64_t slots = 1u << 20, start, spent;

		if (!start_timing(name, sections, &state, &profile))
			return (false);
		start = cm2_host_monotonic_ns();
		for (uint64_t i = 0; i < slots; i++)
			cm2_timing_slot(profile, &state, clocked,
			    mix[i % TIMING_MIX_RECORDS], &slot);
		spent = cm2_host_monotonic_ns() - start;
		if (spent > 0)
			slots = slots * RUN_TARGET_NS / spent;

		for (uint32_t r = 0; r < runs; r++) {
			start = cm2_host_monotonic_ns();
			for (uint64_t i = 0; i < slots; i++)
				cm2_timing_slot(profile, &state, clocked,
				    mix[i % TIMING_MIX_RECORDS], &slot);
			times[r] = cm2_host_monotonic_ns() - start;
		}
		timing_sink = state.next_start_tick;
		qsort(times, runs, sizeof(times[0]), compare_u64);
		printf("%-16s %4u %12" PRIu64 " %12.2f\n", name, sections,
		    slots, (double)times[runs / 2] / (double)slots);
	}
	return (true);
}

/*
 * One modeled second of the blinking display's wait, by the period
 * advance and, as the baseline, by stepping each slot. Both must end in
 * the same state; the time is reported per refresh request passed.
 */
_Static_assert(_Alignof(cm2_timing_record_t) == 1,
    "cm2_timing_record_t has byte members only");

static bool
run_timing_period(const char *name, uint32_t runs)
{
	cm2_timing_record_t period[3][CM2_ARRAY_MAX_SECTIONS];
	uint64_t advance_times[RUNS_MAX], step_times[RUNS_MAX];
	cm2_timing_state_t initial, advanced, stepped;
	const cm2_timing_profile_t *profile;
	cm2_timing_events_t events;
	cm2_timing_slot_t slot;
	uint64_t requests = 0;

	if (!start_timing(name, 1, &initial, &profile))
		return (false);
	bzero(period, sizeof(period));
	period[0][0].sync_cntl = true;
	period[1][0].sync_cntl = true;
	initial.pending[0] = period[2][0];

	for (uint32_t r = 0; r < runs; r++) {
		uint64_t start, applied;

		advanced = initial;
		start = cm2_host_monotonic_ns();
		applied = cm2_timing_advance_periods(profile, TIMING_CLOCK_HZ,
		    &advanced, 1, period, 3, UINT64_MAX, TIMING_SECOND_TICKS,
		    &events);
		advance_times[r] = cm2_host_monotonic_ns() - start;
		requests = events.refreshes;

		stepped = initial;
		start = cm2_host_monotonic_ns();
		for (uint64_t i = 0; i < applied; i++) {
			for (uint32_t j = 0; j < 3; j++)
				cm2_timing_slot(profile, &stepped, 1,
				    period[j], &slot);
		}
		step_times[r] = cm2_host_monotonic_ns() - start;
		if (cm2_timing_state_differs(&stepped, &advanced, NULL,
		    CM2_SCHEMA_COMPARED, NULL)) {
			warnx("%s: the period advance and stepping differ",
			    name);
			return (false);
		}
		timing_sink = applied;
	}
	if (requests == 0) {
		warnx("%s: no refresh request passed", name);
		return (false);
	}
	qsort(advance_times, runs, sizeof(advance_times[0]), compare_u64);
	qsort(step_times, runs, sizeof(step_times[0]), compare_u64);
	printf("# %-14s %-10s %12s %12s %10s\n", "workload", "path",
	    "requests", "ns/request", "ms");
	printf("%-16s %-10s %12" PRIu64 " %12.2f %10.3f\n", name, "advance",
	    requests, (double)advance_times[runs / 2] / (double)requests,
	    (double)advance_times[runs / 2] / 1e6);
	printf("%-16s %-10s %12" PRIu64 " %12.2f %10.3f\n", name, "stepping",
	    requests, (double)step_times[runs / 2] / (double)requests,
	    (double)step_times[runs / 2] / 1e6);
	return (true);
}

/*
 * The sequencer's workloads (design-sequencer.md 12). Each runs on a
 * machine built here with the parts of tests/data/cm2-8k.conf, a CM-2
 * with no FPU, in the partition seq_machine names (seq_partition()),
 * booted from the user's image (-i) by cm2_machine_boot() and run a
 * millisecond into its dispatch wait. The streams keep the sequencers
 * busy in one way each:
 *
 *   dispatch-wait   nothing more: the dispatch cycle waits for input
 *   copy-loop       host trap 6 enters IF-TO-OF-FOREVER, and between
 *                   runs the host pops what came back and pushes 256
 *                   words when the input FIFO is empty
 *   memory-clear    CLEAR-CM-MEMORY of MEMORY_CLEAR_WORDS words from
 *                   address 0, issued by its name in the symbol file
 *                   (-s) whenever the previous one has answered: its
 *                   word count, then the start address, and its answer
 *                   one word, the end address (manual appendix E)
 *   random          seq-step only, without the user's files: random
 *                   defined words at the store's first RANDOM_WORDS
 *                   addresses, executed by one core of 8,192
 *                   processors built for the stream, whatever -g
 */

/*
 * The booted machine's processors as the full-system configurations give
 * them (tools/frontend/conf/cm2-8k.conf, cm2-32k.conf and cm2-64k.conf):
 * 8,192 on a sequencer alone, and a whole section of 16,384 on each
 * sequencer of a gang. Then the time a boot is given to settle.
 */
#define SEQ_PROCESSORS_ALONE	8192
#define SEQ_PROCESSORS_PER_GANG_SEQUENCER 16384
#define SEQ_SETTLE_NS		UINT64_C(1000000)
/* Modeled time between the host's turns in a timed slot run. */
#define SEQ_CHUNK_NS		UINT64_C(100000)
/*
 * How long a memory-clear run waits for an answer: about fifteen times
 * one clear, which answers in about 4,540 slots, under a modeled
 * millisecond, on one sequencer and on a gang alike.
 */
#define SEQ_ANSWER_LIMIT_NS	UINT64_C(10000000)
/* The slot inputs seq-step records of each stream. */
#define SEQ_STEP_INPUTS		4096
/* The random stream's words, and how often a stopped core restarts. */
#define RANDOM_WORDS		256
/* A rev-4 board's scratch RAM [IMP p. 21]. */
#define SEQ_SCRATCH_WORDS	16384
/* The random stream's core: one section of 2^9 chips, for the tags. */
#define SEQ_SECTION_SHIFT	9
/* Words the copy loop is fed at a time: fewer than the FIFO's 512. */
#define COPY_WORDS		256
/*
 * Words one CLEAR-CM-MEMORY clears: few enough that one answers in under
 * a modeled millisecond.
 */
#define MEMORY_CLEAR_WORDS	1024
/* fe-idle-blink: ten modeled seconds in yields of a millisecond. */
#define IDLE_SECONDS_NS		UINT64_C(10000000000)
#define IDLE_YIELD_NS		UINT64_C(1000000)

/* FEBI unit 0's registers the streams use (manual 10.2). */
#define FEBI_UCSR0_OFFSET	UINT32_C(0x1800)
#define FEBI_UCFIFO_OFFSET	UINT32_C(0x4000)
/*
 * The loader's trap routine (manual 10.3): UCSR0 with RESET ERROR and
 * the masks, then RUN and the masks with trap number 6 in bits 12:10.
 */
#define UCSR0_TRAP_HALT		UINT32_C(0x1c4)
#define UCSR0_TRAP_6		(UINT32_C(6) << 10 | UINT32_C(0x1c1))

typedef enum seq_stream {
	SEQ_STREAM_DISPATCH_WAIT,
	SEQ_STREAM_COPY_LOOP,
	SEQ_STREAM_MEMORY_CLEAR,
	SEQ_STREAM_RANDOM,
	SEQ_STREAM_COUNT
} seq_stream_t;

static const char *const seq_stream_names[SEQ_STREAM_COUNT] = {
	[SEQ_STREAM_DISPATCH_WAIT] = "dispatch-wait",
	[SEQ_STREAM_COPY_LOOP] = "copy-loop",
	[SEQ_STREAM_MEMORY_CLEAR] = "memory-clear",
	[SEQ_STREAM_RANDOM] = "random",
};

/* A booted machine running one stream. */
typedef struct seq_bench {
	cm2_machine_t	*m;
	seq_stream_t	 stream;
	uint32_t	 next_word;	/* copy-loop: the next word pushed */
	bool		 clearing;	/* memory-clear: an answer is due */
	uint64_t	 answers;	/* memory-clear: the answers popped */
} seq_bench_t;

/* What measure_slot_runs() measured of one stream under one set. */
typedef struct slot_runs {
	uint64_t	slots;		/* slots per run, stepped or skipped */
	double		ns_per_slot;	/* the median run's */
	double		bundles_per_drain;
	double		drains_per_100_slots;
} slot_runs_t;

/* What one executing core's slot read: seq_compute()'s inputs. */
typedef struct step_input {
	seq_environment_t	environment;
	seq_samples_t		samples;
	uint16_t		address;
	uint8_t			core;
	bool			own_idle;
} step_input_t;

/* The inputs recorded so far, and the environment of the next slot. */
typedef struct step_recording {
	step_input_t		*inputs;
	size_t			 count;
	const seq_t		*seq;
	seq_environment_t	 environment;
} step_recording_t;

/* Whether the stream runs on a booted machine, as the slot workloads need. */
static bool
seq_stream_on_machine(seq_stream_t stream)
{
	return (stream != SEQ_STREAM_RANDOM);
}

/*
 * Whether the stream can run with the files given: the random stream
 * needs none, every other the image, and memory-clear the symbol file
 * too.
 */
static bool
seq_stream_available(seq_stream_t stream)
{
	switch (stream) {
	case SEQ_STREAM_RANDOM:
		return (true);
	case SEQ_STREAM_MEMORY_CLEAR:
		return (seq_files.image_path != NULL &&
		    seq_files.symbols != NULL);
	case SEQ_STREAM_DISPATCH_WAIT:
	case SEQ_STREAM_COPY_LOOP:
		return (seq_files.image_path != NULL);
	case SEQ_STREAM_COUNT:
		break;
	}
	return (false);
}

/* Read and parse the symbol file of -s; exits on failure. */
static void
load_seq_symbols(void)
{
	cm2_input_request_t request = {
		.role = CM2_INPUT_SYMBOL_FILE,
		.max_bytes = CM2_SYMBOLS_MAX_BYTES,
		.fastpaths = cm2_fastpath_set_default(),
	};
	cm2_error_t error, warning;
	cm2_input_t input;

	if (seq_files.symbols_path == NULL)
		return;
	cm2_error_clear(&error);
	if (cm2_input_load(seq_files.symbols_path, &request, &input,
	    &error) != CM2_OK)
		errx(1, "-s: %s", error.message);
	if (cm2_input_unknown_warning(&input.identity, &warning))
		warnx("-s: warning: %s", warning.message);
	if (cm2_symbols_parse(input.bytes, input.identity.size,
	    &seq_files.symbols, &error) != CM2_OK)
		errx(1, "-s: %s", error.message);
	cm2_input_free(&input);
}

/*
 * The partition of a booted machine of sequencers, 1 to 4: that of the
 * full-system configuration with as many, and for 3, which none has, a
 * size cm2_partition_valid() refuses.
 */
static cm2_partition_t
seq_partition(uint32_t sequencers)
{
	cm2_partition_t partition = { .processors = SEQ_PROCESSORS_ALONE,
	    .sequencers = sequencers };

	if (sequencers > 1)
		partition.processors = sequencers *
		    SEQ_PROCESSORS_PER_GANG_SEQUENCER;
	return (partition);
}

/* The booted machine: seq_machine's partition with no FPU. */
static void
seq_machine_config(cm2_config_t *config)
{
	bzero(config, sizeof(*config));
	config->model = CM2_MODEL_CM2;
	config->clock_hz = TIMING_CLOCK_HZ;
	config->processors = seq_machine.processors;
	config->sequencers = seq_machine.sequencers;
	config->memory_bits = 65536;
	config->chip = CM2_CHIP_BETA;
	config->sprint = CM2_SPRINT_VERSION_1;
	config->fpu = CM2_FPU_NONE;
	config->io.framebuffer = false;	/* io none */
	config->microcontroller = CM2_MICROCONTROLLER_REV_4;
	config->nexus = CM2_NEXUS_REV_3;
	config->febi = CM2_FEBI_SUN_VME_REV_2;
	config->febi_units = 1;
	config->febi_vme_base = 8388608;	/* the SunOS driver's */
	config->febi_vme_am = 61;
}

/* The booted machine's line in a sequencer workload's header. */
static void
print_seq_machine(const char *name)
{
	printf("# %s: booted machine of %u processors on %u sequencer%s\n",
	    name, (unsigned int)seq_machine.processors,
	    (unsigned int)seq_machine.sequencers,
	    seq_machine.sequencers == 1 ? "" : "s");
}

static cm2_status_t
seq_machine_create(cm2_fastpath_set_t fastpaths, cm2_machine_t **m,
    cm2_error_t *error)
{
	cm2_machine_params_t params;
	cm2_config_t config;

	seq_machine_config(&config);
	bzero(&params, sizeof(params));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		params.limits.limit[r] = CM2_BUDGET_UNLIMITED;
	params.fastpaths = fastpaths;
	return (cm2_machine_create(&config, &params, m, error));
}

/*
 * The default set without either skipping fast path, under which every
 * slot is stepped: without seq-idle-skip alone, seq-active-skip would
 * take the idle waits as active summaries.
 */
static cm2_fastpath_set_t
seq_stepping_set(void)
{
	return (cm2_fastpath_set_without(cm2_fastpath_set_without(
	    cm2_fastpath_set_default(), CM2_FASTPATH_SEQ_IDLE_SKIP),
	    CM2_FASTPATH_SEQ_ACTIVE_SKIP));
}

/* One register access of unit 0 that must complete with FE_OK. */
static bool
seq_access(seq_bench_t *bench, bool write, uint32_t offset, uint32_t value,
    uint32_t *read_value)
{
	cm2_machine_reply_t reply;
	cm2_error_t error;
	cm2_status_t status;

	if (write)
		status = cm2_machine_write(bench->m, 0, offset, value, &reply,
		    &error);
	else
		status = cm2_machine_read(bench->m, 0, offset, &reply,
		    &error);
	if (status != CM2_OK) {
		warnx("%s: %s", seq_stream_names[bench->stream],
		    error.message);
		return (false);
	}
	if (reply.run != CM2_MACHINE_REACHED ||
	    reply.bus != CM2_MACHINE_BUS_OK) {
		warnx("%s: an access to 0x%04x ended with bus %u, run %d",
		    seq_stream_names[bench->stream], offset, reply.bus,
		    (int)reply.run);
		return (false);
	}
	if (read_value != NULL)
		*read_value = reply.value;
	return (true);
}

static uint64_t
seq_count(seq_bench_t *bench, const char *name)
{
	uint64_t value = 0;

	(void)cm2_machine_seq_read(bench->m, 0, name, 0, &value, NULL);
	return (value);
}

/*
 * The host's turn between runs: pop what the stream answered and give
 * it more work, so the next run is busy the way the stream describes.
 */
static bool
seq_feed(seq_bench_t *bench)
{
	const uint32_t clear[] = { MEMORY_CLEAR_WORDS, 0 };
	cm2_machine_reply_t reply;
	cm2_error_t error;
	uint32_t word;
	size_t pushed;
	bool dropped;

	switch (bench->stream) {
	case SEQ_STREAM_COPY_LOOP:
		while (seq_count(bench, "ofifo-count") > 0) {
			if (!seq_access(bench, false, FEBI_UCFIFO_OFFSET, 0,
			    &word))
				return (false);
		}
		if (seq_count(bench, "ififo-count") > 0)
			return (true);
		for (uint32_t i = 0; i < COPY_WORDS; i++) {
			if (!seq_access(bench, true, FEBI_UCFIFO_OFFSET,
			    0x9e3779b9u * ++bench->next_word, NULL))
				return (false);
		}
		return (true);
	case SEQ_STREAM_MEMORY_CLEAR:
		if (bench->clearing) {
			if (seq_count(bench, "ofifo-count") == 0)
				return (true);
			if (!seq_access(bench, false, FEBI_UCFIFO_OFFSET, 0,
			    &word))
				return (false);
			if (word != MEMORY_CLEAR_WORDS) {
				warnx("memory-clear: CLEAR-CM-MEMORY answered "
				    "0x%08x, expected the end address 0x%08x",
				    word, MEMORY_CLEAR_WORDS);
				return (false);
			}
			bench->answers++;
		}
		cm2_error_clear(&error);
		if (cm2_machine_issue(bench->m, 0, seq_files.symbols,
		    "CLEAR-CM-MEMORY", clear, CM2_NITEMS(clear), &pushed,
		    &dropped, &reply, &error) != CM2_OK ||
		    pushed != CM2_NITEMS(clear)) {
			warnx("memory-clear: CLEAR-CM-MEMORY was not "
			    "delivered: %s", error.message);
			return (false);
		}
		bench->clearing = true;
		return (true);
	case SEQ_STREAM_DISPATCH_WAIT:
	case SEQ_STREAM_RANDOM:
	case SEQ_STREAM_COUNT:
		break;
	}
	return (true);
}

/*
 * The first boot's warning log, on standard error: every boot of the
 * run loads the same image on the same configuration, so the first
 * says what each would.
 */
static void
print_boot_warnings(const cm2_machine_t *m)
{
	static bool printed;
	cm2_machine_warning_t warning;
	uint64_t count = cm2_machine_warning_count(m);

	if (printed)
		return;
	printed = true;
	for (uint32_t i = 0; i < count && i < CM2_MACHINE_WARNINGS_MAX; i++) {
		if (cm2_machine_warning(m, i, &warning, NULL) == CM2_OK)
			warnx("-i: warning: %s", warning.text);
	}
	if (count > CM2_MACHINE_WARNINGS_MAX)
		warnx("-i: %" PRIu64 " more warnings",
		    count - CM2_MACHINE_WARNINGS_MAX);
}

/*
 * Build the machine under fastpaths, boot it from -i, let it settle into
 * the dispatch wait and start the stream.
 */
static bool
seq_bench_open(seq_bench_t *bench, seq_stream_t stream,
    cm2_fastpath_set_t fastpaths)
{
	cm2_boot_options_t options = { .image_path = seq_files.image_path };
	cm2_seq_identity_t identity;
	cm2_machine_run_t run;
	cm2_error_t error;

	bzero(bench, sizeof(*bench));
	bench->stream = stream;
	cm2_error_clear(&error);
	if (seq_machine_create(fastpaths, &bench->m, &error) != CM2_OK) {
		warnx("%s: %s", seq_stream_names[stream], error.message);
		return (false);
	}
	if (cm2_machine_boot(bench->m, &options, &identity, &error) !=
	    CM2_OK ||
	    cm2_machine_run(bench->m, SEQ_SETTLE_NS, &run, &error) != CM2_OK) {
		warnx("%s: the boot failed: %s", seq_stream_names[stream],
		    error.message);
		cm2_machine_destroy(bench->m);
		return (false);
	}
	if (run != CM2_MACHINE_REACHED) {
		warnx("%s: the booted machine stopped",
		    seq_stream_names[stream]);
		cm2_machine_destroy(bench->m);
		return (false);
	}
	print_boot_warnings(bench->m);
	if (stream == SEQ_STREAM_COPY_LOOP &&
	    (!seq_access(bench, true, FEBI_UCSR0_OFFSET, UCSR0_TRAP_HALT,
	    NULL) ||
	    !seq_access(bench, true, FEBI_UCSR0_OFFSET, UCSR0_TRAP_6, NULL))) {
		cm2_machine_destroy(bench->m);
		return (false);
	}
	return (true);
}

/*
 * Run the stream for at least RUN_TARGET_NS of host time, in chunks of
 * SEQ_CHUNK_NS of modeled time with the host's turn between them, which
 * is not timed. A memory-clear run goes on past that until a clear has
 * answered: the host's turn after each chunk, the last included, counts
 * an answer that arrived in it. A memory-clear run that waits
 * SEQ_ANSWER_LIMIT_NS of modeled time for its first answer has not run
 * its stream and fails, with a warning. *slots counts the slots, stepped
 * or skipped.
 */
static bool
seq_timed_run(seq_bench_t *bench, uint64_t *spent, uint64_t *slots)
{
	const char *stream = seq_stream_names[bench->stream];
	uint64_t start, first = machine_microcycles(bench->m);
	uint64_t answers = bench->answers, waited = 0;
	cm2_machine_run_t run;
	cm2_error_t error;
	bool awaiting;

	*spent = 0;
	for (;;) {
		if (!seq_feed(bench))
			return (false);
		awaiting = bench->stream == SEQ_STREAM_MEMORY_CLEAR &&
		    bench->answers == answers;
		if (*spent >= RUN_TARGET_NS && !awaiting)
			break;
		if (awaiting && waited >= SEQ_ANSWER_LIMIT_NS) {
			warnx("%s: no CLEAR-CM-MEMORY answered within %llu ns "
			    "of modeled time", stream,
			    (unsigned long long)SEQ_ANSWER_LIMIT_NS);
			return (false);
		}
		start = cm2_host_monotonic_ns();
		cm2_error_clear(&error);
		if (cm2_machine_run(bench->m, SEQ_CHUNK_NS, &run, &error) !=
		    CM2_OK) {
			warnx("%s: %s", stream, error.message);
			return (false);
		}
		if (run != CM2_MACHINE_REACHED) {
			warnx("%s: the run stopped", stream);
			return (false);
		}
		*spent += cm2_host_monotonic_ns() - start;
		if (awaiting)
			waited += SEQ_CHUNK_NS;
	}
	*slots = machine_microcycles(bench->m) - first;
	return (true);
}

/*
 * The array's drains and bundles counters, read through one fresh view,
 * whose observation adds at most one drain; false, with a warning, when
 * the view or a read fails.
 */
static bool
seq_array_counters(seq_bench_t *bench, uint64_t *drains, uint64_t *bundles)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_COUNTER };
	cm2_array_view_t view;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (machine_array_view(bench->m, &view, &error) != CM2_OK)
		goto failed;
	item.field = CM2_ARRAY_COUNTER_DRAINS;
	if (cm2_array_read(&view, &item, drains, &error) != CM2_OK)
		goto failed;
	item.field = CM2_ARRAY_COUNTER_CYCLE;
	if (cm2_array_read(&view, &item, bundles, &error) != CM2_OK)
		goto failed;
	return (true);
failed:
	warnx("%s: the array's counters: %s",
	    seq_stream_names[bench->stream], error.message);
	return (false);
}

/* seq-step: record the inputs of executing cores. */

/* The observer's call for each executing core: one input recorded. */
static void
record_core_slot(void *self, uint32_t core, const seq_samples_t *samples,
    const seq_delta_t *delta CM2_UNUSED, const seq_effects_t *fx CM2_UNUSED)
{
	step_recording_t *recording = self;
	const seq_core_t *registers = seq_core(recording->seq, core);
	step_input_t *input;

	if (recording->count == SEQ_STEP_INPUTS)
		return;
	input = &recording->inputs[recording->count++];
	input->environment = recording->environment;
	input->samples = *samples;
	input->address = registers->next_address;
	input->core = (uint8_t)core;
	/*
	 * Every stream runs with DIAGNOSTIC MODE clear, under which a word's
	 * own record is never asked whether it is idle.
	 */
	input->own_idle = true;
}

/*
 * Record SEQ_STEP_INPUTS inputs of a booted stream: one slot at a time,
 * the environment taken by value before each, the host's turn whenever
 * the stream needs it.
 */
static bool
record_machine_stream(seq_bench_t *bench, step_recording_t *recording)
{
	seq_slot_observer_t observer = {
		.self = recording,
		.core_slot = record_core_slot,
	};
	cm2_machine_run_t run;
	cm2_error_t error;
	uint64_t ran;

	recording->seq = machine_seq(bench->m);
	machine_observe_slots(bench->m, &observer);
	for (uint32_t slot = 0; recording->count < SEQ_STEP_INPUTS; slot++) {
		if (slot % 64 == 0 && !seq_feed(bench))
			break;
		machine_slot_environment(bench->m, &recording->environment);
		if (cm2_machine_step(bench->m, 1, &ran, &run, &error) !=
		    CM2_OK || run != CM2_MACHINE_REACHED) {
			warnx("%s: a recorded slot stopped",
			    seq_stream_names[bench->stream]);
			break;
		}
	}
	machine_observe_slots(bench->m, NULL);
	return (recording->count == SEQ_STEP_INPUTS);
}

/*
 * A random defined word: random bits, every enumerated field given one
 * of its codes and every spare field 0, no breakpoint, odd parity; a
 * word the decoder still finds undefined, through a rule between
 * fields, is drawn again.
 */
static void
random_defined_word(array_gen_random_t *random, cm2_microword_t *raw)
{
	microword_t decoded;

	do {
		for (int k = 0; k < 4; k++)
			raw->word[k] = (uint32_t)array_gen_next(random);
		for (int id = 0; id < MICROWORD_FIELD_COUNT; id++) {
			const microword_field_info_t *info =
			    &microword_fields[id];
			uint32_t code;

			if (info->kind == MICROWORD_KIND_ENUM &&
			    info->ncodes > 0) {
				code = array_gen_below(random, info->ncodes);
				(void)microword_field_set(raw,
				    (microword_field_id_t)id,
				    info->codes[code].value);
			}
			if (info->kind == MICROWORD_KIND_SPARE)
				(void)microword_field_set(raw,
				    (microword_field_id_t)id, 0);
		}
		(void)microword_field_set(raw, MICROWORD_FIELD_BREAKPOINT, 0);
		microword_set_parity(raw);
		microword_decode(raw, &decoded);
	} while (!microword_defined(&decoded));
}

/*
 * The random stream needs no machine: a store of RANDOM_WORDS random
 * defined words, empty FIFOs and a zero scratch RAM, and one core that
 * starts running at a random one of them. Each step computes the core's
 * slot and commits its registers; a step whose word stops, or that
 * leaves the words, restarts the core at another. The inputs it records
 * are those of a run of the interpreter on random code.
 */
typedef struct random_memories {
	seq_store_t		*store;
	seq_fifo_t		*ififo;
	seq_ofifo_t		*ofifo;
	seq_scratch_word_t	*scratch;
} random_memories_t;

static void
random_memories_free(random_memories_t *memories)
{
	seq_store_destroy(memories->store);
	seq_fifo_destroy(memories->ififo);
	seq_ofifo_destroy(memories->ofifo);
	free(memories->scratch);
}

static bool
random_memories_make(random_memories_t *memories, array_gen_random_t *random,
    seq_memories_view_t *mem)
{
	cm2_microword_t raw;

	bzero(memories, sizeof(*memories));
	memories->store = seq_store_create();
	memories->ififo = seq_fifo_create();
	memories->ofifo = seq_ofifo_create();
	memories->scratch = calloc(SEQ_SCRATCH_WORDS,
	    sizeof(*memories->scratch));
	if (memories->store == NULL || memories->ififo == NULL ||
	    memories->ofifo == NULL || memories->scratch == NULL) {
		random_memories_free(memories);
		warnx("random: no memory");
		return (false);
	}
	for (uint16_t a = 0; a < RANDOM_WORDS; a++) {
		random_defined_word(random, &raw);
		seq_store_write(memories->store, a, &raw);
	}
	mem->raw = seq_store_raw(memories->store);
	mem->decoded = seq_store_decoded(memories->store);
	mem->scratch = memories->scratch;
	mem->scratch_words = SEQ_SCRATCH_WORDS;
	mem->ififo = memories->ififo;
	mem->ofifo = memories->ofifo;
	mem->section_shift = SEQ_SECTION_SHIFT;
	return (true);
}

/* A core that runs, with the masks set, at a random one of the words. */
static void
random_start(array_gen_random_t *random, seq_core_t *core)
{
	bzero(core, sizeof(*core));
	core->ucsr0_written = SEQ_UCSR0_RUN | SEQ_UCSR0_MASK_SEQ |
	    SEQ_UCSR0_MASK_CM | SEQ_UCSR0_MASK_IO;
	core->next_address = (uint16_t)array_gen_below(random, RANDOM_WORDS);
}

static void
record_random_stream(step_recording_t *recording,
    const seq_memories_view_t *mem, array_gen_random_t *random)
{
	seq_environment_t *environment = &recording->environment;
	const seq_samples_t no_samples = { .taken = 0 };
	seq_environment_view_t view;
	microword_t scratch;
	seq_delta_t delta;
	seq_effects_t fx;
	seq_core_t *core = &environment->core[0];

	bzero(environment, sizeof(*environment));
	environment->route.group[0] = 1;
	environment->route.write_group[0] = 1;
	random_start(random, core);
	view.core = environment->core;
	view.pending = environment->pending;
	view.route = &environment->route;
	view.host_generation = &environment->host_generation;
	while (recording->count < SEQ_STEP_INPUTS) {
		step_input_t *input = &recording->inputs[recording->count++];
		const microword_t *w = seq_fetch(mem, core->next_address,
		    cm2_fastpath_set_default(), &scratch);

		input->environment = *environment;
		input->samples = no_samples;
		input->address = core->next_address;
		input->core = 0;
		input->own_idle = true;
		seq_compute(&view, 0, mem, w, true, &no_samples, &delta, &fx);
		if ((fx.kinds & SEQ_FX_STOP) != 0 || !seq_core_running(
		    &delta.next) || delta.next.next_address >= RANDOM_WORDS)
			random_start(random, core);
		else
			*core = delta.next;
	}
}

/*
 * Replay the inputs through seq_fetch() under fetch, seq_compute() and
 * the commit's whole-core copy; the host nanoseconds it took. The
 * memories are those each input's core reads, as they stand now.
 */
static uint64_t
replay_inputs(const step_input_t *inputs, size_t count,
    const seq_memories_view_t *mem, cm2_fastpath_set_t fetch,
    seq_core_t *committed)
{
	seq_environment_view_t view;
	microword_t scratch;
	seq_delta_t delta;
	seq_effects_t fx;
	uint64_t start = cm2_host_monotonic_ns();

	for (size_t i = 0; i < count; i++) {
		const step_input_t *input = &inputs[i];
		const microword_t *w = seq_fetch(&mem[input->core],
		    input->address, fetch, &scratch);

		view.core = input->environment.core;
		view.pending = input->environment.pending;
		view.route = &input->environment.route;
		view.host_generation = &input->environment.host_generation;
		seq_compute(&view, input->core, &mem[input->core], w,
		    input->own_idle, &input->samples, &delta, &fx);
		committed[input->core] = delta.next;
	}
	return (cm2_host_monotonic_ns() - start);
}

/*
 * Replay a recording under the default fetch and, as the baseline, with
 * microword-predecode off, decoding at each fetch; report the median of
 * the runs per core per slot.
 */
static void
report_replays(const char *name, seq_stream_t stream,
    const step_recording_t *recording, const seq_memories_view_t *mem,
    uint32_t runs)
{
	const struct {
		const char		*label;
		cm2_fastpath_set_t	 fetch;
	} fetches[] = {
		{ "default", cm2_fastpath_set_default() },
		{ "without microword-predecode", cm2_fastpath_set_without(
		    cm2_fastpath_set_default(),
		    CM2_FASTPATH_MICROWORD_PREDECODE) },
	};
	static seq_core_t committed[CM2_ARRAY_MAX_SECTIONS];
	uint64_t times[RUNS_MAX];

	for (size_t f = 0; f < CM2_NITEMS(fetches); f++) {
		uint64_t repeats = 1, spent, total;

		spent = replay_inputs(recording->inputs, recording->count, mem,
		    fetches[f].fetch, committed);
		if (spent > 0)
			repeats = RUN_TARGET_NS / spent + 1;
		for (uint32_t r = 0; r < runs; r++) {
			total = 0;
			for (uint64_t k = 0; k < repeats; k++)
				total += replay_inputs(recording->inputs,
				    recording->count, mem, fetches[f].fetch,
				    committed);
			times[r] = total;
		}
		timing_sink = committed[0].next_address;
		qsort(times, runs, sizeof(times[0]), compare_u64);
		printf("%-18s %-14s %-28s %10" PRIu64 " %10.2f\n", name,
		    seq_stream_names[stream], fetches[f].label,
		    (uint64_t)recording->count * repeats,
		    (double)times[runs / 2] /
		    (double)(recording->count * repeats));
	}
}

static bool
run_seq_step(const char *name, uint32_t runs)
{
	step_recording_t recording;
	seq_memories_view_t mem[CM2_ARRAY_MAX_SECTIONS];
	bool all_ran = true;

	recording.inputs = calloc(SEQ_STEP_INPUTS, sizeof(*recording.inputs));
	if (recording.inputs == NULL) {
		warnx("%s: no memory", name);
		return (false);
	}
	print_seq_machine(name);
	printf("# %-16s %-14s %-28s %10s %10s\n", "workload", "stream",
	    "fetch", "slots", "ns/slot");
	for (int s = 0; s < SEQ_STREAM_COUNT; s++) {
		seq_stream_t stream = (seq_stream_t)s;
		random_memories_t memories;
		array_gen_random_t random;
		seq_bench_t bench;

		if (!seq_stream_available(stream)) {
			printf("# %s %s: skipped without the user's files\n",
			    name, seq_stream_names[stream]);
			continue;
		}
		recording.count = 0;
		if (stream == SEQ_STREAM_RANDOM) {
			printf("# %s %s: one core of its own, not the booted "
			    "machine\n", name, seq_stream_names[stream]);
			array_gen_seed(&random, 11);
			if (!random_memories_make(&memories, &random,
			    &mem[0])) {
				all_ran = false;
				continue;
			}
			record_random_stream(&recording, &mem[0], &random);
			report_replays(name, stream, &recording, mem, runs);
			random_memories_free(&memories);
			continue;
		}
		/* Without skipping one step is one executed slot. */
		if (!seq_bench_open(&bench, stream, seq_stepping_set())) {
			all_ran = false;
			continue;
		}
		if (record_machine_stream(&bench, &recording)) {
			const seq_t *seq = machine_seq(bench.m);

			for (uint32_t core = 0; core < seq_core_count(seq);
			    core++)
				seq_memories_view(seq, core, &mem[core]);
			report_replays(name, stream, &recording, mem, runs);
		} else {
			all_ran = false;
		}
		cm2_machine_destroy(bench.m);
	}
	free(recording.inputs);
	return (all_ran);
}

/*
 * seq-slot, seq-runahead-depth, fe-idle-blink and fe-idle-scan: whole
 * machines.
 */

/* A fast-path set of a machine workload and its label. */
typedef struct seq_choice {
	const char		*label;
	cm2_fastpath_set_t	 set;
} seq_choice_t;

/*
 * Run the stream on a fresh machine under fastpaths for the runs and
 * measure the median of each run's host nanoseconds per slot, and over
 * all the runs the bundles issued per drain of the array's queue and the
 * drains per hundred slots: the counters are read before and after the
 * runs. A run without a slot measures nothing and fails.
 */
static bool
measure_slot_runs(seq_stream_t stream, cm2_fastpath_set_t fastpaths,
    uint32_t runs, slot_runs_t *measured)
{
	double per_slot[RUNS_MAX];
	uint64_t spent, slots, all_slots = 0;
	uint64_t drains_before, bundles_before, drains, bundles;
	seq_bench_t bench;
	bool measured_all = false;

	if (!seq_bench_open(&bench, stream, fastpaths))
		return (false);
	if (!seq_array_counters(&bench, &drains_before, &bundles_before))
		goto out;
	for (uint32_t r = 0; r < runs; r++) {
		if (!seq_timed_run(&bench, &spent, &slots))
			goto out;
		if (slots == 0) {
			warnx("%s: a timed run ran no slot",
			    seq_stream_names[stream]);
			goto out;
		}
		per_slot[r] = (double)spent / (double)slots;
		all_slots += slots;
	}
	if (!seq_array_counters(&bench, &drains, &bundles))
		goto out;
	drains -= drains_before;
	bundles -= bundles_before;

	qsort(per_slot, runs, sizeof(per_slot[0]), compare_double);
	measured->slots = all_slots / runs;
	measured->ns_per_slot = per_slot[runs / 2];
	measured->bundles_per_drain = drains == 0 ? 0.0 :
	    (double)bundles / (double)drains;
	measured->drains_per_100_slots = 100.0 * (double)drains /
	    (double)all_slots;
	measured_all = true;
out:
	cm2_machine_destroy(bench.m);
	return (measured_all);
}

/*
 * seq-slot: whole slots, with formation, the cost model and the array,
 * under the default set without skipping, so that every slot is
 * stepped; with seq-active-skip on beside it, whose attempts on the
 * streams' loops the slot then pays, the budget's comparison; and with
 * every fast path off, the baseline.
 */
static bool
run_seq_slot(const char *name, uint32_t runs)
{
	const seq_choice_t choices[] = {
		{ "without skipping", seq_stepping_set() },
		{ "without seq-idle-skip", cm2_fastpath_set_without(
		    cm2_fastpath_set_default(), CM2_FASTPATH_SEQ_IDLE_SKIP) },
		{ "none", cm2_fastpath_set_none() },
	};
	slot_runs_t measured;
	bool all_ran = true;

	print_seq_machine(name);
	printf("# %-16s %-14s %-28s %10s %10s\n", "workload", "stream",
	    "fast paths", "slots", "ns/slot");
	for (int s = 0; s < SEQ_STREAM_COUNT; s++) {
		if (!seq_stream_on_machine((seq_stream_t)s))
			continue;
		if (!seq_stream_available((seq_stream_t)s)) {
			printf("# %s %s: skipped without the user's files\n",
			    name, seq_stream_names[s]);
			continue;
		}
		for (size_t c = 0; c < CM2_NITEMS(choices); c++) {
			if (!measure_slot_runs((seq_stream_t)s, choices[c].set,
			    runs, &measured)) {
				all_ran = false;
				continue;
			}
			printf("%-18s %-14s %-28s %10" PRIu64 " %10.2f\n",
			    name, seq_stream_names[s], choices[c].label,
			    measured.slots, measured.ns_per_slot);
		}
	}
	return (all_ran);
}

/*
 * seq-runahead-depth: how far the sequencer runs ahead of the array,
 * with run-ahead on and, as the baseline, in lockstep, which drains
 * after every issue; skipping off in both, so every slot issues.
 */
static bool
run_seq_runahead_depth(const char *name, uint32_t runs)
{
	cm2_fastpath_set_t stepping = seq_stepping_set();
	const seq_choice_t choices[] = {
		{ "run-ahead", stepping },
		{ "lockstep", cm2_fastpath_set_without(stepping,
		    CM2_FASTPATH_SEQ_RUN_AHEAD) },
	};
	slot_runs_t measured;
	bool all_ran = true;

	print_seq_machine(name);
	printf("# %-16s %-14s %-28s %10s %10s %12s %10s\n", "workload",
	    "stream", "mode", "slots", "ns/slot", "bundles/drain",
	    "drains/100");
	for (int s = 0; s < SEQ_STREAM_COUNT; s++) {
		if (!seq_stream_on_machine((seq_stream_t)s))
			continue;
		if (!seq_stream_available((seq_stream_t)s)) {
			printf("# %s %s: skipped without the user's files\n",
			    name, seq_stream_names[s]);
			continue;
		}
		for (size_t c = 0; c < CM2_NITEMS(choices); c++) {
			if (!measure_slot_runs((seq_stream_t)s, choices[c].set,
			    runs, &measured)) {
				all_ran = false;
				continue;
			}
			printf("%-18s %-14s %-28s %10" PRIu64 " %10.2f "
			    "%12.1f %10.2f\n", name, seq_stream_names[s],
			    choices[c].label, measured.slots,
			    measured.ns_per_slot, measured.bundles_per_drain,
			    measured.drains_per_100_slots);
		}
	}
	return (all_ran);
}

/*
 * fe-idle-blink's front panel: the panel on one end of a socket pair, a
 * thread that reads the other end as the viewer would, and the panel's
 * observer, framing and not pacing. HELLO names the bench's machine.
 */
typedef struct bench_panel {
	panel_t		*panel;
	fe_observer_t	 observer;
	int		 viewer;
	cm2_thread_t	 reader;
} bench_panel_t;

/* The viewer's side: read and discard until the panel closes. */
static void
read_viewer(void *argument)
{
	static char bytes[65536];
	const bench_panel_t *bp = argument;
	ssize_t got;

	do {
		got = read(bp->viewer, bytes, sizeof(bytes));
	} while (got > 0 || (got < 0 && errno == EINTR));
}

static bool
bench_panel_open(bench_panel_t *bp)
{
	char text[CM2_CONFIG_TEXT_MAX];
	cm2_sha256_digest_t hash;
	panel_params_t params;
	cm2_config_t config;
	cm2_error_t error;
	int fds[2];

	bzero(bp, sizeof(*bp));
	bp->viewer = -1;
	seq_machine_config(&config);
	bzero(&params, sizeof(params));
	cm2_error_clear(&error);
	if (cm2_config_hash(&config, cm2_fastpath_set_default(), &hash,
	    &error) != CM2_OK) {
		warnx("panel: %s", error.message);
		return (false);
	}
	if (cm2_config_format(&config, text, NULL, &error) != CM2_OK) {
		warnx("panel: %s", error.message);
		return (false);
	}
	if (cm2_socketpair_stream(fds, &error) != CM2_OK) {
		warnx("panel: %s", error.message);
		return (false);
	}
	params.identity.model = cm2_config_value_name(&config,
	    CM2_CONFIG_KEY_MODEL);
	params.identity.chip = cm2_config_value_name(&config,
	    CM2_CONFIG_KEY_CHIP);
	params.identity.title = cm2_model_display_name(config.model);
	params.identity.processors = config.processors;
	params.identity.sequencers = config.sequencers;
	params.identity.clock_hz = config.clock_hz;
	params.identity.memory_bits = config.memory_bits;
	bcopy(hash.bytes, params.identity.config_sha256,
	    sizeof(params.identity.config_sha256));
	params.identity.config_text = text;
	params.fd = fds[0];
	params.flush_ms = PANEL_FLUSH_MS;
	bp->viewer = fds[1];
	if (panel_open(&params, &bp->panel, &error) != CM2_OK) {
		warnx("panel: %s", error.message);
		(void)close(fds[0]);
		(void)close(fds[1]);
		return (false);
	}
	if (cm2_thread_start(&bp->reader, read_viewer, bp, &error) !=
	    CM2_OK) {
		warnx("panel: %s", error.message);
		panel_close(bp->panel);
		(void)close(fds[1]);
		return (false);
	}
	panel_observer_init(&bp->observer, bp->panel, NULL);
	return (true);
}

/* Close the panel, which closes its end, then the viewer's side. */
static void
bench_panel_close(bench_panel_t *bp)
{
	panel_close(bp->panel);
	cm2_thread_join(&bp->reader);
	(void)close(bp->viewer);
}

/*
 * fe-idle-blink: ten modeled seconds of the booted machine's dispatch
 * wait, in yields of a millisecond, with the default set, which skips
 * it, and, as the baseline, stepping every slot; each with the front
 * panel and, as the baseline,
 * without. With the panel each yield is a delivery point, as in the
 * full-system route: the observer's before_reply and after_reply, which
 * take a frame when one is due by the host's clock. Host milliseconds
 * for the ten seconds, the median of the runs, each run continuing the
 * same machine.
 */
static bool
run_fe_idle_blink(const char *name, uint32_t runs)
{
	const seq_choice_t choices[] = {
		{ "default", cm2_fastpath_set_default() },
		{ "without skipping", seq_stepping_set() },
	};
	uint64_t times[RUNS_MAX], start, slots, first, modeled_ns;
	cm2_inspection_t inspection;
	cm2_machine_run_t run;
	cm2_error_t error;
	seq_bench_t bench;
	bench_panel_t bp;

	if (!seq_stream_available(SEQ_STREAM_DISPATCH_WAIT)) {
		printf("# %s: skipped without the user's files\n", name);
		return (true);
	}
	print_seq_machine(name);
	printf("# %-16s %-28s %-5s %12s %10s\n", "workload", "fast paths",
	    "panel", "slots", "ms/10 s");
	for (size_t c = 0; c < 2 * CM2_NITEMS(choices); c++) {
		const seq_choice_t *choice = &choices[c / 2];
		bool with_panel = c % 2 == 1;

		if (with_panel && !bench_panel_open(&bp))
			return (false);
		if (!seq_bench_open(&bench, SEQ_STREAM_DISPATCH_WAIT,
		    choice->set)) {
			if (with_panel)
				bench_panel_close(&bp);
			return (false);
		}
		cm2_inspection_init(&inspection, bench.m);
		first = machine_microcycles(bench.m);
		modeled_ns = 0;
		for (uint32_t r = 0; r < runs; r++) {
			start = cm2_host_monotonic_ns();
			for (uint64_t t = 0; t < IDLE_SECONDS_NS;
			    t += IDLE_YIELD_NS) {
				if (cm2_machine_run(bench.m, IDLE_YIELD_NS,
				    &run, &error) != CM2_OK ||
				    run != CM2_MACHINE_REACHED) {
					warnx("%s: the idle run stopped", name);
					cm2_machine_destroy(bench.m);
					if (with_panel)
						bench_panel_close(&bp);
					return (false);
				}
				modeled_ns += IDLE_YIELD_NS;
				if (!with_panel)
					continue;
				bp.observer.before_reply(bp.observer.context,
				    modeled_ns);
				bp.observer.after_reply(bp.observer.context,
				    &inspection, modeled_ns);
			}
			times[r] = cm2_host_monotonic_ns() - start;
		}
		slots = (machine_microcycles(bench.m) - first) / runs;
		if (with_panel) {
			bp.observer.ended(bp.observer.context, &inspection,
			    FE_END_EXIT, fe_end_name(FE_END_EXIT));
			bench_panel_close(&bp);
		}
		cm2_machine_destroy(bench.m);
		qsort(times, runs, sizeof(times[0]), compare_u64);
		printf("%-18s %-28s %-5s %12" PRIu64 " %10.2f\n", name,
		    choice->label, with_panel ? "on" : "off", slots,
		    (double)times[runs / 2] / 1e6);
	}
	return (true);
}

/*
 * fe-idle-scan: the blinking display's address scan, set up as research
 * survey 65 sets it up. The machine boots the image into dispatch cycle
 * 15, whose wait calls the blinking routine when no FIFO word arrives
 * (cm2-manual-microcode.md 4.4), settles, and receives the scratch words
 * cold boot writes through WRITE-TO-UC-SCRATCH-RAM-INTERNAL (research
 * survey 22): the routine's wait count, the physical memory limit, and
 * the length of a processor's cube address, the cube dimensions above
 * the chip plus 4. Nothing writes processor memory, so every row reads
 * zero and the routine scans for ever. After SCAN_WARM_UP_NS each run
 * times SCAN_SECONDS_NS of modeled time in yields of a millisecond.
 */
#define SCAN_DISPATCH		15
#define SCAN_WAIT_COUNT		120000
#define SCAN_MEMORY_LIMIT	65536	/* seq_machine_config()'s memory */
#define SCRATCH_WAIT_COUNT	939
#define SCRATCH_MEMORY_LIMIT	944
#define SCRATCH_CUBE_LENGTH	945
#define SCAN_WARM_UP_NS		UINT64_C(100000000)
#define SCAN_SECONDS_NS		UINT64_C(1000000000)

/* The slots a run stepped: core 0's, one call per committed slot. */
static void
count_stepped_slot(void *self, uint32_t core, const seq_samples_t *samples,
    const seq_delta_t *delta, const seq_effects_t *fx)
{
	uint64_t *stepped = self;

	(void)samples;
	(void)delta;
	(void)fx;
	if (core == 0)
		(*stepped)++;
}

/* One scratch word through the routine cold boot uses for it. */
static bool
scan_scratch_write(cm2_machine_t *m, uint32_t location, uint32_t value)
{
	uint32_t args[2] = { location, value };
	cm2_machine_reply_t reply;
	cm2_error_t error;
	size_t pushed;
	bool dropped;

	cm2_error_clear(&error);
	if (cm2_machine_issue(m, 0, seq_files.symbols,
	    "WRITE-TO-UC-SCRATCH-RAM-INTERNAL", args, CM2_NITEMS(args),
	    &pushed, &dropped, &reply, &error) != CM2_OK ||
	    pushed != CM2_NITEMS(args)) {
		warnx("fe-idle-scan: scratch word %u was not written: %s",
		    location, error.message);
		return (false);
	}
	return (true);
}

/*
 * The booted machine under fastpaths, in the scan after the warm-up, or
 * NULL with a warning.
 */
static cm2_machine_t *
scan_machine_open(cm2_fastpath_set_t fastpaths)
{
	cm2_boot_options_t options = { .image_path = seq_files.image_path,
	    .dispatch = SCAN_DISPATCH };
	cm2_seq_identity_t identity;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;
	uint32_t cube_bits = 0;

	cm2_error_clear(&error);
	if (seq_machine_create(fastpaths, &m, &error) != CM2_OK) {
		warnx("fe-idle-scan: %s", error.message);
		return (NULL);
	}
	while ((1u << cube_bits) < seq_machine.processors / 16)
		cube_bits++;
	if (cm2_machine_boot(m, &options, &identity, &error) != CM2_OK ||
	    cm2_machine_run(m, SEQ_SETTLE_NS, &run, &error) != CM2_OK ||
	    run != CM2_MACHINE_REACHED) {
		warnx("fe-idle-scan: the boot failed: %s", error.message);
		cm2_machine_destroy(m);
		return (NULL);
	}
	print_boot_warnings(m);
	if (!scan_scratch_write(m, SCRATCH_WAIT_COUNT, SCAN_WAIT_COUNT) ||
	    !scan_scratch_write(m, SCRATCH_MEMORY_LIMIT, SCAN_MEMORY_LIMIT) ||
	    !scan_scratch_write(m, SCRATCH_CUBE_LENGTH, cube_bits + 4)) {
		cm2_machine_destroy(m);
		return (NULL);
	}
	if (cm2_machine_run(m, SCAN_WARM_UP_NS, &run, &error) != CM2_OK ||
	    run != CM2_MACHINE_REACHED) {
		warnx("fe-idle-scan: the warm-up stopped: %s", error.message);
		cm2_machine_destroy(m);
		return (NULL);
	}
	return (m);
}

/* What the runs of one choice measured: the median time, per run. */
typedef struct scan_runs {
	uint64_t	median_ns;	/* host ns of the median run */
	uint64_t	slots;		/* slots, stepped or skipped */
	uint64_t	stepped;	/* slots stepped */
	uint64_t	periods;	/* active periods applied */
	uint64_t	refused;	/* applications that named a refusal */
} scan_runs_t;

/*
 * The runs of one choice on a fresh machine, each continuing it: the
 * median host time, and the slots, stepped slots, active periods and
 * refused applications averaged over the runs. The stepped slots are
 * counted through a slot observer, whose call per slot the timing
 * includes under every choice.
 */
static bool
measure_scan_runs(cm2_fastpath_set_t fastpaths, uint32_t runs,
    scan_runs_t *measured)
{
	uint64_t times[RUNS_MAX], start, first, stepped = 0, periods, refused;
	const seq_slot_observer_t observer = { .self = &stepped,
	    .core_slot = count_stepped_slot };
	cm2_machine_run_t run;
	cm2_error_t error;
	cm2_machine_t *m;

	m = scan_machine_open(fastpaths);
	if (m == NULL)
		return (false);
	machine_observe_slots(m, &observer);
	first = machine_microcycles(m);
	periods = machine_active_periods_skipped(m);
	refused = machine_active_refusals(m);
	for (uint32_t r = 0; r < runs; r++) {
		start = cm2_host_monotonic_ns();
		for (uint64_t t = 0; t < SCAN_SECONDS_NS; t += IDLE_YIELD_NS) {
			cm2_error_clear(&error);
			if (cm2_machine_run(m, IDLE_YIELD_NS, &run, &error) !=
			    CM2_OK || run != CM2_MACHINE_REACHED) {
				warnx("fe-idle-scan: the scan stopped: %s",
				    error.message);
				machine_observe_slots(m, NULL);
				cm2_machine_destroy(m);
				return (false);
			}
		}
		times[r] = cm2_host_monotonic_ns() - start;
	}
	machine_observe_slots(m, NULL);
	measured->slots = (machine_microcycles(m) - first) / runs;
	measured->stepped = stepped / runs;
	measured->periods = (machine_active_periods_skipped(m) - periods) /
	    runs;
	measured->refused = (machine_active_refusals(m) - refused) / runs;
	cm2_machine_destroy(m);
	qsort(times, runs, sizeof(times[0]), compare_u64);
	measured->median_ns = times[runs / 2];
	return (true);
}

/*
 * fe-idle-scan: the scan without either skipping fast path, the
 * baseline, whose every slot is stepped; without seq-active-skip, idle
 * skipping alone, which a scan that touches the array leaves to step;
 * then with the default set and without array-quiet-repeat. The
 * baseline's host time over its slots is the cost of a stepped scan
 * slot; a choice that applies periods is given its time less its
 * stepped slots at that cost, over its applied periods, the cost of an
 * applied period, an estimate that takes its stepped slots to cost the
 * baseline's; a choice that applies none is given its own cost of a
 * stepped slot.
 */
static bool
run_fe_idle_scan(const char *name, uint32_t runs)
{
	const seq_choice_t choices[] = {
		{ "without skipping", seq_stepping_set() },
		{ "without seq-active-skip", cm2_fastpath_set_without(
		    cm2_fastpath_set_default(), CM2_FASTPATH_SEQ_ACTIVE_SKIP) },
		{ "default", cm2_fastpath_set_default() },
		{ "without array-quiet-repeat", cm2_fastpath_set_without(
		    cm2_fastpath_set_default(),
		    CM2_FASTPATH_ARRAY_QUIET_REPEAT) },
	};
	double stepped_ns = 0.0, period_us;
	scan_runs_t measured;

	if (seq_files.image_path == NULL || seq_files.symbols == NULL) {
		printf("# %s: skipped without the user's files\n", name);
		return (true);
	}
	print_seq_machine(name);
	printf("# %-16s %-28s %10s %10s %9s %7s %9s %11s %10s\n",
	    "workload", "fast paths", "slots", "stepped", "periods",
	    "refused", "ms/1 s", "ns/stepped", "us/period");
	for (size_t c = 0; c < CM2_NITEMS(choices); c++) {
		if (!measure_scan_runs(choices[c].set, runs, &measured))
			return (false);
		if (c == 0 || measured.periods == 0) {
			if (measured.stepped == 0) {
				warnx("%s: %s stepped no slot", name,
				    choices[c].label);
				return (false);
			}
			if (c == 0)
				stepped_ns = (double)measured.median_ns /
				    (double)measured.stepped;
			printf("%-18s %-28s %10" PRIu64 " %10" PRIu64 " %9"
			    PRIu64 " %7" PRIu64 " %9.2f %11.2f %10s\n", name,
			    choices[c].label, measured.slots,
			    measured.stepped, measured.periods,
			    measured.refused,
			    (double)measured.median_ns / 1e6,
			    (double)measured.median_ns /
			    (double)measured.stepped, "-");
			continue;
		}
		period_us = measured.periods == 0 ? 0.0 :
		    ((double)measured.median_ns -
		    stepped_ns * (double)measured.stepped) /
		    (double)measured.periods / 1e3;
		printf("%-18s %-28s %10" PRIu64 " %10" PRIu64 " %9" PRIu64
		    " %7" PRIu64 " %9.2f %11s %10.3f\n", name,
		    choices[c].label, measured.slots, measured.stepped,
		    measured.periods, measured.refused,
		    (double)measured.median_ns / 1e6, "-", period_us);
	}
	return (true);
}

/*
 * seq-host: host operations on a gang of four sequencers over an
 * 8,192-processor array, through the host interface the FEBI uses:
 * cm2_seq_sample(), cm2_seq_prepare() and cm2_seq_commit(), timed
 * together for each operation. Host 0 writes and reads the gang, all
 * four cores one group, whose source is core 0.
 *
 * Every core runs the two-word copy loop of IF-TO-OF-FOREVER (companion
 * 4.5), loaded through the host's UCCSA and UCCSD writes, so each turn's
 * PUSH comes back as the next turn's POP. A turn is a PUSH, a POP, a
 * UCSR0 READ and a UCSR0 WRITE that keeps the cores running, each of
 * which must be ACCEPTED; HOST_TURN_SLOTS slots between turns, not
 * timed, move the pushed word through the loop. The report is
 * nanoseconds per operation of each kind and of all four, the median of
 * the runs, each run HOST_OPERATIONS operations (or -b's count, rounded
 * down to whole turns) on the same machine.
 */
#define HOST_PROCESSORS		8192
#define HOST_CORES		4
#define HOST_GANG		0xfu	/* every core, one group */
#define HOST_OPERATIONS		1000000u
#define HOST_TURN_SLOTS		8
/* Every chip a plain one; 64 memory bits, the least the array takes. */
#define HOST_CHIP_PROCESSORS	16
#define HOST_MEMORY_BITS	64
/* A synthetic address for the loop, as the sequencer tests plant it. */
#define HOST_COPY_LOOP		UINT32_C(0x3000)
/* UCSR0: RUN, with the three error masks, which the loop never trips. */
#define HOST_UCSR0_RUN		(SEQ_UCSR0_RUN | SEQ_UCSR0_MASK_SEQ | \
				    SEQ_UCSR0_MASK_CM | SEQ_UCSR0_MASK_IO)

/* The operations of one turn, in turn order. */
typedef enum host_kind {
	HOST_PUSH,
	HOST_POP,
	HOST_READ,
	HOST_WRITE,
	HOST_KIND_COUNT
} host_kind_t;

static const char *const host_kind_names[HOST_KIND_COUNT] = {
	[HOST_PUSH] = "push",
	[HOST_POP] = "pop",
	[HOST_READ] = "read",
	[HOST_WRITE] = "write",
};

/* The sequencers, their array and cost model, and host 0's route. */
typedef struct host_bench {
	cm2_budget_t			 budget;
	cm2_warning_log_t		 warnings;
	cm2_timing_state_t		 timing;
	const cm2_timing_profile_t	*profile;
	cm2_nexus_route_t		 route;
	cm2_chip_kind_t			*kinds;
	cm2_array_t			*array;
	seq_t				*seq;
	seq_env_t			 env;
	uint32_t			 next_word;	/* the next PUSH's */
} host_bench_t;

/* One field value of a loop word. */
typedef struct host_field {
	microword_field_id_t	field;
	uint32_t		value;
} host_field_t;

static void
host_bench_close(host_bench_t *bench)
{
	seq_destroy(bench->seq, &bench->budget);
	cm2_array_destroy(bench->array);
	free(bench->kinds);
	bench->seq = NULL;
	bench->array = NULL;
	bench->kinds = NULL;
}

/*
 * The machine under the default fast paths, host 0 reading core 0 with
 * the direct bit or, without it, as the lowest member of its write
 * group; false, with a warning.
 */
static bool
host_bench_create(host_bench_t *bench, bool direct)
{
	uint32_t chips = HOST_PROCESSORS / HOST_CHIP_PROCESSORS;
	cm2_array_params_t array_params;
	cm2_budget_limits_t limits;
	seq_params_t seq_params;
	cm2_error_t error;

	bzero(bench, sizeof(*bench));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		limits.limit[r] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&bench->budget, &limits);
	cm2_warning_log_init(&bench->warnings);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++)
		bench->route.group[x] = HOST_GANG;
	for (uint32_t h = 0; h < CM2_NEXUS_HOSTS; h++)
		bench->route.read_source[h] = -1;
	bench->route.write_group[0] = HOST_GANG;
	bench->route.read_source[0] = 0;
	bench->route.direct[0] = direct;

	cm2_error_clear(&error);
	if (cm2_timing_init(&bench->timing, CM2_COST_MODEL_VERSION,
	    TIMING_CLOCK_HZ, HOST_CORES, &bench->profile, &error) != CM2_OK)
		goto failed;
	bench->kinds = calloc(chips, sizeof(*bench->kinds));
	if (bench->kinds == NULL)
		errx(1, "seq-host: no memory for the chip kinds");
	for (uint32_t c = 0; c < chips; c++)
		bench->kinds[c] = CM2_CHIP_BETA;
	bzero(&array_params, sizeof(array_params));
	array_params.processors = HOST_PROCESSORS;
	array_params.memory_bits = HOST_MEMORY_BITS;
	array_params.sections = HOST_CORES;
	array_params.chip_kinds = bench->kinds;
	array_params.fastpaths = cm2_fastpath_set_default();
	array_params.budget = &bench->budget;
	array_params.part_state[CM2_ARRAY_PART_ROUTER] =
	    CM2_ARRAY_PART_UNMODELED;
	array_params.part_state[CM2_ARRAY_PART_CUBE_WIRES] =
	    CM2_ARRAY_PART_UNMODELED;
	array_params.part_state[CM2_ARRAY_PART_MATRIX_BOARD] =
	    CM2_ARRAY_PART_UNMODELED;
	array_params.part_state[CM2_ARRAY_PART_DIRECT_PATH] =
	    CM2_ARRAY_PART_UNMODELED;
	if (cm2_array_create(&array_params, &bench->array, &error) != CM2_OK)
		goto failed;

	bzero(&seq_params, sizeof(seq_params));
	seq_params.fastpaths = cm2_fastpath_set_default();
	seq_params.warnings = &bench->warnings;
	seq_params.cores = HOST_CORES;
	seq_params.scratch_words = SEQ_SCRATCH_WORDS;
	seq_params.clock_hz = TIMING_CLOCK_HZ;
	seq_params.layout = CM2_LAYOUT_PRIMARY;
	/* The copy loop leaves chip select 0: every word is tagged 0. */
	seq_params.section_chips = cm2_array_section_chips(bench->array);
	if (seq_create(&seq_params, &bench->budget, &bench->seq, &error) !=
	    CM2_OK)
		goto failed;
	bench->env.array = bench->array;
	bench->env.timing = &bench->timing;
	bench->env.profile = bench->profile;
	bench->env.route = &bench->route;
	bench->env.budget = &bench->budget;
	return (true);
failed:
	warnx("seq-host: %s", error.message);
	host_bench_close(bench);
	return (false);
}

/*
 * One host operation of host 0, sampled, prepared and committed when it
 * has a commit; *spent gains the nanoseconds the three took. False, with
 * a warning, unless it is ACCEPTED and commits.
 */
static bool
host_bench_op(host_bench_t *bench, cm2_seq_op_kind_t kind, cm2_seq_reg_t reg,
    uint32_t data, uint64_t *spent)
{
	cm2_seq_op_t op = {
		.word = { .data = data, .parity_ok = true },
		.kind = kind,
		.reg = reg,
		.host = 0,
	};
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	cm2_seq_samples_t samples;
	cm2_status_t status;
	cm2_error_t error;
	uint64_t start;

	cm2_error_clear(&error);
	start = cm2_host_monotonic_ns();
	status = cm2_seq_sample(bench->seq, &bench->env, &bench->route, &op,
	    &samples, &error);
	if (status == CM2_OK) {
		cm2_seq_prepare(bench->seq, &bench->route, &bench->timing, &op,
		    &samples, &prepared);
		if (prepared.outcome == CM2_SEQ_ACCEPTED)
			status = cm2_seq_commit(bench->seq, &bench->env,
			    &prepared, &committed, &error);
	}
	*spent += cm2_host_monotonic_ns() - start;
	if (status != CM2_OK) {
		warnx("seq-host: %s", error.message);
		return (false);
	}
	if (prepared.outcome != CM2_SEQ_ACCEPTED) {
		warnx("seq-host: a host operation of kind %d prepared with "
		    "outcome %d", (int)kind, (int)prepared.outcome);
		return (false);
	}
	if (committed.stopped) {
		warnx("seq-host: a host operation of kind %d stopped the run "
		    "at its commit", (int)kind);
		return (false);
	}
	return (true);
}

/* count slots of the running cores; false, with a warning, on a stop. */
static bool
host_bench_slots(host_bench_t *bench, uint32_t count)
{
	seq_slot_result_t result;
	cm2_error_t error;

	for (uint32_t s = 0; s < count; s++) {
		cm2_error_clear(&error);
		if (seq_slot(bench->seq, &bench->env, &result, &error) !=
		    CM2_OK) {
			warnx("seq-host: %s", error.message);
			return (false);
		}
		if (result.outcome != SEQ_RAN) {
			warnx("seq-host: a slot ended with outcome %d",
			    (int)result.outcome);
			return (false);
		}
	}
	return (true);
}

/*
 * Store a word of the given fields at address of every core, through
 * UCCSA and UCCSD writes of the gang. Every word starts as CONT,
 * NO-BOUNDS, LIT-VERT NA and DP-DESTINATION NOP.
 */
static bool
host_bench_put(host_bench_t *bench, uint32_t address,
    const host_field_t *fields, size_t nfields)
{
	const host_field_t defaults[] = {
		{ MICROWORD_FIELD_SEQ_I, MICROWORD_SEQ_I_CONT },
		{ MICROWORD_FIELD_BOUND_CHK, MICROWORD_BOUND_CHK_NO_BOUNDS },
		{ MICROWORD_FIELD_LIT_VERT, MICROWORD_LIT_VERT_NA },
		{ MICROWORD_FIELD_DP_DESTINATION,
		    MICROWORD_DP_DESTINATION_NOP },
	};
	cm2_microword_t raw;
	uint64_t spent = 0;

	bzero(&raw, sizeof(raw));
	for (size_t i = 0; i < CM2_NITEMS(defaults); i++)
		(void)microword_field_set(&raw, defaults[i].field,
		    defaults[i].value);
	for (size_t i = 0; i < nfields; i++) {
		if (!microword_field_set(&raw, fields[i].field,
		    fields[i].value))
			errx(1, "seq-host: a loop word's field %u cannot hold "
			    "0x%x", (unsigned int)fields[i].field,
			    (unsigned int)fields[i].value);
	}
	microword_set_parity(&raw);
	if (!host_bench_op(bench, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSA, address,
	    &spent))
		return (false);
	for (int w = 0; w < 4; w++) {
		if (!host_bench_op(bench, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSD,
		    raw.word[w], &spent))
			return (false);
	}
	return (true);
}

/*
 * Load the copy loop into every core and start the gang: the word at 0,
 * where the reset word leads, jumps to the loop; the loop waits for a
 * word in the holding register (IFOR), then moves it to the output FIFO
 * and pops it.
 */
static bool
host_bench_start(host_bench_t *bench)
{
	const host_field_t jump[] = {
		{ MICROWORD_FIELD_SEQ_I, MICROWORD_SEQ_I_CJP },
		{ MICROWORD_FIELD_INVT_BR, 1 },
		{ MICROWORD_FIELD_NA_SF, HOST_COPY_LOOP },
	};
	const host_field_t wait[] = {
		{ MICROWORD_FIELD_SEQ_I, MICROWORD_SEQ_I_CJP },
		{ MICROWORD_FIELD_INVT_BR, 1 },
		{ MICROWORD_FIELD_BR_CNTL, MICROWORD_BR_CNTL_IFOR },
		{ MICROWORD_FIELD_NA_SF, HOST_COPY_LOOP },
	};
	const host_field_t copy[] = {
		{ MICROWORD_FIELD_DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_IFIFO },
		{ MICROWORD_FIELD_YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS },
		{ MICROWORD_FIELD_YBUS_DEST_SEL,
		    MICROWORD_YBUS_DEST_SEL_OFIFO },
		{ MICROWORD_FIELD_ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO },
		{ MICROWORD_FIELD_SEQ_I, MICROWORD_SEQ_I_CJP },
		{ MICROWORD_FIELD_INVT_BR, 1 },
		{ MICROWORD_FIELD_NA_SF, HOST_COPY_LOOP },
	};
	uint64_t spent = 0;

	return (host_bench_put(bench, 0, jump, CM2_NITEMS(jump)) &&
	    host_bench_put(bench, HOST_COPY_LOOP, wait, CM2_NITEMS(wait)) &&
	    host_bench_put(bench, HOST_COPY_LOOP + 1, copy, CM2_NITEMS(copy)) &&
	    host_bench_op(bench, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    HOST_UCSR0_RUN, &spent) &&
	    host_bench_slots(bench, HOST_TURN_SLOTS));
}

/* One run of turns turns, the time of each kind summed. */
static bool
host_bench_run(host_bench_t *bench, uint32_t turns,
    uint64_t spent[HOST_KIND_COUNT])
{
	for (int k = 0; k < HOST_KIND_COUNT; k++)
		spent[k] = 0;
	for (uint32_t turn = 0; turn < turns; turn++) {
		if (!host_bench_op(bench, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0,
		    0x9e3779b9u * ++bench->next_word, &spent[HOST_PUSH]) ||
		    !host_bench_slots(bench, HOST_TURN_SLOTS) ||
		    !host_bench_op(bench, CM2_SEQ_POP, CM2_SEQ_REG_UCSR0, 0,
		    &spent[HOST_POP]) ||
		    !host_bench_op(bench, CM2_SEQ_READ, CM2_SEQ_REG_UCSR0, 0,
		    &spent[HOST_READ]) ||
		    !host_bench_op(bench, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
		    HOST_UCSR0_RUN, &spent[HOST_WRITE]))
			return (false);
	}
	return (true);
}

static bool
run_seq_host(const char *name, uint32_t runs)
{
	return (run_host_workload(name, runs, true));
}

/* seq-host without the direct bit: the quarter tag chooses each POP's. */
static bool
run_seq_host_group(const char *name, uint32_t runs)
{
	return (run_host_workload(name, runs, false));
}

static bool
run_host_workload(const char *name, uint32_t runs, bool direct)
{
	double per_kind[HOST_KIND_COUNT][RUNS_MAX], all[RUNS_MAX];
	uint32_t operations = host_operations != 0 ? host_operations :
	    HOST_OPERATIONS;
	uint32_t turns = operations / HOST_KIND_COUNT;
	uint64_t spent[HOST_KIND_COUNT], total;
	host_bench_t bench;

	if (turns == 0) {
		warnx("%s: -b %u is fewer operations than one turn's %d", name,
		    operations, HOST_KIND_COUNT);
		return (false);
	}
	if (!host_bench_create(&bench, direct))
		return (false);
	if (!host_bench_start(&bench)) {
		host_bench_close(&bench);
		return (false);
	}
	for (uint32_t r = 0; r < runs; r++) {
		if (!host_bench_run(&bench, turns, spent)) {
			host_bench_close(&bench);
			return (false);
		}
		total = 0;
		for (int k = 0; k < HOST_KIND_COUNT; k++) {
			per_kind[k][r] = (double)spent[k] / (double)turns;
			total += spent[k];
		}
		all[r] = (double)total /
		    ((double)turns * (double)HOST_KIND_COUNT);
	}
	host_bench_close(&bench);

	printf("# %-16s %6s %12s %10s\n", "workload", "kind", "operations",
	    "ns/op");
	for (int k = 0; k < HOST_KIND_COUNT; k++) {
		qsort(per_kind[k], runs, sizeof(per_kind[k][0]),
		    compare_double);
		printf("%-18s %6s %12u %10.1f\n", name, host_kind_names[k],
		    turns, per_kind[k][runs / 2]);
	}
	qsort(all, runs, sizeof(all[0]), compare_double);
	printf("%-18s %6s %12u %10.1f\n", name, "all",
	    turns * HOST_KIND_COUNT, all[runs / 2]);
	return (true);
}

/*
 * sha256: the SHA-256 code every input identity goes through. A message
 * of 64 bytes, one block's worth, shows the cost of a hash; one of 1 MiB,
 * the size class of the microcode files the known-file table holds,
 * shows the throughput. The message is fixed pseudo-random bytes.
 */
#define SHA256_SMALL_BYTES	64
#define SHA256_LARGE_BYTES	((size_t)1 << 20)

/* The piece size of the incremental form, a typical read buffer's. */
#define SHA256_PIECE_BYTES	4096
/* The shortest calibration run, long against the clock's resolution. */
#define SHA256_CALIBRATION_NS	1000000ULL

typedef enum sha256_form {
	SHA256_ONE_SHOT,	/* cm2_sha256() over the whole message */
	SHA256_INCREMENTAL,	/* cm2_sha256_update() for each piece */
	SHA256_FORM_COUNT
} sha256_form_t;

static const char *const sha256_form_names[SHA256_FORM_COUNT] = {
	[SHA256_ONE_SHOT] = "one-shot",
	[SHA256_INCREMENTAL] = "incremental",
};

/* Hash the message once in the given form; the digest goes to the sink. */
static void
hash_message(sha256_form_t form, const uint8_t *message, size_t length,
    cm2_fastpath_set_t fastpaths)
{
	cm2_sha256_context_t sha;
	cm2_sha256_digest_t digest;

	switch (form) {
	case SHA256_ONE_SHOT:
		cm2_sha256(message, length, fastpaths, &digest);
		break;
	case SHA256_INCREMENTAL:
		cm2_sha256_begin(&sha, fastpaths);
		for (size_t done = 0; done < length;
		    done += SHA256_PIECE_BYTES) {
			size_t piece = length - done < SHA256_PIECE_BYTES ?
			    length - done : SHA256_PIECE_BYTES;

			cm2_sha256_update(&sha, message + done, piece);
		}
		cm2_sha256_end(&sha, &digest);
		break;
	case SHA256_FORM_COUNT:
		errx(1, "sha256 form %d out of range", (int)form);
	}
	timing_sink = digest.bytes[0];
}

/*
 * The median host nanoseconds of one hash of length bytes in form, over
 * runs each calibrated to take about a quarter second; *hashes is the
 * count each run made.
 */
static double
time_sha256(sha256_form_t form, const uint8_t *message, size_t length,
    cm2_fastpath_set_t fastpaths, uint32_t runs, uint64_t *hashes)
{
	uint64_t times[RUNS_MAX];
	uint64_t count = 1, start, spent;

	/* Calibrate on runs that each take at least a millisecond. */
	for (;;) {
		start = cm2_host_monotonic_ns();
		for (uint64_t i = 0; i < count; i++)
			hash_message(form, message, length, fastpaths);
		spent = cm2_host_monotonic_ns() - start;
		if (spent >= SHA256_CALIBRATION_NS)
			break;
		count *= 2;
	}
	count = count * RUN_TARGET_NS / spent + 1;

	for (uint32_t r = 0; r < runs; r++) {
		start = cm2_host_monotonic_ns();
		for (uint64_t i = 0; i < count; i++)
			hash_message(form, message, length, fastpaths);
		times[r] = cm2_host_monotonic_ns() - start;
	}
	qsort(times, runs, sizeof(times[0]), compare_u64);
	*hashes = count;
	return ((double)times[runs / 2] / (double)count);
}

/*
 * Each form over each message under the default fast paths and with
 * none: nanoseconds per hash and megabytes per second.
 */
static bool
run_sha256(const char *name, uint32_t runs)
{
	static const size_t lengths[] = {
		SHA256_SMALL_BYTES, SHA256_LARGE_BYTES
	};
	const fastpath_choice_t choices[] = {
		{ cm2_fastpath_set_default(), "default" },
		{ cm2_fastpath_set_none(), "none" },
	};
	array_gen_random_t random;
	uint8_t *message;

	message = malloc(SHA256_LARGE_BYTES);
	if (message == NULL) {
		warnx("%s: cannot allocate the message", name);
		return (false);
	}
	array_gen_seed(&random, 11);
	for (size_t i = 0; i < SHA256_LARGE_BYTES; i++)
		message[i] = (uint8_t)array_gen_below(&random, 256);

	printf("# %-14s %-12s %-10s %8s %10s %12s %10s\n", "workload", "form",
	    "fast paths", "bytes", "hashes", "ns/hash", "MB/s");
	for (int form = 0; form < SHA256_FORM_COUNT; form++) {
		for (size_t c = 0; c < CM2_NITEMS(choices); c++) {
			for (size_t l = 0; l < CM2_NITEMS(lengths); l++) {
				uint64_t hashes;
				double ns;

				ns = time_sha256((sha256_form_t)form, message,
				    lengths[l], choices[c].set, runs, &hashes);
				printf("%-16s %-12s %-10s %8zu %10" PRIu64
				    " %12.1f %10.1f\n", name,
				    sha256_form_names[form], choices[c].label,
				    lengths[l], hashes, ns,
				    (double)lengths[l] * 1e3 / ns);
			}
		}
	}
	free(message);
	return (true);
}

/* --- The FPU kernels ---------------------------------------------------- */

/*
 * The WTL3132's fields the kernels issue (fpu/wtl3132_fields.h): a
 * static field of F with Cwen- clear, so that the result writes C, and
 * a dynamic field of Aadd 1, Badd 2, Cadd 3 and no temporary, with
 * ABin the B bus for fadd and the constant 0.0 for fmac, the multiply
 * the fast path takes.
 */
#define FPU_KERNEL_STATIC(f)	((uint32_t)(f) << STATIC_F_SHIFT)
#define FPU_KERNEL_DYNAMIC(abin)					\
	((uint32_t)1 << DYNAMIC_AADD_SHIFT |				\
	    (uint32_t)2 << DYNAMIC_BADD_SHIFT |				\
	    (uint32_t)3 << DYNAMIC_CADD_SHIFT | DYNAMIC_ADST1 |		\
	    DYNAMIC_ADST0 | (uint32_t)(abin))
#define FPU_KERNEL_WORDS	4096	/* the calibration run */

/* One model over its own nodes, as SPRINT's receive and commit drive it. */
typedef struct fpu_kernel {
	fpu_config_t	 config;
	fpu_nodes_t	 nodes;
	void		*storage;
	uint32_t	*bus;
	fpu_control_t	 control, next;
	fpu_loads_t	 loads;
	uint64_t	 clock;
} fpu_kernel_t;

static void
fpu_kernel_close(fpu_kernel_t *kernel)
{
	free(kernel->storage);
	free(kernel->bus);
	bzero(kernel, sizeof(*kernel));
}

/*
 * A WTL3132 of `nodes` nodes whose registers 1 and 2 hold a and b with
 * the node's number in their low fraction bits, so lanes differ.
 */
static bool
fpu_kernel_open(fpu_kernel_t *kernel, uint32_t nodes, bool host_fast,
    uint32_t a, uint32_t b)
{
	uint32_t blocks = nodes / 32;

	bzero(kernel, sizeof(*kernel));
	kernel->storage = calloc(1, fpu_node_arrays_bytes(CM2_FPU_WTL3132,
	    blocks));
	kernel->bus = calloc(nodes, sizeof(*kernel->bus));
	if (kernel->storage == NULL || kernel->bus == NULL) {
		fpu_kernel_close(kernel);
		return (false);
	}
	fpu_node_arrays_place(CM2_FPU_WTL3132, blocks, kernel->storage,
	    &kernel->nodes);
	kernel->config.type = CM2_FPU_WTL3132;
	kernel->config.nodes = nodes;
	kernel->config.host_fast = host_fast;
	for (uint32_t n = 0; n < nodes; n++) {
		kernel->nodes.w32_reg[fpu_at(n, 32, 1)] = a | (n & 0xff);
		kernel->nodes.w32_reg[fpu_at(n, 32, 2)] = b | (n & 0xff) << 8;
	}
	return (true);
}

/* One word: settle to its clock, the receive's FPU word, the commit. */
static void
fpu_kernel_word(fpu_kernel_t *kernel, const fpu_fields_t *fp)
{
	fpu_range_t range;

	bzero(&range, sizeof(range));
	range.config = &kernel->config;
	range.nodes = kernel->nodes;
	range.count = kernel->config.nodes;
	range.control = &kernel->control;
	kernel->clock++;
	fpu_settle(&range, kernel->clock);
	range.next = &kernel->next;
	range.loads = &kernel->loads;
	fpu_word(&range, fp, kernel->clock, kernel->bus, FPU_BUS_UNDRIVEN);
	range.control = &kernel->next;
	fpu_commit(&range, kernel->clock);
	kernel->control = kernel->next;
}

/* Words dynamic words under a static field; host nanoseconds. */
static uint64_t
fpu_kernel_time(fpu_kernel_t *kernel, uint32_t static_field,
    uint32_t dynamic_field, uint64_t words)
{
	fpu_fields_t static_word = { true, false, static_field };
	fpu_fields_t dynamic_word = { false, true, dynamic_field };
	uint64_t start;

	fpu_kernel_word(kernel, &static_word);
	start = cm2_host_monotonic_ns();
	for (uint64_t i = 0; i < words; i++)
		fpu_kernel_word(kernel, &dynamic_word);
	return (cm2_host_monotonic_ns() - start);
}

/*
 * Each function over 256 and 2,048 nodes with fpu-host on and off:
 * nanoseconds per node and instruction, the median and the minimum of
 * the runs. fpu-host-kernel's operands are normal and near 1, inside
 * the fast path's domain; fpu-wrapper-kernel's are denormal, outside it.
 */
static bool
run_fpu_kernel(const char *name, uint32_t runs)
{
	static const uint32_t node_counts[] = { 256, 2048 };
	static const struct {
		const char	*name;
		uint32_t	 static_field, dynamic_field;
	} functions[] = {
		{ "fadd", FPU_KERNEL_STATIC(STATIC_F_FADD),
		    FPU_KERNEL_DYNAMIC(ABIN_B_BUS) },
		{ "fmac", FPU_KERNEL_STATIC(STATIC_F_FMAC),
		    FPU_KERNEL_DYNAMIC(ABIN_ZERO) },
	};
	bool in_domain = strcmp(name, "fpu-host-kernel") == 0;
	uint32_t a = in_domain ? 0x3f800000 : 0x00012300;
	uint32_t b = in_domain ? 0x40000000 : 0x00450000;
	uint64_t times[RUNS_MAX];

	printf("# %-18s %-5s %6s %-9s %10s %12s %12s\n", "workload", "op",
	    "nodes", "fpu-host", "words", "ns median", "ns min");
	for (size_t f = 0; f < CM2_NITEMS(functions); f++) {
		for (size_t z = 0; z < CM2_NITEMS(node_counts); z++) {
			for (int fast = 1; fast >= 0; fast--) {
				fpu_kernel_t kernel;
				uint64_t words = FPU_KERNEL_WORDS, spent;
				double per;

				if (!fpu_kernel_open(&kernel, node_counts[z],
				    fast != 0, a, b)) {
					warnx("%s: cannot allocate %u nodes",
					    name, node_counts[z]);
					return (false);
				}
				spent = fpu_kernel_time(&kernel,
				    functions[f].static_field,
				    functions[f].dynamic_field, words);
				if (spent > 0)
					words = words * RUN_TARGET_NS / spent;
				if (words < FPU_KERNEL_WORDS)
					words = FPU_KERNEL_WORDS;
				for (uint32_t r = 0; r < runs; r++)
					times[r] = fpu_kernel_time(&kernel,
					    functions[f].static_field,
					    functions[f].dynamic_field, words);
				fpu_kernel_close(&kernel);
				qsort(times, runs, sizeof(times[0]),
				    compare_u64);
				per = (double)words * node_counts[z];
				printf("%-20s %-5s %6u %-9s %10" PRIu64
				    " %12.3f %12.3f\n", name, functions[f].name,
				    node_counts[z], fast != 0 ? "on" : "off",
				    words, (double)times[runs / 2] / per,
				    (double)times[0] / per);
			}
		}
	}
	return (true);
}

/* --- The renderer ------------------------------------------------------ */

/*
 * SYSCNTL for io-render: video, the display and the overlay shown, no
 * zoom; and the scan-line table's scratch address.
 */
#define IO_RENDER_SYSCNTL	0x801au
#define IO_RENDER_TABLE		0x1000u
#define IO_RENDER_LUT		0x0400u	/* the colour tables' 777 words */
#define IO_RENDER_LUT_WORDS	777u
#define IO_RENDER_LINES		1024u
#define IO_RENDER_BLOCKS_ACROSS	160u	/* 1,280 pixels of 8 */
#define IO_RENDER_BLOCKS	(IO_RENDER_BLOCKS_ACROSS * IO_RENDER_LINES / 4)
#define IO_XFER_BUFFER(b)	((uint16_t)((b) << 6))	/* bits 7:6 */
#define IO_XFER_PLANE(p)	((uint16_t)((p) << 3))	/* bits 5:3 */
#define IO_BUFFER_OVERLAY	3u

/*
 * Plane plane of buffer buffer over every block the picture shows, two
 * serial VMEM-PORT words a block, each word from random, ANDed with a
 * second for the overlay so that about a quarter of its bits are set. A
 * serial access steps the address by 2, and OFFSET 2 keeps the step at
 * the end of each row of 65,536 accesses.
 */
static void
fill_io_plane(bench_t *bench, uint32_t buffer, uint32_t plane)
{
	issue_register_write(bench, IO_REG_XFERCNTL, (uint16_t)(IO_XFER_WRITE |
	    IO_XFER_BUFFER(buffer) | IO_XFER_PLANE(plane)));
	issue_register_write(bench, IO_REG_START, 0);
	issue_register_write(bench, IO_REG_WIDTH, 0);
	issue_register_write(bench, IO_REG_OFFSET, 2);
	issue_register_write(bench, IO_REG_XFER_GO, 0);
	for (uint32_t w = 0; w < 2 * IO_RENDER_BLOCKS; w++) {
		uint64_t bits = array_gen_next(&bench->random);

		if (buffer == IO_BUFFER_OVERLAY)
			bits &= bits >> 16;
		issue_register_write(bench, IO_REG_VMEM, (uint16_t)bits);
	}
	(void)observe_all(bench, "io-render");
}

/*
 * A machine with a board whose picture is the whole high-resolution
 * monitor, set up as TMC's library does it, through register writes:
 * line j shows row j mod 4 of the blocks from 160 (j / 4) on, every
 * pixel of red, green and blue and planes 0 to 3 of the overlay
 * pseudo-random, and the colour tables loaded by LUT-GO from
 * pseudo-random scratch words. The lines' tags are set by
 * io_render_tags().
 */
static bool
open_io_render(bench_t *bench)
{
	static const workload_t machine = {
		"io-render", BENCH_IO_BOARD, 4096, 1, false, 0, start_adds,
		next_nop, NULL, NULL
	};
	const fastpath_choice_t choice = {
		cm2_fastpath_set_default(), "default"
	};

	if (!open_bench(bench, &machine, 8192, &choice))
		return (false);
	for (uint32_t buffer = 0; buffer < IO_BUFFER_OVERLAY; buffer++) {
		for (uint32_t plane = 0; plane < 8; plane++)
			fill_io_plane(bench, buffer, plane);
	}
	for (uint32_t plane = 0; plane < 4; plane++)
		fill_io_plane(bench, IO_BUFFER_OVERLAY, plane);
	issue_register_write(bench, IO_REG_AUTOINC, IO_RENDER_LUT);
	for (uint32_t i = 0; i < IO_RENDER_LUT_WORDS; i++)
		issue_register_write(bench, IO_REG_SCRATCH,
		    (uint16_t)array_gen_next(&bench->random));
	issue_register_write(bench, IO_REG_AUTOINC, IO_RENDER_LUT);
	issue_register_write(bench, IO_REG_LUT_GO, 0);
	issue_register_write(bench, IO_REG_LOAD_START, IO_RENDER_TABLE);
	issue_register_write(bench, IO_REG_SYSCNTL, IO_RENDER_SYSCNTL);
	(void)observe_all(bench, "io-render");
	return (cm2_array_run_state(bench->machine.array) ==
	    CM2_ARRAY_RUNNING);
}

/* Every line's scan-line entry, its row's blocks under tag. */
static bool
io_render_tags(bench_t *bench, uint16_t tag)
{
	issue_register_write(bench, IO_REG_AUTOINC, IO_RENDER_TABLE);
	for (uint32_t j = 0; j < IO_RENDER_LINES; j++) {
		issue_register_write(bench, IO_REG_SCRATCH,
		    (uint16_t)(IO_RENDER_BLOCKS_ACROSS * (j / 4)));
		issue_register_write(bench, IO_REG_SCRATCH,
		    (uint16_t)((j % 4) << 10 | tag));
	}
	(void)observe_all(bench, "io-render");
	return (cm2_array_run_state(bench->machine.array) ==
	    CM2_ARRAY_RUNNING);
}

/* Host nanoseconds for count renders of the board's picture. */
static uint64_t
time_renders(const struct io_part *io, cm2_picture_t *picture,
    uint64_t count)
{
	cm2_error_t error;
	uint64_t start = cm2_host_monotonic_ns();

	for (uint64_t i = 0; i < count; i++) {
		if (io_picture_render(io, picture, &error) != CM2_OK)
			errx(1, "io-render: %s", error.message);
	}
	return (cm2_host_monotonic_ns() - start);
}

/*
 * Each form's picture rendered over and over, on one board set up once:
 * nanoseconds per picture, the median and the minimum of the runs, each
 * run about a quarter second.
 */
static bool
run_io_render(const char *name, uint32_t runs)
{
	static const struct {
		const char	*label;
		uint16_t	 tag;
	} forms[] = {
		{ "io-render/8-bit", 0x3f0 },	/* the red buffer */
		{ "io-render/24-bit", 0x000 },	/* all three */
	};
	cm2_picture_t picture = { .rgb = malloc(CM2_PICTURE_MAX_BYTES) };
	uint64_t times[RUNS_MAX];
	bench_t bench;
	bool ran = true;

	if (picture.rgb == NULL) {
		warnx("%s: cannot allocate the picture", name);
		return (false);
	}
	if (!open_io_render(&bench)) {
		warnx("%s: the board's set-up stopped", name);
		ran = false;
		goto out;
	}
	printf("# %-18s %10s %14s %14s\n", "workload", "pictures",
	    "ns median", "ns min");
	for (size_t f = 0; f < CM2_NITEMS(forms); f++) {
		const struct io_part *io;
		uint64_t count = 1, spent;

		if (!io_render_tags(&bench, forms[f].tag)) {
			warnx("%s: the board's set-up stopped", forms[f].label);
			ran = false;
			goto out;
		}
		io = array_part_settled(bench.machine.array, CM2_ARRAY_PART_IO);
		spent = time_renders(io, &picture, count);
		if (spent > 0)
			count = RUN_TARGET_NS / spent;
		if (count == 0)
			count = 1;
		for (uint32_t r = 0; r < runs; r++)
			times[r] = time_renders(io, &picture, count);
		qsort(times, runs, sizeof(times[0]), compare_u64);
		printf("%-20s %10" PRIu64 " %14.1f %14.1f\n", forms[f].label,
		    count, (double)times[runs / 2] / (double)count,
		    (double)times[0] / (double)count);
	}
out:
	array_gen_machine_destroy(&bench.machine);
	free(picture.rgb);
	return (ran);
}

static bool
workload_chosen(const char *name, int argc, char *argv[])
{
	if (argc == 0)
		return (true);
	for (int i = 0; i < argc; i++) {
		if (strcmp(argv[i], name) == 0)
			return (true);
	}
	return (false);
}

static uint32_t
parse_count(const char *text, uint32_t limit, const char *what)
{
	unsigned long long value = 0;
	char *end = NULL;

	/*
	 * Digits only: strtoull() would skip leading blanks and accept a
	 * sign behind them, negating the value.
	 */
	errno = 0;
	if (text[0] >= '0' && text[0] <= '9')
		value = strtoull(text, &end, 10);
	if (end == NULL || errno != 0 || *end != '\0' || value == 0 ||
	    value > limit)
		errx(1, "%s: %s is not a count from 1 to %u", what, text,
		    limit);
	return ((uint32_t)value);
}

static void
usage(void)
{
	fprintf(stderr, "usage: cm2-bench [-Fa] [-b bundles] [-g sequencers] "
	    "[-i image] [-n fastpath]\n"
	    "                 [-p processors] [-r runs] [-s symbols] "
	    "[workload ...]\n");
	exit(1);
}

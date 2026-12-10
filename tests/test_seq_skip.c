/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Idle skipping (src/seq/seq_skip.c) on the rig of tests/support/
 * seq_rig.c, through the loops of tests/support/seq_loops.c.
 *
 * Most cases run one program on a pair of runs: one with the case's
 * fast paths and seq-idle-skip, which skips, and one without it or
 * seq-active-skip, the reference, which steps every slot. At each limit
 * both runs must hold the same machine (seq_loops_differ()): registers,
 * memories, modeled time, budget, array state and inference record, and
 * the same slots no skip may cross. The harness's sets without
 * seq-idle-skip have nothing to pair, and those cases check only what
 * holds without a skip.
 *
 * The cases pin the summary's lifetime (including the two ways a longer
 * lifetime would fail), the number of periods a counter allows at its
 * edges, the budget's cap, each member of the slot environment changed
 * alone, the error inspection of the observed period's first slot, the
 * monitor's sticky modes, the counting word's read sets and allowlist,
 * the register list's comparison, and, as the exit criterion, random
 * loops at random limits with host traffic between the advances.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/fastpath.h>
#include <cm2/microcode.h>

#include "harness.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_skip.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/schema_random.h"
#include "support/seq_fixture.h"
#include "support/seq_loops.h"
#include "support/seq_rig.h"

#define FIELD		SEQ_LOOPS_FIELD
#define PUT		SEQ_LOOPS_PUT
#define JUMP		SEQ_LOOPS_JUMP
#define BRANCH		SEQ_LOOPS_BRANCH
#define COUNT_UP	SEQ_LOOPS_COUNT_UP
#define COUNT_DOWN	SEQ_LOOPS_COUNT_DOWN
#define LOAD		SEQ_LOOPS_LOAD

#define HEAD		0x100	/* every loop's first word */
#define ENTRY		0x110	/* the word that jumps back to the head */
#define C		37	/* the counting register */
#define LONG_LIMIT	UINT64_C(400000)	/* ticks: about 57 ms */
#define CORE_FLIPS	2000	/* random one-element changes of a core */
#define ROUTINE		0x140	/* the dispatch loop's routine */
#define WAITS_TOGETHER	2000	/* ticks: within every out-of-phase wait */

/* A pair of runs of one program: skipping, and stepping every slot. */
typedef struct pair {
	seq_loops_run_t	skipping;
	seq_loops_run_t	stepping;
} pair_t;

/* Whether the case's fast paths include idle skipping. */
static bool
skipping_on(const test_context_t *context)
{
	return (cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SEQ_IDLE_SKIP));
}

/*
 * One run with fastpaths, the array in strict mode with strict, without
 * a trace. The sequencer is never strict: it would refuse the tests'
 * control stores, which are in no known-contents table.
 */
static bool
run_open_mode(test_context_t *context, seq_loops_run_t *run,
    cm2_fastpath_set_t fastpaths, uint32_t cores, uint64_t microcycles,
    bool strict)
{
	seq_rig_params_t params = {
		.fastpaths = fastpaths,
		.cores = cores,
		.microcycles = microcycles,
		.strict = false,
		.array_strict = strict,
		.trace = false,
	};
	cm2_error_t error = { 0 };

	return (TEST_REQUIRE_STATUS(context, seq_loops_open(run, &params,
	    &error), CM2_OK, &error));
}

/* One run with fastpaths, not strict. */
static bool
run_open(test_context_t *context, seq_loops_run_t *run,
    cm2_fastpath_set_t fastpaths, uint32_t cores, uint64_t microcycles)
{
	return (run_open_mode(context, run, fastpaths, cores, microcycles,
	    false));
}

/*
 * Open the pair, the skipping run with the fast paths skipping, the
 * arrays in strict mode with strict, and install program in both. False,
 * with nothing open, when the case's fast paths have no seq-idle-skip to
 * pair. The stepping run has neither skipping fast path, so that it
 * steps every slot.
 */
static bool
pair_open_sets(test_context_t *context, pair_t *pair,
    cm2_fastpath_set_t skipping, uint32_t cores, uint64_t microcycles,
    bool strict, const seq_loops_program_t *program)
{
	cm2_fastpath_set_t stepping;

	if (!skipping_on(context))
		return (false);
	stepping = cm2_fastpath_set_without(cm2_fastpath_set_without(
	    context->fastpaths, CM2_FASTPATH_SEQ_IDLE_SKIP),
	    CM2_FASTPATH_SEQ_ACTIVE_SKIP);
	if (!run_open_mode(context, &pair->skipping, skipping, cores,
	    microcycles, strict))
		return (false);
	if (!run_open_mode(context, &pair->stepping, stepping, cores,
	    microcycles, strict)) {
		seq_loops_close(&pair->skipping);
		return (false);
	}
	seq_loops_install(&pair->skipping, program);
	seq_loops_install(&pair->stepping, program);
	return (true);
}

/*
 * Open the pair with the case's fast paths skipping, so that idle
 * skipping runs beside the case's seq-active-skip, which takes the
 * periods idle skipping refuses.
 */
static bool
pair_open_mode(test_context_t *context, pair_t *pair, uint32_t cores,
    uint64_t microcycles, bool strict, const seq_loops_program_t *program)
{
	return (pair_open_sets(context, pair, context->fastpaths, cores,
	    microcycles, strict, program));
}

/* Open the pair, not strict, and install program in both. */
static bool
pair_open(test_context_t *context, pair_t *pair, uint32_t cores,
    uint64_t microcycles, const seq_loops_program_t *program)
{
	return (pair_open_mode(context, pair, cores, microcycles, false,
	    program));
}

/*
 * Open the pair, not strict, with idle skipping alone in the skipping
 * run: for the cases that pin a clause of idle skipping, whose refused
 * periods seq-active-skip would take.
 */
static bool
pair_open_idle_alone(test_context_t *context, pair_t *pair, uint32_t cores,
    uint64_t microcycles, const seq_loops_program_t *program)
{
	return (pair_open_sets(context, pair, cm2_fastpath_set_without(
	    context->fastpaths, CM2_FASTPATH_SEQ_ACTIVE_SKIP), cores,
	    microcycles, false, program));
}

static void
pair_close(pair_t *pair)
{
	seq_loops_close(&pair->skipping);
	seq_loops_close(&pair->stepping);
}

/*
 * Advance both runs to limit_tick and require the same end and the same
 * machine. Returns whether both advanced and agree.
 */
static bool
pair_advance(test_context_t *context, pair_t *pair, uint64_t limit_tick,
    const char *what)
{
	cm2_error_t error_a = { 0 }, error_b = { 0 };
	seq_rig_end_t end_a, end_b;
	const char *differs;

	if (!TEST_REQUIRE_STATUS(context, seq_loops_advance(&pair->skipping,
	    limit_tick, &end_a, &error_a), CM2_OK, &error_a) ||
	    !TEST_REQUIRE_STATUS(context, seq_loops_advance(&pair->stepping,
	    limit_tick, &end_b, &error_b), CM2_OK, &error_b))
		return (false);
	differs = seq_loops_differ(&pair->skipping, &pair->stepping);
	return (TEST_REQUIRE(context, end_a == end_b && differs == NULL,
	    "%s, at tick %llu: the runs end %d and %d; they differ in %s",
	    what, (unsigned long long)limit_tick, (int)end_a, (int)end_b,
	    differs != NULL ? differs : "nothing"));
}

/* Whether a clause or rule note begins with prefix. */
static bool
note_is(const char *note, const char *prefix)
{
	return (note != NULL && strncmp(note, prefix, strlen(prefix)) == 0);
}

/*
 * The plain self-loop: one idle word at HEAD jumping to itself, the core
 * started there. Its first slot names the head and its second completes
 * a period of one slot with no counter, so every later period is
 * skipped up to the limit.
 */
static void
self_loop(seq_loops_program_t *program)
{
	bzero(program, sizeof(*program));
	PUT(program, 0, HEAD, JUMP(HEAD));
	(void)seq_loops_start(program, 0, HEAD);
}

static void
test_self_loop(test_context_t *context)
{
	static const uint64_t limits[] = { 3, 9, 225, 1000, 5555, LONG_LIMIT };
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	pair_t pair;

	self_loop(&program);
	if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED, &program))
		return;
	for (size_t i = 0; i < CM2_NITEMS(limits); i++) {
		if (!pair_advance(context, &pair, limits[i], "the self-loop"))
			break;
	}
	tally = &pair.skipping.tally;
	TEST_CHECK(context, tally->made == 1 && tally->ended == 0 &&
	    tally->refused == 0, "one summary, never ended: made %llu, ended "
	    "%llu, refused %llu", (unsigned long long)tally->made,
	    (unsigned long long)tally->ended,
	    (unsigned long long)tally->refused);
	TEST_CHECK(context, tally->skips > 0 && tally->skipped_slots >
	    100 * tally->slots, "the run skips most slots: %llu stepped, %llu "
	    "skipped", (unsigned long long)tally->slots,
	    (unsigned long long)tally->skipped_slots);
	pair_close(&pair);
}

/*
 * The dispatch loop: a call at HEAD through the dispatch register, which
 * holds ROUTINE, carrying WCS-SP-4 with marked, a routine that returns,
 * and a jump back at HEAD + 1. It pops no FIFO, so with the mark it
 * differs from an idle loop only in the start of a macroinstruction.
 */
static void
dispatch_loop(seq_loops_program_t *program, bool marked)
{
	bzero(program, sizeof(*program));
	PUT(program, 0, HEAD, FIELD(SEQ_I, MICROWORD_SEQ_I_CJS),
	    FIELD(INVT_BR, 1),
	    FIELD(BR_BUS_SRC_SEL, MICROWORD_BR_BUS_SRC_SEL_DISPATCH),
	    FIELD(WCS_SP_4, marked ? 1 : 0));
	PUT(program, 0, ROUTINE, FIELD(SEQ_I, MICROWORD_SEQ_I_CRTN),
	    FIELD(INVT_BR, 1));
	PUT(program, 0, HEAD + 1, JUMP(HEAD));
	seq_loops_start(program, 0, HEAD)->dispatch = ROUTINE;
}

/*
 * Without the mark the dispatch loop is idle and skipped. With it every
 * call starts a macroinstruction, an effect no skip passes: the skipping
 * run skips no period and counts every call, one each 3 slots, as the
 * stepping run does (seq_loops_differ() compares the counts and the
 * ring), and the newest code is ROUTINE.
 */
static void
test_marked_dispatch(test_context_t *context)
{
	static const uint64_t limits[] = { 9, 225, 5555, LONG_LIMIT };
	seq_loops_program_t program;
	const seq_observed_t *observed;
	const seq_loops_tally_t *tally;
	pair_t pair;

	for (int marked = 0; marked <= 1; marked++) {
		dispatch_loop(&program, marked != 0);
		if (!pair_open_idle_alone(context, &pair, 1,
		    CM2_BUDGET_UNLIMITED, &program))
			return;
		for (size_t i = 0; i < CM2_NITEMS(limits); i++) {
			if (!pair_advance(context, &pair, limits[i],
			    marked ? "the marked dispatch loop" :
			    "the unmarked dispatch loop"))
				break;
		}
		tally = &pair.skipping.tally;
		observed = seq_core_observed(pair.skipping.rig.seq, 0);
		if (!marked) {
			TEST_CHECK(context, tally->periods > 0 &&
			    observed->macros == 0, "unmarked: %llu periods "
			    "skipped, %llu macroinstructions",
			    (unsigned long long)tally->periods,
			    (unsigned long long)observed->macros);
		} else {
			TEST_CHECK(context, tally->periods == 0, "marked: "
			    "%llu periods skipped",
			    (unsigned long long)tally->periods);
			TEST_CHECK(context, tally->slots > 3 &&
			    observed->macros == (tally->slots + 2) / 3,
			    "marked: %llu macroinstructions in %llu slots",
			    (unsigned long long)observed->macros,
			    (unsigned long long)tally->slots);
			TEST_CHECK(context, observed->macro_code[
			    (observed->macros - 1) % CM2_SEQ_MACROS_RECENT] ==
			    ROUTINE, "marked: the newest code is not ROUTINE");
		}
		pair_close(&pair);
	}
}

/*
 * The blinking display's counted wait, in three idle words at HEAD: the
 * first synchronizes, the second counts register C down, the third
 * branches back while the result is not zero. ENTRY, a word of the same
 * timing and datapath as the third, enters it from above, naming the
 * head with C at count; the exit at HEAD + 3 loops on itself.
 */
static void
counted_wait(seq_loops_program_t *program, uint32_t count)
{
	seq_core_t *registers;

	bzero(program, sizeof(*program));
	PUT(program, 0, HEAD, FIELD(SYNC_CNTL, 1));
	PUT(program, 0, HEAD + 1, COUNT_DOWN(C), FIELD(SYNC_CNTL, 1));
	PUT(program, 0, HEAD + 2, BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, 1, HEAD));
	PUT(program, 0, HEAD + 3, JUMP(HEAD + 3));
	PUT(program, 0, ENTRY, JUMP(HEAD));
	registers = seq_loops_start(program, 0, ENTRY);
	registers->reg[C] = count;
}

/*
 * With C at 1,000 on entry, the observed period leaves 999, which
 * allows 998 further periods; the last count's period is stepped and
 * exits. The skipping run steps the entry, the observed period, the
 * exiting period and the exit's own loop, and skips 998 periods.
 */
static void
test_counted_wait(test_context_t *context)
{
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	pair_t pair;

	counted_wait(&program, 1000);
	if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED, &program))
		return;
	(void)pair_advance(context, &pair, 2000, "the wait, part way");
	(void)pair_advance(context, &pair, LONG_LIMIT, "the wait, done");
	tally = &pair.skipping.tally;
	TEST_CHECK(context, seq_core(pair.skipping.rig.seq, 0)->reg[C] == 0,
	    "the wait counted down to 0, not %u",
	    (unsigned int)seq_core(pair.skipping.rig.seq, 0)->reg[C]);
	TEST_CHECK(context, tally->made >= 1 && note_is(tally->last_ended,
	    "a stepped slot left the log"), "the exit ends the summary");
	pair_close(&pair);
	(void)tally;
}

/*
 * Four sequencers, each a group of its own, each in the counted wait of
 * counted_wait() with its own count, entered at a phase of its own: core
 * x starts at start[x], so that the cores branch back in different slots
 * and, in every slot, some core's next word is the one after its
 * counting word. This is the shape the four sequencers of a released
 * gang run (design-sequencer.md 6.9, "Cores out of phase").
 */
static void
phased_waits(seq_loops_program_t *program, const uint32_t count[4],
    const uint16_t start[4])
{
	seq_core_t *registers;

	bzero(program, sizeof(*program));
	for (uint32_t x = 0; x < 4; x++) {
		PUT(program, x, HEAD, FIELD(SYNC_CNTL, 1));
		PUT(program, x, HEAD + 1, COUNT_DOWN(C),
		    FIELD(SYNC_CNTL, 1));
		PUT(program, x, HEAD + 2,
		    BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, 1, HEAD));
		PUT(program, x, HEAD + 3, JUMP(HEAD + 3));
		PUT(program, x, ENTRY, JUMP(HEAD));
	}
	for (uint32_t x = 0; x < 4; x++) {
		registers = seq_loops_start(program, x, start[x]);
		registers->reg[C] = count[x];
	}
}

/*
 * The counted waits of four sequencers out of phase are skipped, as
 * stepping runs them, bit for bit and tick for tick: through each
 * core's exit while the others still wait, and with a count above 2^31
 * whose results cross the sign of the latched status in a core whose
 * counting word ends the period. Every count is at least 1,000, so every
 * core still waits at WAITS_TOGETHER, by when hundreds of periods are
 * skipped; a head named only by a branch back in every core would
 * never be named, since no slot branches back in every core.
 */
static void
test_counted_waits_out_of_phase(test_context_t *context)
{
	static const uint16_t start[4] = { HEAD, HEAD + 1, HEAD + 2, ENTRY };
	static const uint32_t counts[][4] = {
		{ 1000, 1500, 2000, 2500 },
		{ 2500, 2000, 1500, 1000 },
		{ 1000, UINT32_C(0x80000000) + 600, 3000, 1800 },
	};
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	pair_t pair;

	for (size_t i = 0; i < CM2_NITEMS(counts); i++) {
		phased_waits(&program, counts[i], start);
		if (!pair_open_idle_alone(context, &pair, 4,
		    CM2_BUDGET_UNLIMITED, &program))
			return;
		tally = &pair.skipping.tally;
		if (pair_advance(context, &pair, WAITS_TOGETHER,
		    "the waits out of phase, every core waiting"))
			TEST_CHECK(context, tally->periods >= 100,
			    "counts %zu: %llu periods skipped in %llu stepped "
			    "slots while every core waits; last refusal %s",
			    i, (unsigned long long)tally->periods,
			    (unsigned long long)tally->slots,
			    tally->last_refused != NULL ?
			    tally->last_refused : "none");
		for (uint64_t limit = WAITS_TOGETHER + 1001;
		    limit < 40000; limit += 3001) {
			if (!pair_advance(context, &pair, limit,
			    "the waits out of phase, cores leaving"))
				break;
		}
		pair_close(&pair);
	}
}

/* A trace sink's one required hook, which keeps nothing. */
static void
sink_begin(void *self, const cm2_array_t *array)
{
	(void)self;
	(void)array;
}

/*
 * An array trace sink refuses the array's audit, and so every active
 * summary, but not an idle one: the counted wait and the exit's
 * self-loop are skipped under a trace as without one, with
 * seq-active-skip on or off.
 */
static void
test_counted_wait_traced(test_context_t *context)
{
	cm2_array_trace_sink_t sink = { .begin = sink_begin };
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	cm2_error_t error = { 0 };
	pair_t pair;

	counted_wait(&program, 1000);
	if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED, &program))
		return;
	if (TEST_REQUIRE_STATUS(context, cm2_array_trace_attach(
	    pair.skipping.rig.array, &sink, &error), CM2_OK, &error))
		(void)pair_advance(context, &pair, LONG_LIMIT,
		    "the wait under a trace");
	tally = &pair.skipping.tally;
	TEST_CHECK(context, tally->periods >= 998 &&
	    tally->active_periods == 0, "the wait's 998 further periods and "
	    "the exit's are skipped idle, not %llu (%llu active); last "
	    "refusal %s",
	    (unsigned long long)tally->periods,
	    (unsigned long long)tally->active_periods,
	    tally->last_refused != NULL ? tally->last_refused : "none");
	pair_close(&pair);
}

/*
 * The array's strict mode marks every bundle may_stop, idle ones
 * included, though an idle bundle declares no stop, so a skip must not
 * read the mark as a stop.
 *
 * No loop reaches a summary in strict mode today: every loop branches
 * back, every taken branch records the over-recorded inference
 * seq-branch-timing (design-sequencer.md section 6.13), and a strict
 * array stops there. The pairs of the self-loop and the counted wait
 * stop at the first loop-back, alike. The skip itself is then checked on
 * a summary written into the skipper by hand: the self-loop's one idle
 * slot, at a head no slot has run yet.
 */
static void
test_strict_mode(test_context_t *context)
{
	seq_environment_view_t view;
	seq_loops_program_t program;
	seq_skipper_t *skipper;
	seq_loops_run_t run;
	cm2_error_t error = { 0 };
	uint64_t periods = 0;
	pair_t pair;

	for (int wait = 0; wait < 2; wait++) {
		if (wait)
			counted_wait(&program, 1000);
		else
			self_loop(&program);
		if (!pair_open_mode(context, &pair, 1, CM2_BUDGET_UNLIMITED,
		    true, &program))
			return;
		(void)pair_advance(context, &pair, LONG_LIMIT, "strict mode");
		TEST_CHECK(context,
		    cm2_array_run_state(pair.skipping.rig.array) ==
		    CM2_ARRAY_STOPPED && pair.skipping.tally.made == 0, "the %s "
		    "stops at its first loop-back in strict mode",
		    wait ? "counted wait" : "self-loop");
		pair_close(&pair);
	}

	self_loop(&program);
	if (!run_open_mode(context, &run, context->fastpaths, 1,
	    CM2_BUDGET_UNLIMITED, true))
		return;
	seq_loops_install(&run, &program);
	skipper = seq_skipper(run.rig.seq);
	bzero(skipper, sizeof(*skipper));
	skipper->phase = SEQ_SKIP_SUMMARIZED;
	skipper->cores = 0x1;
	skipper->head[0] = HEAD;
	seq_environment_view(run.rig.seq, run.rig.timing.pending,
	    &run.rig.route, &view);
	seq_environment_capture(&view, &skipper->head_environment);
	skipper->host_generation = *view.host_generation;
	skipper->summary.period = 1;
	skipper->summary.bundles[0].clocked = 0x1;
	skipper->summary.timing[0][0] = run.rig.timing.pending[0];
	skipper->summary.address[0][0] = HEAD;
	TEST_CHECK_STATUS(context, seq_loops_skip(&run, 1000, &periods, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, periods > 0 &&
	    cm2_array_run_state(run.rig.array) == CM2_ARRAY_RUNNING, "a strict "
	    "array repeats idle bundles marked may_stop: %llu periods",
	    (unsigned long long)periods);
	seq_loops_close(&run);
}

/*
 * The exit criterion: random loops at random limits, with host traffic
 * between the advances, on one core, on two cores whose identical
 * programs run as a gang and alone, and on a gang of four.
 */
#define LOOP_TRIALS	10
#define LOOP_ADVANCES	12

/* Host traffic between advances: a register or the input FIFO. */
static void
set_count(seq_core_t *registers, uint64_t value)
{
	registers->reg[C] = (uint32_t)value;
}

static void
set_monitor(seq_core_t *registers, uint64_t value)
{
	registers->pm_mode = (seq_pm_mode_t)(value % (SEQ_PM_REFRESHES + 1));
}

static void
host_traffic(test_context_t *context, pair_t *pair, uint64_t *rng,
    uint32_t cores)
{
	uint64_t choice = seq_fixture_random(rng) % 8;
	uint64_t value = seq_fixture_random(rng) % 600;
	uint32_t core = (uint32_t)(seq_fixture_random(rng) % cores);
	cm2_seq_outcome_t a, b;

	switch (choice) {
	case 0:
		seq_loops_host_write(&pair->skipping, core, set_count, value);
		seq_loops_host_write(&pair->stepping, core, set_count, value);
		break;
	case 1:
		seq_loops_host_write(&pair->skipping, core, set_monitor, value);
		seq_loops_host_write(&pair->stepping, core, set_monitor, value);
		break;
	case 2:
		a = seq_loops_host_push(&pair->skipping, core, (uint32_t)value);
		b = seq_loops_host_push(&pair->stepping, core, (uint32_t)value);
		TEST_CHECK(context, a == b, "the pushes' outcomes %d and %d",
		    (int)a, (int)b);
		break;
	default:
		break;
	}
}

static void
loop_trial(test_context_t *context, uint32_t cores, bool gang, uint64_t seed,
    seq_loops_tally_t *total)
{
	seq_loops_program_t program;
	uint64_t rng = seed, limit = 0;
	char what[64];
	pair_t pair;

	bzero(&program, sizeof(program));
	for (uint32_t x = 0; x < cores; x++) {
		uint64_t core_rng = seed;	/* every core the same program */

		seq_loops_random_program(&core_rng, x, &program);
	}
	if (!pair_open(context, &pair, cores, CM2_BUDGET_UNLIMITED, &program))
		return;
	if (gang) {
		for (uint32_t x = 0; x < cores; x++) {
			pair.skipping.rig.route.group[x] =
			    (uint8_t)((1u << cores) - 1);
			pair.stepping.rig.route.group[x] =
			    (uint8_t)((1u << cores) - 1);
		}
	}
	for (uint32_t n = 0; n < LOOP_ADVANCES; n++) {
		limit += 1 + seq_fixture_random(&rng) %
		    (n % 4 == 3 ? 40000 : 3000);
		(void)snprintf(what, sizeof(what), "%u cores%s, seed %llu",
		    (unsigned int)cores, gang ? " (gang)" : "",
		    (unsigned long long)seed);
		if (!pair_advance(context, &pair, limit, what))
			break;
		if (seq_running_mask(pair.skipping.rig.seq) == 0 ||
		    seq_stop_record(pair.skipping.rig.seq) != NULL)
			break;
		host_traffic(context, &pair, &rng, cores);
	}
	total->skips += pair.skipping.tally.skips;
	total->periods += pair.skipping.tally.periods;
	total->made += pair.skipping.tally.made;
	total->ended += pair.skipping.tally.ended;
	total->refused += pair.skipping.tally.refused;
	pair_close(&pair);
}

static void
test_loops_pair(test_context_t *context)
{
	/*
	 * The gang of four keeps a tally of its own, so that the case fails
	 * if its trials never skip while the smaller machines' trials do:
	 * a differential that skips nothing compares stepping with itself.
	 */
	seq_loops_tally_t total, gang_of_four;

	if (!skipping_on(context))
		return;
	bzero(&total, sizeof(total));
	bzero(&gang_of_four, sizeof(gang_of_four));
	for (uint64_t trial = 0; trial < LOOP_TRIALS; trial++) {
		uint64_t seed = UINT64_C(0x9e3779b97f4a7c15) * (trial + 1);

		loop_trial(context, 1, false, seed, &total);
		loop_trial(context, 2, true, seed ^ 1, &total);
		loop_trial(context, 2, false, seed ^ 2, &total);
		loop_trial(context, 4, true, seed ^ 3, &gang_of_four);
	}
	TEST_CHECK(context, total.skips > 0 && total.made > 0 &&
	    total.ended > 0 && total.refused > 0, "the trials skip, make, end "
	    "and refuse: %llu skips, %llu made, %llu ended, %llu refused",
	    (unsigned long long)total.skips, (unsigned long long)total.made,
	    (unsigned long long)total.ended, (unsigned long long)total.refused);
	TEST_CHECK(context, gang_of_four.skips > 0, "the gang of four skips: "
	    "%llu skips, %llu made, %llu ended, %llu refused",
	    (unsigned long long)gang_of_four.skips,
	    (unsigned long long)gang_of_four.made,
	    (unsigned long long)gang_of_four.ended,
	    (unsigned long long)gang_of_four.refused);
}

/*
 * A word whose BREAKPOINT bit holds the core that chooses it: an exit
 * that halts the run, so nothing after a loop skips or steps.
 */
#define HALT		FIELD(BREAKPOINT, 1)
#define EXIT		0x180	/* a loop's exit, which halts */

/* Run one slot through the scheduler, without skipping, tallied. */
static bool
step(test_context_t *context, seq_loops_run_t *run, seq_slot_result_t *result)
{
	cm2_error_t error = { 0 };

	return (TEST_REQUIRE_STATUS(context, seq_loops_step(run, result,
	    &error), CM2_OK, &error) && TEST_REQUIRE(context,
	    result->outcome == SEQ_RAN, "the slot runs"));
}

/* Apply the summary up to limit_tick, tallied; the periods skipped. */
static uint64_t
skip(test_context_t *context, seq_loops_run_t *run, uint64_t limit_tick)
{
	cm2_error_t error = { 0 };
	uint64_t periods = 0;

	TEST_CHECK_STATUS(context, seq_loops_skip(run, limit_tick, &periods,
	    &error), CM2_OK, &error);
	return (periods);
}

/*
 * The core comparison with an exemption: a core differing from another
 * in one element alone, drawn by schema_flip() over seq_core_fields[],
 * is reported different at that element's path, unless the exemption
 * names it: one register of the 2901 file and the monitor's count, each
 * also flipped on purpose.
 */
static void
test_core_exemption(test_context_t *context)
{
	const seq_core_exempt_t exempt = { .reg = 5, .pm_count = true };
	schema_rng_t walk_rng = { .state = 0x5eed };
	const schema_walk_t walk = { .rng = &walk_rng,
	    .draw = SCHEMA_DRAW_RANDOM };
	cm2_schema_difference_t difference;
	schema_flipped_t flipped;
	uint64_t rng = 0x5eed;
	seq_core_t a, b;
	bool exempted;

	seq_fixture_random_core(&rng, SEQ_RIG_SCRATCH_WORDS, true, &a);
	TEST_CHECK(context, !seq_core_differs_exempt(&a, &a, NULL, NULL),
	    "a core equals itself");
	for (uint32_t trial = 0; trial < CORE_FLIPS + 2; trial++) {
		b = a;
		if (trial == CORE_FLIPS) {
			b.reg[exempt.reg] ^= 1;
			(void)snprintf(flipped.path, sizeof(flipped.path),
			    "reg[%d]", exempt.reg);
		} else if (trial == CORE_FLIPS + 1) {
			b.pm_count ^= 1;
			(void)snprintf(flipped.path, sizeof(flipped.path),
			    "pm_count");
		} else if (!TEST_REQUIRE(context, schema_flip(&walk,
		    seq_core_fields, SEQ_CORE_FIELD_COUNT, &b, &flipped),
		    "nothing to flip"))
			break;
		TEST_CHECK(context, seq_core_differs_exempt(&a, &b, NULL,
		    &difference) && strcmp(difference.path, flipped.path) ==
		    0, "a change of %s alone is reported at %s", flipped.path,
		    difference.path);
		exempted = strcmp(flipped.path, "pm_count") == 0 ||
		    strcmp(flipped.path, "reg[5]") == 0;
		TEST_CHECK(context, seq_core_differs_exempt(&a, &b, &exempt,
		    NULL) != exempted, "under the exemption a change of %s is "
		    "%s", flipped.path, exempted ? "reported" : "missed");
	}
}

/*
 * The environment's capture and comparison over its whole list: a
 * pending record, the route, the host generation and a core's register
 * each differ alone, and a core's exemption leaves out its counting
 * register and monitor count.
 */
static void
test_environment_compare(test_context_t *context)
{
	seq_core_exempt_t none[CM2_ARRAY_MAX_SECTIONS];
	seq_core_exempt_t exempt[CM2_ARRAY_MAX_SECTIONS];
	seq_loops_program_t program;
	seq_environment_t captured, changed;
	seq_environment_view_t view;
	seq_loops_run_t run;
	seq_rig_t *rig = &run.rig;
	const char *differs;

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		none[x].reg = -1;
		none[x].pm_count = false;
	}
	bcopy(none, exempt, sizeof(exempt));
	self_loop(&program);
	if (!run_open(context, &run, context->fastpaths, 2,
	    CM2_BUDGET_UNLIMITED))
		return;
	seq_loops_install(&run, &program);
	seq_environment_view(rig->seq, rig->timing.pending, &rig->route, &view);
	seq_environment_capture(&view, &captured);
	TEST_CHECK(context, seq_environment_matches(&captured, &view, none) ==
	    NULL, "the captured environment matches");

	rig->timing.pending[1].clk_cntl = MICROWORD_CLK_CNTL_6_TICK;
	differs = seq_environment_matches(&captured, &view, none);
	TEST_CHECK(context, note_is(differs, "pending"), "a pending record "
	    "differs: %s", differs != NULL ? differs : "none");
	rig->timing.pending[1] = captured.pending[1];

	rig->route.write_group[2] = 1;
	differs = seq_environment_matches(&captured, &view, none);
	TEST_CHECK(context, note_is(differs, "route"), "the route differs: %s",
	    differs != NULL ? differs : "none");
	rig->route = captured.route;

	changed = captured;
	changed.core[1].q ^= 1;
	differs = seq_environment_matches(&changed, &view, none);
	TEST_CHECK(context, note_is(differs, "core"), "a core's register "
	    "differs: %s", differs != NULL ? differs : "none");

	changed = captured;
	changed.core[0].reg[C] += 1;
	changed.core[0].pm_count = 7;
	exempt[0].reg = C;
	exempt[0].pm_count = true;
	TEST_CHECK(context, note_is(seq_environment_matches(&changed, &view,
	    none), "core") && seq_environment_matches(&changed, &view,
	    exempt) == NULL, "the exemption leaves out the counting register "
	    "and the monitor's count");

	(void)seq_host_generation_advance(rig->seq);
	differs = seq_environment_matches(&captured, &view, none);
	TEST_CHECK(context, note_is(differs, "host_generation"), "the host "
	    "generation differs: %s", differs != NULL ? differs : "none");
	seq_loops_close(&run);
}

/*
 * K_c for both senses of the test at the edges of the count: a loop
 * that ran with c1 nonzero exits when the result reaches 0, one that
 * ran with c1 zero exits in the first further period.
 */
static void
test_repeats(test_context_t *context)
{
	static const struct {
		seq_count_t	count;
		uint32_t	c1;
		uint64_t	repeats;
	} cases[] = {
		{ SEQ_COUNT_DOWN, 0, 0 },
		{ SEQ_COUNT_UP, 0, 0 },
		{ SEQ_COUNT_DOWN, 1, 0 },
		{ SEQ_COUNT_DOWN, 2, 1 },
		{ SEQ_COUNT_DOWN, UINT32_MAX, UINT32_MAX - 1 },
		{ SEQ_COUNT_UP, 1, UINT32_MAX - 1 },
		{ SEQ_COUNT_UP, 2, UINT32_MAX - 2 },
		{ SEQ_COUNT_UP, UINT32_MAX, 0 },
		{ SEQ_COUNT_UP, UINT32_MAX - 1, 1 },
		/* The blinking display's wait after its observed period. */
		{ SEQ_COUNT_DOWN, 119998, 119997 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		uint64_t repeats = seq_skip_repeats(cases[i].count,
		    cases[i].c1);

		TEST_CHECK(context, repeats == cases[i].repeats, "counting %s "
		    "from c1 = %u repeats %llu periods, not %llu",
		    cases[i].count == SEQ_COUNT_UP ? "up" : "down",
		    (unsigned int)cases[i].c1, (unsigned long long)repeats,
		    (unsigned long long)cases[i].repeats);
	}
}

/*
 * K_last at the edges of the count: the further results keep c1's
 * status while they are neither 0 nor across bit 31, and counting down
 * from 2^32 - 1 keeps none, since the count that left c1 started at 0
 * and alone cleared the carry.
 */
static void
test_status_repeats(test_context_t *context)
{
	static const struct {
		seq_count_t	count;
		uint32_t	c1;
		uint64_t	repeats;
	} cases[] = {
		{ SEQ_COUNT_UP, 0, 0 },
		{ SEQ_COUNT_UP, 1, 0x7ffffffe },
		{ SEQ_COUNT_UP, 0x7ffffffe, 1 },
		{ SEQ_COUNT_UP, 0x7fffffff, 0 },
		{ SEQ_COUNT_UP, 0x80000000, 0x7fffffff },
		{ SEQ_COUNT_UP, 0x80000001, 0x7ffffffe },
		{ SEQ_COUNT_UP, UINT32_MAX - 1, 1 },
		{ SEQ_COUNT_UP, UINT32_MAX, 0 },
		{ SEQ_COUNT_DOWN, 0, 0 },
		{ SEQ_COUNT_DOWN, 1, 0 },
		{ SEQ_COUNT_DOWN, 2, 1 },
		{ SEQ_COUNT_DOWN, 0x7fffffff, 0x7ffffffe },
		{ SEQ_COUNT_DOWN, 0x80000000, 0 },
		{ SEQ_COUNT_DOWN, 0x80000001, 1 },
		{ SEQ_COUNT_DOWN, UINT32_MAX - 1, 0x7ffffffe },
		{ SEQ_COUNT_DOWN, UINT32_MAX, 0 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		uint64_t repeats = seq_skip_status_repeats(cases[i].count,
		    cases[i].c1);

		TEST_CHECK(context, repeats == cases[i].repeats, "counting %s "
		    "from c1 = 0x%x keeps its status %llu periods, not %llu",
		    cases[i].count == SEQ_COUNT_UP ? "up" : "down",
		    (unsigned int)cases[i].c1, (unsigned long long)repeats,
		    (unsigned long long)cases[i].repeats);
	}
}

/*
 * The counted loop of the K_c edges: HEAD counts C in direction up or
 * down, HEAD + 1 branches back on the zero test, inverted with invert,
 * and falls through to a halt. ENTRY enters it with C one count before
 * c1, so that the observed period leaves c1.
 */
static void
edge_loop(seq_loops_program_t *program, bool up, uint32_t invert, uint32_t c1)
{
	seq_core_t *registers;

	bzero(program, sizeof(*program));
	if (up)
		PUT(program, 0, HEAD, COUNT_UP(C));
	else
		PUT(program, 0, HEAD, COUNT_DOWN(C));
	PUT(program, 0, HEAD + 1, BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, invert,
	    HEAD));
	PUT(program, 0, HEAD + 2, HALT);
	PUT(program, 0, ENTRY, JUMP(HEAD));
	registers = seq_loops_start(program, 0, ENTRY);
	registers->reg[C] = up ? c1 - 1 : c1 + 1;
}

/*
 * Each sense of the test, each direction and c1 at 0, 1, 2 and 2^32 - 1:
 * the observed period keeps the loop only when its test read the sense
 * that loops, and then the skipping run skips exactly K_c periods, or as
 * many as the limits allow, and agrees with stepping at each limit.
 */
static void
test_k_edges(test_context_t *context)
{
	static const uint32_t edges[] = { 0, 1, 2, UINT32_MAX };
	static const uint64_t limits[] = { 40, 700, 30000, LONG_LIMIT };
	seq_loops_program_t program;
	const seq_loops_tally_t *tally;
	uint64_t repeats;
	char what[64];
	pair_t pair;

	for (uint32_t invert = 0; invert < 2; invert++) {
		for (uint32_t up = 0; up < 2; up++) {
			for (size_t e = 0; e < CM2_NITEMS(edges); e++) {
				/* invert 1 loops while the result is not 0 */
				bool loops = (invert == 1) == (edges[e] != 0);

				edge_loop(&program, up, invert, edges[e]);
				if (!pair_open(context, &pair, 1,
				    CM2_BUDGET_UNLIMITED, &program))
					return;
				(void)snprintf(what, sizeof(what), "counting %s "
				    "to c1 = %u, invert %u", up ? "up" : "down",
				    (unsigned int)edges[e], (unsigned int)invert);
				for (size_t i = 0; i < CM2_NITEMS(limits); i++) {
					if (!pair_advance(context, &pair,
					    limits[i], what))
						break;
				}
				tally = &pair.skipping.tally;
				repeats = loops ? seq_skip_repeats(up ?
				    SEQ_COUNT_UP : SEQ_COUNT_DOWN, edges[e]) : 0;
				TEST_CHECK(context, tally->made == (loops ? 1 :
				    0), "%s: %llu summaries", what,
				    (unsigned long long)tally->made);
				TEST_CHECK(context, repeats > 1000 ?
				    tally->periods > 1000 : tally->periods ==
				    repeats, "%s: %llu periods skipped, K_c %llu",
				    what, (unsigned long long)tally->periods,
				    (unsigned long long)repeats);
				pair_close(&pair);
			}
		}
	}
}

/*
 * A one-word counted self-loop, whose counting word is its period's
 * last, at the edges of K_last: ENTRY counts register D from start in
 * the same direction as HEAD counts C from start, and jumps to HEAD,
 * naming it with the status the first count of C latches too, so the
 * observed period repeats the head's status and leaves C at
 * start + delta. Each run skips as stepping runs it at every limit:
 * counting down from 0 leaves the carry clear only at the head, and
 * the other starts put c1 at 0, 1 or the sign bit's edges.
 */
static void
test_last_count_edges(test_context_t *context)
{
	static const struct {
		bool		up;
		uint32_t	start;
	} cases[] = {
		{ false, 0 },
		{ false, 1 },
		{ false, 2 },
		{ false, 0x80000000 },
		{ false, 0x80000001 },
		{ false, 0x80000002 },
		{ true, 0x7ffffffd },
		{ true, 0x7ffffffe },
		{ true, 0x7fffffff },
		{ true, 0xfffffffe },
		{ true, UINT32_MAX },
		{ true, 0 },
	};
	static const uint64_t limits[] = { 3, 9, 225, 1000, 5555 };
	const uint8_t D = C + 1;
	seq_loops_program_t program;
	seq_core_t *registers;
	char what[64];
	pair_t pair;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		bzero(&program, sizeof(program));
		if (cases[i].up) {
			PUT(&program, 0, HEAD, COUNT_UP(C), JUMP(HEAD));
			PUT(&program, 0, ENTRY, COUNT_UP(D), JUMP(HEAD));
		} else {
			PUT(&program, 0, HEAD, COUNT_DOWN(C), JUMP(HEAD));
			PUT(&program, 0, ENTRY, COUNT_DOWN(D), JUMP(HEAD));
		}
		registers = seq_loops_start(&program, 0, ENTRY);
		registers->reg[C] = cases[i].start;
		registers->reg[D] = cases[i].start;
		if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED,
		    &program))
			return;
		(void)snprintf(what, sizeof(what), "counting %s from 0x%x",
		    cases[i].up ? "up" : "down", (unsigned int)cases[i].start);
		for (size_t l = 0; l < CM2_NITEMS(limits); l++) {
			if (!pair_advance(context, &pair, limits[l], what))
				break;
		}
		TEST_CHECK(context, pair.skipping.tally.made >= 1,
		    "%s: no summary made", what);
		pair_close(&pair);
	}
}

/*
 * K is capped at the microcycles left over the period: with a budget of
 * 3,001 microcycles, a three-slot wait and a two-slot loop stop with
 * budget at the slot stepping stops at, after skipping.
 */
static void
test_budget_cap(test_context_t *context)
{
	seq_loops_program_t program;
	const cm2_seq_stop_t *stop;
	pair_t pair;

	for (uint32_t period = 2; period <= 3; period++) {
		if (period == 3)
			counted_wait(&program, 1000000);
		else
			edge_loop(&program, false, 1, 1000000);
		if (!pair_open(context, &pair, 1, 3001, &program))
			return;
		(void)pair_advance(context, &pair, LONG_LIMIT, "the budget");
		stop = seq_stop_record(pair.skipping.rig.seq);
		TEST_CHECK(context, stop != NULL &&
		    stop->reason == CM2_SEQ_STOP_BUDGET &&
		    pair.skipping.tally.periods > 0, "a %u-slot loop skips, "
		    "then stops with budget", (unsigned int)period);
		pair_close(&pair);
	}
}

/*
 * K is capped at the array's cycles left: with the cycle count a
 * thousand short of CM2_ARRAY_CYCLE_LIMIT, the self-loop skips up to the
 * cap and then steps, failing at the bundle that stepping fails at, with
 * the same message, leaving the same machine.
 */
static void
test_cycle_cap(test_context_t *context)
{
	cm2_error_t error_a = { 0 }, error_b = { 0 };
	seq_loops_program_t program;
	cm2_status_t status_a, status_b;
	cm2_array_item_t item;
	const char *differs;
	seq_rig_end_t end_a, end_b;
	pair_t pair;

	self_loop(&program);
	if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED, &program))
		return;
	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_COUNTER;
	item.field = CM2_ARRAY_COUNTER_CYCLE;
	TEST_CHECK_STATUS(context, cm2_array_restore(pair.skipping.rig.array,
	    &item, CM2_ARRAY_CYCLE_LIMIT - 1000, &error_a), CM2_OK, &error_a);
	TEST_CHECK_STATUS(context, cm2_array_restore(pair.stepping.rig.array,
	    &item, CM2_ARRAY_CYCLE_LIMIT - 1000, &error_b), CM2_OK, &error_b);
	status_a = seq_loops_advance(&pair.skipping, LONG_LIMIT, &end_a,
	    &error_a);
	status_b = seq_loops_advance(&pair.stepping, LONG_LIMIT, &end_b,
	    &error_b);
	TEST_CHECK(context, status_a == CM2_ERR_INVALID &&
	    status_b == status_a && strcmp(error_a.message,
	    error_b.message) == 0 && cm2_array_next_cycle(pair.skipping.rig.array)
	    == cm2_array_next_cycle(pair.stepping.rig.array) &&
	    pair.skipping.tally.skips > 0, "both runs fail at the cycle limit "
	    "alike: \"%s\" and \"%s\"", error_a.message, error_b.message);
	differs = seq_loops_differ(&pair.skipping, &pair.stepping);
	TEST_CHECK(context, differs == NULL, "after the failures the runs "
	    "differ in %s", differs != NULL ? differs : "nothing");
	pair_close(&pair);
}

/*
 * The limit bounds a skip: a period of three slots of 4, 6 and 8 ticks,
 * starting 0, 4 and 10 ticks into the period, is skipped only while its
 * last slot begins before the limit. With the limit one tick past the
 * next start the skip applies nothing, so a slot runs; with it 20 ticks
 * past, one period of 18 ticks fits and the second, whose last slot
 * begins at 28, does not. At every limit the skipping run agrees with
 * stepping.
 */
static void
test_limit(test_context_t *context)
{
	seq_loops_program_t program;
	seq_slot_result_t result;
	seq_loops_run_t *run;
	uint64_t start, cycle, limit;
	pair_t pair;

	bzero(&program, sizeof(program));
	PUT(&program, 0, HEAD, FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_6_TICK));
	PUT(&program, 0, HEAD + 1, FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_8_TICK));
	PUT(&program, 0, HEAD + 2, JUMP(HEAD));
	(void)seq_loops_start(&program, 0, HEAD + 2);
	if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED, &program))
		return;
	run = &pair.skipping;
	for (int i = 0; i < 4; i++) {
		if (!step(context, run, &result))
			goto out;
	}
	if (!TEST_REQUIRE(context, result.summary_made, "the period is "
	    "summarized at its end"))
		goto out;

	start = run->rig.timing.next_start_tick;
	cycle = cm2_array_next_cycle(run->rig.array);
	TEST_CHECK(context, skip(context, run, start + 1) == 0 &&
	    run->rig.timing.next_start_tick == start &&
	    cm2_array_next_cycle(run->rig.array) == cycle, "a limit inside "
	    "the period's first slot allows no period and changes nothing");
	TEST_CHECK(context, skip(context, run, start + 20) == 1 &&
	    cm2_array_next_cycle(run->rig.array) == cycle + 3, "a limit "
	    "before the second period's last slot allows one period");

	/* Bring the reference to the same point, then compare at limits. */
	for (int i = 0; i < 7; i++) {
		if (!step(context, &pair.stepping, &result))
			goto out;
	}
	for (limit = run->rig.timing.next_start_tick; limit < start + 400;
	    limit += 7) {
		if (!pair_advance(context, &pair, limit, "the limit"))
			break;
	}
out:
	pair_close(&pair);
}

/*
 * The summary's lifetime: it lives across stepped slots that follow the
 * log, and is applied again at the head after them; a host commit and an
 * R0 commit, each of which advances the host generation, end it, and so
 * does a stepped slot with an effect besides its bundle; and until the
 * next slot ends it, a summary whose generation passed applies nothing.
 */
static void
test_lifetime_rules(test_context_t *context)
{
	seq_loops_program_t program;
	seq_slot_result_t result;
	seq_skip_slot_t watched;
	seq_effects_t effects;
	seq_samples_t samples;
	seq_loops_run_t run;
	cm2_bundle_t bundle;
	cm2_error_t error;

	if (!skipping_on(context))
		return;
	counted_wait(&program, 1000000);
	if (!run_open(context, &run, context->fastpaths, 1,
	    CM2_BUDGET_UNLIMITED))
		return;
	seq_loops_install(&run, &program);
	for (int i = 0; i < 4; i++) {
		if (!step(context, &run, &result))
			goto out;
	}
	if (!TEST_REQUIRE(context, result.summary_made, "the observed period "
	    "is summarized"))
		goto out;
	for (int i = 0; i < 7; i++) {
		if (!step(context, &run, &result))
			goto out;
		TEST_CHECK(context, result.summary_ended == NULL &&
		    result.period_refused == NULL, "stepped slot %d follows "
		    "the log", i);
	}
	TEST_CHECK(context, skip(context, &run, UINT64_C(1) << 40) == 0,
	    "one slot past the head, the summary does not apply");
	for (int i = 0; i < 2; i++) {
		if (!step(context, &run, &result))
			goto out;
	}
	TEST_CHECK(context, skip(context, &run, 2000) > 0, "back at the head "
	    "after stepping along the log, the summary applies");

	seq_loops_host_write(&run, 0, set_monitor, SEQ_PM_NONE);
	TEST_CHECK(context, skip(context, &run, UINT64_C(1) << 40) == 0,
	    "after a host commit the summary applies nothing");
	if (!step(context, &run, &result))
		goto out;
	TEST_CHECK(context, note_is(result.summary_ended, "the host "
	    "generation changed"), "a host commit ends the summary: %s",
	    result.summary_ended != NULL ? result.summary_ended : "none");

	/* Observe again, then commit R0. */
	for (int i = 0; i < 12 && !result.summary_made; i++) {
		if (!step(context, &run, &result))
			goto out;
	}
	if (!TEST_REQUIRE(context, result.summary_made, "a summary is made "
	    "again"))
		goto out;
	/* The Nexus calls this entry after every R0 commit it makes. */
	if (!TEST_REQUIRE(context, cm2_seq_route_changed(run.rig.seq,
	    &error) == CM2_OK, "the R0 commit: %s", error.message))
		goto out;
	if (!step(context, &run, &result))
		goto out;
	TEST_CHECK(context, note_is(result.summary_ended, "the host "
	    "generation changed"), "an R0 commit ends the summary: %s",
	    result.summary_ended != NULL ? result.summary_ended : "none");

	/* Observe again, then watch a slot of the log with an effect. */
	for (int i = 0; i < 12 && !result.summary_made; i++) {
		if (!step(context, &run, &result))
			goto out;
	}
	if (!TEST_REQUIRE(context, result.summary_made, "a summary is made "
	    "a third time"))
		goto out;
	bzero(&watched, sizeof(watched));
	bzero(&bundle, sizeof(bundle));
	bundle.clocked = 1;
	watched.bundle = &bundle;
	watched.executed = 1;
	watched.idle = true;
	watched.address[0] = HEAD;
	watched.next_address[0] = HEAD + 1;
	bzero(&effects, sizeof(effects));
	bzero(&samples, sizeof(samples));
	effects.kinds = SEQ_FX_BUNDLE | SEQ_FX_SCRATCH_WRITE;
	watched.effects[0] = &effects;
	watched.samples[0] = &samples;
	bzero(&result, sizeof(result));
	TEST_CHECK_STATUS(context, seq_skip_watch(run.rig.seq, &run.rig.env,
	    &watched, &result, &error), CM2_OK, &error);
	TEST_CHECK(context, note_is(result.summary_ended, "a stepped slot "
	    "had an effect"), "an effect ends the summary: %s",
	    result.summary_ended != NULL ? result.summary_ended : "none");
out:
	seq_loops_close(&run);
}

/*
 * The first way a longer lifetime fails. A loop that runs while its
 * count is zero is observed once, entered with C at 1: the observed
 * period leaves 0 and loops, the summary allows no further period, and
 * the next period exits. Outer code loads 5 and jumps back to the head
 * through a word of the same status, OP and timing as the loop's last.
 * A summary kept across the exit would skip four periods there by the
 * other sense's count; the run must step the exit at once, as stepping
 * does.
 */
static void
test_lifetime_loop_while_zero(test_context_t *context)
{
	seq_loops_program_t program;
	seq_core_t *registers;
	pair_t pair;

	bzero(&program, sizeof(program));
	PUT(&program, 0, HEAD, COUNT_DOWN(C));
	PUT(&program, 0, HEAD + 1, BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, 0,
	    HEAD));
	PUT(&program, 0, HEAD + 2, LOAD(C, 5));
	PUT(&program, 0, HEAD + 3, JUMP(HEAD));
	PUT(&program, 0, ENTRY, JUMP(HEAD));
	registers = seq_loops_start(&program, 0, ENTRY);
	registers->reg[C] = 1;
	if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED, &program))
		return;
	for (uint64_t limit = 8; limit < 400; limit += 4) {
		if (!pair_advance(context, &pair, limit, "loop while zero"))
			break;
	}
	TEST_CHECK(context, pair.skipping.tally.made >= 1 &&
	    note_is(pair.skipping.tally.last_ended, "a stepped slot left"),
	    "the first summary is made and ended by the exit");
	pair_close(&pair);
}

/*
 * The second way. A loop branches out on condition 6 (the output FIFO
 * half full), counts down from 3 and branches back while the count is
 * not zero;
 * at its exit outer code pushes an output word, reloads the count and
 * re-enters the head. Each entry is observed and skipped anew, since the
 * push ends the summary; once condition 6 holds, the run takes the
 * branch out, to a halt, where stepping takes it. The pair agreeing at
 * every limit is the regression check; the counts show that the run
 * pushed past half full and that most entries were skipped.
 */
static void
test_lifetime_condition_6(test_context_t *context)
{
	seq_loops_program_t program;
	seq_memories_view_t mem;
	pair_t pair;

	bzero(&program, sizeof(program));
	PUT(&program, 0, HEAD, BRANCH(MICROWORD_BR_CNTL_NOT_OFIR, 0, EXIT));
	PUT(&program, 0, HEAD + 1, COUNT_DOWN(C));
	PUT(&program, 0, HEAD + 2, BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, 1,
	    HEAD));
	PUT(&program, 0, HEAD + 3, FIELD(YBUS_SRC_SEL,
	    MICROWORD_YBUS_SRC_SEL_BYPASS), FIELD(DBUS_SRC_SEL,
	    MICROWORD_DBUS_SRC_SEL_SR), FIELD(YBUS_DEST_SEL,
	    MICROWORD_YBUS_DEST_SEL_OFIFO));
	PUT(&program, 0, HEAD + 4, LOAD(C, 3));
	PUT(&program, 0, HEAD + 5, JUMP(HEAD));
	PUT(&program, 0, EXIT, HALT);
	(void)seq_loops_start(&program, 0, HEAD + 4);
	if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED, &program))
		return;
	for (uint64_t limit = 1000; limit <= 60000; limit += 1000) {
		if (!pair_advance(context, &pair, limit, "condition 6"))
			break;
	}
	seq_memories_view(pair.skipping.rig.seq, 0, &mem);
	TEST_CHECK(context, seq_running_mask(pair.skipping.rig.seq) == 0 &&
	    seq_core(pair.skipping.rig.seq, 0)->breakpoint_held &&
	    seq_ofifo_count(mem.ofifo) >= SEQ_FIFO_HALF &&
	    pair.skipping.tally.skips >= SEQ_FIFO_HALF / 2, "the run halts at "
	    "the branch out after %u pushes and %llu skips (running 0x%x, "
	    "held %d)", (unsigned int)seq_ofifo_count(mem.ofifo),
	    (unsigned long long)pair.skipping.tally.skips,
	    (unsigned int)seq_running_mask(pair.skipping.rig.seq),
	    (int)seq_core(pair.skipping.rig.seq, 0)->breakpoint_held);
	pair_close(&pair);
}

/*
 * A test whose two outcomes reach the same next address but act
 * differently. The loop counts C down and, while the result is not
 * zero, calls H+2 (CJS), which pushes; otherwise it falls through to
 * H+2. Entered from ENTRY with C at 1, the observed period reads zero and pushes
 * nothing, so it is summarized with no further period. The next period
 * wraps C to 2^32 - 1 and pushes, along the same addresses as the log.
 * From then on every period pushes, so none may be skipped as the
 * observed period: the run must step them, pushing until the stack is
 * full, as stepping does.
 */
static void
test_outcome_changes(test_context_t *context)
{
	seq_loops_program_t program;
	seq_core_t *registers;
	pair_t pair;

	bzero(&program, sizeof(program));
	PUT(&program, 0, HEAD, COUNT_DOWN(C));
	PUT(&program, 0, HEAD + 1, FIELD(SEQ_I, MICROWORD_SEQ_I_CJS),
	    FIELD(BR_CNTL, MICROWORD_BR_CNTL_ADDR_ZERO), FIELD(INVT_BR, 1),
	    FIELD(NA_SF, HEAD + 2));
	PUT(&program, 0, HEAD + 2, JUMP(HEAD));
	PUT(&program, 0, ENTRY, JUMP(HEAD));
	registers = seq_loops_start(&program, 0, ENTRY);
	registers->reg[C] = 1;
	if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED, &program))
		return;
	for (uint64_t limit = 20; limit <= 2000; limit += 20) {
		if (!pair_advance(context, &pair, limit, "outcome changes"))
			break;
	}
	TEST_CHECK(context, pair.skipping.tally.made >= 1 &&
	    pair.skipping.tally.skips == 0, "the summary is made and never "
	    "applied: %llu made, %llu skips",
	    (unsigned long long)pair.skipping.tally.made,
	    (unsigned long long)pair.skipping.tally.skips);
	pair_close(&pair);
}

/*
 * The read-zero rule. The loop counts C down and branches on the zero
 * test to the word after it, so both outcomes reach H+2 and neither
 * changes anything else. Entered with C at 1, the observed period reads
 * 0; the next one reads 2^32 - 1 and takes the other outcome, along the
 * same addresses and back to an environment equal to the head's. A
 * period whose tested count read 0 shows nothing about the periods that
 * follow, so the summary never applies and every period is stepped.
 */
static void
test_read_zero(test_context_t *context)
{
	seq_loops_program_t program;
	seq_core_t *registers;
	pair_t pair;

	bzero(&program, sizeof(program));
	PUT(&program, 0, HEAD, COUNT_DOWN(C));
	PUT(&program, 0, HEAD + 1, BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, 0,
	    HEAD + 2));
	PUT(&program, 0, HEAD + 2, JUMP(HEAD));
	PUT(&program, 0, ENTRY, JUMP(HEAD));
	registers = seq_loops_start(&program, 0, ENTRY);
	registers->reg[C] = 1;
	if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED, &program))
		return;
	(void)pair_advance(context, &pair, 2000, "read zero");
	TEST_CHECK(context, pair.skipping.tally.made == 1 &&
	    pair.skipping.tally.skips == 0, "the summary is made and never "
	    "applied: %llu made, %llu skips",
	    (unsigned long long)pair.skipping.tally.made,
	    (unsigned long long)pair.skipping.tally.skips);
	pair_close(&pair);
}

/*
 * A period that follows the log but changes the environment ends the
 * skips. The loop counts C down and calls H+2 (CJS) when the result is
 * zero, which pushes; otherwise it falls through to H+2. Entered with C
 * at 5, the observed period reads 4 and pushes nothing; the skip takes
 * three periods, and the next stepped period reads 0 and pushes, along
 * the same addresses. At the next head the environment is not the
 * head's (the stack holds a word), so no skip applies again, although
 * the count would allow one.
 */
static void
test_environment_drift(test_context_t *context)
{
	seq_loops_program_t program;
	seq_core_t *registers;
	pair_t pair;

	bzero(&program, sizeof(program));
	PUT(&program, 0, HEAD, COUNT_DOWN(C));
	PUT(&program, 0, HEAD + 1, FIELD(SEQ_I, MICROWORD_SEQ_I_CJS),
	    FIELD(BR_CNTL, MICROWORD_BR_CNTL_ADDR_ZERO), FIELD(NA_SF, HEAD + 2));
	PUT(&program, 0, HEAD + 2, JUMP(HEAD));
	PUT(&program, 0, ENTRY, JUMP(HEAD));
	registers = seq_loops_start(&program, 0, ENTRY);
	registers->reg[C] = 5;
	if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED, &program))
		return;
	(void)pair_advance(context, &pair, 2000, "environment drift");
	TEST_CHECK(context, pair.skipping.tally.skips == 1 &&
	    pair.skipping.tally.periods == 3, "one skip of three periods, "
	    "then none: %llu skips, %llu periods",
	    (unsigned long long)pair.skipping.tally.skips,
	    (unsigned long long)pair.skipping.tally.periods);
	pair_close(&pair);
}

/*
 * The status clause. A loop counts C up and branches out when the result
 * is negative, so it exits after the count crosses 0x80000000, long
 * before C would reach zero. The word after the counting word reads the
 * status through a test besides the zero test, so the period is refused
 * and stepped; a skip that counted to zero would run past the exit.
 */
static void
test_status_after_count(test_context_t *context)
{
	seq_loops_program_t program;
	seq_core_t *registers;
	pair_t pair;

	bzero(&program, sizeof(program));
	PUT(&program, 0, HEAD, COUNT_UP(C));
	PUT(&program, 0, HEAD + 1, BRANCH(MICROWORD_BR_CNTL_ADDR_NEG, 0, EXIT));
	PUT(&program, 0, HEAD + 2, JUMP(HEAD));
	PUT(&program, 0, EXIT, HALT);
	registers = seq_loops_start(&program, 0, HEAD);
	registers->reg[C] = UINT32_C(0x7fffffc0);
	if (!pair_open_idle_alone(context, &pair, 1, CM2_BUDGET_UNLIMITED,
	    &program))
		return;
	for (uint64_t limit = 100; limit <= 4000; limit += 100) {
		if (!pair_advance(context, &pair, limit, "status after count"))
			break;
	}
	TEST_CHECK(context, pair.skipping.tally.skips == 0 &&
	    note_is(pair.skipping.tally.last_refused, "counting register: the "
	    "next word tests a status") &&
	    seq_running_mask(pair.skipping.rig.seq) == 0, "the loop is refused "
	    "by the status clause and halts at its exit (%llu skips, %s)",
	    (unsigned long long)pair.skipping.tally.skips,
	    pair.skipping.tally.last_refused != NULL ?
	    pair.skipping.tally.last_refused : "nothing refused");
	pair_close(&pair);
}

/*
 * An untested counter. A loop counts C up and jumps back without a test:
 * no word reads the count, so it bounds no skip, and the skips run to
 * the limit, installing C advanced by every skipped period. C starts
 * 256 short of 2^32, so the count wraps through zero during the run.
 */
static void
test_untested_counter(test_context_t *context)
{
	seq_loops_program_t program;
	seq_core_t *registers;
	pair_t pair;

	bzero(&program, sizeof(program));
	PUT(&program, 0, HEAD, COUNT_UP(C));
	PUT(&program, 0, HEAD + 1, JUMP(HEAD));
	registers = seq_loops_start(&program, 0, HEAD);
	registers->reg[C] = UINT32_MAX - 255;
	if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED, &program))
		return;
	for (uint64_t limit = 1000; limit <= LONG_LIMIT; limit *= 3) {
		if (!pair_advance(context, &pair, limit, "untested counter"))
			break;
	}
	TEST_CHECK(context, pair.skipping.tally.skipped_slots >
	    100 * pair.skipping.tally.slots &&
	    seq_core(pair.skipping.rig.seq, 0)->reg[C] < UINT32_MAX - 255,
	    "the skips run to each limit and the count wraps: %llu stepped, "
	    "%llu skipped, C 0x%x",
	    (unsigned long long)pair.skipping.tally.slots,
	    (unsigned long long)pair.skipping.tally.skipped_slots,
	    (unsigned int)seq_core(pair.skipping.rig.seq, 0)->reg[C]);
	pair_close(&pair);
}

/*
 * The readers clause. A loop compares C with 5 in a word of its own,
 * branches out when they are equal, then counts C down. Two words read
 * C, so the period is refused and stepped; taking the counting word as
 * the only reader would leave the count untested and skip past the exit.
 */
static void
test_second_reader(test_context_t *context)
{
	seq_loops_program_t program;
	seq_core_t *registers;
	pair_t pair;

	bzero(&program, sizeof(program));
	PUT(&program, 0, HEAD, FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32),
	    FIELD(LIT, 5), FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DA),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_EXOR), FIELD(DP_A, C),
	    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP));
	PUT(&program, 0, HEAD + 1, BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, 0,
	    EXIT));
	PUT(&program, 0, HEAD + 2, COUNT_DOWN(C));
	PUT(&program, 0, HEAD + 3, JUMP(HEAD));
	PUT(&program, 0, EXIT, HALT);
	registers = seq_loops_start(&program, 0, HEAD);
	registers->reg[C] = 100;
	if (!pair_open_idle_alone(context, &pair, 1, CM2_BUDGET_UNLIMITED,
	    &program))
		return;
	for (uint64_t limit = 100; limit <= 4000; limit += 100) {
		if (!pair_advance(context, &pair, limit, "second reader"))
			break;
	}
	TEST_CHECK(context, pair.skipping.tally.skips == 0 &&
	    note_is(pair.skipping.tally.last_refused, "counting register: not "
	    "exactly one word") &&
	    seq_running_mask(pair.skipping.rig.seq) == 0 &&
	    seq_core(pair.skipping.rig.seq, 0)->reg[C] == 5, "the loop is "
	    "refused by the readers clause and halts with C at 5 (%llu skips, "
	    "%s)", (unsigned long long)pair.skipping.tally.skips,
	    pair.skipping.tally.last_refused != NULL ?
	    pair.skipping.tally.last_refused : "nothing refused");
	pair_close(&pair);
}

/* The programs of the environment's members, each changed alone. */
typedef enum member_case {
	MEMBER_PENDING,		/* the entry's timing record differs */
	MEMBER_HOST,		/* a host commit during the log */
	MEMBER_Q,		/* Q counts: a register besides c */
	MEMBER_COUNTER,		/* the 2910's counter counts down */
	MEMBER_SLOTS_RUNNING,	/* the count of slots since a start grows */
	MEMBER_CASES
} member_case_t;

static void
member_program(seq_loops_program_t *program, member_case_t member)
{
	seq_core_t *registers;

	bzero(program, sizeof(*program));
	switch (member) {
	case MEMBER_PENDING:
		PUT(program, 0, HEAD, JUMP(HEAD));
		PUT(program, 0, ENTRY, FIELD(CLK_CNTL,
		    MICROWORD_CLK_CNTL_6_TICK), JUMP(HEAD));
		(void)seq_loops_start(program, 0, ENTRY);
		break;
	case MEMBER_HOST:
		self_loop(program);
		break;
	case MEMBER_Q:
		PUT(program, 0, HEAD, FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZQ),
		    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD), FIELD(DP_CN, 1),
		    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_QREG),
		    JUMP(HEAD));
		(void)seq_loops_start(program, 0, HEAD);
		break;
	case MEMBER_COUNTER:
		PUT(program, 0, HEAD, FIELD(SEQ_I, MICROWORD_SEQ_I_RPCT),
		    FIELD(NA_SF, HEAD));
		PUT(program, 0, HEAD + 1, HALT);
		registers = seq_loops_start(program, 0, HEAD);
		registers->counter = 3000;
		break;
	case MEMBER_SLOTS_RUNNING:
		PUT(program, 0, HEAD, JUMP(HEAD));
		registers = seq_loops_start(program, 0, HEAD);
		registers->slots_running = 0;
		break;
	case MEMBER_CASES:
	default:
		abort();
	}
}

/*
 * A period that would be eligible but for one member of the slot
 * environment, changed alone: the first period is refused by the
 * environment clause, and the run agrees with stepping. The member's
 * change may stop (the counter's loop ends, slots_running saturates),
 * after which later periods are skipped as stepping runs them.
 */
static void
test_environment_members(test_context_t *context)
{
	static const char *const names[MEMBER_CASES] = {
		"a pending record", "the host generation", "Q",
		"the 2910's counter", "slots_running",
	};
	seq_loops_program_t program;
	seq_slot_result_t result;
	pair_t pair;

	for (int m = 0; m < MEMBER_CASES; m++) {
		member_program(&program, (member_case_t)m);
		if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED,
		    &program))
			return;
		if (!step(context, &pair.skipping, &result) ||
		    !step(context, &pair.stepping, &result))
			goto next;
		if (m == MEMBER_HOST) {
			seq_loops_host_write(&pair.skipping, 0, set_count, 1);
			seq_loops_host_write(&pair.stepping, 0, set_count, 1);
		}
		if (!step(context, &pair.stepping, &result) ||
		    !step(context, &pair.skipping, &result))
			goto next;
		TEST_CHECK(context, note_is(result.period_refused,
		    "environment") && !result.summary_made, "%s alone: the "
		    "period is refused by %s", names[m],
		    result.period_refused != NULL ? result.period_refused :
		    "nothing");
		for (uint64_t limit = 50; limit < 40000; limit *= 3) {
			if (!pair_advance(context, &pair, limit, names[m]))
				break;
		}
next:
		pair_close(&pair);
	}
}

/*
 * Enable chip 0's error reports and break row 0's check bits: on chip 0
 * with broken, so that a read of row 0 asserts the section's error line,
 * and otherwise on chip 1, whose reports stay disabled. Either way row 0
 * may deviate, so the array marks a read of it may_raise_error.
 */
static void
arm_row_errors(test_context_t *context, seq_rig_t *rig, bool broken)
{
	cm2_array_item_t item;
	cm2_error_t error = { 0 };

	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_CHIP;
	item.field = CM2_ARRAY_CHIP_ERROR_ENABLE;
	TEST_CHECK_STATUS(context, cm2_array_restore(rig->array, &item, 1,
	    &error), CM2_OK, &error);
	/* The zero word with E(0) XOR 0x03: an uncorrectable syndrome. */
	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_MEMORY;
	item.field = CM2_ARRAY_MEMORY_CHECK;
	item.chip = broken ? 0 : 1;
	TEST_CHECK_STATUS(context, cm2_array_restore(rig->array, &item, 0x0c,
	    &error), CM2_OK, &error);
}

/*
 * The error inspection of the observed period's first slot. ENTRY issues
 * a LOADA of row 0, which chip 0's error enable marks may_raise_error,
 * and jumps back to a loop of one or two slots. The loop's first slot
 * finds the mark among its last three bundles and inspects them.
 *
 * With row 0 bad only on chip 1, whose reports are disabled, no line is
 * pending: the slot takes no sample and
 * clears the marks. The period is still refused, by the environment: the
 * LOADA's OP is the head's pipe_op, and the loop's idle last word leaves
 * OP 0. Every bundle the array can mark has a CM opcode, so the period
 * after a marked bundle is never the first eligible one; the loop is
 * observed again after its back-off and skipped.
 *
 * With row 0 bad on chip 0 the LOADA asserts its error line: the
 * first slot samples, which refuses the period by its effects, and the
 * run steps through the error's latch as stepping does.
 */
static void
test_marked_bundles(test_context_t *context)
{
	seq_loops_program_t program;
	seq_slot_result_t result;
	const char *expected;
	bool sampled;
	pair_t pair;

	for (uint32_t period = 1; period <= 2; period++) {
		for (uint32_t broken = 0; broken < 2; broken++) {
			bzero(&program, sizeof(program));
			PUT(&program, 0, ENTRY, FIELD(CM_OP_SF,
			    MICROWORD_CM_OP_SF_LOADA), JUMP(HEAD));
			if (period == 2)
				PUT(&program, 0, HEAD, FIELD(SYNC_CNTL, 0));
			PUT(&program, 0, (uint16_t)(HEAD + period - 1),
			    JUMP(HEAD));
			(void)seq_loops_start(&program, 0, ENTRY);
			if (!pair_open_idle_alone(context, &pair, 1,
			    CM2_BUDGET_UNLIMITED, &program))
				return;
			arm_row_errors(context, &pair.skipping.rig, broken);
			arm_row_errors(context, &pair.stepping.rig, broken);

			if (!step(context, &pair.skipping, &result))
				goto next;
			TEST_CHECK(context, seq_error_marks(pair.skipping.rig.seq,
			    0) != 0, "the LOADA is marked");
			if (!step(context, &pair.skipping, &result))
				goto next;
			sampled = pair.skipping.rig.last[0].samples.taken != 0;
			TEST_CHECK(context, sampled == (broken != 0) &&
			    (broken != 0 || seq_error_marks(pair.skipping.rig.seq,
			    0) == 0), "period %u, row %s: the first slot %s",
			    (unsigned int)period, broken ? "broken" : "intact",
			    broken ? "samples" : "inspects without a sample");
			for (uint32_t j = 1; j < period && !broken; j++) {
				if (!step(context, &pair.skipping, &result))
					goto next;
			}
			expected = broken ? "effects" : "environment";
			TEST_CHECK(context, note_is(result.period_refused, expected),
			    "period %u, row %s: refused by %s, not %s",
			    (unsigned int)period, broken ? "broken" : "intact",
			    result.period_refused != NULL ? result.period_refused :
			    "nothing", expected);
			for (uint64_t limit = 64; limit < 60000; limit *= 2) {
				if (!pair_advance(context, &pair, limit,
				    "marked bundles"))
					break;
			}
			TEST_CHECK(context, pair.skipping.tally.skips > 0,
			    "the loop is skipped in the end");
next:
			pair_close(&pair);
		}
	}
}

/*
 * A gang of two whose member 1 is held at a breakpoint, with an error
 * line pending in its section: member 0's self-loop clocks only its own
 * section, so no slot samples or inspects member 1's, and the loop is
 * skipped as stepping runs it.
 */
static void
test_gang_beside_held(test_context_t *context)
{
	cm2_array_item_t item;
	seq_loops_program_t program;
	seq_core_t *held;
	cm2_error_t error = { 0 };
	pair_t pair;

	self_loop(&program);
	held = seq_loops_start(&program, 1, HEAD);
	held->breakpoint_held = true;
	held->slots_running = 0;
	held->saved_address = HEAD;
	if (!pair_open(context, &pair, 2, CM2_BUDGET_UNLIMITED, &program))
		return;
	for (int r = 0; r < 2; r++) {
		seq_rig_t *rig = r == 0 ? &pair.skipping.rig :
		    &pair.stepping.rig;

		rig->route.group[0] = 0x3;
		rig->route.group[1] = 0x3;
		bzero(&item, sizeof(item));
		item.kind = CM2_ARRAY_ITEM_PIPELINE;
		item.field = CM2_ARRAY_PIPELINE_OUTPUTS;
		item.section = 1;
		TEST_CHECK_STATUS(context, cm2_array_restore(rig->array, &item,
		    CM2_ARRAY_OUTPUTS_PACK(0, 1, 0, 0, 0, 0), &error), CM2_OK,
		    &error);
	}
	for (uint64_t limit = 10; limit < LONG_LIMIT; limit *= 4) {
		if (!pair_advance(context, &pair, limit, "beside a held member"))
			break;
	}
	TEST_CHECK(context, pair.skipping.tally.skips > 0, "the loop is "
	    "skipped");
	pair_close(&pair);
}

/*
 * An eligible loop entered with the monitor in each sticky mode and in
 * none: skipped and stepped, the counts and states agree at each limit,
 * and the count advanced where the mode counts something the loop has
 * (a page fault it has not).
 */
static void
test_monitor_modes(test_context_t *context)
{
	static const uint64_t limits[] = { 1000, 7777, 50000, LONG_LIMIT };
	const uint64_t initial = UINT64_C(0xffffffff00);
	seq_loops_program_t program;
	uint64_t count;
	pair_t pair;

	for (int mode = SEQ_PM_NONE; mode <= SEQ_PM_REFRESHES; mode++) {
		counted_wait(&program, 50000);
		program.registers[0].pm_mode = (seq_pm_mode_t)mode;
		program.registers[0].pm_count = initial;
		if (!pair_open(context, &pair, 1, CM2_BUDGET_UNLIMITED,
		    &program))
			return;
		for (size_t i = 0; i < CM2_NITEMS(limits); i++) {
			if (!pair_advance(context, &pair, limits[i], "monitor"))
				break;
		}
		count = seq_core(pair.skipping.rig.seq, 0)->pm_count;
		TEST_CHECK(context, pair.skipping.tally.periods > 0 &&
		    (mode == SEQ_PM_NONE || mode == SEQ_PM_PAGE_FAULTS) ==
		    (count == initial), "mode %d: skipped, count 0x%llx", mode,
		    (unsigned long long)count);
		pair_close(&pair);
	}
}

/*
 * A counting word whose records read the 2901's output: the wait's
 * counting word merges the Y bus into the nanoinstruction (ARG-INSTR) or
 * the FPU instruction (FPARG-INSTR). The period is refused and the run
 * steps as stepping does. The allowlist names neither field, so the
 * form check refuses the word before its read sets are looked at; the
 * read sets' own refusal is tested on a crafted table in which an
 * allowed field gates a Y-bus read (tests/tools/seq-skip-allowlist.sh).
 */
static void
test_records_read_output(test_context_t *context)
{
	static const microword_field_id_t merges[] = {
		MICROWORD_FIELD_ARG_INSTR, MICROWORD_FIELD_FPARG_INSTR,
	};
	seq_loops_program_t program;
	seq_core_t *registers;
	pair_t pair;

	for (size_t i = 0; i < CM2_NITEMS(merges); i++) {
		bzero(&program, sizeof(program));
		PUT(&program, 0, HEAD, FIELD(SYNC_CNTL, 1));
		PUT(&program, 0, HEAD + 1, COUNT_DOWN(C), FIELD(SYNC_CNTL, 1),
		    { merges[i], 1 });
		PUT(&program, 0, HEAD + 2, BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, 1,
		    HEAD));
		PUT(&program, 0, HEAD + 3, HALT);
		PUT(&program, 0, ENTRY, JUMP(HEAD));
		registers = seq_loops_start(&program, 0, ENTRY);
		registers->reg[C] = 5000;
		if (!pair_open_idle_alone(context, &pair, 1, CM2_BUDGET_UNLIMITED,
		    &program))
			return;
		for (uint64_t limit = 100; limit < 200000; limit *= 3) {
			if (!pair_advance(context, &pair, limit, "Y in records"))
				break;
		}
		TEST_CHECK(context, pair.skipping.tally.refused > 0 &&
		    pair.skipping.tally.periods == 0 &&
		    note_is(pair.skipping.tally.last_refused, "counting "
		    "register: its reader is not in the counting form"),
		    "%s: the period is "
		    "refused (%s)", microword_fields[merges[i]].name,
		    pair.skipping.tally.last_refused != NULL ?
		    pair.skipping.tally.last_refused : "never");
		pair_close(&pair);
	}
}

/*
 * The allowlist and the read sets of the counting word, against the
 * fields the design names: the counting forms are accepted; a field
 * that steers, times or selects may take any value; BOUND-CHK only
 * NO-BOUNDS; every other field, set alone, refuses the word.
 */
static void
test_counting_word(test_context_t *context)
{
	static const char *const free_fields[] = {
		"YBUS-SRC-SEL", "DBUS-SRC-SEL", "LIT", "NA-SF", "COUNT-SF",
		"LIT-16-SF", "LIT-20-SF", "ALU-SF", "INSTR-5", "INSTR-10",
		"LIT-VERT", "SEQ-I", "BR-CNTL", "INVT-BR", "BR-BUS-SRC-SEL",
		"CLK-CNTL", "REF-CNTL", "SYNC-CNTL", "ODD-PARITY", "WCS-SP-1",
		"WCS-SP-2", "WCS-SP-3", "WCS-SP-4", "WCS-SP-5", "WCS-SP-6",
		"WCS-SP-7", "WCS-SP-8", "WCS-SP-9",
	};
	static const char *const datapath_fields[] = {
		"DP-SOURCE", "DP-ALU", "DP-DESTINATION", "DP-CN", "DP-A",
		"DP-B",
	};
	const seq_field_value_t down[] = { COUNT_DOWN(C) };
	const seq_field_value_t up[] = { COUNT_UP(C) };
	cm2_microword_t raw;
	microword_t w;

	seq_loops_word(&raw, down, CM2_NITEMS(down));
	microword_decode(&raw, &w);
	TEST_CHECK(context, seq_skip_counting_word(&w, C, SEQ_COUNT_DOWN) &&
	    !seq_skip_counting_word(&w, C, SEQ_COUNT_UP) &&
	    !seq_skip_counting_word(&w, C + 1, SEQ_COUNT_DOWN), "ZB, SUBR, "
	    "carry 0, RAMF counts register DP-B down");
	seq_loops_word(&raw, up, CM2_NITEMS(up));
	microword_decode(&raw, &w);
	TEST_CHECK(context, seq_skip_counting_word(&w, C, SEQ_COUNT_UP),
	    "ZB, ADD, carry 1, RAMF counts up");
	w.dp_source = MICROWORD_DP_SOURCE_ZA;
	w.dp_a = C;
	w.dp_destination = MICROWORD_DP_DESTINATION_RAMA;
	TEST_CHECK(context, seq_skip_counting_word(&w, C, SEQ_COUNT_UP),
	    "ZA with DP-A = DP-B, into RAMA, counts up");
	w.dp_a = C + 1;
	TEST_CHECK(context, !seq_skip_counting_word(&w, C, SEQ_COUNT_UP),
	    "ZA with DP-A another register does not count");
	w.dp_a = C;
	w.dp_cn = 0;
	TEST_CHECK(context, !seq_skip_counting_word(&w, C, SEQ_COUNT_UP),
	    "ADD with carry 0 does not count");
	w.dp_cn = 1;
	w.dp_destination = MICROWORD_DP_DESTINATION_RAMD;
	TEST_CHECK(context, !seq_skip_counting_word(&w, C, SEQ_COUNT_UP),
	    "a shifting destination does not count");

	for (uint32_t f = 0; f < MICROWORD_FIELD_COUNT; f++) {
		microword_field_id_t field = (microword_field_id_t)f;
		const char *name = microword_fields[f].name;
		bool free_field = false, datapath = false, accepted;

		for (size_t i = 0; i < CM2_NITEMS(free_fields); i++)
			free_field |= strcmp(name, free_fields[i]) == 0;
		for (size_t i = 0; i < CM2_NITEMS(datapath_fields); i++)
			datapath |= strcmp(name, datapath_fields[i]) == 0;
		if (datapath)
			continue;
		/* Find a literal format under which the field is present. */
		for (uint32_t vert = 0; vert <= MICROWORD_LIT_VERT_FP_NULL;
		    vert++) {
			seq_loops_word(&raw, down, CM2_NITEMS(down));
			(void)microword_field_set(&raw,
			    MICROWORD_FIELD_LIT_VERT, vert);
			(void)microword_field_set(&raw, field, 1);
			microword_decode(&raw, &w);
			if (microword_field_value(&w, field) != 0)
				break;
		}
		accepted = seq_skip_counting_word(&w, C, SEQ_COUNT_DOWN);
		if (strcmp(name, "BOUND-CHK") == 0) {
			TEST_CHECK(context, accepted, "BOUND-CHK NO-BOUNDS is "
			    "allowed");
			w.bound_chk = MICROWORD_BOUND_CHK_CHECK_BOUNDS;
			TEST_CHECK(context, !seq_skip_counting_word(&w, C,
			    SEQ_COUNT_DOWN), "BOUND-CHK CHECK-BOUNDS is not");
			continue;
		}
		TEST_CHECK(context, accepted == free_field, "%s set alone: "
		    "the word is %s", name, accepted ? "accepted" : "refused");
	}
}

/*
 * The counting word's exits, the allowlist's safety net: random words in
 * the counting form, every allowed field random, executed by the
 * interpreter on a random core with the counting register at two
 * values, change the delta only in that register and the status, and
 * the effects not at all.
 */
#define EXIT_TRIALS	3000

/*
 * A random word in a counting form of register c, ZB or ZA, into RAMF or
 * RAMA, allowed fields set.
 */
static void
random_counting_word(uint64_t *rng, uint32_t c, bool up, microword_t *w)
{
	static const microword_field_id_t free_fields[] = {
		MICROWORD_FIELD_YBUS_SRC_SEL, MICROWORD_FIELD_DBUS_SRC_SEL,
		MICROWORD_FIELD_LIT, MICROWORD_FIELD_LIT_VERT,
		MICROWORD_FIELD_SEQ_I, MICROWORD_FIELD_BR_CNTL,
		MICROWORD_FIELD_INVT_BR, MICROWORD_FIELD_BR_BUS_SRC_SEL,
		MICROWORD_FIELD_CLK_CNTL, MICROWORD_FIELD_REF_CNTL,
		MICROWORD_FIELD_SYNC_CNTL, MICROWORD_FIELD_WCS_SP_1,
		MICROWORD_FIELD_WCS_SP_9,
	};
	cm2_microword_t raw;

	do {
		bool za = (seq_fixture_random(rng) & 1) != 0;
		const seq_field_value_t form[] = {
			FIELD(DP_SOURCE, za ? MICROWORD_DP_SOURCE_ZA :
			    MICROWORD_DP_SOURCE_ZB),
			FIELD(DP_ALU, up ? MICROWORD_DP_ALU_ADD :
			    MICROWORD_DP_ALU_SUBR),
			FIELD(DP_CN, up),
			FIELD(DP_B, c),
			FIELD(DP_A, za ? c :
			    (uint32_t)(seq_fixture_random(rng) % SEQ_REGISTERS)),
			FIELD(DP_DESTINATION, (seq_fixture_random(rng) & 1) !=
			    0 ? MICROWORD_DP_DESTINATION_RAMF :
			    MICROWORD_DP_DESTINATION_RAMA),
		};

		seq_loops_word(&raw, form, CM2_NITEMS(form));
		for (size_t i = 0; i < CM2_NITEMS(free_fields); i++) {
			uint32_t width = microword_fields[free_fields[i]].width;
			uint32_t value = (uint32_t)seq_fixture_random(rng) &
			    (width >= 32 ? UINT32_MAX :
			    (UINT32_C(1) << width) - 1);

			if ((seq_fixture_random(rng) & 1) != 0)
				(void)microword_field_set(&raw, free_fields[i],
				    value);
		}
		microword_set_parity(&raw);
		microword_decode(&raw, w);
	} while (!microword_defined(w) || !seq_skip_counting_word(w, c, up ?
	    SEQ_COUNT_UP : SEQ_COUNT_DOWN));
}

static void
test_counting_word_exits(test_context_t *context)
{
	seq_core_t cores[2][CM2_ARRAY_MAX_SECTIONS];
	cm2_timing_record_t pending[CM2_ARRAY_MAX_SECTIONS];
	const seq_samples_t absent = { .taken = 0 };
	seq_environment_view_t views[2];
	seq_delta_t delta[2];
	seq_effects_t fx[2];
	seq_memories_view_t mem;
	cm2_nexus_route_t route;
	cm2_schema_difference_t difference;
	seq_core_exempt_t exempt;
	seq_fixture_t f;
	cm2_error_t error = { 0 };
	uint64_t rng = 0xc0ffee, generation = 0;
	bool differs;
	microword_t w;
	uint32_t c;
	bool up;

	if (!TEST_REQUIRE_STATUS(context, seq_fixture_init(&f, 1,
	    context->fastpaths, &error), CM2_OK, &error))
		return;
	seq_memories_view(f.seq, 0, &mem);
	bzero(pending, sizeof(pending));
	bzero(&route, sizeof(route));
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++)
		route.group[x] = (uint8_t)(1u << x);
	for (int v = 0; v < 2; v++) {
		views[v].core = cores[v];
		views[v].pending = pending;
		views[v].route = &route;
		views[v].host_generation = &generation;
	}

	for (uint32_t trial = 0; trial < EXIT_TRIALS; trial++) {
		c = (uint32_t)(seq_fixture_random(&rng) % SEQ_REGISTERS);
		up = (seq_fixture_random(&rng) & 1) != 0;
		random_counting_word(&rng, c, up, &w);

		bzero(cores, sizeof(cores));
		seq_fixture_random_core(&rng, SEQ_FIXTURE_SCRATCH_WORDS, true,
		    &cores[0][0]);
		cores[1][0] = cores[0][0];
		cores[1][0].reg[c] = (uint32_t)seq_fixture_random(&rng);
		for (int v = 0; v < 2; v++)
			seq_compute(&views[v], 0, &mem, &w, true, &absent,
			    &delta[v], &fx[v]);

		/* Only c and the status may differ. */
		delta[1].next.status = delta[0].next.status;
		exempt.reg = (int)c;
		exempt.pm_count = false;
		differs = seq_core_differs_exempt(&delta[0].next,
		    &delta[1].next, &exempt, &difference);
		TEST_CHECK(context, !differs &&
		    delta[0].pm_replaced == delta[1].pm_replaced, "trial %u: "
		    "the delta differs in %s", (unsigned int)trial,
		    differs ? difference.path : "pm_replaced");
		TEST_CHECK(context, fx[0].kinds == fx[1].kinds &&
		    memcmp(&fx[0].record, &fx[1].record,
		    sizeof(fx[0].record)) == 0 && memcmp(&fx[0].timing,
		    &fx[1].timing, sizeof(fx[0].timing)) == 0 &&
		    seq_lines_equal(&fx[0].lines, &fx[1].lines) &&
		    fx[0].ofifo_word == fx[1].ofifo_word &&
		    fx[0].scratch_word.data == fx[1].scratch_word.data &&
		    fx[0].stop.reason == fx[1].stop.reason, "trial %u: the "
		    "effects differ", (unsigned int)trial);
		if (context->failures != 0)
			break;
	}
	seq_fixture_fini(&f);
}

/*
 * The skip's batch alone: it installs the covered core's 2901 file and
 * monitor count and nothing else, ends with no batch open and no core
 * stopped, and a covered core that does not run is refused at the open,
 * which fails the sequencer. Each call is entered as seq_skip_apply()
 * enters it.
 */
static cm2_status_t
entered_skip_batch(seq_loops_run_t *run, uint64_t key, uint8_t cores,
    const seq_core_t registers[CM2_ARRAY_MAX_SECTIONS], bool *open_inside,
    cm2_error_t *error)
{
	cm2_status_t status;

	status = seq_enter(run->rig.seq, SEQ_ENTRY_RUN, error);
	if (status != CM2_OK)
		return (status);
	status = seq_skip_batch(run->rig.seq, &run->rig.env, key, cores,
	    registers, error);
	*open_inside = seq_batch_is_open(run->rig.seq);
	return (seq_leave(run->rig.seq, status, error));
}

static void
test_skip_batch(test_context_t *context)
{
	seq_core_t registers[CM2_ARRAY_MAX_SECTIONS];
	seq_loops_program_t program;
	seq_slot_result_t result;
	seq_loops_run_t run;
	cm2_error_t error = { 0 };
	const seq_core_t *core;
	bool open_inside = true;
	uint64_t key;

	self_loop(&program);
	if (!run_open(context, &run, context->fastpaths, 2,
	    CM2_BUDGET_UNLIMITED))
		return;
	seq_loops_install(&run, &program);
	if (!step(context, &run, &result))
		goto out;
	bzero(registers, sizeof(registers));
	registers[0] = *seq_core(run.rig.seq, 0);
	registers[0].reg[C] = 77;
	registers[0].pm_count = 99;
	registers[0].q = 55;
	key = run.rig.timing.next_start_tick;
	TEST_CHECK_STATUS(context, entered_skip_batch(&run, key, 0x1,
	    registers, &open_inside, &error), CM2_OK, &error);
	core = seq_core(run.rig.seq, 0);
	TEST_CHECK(context, core->reg[C] == 77 && core->pm_count == 99 &&
	    core->q != 55 && !open_inside &&
	    seq_running_mask(run.rig.seq) == 0x1, "the register file and "
	    "the count are installed, nothing else, no core stops");
	TEST_CHECK_STATUS(context, entered_skip_batch(&run, key, 0x3,
	    registers, &open_inside, &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, !open_inside &&
	    seq_failure(run.rig.seq) != NULL, "a refused skip leaves no batch "
	    "open and fails the sequencer");
out:
	seq_loops_close(&run);
}

/* An observer that calls seq_skip_apply() from inside a slot. */
typedef struct nested_skip {
	seq_loops_run_t	*run;
	cm2_status_t	status;
	uint32_t	calls;
} nested_skip_t;

static void
skip_inside_slot(void *self, uint32_t core CM2_UNUSED,
    const seq_samples_t *samples CM2_UNUSED,
    const seq_delta_t *delta CM2_UNUSED,
    const seq_effects_t *fx CM2_UNUSED)
{
	nested_skip_t *nested = self;
	cm2_error_t error = { 0 };
	seq_skip_result_t skipped;

	nested->calls++;
	nested->status = seq_skip_apply(nested->run->rig.seq,
	    &nested->run->rig.env, UINT64_MAX, &skipped, &error);
}

/*
 * seq_skip_apply() is an entry point. Called from inside a slot, it is
 * refused and fails the sequencer. Called on a failed sequencer, with a
 * summary at its head when seq-idle-skip is on, it is refused before it
 * changes the cost model, the budget or the array.
 */
static void
test_skip_funnel(test_context_t *context)
{
	seq_core_t registers[CM2_ARRAY_MAX_SECTIONS];
	seq_slot_observer_t observer;
	seq_loops_program_t program;
	seq_slot_result_t result;
	nested_skip_t nested;
	seq_loops_run_t run;
	cm2_error_t error = { 0 };
	seq_skip_result_t skipped = { .periods = 1 };
	uint64_t tick, used, cycle;
	bool open_inside;

	self_loop(&program);
	if (!run_open(context, &run, context->fastpaths, 1,
	    CM2_BUDGET_UNLIMITED))
		return;
	seq_loops_install(&run, &program);
	bzero(&nested, sizeof(nested));
	nested.run = &run;
	observer.self = &nested;
	observer.core_slot = skip_inside_slot;
	run.rig.env.observer = &observer;
	TEST_CHECK_STATUS(context, seq_rig_slot(&run.rig, &result, &error),
	    CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, nested.calls == 1 &&
	    nested.status == CM2_ERR_INTERNAL &&
	    seq_failure(run.rig.seq) != NULL &&
	    strstr(seq_failure(run.rig.seq)->message, "inside another") != NULL,
	    "a skip inside a slot is refused and fails the sequencer");
	seq_loops_close(&run);

	if (!run_open(context, &run, context->fastpaths, 1,
	    CM2_BUDGET_UNLIMITED))
		return;
	seq_loops_install(&run, &program);
	for (int i = 0; i < 4; i++) {
		if (!step(context, &run, &result))
			goto out;
	}
	bzero(registers, sizeof(registers));
	(void)entered_skip_batch(&run, run.rig.timing.next_start_tick, 0x3,
	    registers, &open_inside, &error);
	tick = run.rig.timing.next_start_tick;
	used = cm2_budget_used(&run.rig.budget, CM2_RESOURCE_MICROCYCLES);
	cycle = cm2_array_next_cycle(run.rig.array);
	TEST_CHECK_STATUS(context, seq_skip_apply(run.rig.seq, &run.rig.env,
	    UINT64_MAX, &skipped, &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, seq_failure(run.rig.seq) != NULL &&
	    (!skipping_on(context) ||
	    seq_skipper(run.rig.seq)->phase == SEQ_SKIP_SUMMARIZED) &&
	    skipped.periods == 0 && run.rig.timing.next_start_tick == tick &&
	    cm2_budget_used(&run.rig.budget, CM2_RESOURCE_MICROCYCLES) ==
	    used && cm2_array_next_cycle(run.rig.array) == cycle,
	    "a skip on a failed sequencer is refused and changes nothing");
out:
	seq_loops_close(&run);
}

static const test_case_t cases[] = {
	TEST_CASE(test_self_loop),
	TEST_CASE(test_marked_dispatch),
	TEST_CASE(test_counted_wait),
	TEST_CASE(test_counted_wait_traced),
	TEST_CASE(test_counted_waits_out_of_phase),
	TEST_CASE(test_strict_mode),
	TEST_CASE(test_core_exemption),
	TEST_CASE(test_environment_compare),
	TEST_CASE(test_repeats),
	TEST_CASE(test_status_repeats),
	TEST_CASE(test_k_edges),
	TEST_CASE(test_last_count_edges),
	TEST_CASE(test_budget_cap),
	TEST_CASE(test_cycle_cap),
	TEST_CASE(test_limit),
	TEST_CASE(test_lifetime_rules),
	TEST_CASE(test_lifetime_loop_while_zero),
	TEST_CASE(test_lifetime_condition_6),
	TEST_CASE(test_outcome_changes),
	TEST_CASE(test_environment_drift),
	TEST_CASE(test_read_zero),
	TEST_CASE(test_status_after_count),
	TEST_CASE(test_second_reader),
	TEST_CASE(test_untested_counter),
	TEST_CASE(test_environment_members),
	TEST_CASE(test_marked_bundles),
	TEST_CASE(test_gang_beside_held),
	TEST_CASE(test_monitor_modes),
	TEST_CASE(test_records_read_output),
	TEST_CASE(test_counting_word),
	TEST_CASE(test_counting_word_exits),
	TEST_CASE(test_skip_batch),
	TEST_CASE(test_skip_funnel),
	TEST_CASE(test_loops_pair),
};

int
main(void)
{
	return (test_main("seq_skip", cases, CM2_NITEMS(cases)));
}

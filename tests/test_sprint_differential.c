/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's differential suite (docs/design-sprint-fpu.md 11.4): random
 * streams of SPRINT words run on two machines with the part, one under
 * the case's fast-path set and a reference with none, so the lazy
 * settling of sprint-lazy meets the eager model and the narrowed marks of
 * sprint-narrow-marks meet the declared ones, under each engine. After
 * every few bundles the machines must agree on the canonical state, the
 * part's state among it, the run state and stop record and the inference
 * record (array_gen_differ()); every block of a section must hold its
 * section's control (invariant I4); and the marks must nest: the
 * reference's error mark covers the main machine's, since narrowing only
 * removes a mark where no error can fire, and a bundle idle on the
 * reference is idle on the main machine, which with sprint-lazy also
 * finds the bundles that only settle the part idle.
 *
 * The streams draw every operation and device: SOPs and ISOPs of every
 * encoding decode does not stop, the ISOPs both even and odd under
 * configurations of either EVEN-ODD bit, LBL and LBH with random
 * halves, SPRINT-RUG reads and writes of every register with and
 * without MB-ENABLE, register-4 values without the test modes or the
 * reserved size, NOPs, and memory writes from SPRINT, an ISOP's of
 * whole words or of one half at each node's row. The initial memory
 * holds random words, a few with check bits off by one or two bits in a
 * half, so loads detect. Machines of one node, of a partial block, of
 * whole blocks and of two and four sections. A stopped pair is replaced
 * by a fresh one.
 *
 * SPRINT's words that move no lanes, which the owner test refuses since
 * SPRINT takes part, are taken by the one-pass admission where SPRINT's
 * declarations say the step bus by bus would call none of its rows or
 * drive hooks: LBL and LBH, SOPs and SPRINT-RUG words without memory-bus
 * traffic, settling NOPs. Its memory-bus writes beside the NOPs the
 * streams put in the chips' opcode take it too, their lanes filled with
 * the stored words before SPRINT receives. The suite counts the words
 * that move no lanes which the main machine runs on the one-pass step
 * though the owner test refuses them; under the default set they must
 * reach ADMITTED_FLOOR. The memory-bus writes have their floor in the
 * array's differential suite. A divergence report says how many words
 * of either kind ran on the one-pass step since the machines last
 * agreed.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/fastpath.h>

#include "array/array_impl.h"
#include "array/array_types.h"
#include "array/generator.h"
#include "sprint/sprint_impl.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define DEFAULT_WORDS		40000
#define OTHER_WORDS		6000
#define STREAM_WORDS		600
#define COMPARE_EVERY		7
#define MEMORY_BITS		64
#define ADMITTED_FLOOR		100	/* words admitted beyond the owner test */

/* The shapes of the suite's machines. */
static const struct {
	uint32_t	processors;
	uint32_t	sections;
} shapes[] = {
	{ 32, 1 }, { 96, 1 }, { 1024, 1 }, { 2048, 2 }, { 4096, 4 },
};

typedef struct pair {
	test_context_t		*context;
	sprint_rig_t		 main;
	sprint_rig_t		 reference;
	array_gen_random_t	 random;
	uint64_t		 seed;
	uint64_t		 word;
	bool			 diverged;
	/*
	 * Where each word decodes on the main machine; the words it ran on
	 * the one-pass step though the owner test refuses them: those that
	 * move no lanes, and those of either kind since the machines last
	 * agreed.
	 */
	array_bundle_t		*decoded;
	uint64_t		 admitted;
	uint64_t		 admitted_since_agreement;
} pair_t;

/*
 * Report the first divergence of a stream, with how many words the
 * one-pass rule took beyond the owner test since the machines agreed.
 */
static void
diverge(pair_t *pair, const char *what, const char *detail)
{
	if (pair->diverged)
		return;
	pair->diverged = true;
	TEST_CHECK(pair->context, false, "seed 0x%" PRIx64 ", word %" PRIu64
	    ": %s: %s (%" PRIu64 " words admitted beyond the owner test since "
	    "the machines agreed)", pair->seed, pair->word, what, detail,
	    pair->admitted_since_agreement);
}

/* A bundle as the main machine decodes it, into pair->decoded. */
static const array_bundle_t *
decode_on_main(pair_t *pair, const cm2_bundle_t *bundle)
{
	array_decode_bundle(pair->main.machine.array, bundle, 0,
	    pair->decoded);
	return (pair->decoded);
}

/* Whether the owner test refuses some clocked section of a bundle. */
static bool
owner_test_refuses(const array_bundle_t *decoded)
{
	ARRAY_FOREACH_CLOCKED(sec, decoded->clocked) {
		if (!array_cycle_chips_only(array_bundle_cycle(decoded, sec),
		    sec))
			return (true);
	}
	return (false);
}

/* The main machine's count of bundles it ran on the one-pass step. */
static uint64_t
one_pass_bundles(const pair_t *pair)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_COUNTER,
		.field = CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES,
	};

	return (array_read_item(pair->main.machine.array, &item));
}

/* A random memory word in every node at every row, a few deviating. */
static void
fill_memory(pair_t *pair)
{
	uint32_t nodes = pair->main.processors / 32;

	for (uint32_t row = 0; row < MEMORY_BITS; row++) {
		for (uint32_t n = 0; n < nodes; n++) {
			uint32_t word = (uint32_t)array_gen_next(&pair->random);
			uint8_t lo = 0, hi = 0;

			if (array_gen_one_in(&pair->random, 24))
				lo = (uint8_t)(1U << array_gen_below(
				    &pair->random, 6));
			if (array_gen_one_in(&pair->random, 48))
				hi = (uint8_t)(3U << array_gen_below(
				    &pair->random, 5));
			if (!sprint_rig_store(&pair->main, n, row, word, lo,
			    hi) || !sprint_rig_store(&pair->reference, n, row,
			    word, lo, hi)) {
				diverge(pair, "initial state", "a store was "
				    "refused");
				return;
			}
		}
	}
}

/*
 * Whether decode stops a word on this version, with the ISOP model, so
 * that an SOP or ISOP is drawn until one decodes.
 */
static bool
stops_at_decode(const sprint_rig_t *rig, uint32_t op, uint32_t instr)
{
	sprint_config_t config;
	cm2_cycle_fields_t fields;
	array_part_cycle_t slot;

	bzero(&config, sizeof(config));
	config.version = rig->version;
	config.fpu = CM2_FPU_NONE;
	config.fastpaths = cm2_fastpath_set_none();
	config.isop_model = true;
	bzero(&fields, sizeof(fields));
	bzero(&slot, sizeof(slot));
	fields.sprint_op = (uint8_t)op;
	fields.instr = (uint16_t)instr;
	sprint_decode(&config, &fields, &slot);
	return (slot.action.decode_stop != ARRAY_STOP_NONE);
}

/* A configuration value no write stops on: bits 10:9 clear, size < 3. */
static uint32_t
safe_config(array_gen_random_t *random)
{
	uint32_t value = (uint32_t)array_gen_next(random) & 0x709ff;

	if ((value & 0x180) == 0x180)
		value &= ~UINT32_C(0x100);
	return (value);
}

/*
 * Issue one bundle on both machines, each executing it; the marks must
 * nest. A bundle the main machine runs on the one-pass step though the
 * owner test refuses it is counted, toward the floor where no part reads
 * the lanes.
 */
static void
issue_both(pair_t *pair, const cm2_bundle_t *bundle)
{
	cm2_array_issued_t main_issued, reference_issued;
	const array_bundle_t *decoded = decode_on_main(pair, bundle);
	bool refused = owner_test_refuses(decoded);
	bool reads_lanes = decoded->lanes_read;
	uint64_t one_pass = one_pass_bundles(pair);
	cm2_error_t error;

	if (sprint_rig_run_marked(&pair->main, bundle, &main_issued,
	    &error) != CM2_OK || sprint_rig_run_marked(&pair->reference,
	    bundle, &reference_issued, &error) != CM2_OK) {
		diverge(pair, "issue", error.message);
		return;
	}
	if (refused && one_pass_bundles(pair) != one_pass) {
		if (!reads_lanes)
			pair->admitted++;
		pair->admitted_since_agreement++;
	}
	if (main_issued.may_stop != reference_issued.may_stop)
		diverge(pair, "marks", "the may_stop marks differ");
	else if (main_issued.may_raise_error &&
	    !reference_issued.may_raise_error)
		diverge(pair, "marks", "an error mark the reference lacks");
	else if (reference_issued.idle && !main_issued.idle)
		diverge(pair, "marks", "an idle bundle of the reference is "
		    "not idle");
	pair->word++;
}

/*
 * One word, its records marked in one bundle of four with random
 * provenance bits, which the recorders take for the values the cycle
 * uses: whether a part merely takes part in a bundle must not count as
 * using its fields. The odd flip-flop picks the half WE-CNTL 2 writes.
 */
static void
issue_word_odd(pair_t *pair, uint32_t op, uint32_t instr, uint32_t maddr,
    uint8_t we_cntl, bool odd)
{
	cm2_bundle_t bundle = sprint_rig_bundle(&pair->main, op, instr, maddr,
	    we_cntl);

	for (uint32_t sec = 0; sec < CM2_ARRAY_MAX_SECTIONS; sec++)
		bundle.section[sec].fields.odd = odd;

	if (array_gen_one_in(&pair->random, 4)) {
		uint8_t provenance = (uint8_t)(1U + array_gen_below(
		    &pair->random, (1U << CM2_PROVENANCE_NBITS) - 1U));

		for (uint32_t sec = 0; sec < CM2_ARRAY_MAX_SECTIONS; sec++)
			bundle.section[sec].provenance = provenance;
	}
	issue_both(pair, &bundle);
}

static void
issue_word(pair_t *pair, uint32_t op, uint32_t instr, uint32_t maddr,
    uint8_t we_cntl)
{
	issue_word_odd(pair, op, instr, maddr, we_cntl, false);
}

/* One random step of the stream: a word, or a few that belong together. */
static void
draw_step(pair_t *pair)
{
	array_gen_random_t *random = &pair->random;
	uint32_t maddr = array_gen_below(random, MEMORY_BITS);
	uint32_t instr = array_gen_below(random, 0x10000);
	uint32_t kind = array_gen_below(random, 16);
	uint32_t value;

	if (kind < 7) {			/* an SOP */
		while (stops_at_decode(&pair->main, SPRINT_RIG_SOP, instr))
			instr = array_gen_below(random, 0x10000);
		/* An MB read may write memory, whole words only. */
		issue_word(pair, SPRINT_RIG_SOP, instr, maddr,
		    (instr & 0x400) != 0 && (instr & 0xe000) != 0 &&
		    array_gen_one_in(random, 2) ? 1 : 0);
	} else if (kind < 9) {		/* LBL, LBH */
		issue_word(pair, kind == 7 ? SPRINT_RIG_LBL : SPRINT_RIG_LBH,
		    instr, 0, 0);
	} else if (kind < 13) {		/* SPRINT-RUG */
		uint32_t reg = array_gen_below(random, 10);
		bool read = array_gen_one_in(random, 2);
		bool mb_enable = array_gen_one_in(random, 3);

		if (!read && reg == 4) {
			value = safe_config(random);
			issue_word(pair, SPRINT_RIG_LBL, value & 0xffff, 0, 0);
			issue_word(pair, SPRINT_RIG_LBH, value >> 16, 0, 0);
		}
		if (pair->main.version == CM2_SPRINT_VERSION_1 && !read &&
		    reg == 5 && array_gen_one_in(random, 2))
			issue_word(pair, SPRINT_RIG_LBH, 0, 0, 0);
		issue_word(pair, SPRINT_RIG_RUG, sprint_rig_rug(read, reg,
		    mb_enable), maddr, read && mb_enable ? 1 : 0);
	} else if (kind < 15) {		/* an ISOP */
		while (stops_at_decode(&pair->main, SPRINT_RIG_ISOP, instr))
			instr = array_gen_below(random, 0x10000);
		/*
		 * An MB read may write memory at the nodes' rows, whole words
		 * (WE-CNTL 1) or the half the odd flip-flop names (WE-CNTL 2).
		 */
		issue_word_odd(pair, SPRINT_RIG_ISOP, instr, maddr,
		    (instr & 0x400) != 0 && (instr & 0xe000) != 0 ?
		    (uint8_t)array_gen_below(random, 3) : 0,
		    array_gen_one_in(random, 2));
	} else {			/* NOPs, which settle */
		for (uint32_t i = array_gen_below(random, 3); i > 0; i--)
			issue_word(pair, SPRINT_RIG_NOP, instr, maddr, 0);
		issue_word(pair, SPRINT_RIG_NOP, 0, 0, 0);
	}
}

static void
compare(pair_t *pair)
{
	array_gen_rows_t rows;
	char difference[CM2_ERROR_MESSAGE_MAX];

	if (pair->diverged)
		return;
	bzero(&rows, sizeof(rows));
	if (array_gen_differ(&pair->main.machine, &pair->reference.machine,
	    true, &rows, difference, sizeof(difference)))
		diverge(pair, "the machines differ", difference);
	else if (!sprint_check_control(pair->main.machine.sprint) ||
	    !sprint_check_control(pair->reference.machine.sprint))
		diverge(pair, "control", "a block's control differs from its "
		    "section's");
	else
		pair->admitted_since_agreement = 0;
}

/*
 * The entries a suite's streams must have exercised between them, so a
 * generator that stopped reaching loads, detections or the pipeline
 * shows.
 */
static const cm2_inference_t covered[] = {
	CM2_INFERENCE_SPRINT_LOAD_CHECK,
	CM2_INFERENCE_SPRINT_CHART_UNDEFINED,
	CM2_INFERENCE_SPRINT_TURNAROUND,
	CM2_INFERENCE_SPRINT_RUG_READ_HIGH,
	CM2_INFERENCE_FLOAT_BUS_UNDRIVEN_ONES,
	CM2_INFERENCE_SPRINT_POWER_UP_ZERO,
	CM2_INFERENCE_SPRINT_OUTPUTS,
	CM2_INFERENCE_SPRINT_EVEN_ODD,
	CM2_INFERENCE_SPRINT_BOUND_COMPARE,
};

/*
 * Run streams until words words have been issued under the case's set;
 * with floor, the words admitted beyond the owner test must reach
 * ADMITTED_FLOOR where the set runs the one-pass step.
 */
static void
run_streams(test_context_t *context, uint64_t words, bool floor)
{
	bool seen[CM2_NITEMS(covered)] = { false };
	uint64_t issued = 0, streams = 0, stopped = 0;
	pair_t pair;

	bzero(&pair, sizeof(pair));
	pair.context = context;
	pair.decoded = calloc(1, sizeof(array_bundle_t) +
	    CM2_ARRAY_MAX_SECTIONS * sizeof(array_cycle_t));
	if (!TEST_REQUIRE(context, pair.decoded != NULL, "out of memory"))
		return;
	for (uint64_t stream = 0; issued < words; stream++) {
		size_t s = stream % CM2_NITEMS(shapes);
		cm2_sprint_t version = (stream / CM2_NITEMS(shapes)) % 2 == 0 ?
		    CM2_SPRINT_VERSION_2 : CM2_SPRINT_VERSION_1;
		cm2_error_t error;

		pair.seed = UINT64_C(0x5eed0000) + stream;
		pair.word = 0;
		pair.diverged = false;
		pair.admitted_since_agreement = 0;
		array_gen_seed(&pair.random, pair.seed);
		if (!TEST_REQUIRE_STATUS(context, sprint_rig_open(&pair.main,
		    shapes[s].processors, MEMORY_BITS, shapes[s].sections,
		    version, context->fastpaths, &error), CM2_OK, &error))
			break;
		if (!TEST_REQUIRE_STATUS(context, sprint_rig_open(
		    &pair.reference, shapes[s].processors, MEMORY_BITS,
		    shapes[s].sections, version, cm2_fastpath_set_none(),
		    &error), CM2_OK, &error)) {
			sprint_rig_close(&pair.main);
			break;
		}
		fill_memory(&pair);
		while (!pair.diverged && pair.word < STREAM_WORDS &&
		    cm2_array_run_state(pair.main.machine.array) !=
		    CM2_ARRAY_STOPPED) {
			draw_step(&pair);
			if (pair.word % COMPARE_EVERY == 0)
				compare(&pair);
		}
		compare(&pair);
		issued += pair.word;
		streams++;
		if (cm2_array_run_state(pair.main.machine.array) ==
		    CM2_ARRAY_STOPPED)
			stopped++;
		for (size_t i = 0; i < CM2_NITEMS(covered); i++)
			seen[i] = seen[i] || sprint_rig_recorded(&pair.main,
			    covered[i]);
		sprint_rig_close(&pair.main);
		sprint_rig_close(&pair.reference);
		if (pair.diverged)
			break;
	}
	free(pair.decoded);
	if (issued < words)
		return;
	TEST_CHECK(context, stopped * 4 <= streams, "%" PRIu64 " of %" PRIu64
	    " streams stopped", stopped, streams);
	for (size_t i = 0; i < CM2_NITEMS(covered); i++)
		TEST_CHECK(context, seen[i], "no stream recorded %s",
		    cm2_inference_info(covered[i])->name);
	if (floor && cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_PACKED) && cm2_fastpath_enabled(
	    context->fastpaths, CM2_FASTPATH_ARRAY_CHIPS_ALONE))
		TEST_CHECK(context, pair.admitted >= ADMITTED_FLOOR, "%" PRIu64
		    " words ran on the one-pass step beyond the owner test; "
		    "%d needed", pair.admitted, ADMITTED_FLOOR);
}

static void
test_streams(test_context_t *context)
{
	bool default_set = cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default());

	run_streams(context, default_set ? DEFAULT_WORDS : OTHER_WORDS,
	    default_set);
}

/*
 * A bundle in which SPRINT does nothing, a NOP whose FPU fields load no
 * latch, with one provenance bit set, on a machine with FPUs of a type
 * or none: the eager reference, whose part settles in every bundle,
 * records what the lazy machine records, so settling consumes no bundle
 * field (design-sprint-fpu.md 6.8). The lazy machine runs the harness's
 * set, the eager one the same set without sprint-lazy.
 */
static void
check_settling(test_context_t *context, cm2_fpu_t fpu, uint32_t bit)
{
	cm2_fastpath_set_t lazy = context->fastpaths;
	cm2_fastpath_set_t eager = cm2_fastpath_set_without(lazy,
	    CM2_FASTPATH_SPRINT_LAZY);
	sprint_rig_t lazy_rig, eager_rig;
	array_gen_rows_t rows;
	char difference[CM2_ERROR_MESSAGE_MAX];
	cm2_bundle_t bundle;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open_fpu(&lazy_rig, 64,
	    MEMORY_BITS, 1, CM2_SPRINT_VERSION_2, fpu, lazy, &error), CM2_OK,
	    &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open_fpu(&eager_rig, 64,
	    MEMORY_BITS, 1, CM2_SPRINT_VERSION_2, fpu, eager, &error), CM2_OK,
	    &error)) {
		sprint_rig_close(&lazy_rig);
		return;
	}
	bundle = sprint_rig_bundle(&lazy_rig, SPRINT_RIG_NOP, 0x0ff0, 5, 0);
	for (uint32_t sec = 0; sec < CM2_ARRAY_MAX_SECTIONS; sec++)
		bundle.section[sec].provenance = (uint8_t)(1U << bit);
	TEST_CHECK_STATUS(context, sprint_rig_run(&lazy_rig, &bundle, &error),
	    CM2_OK, &error);
	TEST_CHECK_STATUS(context, sprint_rig_run(&eager_rig, &bundle,
	    &error), CM2_OK, &error);
	bzero(&rows, sizeof(rows));
	TEST_CHECK(context, !array_gen_differ(&lazy_rig.machine,
	    &eager_rig.machine, true, &rows, difference, sizeof(difference)),
	    "FPU %d, provenance bit %u: lazy and eager settling differ: %s",
	    (int)fpu, bit, difference);
	sprint_rig_close(&lazy_rig);
	sprint_rig_close(&eager_rig);
}

/* Settling consumes no field without FPUs and with either FPU type. */
static void
test_settling_uses_no_field(test_context_t *context)
{
	static const cm2_fpu_t fpus[] = {
		CM2_FPU_NONE, CM2_FPU_WTL3132, CM2_FPU_WTL3164,
	};

	for (size_t f = 0; f < CM2_NITEMS(fpus); f++) {
		for (uint32_t bit = 0; bit < CM2_PROVENANCE_NBITS; bit++)
			check_settling(context, fpus[f], bit);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_settling_uses_no_field),
	TEST_CASE(test_streams),
};

int
main(void)
{
	return (test_main("sprint_differential", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The engines' differential suite. Random machines and bundle streams from
 * the differential generator (src/array/generator.h) run on two machines:
 * one with the case's fast-path set, which under every set but the empty
 * one runs the packed engine, and a reference machine with no fast paths.
 * Now and then the stream repeats a period of bundles, through
 * cm2_array_repeat() on both machines; a repeat counts all its copies.
 * Now and then the stream issues a few bundles twice, the second time
 * under an audit on both machines: the two verdicts must agree, and a
 * quiet one must agree with the canonical walk taken before the window
 * and after each of its bundles (check_audited_window()).
 * At every drain, at random points of the stream, the two must agree on
 * the issue marks of every bundle and repeat, the canonical state
 * without memory,
 * the rows the drained bundles addressed, the run state and stop record,
 * and the inference record; at every stop and at the end of each stream,
 * on the whole canonical state. A stopped machine is replaced by a fresh
 * random one.
 *
 * The suite executes DEFAULT_BUNDLES bundles under the default fast-path
 * set and OTHER_BUNDLES under each other set; a stopping bundle and those
 * the array discards after it are issued but not counted.
 *
 * On one seed in two both machines model SPRINT, version 2, without
 * FPUs, with WTL3132 FPUs or with WTL3164 FPUs by thirds, where the
 * shape allows it, and the stream draws SPRINT's words beside every
 * opcode (array_gen_stream_sprint()). The reference machine then keeps
 * the main machine's sprint-lazy and sprint-narrow-marks, which change
 * SPRINT's marks and the bundles it acts in, and SPRINT's own suite
 * compares with their references.
 *
 * The bundles the one-pass admission takes beyond the owner test
 * (array_chips_alone() and array_cycle_chips_only()) are counted, by the
 * behavior their decode shows, where the main machine's chips-alone
 * counter says it executed them on the one-pass step: strobes, the
 * router's value reads, its register writes, LOADIs at a board,
 * SPRINT's words that move no lanes, and the bundles in which a part
 * reads the lanes, SPRINT's memory-bus writes, whose lanes the one pass
 * fills first; and of the bundles that latch on the cube wires, those in
 * which a chip under WDS 19 sends a nonzero wire output of the router,
 * those whose sends read no wire output, those in which no chip sends
 * and those whose send loads R, which the lanes' fill serves. A spy on
 * the main machine's router value hook tells the WDS behaviors
 * (wire_spy_value()). Only bundles issued one at a time are counted,
 * both machines drained around each. Under the default set each
 * behavior must reach WIDENED_FLOOR, and a divergence report says how
 * many such bundles were issued since the machines last agreed, and how
 * many of them had a part reading the lanes and how many ran the cube
 * bus on the one pass.
 * CM2_DIFFERENTIAL_SCALE, a positive integer in the environment,
 * multiplies both, which is how `make check-differential` runs the long
 * suite. A divergence is reported with the stream's seed and bundle,
 * which replay it.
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
#include <cm2/inference.h>

#include "array/array_impl.h"
#include "array/generator.h"
#include "array/packed_engine.h"
#include "array/ref_engine.h"
#include "array/testprog_impl.h"

#include "harness.h"

#define DEFAULT_BUNDLES		200000
#define OTHER_BUNDLES		20000
#define STREAM_BUNDLES		4096	/* the longest stream per machine */
#define SCALE_LIMIT		1000
#define ISSUED_PER_EXECUTED	2	/* most issued per executed bundle */
#define REPEAT_ODDS		32	/* one step in 32 repeats a period */
#define REPEAT_BUNDLES		64	/* the most bundles of one repeat */
#define AUDIT_ODDS		64	/* one step in 64 audits a window */
#define AUDIT_BUNDLES		8	/* the most bundles of one window */
#define WIDENED_FLOOR		100	/* bundles of each widened behavior */

/* A pair of machines running one stream, and where the stream is. */
/*
 * What one bundle a stream issued exercises of the clocked mask and the
 * marks, and where its copies fall: copy k of bundle b of a period issued
 * from bundle index first is bundle first + b + k * period of the stream.
 */
#define COVERAGE_PARTIAL	0x1	/* clocks some sections only */
#define COVERAGE_MARKED		0x2	/* a clocked record sets a mask bit */
/*
 * The widened behaviors: those of a bundle the main machine's decode
 * admits to the one-pass step though the owner test refuses one of its
 * clocked sections' cycles.
 */
#define WIDENED_STROBE		0x1	/* the lights act */
#define WIDENED_ROUTER_READ	0x2	/* the chips read the router */
#define WIDENED_ROUTER_WRITE	0x4	/* a RUG write of a router register */
#define WIDENED_BOARD_LOADI	0x8	/* a LOADI at a board */
#define WIDENED_SPRINT		0x10	/* SPRINT acts, reading no lanes */
#define WIDENED_LANE_READ	0x20	/* a part reads the filled lanes */
#define WIDENED_LATCH_WIRES	0x40	/* a nonzero wire output sent */
#define WIDENED_LATCH_NO_WIRE	0x80	/* sends that read no wire output */
#define WIDENED_LATCH_NO_SENDER	0x100	/* no chip sends */
#define WIDENED_LATCH_FILLED	0x200	/* a send that loads R, filled */
#define WIDENED_CUBE_BUS	0x400	/* the one pass runs the cube bus */

/*
 * The spy on the main machine's router value hook: the router's own
 * operations, and for the bundle being counted, whether the cube bus
 * read the router's wire output and whether a read returned nonzero.
 */
static cm2_array_part_ops_t		 wire_spy_ops;
static const cm2_array_part_ops_t	*wire_spy_real;
static struct {
	bool	read;
	bool	nonzero;
} wire_spy;

typedef struct coverage {
	uint64_t	first;
	uint64_t	copies;
	uint32_t	period;
	uint32_t	b;
	uint8_t		kinds;
} coverage_t;

typedef struct pair {
	test_context_t		*context;
	array_gen_machine_t	 main;
	array_gen_machine_t	 reference;
	array_gen_stream_t	 stream;
	uint64_t		 seed;
	uint64_t		 bundle;	/* bundles issued so far */
	array_gen_rows_t	 rows;		/* since a comparison */
	bool			 diverged;
	bool			 quiet;		/* a divergence is expected */
	coverage_t		*coverage;	/* one per bundle issued */
	size_t			 coverage_count;
	size_t			 coverage_capacity;
	bool			 coverage_lost;	/* out of memory */
	uint64_t		 quiet_windows;	/* audited and quiet */
	/*
	 * Where note_coverage() decodes each bundle on the main machine, or
	 * NULL to leave the widened behaviors uncounted; the bundles with a
	 * widened behavior issued since the machines last agreed; and of
	 * those issued one at a time, the ones the main machine ran on the
	 * one-pass step, by behavior.
	 */
	array_bundle_t		*decoded;
	uint64_t		 widened_since_agreement;
	uint64_t		 lane_reads_since_agreement;
	uint64_t		 cube_buses_since_agreement;
	uint64_t		 strobes;
	uint64_t		 router_reads;
	uint64_t		 router_writes;
	uint64_t		 board_loadis;
	uint64_t		 sprint_words;
	uint64_t		 lane_reads;
	uint64_t		 latch_wires;
	uint64_t		 latch_no_wire;
	uint64_t		 latch_no_sender;
	uint64_t		 latch_filled;
} pair_t;

static uint32_t
scale(void)
{
	const char *text = getenv("CM2_DIFFERENTIAL_SCALE");
	char *end;
	unsigned long value;

	if (text == NULL || *text == '\0')
		return (1);
	value = strtoul(text, &end, 10);
	if (*end != '\0' || value == 0 || value > SCALE_LIMIT)
		return (1);
	return ((uint32_t)value);
}

/* A path counter of a machine: the cycle count or a count of bundles. */
static uint64_t
counter(const array_gen_machine_t *machine, cm2_array_counter_t field)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_COUNTER, .field = field,
	};

	return (array_read_item(machine->array, &item));
}

/*
 * Report the first divergence of a stream: what differs, and how, and how
 * many bundles the one-pass rule takes beyond the owner test ran since
 * the machines last agreed, which tells a fault of the widened admission
 * from one of the one-pass step itself, and how many of those had a part
 * reading the lanes and how many ran the cube bus on the one pass, which
 * tell a fault of the lanes' fill or of the cube bus.
 */
static void
diverge(pair_t *pair, const char *what, const char *detail)
{
	if (pair->diverged)
		return;
	pair->diverged = true;
	if (pair->quiet)
		return;
	TEST_CHECK(pair->context, false, "seed 0x%" PRIx64 ", bundle %" PRIu64
	    ": %s: %s (%" PRIu64 " bundles admitted beyond the owner test "
	    "since the machines agreed, %" PRIu64 " of them with a part "
	    "reading the lanes, %" PRIu64 " with the cube bus)", pair->seed,
	    pair->bundle, what, detail, pair->widened_since_agreement,
	    pair->lane_reads_since_agreement,
	    pair->cube_buses_since_agreement);
}

/*
 * The canonical state, whole or without memory and then the rows the
 * bundles since the last comparison addressed; the run states and stop
 * records; the inference records (array_gen_differ()).
 */
static void
compare_pair(pair_t *pair, bool whole)
{
	char difference[CM2_ERROR_MESSAGE_MAX];

	if (pair->diverged)
		return;
	if (array_gen_differ(&pair->main, &pair->reference, whole, &pair->rows,
	    difference, sizeof(difference)))
		diverge(pair, "the machines differ", difference);
	else {
		pair->widened_since_agreement = 0;
		pair->lane_reads_since_agreement = 0;
		pair->cube_buses_since_agreement = 0;
	}
}

/*
 * The packed engine keeps every bit beyond the machine's processors zero,
 * in every element and in the words that only round an element up.
 */
static void
check_padding(pair_t *pair)
{
	const cm2_array_t *array = pair->main.array;
	const packed_engine_t *engine;

	if (array->engine_ops != &packed_engine_ops)
		return;
	engine = array->engine;
	for (int e = 0; e < PACKED_ELEMENT_COUNT; e++) {
		const uint64_t *words = engine->current[e];
		uint64_t stray = words[engine->used_words - 1] &
		    ~engine->last_mask;

		for (uint32_t w = engine->used_words; w < engine->words; w++)
			stray |= words[w];
		if (stray != 0) {
			diverge(pair, "padding", "a packed element holds bits "
			    "beyond the processors");
			return;
		}
	}
}

static void
restore_both(void *self, const cm2_array_item_t *item, uint64_t value)
{
	pair_t *pair = self;
	cm2_error_t error;

	if (cm2_array_restore(pair->main.array, item, value, &error) !=
	    CM2_OK || cm2_array_restore(pair->reference.array, item, value,
	    &error) != CM2_OK)
		diverge(pair, "initial state", error.message);
}

/* Whether the two machines' issue results agree. */
static bool
issued_agree(const cm2_array_issued_t *main,
    const cm2_array_issued_t *reference)
{
	return (main->run == reference->run &&
	    main->may_stop == reference->may_stop &&
	    main->may_raise_error == reference->may_raise_error &&
	    main->idle == reference->idle);
}

/* Issue one bundle on both machines; their marks must agree. */
static void
issue_both(pair_t *pair, const cm2_bundle_t *bundle)
{
	cm2_array_issued_t main_issued, reference_issued;
	cm2_error_t error;

	if (cm2_array_issue(pair->main.array, bundle, &main_issued,
	    &error) != CM2_OK || cm2_array_issue(pair->reference.array, bundle,
	    &reference_issued, &error) != CM2_OK) {
		diverge(pair, "issue", error.message);
		return;
	}
	if (!issued_agree(&main_issued, &reference_issued))
		diverge(pair, "issue", "the marks or run states differ");
}

/*
 * Whether a section reads the router's values other than through its
 * cube code: the cube table's entry names the router among the parts
 * whose values it reads wherever the code sends, which the latching
 * behaviors count instead.
 */
static bool
reads_router(const array_cycle_t *cycle, uint32_t s)
{
	for (uint32_t rank = 0; rank < ARRAY_ACTION_RANKS; rank++) {
		const array_action_t *action =
		    array_section_action(cycle, s, rank);

		if (rank != ARRAY_TABLE_CUBE && action != NULL &&
		    (action->value_parts >> CM2_ARRAY_PART_ROUTER & 1) != 0)
			return (true);
	}
	return (false);
}

/*
 * The latching behaviors of a decoded bundle that latches, from its
 * records and the wire spy: a chip under WDS 19 sent a nonzero wire
 * output; some section sends but the cube bus read no wire output; no
 * section sends, as under code 7; a sending section's cycle loads R,
 * which the lanes' fill serves (array_cube_send_reads_lanes()).
 */
static uint16_t
latching_kinds(const array_bundle_t *decoded)
{
	bool sends = false;
	uint16_t kinds = 0;

	ARRAY_FOREACH_CLOCKED(s, decoded->clocked) {
		const array_cycle_t *cycle = array_bundle_cycle(decoded, s);

		sends |= cycle->cube_sends != 0;
		if (array_cube_send_reads_lanes(cycle, s))
			kinds |= WIDENED_LATCH_FILLED;
	}
	if (!sends)
		kinds |= WIDENED_LATCH_NO_SENDER;
	else if (wire_spy.nonzero)
		kinds |= WIDENED_LATCH_WIRES;
	else if (!wire_spy.read)
		kinds |= WIDENED_LATCH_NO_WIRE;
	return (kinds);
}

/*
 * The widened behaviors of a bundle, from its decode on the main machine,
 * where that machine runs the one-pass step: none unless the admission
 * takes the bundle and the owner test refuses some clocked section's
 * cycle. The latching behaviors read the wire spy, so they are known
 * only once the bundle has executed (count_widened()). Every bundle the
 * owner test passes and whose lane rule is closed must be admitted,
 * whatever its cube code.
 */
static uint16_t
widened_kinds(pair_t *pair, const cm2_bundle_t *bundle)
{
	cm2_array_t *array = pair->main.array;
	array_bundle_t *decoded = pair->decoded;
	bool owner_test = true, lane_rules_closed = true;
	uint16_t kinds = 0;

	if (decoded == NULL || !array->step_alone)
		return (0);
	array_decode_bundle(array, bundle, 0, decoded);
	ARRAY_FOREACH_CLOCKED(s, decoded->clocked) {
		const array_cycle_t *cycle = array_bundle_cycle(decoded, s);
		const array_part_cycle_t *router =
		    &cycle->parts.slot[CM2_ARRAY_PART_ROUTER];

		if (!array_cycle_chips_only(cycle, s))
			owner_test = false;
		if (array_lane_rules_open(&array->params, cycle, s) != 0)
			lane_rules_closed = false;
		if (cycle->lights != NULL)
			kinds |= WIDENED_STROBE;
		if (reads_router(cycle, s))
			kinds |= WIDENED_ROUTER_READ;
		if (router->acts && cycle->op == ARRAY_OP_RUG)
			kinds |= WIDENED_ROUTER_WRITE;
		if (cycle->op == ARRAY_OP_LOADI &&
		    (cycle->selection[s].used_parts >>
		    CM2_ARRAY_PART_MATRIX_BOARD & 1) != 0)
			kinds |= WIDENED_BOARD_LOADI;
		if (cycle->parts.slot[CM2_ARRAY_PART_SPRINT].acts &&
		    !decoded->lanes_read)
			kinds |= WIDENED_SPRINT;
	}
	if (decoded->lanes_read)
		kinds |= WIDENED_LANE_READ;
	if (decoded->cube_bus)
		kinds |= WIDENED_CUBE_BUS;
	if (owner_test && lane_rules_closed && !decoded->chips_alone)
		diverge(pair, "admission", "a bundle the owner test passes "
		    "under closed lane rules is not admitted");
	if (!decoded->chips_alone || owner_test)
		return (0);
	return (kinds);
}

/*
 * Note what bundle b of a period, issued copies times from the stream's
 * next bundle index, exercises of the clocked mask and the marks, which
 * are counted where the copies fall; returns its widened behaviors,
 * which the caller counts where the bundle executes.
 */
static uint16_t
note_coverage(pair_t *pair, const cm2_bundle_t *bundle, uint32_t period,
    uint32_t b, uint64_t copies)
{
	uint32_t every = (1U << pair->main.params.sections) - 1;
	coverage_t *entry;
	uint16_t widened = widened_kinds(pair, bundle);
	uint8_t kinds = 0;

	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		const cm2_section_record_t *record = &bundle->section[s];

		if ((record->provenance | record->inferred |
		    record->seq_marks) != 0)
			kinds |= COVERAGE_MARKED;
	}
	if (bundle->clocked != every)
		kinds |= COVERAGE_PARTIAL;
	if (widened != 0)
		pair->widened_since_agreement += copies;
	if ((widened & WIDENED_LANE_READ) != 0)
		pair->lane_reads_since_agreement += copies;
	if ((widened & WIDENED_CUBE_BUS) != 0)
		pair->cube_buses_since_agreement += copies;
	if (kinds == 0)
		return (widened);
	if (pair->coverage_count == pair->coverage_capacity) {
		size_t capacity = pair->coverage_capacity * 2 + 64;
		coverage_t *grown = realloc(pair->coverage,
		    capacity * sizeof(*grown));

		if (grown == NULL) {
			pair->coverage_lost = true;
			return (widened);
		}
		pair->coverage = grown;
		pair->coverage_capacity = capacity;
	}
	entry = &pair->coverage[pair->coverage_count++];
	entry->first = pair->bundle;
	entry->copies = copies;
	entry->period = period;
	entry->b = b;
	entry->kinds = kinds;
	return (widened);
}

/*
 * The main machine's count of bundles it ran on the one-pass step, once
 * both machines have executed every bundle issued to them, so that their
 * run states stay alike for issue's comparison; false if either failed.
 */
static bool
one_pass_bundles(pair_t *pair, uint64_t *count)
{
	cm2_array_view_t view;

	if (cm2_array_observe(pair->main.array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || cm2_array_observe(pair->reference.array,
	    CM2_ARRAY_NOW, &view, NULL) != CM2_OK)
		return (false);
	*count = counter(&pair->main, CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES);
	return (true);
}

/*
 * Count a bundle's widened behaviors, which the one-pass step ran, and
 * if it latched, its latching behaviors (latching_kinds()) from its
 * decode, which pair->decoded still holds.
 */
static void
count_widened(pair_t *pair, uint16_t widened)
{
	if (pair->decoded->latching != 0)
		widened |= latching_kinds(pair->decoded);
	if ((widened & WIDENED_STROBE) != 0)
		pair->strobes++;
	if ((widened & WIDENED_ROUTER_READ) != 0)
		pair->router_reads++;
	if ((widened & WIDENED_ROUTER_WRITE) != 0)
		pair->router_writes++;
	if ((widened & WIDENED_BOARD_LOADI) != 0)
		pair->board_loadis++;
	if ((widened & WIDENED_SPRINT) != 0)
		pair->sprint_words++;
	if ((widened & WIDENED_LANE_READ) != 0)
		pair->lane_reads++;
	if ((widened & WIDENED_LATCH_WIRES) != 0)
		pair->latch_wires++;
	if ((widened & WIDENED_LATCH_NO_WIRE) != 0)
		pair->latch_no_wire++;
	if ((widened & WIDENED_LATCH_NO_SENDER) != 0)
		pair->latch_no_sender++;
	if ((widened & WIDENED_LATCH_FILLED) != 0)
		pair->latch_filled++;
}

/*
 * The copies of a noted bundle among the first committed bundles of the
 * stream: the array commits bundles in issue order, and a stop discards
 * the stopping bundle and every bundle after it.
 */
static uint64_t
committed_copies(const coverage_t *entry, uint64_t committed)
{
	uint64_t index = entry->first + entry->b;
	uint64_t copies;

	if (committed <= index)
		return (0);
	copies = (committed - index + entry->period - 1) / entry->period;
	return (copies < entry->copies ? copies : entry->copies);
}

/*
 * Issue one bundle on both machines and note the rows it addresses,
 * comparing first when they might not fit, so every addressed row is
 * compared. A bundle with a widened behavior is counted when the main
 * machine's chips-alone counter, read with both machines drained before
 * and after it, shows that it ran on the one-pass step, which a stop
 * before or at it prevents. The wire spy starts afresh once the machines
 * have drained before it, so it sees this bundle alone.
 */
static void
issue_noted(pair_t *pair, const cm2_bundle_t *bundle)
{
	uint16_t widened = note_coverage(pair, bundle, 1, 0, 1);
	uint64_t before = 0, after = 0;
	bool counted = widened != 0 && one_pass_bundles(pair, &before);

	bzero(&wire_spy, sizeof(wire_spy));
	if (!array_gen_rows_fit(&pair->rows, pair->main.params.sections, 1))
		compare_pair(pair, false);
	array_gen_rows_note(&pair->rows, &pair->main.params, bundle);
	issue_both(pair, bundle);
	if (counted && one_pass_bundles(pair, &after) && after == before + 1)
		count_widened(pair, widened);
}

/*
 * Repeat a period on both machines, noting the rows its bundles address
 * as issue_noted() does; their marks must agree.
 */
static void
repeat_noted(pair_t *pair, const cm2_bundle_t *bundles, uint32_t period,
    uint64_t count)
{
	cm2_array_issued_t main_issued, reference_issued;
	cm2_error_t error;

	if (!array_gen_rows_fit(&pair->rows, pair->main.params.sections,
	    period))
		compare_pair(pair, false);
	for (uint32_t b = 0; b < period; b++) {
		(void)note_coverage(pair, &bundles[b], period, b, count);
		array_gen_rows_note(&pair->rows, &pair->main.params,
		    &bundles[b]);
	}
	if (cm2_array_repeat(pair->main.array, bundles, period, count,
	    &main_issued, &error) != CM2_OK || cm2_array_repeat(
	    pair->reference.array, bundles, period, count, &reference_issued,
	    &error) != CM2_OK) {
		diverge(pair, "repeat", error.message);
		return;
	}
	if (!issued_agree(&main_issued, &reference_issued))
		diverge(pair, "repeat", "the marks or run states differ");
}

/*
 * What an audited window is checked against: a hash of every element of
 * a kind the audit compares at each commit, memory read only at the rows
 * the window's bundles address, the only rows a bundle that passes the
 * owner test can write; and each section's pipeline form, computed with
 * cm2_array_pipeline_form(), the audit's own definition.
 */
typedef struct audit_walk {
	uint64_t			hash;
	cm2_array_pipeline_form_t	form[CM2_ARRAY_MAX_SECTIONS];
} audit_walk_t;

static void
hash_word(uint64_t *hash, uint64_t word)
{
	for (int i = 0; i < 8; i++) {
		*hash ^= (word >> (8 * i)) & 0xff;
		*hash *= UINT64_C(0x100000001b3);
	}
}

static bool
hash_element(void *self, const cm2_array_item_t *item, uint64_t value)
{
	uint64_t *hash = self;

	if (array_audit_rule(item->kind) != ARRAY_AUDIT_AT_COMMIT)
		return (true);
	hash_word(hash, (uint64_t)item->kind << 32 | item->field);
	hash_word(hash, (uint64_t)item->chip << 32 | item->row);
	hash_word(hash, (uint64_t)item->section << 32 | item->entry);
	hash_word(hash, value);
	return (true);
}

static void
take_audit_walk(const cm2_array_t *array, const array_gen_rows_t *rows,
    audit_walk_t *walk)
{
	const cm2_array_params_t *params = cm2_array_parameters(array);
	uint32_t chips = params->processors / 16;

	walk->hash = UINT64_C(0xcbf29ce484222325);
	(void)array_canonical_state(array, hash_element, &walk->hash,
	    ARRAY_STATE_NO_MEMORY);
	for (uint32_t r = 0; r < rows->count; r++) {
		for (uint32_t chip = 0; chip < chips; chip++) {
			cm2_array_item_t item = {
				.kind = CM2_ARRAY_ITEM_MEMORY,
				.chip = chip,
				.row = rows->row[r],
			};

			for (uint32_t f = 0; f < CM2_ARRAY_MEMORY_FIELD_COUNT;
			    f++) {
				item.field = f;
				(void)hash_element(&walk->hash, &item,
				    array_read_item(array, &item));
			}
		}
	}
	for (uint32_t s = 0; s < params->sections; s++)
		array_section_form(array, s, &walk->form[s]);
}

static bool
audit_forms_equal(const audit_walk_t *a, const audit_walk_t *b,
    uint32_t sections)
{
	for (uint32_t s = 0; s < sections; s++) {
		if (memcmp(&a->form[s], &b->form[s], sizeof(a->form[s])) != 0)
			return (false);
	}
	return (true);
}

/*
 * Issue a few bundles twice, the second time under an audit on both
 * machines, both drained after each bundle, so that their run states
 * stay comparable, and the main machine walked. The
 * engines must reach the same verdict and name the same refusal. A quiet
 * verdict must agree with the walks: no element of a kind compared at
 * each commit changed after any bundle, and the last walk's forms are
 * the first walk's. So an installer that misses a change fails here.
 */
static void
check_audited_window(pair_t *pair, array_gen_random_t *random)
{
	cm2_bundle_t bundles[AUDIT_BUNDLES];
	uint32_t count = 1 + array_gen_below(random, AUDIT_BUNDLES);
	array_gen_rows_t rows = { .count = 0 };
	cm2_array_audit_t audits[2];
	audit_walk_t first, walk;
	bool walks_agree = true;
	cm2_array_view_t view;
	cm2_error_t error;

	for (uint32_t b = 0; b < count; b++) {
		array_gen_bundle(&pair->stream, &bundles[b]);
		array_gen_rows_note(&rows, &pair->main.params, &bundles[b]);
		issue_noted(pair, &bundles[b]);
		pair->bundle++;
	}
	compare_pair(pair, false);
	if (pair->diverged ||
	    cm2_array_run_state(pair->main.array) != CM2_ARRAY_RUNNING)
		return;
	if (cm2_array_audit_begin(pair->main.array, &error) != CM2_OK ||
	    cm2_array_audit_begin(pair->reference.array, &error) != CM2_OK) {
		diverge(pair, "audit", error.message);
		return;
	}
	take_audit_walk(pair->main.array, &rows, &first);
	for (uint32_t b = 0; b < count && !pair->diverged; b++) {
		issue_noted(pair, &bundles[b]);
		pair->bundle++;
		if (cm2_array_observe(pair->main.array, CM2_ARRAY_NOW, &view,
		    &error) != CM2_OK || cm2_array_observe(
		    pair->reference.array, CM2_ARRAY_NOW, &view, &error) !=
		    CM2_OK) {
			diverge(pair, "audit", error.message);
			return;
		}
		take_audit_walk(pair->main.array, &rows, &walk);
		walks_agree = walks_agree && walk.hash == first.hash;
	}
	if (pair->diverged)
		return;
	if (cm2_array_audit_end(pair->main.array, &audits[0], &error) !=
	    CM2_OK || cm2_array_audit_end(pair->reference.array, &audits[1],
	    &error) != CM2_OK) {
		diverge(pair, "audit", error.message);
		return;
	}
	if (audits[0].quiet != audits[1].quiet ||
	    (audits[0].refusal == NULL) != (audits[1].refusal == NULL) ||
	    (audits[0].refusal != NULL &&
	    strcmp(audits[0].refusal, audits[1].refusal) != 0) ||
	    audits[0].bundles != audits[1].bundles) {
		char detail[128];

		(void)snprintf(detail, sizeof(detail), "the main machine's "
		    "audit found %s, the reference's %s",
		    audits[0].refusal != NULL ? audits[0].refusal : "quiet",
		    audits[1].refusal != NULL ? audits[1].refusal : "quiet");
		diverge(pair, "audit", detail);
		return;
	}
	if (!audits[0].quiet)
		return;
	pair->quiet_windows++;
	if (!walks_agree)
		diverge(pair, "audit", "a quiet window changed an element of a "
		    "kind compared at each commit");
	else if (!audit_forms_equal(&first, &walk, pair->main.params.sections))
		diverge(pair, "audit", "a quiet window changed a pipeline's "
		    "form");
}

/*
 * The bundles a stream issued, those of them the machines executed, the
 * cycles the main machine skipped without stepping them, the memory size
 * of the stream's machine, and of the bundles committed, those that
 * clock some sections only, those that set a mask bit, and those that do
 * both; of the bundles issued one at a time and run on the one-pass step
 * though the owner test refuses them, those of each widened behavior;
 * whether a matrix board's status register was read; and the section in
 * which the stream stopped on a READ or LOADI of a board register the
 * bounded model does not cover, or NO_BOARD_STOP.
 */
#define NO_BOARD_STOP	UINT32_MAX

typedef struct stream_count {
	uint64_t	issued;
	uint64_t	executed;
	uint64_t	skipped;
	uint32_t	memory_bits;
	uint64_t	partial;
	uint64_t	marked;
	uint64_t	partial_marked;
	uint64_t	strobes;
	uint64_t	router_reads;
	uint64_t	router_writes;
	uint64_t	board_loadis;
	uint64_t	sprint_words;
	uint64_t	lane_reads;
	uint64_t	latch_wires;
	uint64_t	latch_no_wire;
	uint64_t	latch_no_sender;
	uint64_t	latch_filled;
	uint64_t	quiet_windows;
	bool		coverage_lost;
	bool		board_status;
	bool		board_status_loadi;
	uint32_t	board_stop_section;
} stream_count_t;

/*
 * The section of a drained machine's stop on a READ or LOADI of a board
 * register the bounded model does not cover: the select entries' stop,
 * which the board raises on its first chip. NO_BOARD_STOP for any other
 * end, the decode-time stop of a forced board parity error among them.
 */
static uint32_t
board_stop_section(array_gen_machine_t *machine)
{
	uint32_t chips_per_section = machine->params.processors / 16 /
	    machine->params.sections;
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view, NULL) !=
	    CM2_OK || cm2_array_read_stop(&view, &stop, NULL) != CM2_OK)
		return (NO_BOARD_STOP);
	if (strcmp(stop.reason, "part-unmodeled") != 0 ||
	    stop.action == NULL ||
	    (strcmp(stop.action, "read board register") != 0 &&
	    strcmp(stop.action, "loadi board register") != 0) ||
	    stop.chip == CM2_ARRAY_NO_CHIP)
		return (NO_BOARD_STOP);
	return (stop.chip / chips_per_section);
}

/*
 * The reference machine's fast paths beside a main machine of a set that
 * models SPRINT: none, but the main machine's sprint-lazy and
 * sprint-narrow-marks. Those two change which bundles SPRINT acts in and
 * what its marks say, so the two machines' marks and audits stay alike;
 * SPRINT's own differential suite compares the two paths with their
 * references.
 */
static cm2_fastpath_set_t
sprint_reference_fastpaths(cm2_fastpath_set_t main)
{
	cm2_fastpath_set_t set = main;

	for (int f = 0; f < CM2_FASTPATH_COUNT; f++) {
		if (f == CM2_FASTPATH_SPRINT_LAZY ||
		    f == CM2_FASTPATH_SPRINT_NARROW_MARKS)
			continue;
		set = cm2_fastpath_set_without(set, (cm2_fastpath_t)f);
	}
	return (set);
}

/*
 * The router's value hook as the main machine sees it: the router's own
 * answer, noting a read of the wire output made before the cube bus
 * resolved, which only a sending chip under WDS 19 makes, and whether
 * it returned nonzero. It changes no state.
 */
static uint16_t
wire_spy_value(const void *self, array_step_t *step, array_part_value_t what,
    uint32_t chip, uint32_t arg)
{
	uint16_t value = wire_spy_real->value(self, step, what, chip, arg);

	if (what == ARRAY_VALUE_WIRE_OUT &&
	    (step->resolved & ARRAY_BUS_CUBE) == 0) {
		wire_spy.read = true;
		wire_spy.nonzero |= value != 0;
	}
	return (value);
}

/*
 * Create the main machine's array again, before its first bundle, with
 * the wire spy on its router's value hook.
 */
static bool
spy_on_wires(test_context_t *context, array_gen_machine_t *machine)
{
	cm2_error_t error;

	cm2_array_destroy(machine->array);
	machine->array = NULL;
	wire_spy_real = machine->params.part_ops[CM2_ARRAY_PART_ROUTER];
	wire_spy_ops = *wire_spy_real;
	wire_spy_ops.value = wire_spy_value;
	machine->params.part_ops[CM2_ARRAY_PART_ROUTER] = &wire_spy_ops;
	return (TEST_REQUIRE_STATUS(context, cm2_array_create(
	    &machine->params, &machine->array, &error), CM2_OK, &error));
}

/*
 * The two machines of a stream's shape: on an odd seed with SPRINT,
 * version 2, without FPUs, with WTL3132 FPUs or with WTL3164 FPUs by the
 * seed's remainder, where SPRINT takes the shape, and without it where
 * SPRINT refuses the shape: as no machine's sizes (CM2_ERR_INVALID) or
 * as a configuration it does not model (CM2_ERR_UNSUPPORTED). Any other
 * failure to create the SPRINT machine fails the test, so that it cannot
 * quietly drop SPRINT from the comparison.
 */
static bool
create_pair(test_context_t *context, pair_t *pair,
    const array_gen_shape_t *shape)
{
	static const cm2_fpu_t fpus[] = {
		CM2_FPU_NONE, CM2_FPU_WTL3132, CM2_FPU_WTL3164,
	};
	cm2_fpu_t fpu = fpus[(pair->seed >> 1) % CM2_NITEMS(fpus)];
	cm2_status_t status;
	cm2_error_t error;

	if (pair->seed % 2 == 1) {
		status = array_gen_machine_create_sprint_fpu(&pair->main,
		    shape, CM2_SPRINT_VERSION_2, fpu, context->fastpaths,
		    &error);
		if (status == CM2_OK) {
			if (TEST_REQUIRE_STATUS(context,
			    array_gen_machine_create_sprint_fpu(
			    &pair->reference, shape, CM2_SPRINT_VERSION_2,
			    fpu, sprint_reference_fastpaths(
			    context->fastpaths), &error), CM2_OK, &error))
				return (true);
			array_gen_machine_destroy(&pair->main);
			return (false);
		}
		if (status != CM2_ERR_INVALID &&
		    status != CM2_ERR_UNSUPPORTED) {
			(void)TEST_REQUIRE_STATUS(context, status, CM2_OK,
			    &error);
			return (false);
		}
	}
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(&pair->main,
	    shape, context->fastpaths, &error), CM2_OK, &error))
		return (false);
	if (TEST_REQUIRE_STATUS(context, array_gen_machine_create(
	    &pair->reference, shape, cm2_fastpath_set_none(), &error), CM2_OK,
	    &error))
		return (true);
	array_gen_machine_destroy(&pair->main);
	return (false);
}

/*
 * One machine shape and stream: until the stream's length or a stop,
 * issue, and at random points drain and compare. Counts the bundles
 * issued and, from the reference machine's cycle count, those executed:
 * a stopping bundle executes nothing, and the array discards the bundles
 * issued after a stop, before the next comparison sees it. The main
 * machine's cycles beyond the bundles its paths stepped are those its
 * idle shortcut skipped.
 */
static stream_count_t
run_stream(test_context_t *context, uint64_t seed, uint64_t budget)
{
	stream_count_t count = { .board_stop_section = NO_BOARD_STOP };
	array_gen_random_t random;
	array_gen_shape_t shape;
	pair_t pair;
	uint64_t length;

	bzero(&pair, sizeof(pair));
	pair.context = context;
	pair.seed = seed;
	array_gen_seed(&random, seed);
	array_gen_shape(&random, &shape);
	pair.decoded = calloc(1, sizeof(array_bundle_t) +
	    CM2_ARRAY_MAX_SECTIONS * sizeof(array_cycle_t));
	if (!TEST_REQUIRE(context, pair.decoded != NULL, "out of memory"))
		return (count);
	if (!create_pair(context, &pair, &shape)) {
		free(pair.decoded);
		return (count);
	}
	if (!spy_on_wires(context, &pair.main)) {
		array_gen_machine_destroy(&pair.main);
		array_gen_machine_destroy(&pair.reference);
		free(pair.decoded);
		return (count);
	}
	array_gen_stream_init(&pair.stream, &shape, array_gen_next(&random),
	    false);
	if (pair.main.sprint != NULL)
		array_gen_stream_sprint(&pair.stream, &pair.main.sprint_config);
	array_gen_initial_state(&pair.stream, restore_both, &pair);

	length = 1 + array_gen_below(&random, STREAM_BUNDLES);
	if (shape.processors > 8192 && length > ARRAY_GEN_FULL_SECTION_BUNDLES)
		length = ARRAY_GEN_FULL_SECTION_BUNDLES;
	if (length > budget)
		length = budget;
	while (!pair.diverged && pair.bundle < length) {
		cm2_bundle_t bundles[CM2_ARRAY_PERIOD_MAX];

		if (length - pair.bundle >= 2 * AUDIT_BUNDLES &&
		    array_gen_one_in(&random, AUDIT_ODDS)) {
			check_audited_window(&pair, &random);
		} else if (array_gen_one_in(&random, REPEAT_ODDS)) {
			uint32_t period = array_gen_period(&pair.stream,
			    bundles);
			uint64_t copies = 1 + array_gen_below(&random,
			    REPEAT_BUNDLES / period);

			/* Overshoot the length by less than a period. */
			if (period * copies > length - pair.bundle)
				copies = (length - pair.bundle + period - 1) /
				    period;
			repeat_noted(&pair, bundles, period, copies);
			pair.bundle += period * copies;
		} else {
			array_gen_bundle(&pair.stream, &bundles[0]);
			issue_noted(&pair, &bundles[0]);
			pair.bundle++;
		}
		if (array_gen_one_in(&random, 4))
			continue;
		compare_pair(&pair, false);
		if (cm2_array_run_state(pair.main.array) != CM2_ARRAY_RUNNING)
			break;
	}
	compare_pair(&pair, true);
	check_padding(&pair);
	count.issued = pair.bundle;
	count.executed = counter(&pair.reference, CM2_ARRAY_COUNTER_CYCLE);
	count.skipped = counter(&pair.main, CM2_ARRAY_COUNTER_CYCLE) -
	    counter(&pair.main, CM2_ARRAY_COUNTER_SERIAL_BUNDLES) -
	    counter(&pair.main, CM2_ARRAY_COUNTER_PARALLEL_BUNDLES) -
	    counter(&pair.main, CM2_ARRAY_COUNTER_FUSED_BUNDLES);
	count.memory_bits = shape.memory_bits;
	for (size_t e = 0; e < pair.coverage_count; e++) {
		const coverage_t *entry = &pair.coverage[e];
		uint64_t copies = committed_copies(entry, count.executed);

		if ((entry->kinds & COVERAGE_PARTIAL) != 0)
			count.partial += copies;
		if ((entry->kinds & COVERAGE_MARKED) != 0)
			count.marked += copies;
		if ((entry->kinds & (COVERAGE_PARTIAL | COVERAGE_MARKED)) ==
		    (COVERAGE_PARTIAL | COVERAGE_MARKED))
			count.partial_marked += copies;
	}
	count.strobes = pair.strobes;
	count.router_reads = pair.router_reads;
	count.router_writes = pair.router_writes;
	count.board_loadis = pair.board_loadis;
	count.sprint_words = pair.sprint_words;
	count.lane_reads = pair.lane_reads;
	count.latch_wires = pair.latch_wires;
	count.latch_no_wire = pair.latch_no_wire;
	count.latch_no_sender = pair.latch_no_sender;
	count.latch_filled = pair.latch_filled;
	count.coverage_lost = pair.coverage_lost;
	count.quiet_windows = pair.quiet_windows;
	free(pair.coverage);
	free(pair.decoded);
	/*
	 * board_stop_section() observes the reference at CM2_ARRAY_NOW, which
	 * the inference record's reader requires when a divergence ended the
	 * stream with bundles queued.
	 */
	count.board_stop_section = board_stop_section(&pair.reference);
	count.board_status = array_gen_exercised(&pair.reference,
	    CM2_INFERENCE_BOARD_STATUS, NULL);
	count.board_status_loadi = array_gen_exercised(&pair.reference,
	    CM2_INFERENCE_BOARD_STATUS_LOADI, NULL);

	array_gen_machine_destroy(&pair.main);
	array_gen_machine_destroy(&pair.reference);
	return (count);
}

/*
 * Every addressed row is compared. On a machine of four sections, 17 NOP
 * bundles address 68 distinct rows, more than the row set holds; the
 * main machine's last row differs from the start, and a partial
 * comparison after the 17th bundle must find it.
 */
static void
test_rows_compared(test_context_t *context)
{
	array_gen_shape_t shape = {
		.processors = 4096, .memory_bits = 128, .sections = 4,
		.chip_kind = CM2_CHIP_BETA,
	};
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_MEMORY,
		.field = CM2_ARRAY_MEMORY_DATA,
		.row = 4 * 16 + 3,	/* bundle 16's section 3 */
	};
	pair_t pair;
	cm2_error_t error;

	bzero(&pair, sizeof(pair));
	pair.context = context;
	pair.quiet = true;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(&pair.main,
	    &shape, context->fastpaths, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
	    &pair.reference, &shape, cm2_fastpath_set_none(), &error), CM2_OK,
	    &error)) {
		array_gen_machine_destroy(&pair.main);
		return;
	}
	TEST_CHECK_STATUS(context, cm2_array_restore(pair.main.array, &item,
	    0x1234, &error), CM2_OK, &error);
	for (uint32_t b = 0; b < 17; b++) {
		cm2_bundle_t bundle;

		bzero(&bundle, sizeof(bundle));
		bundle.clocked = (uint8_t)((1U << shape.sections) - 1);
		for (uint32_t s = 0; s < shape.sections; s++)
			bundle.section[s].fields.maddr = 4 * b + s;
		issue_noted(&pair, &bundle);
	}
	TEST_CHECK(context, !pair.diverged, "a comparison before the last "
	    "bundle found a difference");
	compare_pair(&pair, false);
	TEST_CHECK(context, pair.diverged, "the comparison missed row %u",
	    item.row);
	array_gen_machine_destroy(&pair.main);
	array_gen_machine_destroy(&pair.reference);
}

/*
 * The machines the suite draws span 32 to 8,192 processors, as the
 * generator's comment and the exit criterion of the engines' differential
 * suite state, and include full sections of 16,384 processors and
 * machines of each memory size that was built. Each shape is one the
 * array accepts, by the validation cm2_array_create() runs, without
 * creating the machine. Ends of a roughly log-uniform
 * draw are rare (8,192 processors is about one shape in a thousand), so
 * the test draws many shapes.
 */
static void
test_shapes_span(test_context_t *context)
{
	enum { SHAPES = 1 << 17 };
	uint32_t smallest = UINT32_MAX, largest = 0, full = 0;
	uint32_t built[3] = { 0, 0, 0 };	/* 2^16, 2^18, 2^20 bits */

	for (uint64_t seed = 0; seed < SHAPES; seed++) {
		array_gen_random_t random;
		array_gen_machine_t machine;
		array_gen_shape_t shape;
		cm2_error_t error;
		bool accepted;

		array_gen_seed(&random, seed);
		array_gen_shape(&random, &shape);
		if (!TEST_REQUIRE_STATUS(context, array_gen_machine_prepare(
		    &machine, &shape, context->fastpaths, &error), CM2_OK,
		    &error))
			return;
		accepted = array_validate_params(&machine.params, &error) ==
		    CM2_OK;
		array_gen_machine_destroy(&machine);
		if (!TEST_REQUIRE(context, accepted, "seed %" PRIu64 ": %u "
		    "processors, %u bits, %u sections from chip %u refused: "
		    "%s", seed, shape.processors, shape.memory_bits,
		    shape.sections, shape.first_chip, error.message))
			return;
		built[0] += shape.memory_bits == 65536;
		built[1] += shape.memory_bits == 262144;
		built[2] += shape.memory_bits == 1048576;
		if (shape.processors > 8192) {
			full++;
			continue;
		}
		if (shape.processors < smallest)
			smallest = shape.processors;
		if (shape.processors > largest)
			largest = shape.processors;
	}
	TEST_CHECK(context, smallest == 32 && largest == 8192, "the shapes "
	    "span %u to %u processors; expected 32 to 8192", smallest,
	    largest);
	TEST_CHECK(context, full > 0, "no shape of full sections");
	TEST_CHECK(context, built[0] > 0 && built[1] > 0 && built[2] > 0,
	    "shapes of the built memory sizes: %u of 2^16 bits, %u of 2^18, "
	    "%u of 2^20", built[0], built[1], built[2]);
}

/*
 * Streams on fresh random machines until the set's share of bundles has
 * executed; stopping bundles and those discarded after a stop do not
 * count. The seeds differ between fast-path sets, so each set sees
 * streams of its own. Should streams stop so often that fewer than one
 * issued bundle in ISSUED_PER_EXECUTED executes, the suite fails rather
 * than run on.
 */
static void
test_engines_agree(test_context_t *context)
{
	bool default_set = cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default());
	uint64_t total = (uint64_t)(default_set ? DEFAULT_BUNDLES :
	    OTHER_BUNDLES) * scale();
	uint64_t seed = UINT64_C(0x5eed000000000000);
	uint64_t executed = 0, issued = 0;
	uint64_t skipped = 0, partial = 0, marked = 0, partial_marked = 0;
	uint64_t strobes = 0, router_reads = 0, router_writes = 0;
	uint64_t board_loadis = 0, sprint_words = 0, lane_reads = 0;
	uint64_t latch_wires = 0, latch_no_wire = 0, latch_no_sender = 0;
	uint64_t latch_filled = 0;
	uint64_t quiet_windows = 0;
	bool coverage_lost = false;
	uint32_t built[3] = { 0, 0, 0 };	/* 2^16, 2^18, 2^20 bits */
	uint32_t board_status = 0, board_status_loadi = 0;
	/* Board-register stops in section 0 and in the other sections. */
	uint32_t board_stops_first = 0, board_stops_later = 0;

	/* Without the packed engine both machines run the reference. */
	if (!cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_PACKED))
		return;
	for (int f = 0; f < CM2_FASTPATH_COUNT; f++) {
		if (cm2_fastpath_enabled(context->fastpaths,
		    (cm2_fastpath_t)f))
			seed ^= UINT64_C(1) << (32 + f);
	}
	for (uint64_t stream = 0; executed < total &&
	    context->failures == 0; stream++) {
		stream_count_t count;

		if (!TEST_REQUIRE(context, issued < ISSUED_PER_EXECUTED * total,
		    "%" PRIu64 " of %" PRIu64 " issued bundles executed",
		    executed, issued))
			return;
		count = run_stream(context, seed + stream, total - executed);
		issued += count.issued;
		executed += count.executed;
		skipped += count.skipped;
		partial += count.partial;
		marked += count.marked;
		partial_marked += count.partial_marked;
		strobes += count.strobes;
		router_reads += count.router_reads;
		router_writes += count.router_writes;
		board_loadis += count.board_loadis;
		sprint_words += count.sprint_words;
		lane_reads += count.lane_reads;
		latch_wires += count.latch_wires;
		latch_no_wire += count.latch_no_wire;
		latch_no_sender += count.latch_no_sender;
		latch_filled += count.latch_filled;
		quiet_windows += count.quiet_windows;
		coverage_lost |= count.coverage_lost;
		built[0] += count.memory_bits == 65536;
		built[1] += count.memory_bits == 262144;
		built[2] += count.memory_bits == 1048576;
		board_status += count.board_status;
		board_status_loadi += count.board_status_loadi;
		if (count.board_stop_section == 0)
			board_stops_first++;
		else if (count.board_stop_section != NO_BOARD_STOP)
			board_stops_later++;
	}

	/*
	 * The default set's share is long enough to draw machines of every
	 * memory size that was built, idle periods its shortcut skips, quiet
 * audited windows,
	 * committed bundles that clock some sections only, that set a mask
	 * bit, and that do both, status reads of a matrix board and LOADIs to
	 * its status register, and stops on a board register the bounded
	 * model does not cover, in section 0 and in later sections.
	 */
	if (!default_set || context->failures != 0)
		return;
	TEST_CHECK(context, built[0] > 0 && built[1] > 0 && built[2] > 0,
	    "streams on the built memory sizes: %u of 2^16 bits, %u of "
	    "2^18, %u of 2^20", built[0], built[1], built[2]);
	TEST_CHECK(context, skipped > 0, "no repeat took the idle shortcut");
	TEST_CHECK(context, quiet_windows > 0, "no audited window was quiet");
	TEST_CHECK(context, board_status > 0 && board_status_loadi > 0 &&
	    board_stops_first > 0 && board_stops_later > 0, "%u streams read "
	    "a board's status register and %u loaded it; %u stopped on a "
	    "board register the bounded model does not cover in section 0 "
	    "and %u in later sections", board_status, board_status_loadi,
	    board_stops_first, board_stops_later);
	TEST_CHECK(context, !coverage_lost && partial > 0 && marked > 0 &&
	    partial_marked > 0, "of the bundles committed, %" PRIu64
	    " clocked some sections only, %" PRIu64 " set a mask bit and %"
	    PRIu64 " did both%s", partial, marked, partial_marked,
	    coverage_lost ? "; coverage lost to memory" : "");
	if (!cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_CHIPS_ALONE))
		return;
	TEST_CHECK(context, strobes >= WIDENED_FLOOR &&
	    router_reads >= WIDENED_FLOOR && router_writes >= WIDENED_FLOOR &&
	    board_loadis >= WIDENED_FLOOR && sprint_words >= WIDENED_FLOOR &&
	    lane_reads >= WIDENED_FLOOR, "of the bundles run on the "
	    "one-pass step beyond the owner test, %" PRIu64 " strobed, %"
	    PRIu64 " read the router, %" PRIu64 " wrote a router register, %"
	    PRIu64 " were LOADIs at a board, %" PRIu64 " carried SPRINT "
	    "words that read no lanes and %" PRIu64 " had a part reading "
	    "the lanes; each needs %d", strobes, router_reads, router_writes,
	    board_loadis, sprint_words, lane_reads, WIDENED_FLOOR);
	TEST_CHECK(context, latch_wires >= WIDENED_FLOOR &&
	    latch_no_wire >= WIDENED_FLOOR &&
	    latch_no_sender >= WIDENED_FLOOR &&
	    latch_filled >= WIDENED_FLOOR, "of the latching bundles run on "
	    "the one-pass step, %" PRIu64 " sent a nonzero wire output "
	    "under WDS 19, %" PRIu64 " sent reading no wire output, %"
	    PRIu64 " had no chip sending and %" PRIu64 " sent R loaded in "
	    "the cycle; each needs %d", latch_wires, latch_no_wire,
	    latch_no_sender, latch_filled, WIDENED_FLOOR);
}

/*
 * The machine of a legal-stream test's seed, in normal mode: the
 * generator's shape, except that seed 1 always has one node (32
 * processors in one section), the smallest machine, so the tests below
 * cover it whatever the other seeds draw. The first chip drawn for a
 * larger machine leaves room for a smaller one.
 */
static void
legal_stream_shape(array_gen_random_t *random, uint64_t seed,
    array_gen_shape_t *shape)
{
	array_gen_shape(random, shape);
	shape->strict = false;
	if (seed == 1) {
		shape->processors = 32;
		shape->sections = 1;
	}
}

/*
 * Issue bundles of a legal stream, draining after a random one in
 * drain_odds (never, for 0), then drain: every call must succeed, and the
 * machine, which a legal stream never stops, must have run every bundle
 * one cycle each.
 */
static bool
run_legal(test_context_t *context, array_gen_machine_t *machine,
    array_gen_stream_t *stream, uint32_t bundles,
    array_gen_random_t *random, uint32_t drain_odds)
{
	cm2_array_view_t view;
	cm2_error_t error;

	for (uint32_t i = 0; i < bundles; i++) {
		cm2_array_issued_t issued;
		cm2_bundle_t bundle;

		array_gen_bundle(stream, &bundle);
		if (!TEST_REQUIRE_STATUS(context, cm2_array_issue(
		    machine->array, &bundle, &issued, &error), CM2_OK,
		    &error))
			return (false);
		if (drain_odds != 0 && array_gen_one_in(random, drain_odds) &&
		    !TEST_REQUIRE_STATUS(context, cm2_array_observe(
		    machine->array, CM2_ARRAY_NOW, &view, &error), CM2_OK,
		    &error))
			return (false);
	}
	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(machine->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return (false);
	return (TEST_REQUIRE(context, cm2_array_run_state(machine->array) ==
	    CM2_ARRAY_RUNNING, "a legal stream stopped the machine") &&
	    TEST_REQUIRE(context, counter(machine, CM2_ARRAY_COUNTER_CYCLE) ==
	    bundles && counter(machine, CM2_ARRAY_COUNTER_SERIAL_BUNDLES) ==
	    bundles, "%u bundles ran %llu cycles", bundles,
	    (unsigned long long)counter(machine, CM2_ARRAY_COUNTER_CYCLE)));
}

/*
 * The fast paths run when they are on: the machine takes the packed engine
 * exactly when array-packed is on, and with array-chips-alone on as well
 * most bundles of legal streams take the one-pass step (the share is
 * about seven in eight), and none do with it off.
 */
static void
test_fast_paths_run(test_context_t *context)
{
	bool packed = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_PACKED);
	bool alone = packed && cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_ARRAY_CHIPS_ALONE);
	uint64_t executed = 0, one_pass = 0;

	for (uint64_t seed = 1; seed <= 4; seed++) {
		array_gen_random_t random;
		array_gen_shape_t shape;
		array_gen_machine_t machine;
		array_gen_stream_t stream;
		cm2_error_t error;
		bool ran;

		array_gen_seed(&random, seed);
		legal_stream_shape(&random, seed, &shape);
		if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
		    &machine, &shape, context->fastpaths, &error), CM2_OK,
		    &error))
			return;
		TEST_CHECK(context, machine.array->engine_ops == (packed ?
		    &packed_engine_ops : &ref_engine_ops), "seed %" PRIu64
		    ": the machine runs the %s engine", seed,
		    machine.array->engine_ops->name);
		array_gen_stream_init(&stream, &shape, seed, true);
		ran = run_legal(context, &machine, &stream, 1000, &random, 0);
		executed += counter(&machine,
		    CM2_ARRAY_COUNTER_SERIAL_BUNDLES);
		one_pass += counter(&machine,
		    CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES);
		array_gen_machine_destroy(&machine);
		if (!ran)
			return;
	}
	if (alone)
		TEST_CHECK(context, one_pass * 2 > executed, "%" PRIu64 " of "
		    "%" PRIu64 " bundles took the one-pass step", one_pass,
		    executed);
	else
		TEST_CHECK(context, one_pass == 0, "%" PRIu64 " bundles took "
		    "the one-pass step with it off", one_pass);
}

#define CUBE_CONTROL_SEEDS	8	/* under the default set */
#define CUBE_CONTROL_BUNDLES	20000	/* per seed */

/*
 * The Which-Dims values that name no reserved source [BETA pp. 23-24]:
 * a WDS of 0 to 11, 18, 19 or 31 and a WDR of 0 to 11, 18, 29, 30 or 31.
 */
static bool
wds_legal(uint64_t wds)
{
	return (wds < 12 || wds == 18 || wds == 19 || wds == 31);
}

static bool
wdr_legal(uint64_t wdr)
{
	return (wdr < 12 || wdr == 18 || (wdr >= 29 && wdr <= 31));
}

/* Whether a record's cycle is a RUG write of register 22. */
static bool
record_writes_cube_control(const cm2_cycle_fields_t *fields)
{
	uint16_t instr = fields->instr;
	uint32_t rug_op = (uint32_t)instr_get(instr, INSTR_RUG_RW) |
	    (uint32_t)instr_get(instr, INSTR_RUG_AC) << 1 |
	    (uint32_t)instr_get(instr, INSTR_RUG_NEWS) << 2;

	return (fields->cm_op == ARRAY_OP_RUG &&
	    (rug_op == ARRAY_RUG_W_A || rug_op == ARRAY_RUG_W_C) &&
	    instr_get(instr, INSTR_RUG_REG) == RUG_REG_CUBE_CONTROL);
}

/* Whether some clocked section of a bundle writes register 22. */
static bool
writes_cube_control(const cm2_bundle_t *bundle)
{
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		if (record_writes_cube_control(&bundle->section[s].fields))
			return (true);
	}
	return (false);
}

/* Whether every chip's cube-control register holds legal values. */
static bool
cube_controls_legal(test_context_t *context, array_gen_machine_t *machine,
    uint64_t seed, uint32_t bundle)
{
	cm2_array_view_t view;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(machine->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return (false);
	for (uint32_t chip = 0; chip < machine->array->chips; chip++) {
		cm2_array_item_t wds_item = { .kind = CM2_ARRAY_ITEM_CHIP,
		    .field = CM2_ARRAY_CHIP_WDS, .chip = chip };
		cm2_array_item_t wdr_item = wds_item;
		uint64_t wds, wdr;

		wdr_item.field = CM2_ARRAY_CHIP_WDR;
		if (!TEST_REQUIRE_STATUS(context, cm2_array_read(&view,
		    &wds_item, &wds, &error), CM2_OK, &error) ||
		    !TEST_REQUIRE_STATUS(context, cm2_array_read(&view,
		    &wdr_item, &wdr, &error), CM2_OK, &error))
			return (false);
		if (!TEST_REQUIRE(context, wds_legal(wds) && wdr_legal(wdr),
		    "seed %" PRIu64 " bundle %u: chip %u holds WDS %" PRIu64
		    " and WDR %" PRIu64, seed, bundle, chip, wds, wdr))
			return (false);
	}
	return (true);
}

/*
 * The normalization of a mixed record, array_gen_make_legal(), leaves no
 * RUG write of register 22, whatever the INSTR the mix paired with the
 * RUG opcode: every one of the 2^16 values, among them 0x0164, operation
 * 4 of register 22, which the normalization turns into a write of C by
 * clearing NEWS, and which a guard that judged the operation as mixed
 * would let through.
 */
static void
test_mixed_records_write_no_cube_control(test_context_t *context)
{
	uint32_t written = 0, first = 0;

	for (uint32_t instr = 0; instr <= UINT16_MAX; instr++) {
		cm2_cycle_fields_t fields = { .cm_op = ARRAY_OP_RUG,
		    .instr = (uint16_t)instr };

		array_gen_make_legal(&fields, 64);
		if (record_writes_cube_control(&fields) && written++ == 0)
			first = instr;
	}
	TEST_CHECK(context, written == 0, "%u mixed RUG records write "
	    "register 22 after normalization, the first INSTR 0x%04x",
	    written, first);
}

/*
 * A legal stream writes the cube-control register only with legal values,
 * which its sending and latching draws rely on: after every bundle that
 * writes register 22 every chip holds a legal WDS and WDR. The machines
 * have four sections, whose bundles now and then mix two records per
 * section, so a mixed record that pairs a RUG opcode with an INSTR that
 * writes register 22 would show here before any draw stops on it.
 */
static void
test_cube_controls_stay_legal(test_context_t *context)
{
	bool default_set = cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default());
	uint32_t seeds = default_set ? CUBE_CONTROL_SEEDS : 1;
	uint64_t writes = 0;

	for (uint64_t seed = 1; seed <= seeds; seed++) {
		array_gen_random_t random;
		array_gen_shape_t shape;
		array_gen_machine_t machine;
		array_gen_stream_t stream;
		cm2_error_t error;
		bool legal = true;

		array_gen_seed(&random, seed);
		legal_stream_shape(&random, seed, &shape);
		shape.sections = 4;
		shape.processors = 4 * 1024;
		shape.first_chip = 0;
		if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
		    &machine, &shape, context->fastpaths, &error), CM2_OK,
		    &error))
			return;
		array_gen_stream_init(&stream, &shape, seed, true);
		for (uint32_t b = 0; b < CUBE_CONTROL_BUNDLES && legal; b++) {
			cm2_array_issued_t issued;
			cm2_bundle_t bundle;

			array_gen_bundle(&stream, &bundle);
			legal = TEST_REQUIRE_STATUS(context, cm2_array_issue(
			    machine.array, &bundle, &issued, &error), CM2_OK,
			    &error);
			if (legal && writes_cube_control(&bundle)) {
				writes++;
				legal = cube_controls_legal(context, &machine,
				    seed, b);
			}
		}
		array_gen_machine_destroy(&machine);
		if (!legal)
			return;
	}
	TEST_CHECK(context, writes >= seeds, "%" PRIu64 " bundles wrote "
	    "register 22 in %u seeds", writes, seeds);
}

/* The sense outputs after every bundle, as a trace sink receives them. */
typedef struct sense_log {
	uint64_t	digest;
	uint64_t	count;
} sense_log_t;

static void
log_begin(void *self CM2_UNUSED, const cm2_array_t *array CM2_UNUSED)
{
}

static void
log_sense(void *self, uint64_t cycle, uint32_t section, uint16_t global,
    uint16_t read_data, uint16_t error)
{
	sense_log_t *log = self;
	uint64_t words[5] = { cycle, section, global, read_data, error };

	for (size_t i = 0; i < CM2_NITEMS(words); i++)
		log->digest = (log->digest ^ words[i]) *
		    UINT64_C(0x100000001b3);
	log->count++;
}

/* Fold one element of the canonical state into a digest. */
static bool
digest_element(void *self, const cm2_array_item_t *item, uint64_t value)
{
	uint64_t *digest = self;
	uint64_t words[7] = { (uint64_t)item->kind, item->field, item->chip,
	    item->row, item->section, item->entry, value };

	for (size_t i = 0; i < CM2_NITEMS(words); i++)
		*digest = (*digest ^ words[i]) * UINT64_C(0x100000001b3);
	return (true);
}

/*
 * Drain independence (invariant I9): one stream executed draining after
 * every bundle, only at its end, and at random points gives the same
 * sense outputs for every cycle, the same state and the same record.
 */
static void
test_drain_independence(test_context_t *context)
{
	enum { AFTER_EVERY, AT_END, AT_RANDOM, PATTERNS };
	sense_log_t logs[PATTERNS];
	uint64_t digests[PATTERNS];

	for (uint64_t seed = 1; seed <= 8 && context->failures == 0;
	    seed++) {
		for (int pattern = 0; pattern < PATTERNS; pattern++) {
			array_gen_random_t random;
			array_gen_shape_t shape;
			array_gen_machine_t machine;
			array_gen_stream_t stream;
			cm2_array_trace_sink_t sink = {
				.self = &logs[pattern], .want_sense = true,
				.begin = log_begin, .sense = log_sense,
			};
			cm2_inference_record_t record;
			cm2_error_t error;
			uint32_t bundles;
			bool ran;

			bzero(&logs[pattern], sizeof(logs[pattern]));
			array_gen_seed(&random, seed);
			legal_stream_shape(&random, seed, &shape);
			if (!TEST_REQUIRE_STATUS(context,
			    array_gen_machine_create(&machine, &shape,
			    context->fastpaths, &error), CM2_OK, &error))
				return;
			array_gen_stream_init(&stream, &shape, seed, true);
			if (!TEST_REQUIRE_STATUS(context,
			    cm2_array_trace_attach(machine.array, &sink,
			    &error), CM2_OK, &error)) {
				array_gen_machine_destroy(&machine);
				return;
			}
			bundles = shape.processors > 8192 ?
			    ARRAY_GEN_FULL_SECTION_BUNDLES : 2000;
			ran = run_legal(context, &machine, &stream, bundles,
			    &random, pattern == AFTER_EVERY ? 1 :
			    pattern == AT_RANDOM ? 8 : 0);
			/* Each bundle's sense outputs, one per section. */
			ran = ran && TEST_REQUIRE(context,
			    logs[pattern].count == (uint64_t)bundles *
			    shape.sections, "seed %" PRIu64 ": %llu sense "
			    "outputs for %u bundles", seed,
			    (unsigned long long)logs[pattern].count, bundles);
			if (ran) {
				cm2_array_inferences(machine.array, &record);
				digests[pattern] = testrun_inference_digest(
				    &record) ^ logs[pattern].digest;
				array_canonical_state(machine.array,
				    digest_element, &digests[pattern],
				    ARRAY_STATE_CHANGED_ONLY);
			}
			array_gen_machine_destroy(&machine);
			if (!ran)
				return;
		}
		TEST_CHECK(context, digests[AT_END] == digests[AFTER_EVERY] &&
		    digests[AT_RANDOM] == digests[AFTER_EVERY] &&
		    logs[AT_END].count == logs[AFTER_EVERY].count,
		    "seed %" PRIu64 ": the drain pattern changed the sense "
		    "outputs or the inference record", seed);
	}
}

/*
 * The recording and traces property: a trace is the same however far
 * the issuer ran ahead, since a sink changes only where the queue is
 * empty, and the record is the one a lockstep run leaves. Two arrays of
 * one generator machine take the same seeded sequence of operations:
 * issues of the generator's legal bundles, recordings of random registry
 * entries, observes at the next cycle to issue with a sample, restores of
 * memory words and of record entries, a bundle that stops, and
 * attachments and detachments of a text trace. The first array lets
 * bundles queue, as run-ahead does, and observes only where an operation
 * asks it to, or after a bundle marked may_stop, as the sequencer drains
 * such a bundle at the end of its slot. The second, the oracle, is
 * lockstep: it is observed after every issue, so no operation ever finds
 * a bundle queued in it.
 *
 * After every observe, and at the end, the two records and the two stop
 * records must be equal, and each stretch of trace from an attachment to
 * its detachment must be equal byte for byte. One seed in four ends by
 * destroying both arrays with a trace attached and bundles queued in the
 * first, and the two traces must still be equal. The detachments made
 * with bundles queued cover the detach's drain through its sink, and the
 * destroys with a trace attached the destroy's detach.
 */
#define RECORDING_OPERATIONS	10000
#define RECORDING_SEEDS		16	/* under the default set */
#define RECORDING_PROCESSORS	2048	/* the largest machine drawn */
#define RECORDING_MEMORY_BITS	4096	/* its largest memory */
#define RECORDING_AFTER_STOP	64	/* operations after a stop, at most */

enum { QUEUED, LOCKSTEP, RECORDING_SIDES };

/* One array of the recording pair, and its text trace while attached. */
typedef struct recording_side {
	array_gen_machine_t	 machine;
	cm2_array_text_trace_t	 trace;
	FILE			*stream;	/* NULL: no trace attached */
	char			*text;
	size_t			 size;
} recording_side_t;

/* What a seed's operations covered, summed over the seeds. */
typedef struct recording_coverage {
	uint64_t	traced;			/* recordings with a trace */
	uint64_t	detached_over_queue;	/* detaches, bundles queued */
	uint64_t	destroyed_attached;	/* seeds ended by a destroy */
	uint64_t	stopped;		/* seeds that stopped */
} recording_coverage_t;

typedef struct recording_pair {
	test_context_t		*context;
	recording_side_t	 side[RECORDING_SIDES];
	array_gen_stream_t	 stream;
	array_gen_random_t	 random;
	uint64_t		 seed;
	uint64_t		 operation;
	bool			 failed;	/* a difference was reported */
	recording_coverage_t	*coverage;
} recording_pair_t;

/* Report the first difference of a seed, with where it happened. */
static void
recording_differs(recording_pair_t *pair, const char *what)
{
	if (pair->failed)
		return;
	pair->failed = true;
	TEST_CHECK(pair->context, false, "recording property, seed 0x%" PRIx64
	    ", operation %" PRIu64 ": %s", pair->seed, pair->operation, what);
}

/* Both sides' calls must return the same status. */
static void
recording_statuses(recording_pair_t *pair, const char *call,
    cm2_status_t queued, cm2_status_t lockstep)
{
	char what[96];

	if (queued == lockstep)
		return;
	(void)snprintf(what, sizeof(what), "%s returned %s with bundles "
	    "queued and %s in lockstep", call, cm2_status_name(queued),
	    cm2_status_name(lockstep));
	recording_differs(pair, what);
}

static cm2_status_t
observe_now(recording_side_t *side, cm2_array_view_t *view)
{
	return (cm2_array_observe(side->machine.array, CM2_ARRAY_NOW, view,
	    NULL));
}

/*
 * Observe both arrays, take one random sample through both views, and
 * compare the samples, the records and the stop records.
 */
static void
recording_observe(recording_pair_t *pair)
{
	cm2_array_view_t views[RECORDING_SIDES];
	cm2_inference_record_t records[RECORDING_SIDES];
	cm2_array_stop_info_t stops[RECORDING_SIDES];
	cm2_status_t status[RECORDING_SIDES], stop_status[RECORDING_SIDES];
	uint16_t values[RECORDING_SIDES] = { 0, 0 };
	cm2_array_output_t output = (cm2_array_output_t)array_gen_below(
	    &pair->random, CM2_ARRAY_OUTPUT_HALT + 1);
	uint32_t section = array_gen_below(&pair->random,
	    pair->side[QUEUED].machine.params.sections);

	for (int s = 0; s < RECORDING_SIDES; s++) {
		status[s] = observe_now(&pair->side[s], &views[s]);
		if (status[s] == CM2_OK)
			status[s] = cm2_array_sample(
			    pair->side[s].machine.array, &views[s], output,
			    section, &values[s], NULL);
	}
	recording_statuses(pair, "an observe and sample", status[QUEUED],
	    status[LOCKSTEP]);
	if (status[QUEUED] != CM2_OK || status[LOCKSTEP] != CM2_OK)
		return;
	if (values[QUEUED] != values[LOCKSTEP])
		recording_differs(pair, "the samples differ");

	/* A strict sample may have stopped the arrays: observe again. */
	for (int s = 0; s < RECORDING_SIDES; s++) {
		if (observe_now(&pair->side[s], &views[s]) != CM2_OK) {
			recording_differs(pair, "an observe after a sample "
			    "failed");
			return;
		}
		cm2_array_inferences(pair->side[s].machine.array, &records[s]);
		stop_status[s] = cm2_array_read_stop(&views[s], &stops[s],
		    NULL);
	}
	if (memcmp(&records[QUEUED], &records[LOCKSTEP],
	    sizeof(records[QUEUED])) != 0)
		recording_differs(pair, "the inference records differ");
	if (stop_status[QUEUED] != stop_status[LOCKSTEP] ||
	    (stop_status[QUEUED] == CM2_OK &&
	    !testrun_stops_equal(&stops[QUEUED], &stops[LOCKSTEP])))
		recording_differs(pair, "the stop records differ");
}

/*
 * Issue one bundle to both arrays. The lockstep array executes it at
 * once; the queued array only when it may stop, as the sequencer's bound
 * requires.
 */
static void
recording_issue(recording_pair_t *pair, const cm2_bundle_t *bundle)
{
	cm2_array_issued_t issued[RECORDING_SIDES];
	cm2_status_t status[RECORDING_SIDES];
	cm2_array_view_t view;

	for (int s = 0; s < RECORDING_SIDES; s++)
		status[s] = cm2_array_issue(pair->side[s].machine.array,
		    bundle, &issued[s], NULL);
	recording_statuses(pair, "an issue", status[QUEUED],
	    status[LOCKSTEP]);
	if (status[QUEUED] != CM2_OK || status[LOCKSTEP] != CM2_OK)
		return;
	(void)observe_now(&pair->side[LOCKSTEP], &view);
	if (issued[QUEUED].may_stop)
		(void)observe_now(&pair->side[QUEUED], &view);
}

/* Record one random registry entry on both arrays. */
static void
recording_record(recording_pair_t *pair)
{
	cm2_inference_t inference = (cm2_inference_t)(1 +
	    array_gen_below(&pair->random, CM2_INFERENCE_COUNT - 1));
	cm2_status_t status[RECORDING_SIDES];

	for (int s = 0; s < RECORDING_SIDES; s++)
		status[s] = cm2_array_record_inference(
		    pair->side[s].machine.array, inference, NULL);
	recording_statuses(pair, "a recording", status[QUEUED],
	    status[LOCKSTEP]);
	if (pair->side[QUEUED].stream != NULL)
		pair->coverage->traced++;
}

/*
 * Restore one random memory word below the status row, which a legal
 * stream keeps fit for its RUG writes, or one random record entry.
 */
static void
recording_restore(recording_pair_t *pair)
{
	const cm2_array_params_t *params = &pair->side[QUEUED].machine.params;
	cm2_status_t status[RECORDING_SIDES];

	if (array_gen_one_in(&pair->random, 2)) {
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_MEMORY,
			.field = CM2_ARRAY_MEMORY_DATA,
			.chip = array_gen_below(&pair->random,
			    params->processors / 16),
			.row = array_gen_below(&pair->random,
			    ARRAY_GEN_STATUS_ROW(params->memory_bits)),
		};
		uint64_t value = array_gen_below(&pair->random, 0x10000);

		for (int s = 0; s < RECORDING_SIDES; s++)
			status[s] = cm2_array_restore(
			    pair->side[s].machine.array, &item, value, NULL);
		recording_statuses(pair, "a memory restore", status[QUEUED],
		    status[LOCKSTEP]);
	} else {
		cm2_inference_t inference = (cm2_inference_t)(1 +
		    array_gen_below(&pair->random, CM2_INFERENCE_COUNT - 1));
		uint64_t next = cm2_array_next_cycle(
		    pair->side[LOCKSTEP].machine.array);
		uint64_t cycle = array_gen_next(&pair->random) % (next + 1);

		for (int s = 0; s < RECORDING_SIDES; s++)
			status[s] = cm2_array_restore_inference(
			    pair->side[s].machine.array, inference, cycle,
			    NULL);
		recording_statuses(pair, "a record restore", status[QUEUED],
		    status[LOCKSTEP]);
	}
}

/* Attach a text trace to both arrays, each into its own memory stream. */
static void
recording_attach(recording_pair_t *pair)
{
	cm2_status_t status[RECORDING_SIDES];

	for (int s = 0; s < RECORDING_SIDES; s++) {
		recording_side_t *side = &pair->side[s];
		cm2_array_trace_sink_t sink;

		side->stream = open_memstream(&side->text, &side->size);
		if (side->stream == NULL)
			cm2_fatal("recording property: no memory stream");
		cm2_array_text_trace(&side->trace, side->stream, false, 0,
		    &sink);
		/*
		 * The accept hook refuses an array whose router has left its
		 * power-up state, since a replay could not start there; the
		 * comparison replays nothing, so it attaches to any array.
		 */
		sink.accept = NULL;
		status[s] = cm2_array_trace_attach(side->machine.array, &sink,
		    NULL);
	}
	recording_statuses(pair, "an attachment", status[QUEUED],
	    status[LOCKSTEP]);
	for (int s = 0; s < RECORDING_SIDES; s++) {
		recording_side_t *side = &pair->side[s];

		if (status[s] == CM2_OK)
			continue;
		(void)fclose(side->stream);
		free(side->text);
		side->stream = NULL;
		side->text = NULL;
	}
}

/*
 * Close both trace streams, which their sinks no longer write, and
 * compare the stretches of trace byte for byte.
 */
static void
recording_close_traces(recording_pair_t *pair)
{
	recording_side_t *queued = &pair->side[QUEUED];
	recording_side_t *lockstep = &pair->side[LOCKSTEP];

	if ((queued->stream == NULL) != (lockstep->stream == NULL))
		recording_differs(pair, "one array has a trace and the other "
		    "has none");
	for (int s = 0; s < RECORDING_SIDES; s++) {
		if (pair->side[s].stream != NULL)
			(void)fclose(pair->side[s].stream);
		pair->side[s].stream = NULL;
	}
	if (queued->text != NULL && lockstep->text != NULL &&
	    strcmp(queued->text, lockstep->text) != 0)
		recording_differs(pair, "the traces differ");
	for (int s = 0; s < RECORDING_SIDES; s++) {
		free(pair->side[s].text);
		pair->side[s].text = NULL;
	}
}

static void
recording_detach(recording_pair_t *pair)
{
	cm2_status_t status[RECORDING_SIDES];

	if (cm2_array_has_queued(pair->side[QUEUED].machine.array))
		pair->coverage->detached_over_queue++;
	for (int s = 0; s < RECORDING_SIDES; s++)
		status[s] = cm2_array_trace_detach(pair->side[s].machine.array,
		    NULL);
	recording_statuses(pair, "a detach", status[QUEUED],
	    status[LOCKSTEP]);
	recording_close_traces(pair);
}

/*
 * A bundle that stops: a NOP with the reserved write enable, 3. It is
 * marked may_stop, so the queued array observes it at once and both
 * arrays must have stopped.
 */
static void
recording_stop(recording_pair_t *pair)
{
	cm2_bundle_t stop;

	bzero(&stop, sizeof(stop));
	stop.clocked = (uint8_t)((1U <<
	    pair->side[QUEUED].machine.params.sections) - 1);
	cm2_bundle_set_one_group(&stop);
	for (int s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		stop.section[s].fields.we_cntl = 3;
	recording_issue(pair, &stop);
	for (int s = 0; s < RECORDING_SIDES; s++) {
		if (cm2_array_run_state(pair->side[s].machine.array) !=
		    CM2_ARRAY_STOPPED) {
			recording_differs(pair, "the stopping bundle left an "
			    "array unstopped");
			return;
		}
	}
	pair->coverage->stopped++;
}

/*
 * One operation, drawn: mostly issues, then recordings, observes and
 * restores. An attachment writes the whole changed state as init lines,
 * so a trace attaches about once in 512 operations and, attached, stays
 * for about 128.
 */
static void
recording_operation(recording_pair_t *pair)
{
	uint32_t draw = array_gen_below(&pair->random, 512);
	bool traced = pair->side[QUEUED].stream != NULL;
	cm2_bundle_t bundle;

	if (draw < 288) {
		array_gen_bundle(&pair->stream, &bundle);
		recording_issue(pair, &bundle);
	} else if (draw < 384) {
		recording_record(pair);
	} else if (draw < 448) {
		recording_observe(pair);
	} else if (draw < 496) {
		recording_restore(pair);
	} else if (traced && draw < 500) {
		recording_detach(pair);
	} else if (!traced && draw == 511) {
		recording_attach(pair);
	}
}

/*
 * A legal-stream machine of at most RECORDING_PROCESSORS processors and
 * RECORDING_MEMORY_BITS bits each: an attachment walks the whole
 * canonical state, memory included, and the property is about the queue,
 * not the machine's size.
 */
static void
recording_shape(array_gen_random_t *random, array_gen_shape_t *shape)
{
	do
		array_gen_shape(random, shape);
	while (shape->processors > RECORDING_PROCESSORS ||
	    shape->memory_bits > RECORDING_MEMORY_BITS);
	shape->strict = false;
}

/*
 * One seed's operations on a pair under a fast-path set. Seeds that are
 * multiples of 4 end by destroying both arrays with a trace attached and
 * bundles queued; odd seeds issue a bundle that stops among the last
 * RECORDING_AFTER_STOP operations and go on with the operations a stopped
 * array takes.
 */
static void
run_recording_seed(test_context_t *context, uint64_t seed,
    cm2_fastpath_set_t fastpaths, recording_coverage_t *coverage)
{
	recording_pair_t pair;
	array_gen_shape_t shape;
	cm2_error_t error;
	uint64_t stop_at;
	bool destroy_attached;

	bzero(&pair, sizeof(pair));
	pair.context = context;
	pair.seed = seed;
	pair.coverage = coverage;
	array_gen_seed(&pair.random, seed);
	recording_shape(&pair.random, &shape);
	for (int s = 0; s < RECORDING_SIDES; s++) {
		if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create(
		    &pair.side[s].machine, &shape, fastpaths, &error), CM2_OK,
		    &error)) {
			if (s == LOCKSTEP)
				array_gen_machine_destroy(
				    &pair.side[QUEUED].machine);
			return;
		}
	}
	array_gen_stream_init(&pair.stream, &shape, seed, true);
	destroy_attached = seed % 4 == 0;
	stop_at = seed % 2 == 1 ? RECORDING_OPERATIONS - 1 -
	    array_gen_below(&pair.random, RECORDING_AFTER_STOP) : UINT64_MAX;

	for (pair.operation = 0; pair.operation < RECORDING_OPERATIONS &&
	    !pair.failed; pair.operation++) {
		if (pair.operation == stop_at)
			recording_stop(&pair);
		else
			recording_operation(&pair);
	}

	if (destroy_attached && !pair.failed) {
		cm2_bundle_t bundle;

		if (pair.side[QUEUED].stream == NULL)
			recording_attach(&pair);
		for (int b = 0; b < 3; b++) {
			array_gen_bundle(&pair.stream, &bundle);
			recording_issue(&pair, &bundle);
		}
		if (pair.side[QUEUED].stream != NULL)
			coverage->destroyed_attached++;
	} else if (!pair.failed) {
		recording_observe(&pair);
		if (pair.side[QUEUED].stream != NULL)
			recording_detach(&pair);
	}
	for (int s = 0; s < RECORDING_SIDES; s++)
		array_gen_machine_destroy(&pair.side[s].machine);
	recording_close_traces(&pair);
}

/*
 * Under the default fast-path set, RECORDING_SEEDS seeds in each engine:
 * the packed one the set selects and the reference one without
 * array-packed. Under each other set, one seed.
 */
static void
test_recording_property(test_context_t *context)
{
	bool default_set = cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default());
	uint32_t seeds = default_set ? RECORDING_SEEDS : 1;
	cm2_fastpath_set_t reference = cm2_fastpath_set_without(
	    context->fastpaths, CM2_FASTPATH_ARRAY_PACKED);
	recording_coverage_t coverage;

	bzero(&coverage, sizeof(coverage));
	for (uint32_t seed = 1; seed <= seeds && context->failures == 0;
	    seed++) {
		run_recording_seed(context, UINT64_C(0x7ec0000000000000) +
		    seed, context->fastpaths, &coverage);
		if (default_set)
			run_recording_seed(context,
			    UINT64_C(0x7ec0000000000000) + seed, reference,
			    &coverage);
	}
	if (!default_set || context->failures != 0)
		return;
	TEST_CHECK(context, coverage.traced > 0 &&
	    coverage.detached_over_queue > 0 &&
	    coverage.destroyed_attached > 0 && coverage.stopped > 0,
	    "the seeds covered %" PRIu64 " traced recordings, %" PRIu64
	    " detaches over queued bundles, %" PRIu64 " destroys with a trace "
	    "and %" PRIu64 " stops", coverage.traced,
	    coverage.detached_over_queue, coverage.destroyed_attached,
	    coverage.stopped);
}

static const test_case_t cases[] = {
	TEST_CASE(test_rows_compared),
	TEST_CASE(test_shapes_span),
	TEST_CASE(test_engines_agree),
	TEST_CASE(test_fast_paths_run),
	TEST_CASE(test_mixed_records_write_no_cube_control),
	TEST_CASE(test_cube_controls_stay_legal),
	TEST_CASE(test_drain_independence),
	TEST_CASE(test_recording_property),
};

int
main(void)
{
	return (test_main("array_differential", cases, CM2_NITEMS(cases)));
}

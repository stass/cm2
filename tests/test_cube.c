/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The cube wires and the chips' cube transfers (design-router.md 6.1,
 * 6.2; design-array.md 6.9) through the array API, under each fast-path
 * set.
 *
 * - Random transfers against a model written here from those sections:
 *   every CUBE-CNTL code, every Which-Dims value, machines of 2, 4, 64,
 *   128, 256 and 4,096 chips, first chips 32 and 512, sections clocked
 *   or not and split into partition groups.
 * - Invariant R6: a machine of partition groups against one machine per
 *   group, among them the full machine of 65,536 processors split into
 *   groups, each group of one section against the one-section machine
 *   of its chips.
 * - The section suite: four sections run as one group against one
 *   section of the same chips, over random streams and a NEWS shift,
 *   with chip selections that match in one of the four sections.
 * - A NEWS shift around all chips of the full machine, in one group and
 *   cut at the boundaries of groups.
 * - The post-load cases: a transfer sees the values its own cycle loads.
 * - Groups that are not canonical refused, and a wire cut between groups.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/inference.h>
#include <cm2/testprog.h>

#include "array/array_tables.h"
#include "array/array_types.h"
#include "array/generator.h"
#include "array/testprog_impl.h"
#include "net/net.h"
#include "net/router_state_gen.h"

#include "harness.h"

#define DIMENSIONS	12
#define PINS		0x0fff
#define MAX_CHIPS	4096

/* What a transfer can stop with. */
#define STOP_RESERVED	0x1	/* reserved-cube-select */
#define STOP_ECC5	0x2	/* ecc5-latch */
#define STOP_CONFLICT	0x4	/* cube-wire-conflict */

/* The cube groups each CUBE-CNTL code sends from and latches into. */
#define EVEN	0x1
#define ODD	0x2
static const struct {
	uint8_t	sends, latches;
} codes[8] = {
	{ 0, 0 }, { EVEN, 0 }, { EVEN, ODD }, { ODD, EVEN }, { ODD, 0 },
	{ EVEN, EVEN }, { ODD, ODD }, { 0, EVEN | ODD },
};

/* One chip's state that a transfer reads or loads. */
typedef struct chip_state {
	uint16_t	r;
	uint16_t	cube_in;
	uint8_t		wds, wdr, cube_select;
	bool		io_latch;
} chip_state_t;

/* A machine's chips, its section edge latches and one bundle. */
typedef struct trial {
	array_gen_shape_t	shape;
	chip_state_t		chip[MAX_CHIPS];
	bool			edge[CM2_ARRAY_MAX_SECTIONS];
	cm2_bundle_t		bundle;
} trial_t;

static array_gen_random_t draws;

static bool
open_machine(test_context_t *context, array_gen_machine_t *machine,
    const array_gen_shape_t *shape)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, array_gen_machine_create(machine,
	    shape, context->fastpaths, &error), CM2_OK, &error));
}

/*
 * Whether the fast-path set runs the slow stream trials on the full
 * machine of 65,536 processors: the set of every fast path and the set
 * of none, which between them run both array engines. The sets between,
 * each without one fast path, skip those trials and run only the cheap
 * single-program cases on the full machine (a NEWS shift, one-bundle
 * transfers against the model), which keeps the suite's run under every
 * set short.
 */
static bool
runs_full_machine(const test_context_t *context)
{
	return (cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()) ||
	    cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_none()));
}

static void
restore(array_gen_machine_t *machine, cm2_array_item_kind_t kind,
    uint32_t field, uint32_t index, uint64_t value)
{
	cm2_array_item_t item = { .kind = kind, .field = field };

	if (kind == CM2_ARRAY_ITEM_SECTION)
		item.section = index;
	else
		item.chip = index;
	(void)cm2_array_restore(machine->array, &item, value, NULL);
}

static uint64_t
read_chip(array_gen_machine_t *machine, cm2_array_item_kind_t kind,
    uint32_t field, uint32_t chip)
{
	cm2_array_item_t item = { .kind = kind, .field = field, .chip = chip };
	cm2_array_view_t view;
	uint64_t value = UINT64_MAX;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) == CM2_OK)
		(void)cm2_array_read_observation(&view, &item, &value, NULL);
	return (value);
}

static cm2_array_stop_info_t
stop_info(array_gen_machine_t *machine)
{
	cm2_array_stop_info_t stop = { .reason = "none" };
	cm2_array_view_t view;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || cm2_array_read_stop(&view, &stop, NULL) !=
	    CM2_OK)
		stop.reason = "none";
	return (stop);
}

static const char *
stop_reason(array_gen_machine_t *machine)
{
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;

	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, &view,
	    NULL) != CM2_OK || cm2_array_read_stop(&view, &stop, NULL) !=
	    CM2_OK)
		return ("none");
	return (stop.reason);
}

static uint32_t
reason_bit(const char *reason)
{
	if (strcmp(reason, "reserved-cube-select") == 0)
		return (STOP_RESERVED);
	if (strcmp(reason, "ecc5-latch") == 0)
		return (STOP_ECC5);
	if (strcmp(reason, "cube-wire-conflict") == 0)
		return (STOP_CONFLICT);
	return (0);
}

/* Put a trial's chip states and edge latches into a machine. */
static void
load_trial(array_gen_machine_t *machine, const trial_t *trial)
{
	uint32_t chips = trial->shape.processors / 16;

	for (uint32_t i = 0; i < chips; i++) {
		const chip_state_t *c = &trial->chip[i];

		restore(machine, CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_R, i,
		    c->r);
		restore(machine, CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_CUBE_IN,
		    i, c->cube_in);
		restore(machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, i,
		    c->wds);
		restore(machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDR, i,
		    c->wdr);
		restore(machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_CUBE_SELECT,
		    i, c->cube_select);
		restore(machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_IO_LATCH, i,
		    c->io_latch ? 1 : 0);
	}
	for (uint32_t s = 0; s < trial->shape.sections; s++)
		restore(machine, CM2_ARRAY_ITEM_SECTION, CM2_ARRAY_SECTION_EDGE,
		    s, trial->edge[s] ? 1 : 0);
}

/* The cube group of array chip i: the parity of its physical address. */
static uint8_t
group_of(const trial_t *trial, uint32_t i)
{
	return (__builtin_parity(trial->shape.first_chip + i) ? ODD : EVEN);
}

/*
 * What a chip drives on its pins by its WDS, or a stop. WDS 19 drives the
 * router's wire outputs on every pin (design-router.md 6.8), all 0 on a
 * router at power-up: every column shifts at last cycle 0 and every H
 * latch is 0.
 */
static void
drive_of(const chip_state_t *c, uint16_t *value, uint16_t *driven,
    uint32_t *stops)
{
	*value = *driven = 0;
	if (c->wds < DIMENSIONS) {
		*driven = (uint16_t)(1U << c->wds);
		*value = (uint16_t)((c->r >> c->cube_select & 1U) << c->wds);
	} else if (c->wds == 18) {
		*driven = PINS;
		*value = c->r & PINS;
	} else if (c->wds == 19) {
		*driven = PINS;
		*value = 0;
	} else if (c->wds != 31) {
		*stops |= STOP_RESERVED;
	}
}

/*
 * The model: cube-in of every chip after the trial's bundle, a NOP in
 * every clocked section, and the stops it may raise; with a stop the
 * bundle changes nothing. A section sends when its code sends and a
 * clocked section of its partition group latches; a wire joins two chips
 * of clocked sections of one group; a used pin both ends drive stops.
 */
static uint32_t
model(const trial_t *trial, uint16_t *cube_in)
{
	const cm2_bundle_t *b = &trial->bundle;
	uint32_t chips = trial->shape.processors / 16;
	uint32_t per_section = chips / trial->shape.sections;
	uint8_t latching_groups = 0;
	uint16_t value[MAX_CHIPS], driven[MAX_CHIPS];
	uint32_t stops = 0;

	for (uint32_t s = 0; s < trial->shape.sections; s++) {
		if ((b->clocked >> s & 1) != 0 &&
		    codes[b->section[s].fields.cube_cntl].latches != 0)
			latching_groups |= (uint8_t)(1U << b->group[s]);
	}
	for (uint32_t i = 0; i < chips; i++) {
		uint32_t s = i / per_section;
		uint8_t code = b->section[s].fields.cube_cntl;
		bool sends = (b->clocked >> s & 1) != 0 &&
		    (latching_groups >> b->group[s] & 1) != 0 &&
		    (codes[code].sends & group_of(trial, i)) != 0;

		value[i] = driven[i] = 0;
		if (sends)
			drive_of(&trial->chip[i], &value[i], &driven[i],
			    &stops);
		cube_in[i] = trial->chip[i].cube_in;
	}
	for (uint32_t i = 0; i < chips; i++) {
		const chip_state_t *c = &trial->chip[i];
		uint32_t s = i / per_section;
		uint8_t code = b->section[s].fields.cube_cntl;
		uint16_t pins = value[i] & driven[i], conflict = 0, used = 0;
		uint16_t selected = (uint16_t)(1U << c->cube_select);

		if ((b->clocked >> s & 1) == 0 ||
		    (codes[code].latches & group_of(trial, i)) == 0)
			continue;
		for (uint32_t d = 0; d < DIMENSIONS; d++) {
			uint32_t address = (trial->shape.first_chip + i) ^
			    (1U << d);
			uint32_t f, fs;

			if (address < trial->shape.first_chip ||
			    address - trial->shape.first_chip >= chips)
				continue;
			f = address - trial->shape.first_chip;
			fs = f / per_section;
			if ((b->clocked >> fs & 1) == 0 ||
			    b->group[fs] != b->group[s] ||
			    (driven[f] >> d & 1) == 0)
				continue;
			if ((driven[i] >> d & 1) != 0)
				conflict |= (uint16_t)(1U << d);
			pins |= value[f] & (uint16_t)(1U << d);
		}
		if (c->wdr < DIMENSIONS)
			used = (uint16_t)(1U << c->wdr);
		else if (c->wdr == 18)
			used = PINS;
		if ((used & conflict) != 0)
			stops |= STOP_CONFLICT;
		if (c->wdr < DIMENSIONS)
			cube_in[i] = (uint16_t)((cube_in[i] & ~selected) |
			    ((pins >> c->wdr & 1U) << c->cube_select));
		else if (c->wdr == 18)
			cube_in[i] = pins & PINS;
		else if (c->wdr == 29)
			cube_in[i] = (uint16_t)((cube_in[i] & ~selected) |
			    (c->io_latch ? selected : 0));
		else if (c->wdr == 30)
			cube_in[i] = (uint16_t)((cube_in[i] & ~selected) |
			    (trial->edge[s] ? selected : 0));
		else if (c->wdr == 28)
			stops |= STOP_ECC5;
		else if (c->wdr != 31)
			stops |= STOP_RESERVED;
	}
	return (stops);
}

/*
 * A Which-Dims-Send value: mostly defined, reserved at odds of one in
 * reserved_odds.
 */
static uint8_t
draw_wds(uint32_t reserved_odds)
{
	static const uint8_t defined[] = {
		0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 18, 19, 31,
	};

	if (array_gen_one_in(&draws, reserved_odds))
		return (12);
	return (defined[array_gen_below(&draws, CM2_NITEMS(defined))]);
}

/*
 * A Which-Dims-Receive value: mostly defined, 28 or 13 at odds of one in
 * reserved_odds.
 */
static uint8_t
draw_wdr(uint32_t reserved_odds)
{
	static const uint8_t defined[] = {
		0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 18, 29, 30, 31,
	};

	if (array_gen_one_in(&draws, reserved_odds))
		return (array_gen_one_in(&draws, 2) ? 28 : 13);
	return (defined[array_gen_below(&draws, CM2_NITEMS(defined))]);
}

/*
 * Random chip states and edge latches. A chip draws a reserved
 * Which-Dims value at odds of one in 32, or of one in four times the
 * machine's chips when that is rarer, so that most trials transfer
 * rather than stop on a large machine as on a small one.
 */
static void
draw_chips(trial_t *trial)
{
	uint32_t chips = trial->shape.processors / 16;
	uint32_t reserved_odds = 4 * chips > 32 ? 4 * chips : 32;

	for (uint32_t i = 0; i < chips; i++) {
		chip_state_t *c = &trial->chip[i];

		c->r = (uint16_t)array_gen_next(&draws);
		c->cube_in = (uint16_t)array_gen_next(&draws);
		c->wds = draw_wds(reserved_odds);
		c->wdr = draw_wdr(reserved_odds);
		c->cube_select = (uint8_t)array_gen_below(&draws, 16);
		c->io_latch = array_gen_one_in(&draws, 2);
	}
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		trial->edge[s] = array_gen_one_in(&draws, 2);
}

/*
 * A bundle of NOPs: a random nonempty clocked set, random canonical
 * groups, a random code in each clocked section.
 */
static void
draw_bundle(trial_t *trial)
{
	cm2_bundle_t *b = &trial->bundle;
	uint32_t every = (1U << trial->shape.sections) - 1;

	bzero(b, sizeof(*b));
	b->clocked = (uint8_t)(array_gen_one_in(&draws, 2) ? every :
	    1 + array_gen_below(&draws, every));
	cm2_bundle_set_one_group(b);
	for (uint32_t s = 0; s < trial->shape.sections; s++) {
		uint32_t leader;

		if ((b->clocked >> s & 1) == 0)
			continue;
		leader = array_gen_below(&draws, s + 1);

		b->group[s] = (uint8_t)(leader < s &&
		    (b->clocked >> leader & 1) != 0 &&
		    b->group[leader] == leader ? leader : s);
		b->section[s].fields.cm_op = ARRAY_OP_NOP;
		b->section[s].fields.cube_cntl =
		    (uint8_t)array_gen_below(&draws, 8);
	}
}

/*
 * Run a trial on a fresh machine and compare it with the model: the stop
 * one of the predicted ones and every cube-in unchanged, or no stop and
 * every cube-in as the model has it.
 */
static void
run_trial(test_context_t *context, const trial_t *trial, int number)
{
	uint32_t chips = trial->shape.processors / 16;
	uint16_t expected[MAX_CHIPS];
	array_gen_machine_t machine;
	cm2_array_issued_t issued;
	cm2_error_t error;
	uint32_t stops, stopped;

	stops = model(trial, expected);
	if (!open_machine(context, &machine, &trial->shape))
		return;
	load_trial(&machine, trial);
	TEST_CHECK_STATUS(context, cm2_array_issue(machine.array,
	    &trial->bundle, &issued, &error), CM2_OK, &error);
	stopped = reason_bit(stop_reason(&machine));
	TEST_CHECK(context, stops == 0 ? strcmp(stop_reason(&machine),
	    "none") == 0 : (stopped & stops) != 0, "%u chips from %u, trial "
	    "%d: stopped with %s, the model predicts 0x%x", chips,
	    trial->shape.first_chip, number, stop_reason(&machine), stops);
	for (uint32_t i = 0; i < chips; i++) {
		uint16_t want = stops != 0 ? trial->chip[i].cube_in :
		    expected[i];
		uint16_t got = (uint16_t)read_chip(&machine,
		    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_CUBE_IN, i);

		if (got != want) {
			TEST_CHECK(context, got == want, "%u chips from %u, "
			    "trial %d: chip %u cube-in 0x%04x, expected "
			    "0x%04x", chips, trial->shape.first_chip, number,
			    i, got, want);
			break;
		}
	}
	array_gen_machine_destroy(&machine);
}

/*
 * Random transfers on machines of 2, 4 and 64 chips, on machines whose
 * first chip is 32 and 512, where wires to chips outside the machine are
 * absent, and on machines of 2 and 4 sections, with unclocked sections
 * and partition groups, among them the full machine of 65,536
 * processors, where the wires of pins 10 and 11 join its sections.
 */
static void
test_transfers_against_model(test_context_t *context)
{
	static const array_gen_shape_t shapes[] = {
		{ 32, 64, 1, 0, CM2_CHIP_BETA, false },
		{ 64, 64, 1, 0, CM2_CHIP_BETA, false },
		{ 1024, 64, 1, 0, CM2_CHIP_BOXER, false },
		{ 32, 64, 1, 32, CM2_CHIP_BETA, false },
		{ 1024, 64, 1, 512, CM2_CHIP_BETA, false },
		{ 2048, 64, 2, 0, CM2_CHIP_BETA, false },
		{ 4096, 64, 4, 0, CM2_CHIP_BOXER, false },
		{ 65536, 64, 4, 0, CM2_CHIP_BETA, false },
	};
	enum { TRIALS = 40 };
	trial_t *trial = calloc(1, sizeof(*trial));

	if (!TEST_REQUIRE(context, trial != NULL, "out of memory"))
		return;
	array_gen_seed(&draws, 11);
	for (size_t s = 0; s < CM2_NITEMS(shapes); s++) {
		for (int t = 0; t < TRIALS; t++) {
			trial->shape = shapes[s];
			draw_chips(trial);
			draw_bundle(trial);
			run_trial(context, trial, t);
		}
	}
	free(trial);
}

/*
 * A chip latching its own drive: under codes 5 and 6 one group both sends
 * and latches. Every far chip differs from its chip in one address bit
 * and so lies in the other group, which does not send, so a chip whose
 * WDS and WDR name one dimension loads what it drove: on a 2-chip
 * machine, chip 0 (even) under code 5 and chip 1 (odd) under code 6.
 */
static void
test_own_drive(test_context_t *context)
{
	trial_t *trial = calloc(1, sizeof(*trial));
	uint16_t expected[MAX_CHIPS];

	if (!TEST_REQUIRE(context, trial != NULL, "out of memory"))
		return;
	trial->shape = (array_gen_shape_t){ 32, 64, 1, 0, CM2_CHIP_BETA,
	    false };
	for (uint8_t code = 5; code <= 6; code++) {
		uint32_t own = code == 5 ? 0 : 1;

		bzero(trial->chip, sizeof(trial->chip));
		trial->chip[own].r = 0x0020;
		trial->chip[own].cube_select = 5;
		trial->chip[own].wds = 0;
		trial->chip[own].wdr = 0;
		trial->chip[own].cube_in = 0;
		trial->chip[1 - own].wds = 31;
		trial->chip[1 - own].wdr = 31;
		bzero(&trial->bundle, sizeof(trial->bundle));
		trial->bundle.clocked = 1;
		trial->bundle.section[0].fields.cube_cntl = code;
		cm2_bundle_set_one_group(&trial->bundle);
		TEST_CHECK(context, model(trial, expected) == 0 &&
		    expected[own] == 0x0020, "code %u: the model's own drive",
		    code);
		run_trial(context, trial, code);
	}
	free(trial);
}

/*
 * Invariant R6 (design-router.md 4) for cube transfers: a machine of two
 * sections split into two partition groups behaves as two machines, one
 * per group, in cube-in and stops, whatever codes each group draws,
 * among them a group that only sends, with reserved Which-Dims-Send
 * values, while the other latches. test_groups_are_machines() checks
 * the invariant over streams and the whole state.
 */
static void
test_groups_cube_transfers(test_context_t *context)
{
	static const array_gen_shape_t both = {
		2048, 64, 2, 0, CM2_CHIP_BETA, false,
	};
	enum { TRIALS = 60, HALF = 64 };
	trial_t *trial = calloc(3, sizeof(*trial));

	if (!TEST_REQUIRE(context, trial != NULL, "out of memory"))
		return;
	array_gen_seed(&draws, 12);
	for (int t = 0; t < TRIALS; t++) {
		array_gen_machine_t machine[3];
		bool stopped[3], opened = true;
		cm2_array_issued_t issued;
		cm2_error_t error;

		trial[0].shape = both;
		draw_chips(&trial[0]);
		bzero(&trial[0].bundle, sizeof(trial[0].bundle));
		trial[0].bundle.clocked = 0x3;
		trial[0].bundle.group[0] = 0;
		trial[0].bundle.group[1] = 1;
		for (uint32_t s = 0; s < 2; s++)
			trial[0].bundle.section[s].fields.cube_cntl =
			    (uint8_t)array_gen_below(&draws, 8);
		/* Now and then a send-only group whose senders are reserved. */
		if (array_gen_one_in(&draws, 3)) {
			trial[0].bundle.section[1].fields.cube_cntl =
			    array_gen_one_in(&draws, 2) ? 1 : 4;
			for (uint32_t i = HALF; i < 2 * HALF; i++)
				trial[0].chip[i].wds = 12;
		}
		for (uint32_t g = 0; g < 2; g++) {
			trial_t *alone = &trial[1 + g];

			alone->shape = (array_gen_shape_t){ 1024, 64, 1,
			    g * HALF, CM2_CHIP_BETA, false };
			bcopy(&trial[0].chip[g * HALF], alone->chip,
			    HALF * sizeof(chip_state_t));
			alone->edge[0] = trial[0].edge[g];
			bzero(&alone->bundle, sizeof(alone->bundle));
			alone->bundle.clocked = 1;
			alone->bundle.section[0].fields.cube_cntl =
			    trial[0].bundle.section[g].fields.cube_cntl;
			cm2_bundle_set_one_group(&alone->bundle);
		}
		for (int m = 0; m < 3; m++) {
			if (!open_machine(context, &machine[m],
			    &trial[m].shape)) {
				opened = false;
				for (int k = 0; k < m; k++)
					array_gen_machine_destroy(&machine[k]);
				break;
			}
			load_trial(&machine[m], &trial[m]);
			TEST_CHECK_STATUS(context, cm2_array_issue(
			    machine[m].array, &trial[m].bundle, &issued,
			    &error), CM2_OK, &error);
			stopped[m] = strcmp(stop_reason(&machine[m]), "none") !=
			    0;
		}
		if (!opened) {
			free(trial);
			return;
		}
		TEST_CHECK(context, stopped[0] == (stopped[1] || stopped[2]),
		    "trial %d: the two groups stopped %d, the machines %d and "
		    "%d", t, (int)stopped[0], (int)stopped[1], (int)stopped[2]);
		for (uint32_t i = 0; !stopped[0] && i < 2 * HALF; i++) {
			uint64_t whole = read_chip(&machine[0],
			    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_CUBE_IN, i);
			uint64_t alone = read_chip(&machine[1 + i / HALF],
			    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_CUBE_IN,
			    i % HALF);

			if (whole != alone) {
				TEST_CHECK(context, whole == alone, "trial %d: "
				    "chip %u cube-in 0x%04llx in the groups, "
				    "0x%04llx alone", t, i,
				    (unsigned long long)whole,
				    (unsigned long long)alone);
				break;
			}
		}
		for (int m = 0; m < 3; m++)
			array_gen_machine_destroy(&machine[m]);
	}
	free(trial);
}

/*
 * Where the chips of a reference machine lie in the machine compared
 * with it, which holds the same physical chips: chip c of the reference
 * is chip first_chip + c of the machine, and section s is section
 * first_section + s.
 */
typedef struct placement {
	uint32_t	first_chip;
	uint32_t	first_section;
	uint32_t	chips;		/* the reference's */
	uint32_t	sections;	/* the reference's */
} placement_t;

/* A restore aimed at a machine, its items moved by a placement. */
typedef struct placed_restore {
	array_gen_machine_t	*machine;
	placement_t		 placement;
} placed_restore_t;

/* Restore an item of the reference's state into its target. */
static void
restore_placed_item(void *self, const cm2_array_item_t *item, uint64_t value)
{
	const placed_restore_t *to = self;
	cm2_array_item_t mapped = *item;

	mapped.chip += to->placement.first_chip;
	mapped.section += to->placement.first_section;
	(void)cm2_array_restore(to->machine->array, &mapped, value, NULL);
}

/*
 * An item of the machine and the corresponding item of the reference,
 * read from views of both; true when they differ, with the difference
 * described.
 */
static bool
items_differ(const cm2_array_view_t *machine, const cm2_array_item_t *item,
    const cm2_array_view_t *reference, const cm2_array_item_t *in_reference,
    char *what, size_t size)
{
	uint64_t in_machine = UINT64_MAX, by_reference = UINT64_MAX;

	(void)cm2_array_read_observation(machine, item, &in_machine, NULL);
	(void)cm2_array_read_observation(reference, in_reference,
	    &by_reference, NULL);
	if (in_machine == by_reference)
		return (false);
	(void)snprintf(what, size, "%s %s of chip %u row %u section %u entry "
	    "%u is 0x%llx in the machine and 0x%llx in its reference",
	    cm2_array_item_kind_name(item->kind),
	    cm2_array_field_info(item->kind, item->field)->name, item->chip,
	    item->row, item->section, item->entry,
	    (unsigned long long)in_machine, (unsigned long long)by_reference);
	return (true);
}

/* Drain both machines into views; false, described, when one fails. */
static bool
observe_both(array_gen_machine_t *machine, cm2_array_view_t *machine_view,
    array_gen_machine_t *reference, cm2_array_view_t *reference_view,
    char *what, size_t size)
{
	if (cm2_array_observe(machine->array, CM2_ARRAY_NOW, machine_view,
	    NULL) == CM2_OK && cm2_array_observe(reference->array,
	    CM2_ARRAY_NOW, reference_view, NULL) == CM2_OK)
		return (true);
	(void)snprintf(what, size, "a drain failed");
	return (false);
}

/*
 * Whether the reference's chips differ from their places in the machine:
 * every plane and chip element, the memory words of the given rows or,
 * without them, of every row, and every router chip. Only a bundle's
 * MADDR row can change memory, so a driver that compares after every
 * bundle may pass the rows its bundles addressed since the last
 * comparison, and pass none now and then to catch a write elsewhere.
 */
static bool
placed_chips_differ(array_gen_machine_t *machine,
    array_gen_machine_t *reference, const placement_t *placement,
    const array_gen_rows_t *rows, char *what, size_t size)
{
	uint32_t row_count = rows != NULL ? rows->count :
	    reference->params.memory_bits;
	const router_state_t *machine_router, *reference_router;
	cm2_array_view_t machine_view, reference_view;

	if (!observe_both(machine, &machine_view, reference, &reference_view,
	    what, size))
		return (true);
	for (uint32_t chip = 0; chip < placement->chips; chip++) {
		cm2_array_item_t ref = { .chip = chip };
		cm2_array_item_t item;

		ref.kind = CM2_ARRAY_ITEM_PLANE;
		for (ref.field = 0; ref.field < CM2_ARRAY_PLANE_COUNT;
		    ref.field++) {
			item = ref;
			item.chip += placement->first_chip;
			if (items_differ(&machine_view, &item, &reference_view,
			    &ref, what, size))
				return (true);
		}
		ref.kind = CM2_ARRAY_ITEM_CHIP;
		for (ref.field = 0; ref.field < CM2_ARRAY_CHIP_FIELD_COUNT;
		    ref.field++) {
			item = ref;
			item.chip += placement->first_chip;
			if (items_differ(&machine_view, &item, &reference_view,
			    &ref, what, size))
				return (true);
		}
		ref.kind = CM2_ARRAY_ITEM_MEMORY;
		for (uint32_t r = 0; r < row_count; r++) {
			ref.row = rows != NULL ? rows->row[r] : r;
			for (ref.field = 0;
			    ref.field < CM2_ARRAY_MEMORY_FIELD_COUNT;
			    ref.field++) {
				item = ref;
				item.chip += placement->first_chip;
				if (items_differ(&machine_view, &item,
				    &reference_view, &ref, what, size))
					return (true);
			}
		}
	}

	machine_router = router_current(machine->net.router);
	reference_router = router_current(reference->net.router);
	for (uint32_t chip = 0; chip < placement->chips; chip++) {
		if (memcmp(&machine_router->chip[placement->first_chip + chip],
		    &reference_router->chip[chip], sizeof(router_chip_t)) !=
		    0) {
			(void)snprintf(what, size, "router chip %u differs",
			    placement->first_chip + chip);
			return (true);
		}
	}
	return (false);
}

/* The field of a sense-pipeline entry: outputs, read data or the count. */
static uint32_t
pipeline_field(uint32_t entry)
{
	if (entry < CM2_ARRAY_PIPELINE_RDATA_ENTRY)
		return (CM2_ARRAY_PIPELINE_OUTPUTS);
	if (entry == CM2_ARRAY_PIPELINE_RDATA_ENTRY)
		return (CM2_ARRAY_PIPELINE_RDATA);
	return (CM2_ARRAY_PIPELINE_CLOCKED);
}

/*
 * Whether sections of the machine, from first_section on, differ from
 * the reference's sections from 0: every latch and source field, every
 * written bit, the count of clocked bundles and the read-data register;
 * and, with sense_outputs, the sense pipeline's outputs. Those carry a
 * section's global and error lines, one for each half of a full
 * section, so they compare as they are only between sections of one
 * size.
 */
static bool
sections_differ(array_gen_machine_t *machine, uint32_t first_section,
    array_gen_machine_t *reference, uint32_t sections, bool sense_outputs,
    char *what, size_t size)
{
	uint32_t rows = reference->params.memory_bits;
	cm2_array_view_t machine_view, reference_view;
	cm2_array_item_t ref, item;

	if (!observe_both(machine, &machine_view, reference, &reference_view,
	    what, size))
		return (true);
	for (uint32_t s = 0; s < sections; s++) {
		bzero(&ref, sizeof(ref));
		ref.section = s;
		ref.kind = CM2_ARRAY_ITEM_SECTION;
		for (ref.field = 0; ref.field < CM2_ARRAY_SECTION_FIELD_COUNT;
		    ref.field++) {
			item = ref;
			item.section += first_section;
			if (items_differ(&machine_view, &item, &reference_view,
			    &ref, what, size))
				return (true);
		}
		ref.kind = CM2_ARRAY_ITEM_WRITTEN;
		for (ref.field = 0; ref.field < CM2_ARRAY_WRITTEN_COUNT;
		    ref.field++) {
			uint32_t item_rows = ref.field ==
			    CM2_ARRAY_WRITTEN_MEMORY ? rows : 1;

			for (ref.row = 0; ref.row < item_rows; ref.row++) {
				item = ref;
				item.section += first_section;
				if (items_differ(&machine_view, &item,
				    &reference_view, &ref, what, size))
					return (true);
			}
		}
		ref.row = 0;
		ref.kind = CM2_ARRAY_ITEM_PIPELINE;
		for (ref.entry = sense_outputs ? 0 :
		    CM2_ARRAY_PIPELINE_RDATA_ENTRY;
		    ref.entry <= CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
		    ref.entry++) {
			ref.field = pipeline_field(ref.entry);
			item = ref;
			item.section += first_section;
			if (items_differ(&machine_view, &item, &reference_view,
			    &ref, what, size))
				return (true);
		}
	}
	return (false);
}

/*
 * A CUBE-CNTL code for a record of a stream, drawn in half the records:
 * any code, but in a cycle that loads cube-in itself (ROUTE, RUG-NEWS,
 * RUG-CUBE), where a code that latches stops at decode, mostly one under
 * which no chip latches, so that most streams run on past those cycles
 * and a few meet that stop.
 */
static void
draw_cube_code(cm2_cycle_fields_t *fields)
{
	static const uint8_t no_latch[] = { 0, 1, 4 };
	uint32_t rug_op = (uint32_t)instr_get(fields->instr, INSTR_RUG_RW) |
	    (uint32_t)instr_get(fields->instr, INSTR_RUG_AC) << 1 |
	    (uint32_t)instr_get(fields->instr, INSTR_RUG_NEWS) << 2;
	bool loads_cube_in = fields->cm_op == ARRAY_OP_ROUTE ||
	    (fields->cm_op == ARRAY_OP_RUG && (rug_op == ARRAY_RUG_NEWS ||
	    rug_op == ARRAY_RUG_CUBE));

	if (!array_gen_one_in(&draws, 2))
		return;
	if (loads_cube_in && !array_gen_one_in(&draws, 16))
		fields->cube_cntl = no_latch[array_gen_below(&draws,
		    CM2_NITEMS(no_latch))];
	else
		fields->cube_cntl = (uint8_t)array_gen_below(&draws, 8);
}

/*
 * Defined Which-Dims values on every chip of a machine, through a
 * restore, so that most cube codes transfer rather than stop. The pins
 * drawn include 8 and 9, whose wires join sections of 256 chips, and 10
 * and 11, whose wires join sections of 1,024.
 */
static void
draw_which_dims(void (*restore)(void *self, const cm2_array_item_t *item,
    uint64_t value), void *self, uint32_t chips)
{
	static const uint8_t wds[] = { 0, 3, 7, 8, 9, 10, 11, 18, 19, 31 };
	static const uint8_t wdr[] = { 0, 3, 7, 8, 9, 10, 11, 18, 29, 30, 31 };

	for (uint32_t chip = 0; chip < chips; chip++) {
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_CHIP, .chip = chip,
		};

		item.field = CM2_ARRAY_CHIP_WDS;
		restore(self, &item, wds[array_gen_below(&draws,
		    CM2_NITEMS(wds))]);
		item.field = CM2_ARRAY_CHIP_WDR;
		restore(self, &item, wdr[array_gen_below(&draws,
		    CM2_NITEMS(wdr))]);
	}
}

/*
 * A partition of a machine's sections into groups of consecutive
 * sections, given by the number of sections in each group from section
 * 0 up; a zero ends the list.
 */
typedef struct partition {
	const char		*name;
	array_gen_shape_t	 whole;
	uint32_t		 group_sections[CM2_ARRAY_MAX_SECTIONS];
} partition_t;

/*
 * One group of a partition: the machine of its sections alone, of a
 * shape, placed where the group lies in the whole machine, with the
 * stream it runs.
 */
typedef struct group_machine {
	array_gen_machine_t	alone;
	array_gen_shape_t	shape;
	placement_t		placed;
	array_gen_stream_t	stream;
} group_machine_t;

/* A machine split into partition groups, and its groups' machines. */
typedef struct group_machines {
	array_gen_machine_t	whole;
	uint32_t		groups;
	group_machine_t		group[CM2_ARRAY_MAX_SECTIONS];
} group_machines_t;

/* Release the machines of a partition. */
static void
close_group_machines(group_machines_t *machines)
{
	for (uint32_t g = 0; g < machines->groups; g++)
		array_gen_machine_destroy(&machines->group[g].alone);
	machines->groups = 0;
	array_gen_machine_destroy(&machines->whole);
}

/*
 * Open the whole machine of a partition and the machine of each group
 * alone: a group of n sections from section f is a machine of n
 * sections whose first chip is the whole machine's chip f * (chips per
 * section). Either every machine opens or none is left open.
 */
static bool
open_group_machines(test_context_t *context, group_machines_t *machines,
    const partition_t *partition)
{
	const array_gen_shape_t *whole = &partition->whole;
	uint32_t section_processors = whole->processors / whole->sections;
	uint32_t section_chips = section_processors / 16;
	uint32_t first_section = 0;

	machines->groups = 0;
	if (!open_machine(context, &machines->whole, whole))
		return (false);
	for (uint32_t g = 0; g < CM2_ARRAY_MAX_SECTIONS &&
	    partition->group_sections[g] != 0; g++) {
		uint32_t sections = partition->group_sections[g];
		group_machine_t *group = &machines->group[g];

		group->shape = *whole;
		group->shape.processors = sections * section_processors;
		group->shape.sections = sections;
		group->shape.first_chip = whole->first_chip + first_section *
		    section_chips;
		group->placed = (placement_t){
			.first_chip = first_section * section_chips,
			.first_section = first_section,
			.chips = sections * section_chips,
			.sections = sections,
		};
		if (!open_machine(context, &group->alone, &group->shape)) {
			close_group_machines(machines);
			return (false);
		}
		machines->groups++;
		first_section += sections;
	}
	return (true);
}

/* A restore into a group's machine alone and into its place in the whole. */
typedef struct group_restore {
	placed_restore_t	to_whole;
	placed_restore_t	to_alone;
} group_restore_t;

static void
restore_group_item(void *self, const cm2_array_item_t *item, uint64_t value)
{
	group_restore_t *to = self;

	restore_placed_item(&to->to_whole, item, value);
	restore_placed_item(&to->to_alone, item, value);
}

/*
 * Start each group's stream and give its machine alone, and its place in
 * the whole machine, the stream's initial state and defined Which-Dims
 * values.
 */
static void
start_group_streams(group_machines_t *machines, uint64_t seed, bool legal)
{
	for (uint32_t g = 0; g < machines->groups; g++) {
		group_machine_t *group = &machines->group[g];
		group_restore_t to = {
			.to_whole = {
				.machine = &machines->whole,
				.placement = group->placed,
			},
			.to_alone = {
				.machine = &group->alone,
				.placement = {
					.chips = group->placed.chips,
					.sections = group->placed.sections,
				},
			},
		};

		array_gen_stream_init(&group->stream, &group->shape, seed + g,
		    legal);
		array_gen_initial_state(&group->stream, restore_group_item,
		    &to);
		draw_which_dims(restore_group_item, &to, group->placed.chips);
	}
}

/*
 * Put a group's bundle, as its machine alone runs it, in its place in
 * the whole machine's bundle: its records, its clocked sections and its
 * groups, each named by its leader's section in the whole machine.
 */
static void
place_group_bundle(cm2_bundle_t *whole, const cm2_bundle_t *alone,
    const placement_t *placed)
{
	for (uint32_t s = 0; s < placed->sections; s++) {
		uint32_t to = placed->first_section + s;

		if ((alone->clocked >> s & 1) == 0)
			continue;
		whole->clocked |= (uint8_t)(1U << to);
		whole->section[to] = alone->section[s];
		whole->group[to] = (uint8_t)(placed->first_section +
		    alone->group[s]);
	}
}

/*
 * The stop of the whole machine against its groups' machines alone, in
 * the bundle that stopped one of them: the whole machine stops exactly
 * when a group's machine does, with that machine's stop, its chip
 * counted in the whole machine. True when they disagree.
 */
static bool
group_stops_differ(group_machines_t *machines, char *what, size_t size)
{
	cm2_array_stop_info_t whole = stop_info(&machines->whole);
	bool whole_stopped = strcmp(whole.reason, "none") != 0;
	bool any_alone = false, matched = false;

	for (uint32_t g = 0; g < machines->groups; g++) {
		group_machine_t *group = &machines->group[g];
		cm2_array_stop_info_t alone = stop_info(&group->alone);
		uint32_t chip = alone.chip == CM2_ARRAY_NO_CHIP ?
		    CM2_ARRAY_NO_CHIP : alone.chip + group->placed.first_chip;

		if (strcmp(alone.reason, "none") == 0)
			continue;
		any_alone = true;
		if (strcmp(whole.reason, alone.reason) == 0 &&
		    whole.chip == chip && whole.cycle == alone.cycle &&
		    strcmp(whole.action != NULL ? whole.action : "",
		    alone.action != NULL ? alone.action : "") == 0 &&
		    strcmp(whole.part != NULL ? whole.part : "",
		    alone.part != NULL ? alone.part : "") == 0)
			matched = true;
	}
	if (whole_stopped == any_alone && (!whole_stopped || matched))
		return (false);
	(void)snprintf(what, size, "the whole machine stopped with %s at "
	    "chip %u; no group's machine alone stopped so", whole.reason,
	    whole.chip);
	return (true);
}

/* Whether any group's machine alone has stopped. */
static bool
any_group_stopped(group_machines_t *machines)
{
	for (uint32_t g = 0; g < machines->groups; g++) {
		if (strcmp(stop_reason(&machines->group[g].alone), "none") != 0)
			return (true);
	}
	return (false);
}

/*
 * Whether group g of the whole machine differs from its machine alone,
 * in its chips, comparing memory as placed_chips_differ() says, or in
 * its sections, which are of one size in both.
 */
static bool
group_differs(group_machines_t *machines, uint32_t g,
    const array_gen_rows_t *rows, char *what, size_t size)
{
	group_machine_t *group = &machines->group[g];

	if (placed_chips_differ(&machines->whole, &group->alone,
	    &group->placed, rows, what, size))
		return (true);
	return (sections_differ(&machines->whole, group->placed.first_section,
	    &group->alone, group->placed.sections, true, what, size));
}

/*
 * Draw each group's next bundle, with a random CUBE-CNTL code in half its
 * records, and issue it to the group's machine alone; then issue the
 * whole machine the bundle that holds every group's in its place, and
 * add the rows it addresses to rows.
 */
static void
issue_group_bundles(group_machines_t *machines, array_gen_rows_t *rows)
{
	cm2_bundle_t whole, alone;
	cm2_array_issued_t issued;
	cm2_error_t error;

	bzero(&whole, sizeof(whole));
	for (uint32_t g = 0; g < machines->groups; g++) {
		group_machine_t *group = &machines->group[g];

		array_gen_bundle(&group->stream, &alone);
		for (uint32_t s = 0; s < group->placed.sections; s++) {
			if ((alone.clocked >> s & 1) != 0)
				draw_cube_code(&alone.section[s].fields);
		}
		place_group_bundle(&whole, &alone, &group->placed);
		(void)cm2_array_issue(group->alone.array, &alone, &issued,
		    &error);
	}
	array_gen_rows_note(rows, &machines->whole.params, &whole);
	(void)cm2_array_issue(machines->whole.array, &whole, &issued, &error);
}

/*
 * Run one trial of a partition: bundles until one stops a group's
 * machine alone or the trial's length, checking after each that the
 * whole machine stopped as the groups' machines did and, while none has
 * stopped, that every group's state matches. Memory is compared on the
 * rows each bundle addressed, and on every row after every
 * WHOLE_MEMORY_EVERY-th bundle, the first included, and the last. A stop
 * ends the trial without a comparison of state: the whole machine
 * discards the stopping bundle in every group, while the groups' machines
 * that did not stop execute theirs.
 */
#define WHOLE_MEMORY_EVERY	4

static bool
run_group_trial(group_machines_t *machines, int bundles, int *bundle,
    char *what, size_t size)
{
	array_gen_rows_t rows = { .count = 0 };

	for (*bundle = 0; *bundle < bundles; (*bundle)++) {
		bool every_row = *bundle % WHOLE_MEMORY_EVERY == 0 ||
		    *bundle == bundles - 1;

		issue_group_bundles(machines, &rows);
		if (group_stops_differ(machines, what, size))
			return (false);
		if (any_group_stopped(machines))
			return (true);
		for (uint32_t g = 0; g < machines->groups; g++) {
			if (group_differs(machines, g, every_row ? NULL : &rows,
			    what, size))
				return (false);
		}
		rows.count = 0;
	}
	return (true);
}

/*
 * The router's invariant R6: a machine whose sections are split
 * into partition groups behaves as one machine per group, in state,
 * errors and stops, over streams of bundles. Each group's machine alone
 * runs a stream of the differential generator for its own shape, whose
 * chip selects name its physical chips, with a random CUBE-CNTL code in
 * half its records and defined Which-Dims values on its chips; the whole
 * machine runs each bundle with the groups' records in their sections,
 * from the same initial states. Every wire between two groups is cut
 * (cube-group-cut), and a group's machine alone lacks the chips beyond
 * the cut, so a group's chips must see the same pins in both.
 *
 * The partitions are two sections of 1,024 processors, each its own
 * group, and the full machine of 65,536 processors in four sections:
 * four groups of one section, each matched by the one-section machine
 * of its chips; two groups of two sections; and a group of one beside a
 * group of three. Half the trials draw legal streams; the others draw
 * values that stop, and a trial ends at the first stop, whose identity
 * must agree. The full machine's trials run under the sets
 * runs_full_machine() names.
 */
static void
test_groups_are_machines(test_context_t *context)
{
	static const struct {
		partition_t	partition;
		int		trials;
	} cases[] = {
		{ { "two groups of 1,024 processors",
		    { 2048, 64, 2, 0, CM2_CHIP_BETA, false }, { 1, 1 } },
		    16 },
		{ { "four groups of one section",
		    { 65536, 64, 4, 0, CM2_CHIP_BOXER, false },
		    { 1, 1, 1, 1 } }, 4 },
		{ { "two groups of two sections",
		    { 65536, 64, 4, 0, CM2_CHIP_BETA, false }, { 2, 2 } },
		    4 },
		{ { "groups of one and three sections",
		    { 65536, 64, 4, 0, CM2_CHIP_BETA, false }, { 1, 3 } },
		    4 },
	};
	enum { BUNDLES = 24 };
	group_machines_t *machines = calloc(1, sizeof(*machines));
	char what[256];

	if (!TEST_REQUIRE(context, machines != NULL, "out of memory"))
		return;
	array_gen_seed(&draws, 13);
	for (size_t p = 0; p < CM2_NITEMS(cases); p++) {
		const partition_t *partition = &cases[p].partition;

		if (partition->whole.processors == CM2_ARRAY_MAX_PROCESSORS &&
		    !runs_full_machine(context))
			continue;
		for (int t = 0; t < cases[p].trials; t++) {
			uint64_t seed = UINT64_C(0x6e60000) +
			    (uint64_t)p * 0x100 +
			    (uint64_t)t * CM2_ARRAY_MAX_SECTIONS;
			int bundle;

			if (!open_group_machines(context, machines, partition))
				break;
			start_group_streams(machines, seed, t % 2 == 0);
			TEST_CHECK(context, run_group_trial(machines, BUNDLES,
			    &bundle, what, sizeof(what)), "%s, trial %d bundle "
			    "%d: %s", partition->name, t, bundle, what);
			close_group_machines(machines);
		}
	}
	free(machines);
}

/*
 * The section suite: a machine of four sections run as one group, each
 * bundle giving all four the record a machine of one section of the
 * same chips runs, against that one-section machine, bit for bit.
 * A section holds at most 16,384 processors, so the largest such pair is
 * a machine of 16,384 processors: four sections of 256 chips against one
 * of 1,024. The wires of pins 8 and 9 join its sections, so cube
 * transfers and NEWS cross every section boundary of the four-section
 * machine while staying inside the one section.
 */
#define PAIR_PROCESSORS		CM2_ARRAY_MAX_SECTION_PROCESSORS
#define PAIR_CHIPS		(PAIR_PROCESSORS / 16)
#define PAIR_SECTIONS		4
#define HALF_CHIPS		512	/* a half of a full section */

_Static_assert(PAIR_CHIPS == 2 * HALF_CHIPS && PAIR_SECTIONS == 4,
    "each half of the one section is two of the four sections");

/*
 * The chip select of the NEWS shift's records: physical chip 4,095, which
 * a machine of 16,384 processors from chip 0 lacks. The suite's random
 * records keep the generator's chip selects, which name a chip or a
 * board of the machine most of the time.
 */
#define NEWS_CHIP_SELECT	0x0fff

#define NO_SECTION	PAIR_SECTIONS	/* a selection of no chip */

/*
 * Where in the four sections the matched selections still in effect in
 * a section's own state came from: the section the selecting record
 * named, for each sense entry's READ, for the READ whose word the
 * read-data register holds, and for the last LOADI, which set COND's
 * source. The record that clocks the section when its count of clocked
 * bundles is c writes entry c mod 3, and the read-data register takes
 * the word of a READ leaving that entry (cm2_array_pipeline_form()).
 * The counts are of the records executed whose selection named a chip
 * or board of the machine.
 */
typedef struct selection_sources {
	uint32_t	entry[3];
	bool		entry_read[3];	/* the entry's record was a READ */
	uint32_t	rdata;
	uint32_t	cond_source;
	uint32_t	matched_reads;
	uint32_t	matched_loadis;
} selection_sources_t;

/*
 * A one-section machine and the four-section machine of the same chips,
 * with the shape of the one, for which the generator draws streams, and
 * the sources of the selections in effect.
 */
typedef struct section_pair {
	array_gen_machine_t	one;
	array_gen_machine_t	four;
	array_gen_shape_t	one_shape;
	selection_sources_t	sources;
} section_pair_t;

/*
 * Open both machines of a pair, of a chip kind, or neither. Every
 * section's read-data register starts as a READ that found the bus
 * undriven leaves it, so that a driven value in the one section can come
 * only from a READ whose selection matched (unmatched_rdata()).
 */
static bool
open_section_pair(test_context_t *context, section_pair_t *pair,
    cm2_chip_kind_t kind)
{
	cm2_array_item_t rdata = {
		.kind = CM2_ARRAY_ITEM_PIPELINE,
		.field = CM2_ARRAY_PIPELINE_RDATA,
		.entry = CM2_ARRAY_PIPELINE_RDATA_ENTRY,
	};
	array_gen_shape_t four_shape;

	pair->one_shape = (array_gen_shape_t){
		.processors = PAIR_PROCESSORS, .memory_bits = 64,
		.sections = 1, .first_chip = 0, .chip_kind = kind,
		.strict = false,
	};
	four_shape = pair->one_shape;
	four_shape.sections = PAIR_SECTIONS;
	if (!open_machine(context, &pair->one, &pair->one_shape))
		return (false);
	if (!open_machine(context, &pair->four, &four_shape)) {
		array_gen_machine_destroy(&pair->one);
		return (false);
	}
	(void)cm2_array_restore(pair->one.array, &rdata,
	    CM2_ARRAY_RDATA_PACK(0xffff, 1), NULL);
	for (rdata.section = 0; rdata.section < PAIR_SECTIONS; rdata.section++)
		(void)cm2_array_restore(pair->four.array, &rdata,
		    CM2_ARRAY_RDATA_PACK(0xffff, 1), NULL);

	bzero(&pair->sources, sizeof(pair->sources));
	for (uint32_t e = 0; e < 3; e++)
		pair->sources.entry[e] = NO_SECTION;
	pair->sources.rdata = NO_SECTION;
	pair->sources.cond_source = NO_SECTION;
	return (true);
}

static void
close_section_pair(section_pair_t *pair)
{
	array_gen_machine_destroy(&pair->one);
	array_gen_machine_destroy(&pair->four);
}

/*
 * Restore an item into both machines of a pair: a chip's item into the
 * same chip of each, a section's item into the one section and into
 * every section of the four.
 */
static void
restore_section_pair_item(void *self, const cm2_array_item_t *item,
    uint64_t value)
{
	section_pair_t *pair = self;
	cm2_array_item_t each = *item;

	(void)cm2_array_restore(pair->one.array, item, value, NULL);
	if ((cm2_array_field_info(item->kind, item->field)->uses &
	    CM2_ARRAY_USES_SECTION) == 0) {
		(void)cm2_array_restore(pair->four.array, item, value, NULL);
		return;
	}
	for (each.section = 0; each.section < PAIR_SECTIONS; each.section++)
		(void)cm2_array_restore(pair->four.array, &each, value, NULL);
}

/*
 * The section of the four whose chips a chip-select value names, as
 * manual 5.8 gives the value: with bit 12 clear, the chip of bits 11:0;
 * with it set, the board of bits 11:5, whose first chip is 32 times its
 * number; NO_SECTION for a chip the machine lacks. The pair's machines
 * start at chip 0, and each of the four sections holds a quarter of
 * the chips.
 */
static uint32_t
selected_section(uint16_t chip_select)
{
	uint32_t chip;

	if ((chip_select & 0x1000) == 0)
		chip = chip_select & 0xfffU;
	else
		chip = (chip_select >> 5 & 0x7fU) * 32;
	if (chip >= PAIR_CHIPS)
		return (NO_SECTION);
	return (chip / (PAIR_CHIPS / PAIR_SECTIONS));
}

/*
 * Note in sources what an executed record selected, the record having
 * clocked the section with clocked bundles before it (selection_sources_t).
 */
static void
note_selection(selection_sources_t *sources,
    const cm2_section_record_t *record, uint64_t clocked)
{
	uint32_t entry = (uint32_t)(clocked % 3);
	uint32_t section = selected_section(record->chip_select);
	bool read = record->fields.cm_op == ARRAY_OP_READ;
	bool loadi = record->fields.cm_op == ARRAY_OP_LOADI;

	if (sources->entry_read[entry])
		sources->rdata = sources->entry[entry];
	sources->entry[entry] = section;
	sources->entry_read[entry] = read;
	if (loadi)
		sources->cond_source = section;
	if (section == NO_SECTION)
		return;
	sources->matched_reads += read ? 1 : 0;
	sources->matched_loadis += loadi ? 1 : 0;
}

/*
 * The one section's count of clocked bundles, every bundle issued so far
 * executed, or UINT64_MAX when it cannot be read.
 */
static uint64_t
one_section_clocked(section_pair_t *pair)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_PIPELINE,
		.field = CM2_ARRAY_PIPELINE_CLOCKED,
		.entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY,
	};
	cm2_array_view_t view;
	uint64_t clocked = UINT64_MAX;

	if (cm2_array_observe(pair->one.array, CM2_ARRAY_NOW, &view,
	    NULL) == CM2_OK)
		(void)cm2_array_read(&view, &item, &clocked, NULL);
	return (clocked);
}

/*
 * Issue one record to both machines of a pair, to the one section and to
 * all four sections of the other machine in one group, and add the row
 * it addresses to rows unless rows is NULL. A record that executes, as
 * the one section's count of clocked bundles shows, has its selection
 * noted in the pair's sources; one that stopped did not execute.
 */
static void
issue_section_pair(section_pair_t *pair, const cm2_section_record_t *record,
    array_gen_rows_t *rows)
{
	uint64_t clocked = one_section_clocked(pair);
	cm2_bundle_t one, four;
	cm2_array_issued_t issued;
	cm2_error_t error;

	bzero(&one, sizeof(one));
	one.clocked = 0x1;
	one.section[0] = *record;
	cm2_bundle_set_one_group(&one);
	if (rows != NULL)
		array_gen_rows_note(rows, &pair->one.params, &one);
	(void)cm2_array_issue(pair->one.array, &one, &issued, &error);

	bzero(&four, sizeof(four));
	four.clocked = (uint8_t)((1U << PAIR_SECTIONS) - 1);
	for (uint32_t s = 0; s < PAIR_SECTIONS; s++)
		four.section[s] = *record;
	cm2_bundle_set_one_group(&four);
	(void)cm2_array_issue(pair->four.array, &four, &issued, &error);

	if (one_section_clocked(pair) == clocked + 1)
		note_selection(&pair->sources, record, clocked);
}

/*
 * The line fields of a sense-pipeline entry: the global, error and late
 * global lines, a bit each for each half of a full section. A section of
 * 256 chips has one line of each kind, in bit 0.
 */
#define OUTPUT_LINES	CM2_ARRAY_OUTPUTS_PACK(3, 3, 0, 0, 0, 3)

/*
 * What a matched selection changes between the four sections and the
 * one. The suite's records keep the generator's chip selects, so a READ,
 * a LOADI or a status read may name a chip or a board of the machine:
 * the one section holds it, and of the four exactly one does while the
 * other three select nothing. The chips, boards and routers execute
 * alike in both machines, so their state must agree whatever the
 * selection, a status read's chip-select bit among it. A selection
 * reaches a section's own state in two items: a READ's word and whether
 * anything drove the bus, in the sense pipeline's entries and then its
 * read-data register, and COND's source field after a LOADI. Where the
 * one section holds the value a matched selection leaves in such an
 * item, the section of the four that the selecting record named
 * (selection_sources_t) holds it, and the other three hold what a
 * selection of nothing leaves, which the three functions below derive
 * from the one section's value: an undriven bus, read as 0xFFFF, and
 * the unmatched COND source. The inference records differ in one entry:
 * the other three sections record chip-select-unmatched wherever the
 * one section records chip-select-decode.
 */

/* COND's source where the LOADI that loaded it selected nothing. */
static uint64_t
unmatched_cond_source(uint64_t one)
{
	switch (one) {
	case CM2_ARRAY_COND_LOADI_SELECTED:
		return (CM2_ARRAY_COND_LOADI_UNMATCHED);
	case CM2_ARRAY_COND_LOADI_SELECTED_SAME_WORD:
		return (CM2_ARRAY_COND_LOADI_UNMATCHED_SAME_WORD);
	default:
		return (one);
	}
}

/*
 * The read-data register where the READ that loaded it found the bus
 * undriven. Every pair starts with the register so (open_section_pair()),
 * so a driven value can only come from a READ whose selection matched.
 */
static uint64_t
unmatched_rdata(uint64_t one)
{
	if ((one >> 16 & 1) != 0)
		return (one);
	return (CM2_ARRAY_RDATA_PACK(0xffff, 1));
}

/* A sense entry where its READ, if it was one, found the bus undriven. */
static uint64_t
unmatched_outputs(uint64_t one)
{
	if (CM2_ARRAY_OUTPUTS_READ(one) != CM2_ARRAY_READ_DRIVEN)
		return (one);
	return (CM2_ARRAY_OUTPUTS_PACK(CM2_ARRAY_OUTPUTS_GLOBAL(one),
	    CM2_ARRAY_OUTPUTS_ERROR(one), CM2_ARRAY_OUTPUTS_GLOBAL_CYCLE(one),
	    CM2_ARRAY_READ_UNDRIVEN, 0xffff,
	    CM2_ARRAY_OUTPUTS_LATE_GLOBAL(one)));
}

/*
 * Whether the four sections' values of an item disagree with the one
 * section's value one. unmatched is what the item holds where the
 * selection that set it named nothing, and selected the section of the
 * four that the selection named, or NO_SECTION. With no matched
 * selection in effect, one equals unmatched and all four hold it; with
 * one, the selected section holds one and the other three unmatched.
 */
static bool
selected_values_differ(uint64_t one, uint64_t unmatched, uint32_t selected,
    const uint64_t four[PAIR_SECTIONS])
{
	for (uint32_t s = 0; s < PAIR_SECTIONS; s++) {
		uint64_t want = s == selected ? one : unmatched;

		if (four[s] != want)
			return (true);
	}
	return (false);
}

/*
 * Whether a sense entry of the four sections disagrees with the one's.
 * Half h of the one section holds chips 512h to 512h + 511, the chips of
 * sections 2h and 2h + 1, so its line h is the OR of those two sections'
 * lines; the rest of the entry, the global cycle flag and the read, is
 * as selected_values_differ() relates it, selected being the section
 * the entry's READ named.
 */
static bool
sense_entry_differs(uint64_t one, uint32_t selected,
    const uint64_t four[PAIR_SECTIONS])
{
	uint64_t lines = 0, rest[PAIR_SECTIONS];

	for (uint32_t h = 0; h < 2; h++)
		lines |= ((four[2 * h] | four[2 * h + 1]) & OUTPUT_LINES) << h;
	if (lines != (one & OUTPUT_LINES))
		return (true);
	for (uint32_t s = 0; s < PAIR_SECTIONS; s++)
		rest[s] = four[s] & ~OUTPUT_LINES;
	return (selected_values_differ(one & ~OUTPUT_LINES,
	    unmatched_outputs(one) & ~OUTPUT_LINES, selected, rest));
}

/*
 * Whether the four sections' written bits of an item disagree with the
 * one section's bit one. A step sets a section's bit only when its loads
 * reach every element of the item in the section, and a load's extent
 * can depend on each chip's state (a flag write keeps the flag where
 * COND is 0), so a step can complete one of the four sections while the
 * one section stays incomplete; but a step that completes the one
 * section completes each of the four, so the bit the one section holds
 * each of the four holds too.
 */
static bool
written_bits_differ(uint64_t one, const uint64_t four[PAIR_SECTIONS])
{
	if (one == 0)
		return (false);
	for (uint32_t s = 0; s < PAIR_SECTIONS; s++) {
		if (four[s] == 0)
			return (true);
	}
	return (false);
}

/*
 * What the suite saw: per item, how many comparisons found a matched
 * selection in effect; how many executed READs and LOADIs selected a
 * chip or board of the machine; and how many bundles ran.
 */
typedef struct selection_seen {
	uint32_t	cond_source;
	uint32_t	sense_entry;
	uint32_t	rdata;
	uint32_t	matched_reads;
	uint32_t	matched_loadis;
	uint32_t	bundles;
} selection_seen_t;

/*
 * What a selection makes of an item between the four sections and the
 * one: the value the item holds where its selection named nothing; the
 * section of the four the selection named, or NO_SECTION; whether that
 * selection was a READ that named a chip or board of the machine; and
 * the count in selection_seen_t that a matched selection in effect adds
 * to, NULL for an item no selection reaches.
 */
typedef struct item_selection {
	uint64_t	 unmatched;
	uint32_t	 selected;
	bool		 matched_read;
	uint32_t	*matched_count;
} item_selection_t;

/*
 * The selection relation of an item whose value in the one section is
 * one: a sense entry's from the READ that wrote the entry, the
 * read-data register's from the READ whose word it took, COND's source
 * from the last LOADI, each as sources records them; any other item no
 * selection reaches, so its unmatched value is one itself.
 */
static item_selection_t
item_selection(const cm2_array_item_t *item, uint64_t one,
    const selection_sources_t *sources, selection_seen_t *seen)
{
	item_selection_t selection = {
		.unmatched = one, .selected = NO_SECTION,
		.matched_read = false, .matched_count = NULL,
	};

	if (item->kind == CM2_ARRAY_ITEM_PIPELINE &&
	    item->entry < CM2_ARRAY_PIPELINE_RDATA_ENTRY) {
		selection.unmatched = unmatched_outputs(one);
		selection.selected = sources->entry[item->entry];
		selection.matched_read = selection.selected != NO_SECTION &&
		    sources->entry_read[item->entry];
		selection.matched_count = &seen->sense_entry;
	} else if (item->kind == CM2_ARRAY_ITEM_PIPELINE &&
	    item->entry == CM2_ARRAY_PIPELINE_RDATA_ENTRY) {
		selection.unmatched = unmatched_rdata(one);
		selection.selected = sources->rdata;
		selection.matched_read = selection.selected != NO_SECTION;
		selection.matched_count = &seen->rdata;
	} else if (item->kind == CM2_ARRAY_ITEM_SECTION &&
	    item->field == CM2_ARRAY_SECTION_COND_SOURCE) {
		selection.unmatched = unmatched_cond_source(one);
		selection.selected = sources->cond_source;
		selection.matched_count = &seen->cond_source;
	}
	return (selection);
}

/*
 * Read an item in the one section and in each of the four; false,
 * described, when the four disagree with the one as the item's relation
 * says: sense entries by sense_entry_differs(), written bits by
 * written_bits_differ(), COND's source and the read-data register by
 * selected_values_differ() with their unmatched values and the sections
 * sources names (item_selection()), every other item alike in all four;
 * and false when a sense entry or the read-data register of the one
 * section holds no driven word where its READ's selection matched. A
 * matched selection in effect counts in seen.
 */
static bool
pair_item_agrees(const cm2_array_view_t *one_view,
    const cm2_array_view_t *four_view, cm2_array_item_t item,
    const selection_sources_t *sources, selection_seen_t *seen, char *what,
    size_t size)
{
	uint64_t one = UINT64_MAX, four[PAIR_SECTIONS];
	bool sense_entry = item.kind == CM2_ARRAY_ITEM_PIPELINE &&
	    item.entry < CM2_ARRAY_PIPELINE_RDATA_ENTRY;
	item_selection_t selection;
	bool differs;

	item.section = 0;
	(void)cm2_array_read_observation(one_view, &item, &one, NULL);
	for (uint32_t s = 0; s < PAIR_SECTIONS; s++) {
		four[s] = UINT64_MAX;
		item.section = s;
		(void)cm2_array_read_observation(four_view, &item, &four[s],
		    NULL);
	}
	selection = item_selection(&item, one, sources, seen);

	/*
	 * A READ whose chip select names a chip or board of the machine
	 * (manual 5.8) finds the bus driven by what it names. The unmatched
	 * value equals the one section's exactly where that value holds no
	 * driven word, and the selected section holding it would pass the
	 * relation below.
	 */
	if (selection.matched_read && selection.unmatched == one) {
		(void)snprintf(what, size, "%s %s entry %u: 0x%llx in the one "
		    "section holds no driven word, but its READ selected "
		    "section %u", cm2_array_item_kind_name(item.kind),
		    cm2_array_field_info(item.kind, item.field)->name,
		    item.entry, (unsigned long long)one, selection.selected);
		return (false);
	}

	if (sense_entry)
		differs = sense_entry_differs(one, selection.selected, four);
	else if (item.kind == CM2_ARRAY_ITEM_WRITTEN)
		differs = written_bits_differ(one, four);
	else
		differs = selected_values_differ(one, selection.unmatched,
		    selection.selected, four);
	if (!differs) {
		if (selection.matched_count != NULL &&
		    selection.unmatched != one)
			(*selection.matched_count)++;
		return (true);
	}
	(void)snprintf(what, size, "%s %s row %u entry %u: 0x%llx in the one "
	    "section; 0x%llx 0x%llx 0x%llx 0x%llx in the four, section %u "
	    "selected", cm2_array_item_kind_name(item.kind),
	    cm2_array_field_info(item.kind, item.field)->name, item.row,
	    item.entry, (unsigned long long)one, (unsigned long long)four[0],
	    (unsigned long long)four[1], (unsigned long long)four[2],
	    (unsigned long long)four[3], selection.selected);
	return (false);
}

/*
 * Whether the four sections' own state disagrees with the one section's,
 * item by item as pair_item_agrees() relates them: every latch and
 * source field, every written bit, and every entry of the sense
 * pipeline.
 */
static bool
pair_sections_differ(section_pair_t *pair, selection_seen_t *seen,
    char *what, size_t size)
{
	uint32_t rows = pair->one.params.memory_bits;
	cm2_array_view_t one_view, four_view;
	cm2_array_item_t item;

	if (!observe_both(&pair->four, &four_view, &pair->one, &one_view,
	    what, size))
		return (true);
	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_SECTION;
	for (item.field = 0; item.field < CM2_ARRAY_SECTION_FIELD_COUNT;
	    item.field++) {
		if (!pair_item_agrees(&one_view, &four_view, item,
		    &pair->sources, seen, what, size))
			return (true);
	}
	item.kind = CM2_ARRAY_ITEM_WRITTEN;
	for (item.field = 0; item.field < CM2_ARRAY_WRITTEN_COUNT;
	    item.field++) {
		uint32_t item_rows = item.field == CM2_ARRAY_WRITTEN_MEMORY ?
		    rows : 1;

		for (item.row = 0; item.row < item_rows; item.row++) {
			if (!pair_item_agrees(&one_view, &four_view, item,
			    &pair->sources, seen, what, size))
				return (true);
		}
	}
	item.row = 0;
	item.kind = CM2_ARRAY_ITEM_PIPELINE;
	for (item.entry = 0; item.entry <= CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
	    item.entry++) {
		item.field = pipeline_field(item.entry);
		if (!pair_item_agrees(&one_view, &four_view, item,
		    &pair->sources, seen, what, size))
			return (true);
	}
	return (false);
}

/*
 * Whether the two machines of a pair differ: in any chip's state or its
 * router's, comparing memory as placed_chips_differ() says; in the
 * sections' own state as pair_sections_differ() relates them; in their
 * run states and stop records; or in their inference records, where the
 * four sections first record chip-select-unmatched at the first cycle at
 * which the one section records it or chip-select-decode.
 */
static bool
section_pair_differs(section_pair_t *pair, const array_gen_rows_t *rows,
    selection_seen_t *seen, char *what, size_t size)
{
	const placement_t same_chips = {
		.first_chip = 0, .first_section = 0,
		.chips = PAIR_CHIPS, .sections = 1,
	};
	cm2_inference_record_t one_record, four_record;
	cm2_array_stop_info_t one_stop, four_stop;
	uint64_t decoded;

	if (placed_chips_differ(&pair->four, &pair->one, &same_chips, rows,
	    what, size))
		return (true);
	if (pair_sections_differ(pair, seen, what, size))
		return (true);

	one_stop = stop_info(&pair->one);
	four_stop = stop_info(&pair->four);
	if (cm2_array_run_state(pair->one.array) !=
	    cm2_array_run_state(pair->four.array) ||
	    !testrun_stops_equal(&one_stop, &four_stop)) {
		(void)snprintf(what, size, "the one section stopped with %s at "
		    "chip %u, the four sections with %s at chip %u",
		    one_stop.reason, one_stop.chip, four_stop.reason,
		    four_stop.chip);
		return (true);
	}
	/* A failed observe fails its array, whose record cannot be read. */
	if (cm2_array_run_state(pair->one.array) == CM2_ARRAY_FAILED) {
		(void)snprintf(what, size, "both arrays failed, so their "
		    "records cannot be compared");
		return (true);
	}
	cm2_array_inferences(pair->one.array, &one_record);
	cm2_array_inferences(pair->four.array, &four_record);
	decoded = one_record.first_cycle[CM2_INFERENCE_CHIP_SELECT_DECODE];
	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		uint64_t want = one_record.first_cycle[i];
		uint64_t four_first = four_record.first_cycle[i];

		if (i == CM2_INFERENCE_CHIP_SELECT_UNMATCHED && decoded < want)
			want = decoded;
		if (four_first == want)
			continue;
		(void)snprintf(what, size, "inference %s first exercised at "
		    "cycle %lld in the four sections, expected %lld from the "
		    "one", cm2_inference_info((cm2_inference_t)i)->name,
		    four_first == CM2_INFERENCE_NOT_EXERCISED ? -1LL :
		    (long long)four_first,
		    want == CM2_INFERENCE_NOT_EXERCISED ? -1LL :
		    (long long)want);
		return (true);
	}
	return (false);
}

/*
 * The NEWS ring: chip position k of a machine of 2^d chips from chip 0
 * is the chip whose physical address is k's Gray code, so that
 * neighbouring positions differ in one address bit and are joined by one
 * cube wire, as the 1991 NEWS microcode lays out an axis [ARC61 tape 2,
 * paris/hardware/news-scan/f6100/news-uc.lisp]. The Gray code of a
 * length that is a power of two also joins the last position to the
 * first, which closes the ring; the closing is this test's choice. A
 * position's parity is its address's, so the even and odd cube groups
 * alternate along the ring.
 */
static uint32_t
ring_address(uint32_t position)
{
	return (position ^ position >> 1);
}

static uint32_t
ring_position(uint32_t address)
{
	uint32_t position = 0;

	for (; address != 0; address >>= 1)
		position ^= address;
	return (position);
}

/* The pin of the wire from ring position k to the next. */
static uint8_t
ring_wire(uint32_t position, uint32_t chips)
{
	uint32_t next = (position + 1) % chips;

	return ((uint8_t)__builtin_ctz(ring_address(position) ^
	    ring_address(next)));
}

/*
 * Prepare a machine of chips chips for a NEWS shift along the ring,
 * through a restore: random R and Cube-In on every chip, Cube-Sel-XOR 0,
 * WDS the wire to the chip's successor and WDR the wire from its
 * predecessor.
 */
static void
prepare_news_ring(void (*restore)(void *self, const cm2_array_item_t *item,
    uint64_t value), void *self, uint32_t chips)
{
	for (uint32_t chip = 0; chip < chips; chip++) {
		uint32_t position = ring_position(chip);
		cm2_array_item_t item = { .chip = chip };

		item.kind = CM2_ARRAY_ITEM_PLANE;
		item.field = CM2_ARRAY_PLANE_R;
		restore(self, &item, (uint16_t)array_gen_next(&draws));
		item.field = CM2_ARRAY_PLANE_CUBE_IN;
		restore(self, &item, (uint16_t)array_gen_next(&draws));
		item.kind = CM2_ARRAY_ITEM_CHIP;
		item.field = CM2_ARRAY_CHIP_CUBE_SEL_XOR;
		restore(self, &item, 0);
		item.field = CM2_ARRAY_CHIP_WDS;
		restore(self, &item, ring_wire(position, chips));
		item.field = CM2_ARRAY_CHIP_WDR;
		restore(self, &item, ring_wire((position + chips - 1) % chips,
		    chips));
	}
}

/*
 * The records of a NEWS shift along the ring, as the NEWS loop moves a
 * bit [BETA p. 25]: for each processor p, a STORE that loads Cube-Sel
 * with p and, in the same cycle (inference cube-transfer-post-load),
 * sends R[p] from the even chips into Cube-In[p] of the odd ones (code
 * 2), then the same from the odd chips into the even ones (code 3). The
 * STOREs write no memory and no flag. They carry NEWS_CHIP_SELECT,
 * which names no chip of the section suite's machines but chip 4,095 of
 * the full machine; a STORE reads no selection, so it matters on neither.
 * Each chip's Cube-In then holds its predecessor's R. Returns the number
 * of records, NEWS_RECORDS.
 */
#define NEWS_RECORDS	32

static uint32_t
news_shift_records(cm2_section_record_t *records)
{
	uint32_t count = 0;

	for (uint8_t code = 2; code <= 3; code++) {
		for (uint16_t p = 0; p < 16; p++) {
			cm2_section_record_t *record = &records[count++];

			bzero(record, sizeof(*record));
			record->fields.cm_op = ARRAY_OP_STORE;
			record->fields.instr = instr_put(instr_put(0,
			    INSTR_STORE_CUBE, p), INSTR_STORE_FLAGW, 7);
			record->fields.cube_cntl = code;
			record->chip_select = NEWS_CHIP_SELECT;
		}
	}
	return (count);
}

/*
 * Check a NEWS shift on a machine of chips chips from chip 0 whose
 * sections were in the given groups: every chip's Cube-In holds its ring
 * predecessor's R, or 0 where the predecessor lies in another group and
 * the wire between them is cut, and cube-group-cut was recorded exactly
 * when some wire was. No stop.
 */
static void
check_news_shift(test_context_t *context, array_gen_machine_t *machine,
    uint32_t chips, const uint8_t *group, const char *label)
{
	uint32_t section_chips = chips / machine->params.sections;
	bool cut_seen = false;

	TEST_CHECK(context, strcmp(stop_reason(machine), "none") == 0,
	    "%s: the NEWS shift stopped with %s", label,
	    stop_reason(machine));
	for (uint32_t chip = 0; chip < chips; chip++) {
		uint32_t position = ring_position(chip);
		uint32_t predecessor = ring_address((position + chips - 1) %
		    chips);
		bool cut = group[chip / section_chips] !=
		    group[predecessor / section_chips];
		uint64_t want = cut ? 0 : read_chip(machine,
		    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_R, predecessor);
		uint64_t got = read_chip(machine, CM2_ARRAY_ITEM_PLANE,
		    CM2_ARRAY_PLANE_CUBE_IN, chip);

		cut_seen |= cut;
		if (got != want) {
			TEST_CHECK(context, got == want, "%s: chip %u Cube-In "
			    "0x%04llx, expected 0x%04llx from chip %u%s",
			    label, chip, (unsigned long long)got,
			    (unsigned long long)want, predecessor,
			    cut ? " across a cut wire" : "");
			break;
		}
	}
	TEST_CHECK(context, array_gen_exercised(machine,
	    CM2_INFERENCE_CUBE_GROUP_CUT, NULL) == cut_seen,
	    "%s: cube-group-cut %srecorded", label, cut_seen ? "not " : "");
}

/*
 * Run one trial of the differential generator's stream on the pair, with
 * a random CUBE-CNTL code in half the records and the generator's chip
 * selects, until a stop or the trial's length, comparing the machines
 * after every bundle, memory on the row it addressed, and at the end on
 * every row, and counting in seen the bundles issued and the matched
 * selections the comparisons found. Returns false, with the difference described and
 * *bundle naming the bundle, at the first comparison that finds the
 * machines differ.
 */
static bool
run_section_pair_trial(section_pair_t *pair, array_gen_stream_t *stream,
    int bundles, int *bundle, selection_seen_t *seen, char *what,
    size_t size)
{
	array_gen_rows_t rows = { .count = 0 };

	for (*bundle = 0; *bundle < bundles; (*bundle)++) {
		cm2_bundle_t drawn;
		cm2_section_record_t *record = &drawn.section[0];

		array_gen_bundle(stream, &drawn);
		draw_cube_code(&record->fields);
		issue_section_pair(pair, record, &rows);
		seen->bundles++;
		if (section_pair_differs(pair, &rows, seen, what, size))
			return (false);
		rows.count = 0;
		if (cm2_array_run_state(pair->one.array) == CM2_ARRAY_STOPPED)
			break;
	}
	return (!section_pair_differs(pair, NULL, seen, what, size));
}

/*
 * Random streams on the pair, legal and not, on Beta and Boxer chips,
 * with defined Which-Dims values on every chip, in half the trials those
 * of the NEWS ring, each trial ending at its first stop; then a NEWS
 * shift along the ring, after which the machines must still agree and
 * both hold the shift. The streams keep the generator's chip selects,
 * so their READs, LOADIs and status reads select chips and boards that
 * lie in one of the four sections, and the comparisons must find a
 * matched selection in effect in every item a selection reaches.
 */
static void
test_sections_against_one_section(test_context_t *context)
{
	static const uint8_t one_group[CM2_ARRAY_MAX_SECTIONS] = { 0 };
	/*
	 * The trials' streams are seeded, so they issue the same bundles
	 * under every fast-path set: 667 of their 768 before stops end
	 * them, 37 READs and 49 LOADIs among them selecting a chip or
	 * board. The floors, about half of the bundles and of the READs,
	 * catch streams that stop early or select nothing.
	 */
	enum {
		TRIALS = 16, BUNDLES = 48, MIN_BUNDLES = 300, MIN_MATCHED = 20
	};
	cm2_section_record_t news[NEWS_RECORDS];
	section_pair_t *pair = calloc(1, sizeof(*pair));
	selection_seen_t seen = { 0 };
	uint32_t news_records;
	char what[256];

	if (!TEST_REQUIRE(context, pair != NULL, "out of memory"))
		return;
	array_gen_seed(&draws, 14);
	for (int t = 0; t < TRIALS; t++) {
		bool legal = t % 2 == 0;
		bool news_ring = t / 2 % 2 == 1;
		cm2_chip_kind_t kind = t / 4 % 2 == 0 ? CM2_CHIP_BETA :
		    CM2_CHIP_BOXER;
		array_gen_stream_t stream;
		int bundle;

		if (!open_section_pair(context, pair, kind))
			break;
		array_gen_stream_init(&stream, &pair->one_shape,
		    UINT64_C(0x5ec0000) + (uint64_t)t, legal);
		array_gen_initial_state(&stream, restore_section_pair_item,
		    pair);
		if (news_ring)
			prepare_news_ring(restore_section_pair_item, pair,
			    PAIR_CHIPS);
		else
			draw_which_dims(restore_section_pair_item, pair,
			    PAIR_CHIPS);
		TEST_CHECK(context, run_section_pair_trial(pair, &stream,
		    BUNDLES, &bundle, &seen, what, sizeof(what)), "trial %d "
		    "bundle %d: %s", t, bundle, what);
		seen.matched_reads += pair->sources.matched_reads;
		seen.matched_loadis += pair->sources.matched_loadis;
		close_section_pair(pair);
	}
	TEST_CHECK(context, seen.bundles >= MIN_BUNDLES &&
	    seen.matched_reads >= MIN_MATCHED &&
	    seen.matched_loadis >= MIN_MATCHED && seen.cond_source > 0 &&
	    seen.sense_entry > 0 && seen.rdata > 0, "%u bundles; %u READs "
	    "and %u LOADIs selected a chip or board; matched selections in "
	    "effect: COND source %u, sense entries %u, read-data register %u",
	    seen.bundles, seen.matched_reads, seen.matched_loadis,
	    seen.cond_source, seen.sense_entry, seen.rdata);

	if (open_section_pair(context, pair, CM2_CHIP_BETA)) {
		prepare_news_ring(restore_section_pair_item, pair, PAIR_CHIPS);
		news_records = news_shift_records(news);
		for (uint32_t i = 0; i < news_records; i++)
			issue_section_pair(pair, &news[i], NULL);
		TEST_CHECK(context, !section_pair_differs(pair, NULL, &seen,
		    what, sizeof(what)), "the NEWS shift: %s", what);
		check_news_shift(context, &pair->one, PAIR_CHIPS, one_group,
		    "the NEWS shift on one section");
		check_news_shift(context, &pair->four, PAIR_CHIPS, one_group,
		    "the NEWS shift on four sections");
		close_section_pair(pair);
	}
	free(pair);
}

/*
 * A NEWS shift along a ring through all 4,096 chips of the full machine,
 * 65,536 processors in four sections. In one group every chip receives
 * its predecessor's R, across the wires of pins 10 and 11 that join the
 * sections. Split into groups, the wires between groups are cut: a pin
 * on a cut wire carries only the latching chip's own drive, so a chip
 * whose predecessor lies in another group receives 0, since the code
 * under which it latches does not send from its cube group, and the
 * machine records cube-group-cut.
 */
static void
test_news_on_full_machine(test_context_t *context)
{
	static const array_gen_shape_t full = {
		65536, 64, 4, 0, CM2_CHIP_BETA, false,
	};
	static const struct {
		const char	*name;
		uint8_t		 group[CM2_ARRAY_MAX_SECTIONS];
	} partitions[] = {
		{ "the full machine in one group", { 0, 0, 0, 0 } },
		{ "the full machine in two groups", { 0, 0, 2, 2 } },
		{ "the full machine in four groups", { 0, 1, 2, 3 } },
	};
	enum { CHIPS = 65536 / 16 };
	cm2_section_record_t news[NEWS_RECORDS];
	uint32_t news_records = news_shift_records(news);

	array_gen_seed(&draws, 15);
	for (size_t p = 0; p < CM2_NITEMS(partitions); p++) {
		array_gen_machine_t machine;
		placed_restore_t to = {
			.machine = &machine,
			.placement = { .chips = CHIPS, .sections = 4 },
		};
		cm2_array_issued_t issued;
		cm2_error_t error;

		if (!open_machine(context, &machine, &full))
			return;
		prepare_news_ring(restore_placed_item, &to, CHIPS);
		for (uint32_t i = 0; i < news_records; i++) {
			cm2_bundle_t bundle;

			bzero(&bundle, sizeof(bundle));
			bundle.clocked = 0xf;
			bcopy(partitions[p].group, bundle.group,
			    sizeof(bundle.group));
			for (uint32_t s = 0; s < full.sections; s++)
				bundle.section[s] = news[i];
			TEST_CHECK_STATUS(context, cm2_array_issue(
			    machine.array, &bundle, &issued, &error), CM2_OK,
			    &error);
		}
		check_news_shift(context, &machine, CHIPS, partitions[p].group,
		    partitions[p].name);
		array_gen_machine_destroy(&machine);
	}
}

/* One cycle with a cube code in the one section of a 2-chip machine. */
static cm2_bundle_t
cube_bundle(uint8_t op, uint16_t instr, uint8_t code, uint32_t maddr)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = 1;
	bundle.section[0].fields.cm_op = op;
	bundle.section[0].fields.instr = instr;
	bundle.section[0].fields.cube_cntl = code;
	bundle.section[0].fields.maddr = maddr;
	cm2_bundle_set_one_group(&bundle);
	return (bundle);
}

/*
 * A transfer sees the values its own cycle loads (inference
 * cube-transfer-post-load, design-router.md 6.2), on a 2-chip machine
 * under code 2, chip 0 sending on pin 0 and chip 1 latching from it:
 * a STORE that loads cube-select 5 sends R[5] into cube-in 5; a LOADB
 * that loads R sends the loaded bit; WDR 30 in a STORE takes the edge
 * latch the STORE loads from its EDGE field.
 */
static void
test_post_load(test_context_t *context)
{
	static const array_gen_shape_t two = {
		32, 64, 1, 0, CM2_CHIP_BETA, false,
	};
	array_gen_machine_t machine;
	cm2_array_issued_t issued;
	cm2_bundle_t bundle;
	cm2_error_t error;

	/* STORE CUBE 5: both chips' cube-select become 5. */
	if (!open_machine(context, &machine, &two))
		return;
	restore(&machine, CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_R, 0, 0x0020);
	restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_CUBE_SELECT, 0,
	    3);
	restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0, 0);
	restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDR, 1, 0);
	bundle = cube_bundle(ARRAY_OP_STORE, instr_put(0, INSTR_STORE_CUBE,
	    5), 2, 0);
	TEST_CHECK_STATUS(context, cm2_array_issue(machine.array, &bundle,
	    &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, read_chip(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_CUBE_IN, 1) == 0x0020, "STORE CUBE 5: cube-in "
	    "0x%04llx, expected 0x0020", (unsigned long long)read_chip(
	    &machine, CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_CUBE_IN, 1));
	TEST_CHECK(context, array_gen_exercised(&machine,
	    CM2_INFERENCE_CUBE_TRANSFER_POST_LOAD, NULL),
	    "cube-transfer-post-load not recorded");
	array_gen_machine_destroy(&machine);

	/* LOADB loads R from row 3, 0x0010; cube-select 4 sends bit 4. */
	if (!open_machine(context, &machine, &two))
		return;
	{
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_MEMORY,
			.field = CM2_ARRAY_MEMORY_DATA, .chip = 0, .row = 3,
		};

		(void)cm2_array_restore(machine.array, &item, 0x0010, NULL);
		item.field = CM2_ARRAY_MEMORY_CHECK;
		(void)cm2_array_restore(machine.array, &item,
		    ecc_check_bits(0x0010), NULL);
	}
	restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_CUBE_SELECT, 0,
	    4);
	restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_CUBE_SELECT, 1,
	    4);
	restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0, 0);
	restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDR, 1, 0);
	bundle = cube_bundle(ARRAY_OP_LOADB, 0, 2, 3);
	TEST_CHECK_STATUS(context, cm2_array_issue(machine.array, &bundle,
	    &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, read_chip(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_CUBE_IN, 1) == 0x0010, "LOADB: cube-in 0x%04llx, "
	    "expected 0x0010", (unsigned long long)read_chip(&machine,
	    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_CUBE_IN, 1));
	array_gen_machine_destroy(&machine);

	/* WDR 30 in a STORE with EDGE 1: cube-in 2 takes the edge. */
	if (!open_machine(context, &machine, &two))
		return;
	restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0, 31);
	restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDR, 1, 30);
	restore(&machine, CM2_ARRAY_ITEM_SECTION, CM2_ARRAY_SECTION_EDGE, 0,
	    0);
	bundle = cube_bundle(ARRAY_OP_STORE, instr_put(instr_put(0,
	    INSTR_STORE_CUBE, 2), INSTR_STORE_EDGE, 1), 2, 0);
	TEST_CHECK_STATUS(context, cm2_array_issue(machine.array, &bundle,
	    &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, read_chip(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_CUBE_IN, 1) == 0x0004, "STORE EDGE: cube-in "
	    "0x%04llx, expected 0x0004", (unsigned long long)read_chip(
	    &machine, CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_CUBE_IN, 1));
	array_gen_machine_destroy(&machine);
}

/*
 * The latch-only and send-only codes on one section: a send-only code
 * with nothing latching drives nothing, so even a reserved WDS raises
 * nothing; code 7 latches every chip, with nothing driving, so every
 * pin reads 0 (inference cube-pin-undriven).
 */
static void
test_undriven(test_context_t *context)
{
	static const array_gen_shape_t two = {
		32, 64, 1, 0, CM2_CHIP_BETA, false,
	};
	array_gen_machine_t machine;
	cm2_array_issued_t issued;
	cm2_bundle_t bundle;
	cm2_error_t error;

	if (!open_machine(context, &machine, &two))
		return;
	restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 0, 12);
	bundle = cube_bundle(ARRAY_OP_NOP, 0, 1, 0);
	TEST_CHECK_STATUS(context, cm2_array_issue(machine.array, &bundle,
	    &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, strcmp(stop_reason(&machine), "none") == 0,
	    "a send-only code with a reserved WDS stopped with %s",
	    stop_reason(&machine));
	array_gen_machine_destroy(&machine);

	if (!open_machine(context, &machine, &two))
		return;
	restore(&machine, CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_CUBE_IN, 0,
	    0xffff);
	restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDR, 0, 18);
	bundle = cube_bundle(ARRAY_OP_NOP, 0, 7, 0);
	TEST_CHECK_STATUS(context, cm2_array_issue(machine.array, &bundle,
	    &issued, &error), CM2_OK, &error);
	TEST_CHECK(context, read_chip(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_CUBE_IN, 0) == 0, "code 7 with nothing driving "
	    "left cube-in 0x%04llx", (unsigned long long)read_chip(&machine,
	    CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_CUBE_IN, 0));
	TEST_CHECK(context, array_gen_exercised(&machine,
	    CM2_INFERENCE_CUBE_PIN_UNDRIVEN, NULL) &&
	    array_gen_exercised(&machine, CM2_INFERENCE_CUBE_CNTL_PINS, NULL),
	    "cube-pin-undriven or cube-cntl-pins not recorded");
	array_gen_machine_destroy(&machine);
}

/*
 * The partition groups of a bundle (design-router.md 6.1): issue refuses
 * groups that are not canonical, a section named by an unclocked or a
 * higher section, a clocked section in a group whose leader is not its
 * own, or an unclocked section with a nonzero group; it accepts the
 * canonical groups. A wire from a chip of one group to a chip of another
 * is cut: on a machine of two sections in two groups, chip 0 of section
 * 0 latching wire 6, whose far chip is chip 64 of section 1, records
 * cube-group-cut and loads 0; with one group the same wire carries chip
 * 64's drive.
 */
static void
test_groups_canonical_and_cut(test_context_t *context)
{
	static const array_gen_shape_t four = {
		4096, 64, 4, 0, CM2_CHIP_BETA, false,
	};
	static const array_gen_shape_t two = {
		2048, 64, 2, 0, CM2_CHIP_BETA, false,
	};
	static const struct {
		uint8_t	clocked;
		uint8_t	group[CM2_ARRAY_MAX_SECTIONS];
		bool	canonical;
	} cases[] = {
		{ 0x3, { 1, 1, 0, 0 }, false },	/* leader above its member */
		{ 0x2, { 0, 0, 0, 0 }, false },	/* leader not clocked */
		{ 0x1, { 0, 2, 0, 0 }, false },	/* unclocked, nonzero */
		{ 0x7, { 0, 0, 1, 0 }, false },	/* leader not its own */
		{ 0x7, { 0, 1, 1, 0 }, true },
		{ 0xf, { 0, 1, 0, 1 }, true },
		{ 0xa, { 0, 1, 0, 1 }, true },
	};
	array_gen_machine_t machine;
	cm2_array_issued_t issued;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_bundle_t bundle;

		if (!open_machine(context, &machine, &four))
			return;
		bzero(&bundle, sizeof(bundle));
		bundle.clocked = cases[i].clocked;
		bcopy(cases[i].group, bundle.group, sizeof(bundle.group));
		TEST_CHECK_STATUS(context, cm2_array_issue(machine.array,
		    &bundle, &issued, &error), cases[i].canonical ? CM2_OK :
		    CM2_ERR_INVALID, &error);
		array_gen_machine_destroy(&machine);
	}

	for (int split = 0; split < 2; split++) {
		cm2_bundle_t bundle;
		uint64_t cube_in;

		if (!open_machine(context, &machine, &two))
			return;
		/* Chip 64 is odd and sends R[6] on every pin under WDS 18. */
		restore(&machine, CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_R, 64,
		    0x0040);
		restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, 64,
		    18);
		restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDR, 0,
		    18);
		bzero(&bundle, sizeof(bundle));
		bundle.clocked = 0x3;
		bundle.group[1] = split ? 1 : 0;
		for (int s = 0; s < 2; s++)
			bundle.section[s].fields.cube_cntl = 3;
		TEST_CHECK_STATUS(context, cm2_array_issue(machine.array,
		    &bundle, &issued, &error), CM2_OK, &error);
		cube_in = read_chip(&machine, CM2_ARRAY_ITEM_PLANE,
		    CM2_ARRAY_PLANE_CUBE_IN, 0);
		TEST_CHECK(context, (cube_in & 0x0040) == (split ? 0 : 0x0040),
		    "%s: chip 0 latched cube-in 0x%04llx", split ? "two groups" :
		    "one group", (unsigned long long)cube_in);
		TEST_CHECK(context, array_gen_exercised(&machine,
		    CM2_INFERENCE_CUBE_GROUP_CUT, NULL) == (split != 0),
		    "%s: cube-group-cut %srecorded", split ? "two groups" :
		    "one group", split ? "not " : "");
		array_gen_machine_destroy(&machine);
	}
}

/* A replay's report: fail the case for each failed expectation or stop. */
static void
fail_report(void *self, uint32_t line, const char *message)
{
	test_context_t *context = self;

	TEST_CHECK(context, false, "replay line %u: %s", line, message);
}

/*
 * A text trace replays on the parts the traced array had (design-array.md
 * 5.8, 5.9): on a machine with the router and the cube wires modeled,
 * a trace of a cube transfer, chip 0 sending R[0] = 1 on wire 0 under
 * code 2 with WDS and WDR 18, replays to the same cube-in of chip 1, not
 * to a part-unmodeled stop.
 */
static void
test_trace_replays_cube_transfer(test_context_t *context)
{
	static const array_gen_shape_t shape = {
		32, 64, 1, 0, CM2_CHIP_BETA, false,
	};
	static const char expectation[] =
	    "expect plane cube-in chip=1 value=0x0001\n";
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	cm2_testprog_options_t options;
	cm2_testprog_result_t result;
	cm2_testprog_t *program;
	array_gen_machine_t machine;
	cm2_array_issued_t issued;
	cm2_bundle_t nop;
	cm2_error_t error;
	uint32_t error_line;
	char *text = NULL;
	size_t size = 0;
	FILE *stream;

	if (!open_machine(context, &machine, &shape))
		return;
	for (uint32_t chip = 0; chip < 2; chip++) {
		restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDS, chip,
		    18);
		restore(&machine, CM2_ARRAY_ITEM_CHIP, CM2_ARRAY_CHIP_WDR, chip,
		    18);
	}
	restore(&machine, CM2_ARRAY_ITEM_PLANE, CM2_ARRAY_PLANE_R, 0, 0x0001);
	stream = open_memstream(&text, &size);
	if (!TEST_REQUIRE(context, stream != NULL, "no memory stream")) {
		array_gen_machine_destroy(&machine);
		return;
	}
	cm2_array_text_trace(&trace, stream, false, 0, &sink);
	TEST_CHECK_STATUS(context, cm2_array_trace_attach(machine.array, &sink,
	    &error), CM2_OK, &error);
	bzero(&nop, sizeof(nop));
	nop.clocked = 1;
	nop.section[0].fields.cube_cntl = 2;
	cm2_bundle_set_one_group(&nop);
	(void)cm2_array_issue(machine.array, &nop, &issued, &error);
	TEST_CHECK(context, read_chip(&machine, CM2_ARRAY_ITEM_PLANE,
	    CM2_ARRAY_PLANE_CUBE_IN, 1) == 0x0001, "the transfer did not "
	    "reach chip 1");
	TEST_CHECK_STATUS(context, cm2_array_trace_detach(machine.array,
	    &error), CM2_OK, &error);
	(void)fputs(expectation, stream);
	(void)fclose(stream);

	if (TEST_REQUIRE_STATUS(context, cm2_testprog_parse(text, size,
	    &program, &error_line, &error), CM2_OK, &error)) {
		bzero(&options, sizeof(options));
		options.fastpaths = context->fastpaths;
		options.report = fail_report;
		options.report_self = context;
		TEST_CHECK_STATUS(context, cm2_testprog_run(program, &options,
		    &result, &error), CM2_OK, &error);
		TEST_CHECK(context, result.failures == 0 && result.bundles == 1,
		    "the replay differs from the run:\n%s", text);
		cm2_testprog_free(program);
	}
	free(text);
	array_gen_machine_destroy(&machine);
}

static const test_case_t cases[] = {
	TEST_CASE(test_transfers_against_model),
	TEST_CASE(test_own_drive),
	TEST_CASE(test_groups_cube_transfers),
	TEST_CASE(test_groups_are_machines),
	TEST_CASE(test_sections_against_one_section),
	TEST_CASE(test_news_on_full_machine),
	TEST_CASE(test_post_load),
	TEST_CASE(test_undriven),
	TEST_CASE(test_groups_canonical_and_cut),
	TEST_CASE(test_trace_replays_cube_transfer),
};

int
main(void)
{
	return (test_main("cube", cases, CM2_NITEMS(cases)));
}

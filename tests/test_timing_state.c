/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The cost model's state through its schema, src/core/timing.schema, on
 * random states drawn through the generated field tables (design-state-
 * schema.md sections 11.3 and 11.4): encode then restore gives the same
 * state; flipping any element is reported by the comparison at its path
 * and changes the saved form and the digest; the checks accept every
 * state a run can reach and refuse each value just outside a bound; the
 * power-up reset sets every rule; restore refuses, naming the element
 * and leaving the state as it was, each broken element and relation, and
 * a section count unlike the machine's as a mismatch, also when the form
 * holds records the machine's sections lack.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/bundle.h>
#include <cm2/error.h>
#include <cm2/timing.h>

#include "core/digest.h"
#include "core/schema.h"
#include "core/timing_impl.h"
#include "core/timing_state_gen.h"
#include "harness.h"
#include "support/schema_random.h"

#define CLOCK_7MHZ		7000000u
#define REFRESH_INTERVAL	224u	/* version 1's I */
/* Version 1's longest slot: 14 ticks, 3 to an LS edge, a refresh. */
#define LONGEST_SLOT_TICKS	25u
/* Random states per test, and draws before a test gives up. */
#define STATES			2000
#define DRAWS			64

/* A saved form, collected by the schema writer. */
typedef struct form {
	uint8_t	bytes[CM2_TIMING_STATE_BYTES + 8];
	size_t	length;
} form_t;

static void
form_sink(void *self, const uint8_t *bytes, size_t length)
{
	form_t *form = self;

	if (length > sizeof(form->bytes) - form->length) {
		fprintf(stderr, "form_sink: a form longer than %zu bytes\n",
		    sizeof(form->bytes));
		abort();
	}
	bcopy(bytes, form->bytes + form->length, length);
	form->length += length;
}

/* The saved form of a state. */
static form_t
form_of(const cm2_timing_state_t *state)
{
	form_t form = { .length = 0 };
	cm2_schema_writer_t writer = { form_sink, &form };

	cm2_timing_state_encode(state, NULL, &writer);
	return (form);
}

/*
 * FNV-1a over a form, written out here from its definition (offset basis
 * 0xcbf29ce484222325, prime 0x100000001b3) rather than taken from
 * core/digest.h, so the wrapper is checked against the hash itself.
 */
static uint64_t
fnv1a(const form_t *form)
{
	uint64_t hash = UINT64_C(0xcbf29ce484222325);

	for (size_t i = 0; i < form->length; i++) {
		hash ^= form->bytes[i];
		hash *= UINT64_C(0x100000001b3);
	}
	return (hash);
}

static bool
forms_equal(const form_t *a, const form_t *b)
{
	return (a->length == b->length &&
	    memcmp(a->bytes, b->bytes, a->length) == 0);
}

/* The context of a version 1 machine at 7 MHz. */
static cm2_timing_context_t
version_1_context(void)
{
	cm2_timing_context_t context = {
		.profile = cm2_timing_profile_lookup(1),
		.clock_hz = CLOCK_7MHZ,
	};

	return (context);
}

/* A machine's section count, 1, 2 or 4, chosen at random. */
static uint32_t
random_sections(schema_rng_t *rng)
{
	static const uint32_t counts[] = { 1, 2, 4 };

	return (counts[schema_rng_below(rng, CM2_NITEMS(counts))]);
}

/*
 * Bring a drawn state within what a run of a machine of sections reaches,
 * without hiding a bound the walker drew within: the machine's section
 * count, the reset word in the sections it lacks, a defined CLK-CNTL
 * code, a next start within the bound, and a request waiting only from
 * tick I on.
 */
static void
fix_state(cm2_timing_state_t *state, const cm2_timing_context_t *context,
    uint32_t sections)
{
	uint64_t latest_start_tick = cm2_timing_max_tick(context->clock_hz) +
	    LONGEST_SLOT_TICKS;

	state->sections = sections;
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		cm2_timing_record_t *record = &state->pending[s];

		if (s >= sections)
			cm2_timing_record_reset(record, NULL,
			    CM2_TIMING_RECORD_RESET_POWER_UP);
		else if (context->profile->clk_ticks[record->clk_cntl] == 0)
			record->clk_cntl = 0;
	}
	if (state->next_start_tick > latest_start_tick)
		state->next_start_tick %= latest_start_tick + 1;
	if (state->next_start_tick < REFRESH_INTERVAL)
		state->refresh_pending = false;
}

/*
 * Draw a state of a machine of sections, with the context, that
 * cm2_timing_state_check() accepts.
 */
static bool
draw_state(test_context_t *t, schema_rng_t *rng,
    const cm2_timing_context_t *context, uint32_t sections,
    cm2_timing_state_t *state)
{
	schema_walk_t walk = { rng, NULL, context, SCHEMA_DRAW_RANDOM };
	cm2_error_t error;

	for (int draw = 0; draw < DRAWS; draw++) {
		schema_random(&walk, cm2_timing_state_fields,
		    CM2_TIMING_STATE_FIELD_COUNT, state);
		fix_state(state, context, sections);
		if (cm2_timing_state_check(state, context, &error) == CM2_OK)
			return (true);
	}
	test_fail(t, __FILE__, __LINE__, "no timing state passed its check "
	    "in %d draws: %s", DRAWS, error.message);
	return (false);
}

/*
 * The saved form is CM2_TIMING_STATE_BYTES long, the longest the
 * generated code allows for every machine, and encode then restore into
 * any state of the same machine gives a state that does not differ.
 */
static void
test_round_trip(test_context_t *t)
{
	schema_rng_t rng = { 1 };

	cm2_timing_context_t context = version_1_context();

	for (int n = 0; n < STATES; n++) {
		uint32_t sections = random_sections(&rng);
		cm2_schema_difference_t difference;
		cm2_timing_state_t original, restored;
		cm2_error_t error;
		form_t form;

		if (!draw_state(t, &rng, &context, sections, &original) ||
		    !draw_state(t, &rng, &context, sections, &restored))
			return;
		form = form_of(&original);
		if (!TEST_REQUIRE(t, form.length == CM2_TIMING_STATE_BYTES &&
		    cm2_timing_state_max_bytes(&context) ==
		    CM2_TIMING_STATE_BYTES, "a saved form of %zu bytes, the "
		    "longest %zu", form.length,
		    cm2_timing_state_max_bytes(&context)))
			return;
		if (!TEST_REQUIRE_STATUS(t, cm2_timing_restore(context.profile,
		    CLOCK_7MHZ, &restored, form.bytes, form.length, &error),
		    CM2_OK, &error))
			return;
		if (!TEST_REQUIRE(t, !cm2_timing_state_differs(&original,
		    &restored, &context, CM2_SCHEMA_SAVED, &difference),
		    "state %d: restored differs at %s", n, difference.path))
			return;
	}
}

/*
 * Flipping one element makes the comparison report exactly its path in
 * every set holding it and nothing in the others, and changes the saved
 * form, since every field of the state is saved. cm2_timing_digest() is
 * FNV-1a over the saved form, for the state and the flipped one, so it
 * changes too.
 */
static void
test_flip(test_context_t *t)
{
	static const uint32_t sets[] = {
		CM2_SCHEMA_SAVED, CM2_SCHEMA_COMPARED, CM2_SCHEMA_RESET
	};
	schema_rng_t rng = { 2 };
	unsigned int seen[CM2_TIMING_STATE_FIELD_COUNT] = { 0 };
	cm2_timing_context_t context = version_1_context();

	for (int n = 0; n < STATES; n++) {
		schema_walk_t walk = { &rng, NULL, &context,
		    SCHEMA_DRAW_RANDOM };
		cm2_timing_state_t original, flipped;
		form_t form_a, form_b;
		schema_flipped_t what;

		if (!draw_state(t, &rng, &context, random_sections(&rng),
		    &original))
			return;
		flipped = original;
		if (!TEST_REQUIRE(t, schema_flip(&walk, cm2_timing_state_fields,
		    CM2_TIMING_STATE_FIELD_COUNT, &flipped, &what),
		    "state %d: nothing to flip", n))
			return;
		for (uint32_t f = 0; f < CM2_TIMING_STATE_FIELD_COUNT; f++) {
			const char *name = cm2_timing_state_fields[f].name;

			if (strncmp(what.path, name, strlen(name)) == 0)
				seen[f]++;
		}
		for (size_t s = 0; s < CM2_NITEMS(sets); s++) {
			cm2_schema_difference_t difference;
			bool holds = (what.sets & sets[s]) != 0;
			bool differs = cm2_timing_state_differs(&original,
			    &flipped, &context, sets[s], &difference);

			TEST_CHECK(t, differs == holds, "%s in set 0x%x: "
			    "differs %d, held %d", what.path, sets[s], differs,
			    holds);
			if (differs && holds)
				TEST_CHECK(t, strcmp(difference.path,
				    what.path) == 0, "flipped %s, differs "
				    "names %s", what.path, difference.path);
		}
		form_a = form_of(&original);
		form_b = form_of(&flipped);
		TEST_CHECK(t, !forms_equal(&form_a, &form_b), "flipped %s and "
		    "the saved form did not change", what.path);
		TEST_CHECK(t, cm2_timing_digest(&original) == fnv1a(&form_a) &&
		    cm2_timing_digest(&flipped) == fnv1a(&form_b),
		    "flipped %s: cm2_timing_digest() is not FNV-1a over the "
		    "saved form", what.path);
		TEST_CHECK(t, cm2_timing_digest(&original) !=
		    cm2_timing_digest(&flipped), "flipped %s and "
		    "cm2_timing_digest() did not change", what.path);
		if (t->failures != 0)
			return;
	}
	for (uint32_t f = 0; f < CM2_TIMING_STATE_FIELD_COUNT; f++)
		TEST_CHECK(t, seen[f] > 0, "no flip of %s",
		    cm2_timing_state_fields[f].name);
}

/*
 * The power-up reset gives the state construction gives: tick 0, no
 * request waiting, every pending record the reset word's, all zero, and
 * the section count kept.
 */
static void
test_power_up_reset(test_context_t *t)
{
	schema_rng_t rng = { 3 };
	cm2_timing_context_t context = version_1_context();

	for (int n = 0; n < STATES; n++) {
		uint32_t sections = random_sections(&rng);
		const cm2_timing_profile_t *profile;
		cm2_timing_state_t state, constructed;
		cm2_schema_difference_t difference;
		cm2_error_t error;

		if (!draw_state(t, &rng, &context, sections, &state))
			return;
		cm2_timing_state_reset(&state, &context,
		    CM2_TIMING_STATE_RESET_POWER_UP);
		TEST_CHECK(t, state.next_start_tick == 0 &&
		    !state.refresh_pending &&
		    state.sections == sections, "state %d: power-up "
		    "left tick %" PRIu64 ", waiting %d, sections %" PRIu32, n,
		    state.next_start_tick, state.refresh_pending,
		    state.sections);
		for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
			const cm2_timing_record_t *record = &state.pending[s];

			TEST_CHECK(t, record->clk_cntl == 0 &&
			    !record->ref_cntl && !record->sync_cntl &&
			    !record->new_page, "state %d: pending[%" PRIu32
			    "] after power-up", n, s);
		}
		if (!TEST_REQUIRE_STATUS(t, cm2_timing_init(&constructed, 1,
		    CLOCK_7MHZ, sections, &profile, &error), CM2_OK,
		    &error))
			return;
		TEST_CHECK(t, !cm2_timing_state_differs(&state, &constructed,
		    &context, CM2_SCHEMA_COMPARED, &difference), "state %d: "
		    "power-up and construction differ at %s", n,
		    difference.path);
		TEST_CHECK_STATUS(t, cm2_timing_state_check(&state, &context,
		    &error), CM2_OK, &error);
		if (t->failures != 0)
			return;
	}
}

/*
 * A check refuses with "path = 0xVALUE: reason" and the given status,
 * through cm2_timing_state_check() on the state in memory and through
 * restore on its saved form into a machine of sections, which leaves the
 * machine's state as it was.
 */
static void
expect_refused(test_context_t *t, const cm2_timing_context_t *context,
    uint32_t sections, const cm2_timing_state_t *bad, cm2_status_t status,
    const char *message)
{
	cm2_timing_state_t machine, before;
	const cm2_timing_profile_t *profile;
	char expected[CM2_ERROR_MESSAGE_MAX];
	cm2_error_t error;
	form_t form;

	/*
	 * A mismatch is between a saved form and the machine restoring it:
	 * the check of a state in memory reads its section count as the
	 * machine's, since the state is the machine's, so only restore can
	 * find one.
	 */
	if (status != CM2_ERR_MISMATCH) {
		if (TEST_REQUIRE_STATUS(t, cm2_timing_state_check(bad, context,
		    &error), status, &error))
			TEST_CHECK(t, strcmp(error.message, message) == 0,
			    "check: \"%s\", not \"%s\"", error.message,
			    message);
	}

	if (!TEST_REQUIRE_STATUS(t, cm2_timing_init(&machine, 1, CLOCK_7MHZ,
	    sections, &profile, &error), CM2_OK, &error))
		return;
	machine.next_start_tick = 5000;
	before = machine;
	form = form_of(bad);
	(void)snprintf(expected, sizeof(expected), "cm2_timing_state.%s",
	    message);
	if (TEST_REQUIRE_STATUS(t, cm2_timing_restore(profile, CLOCK_7MHZ,
	    &machine, form.bytes, form.length, &error), status, &error))
		TEST_CHECK(t, strcmp(error.message, expected) == 0,
		    "restore: \"%s\", not \"%s\"", error.message, expected);
	TEST_CHECK(t, !cm2_timing_state_differs(&machine, &before, context,
	    CM2_SCHEMA_COMPARED, NULL), "a refused restore changed the "
	    "state");
}

/*
 * Each bound, check hook and relation refuses an element just outside
 * it, naming the element, its value and the reason with the values it
 * compared: the code above 15 by the field's bound; an undefined code by
 * the code's check; a next start past the max tick plus the longest
 * slot, a record other than the reset word's past the sections, and a
 * request waiting before tick I, two elements each valid alone, by the
 * relations; and a section count unlike the machine's as a mismatch.
 * Restore refuses each of them leaving the state as it was, the refusal
 * at the last element included.
 */
static void
test_refusals(test_context_t *t)
{
	cm2_timing_context_t context = version_1_context();
	uint32_t sections = 2;
	uint64_t latest_start_tick = cm2_timing_max_tick(CLOCK_7MHZ) +
	    LONGEST_SLOT_TICKS;
	cm2_timing_state_t good, bad;
	char message[CM2_ERROR_MESSAGE_MAX];
	schema_rng_t rng = { 4 };

	if (!draw_state(t, &rng, &context, sections, &good))
		return;
	good.next_start_tick = 1000;
	good.refresh_pending = true;

	bad = good;
	bad.pending[1].clk_cntl = 16;
	expect_refused(t, &context, sections, &bad, CM2_ERR_INVALID,
	    "pending[1].clk_cntl = 0x10: above its maximum 0xf");
	bad = good;
	bad.pending[0].clk_cntl = 1;
	expect_refused(t, &context, sections, &bad, CM2_ERR_INVALID,
	    "pending[0].clk_cntl = 0x1: an undefined CLK-CNTL code");
	bad = good;
	bad.pending[3].ref_cntl = true;
	expect_refused(t, &context, sections, &bad, CM2_ERR_INVALID,
	    "pending[3]: a record other than the reset word's, in a "
	    "section a machine of 2 sections lacks");

	bad = good;
	bad.next_start_tick = latest_start_tick + 1;
	(void)snprintf(message, sizeof(message), "next_start_tick = 0x%"
	    PRIx64 ": past 0x%" PRIx64 ", the max tick at 7000000 Hz plus "
	    "the longest slot", latest_start_tick + 1, latest_start_tick);
	expect_refused(t, &context, sections, &bad, CM2_ERR_INVALID,
	    message);

	bad = good;
	bad.next_start_tick = REFRESH_INTERVAL - 1;
	expect_refused(t, &context, sections, &bad, CM2_ERR_INVALID,
	    "refresh_pending = 0x1: a request waits at next start 0xdf, "
	    "before the first arrives, at the refresh interval 0xe0");

	bad = good;
	bad.sections = 4;
	expect_refused(t, &context, sections, &bad, CM2_ERR_MISMATCH,
	    "sections = 0x4: unlike the machine's 0x2");
}

/* The saved form's offsets of the bytes the mismatch cases break. */
#define SAVED_PENDING_0_CLK_CNTL	8
#define SAVED_PENDING_3_REF_CNTL	21
#define SAVED_SECTIONS			24
#define SAVED_REFRESH_PENDING		25

/*
 * Restore a 4-section form, broken at offset at to value unless at is
 * negative, length bytes of it, into a 2-section machine: a mismatch of
 * the section count, which leaves the machine's state as it was.
 */
static void
expect_mismatch(test_context_t *t, const char *what,
    const uint8_t form[CM2_TIMING_STATE_BYTES], int at, uint8_t value,
    size_t length)
{
	const cm2_timing_profile_t *profile;
	uint8_t bytes[CM2_TIMING_STATE_BYTES];
	cm2_timing_state_t two, before;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(t, cm2_timing_init(&two, 1, CLOCK_7MHZ, 2,
	    &profile, &error), CM2_OK, &error))
		return;
	bcopy(form, bytes, sizeof(bytes));
	if (at >= 0)
		bytes[at] = value;
	two.next_start_tick = 5000;
	before = two;
	if (TEST_REQUIRE_STATUS(t, cm2_timing_restore(profile, CLOCK_7MHZ,
	    &two, bytes, length, &error), CM2_ERR_MISMATCH, &error))
		TEST_CHECK(t, strcmp(error.message, "cm2_timing_state."
		    "sections = 0x4: unlike the machine's 0x2") == 0, "%s: "
		    "\"%s\"", what, error.message);
	TEST_CHECK(t, !cm2_timing_state_differs(&two, &before, NULL,
	    CM2_SCHEMA_COMPARED, NULL), "%s: a refused restore changed the "
	    "state", what);
}

/*
 * A 4-section machine's form restored into a 2-section machine is a
 * mismatch of the section count whatever else in it is wrong, since the
 * parse's preflight compares the count before any element is checked: a
 * real state whose sections 2 and 3 hold defined records other than the
 * reset word's, left by a slot that clocked them, which the relations
 * would refuse as records of sections the machine lacks; and that form
 * with a flag byte of 2 in pending[3] or in the waiting request, a code
 * above 15 in pending[0], or its last byte cut off.
 */
static void
test_mismatch_first(test_context_t *t)
{
	cm2_timing_record_t records[CM2_ARRAY_MAX_SECTIONS];
	const cm2_timing_profile_t *profile;
	uint8_t bytes[CM2_TIMING_STATE_BYTES];
	cm2_timing_state_t four;
	cm2_timing_slot_t slot;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(t, cm2_timing_init(&four, 1, CLOCK_7MHZ, 4,
	    &profile, &error), CM2_OK, &error))
		return;
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		cm2_timing_record_reset(&records[s], NULL,
		    CM2_TIMING_RECORD_RESET_POWER_UP);
	records[2].clk_cntl = 4;	/* 6 ticks */
	records[3].clk_cntl = 14;	/* 14 ticks */
	records[3].sync_cntl = true;
	cm2_timing_slot(profile, &four, 0xc, records, &slot);
	if (!TEST_REQUIRE(t, !cm2_timing_reset_word_pending(&four, 2) &&
	    !cm2_timing_reset_word_pending(&four, 3), "the slot left the "
	    "reset word in section 2 or 3"))
		return;
	cm2_timing_save(&four, bytes);
	if (!TEST_REQUIRE(t, bytes[SAVED_SECTIONS] == 4, "the section count "
	    "is not at byte %d", SAVED_SECTIONS))
		return;

	expect_mismatch(t, "records beyond", bytes, -1, 0, sizeof(bytes));
	expect_mismatch(t, "pending[3].ref_cntl 2", bytes,
	    SAVED_PENDING_3_REF_CNTL, 2, sizeof(bytes));
	expect_mismatch(t, "pending[0].clk_cntl 16", bytes,
	    SAVED_PENDING_0_CLK_CNTL, 16, sizeof(bytes));
	expect_mismatch(t, "refresh_pending 2", bytes, SAVED_REFRESH_PENDING,
	    2, sizeof(bytes));
	expect_mismatch(t, "one byte short", bytes, -1, 0, sizeof(bytes) - 1);
}

/*
 * Restore takes exactly the saved form: one byte longer is refused
 * before any parse, as above the longest form; one byte shorter is
 * refused inside its last element.
 */
static void
test_restore_lengths(test_context_t *t)
{
	cm2_timing_context_t context = version_1_context();
	cm2_timing_state_t state, before;
	schema_rng_t rng = { 5 };
	cm2_error_t error;
	form_t form;

	if (!draw_state(t, &rng, &context, 4, &state))
		return;
	form = form_of(&state);
	form.bytes[form.length] = 0;
	before = state;
	if (TEST_REQUIRE_STATUS(t, cm2_timing_restore(context.profile,
	    CLOCK_7MHZ, &state, form.bytes, form.length + 1, &error),
	    CM2_ERR_INVALID, &error))
		TEST_CHECK(t, strcmp(error.message, "cm2_timing_state: a "
		    "saved form of 27 bytes, above its longest, 26") == 0,
		    "\"%s\"", error.message);
	if (TEST_REQUIRE_STATUS(t, cm2_timing_restore(context.profile,
	    CLOCK_7MHZ, &state, form.bytes, form.length - 1, &error),
	    CM2_ERR_INVALID, &error))
		TEST_CHECK(t, strcmp(error.message, "cm2_timing_state."
		    "refresh_pending: the form ends before it") == 0, "\"%s\"",
		    error.message);
	TEST_CHECK(t, !cm2_timing_state_differs(&state, &before, &context,
	    CM2_SCHEMA_COMPARED, NULL), "a refused restore changed the "
	    "state");
}

static const test_case_t cases[] = {
	TEST_CASE(test_round_trip),
	TEST_CASE(test_flip),
	TEST_CASE(test_power_up_reset),
	TEST_CASE(test_refusals),
	TEST_CASE(test_mismatch_first),
	TEST_CASE(test_restore_lengths),
};

int
main(void)
{
	return (test_main("timing_state", cases, CM2_NITEMS(cases)));
}

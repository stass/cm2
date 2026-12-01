/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FEBI's state through its schema, src/febi/state.schema, on random
 * states drawn through the generated field tables, in the context of the
 * test rig's unit: encode then restore gives the same state, and the form
 * is never longer than the generated bound, which the longest draw
 * reaches; flipping any element is reported by the comparison at its path
 * and changes the saved form and the digest; the resets set what their
 * rules and hooks say and keep the rest; the checks refuse each value just
 * outside a bound and each broken relation, whichever of its two elements
 * breaks it, naming the element; restore refuses each of them leaving the
 * state as it was; and a form with another initial EEPROM digest is a
 * mismatch whatever else in it is wrong.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/febi.h>
#include <cm2/inference.h>

#include "core/digest.h"
#include "core/schema.h"
#include "febi/febi.h"
#include "febi/febi_state_gen.h"
#include "harness.h"
#include "support/febi_rig.h"
#include "support/schema_random.h"

/* Random states per test, and draws before a test gives up. */
#define STATES			300
#define DRAWS			64
/*
 * Flips: each level of the schema picks a member uniformly, so an EEPROM
 * member draws about one flip in 210, and a member kept only while a write
 * is pending half that.
 */
#define FLIPS			3000
/* The snapshot time the restores check a pending write against. */
#define SNAPSHOT_NS		UINT64_C(1000000)

/* A saved form, with room past the longest for a trailing byte. */
typedef struct form {
	uint8_t	bytes[FEBI_RIG_SAVED_BYTES + 16];
	size_t	length;
} form_t;

/* The rig whose unit the states are restored into, and its context. */
typedef struct fixture {
	febi_rig_t	rig;
	febi_context_t	context;
} fixture_t;

static void
form_sink(void *self, const uint8_t *bytes, size_t length)
{
	form_t *form = self;

	if (length > sizeof(form->bytes) - form->length)
		abort();
	bcopy(bytes, form->bytes + form->length, length);
	form->length += length;
}

/* The saved form of a state. */
static form_t
form_of(const fixture_t *fixture, const febi_state_t *state)
{
	form_t form = { .length = 0 };
	cm2_schema_writer_t writer = { .sink = form_sink, .self = &form };

	febi_state_encode(state, &fixture->context, &writer);
	return (form);
}

static bool
forms_equal(const form_t *a, const form_t *b)
{
	return (a->length == b->length &&
	    memcmp(a->bytes, b->bytes, a->length) == 0);
}

static bool
starts_with(const char *text, const char *prefix)
{
	return (strncmp(text, prefix, strlen(prefix)) == 0);
}

/* The rig's unit, with or without an EEPROM image, and its context. */
static bool
fixture_init(test_context_t *t, fixture_t *fixture, bool image)
{
	static cm2_febi_eeprom_image_t eeprom;
	febi_rig_params_t params;
	cm2_error_t error;

	febi_rig_default_params(&params, t->fastpaths);
	if (image) {
		for (uint32_t i = 0; i < CM2_FEBI_EEPROM_BYTES; i++)
			eeprom.bytes[i] = (uint8_t)(i * 11 + 5);
		cm2_sha256(eeprom.bytes, sizeof(eeprom.bytes), t->fastpaths,
		    &eeprom.digest);
		params.eeprom = &eeprom;
	}
	if (!TEST_REQUIRE_STATUS(t, febi_rig_init(&fixture->rig, &params,
	    &error), CM2_OK, &error))
		return (false);
	febi_context(fixture->rig.febi, SNAPSHOT_NS, &fixture->context);
	return (true);
}

/* The live hook as the walker asks it: the units present. */
static uint32_t
walk_live(const cm2_schema_field_t *fields, uint32_t index,
    const void *context)
{
	const febi_context_t *febi_context = context;

	if (fields != febi_state_fields || index != FEBI_STATE_FIELD_UNITS)
		abort();
	return (febi_context->units);
}

/*
 * Bring the EEPROM of a drawn unit within what a run leaves: the
 * machine's initial digest, the empty log's marks only on zero bytes and
 * none at all for a supplied image, and a pending write's index, byte
 * and time zero unless one is pending, which commits after the snapshot.
 */
static void
fix_eeprom(febi_eeprom_state_t *eeprom, const cm2_sha256_digest_t *digest,
    bool supplied)
{
	eeprom->initial_digest = *digest;
	for (uint32_t i = 0; i < CM2_FEBI_EEPROM_BYTES; i++) {
		if (supplied || eeprom->bytes[i] != 0)
			eeprom->empty_log[i / 8] &= (uint8_t)~(1u << (i % 8));
	}
	if (!eeprom->pending) {
		eeprom->pending_index = 0;
		eeprom->pending_byte = 0;
		eeprom->pending_due_ns = 0;
	} else if (eeprom->pending_due_ns <= SNAPSHOT_NS) {
		eeprom->pending_due_ns = SNAPSHOT_NS + 1;
	}
}

/*
 * Bring a drawn state within what a run of the fixture's unit leaves,
 * without hiding a bound the walker drew within: R2 never has both NVRAM
 * enables active, R3's clock code 0, parity events only for the unit's
 * port, no provenance on the CSR bits that store nothing, no
 * febi-local-reset on a control held set, and the EEPROM's rules.
 */
static void
fix_state(const fixture_t *fixture, febi_state_t *state)
{
	const febi_context_t *context = &fixture->context;
	nexus_state_t *nexus = &state->nexus;

	if ((nexus->r2 & NEXUS_R2_POWERED_DOWN) == 0)
		nexus->r2 |= NEXUS_R2_OUTPUT_DISABLE;
	nexus->r3 &= ~NEXUS_R3_CLOCK_MASK;
	nexus->parity_events &= (uint8_t)context->host_ports;
	for (uint32_t u = 0; u < context->units; u++) {
		febi_unit_state_t *unit = &state->units[u];

		for (uint32_t bit = 0; bit < 32; bit++) {
			if ((FEBI_CSR_UNSTORED >> bit & 1) != 0)
				unit->csr_prov[bit] = febi_prov_none();
			if ((unit->csr & FEBI_CSR_STORED_CONTROLS) >> bit & 1)
				febi_prov_remove(&unit->csr_prov[bit],
				    CM2_INFERENCE_FEBI_LOCAL_RESET);
		}
		fix_eeprom(&unit->eeprom,
		    febi_eeprom_initial_digest(fixture->rig.febi),
		    context->eeprom_supplied[u]);
	}
}

/* Draw a state of the fixture's unit that febi_state_check() accepts. */
static bool
draw_state(test_context_t *t, schema_rng_t *rng, const fixture_t *fixture,
    schema_draw_t draw, febi_state_t *state)
{
	schema_walk_t walk = { rng, walk_live, &fixture->context, draw };
	cm2_error_t error;

	for (int n = 0; n < DRAWS; n++) {
		schema_random(&walk, febi_state_fields, FEBI_STATE_FIELD_COUNT,
		    state);
		fix_state(fixture, state);
		if (febi_state_check(state, &fixture->context, &error) ==
		    CM2_OK)
			return (true);
	}
	test_fail(t, __FILE__, __LINE__, "no FEBI state passed its check in "
	    "%d draws: %s", DRAWS, error.message);
	return (false);
}

/*
 * Encode then restore into the fixture's unit gives a state that does
 * not differ, for units with and without an EEPROM image; the form is at
 * most the generated bound, and the longest draw, every provenance list
 * full, is exactly that long. The longest draw is not a state the checks
 * accept (the lists of the CSR bits that store nothing must be empty), so
 * it is encoded as drawn: the bound is the schema's, not the checks'.
 */
static void
test_round_trip(test_context_t *t)
{
	schema_rng_t rng = { 1 };

	for (int image = 0; image < 2; image++) {
		cm2_schema_difference_t difference;
		schema_walk_t longest_walk;
		febi_state_t original, restored;
		fixture_t fixture;
		cm2_error_t error;
		size_t longest;
		form_t form;

		if (!fixture_init(t, &fixture, image != 0))
			return;
		longest_walk = (schema_walk_t){ &rng, walk_live,
		    &fixture.context, SCHEMA_DRAW_LONGEST };
		longest = febi_saved_max_bytes(fixture.rig.febi);
		for (int n = 0; n < STATES; n++) {
			if (!draw_state(t, &rng, &fixture, SCHEMA_DRAW_RANDOM,
			    &original))
				break;
			form = form_of(&fixture, &original);
			TEST_CHECK(t, form.length <= longest, "a form of %zu "
			    "bytes, above the bound %zu", form.length,
			    longest);
			if (!TEST_REQUIRE_STATUS(t, febi_restore(
			    fixture.rig.febi, form.bytes, form.length,
			    SNAPSHOT_NS, &error), CM2_OK, &error))
				break;
			febi_state(fixture.rig.febi, &restored);
			if (!TEST_REQUIRE(t, !febi_state_differs(&original,
			    &restored, &fixture.context, CM2_SCHEMA_SAVED,
			    &difference), "state %d: restored differs at %s",
			    n, difference.path))
				break;
		}
		schema_random(&longest_walk, febi_state_fields,
		    FEBI_STATE_FIELD_COUNT, &original);
		form = form_of(&fixture, &original);
		TEST_CHECK(t, form.length == longest, "the longest draw's "
		    "form is %zu bytes, the bound %zu", form.length, longest);
		febi_rig_fini(&fixture.rig);
	}
}

/* How often each member of the three nested owners was flipped. */
typedef struct flips {
	unsigned int	nexus[NEXUS_STATE_FIELD_COUNT];
	unsigned int	unit[FEBI_UNIT_STATE_FIELD_COUNT];
	unsigned int	eeprom[FEBI_EEPROM_STATE_FIELD_COUNT];
} flips_t;

/* Count the member of fields whose path below its owner is leaf. */
static void
count_leaf(const cm2_schema_field_t *fields, uint32_t count,
    unsigned int *seen, const char *leaf)
{
	for (uint32_t f = 0; f < count; f++) {
		size_t length = strlen(fields[f].name);

		if (strncmp(leaf, fields[f].name, length) == 0 &&
		    (leaf[length] == '\0' || leaf[length] == '['))
			seen[f]++;
	}
}

/* Count a flipped path, "nexus.r0" or "units[0].eeprom.bytes[5]". */
static void
count_flip(flips_t *flips, const char *path)
{
	static const char nexus[] = "nexus.", unit[] = "units[0].",
	    eeprom[] = "units[0].eeprom.";

	if (starts_with(path, nexus))
		count_leaf(nexus_state_fields, NEXUS_STATE_FIELD_COUNT,
		    flips->nexus, path + strlen(nexus));
	else if (starts_with(path, eeprom)) {
		count_leaf(febi_unit_state_fields, FEBI_UNIT_STATE_FIELD_COUNT,
		    flips->unit, "eeprom");
		count_leaf(febi_eeprom_state_fields,
		    FEBI_EEPROM_STATE_FIELD_COUNT, flips->eeprom,
		    path + strlen(eeprom));
	} else if (starts_with(path, unit))
		count_leaf(febi_unit_state_fields, FEBI_UNIT_STATE_FIELD_COUNT,
		    flips->unit, path + strlen(unit));
}

/* Report each member of fields no flip reached. */
static void
check_flipped(test_context_t *t, const char *owner,
    const cm2_schema_field_t *fields, uint32_t count,
    const unsigned int *seen)
{
	for (uint32_t f = 0; f < count; f++)
		TEST_CHECK(t, seen[f] > 0, "no flip of %s.%s", owner,
		    fields[f].name);
}

/*
 * Flipping one element makes the comparison report exactly its path in
 * every set holding it and nothing in the others, and changes the saved
 * form, since every field is saved. febi_digest() of a unit holding the
 * state is FNV-1a over its saved form.
 */
static void
test_flip(test_context_t *t)
{
	static const uint32_t sets[] = {
		CM2_SCHEMA_SAVED, CM2_SCHEMA_COMPARED, CM2_SCHEMA_RESET
	};
	flips_t flips;
	schema_rng_t rng = { 2 };
	fixture_t fixture;

	bzero(&flips, sizeof(flips));
	if (!fixture_init(t, &fixture, false))
		return;
	for (int n = 0; n < FLIPS; n++) {
		schema_walk_t walk = { &rng, walk_live, &fixture.context,
		    SCHEMA_DRAW_RANDOM };
		febi_state_t original, flipped;
		schema_flipped_t what;
		form_t form_a, form_b;
		cm2_error_t error;

		if (!draw_state(t, &rng, &fixture, SCHEMA_DRAW_RANDOM,
		    &original))
			break;
		flipped = original;
		if (!TEST_REQUIRE(t, schema_flip(&walk, febi_state_fields,
		    FEBI_STATE_FIELD_COUNT, &flipped, &what), "state %d: "
		    "nothing to flip", n))
			break;
		count_flip(&flips, what.path);
		for (size_t s = 0; s < CM2_NITEMS(sets); s++) {
			cm2_schema_difference_t difference;
			bool holds = (what.sets & sets[s]) != 0;
			bool differs = febi_state_differs(&original, &flipped,
			    &fixture.context, sets[s], &difference);

			TEST_CHECK(t, differs == holds, "%s in set 0x%x: "
			    "differs %d, held %d", what.path, sets[s], differs,
			    holds);
			if (differs && holds)
				TEST_CHECK(t, strcmp(difference.path,
				    what.path) == 0, "flipped %s, differs "
				    "names %s", what.path, difference.path);
		}
		form_a = form_of(&fixture, &original);
		form_b = form_of(&fixture, &flipped);
		TEST_CHECK(t, !forms_equal(&form_a, &form_b), "flipped %s and "
		    "the saved form did not change", what.path);
		if (TEST_REQUIRE_STATUS(t, febi_restore(fixture.rig.febi,
		    form_a.bytes, form_a.length, SNAPSHOT_NS, &error), CM2_OK,
		    &error))
			TEST_CHECK(t, febi_digest(fixture.rig.febi) ==
			    cm2_digest_bytes(CM2_DIGEST_BASIS, form_a.bytes,
			    form_a.length), "febi_digest() is not FNV-1a over "
			    "the saved form");
		if (t->failures != 0)
			break;
	}
	check_flipped(t, "nexus", nexus_state_fields, NEXUS_STATE_FIELD_COUNT,
	    flips.nexus);
	check_flipped(t, "units[0]", febi_unit_state_fields,
	    FEBI_UNIT_STATE_FIELD_COUNT, flips.unit);
	check_flipped(t, "units[0].eeprom", febi_eeprom_state_fields,
	    FEBI_EEPROM_STATE_FIELD_COUNT, flips.eeprom);
	febi_rig_fini(&fixture.rig);
}

/*
 * What a power-up or local reset leaves in a unit (febi-local-reset):
 * the CSR, vector and retained HBUS state zero, the stored controls, the
 * vector and the retained state resting on the entry, the latches and the
 * bits that store nothing on nothing.
 */
static bool
local_state_holds(const febi_unit_state_t *unit)
{
	febi_prov_t local_reset = febi_prov_of(CM2_INFERENCE_FEBI_LOCAL_RESET);

	for (uint32_t bit = 0; bit < 32; bit++) {
		bool control = (FEBI_CSR_STORED_CONTROLS >> bit & 1) != 0;

		if (!febi_prov_equal(unit->csr_prov[bit], control ?
		    local_reset : febi_prov_none()))
			return (false);
	}
	for (uint32_t lane = 0; lane < 4; lane++) {
		if (!febi_prov_equal(unit->vector_prov[lane], local_reset) ||
		    !febi_prov_equal(unit->data_prov[lane], local_reset))
			return (false);
	}
	return (unit->csr == 0 && unit->vector == 0 && unit->last_data == 0 &&
	    unit->last_select == 0 && !unit->last_parity &&
	    !unit->last_parity_valid && !unit->hbus_disabled_error &&
	    febi_prov_equal(unit->select_prov, local_reset) &&
	    febi_prov_equal(unit->parity_prov, local_reset) &&
	    febi_prov_equal(unit->valid_prov, local_reset) &&
	    febi_prov_equal(unit->disabled_prov, local_reset));
}

/*
 * The power-up reset gives nexus-power-up's Nexus, the local state and an
 * EEPROM of zero bytes with no mark and no write pending, and keeps the
 * initial digest, a parameter; the local reset gives the local state and
 * keeps the Nexus and the EEPROM; a unit's soft reset clears the latches
 * and the retained state, which then rest on nothing, and keeps the
 * controls, the vector and the EEPROM. Each leaves a state the checks
 * accept.
 */
static void
test_resets(test_context_t *t)
{
	schema_rng_t rng = { 3 };
	fixture_t fixture;

	if (!fixture_init(t, &fixture, false))
		return;
	for (int n = 0; n < STATES; n++) {
		febi_prov_t r2_power_up =
		    febi_prov_of(CM2_INFERENCE_NEXUS_POWER_UP);
		febi_state_t drawn, state;
		const febi_unit_state_t *before, *after;
		const febi_eeprom_state_t *eeprom;
		cm2_error_t error;

		if (!draw_state(t, &rng, &fixture, SCHEMA_DRAW_RANDOM, &drawn))
			break;
		before = &drawn.units[0];
		after = &state.units[0];
		eeprom = &after->eeprom;

		state = drawn;
		febi_state_reset(&state, &fixture.context,
		    FEBI_STATE_RESET_POWER_UP);
		febi_prov_add(&r2_power_up, CM2_INFERENCE_NEXUS_NVRAM_ENABLE);
		TEST_CHECK(t, state.nexus.r0 == 0 && state.nexus.r1 == 0 &&
		    state.nexus.r2 == NEXUS_R2_POWERED_DOWN &&
		    state.nexus.r3 == NEXUS_R3_DISABLES &&
		    state.nexus.parity_events == 0 &&
		    febi_prov_empty(state.nexus.r0_prov) &&
		    febi_prov_empty(state.nexus.r1_prov) &&
		    febi_prov_equal(state.nexus.r2_prov, r2_power_up) &&
		    febi_prov_equal(state.nexus.r3_prov,
		    febi_prov_of(CM2_INFERENCE_NEXUS_POWER_UP)), "state %d: "
		    "power-up's Nexus", n);
		TEST_CHECK(t, local_state_holds(after), "state %d: power-up's "
		    "local state", n);
		TEST_CHECK(t, cm2_schema_zero(eeprom->bytes,
		    sizeof(eeprom->bytes)) && cm2_schema_zero(eeprom->empty_log,
		    sizeof(eeprom->empty_log)) && !eeprom->pending &&
		    eeprom->pending_index == 0 && eeprom->pending_byte == 0 &&
		    eeprom->pending_due_ns == 0 &&
		    bcmp(&eeprom->initial_digest,
		    &before->eeprom.initial_digest,
		    sizeof(eeprom->initial_digest)) == 0, "state %d: "
		    "power-up's EEPROM", n);
		TEST_CHECK_STATUS(t, febi_state_check(&state,
		    &fixture.context, &error), CM2_OK, &error);

		state = drawn;
		febi_state_reset(&state, &fixture.context,
		    FEBI_STATE_RESET_LOCAL);
		TEST_CHECK(t, local_state_holds(after) &&
		    !nexus_state_differs(&state.nexus, &drawn.nexus,
		    &fixture.context, CM2_SCHEMA_COMPARED, NULL) &&
		    !febi_eeprom_state_differs(eeprom, &before->eeprom,
		    &fixture.context, CM2_SCHEMA_COMPARED, NULL), "state %d: "
		    "the local reset", n);
		TEST_CHECK_STATUS(t, febi_state_check(&state,
		    &fixture.context, &error), CM2_OK, &error);

		state = drawn;
		febi_unit_state_reset(&state.units[0], &fixture.context,
		    FEBI_UNIT_STATE_RESET_SOFT);
		TEST_CHECK(t, after->csr == (before->csr &
		    FEBI_CSR_STORED_CONTROLS) &&
		    after->vector == before->vector && after->last_data == 0 &&
		    after->last_select == 0 && !after->last_parity &&
		    !after->last_parity_valid && !after->hbus_disabled_error &&
		    febi_prov_empty(after->select_prov) &&
		    febi_prov_empty(after->parity_prov) &&
		    febi_prov_empty(after->valid_prov) &&
		    febi_prov_empty(after->disabled_prov) &&
		    !febi_eeprom_state_differs(eeprom, &before->eeprom,
		    &fixture.context, CM2_SCHEMA_COMPARED, NULL), "state %d: "
		    "the soft reset's values", n);
		for (uint32_t i = 0; i < 32; i++) {
			bool control = (FEBI_CSR_STORED_CONTROLS >> i & 1) != 0;

			TEST_CHECK(t, febi_prov_equal(after->csr_prov[i],
			    control ? before->csr_prov[i] : febi_prov_none()),
			    "state %d: the soft reset's CSR bit %" PRIu32, n,
			    i);
		}
		for (uint32_t lane = 0; lane < 4; lane++)
			TEST_CHECK(t, febi_prov_equal(after->vector_prov[lane],
			    before->vector_prov[lane]) &&
			    febi_prov_empty(after->data_prov[lane]),
			    "state %d: the soft reset's lane %" PRIu32, n,
			    lane);
		TEST_CHECK_STATUS(t, febi_state_check(&state,
		    &fixture.context, &error), CM2_OK, &error);
		if (t->failures != 0)
			break;
	}
	febi_rig_fini(&fixture.rig);
}

/*
 * A check refuses with "path: reason" and the given status, through
 * febi_state_check() on the state in memory and through restore on its
 * saved form, which leaves the unit's state as it was.
 */
static void
expect_refused(test_context_t *t, fixture_t *fixture, const char *what,
    const febi_state_t *bad, const char *message)
{
	char expected[CM2_ERROR_MESSAGE_MAX];
	febi_state_t before, after;
	cm2_error_t error;
	form_t form;

	if (TEST_REQUIRE_STATUS(t, febi_state_check(bad, &fixture->context,
	    &error), CM2_ERR_INVALID, &error))
		TEST_CHECK(t, strcmp(error.message, message) == 0, "%s: check "
		    "\"%s\", not \"%s\"", what, error.message, message);

	febi_state(fixture->rig.febi, &before);
	form = form_of(fixture, bad);
	(void)snprintf(expected, sizeof(expected), "febi_state.%s", message);
	if (TEST_REQUIRE_STATUS(t, febi_restore(fixture->rig.febi, form.bytes,
	    form.length, SNAPSHOT_NS, &error), CM2_ERR_INVALID, &error))
		TEST_CHECK(t, strcmp(error.message, expected) == 0, "%s: "
		    "restore \"%s\", not \"%s\"", what, error.message,
		    expected);
	febi_state(fixture->rig.febi, &after);
	TEST_CHECK(t, febi_rig_state_equal(&fixture->rig, &before, &after),
	    "%s: a refused restore changed the state", what);
}

/*
 * Each bound and check hook refuses an element just outside it, naming
 * the element, its value and the reason: R0 bit 29 by R0's mask, R2's two
 * enables both active, an R3 bit it does not store and a clock code the
 * profile refuses, a parity event for a port without a unit, CSR bit 23,
 * a select of 16, a pending write's index of 2,048 and a time past the
 * latest, and a list for a CSR bit that stores nothing. Each relation
 * refuses its two elements, each valid alone, whichever is changed: an
 * empty-log mark on a byte that is not zero, a pending write due at the
 * snapshot, and febi-local-reset on a control held set. The unless
 * rules are test_unless's.
 */
/*
 * The state the refusals break one element of, which the checks accept:
 * a drawn state with the Nexus at its power-up values, HBUS enable held
 * set without febi-local-reset, EEPROM byte 8 zero and marked as the
 * empty log's, byte 9 0x77 and unmarked, and no write pending.
 */
static bool
refusal_base(test_context_t *t, const fixture_t *fixture, uint64_t seed,
    febi_state_t *good)
{
	febi_eeprom_state_t *eeprom = &good->units[0].eeprom;
	schema_rng_t rng = { seed };

	if (!draw_state(t, &rng, fixture, SCHEMA_DRAW_RANDOM, good))
		return (false);
	good->nexus.r0 = 0;
	good->nexus.r2 = NEXUS_R2_POWERED_DOWN;
	good->nexus.r3 = NEXUS_R3_DISABLES;
	good->nexus.parity_events = 0;
	good->units[0].csr = FEBI_CSR_HBUS_ENABLE;
	good->units[0].csr_prov[20] = febi_prov_none();
	eeprom->bytes[8] = 0;
	eeprom->bytes[9] = 0x77;
	eeprom->pending = false;
	fix_eeprom(eeprom, febi_eeprom_initial_digest(fixture->rig.febi),
	    false);
	eeprom->empty_log[1] = 0x01;	/* byte 8 only */
	return (TEST_REQUIRE(t, febi_state_check(good, &fixture->context,
	    NULL) == CM2_OK, "the base state is refused"));
}

static void
test_refusals(test_context_t *t)
{
	const febi_prov_t local_reset =
	    febi_prov_of(CM2_INFERENCE_FEBI_LOCAL_RESET);
	febi_state_t good, bad;
	febi_unit_state_t *unit = &bad.units[0];
	char message[CM2_ERROR_MESSAGE_MAX];
	fixture_t fixture;

	if (!fixture_init(t, &fixture, false))
		return;
	if (!refusal_base(t, &fixture, 4, &good))
		goto out;

	bad = good;
	bad.nexus.r0 = UINT32_C(1) << 29;
	expect_refused(t, &fixture, "R0 bit 29", &bad,
	    "nexus.r0 = 0x20000000: outside its mask 0x1fffffff");
	bad = good;
	bad.nexus.r2 = 0;
	expect_refused(t, &fixture, "R2's enables", &bad, "nexus.r2 = 0x0: "
	    "the NVRAM's chip and output enables are both active");
	bad = good;
	bad.nexus.r3 |= 1;
	expect_refused(t, &fixture, "an unstored R3 bit", &bad,
	    "nexus.r3 = 0x925: outside its mask 0x7fff8924");
	bad = good;
	bad.nexus.r3 |= UINT32_C(1) << NEXUS_R3_CLOCK_SHIFT;
	expect_refused(t, &fixture, "R3's clock code", &bad,
	    "nexus.r3 = 0x8924: a clock code the timing profile refuses");
	bad = good;
	bad.nexus.parity_events = 0x2;
	expect_refused(t, &fixture, "a parity event", &bad,
	    "nexus.parity_events = 0x2: names a host port without a FEBI "
	    "unit");
	bad = good;
	unit->csr |= FEBI_CSR_SOFT_RESET;
	expect_refused(t, &fixture, "CSR bit 23", &bad,
	    "units[0].csr = 0x900000: outside its mask 0xff5fffff");
	bad = good;
	unit->last_select = 16;
	expect_refused(t, &fixture, "a select of 16", &bad,
	    "units[0].last_select = 0x10: above its maximum 0xf");
	bad = good;
	unit->eeprom.pending = true;
	unit->eeprom.pending_due_ns = SNAPSHOT_NS + 1;
	unit->eeprom.pending_index = CM2_FEBI_EEPROM_BYTES;
	expect_refused(t, &fixture, "an index past the EEPROM", &bad,
	    "units[0].eeprom.pending_index = 0x800: above its maximum 0x7ff");
	bad = good;
	unit->eeprom.pending = true;
	unit->eeprom.pending_due_ns = CM2_TIME_MAX_NS + 1;
	(void)snprintf(message, sizeof(message), "units[0].eeprom."
	    "pending_due_ns = 0x%" PRIx64 ": above its maximum 0x%" PRIx64,
	    CM2_TIME_MAX_NS + 1, CM2_TIME_MAX_NS);
	expect_refused(t, &fixture, "a time past the latest", &bad, message);
	bad = good;
	febi_prov_add(&unit->csr_prov[21], CM2_INFERENCE_FEBI_HBUS_DIRTY);
	expect_refused(t, &fixture, "a list for CSR bit 21", &bad,
	    "units[0].csr_prov[21]: nonempty for a CSR bit that stores "
	    "nothing");

	/* The relations, each from either of its two elements. */
	bad = good;
	unit->eeprom.bytes[8] = 0x55;
	expect_refused(t, &fixture, "a marked byte written", &bad,
	    "units[0].eeprom.empty_log: marks byte 8 as the empty log's "
	    "zero, but it holds 0x55");
	bad = good;
	unit->eeprom.empty_log[1] |= 0x02;
	expect_refused(t, &fixture, "a written byte marked", &bad,
	    "units[0].eeprom.empty_log: marks byte 9 as the empty log's "
	    "zero, but it holds 0x77");
	bad = good;
	unit->eeprom.pending = true;
	unit->eeprom.pending_due_ns = SNAPSHOT_NS;
	(void)snprintf(message, sizeof(message), "units[0].eeprom."
	    "pending_due_ns = 0x%" PRIx64 ": a pending write that commits at "
	    "or before the snapshot's time, %" PRIu64 " ns", SNAPSHOT_NS,
	    SNAPSHOT_NS);
	expect_refused(t, &fixture, "a write due at the snapshot", &bad,
	    message);
	bad = good;
	unit->csr |= FEBI_CSR_ENABLE_ACCESS;
	unit->csr_prov[12] = local_reset;
	expect_refused(t, &fixture, "a marked control set", &bad,
	    "units[0].csr_prov[12]: febi-local-reset on a control the CSR "
	    "holds set");
	bad = good;
	unit->csr_prov[20] = local_reset;
	expect_refused(t, &fixture, "a held control marked", &bad,
	    "units[0].csr_prov[20]: febi-local-reset on a control the CSR "
	    "holds set");
out:
	febi_rig_fini(&fixture.rig);
}

/*
 * The unless rules: a pending write's index, byte and commit time are zero
 * unless one is pending. Each rule relates two elements valid alone and is
 * refused whichever of them is changed: a member made nonzero in an idle
 * EEPROM, the later element in the form; and pending made false in a
 * pending EEPROM whose first nonzero member is that one, the earlier
 * element. A pending EEPROM holding the same members is accepted.
 */
/* A pending write's index, byte and commit time. */
typedef struct pending_write {
	uint16_t	index;
	uint8_t		byte;
	uint64_t	due_ns;
} pending_write_t;

static void
set_pending_write(febi_eeprom_state_t *eeprom, pending_write_t write)
{
	eeprom->pending_index = write.index;
	eeprom->pending_byte = write.byte;
	eeprom->pending_due_ns = write.due_ns;
}

/* A commit time 16 ns after the snapshot's: 0xf4250. */
#define UNLESS_DUE_NS		(SNAPSHOT_NS + 0x10)

static void
test_unless(test_context_t *t)
{
	static const struct {
		const char	*member;
		pending_write_t	 alone;		/* the member alone nonzero */
		pending_write_t	 written;	/* it the first nonzero one */
		const char	*message;
	} rules[] = {
		{ "index", { 3, 0, 0 }, { 3, 0x5a, UNLESS_DUE_NS },
		    "units[0].eeprom.pending_index = 0x3: nonzero while "
		    "pending is false" },
		{ "byte", { 0, 0x5a, 0 }, { 0, 0x5a, UNLESS_DUE_NS },
		    "units[0].eeprom.pending_byte = 0x5a: nonzero while "
		    "pending is false" },
		{ "commit time", { 0, 0, UNLESS_DUE_NS },
		    { 0, 0, UNLESS_DUE_NS },
		    "units[0].eeprom.pending_due_ns = 0xf4250: nonzero while "
		    "pending is false" },
	};
	febi_state_t good, bad;
	febi_eeprom_state_t *eeprom = &bad.units[0].eeprom;
	char what[CM2_ERROR_MESSAGE_MAX];
	fixture_t fixture;
	cm2_error_t error;

	if (!fixture_init(t, &fixture, false))
		return;
	if (!refusal_base(t, &fixture, 8, &good))
		goto out;
	for (size_t r = 0; r < CM2_NITEMS(rules); r++) {
		bad = good;
		set_pending_write(eeprom, rules[r].alone);
		(void)snprintf(what, sizeof(what), "an idle EEPROM's %s",
		    rules[r].member);
		expect_refused(t, &fixture, what, &bad, rules[r].message);

		bad = good;
		eeprom->pending = true;
		set_pending_write(eeprom, rules[r].written);
		TEST_CHECK_STATUS(t, febi_state_check(&bad, &fixture.context,
		    &error), CM2_OK, &error);
		eeprom->pending = false;
		(void)snprintf(what, sizeof(what), "pending made false with "
		    "the %s the first nonzero member", rules[r].member);
		expect_refused(t, &fixture, what, &bad, rules[r].message);
	}
out:
	febi_rig_fini(&fixture.rig);
}

/*
 * Where the Nexus part's R2 and R3 lie, and the unit part's members and
 * its lists' start.
 */
#define SAVED_R2		8u
#define SAVED_R3		12u
#define SAVED_NEXUS_LISTS	17u
#define SAVED_CSR		0u
#define SAVED_PARITY		13u
#define SAVED_DIGEST		2320u
#define SAVED_UNIT_LISTS	2364u

/* The form's lists, in order: the Nexus part's four, the unit part's 44. */
#define NEXUS_LISTS		4u
#define FORM_LISTS		(NEXUS_LISTS + 44u)

/* Where list index starts, at its 2-byte count. */
static size_t
form_list(const form_t *form, uint32_t index)
{
	size_t at = SAVED_NEXUS_LISTS;

	for (uint32_t i = 0; i < index; i++) {
		at += 2 + 2 * ((size_t)form->bytes[at] |
		    (size_t)form->bytes[at + 1] << 8);
		if (i + 1 == NEXUS_LISTS)
			at += SAVED_UNIT_LISTS;		/* the unit's members */
	}
	return (at);
}

/* Where the unit part starts: after the Nexus part's four lists. */
static size_t
form_unit(const form_t *form)
{
	return (form_list(form, NEXUS_LISTS) - SAVED_UNIT_LISTS);
}

/* The path a refusal of list index names. */
static void
list_path(uint32_t index, char *path, size_t size)
{
	static const char *const nexus[NEXUS_LISTS] = {
		"r0_prov", "r1_prov", "r2_prov", "r3_prov"
	};
	static const char *const retained[4] = {
		"select_prov", "parity_prov", "valid_prov", "disabled_prov"
	};
	uint32_t list = index - NEXUS_LISTS;

	if (index < NEXUS_LISTS)
		(void)snprintf(path, size, "febi_state.nexus.%s",
		    nexus[index]);
	else if (list < 32)
		(void)snprintf(path, size, "febi_state.units[0].csr_prov[%u]",
		    list);
	else if (list < 36)
		(void)snprintf(path, size,
		    "febi_state.units[0].vector_prov[%u]", list - 32);
	else if (list < 40)
		(void)snprintf(path, size, "febi_state.units[0].data_prov[%u]",
		    list - 36);
	else
		(void)snprintf(path, size, "febi_state.units[0].%s",
		    retained[list - 40]);
}

/*
 * Restore a form whose initial EEPROM digest is not the machine's, broken
 * at offset at to value unless at is negative, length bytes of it: a
 * mismatch naming the digest, which leaves the unit's state as it was.
 */
static void
expect_mismatch(test_context_t *t, fixture_t *fixture, const char *what,
    const form_t *form, long at, uint8_t value, size_t length)
{
	febi_state_t before, after;
	cm2_error_t error;
	form_t bytes = *form;

	if (at >= 0)
		bytes.bytes[at] = value;
	febi_state(fixture->rig.febi, &before);
	if (TEST_REQUIRE_STATUS(t, febi_restore(fixture->rig.febi,
	    bytes.bytes, length, SNAPSHOT_NS, &error), CM2_ERR_MISMATCH,
	    &error))
		TEST_CHECK(t, starts_with(error.message, "febi_state.units[0]."
		    "eeprom.initial_digest"), "%s: \"%s\"", what,
		    error.message);
	febi_state(fixture->rig.febi, &after);
	TEST_CHECK(t, febi_rig_state_equal(&fixture->rig, &before, &after),
	    "%s: a refused restore changed the state", what);
}

/*
 * The same form broken the same way, restored into the machine it came
 * from: refused as invalid input naming the member broken, so the
 * mismatch above is the digest's precedence over that very fault.
 */
static void
expect_invalid_here(test_context_t *t, fixture_t *fixture, const char *what,
    const form_t *form, size_t at, uint8_t value, const char *path)
{
	cm2_error_t error;
	form_t bytes = *form;

	bytes.bytes[at] = value;
	if (TEST_REQUIRE_STATUS(t, febi_restore(fixture->rig.febi,
	    bytes.bytes, bytes.length, SNAPSHOT_NS, &error), CM2_ERR_INVALID,
	    &error))
		TEST_CHECK(t, starts_with(error.message, path), "%s: \"%s\", "
		    "not at %s", what, error.message, path);
}

/*
 * A form from a machine whose initial EEPROM is another is a mismatch
 * whatever else in it is wrong, since the parse's preflight compares the
 * digest, a parameter nested two owners deep, before any element is
 * checked: as it is; with an element before the digest that a check hook
 * refuses, R2 with both NVRAM enables active or R3 with clock code 1; with
 * one a bound refuses, CSR bit 23; with a parity flag of 2; and cut short
 * after the digest.
 */
static void
test_mismatch_first(test_context_t *t)
{
	fixture_t image, empty_log;
	febi_state_t state;
	form_t form;
	size_t unit;

	if (!fixture_init(t, &image, true))
		return;
	if (!fixture_init(t, &empty_log, false))
		goto out;
	febi_state(image.rig.febi, &state);
	form = form_of(&image, &state);
	unit = form_unit(&form);
	if (!TEST_REQUIRE(t, bcmp(form.bytes + unit + SAVED_DIGEST,
	    febi_eeprom_initial_digest(image.rig.febi), 32) == 0, "the digest "
	    "is not at unit byte %u", SAVED_DIGEST))
		goto out_both;

	expect_mismatch(t, &empty_log, "another image", &form, -1, 0,
	    form.length);
	/* R2's top byte 0xc0 holds the two enables, active low. */
	expect_mismatch(t, &empty_log, "and R2's enables active", &form,
	    SAVED_R2 + 3, 0x00, form.length);
	/* R3 0x924's second byte 0x09, with bit 15 set: clock code 1. */
	expect_mismatch(t, &empty_log, "and R3's clock code 1", &form,
	    SAVED_R3 + 1, 0x89, form.length);
	expect_mismatch(t, &empty_log, "and CSR bit 23", &form,
	    (long)(unit + SAVED_CSR + 2), 0x80, form.length);
	expect_mismatch(t, &empty_log, "and a parity flag of 2", &form,
	    (long)(unit + SAVED_PARITY), 2, form.length);
	expect_mismatch(t, &empty_log, "cut short after the digest", &form,
	    -1, 0, unit + SAVED_UNIT_LISTS + 1);

	expect_invalid_here(t, &image, "R2's enables active", &form,
	    SAVED_R2 + 3, 0x00, "febi_state.nexus.r2 = 0x0: ");
	expect_invalid_here(t, &image, "R3's clock code 1", &form,
	    SAVED_R3 + 1, 0x89, "febi_state.nexus.r3 = 0x8924: ");
	expect_invalid_here(t, &image, "CSR bit 23", &form,
	    unit + SAVED_CSR + 2, 0x80, "febi_state.units[0].csr = ");
	expect_invalid_here(t, &image, "a parity flag of 2", &form,
	    unit + SAVED_PARITY, 2, "febi_state.units[0].last_parity: ");
out_both:
	febi_rig_fini(&empty_log.rig);
out:
	febi_rig_fini(&image.rig);
}

/* A digest in hexadecimal, 64 digits. */
static void
digest_hex(const uint8_t digest[32], char hex[65])
{
	for (int i = 0; i < 32; i++)
		(void)snprintf(hex + 2 * i, 3, "%02x", digest[i]);
}

/*
 * A mismatch shows both initial EEPROM digests whole: two that agree but
 * in their last byte are told apart in the message, not cut to a prefix
 * they share.
 */
static void
test_mismatch_shows_digests(test_context_t *t)
{
	char expected[CM2_ERROR_MESSAGE_MAX], ours[65], theirs[65];
	febi_state_t state;
	fixture_t fixture;
	cm2_error_t error;
	form_t form;
	uint8_t *digest;

	if (!fixture_init(t, &fixture, true))
		return;
	febi_state(fixture.rig.febi, &state);
	form = form_of(&fixture, &state);
	digest = form.bytes + form_unit(&form) + SAVED_DIGEST;
	digest_hex(digest, ours);
	digest[31] ^= 0x01;
	digest_hex(digest, theirs);
	(void)snprintf(expected, sizeof(expected), "febi_state.units[0].eeprom."
	    "initial_digest = %s: unlike the machine's %s", theirs, ours);
	if (TEST_REQUIRE_STATUS(t, febi_restore(fixture.rig.febi, form.bytes,
	    form.length, SNAPSHOT_NS, &error), CM2_ERR_MISMATCH, &error))
		TEST_CHECK(t, strcmp(error.message, expected) == 0, "\"%s\", "
		    "not \"%s\"", error.message, expected);
	febi_rig_fini(&fixture.rig);
}

/*
 * Restore takes exactly the saved form: the generated bound plus one
 * byte is refused before any parse, a trailing byte after the parse, and
 * one byte short inside the last list.
 */
static void
test_restore_lengths(test_context_t *t)
{
	char expected[CM2_ERROR_MESSAGE_MAX];
	febi_state_t state, before, after;
	schema_rng_t rng = { 5 };
	fixture_t fixture;
	cm2_error_t error;
	size_t longest;
	form_t form;

	if (!fixture_init(t, &fixture, false))
		return;
	if (!draw_state(t, &rng, &fixture, SCHEMA_DRAW_RANDOM, &state))
		goto out;
	longest = febi_saved_max_bytes(fixture.rig.febi);
	form = form_of(&fixture, &state);
	bzero(form.bytes + form.length, sizeof(form.bytes) - form.length);
	febi_state(fixture.rig.febi, &before);

	(void)snprintf(expected, sizeof(expected), "febi_state: a saved form "
	    "of %zu bytes, above its longest, %zu", longest + 1, longest);
	if (TEST_REQUIRE_STATUS(t, febi_restore(fixture.rig.febi, form.bytes,
	    longest + 1, SNAPSHOT_NS, &error), CM2_ERR_INVALID, &error))
		TEST_CHECK(t, strcmp(error.message, expected) == 0, "\"%s\"",
		    error.message);
	if (TEST_REQUIRE_STATUS(t, febi_restore(fixture.rig.febi, form.bytes,
	    form.length + 1, SNAPSHOT_NS, &error), CM2_ERR_INVALID, &error))
		TEST_CHECK(t, strcmp(error.message, "febi_state: 1 bytes left "
		    "over after its saved form") == 0, "\"%s\"",
		    error.message);
	if (TEST_REQUIRE_STATUS(t, febi_restore(fixture.rig.febi, form.bytes,
	    form.length - 1, SNAPSHOT_NS, &error), CM2_ERR_INVALID, &error))
		TEST_CHECK(t, starts_with(error.message, "febi_state.units[0]."
		    "disabled_prov"), "\"%s\"", error.message);
	febi_state(fixture.rig.febi, &after);
	TEST_CHECK(t, febi_rig_state_equal(&fixture.rig, &before, &after),
	    "a refused restore changed the state");
out:
	febi_rig_fini(&fixture.rig);
}

/*
 * A list whose count is above the registry's is refused naming the list,
 * in either part and wherever the form ends, leaving the state as it was.
 * The walk that compares the initial digest before the parse stops at such
 * a count too, so it never compares the bytes the count moved into the
 * digest's place and blames another machine.
 */
static void
test_overlong_lists(test_context_t *t)
{
	char path[CM2_ERROR_MESSAGE_MAX], expected[CM2_ERROR_MESSAGE_MAX];
	febi_state_t state, before, after;
	schema_rng_t rng = { 7 };
	fixture_t fixture;
	cm2_error_t error;
	form_t form, broken;

	if (!fixture_init(t, &fixture, true))
		return;
	/*
	 * The longest state's lists hold every identifier, so a count moved
	 * 98 identifiers on still leaves the digest's place inside the form.
	 */
	if (!draw_state(t, &rng, &fixture, SCHEMA_DRAW_LONGEST, &state))
		goto out;
	form = form_of(&fixture, &state);
	febi_state(fixture.rig.febi, &before);
	for (uint32_t list = 0; list < FORM_LISTS; list++) {
		size_t at = form_list(&form, list);

		broken = form;
		broken.bytes[at] = CM2_INFERENCE_COUNT & 0xff;
		broken.bytes[at + 1] = CM2_INFERENCE_COUNT >> 8;
		list_path(list, path, sizeof(path));
		(void)snprintf(expected, sizeof(expected), "%s: a list of %d "
		    "identifiers, more than the registry's %d", path,
		    CM2_INFERENCE_COUNT, CM2_INFERENCE_COUNT - 1);
		if (TEST_REQUIRE_STATUS(t, febi_restore(fixture.rig.febi,
		    broken.bytes, broken.length, SNAPSHOT_NS, &error),
		    CM2_ERR_INVALID, &error))
			TEST_CHECK(t, strcmp(error.message, expected) == 0,
			    "list %u: \"%s\", not \"%s\"", list, error.message,
			    expected);
	}
	febi_state(fixture.rig.febi, &after);
	TEST_CHECK(t, febi_rig_state_equal(&fixture.rig, &before, &after),
	    "a refused restore changed the state");
out:
	febi_rig_fini(&fixture.rig);
}

/*
 * Where a restore reading the form as the parse does finds the unit's
 * initial digest: after the Nexus part's four lists, each read as
 * febi_prov_parse() reads it, and the unit's members before the digest,
 * which the walk reads raw. Returns false where that walk stops first,
 * at a list the parse refuses or at the form's end.
 */
static bool
decoded_digest(const form_t *form, size_t *at)
{
	size_t offset = SAVED_NEXUS_LISTS;

	for (uint32_t list = 0; list < NEXUS_LISTS; list++) {
		uint32_t count, id, previous = CM2_INFERENCE_NONE;

		if (form->length - offset < 2)
			return (false);
		count = (uint32_t)form->bytes[offset] |
		    (uint32_t)form->bytes[offset + 1] << 8;
		offset += 2;
		if (count > CM2_INFERENCE_COUNT - 1 ||
		    count > (form->length - offset) / 2)
			return (false);
		for (uint32_t i = 0; i < count; i++, offset += 2) {
			id = (uint32_t)form->bytes[offset] |
			    (uint32_t)form->bytes[offset + 1] << 8;
			if (id == CM2_INFERENCE_NONE ||
			    id >= CM2_INFERENCE_COUNT || id <= previous)
				return (false);
			previous = id;
		}
	}
	if (form->length - offset < SAVED_DIGEST + 32)
		return (false);
	*at = offset + SAVED_DIGEST;
	return (true);
}

/*
 * Whether a form, read as the parse reads it, names another initial EEPROM
 * than the fixture's machine.
 */
static bool
names_another_eeprom(const fixture_t *fixture, const form_t *form)
{
	size_t at;

	return (decoded_digest(form, &at) && bcmp(form->bytes + at,
	    febi_eeprom_initial_digest(fixture->rig.febi), 32) != 0);
}

/*
 * A mismatch means the form, read as the parse reads it, names another
 * machine: a form of a random state with one byte changed anywhere but
 * in the initial digest is a mismatch exactly when the digest the parse
 * would reach differs from the machine's, which a list count changed so
 * that the lists still decode can bring about; so is a form with each
 * Nexus list's count set to each value the registry allows. Every other
 * change restores or is refused as invalid input.
 */
static void
test_mismatch_as_decoded(test_context_t *t)
{
	unsigned int mismatches = 0;
	schema_rng_t rng = { 6 };
	fixture_t fixture;

	if (!fixture_init(t, &fixture, false))
		return;
	for (int n = 0; n < STATES; n++) {
		febi_state_t state;
		cm2_error_t error;
		cm2_status_t status;
		form_t form, broken;
		size_t digest;

		if (!draw_state(t, &rng, &fixture, SCHEMA_DRAW_RANDOM, &state))
			break;
		form = form_of(&fixture, &state);
		digest = form_unit(&form) + SAVED_DIGEST;
		for (int k = 0; k < 16; k++) {
			size_t at = (size_t)schema_rng_below(&rng, form.length);
			uint8_t change = (uint8_t)(1 + schema_rng_below(&rng,
			    255));
			bool another;

			if (at >= digest && at < digest + 32)
				continue;
			broken = form;
			broken.bytes[at] ^= change;
			another = names_another_eeprom(&fixture, &broken);
			status = febi_restore(fixture.rig.febi, broken.bytes,
			    broken.length, SNAPSHOT_NS, &error);
			TEST_CHECK(t, (status == CM2_ERR_MISMATCH) == another,
			    "state %d, byte %zu of %zu changed by 0x%02x: "
			    "decodes as %s machine, but %s", n, at,
			    form.length, change, another ? "another" :
			    "this", error.message);
			mismatches += another;
		}
		/*
		 * A changed count is the change that can still decode: every
		 * count the registry allows, in each Nexus list.
		 */
		for (uint32_t list = 0; n < 20 && list < NEXUS_LISTS; list++) {
			size_t at = form_list(&form, list);

			for (uint32_t count = 0; count < CM2_INFERENCE_COUNT;
			    count++) {
				bool another;

				broken = form;
				broken.bytes[at] = (uint8_t)(count & 0xff);
				broken.bytes[at + 1] = (uint8_t)(count >> 8);
				another = names_another_eeprom(&fixture,
				    &broken);
				status = febi_restore(fixture.rig.febi,
				    broken.bytes, broken.length, SNAPSHOT_NS,
				    &error);
				TEST_CHECK(t, (status == CM2_ERR_MISMATCH) ==
				    another, "state %d, list %u's count %u: "
				    "decodes as %s machine, but %s", n, list,
				    count, another ? "another" : "this",
				    error.message);
				mismatches += another;
			}
		}
		if (t->failures != 0)
			break;
	}
	TEST_CHECK(t, mismatches > 0, "no change made the form decode as "
	    "another machine's, so the test shows nothing of that case");
	febi_rig_fini(&fixture.rig);
}

/*
 * Codex's case: R0's list holds identifiers 1 to 6 and the other Nexus
 * lists none; lowering R0's count from 6 to 0 makes the lists decode as
 * none, [2], [4, 5, 6] and none, each one the parse accepts. The unit
 * then starts 4 bytes early, so the digest read is the last 4 bytes of
 * the empty log's marks and the first 28 of the true digest: refused as
 * another machine's, the state unchanged.
 */
static void
test_lowered_count_decodes_elsewhere(test_context_t *t)
{
	char expected[CM2_ERROR_MESSAGE_MAX], ours[65], theirs[65];
	febi_state_t state, before, after;
	fixture_t fixture;
	cm2_error_t error;
	form_t form;
	uint8_t read[32];

	if (!fixture_init(t, &fixture, false))
		return;
	febi_state(fixture.rig.febi, &state);
	state.nexus.r0_prov = febi_prov_none();
	for (int id = 1; id <= 6; id++)
		febi_prov_add(&state.nexus.r0_prov, (cm2_inference_t)id);
	state.nexus.r1_prov = febi_prov_none();
	state.nexus.r2_prov = febi_prov_none();
	state.nexus.r3_prov = febi_prov_none();
	form = form_of(&fixture, &state);
	if (!TEST_REQUIRE(t, form.bytes[SAVED_NEXUS_LISTS] == 6 &&
	    form_unit(&form) == SAVED_NEXUS_LISTS + 20, "R0's list is not "
	    "6 identifiers followed by three empty lists"))
		goto out;
	form.bytes[SAVED_NEXUS_LISTS] = 0;
	TEST_CHECK(t, names_another_eeprom(&fixture, &form), "the lowered "
	    "count does not decode as another machine's");

	bcopy(form.bytes + SAVED_NEXUS_LISTS + 16 + SAVED_DIGEST, read, 32);
	digest_hex(read, theirs);
	digest_hex((const uint8_t *)febi_eeprom_initial_digest(
	    fixture.rig.febi), ours);
	TEST_CHECK(t, read[0] == 0xff && read[3] == 0xff, "the digest read "
	    "does not start with the empty log's marks");
	(void)snprintf(expected, sizeof(expected), "febi_state.units[0].eeprom."
	    "initial_digest = %s: unlike the machine's %s", theirs, ours);
	febi_state(fixture.rig.febi, &before);
	if (TEST_REQUIRE_STATUS(t, febi_restore(fixture.rig.febi, form.bytes,
	    form.length, SNAPSHOT_NS, &error), CM2_ERR_MISMATCH, &error))
		TEST_CHECK(t, strcmp(error.message, expected) == 0, "\"%s\", "
		    "not \"%s\"", error.message, expected);
	febi_state(fixture.rig.febi, &after);
	TEST_CHECK(t, febi_rig_state_equal(&fixture.rig, &before, &after),
	    "a refused restore changed the state");
out:
	febi_rig_fini(&fixture.rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_round_trip),
	TEST_CASE(test_flip),
	TEST_CASE(test_resets),
	TEST_CASE(test_refusals),
	TEST_CASE(test_unless),
	TEST_CASE(test_mismatch_first),
	TEST_CASE(test_mismatch_shows_digests),
	TEST_CASE(test_restore_lengths),
	TEST_CASE(test_overlong_lists),
	TEST_CASE(test_mismatch_as_decoded),
	TEST_CASE(test_lowered_count_decodes_elsewhere),
};

int
main(void)
{
	return (test_main("febi_state", cases, CM2_NITEMS(cases)));
}

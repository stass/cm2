/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The state schema's generated code and its library, core/schema.c, on
 * the test schema (tests/support/state.schema): round trips, flips,
 * bounds, enumerations and longest forms for every public owner,
 * walked through their field tables; resets, restores and relations on
 * the public owner sample; and restores, refusals, differences and the
 * restore-only hooks of the private box of tests/support/schema_box.c.
 */

#include <sys/types.h>

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/array.h>
#include <cm2/error.h>
#include <cm2/inference.h>

#include "core/schema.h"
#include "febi/febi_prov.h"
#include "harness.h"
#include "support/schema_box.h"
#include "support/schema_context.h"
#include "support/schema_random.h"
#include "support/state_gen.h"

/* Random states each coverage test draws per owner. */
#define STATES		300
/* Draws of a state, or flips, before a test gives up on a check. */
#define DRAWS		64
/* Room for any saved form of the test schema's owners. */
#define BUFFER_BYTES	8192

/* A sink that collects a form. */
typedef struct buffer {
	uint8_t	bytes[BUFFER_BYTES];
	size_t	length;
	bool	overflow;
} buffer_t;

static void
buffer_sink(void *self, const uint8_t *bytes, size_t length)
{
	buffer_t *buffer = self;

	if (length > sizeof(buffer->bytes) - buffer->length) {
		buffer->overflow = true;
		return;
	}
	bcopy(bytes, buffer->bytes + buffer->length, length);
	buffer->length += length;
}

static cm2_schema_writer_t
buffer_writer(buffer_t *buffer)
{
	cm2_schema_writer_t writer = { buffer_sink, buffer };

	buffer->length = 0;
	buffer->overflow = false;
	return (writer);
}

/* The context of most tests: every check hook can pass. */
static const schema_context_t base_context = {
	.tick_limit = UINT64_MAX,
	.sections = 3,
	.cells = 2,
	.level_limit = 14,
	.cache_limit = 0xff,
};

/*
 * A public owner's generated functions behind signatures over void
 * pointers, so the coverage tests run over a table of owners. parse
 * runs the owner's relations after its element pass, as a restore does.
 */
typedef struct owner {
	const char			*name;
	const cm2_schema_field_t	*fields;
	uint32_t			 field_count;
	size_t				 size;
	void	(*encode)(const void *, const schema_context_t *,
		    const cm2_schema_writer_t *);
	size_t	(*max_bytes)(const schema_context_t *);
	cm2_status_t (*parse)(void *, const schema_context_t *,
		    cm2_schema_reader_t *, cm2_error_t *);
	bool	(*differs)(const void *, const void *,
		    const schema_context_t *, uint32_t,
		    cm2_schema_difference_t *);
	cm2_status_t (*check)(const void *, const schema_context_t *,
		    cm2_error_t *);
	/* Bring a drawn state within the owner's relations, or NULL. */
	void	(*fix)(void *);
	/* T_CONTEXT_FREE, and T_SAVED_BYTES or NO_SAVED_BYTES. */
	bool	 context_free;
	size_t	 saved_bytes;
} owner_t;

/* The saved_bytes of an owner whose saved forms have several lengths. */
#define NO_SAVED_BYTES	SIZE_MAX

/* The wrappers of one owner T, each calling T's generated function. */
#define OWNER_WRAPPERS(T)						\
static void								\
T##_encode_any(const void *state, const schema_context_t *context,	\
    const cm2_schema_writer_t *writer)					\
{									\
	T##_encode(state, context, writer);				\
}									\
static cm2_status_t							\
T##_parse_any(void *state, const schema_context_t *context,		\
    cm2_schema_reader_t *reader, cm2_error_t *error)			\
{									\
	cm2_status_t status;						\
									\
	status = T##_parse(state, context, reader, error);		\
	if (status != CM2_OK)						\
		return (status);					\
	return (T##_relations(state, context, error));			\
}									\
static bool								\
T##_differs_any(const void *a, const void *b,				\
    const schema_context_t *context, uint32_t set,			\
    cm2_schema_difference_t *difference)				\
{									\
	return (T##_differs(a, b, context, set, difference));		\
}									\
static cm2_status_t							\
T##_check_any(const void *state, const schema_context_t *context,	\
    cm2_error_t *error)							\
{									\
	return (T##_check(state, context, error));			\
}

#define OWNER_ENTRY(T, UPPER, FIX, SAVED_BYTES) {			\
	.name = #T,							\
	.fields = T##_fields,						\
	.field_count = UPPER##_FIELD_COUNT,				\
	.size = sizeof(T##_t),						\
	.encode = T##_encode_any,					\
	.max_bytes = T##_max_bytes,					\
	.parse = T##_parse_any,						\
	.differs = T##_differs_any,					\
	.check = T##_check_any,						\
	.fix = (FIX),							\
	.context_free = UPPER##_CONTEXT_FREE,				\
	.saved_bytes = (SAVED_BYTES),					\
}

OWNER_WRAPPERS(sample_pair)
OWNER_WRAPPERS(sample_config)
OWNER_WRAPPERS(sample_scratch)
OWNER_WRAPPERS(sample_inner)
OWNER_WRAPPERS(sample)

/* sample_inner's relation: fast mode needs the level armed. */
static void
fix_inner(void *state)
{
	sample_inner_t *inner = state;

	if (inner->mode == SAMPLE_MODE_FAST)
		inner->armed = true;
}

/*
 * sample's relations and the check hooks a fix-up can meet without
 * hiding a bound: data and tag zero unless valid, a word in use while
 * valid, firsts empty unless valid, the second inner element never
 * fast, marks and firsts never power-up-zero. The tick and level hooks
 * are left to the redraws.
 */
static void
fix_sample(void *state)
{
	sample_t *sample = state;

	if (!sample->valid) {
		sample->data = 0;
		bzero(sample->tag, sizeof(sample->tag));
		cm2_inference_record_init(&sample->firsts);
	} else if (sample->used == 0) {
		sample->used = 1;
	}
	if (sample->inner[1].mode == SAMPLE_MODE_FAST)
		sample->inner[1].mode = SAMPLE_MODE_SLOW;
	for (uint32_t i = 0; i < 2; i++)
		fix_inner(&sample->inner[i]);
	febi_prov_remove(&sample->marks, CM2_INFERENCE_POWER_UP_ZERO);
	sample->firsts.first_cycle[CM2_INFERENCE_POWER_UP_ZERO] =
	    CM2_INFERENCE_NOT_EXERCISED;
}

/* sample's live field gives its saved forms several lengths. */
#ifdef SAMPLE_SAVED_BYTES
#error "state-gen gave sample, whose saved form varies, one length"
#endif

static const owner_t owners[] = {
	OWNER_ENTRY(sample_pair, SAMPLE_PAIR, NULL, SAMPLE_PAIR_SAVED_BYTES),
	OWNER_ENTRY(sample_config, SAMPLE_CONFIG, NULL,
	    SAMPLE_CONFIG_SAVED_BYTES),
	OWNER_ENTRY(sample_scratch, SAMPLE_SCRATCH, NULL,
	    SAMPLE_SCRATCH_SAVED_BYTES),
	OWNER_ENTRY(sample_inner, SAMPLE_INNER, fix_inner,
	    SAMPLE_INNER_SAVED_BYTES),
	OWNER_ENTRY(sample, SAMPLE, fix_sample, NO_SAVED_BYTES),
};
#define OWNER_COUNT	(sizeof(owners) / sizeof(owners[0]))

/*
 * The live hook of the public owners, for the walker: sample's is the
 * only one, since no other public owner has a live field.
 */
static uint32_t
live_of(const cm2_schema_field_t *fields, uint32_t index, const void *context)
{
	if (fields != sample_fields) {
		fprintf(stderr, "live_of: a live field outside sample\n");
		abort();
	}
	return (sample_live(context, (sample_field_t)index));
}

static schema_walk_t
make_walk(schema_rng_t *rng, const schema_context_t *context,
    schema_draw_t draw)
{
	schema_walk_t walk = { rng, live_of, context, draw };

	return (walk);
}

/*
 * Draw a random state of an owner that its check accepts: redraw, after
 * the fix-up, at most DRAWS times.
 */
static bool
draw_state(test_context_t *t, const owner_t *owner, const schema_walk_t *walk,
    void *state)
{
	cm2_error_t error;

	for (int draw = 0; draw < DRAWS; draw++) {
		schema_random(walk, owner->fields, owner->field_count, state);
		if (owner->fix != NULL)
			owner->fix(state);
		if (owner->check(state, walk->context, &error) == CM2_OK)
			return (true);
	}
	test_fail(t, __FILE__, __LINE__, "%s: no state passed its check in "
	    "%d draws: %s", owner->name, DRAWS, error.message);
	return (false);
}

/*
 * Copy the parameters of src into dst, as construction gives every
 * destination the configured values: a parameter field whole, and the
 * parameters inside a nested owner's elements.
 */
static void
copy_parameters(const cm2_schema_field_t *fields, uint32_t field_count,
    void *dst, const void *src)
{
	const uint32_t parameter = CM2_SCHEMA_SAVED | CM2_SCHEMA_COMPARED;

	for (uint32_t i = 0; i < field_count; i++) {
		const cm2_schema_field_t *field = &fields[i];

		for (uint32_t e = 0; e < field->count; e++) {
			size_t at = field->offset + (size_t)e * field->size;

			if (field->sets == parameter)
				bcopy((const uint8_t *)src + at,
				    (uint8_t *)dst + at, field->size);
			else if (field->kind == CM2_SCHEMA_OWNER)
				copy_parameters(field->nested,
				    field->nested_count, (uint8_t *)dst + at,
				    (const uint8_t *)src + at);
		}
	}
}

/* Parse a whole form into state, refusing bytes left over. */
static cm2_status_t
parse_form(const owner_t *owner, void *state, const schema_context_t *context,
    const buffer_t *form, cm2_error_t *error)
{
	cm2_schema_reader_t reader = { form->bytes, form->length, 0 };
	cm2_status_t status;

	status = owner->parse(state, context, &reader, error);
	if (status == CM2_OK && reader.offset != form->length)
		return (cm2_error_set(error, CM2_ERR_INVALID, "%zu bytes left",
		    form->length - reader.offset));
	return (status);
}

/*
 * The sets state-gen gave each field of sample, which holds every role,
 * as the rules derive them from the roles: saved holds the canonical and
 * parameter fields, compared all three roles, and reset the canonical
 * and transient fields.
 */
#define CANONICAL	(CM2_SCHEMA_SAVED | CM2_SCHEMA_COMPARED | \
			    CM2_SCHEMA_RESET)
#define PARAMETER	(CM2_SCHEMA_SAVED | CM2_SCHEMA_COMPARED)
#define TRANSIENT	(CM2_SCHEMA_COMPARED | CM2_SCHEMA_RESET)

static void
test_sample_sets(test_context_t *t)
{
	static const struct {
		const char	*name;
		uint32_t	 sets;
	} expected[SAMPLE_FIELD_COUNT] = {
		[SAMPLE_FIELD_TICK] = { "tick", CANONICAL },
		[SAMPLE_FIELD_SECTIONS] = { "sections", PARAMETER },
		[SAMPLE_FIELD_USED] = { "used", CANONICAL },
		[SAMPLE_FIELD_WORDS] = { "words", CANONICAL },
		[SAMPLE_FIELD_FLAGS] = { "flags", CANONICAL },
		[SAMPLE_FIELD_MODE] = { "mode", CANONICAL },
		[SAMPLE_FIELD_VALID] = { "valid", CANONICAL },
		[SAMPLE_FIELD_DATA] = { "data", CANONICAL },
		[SAMPLE_FIELD_TAG] = { "tag", CANONICAL },
		[SAMPLE_FIELD_MARKS] = { "marks", CANONICAL },
		[SAMPLE_FIELD_HISTORY] = { "history", CANONICAL },
		[SAMPLE_FIELD_FIRSTS] = { "firsts", CANONICAL },
		[SAMPLE_FIELD_INNER] = { "inner", CANONICAL },
		[SAMPLE_FIELD_PAIR] = { "pair", CANONICAL },
		[SAMPLE_FIELD_PER_SECTION] = { "per_section", CANONICAL },
		[SAMPLE_FIELD_CONFIG] = { "config", PARAMETER },
		[SAMPLE_FIELD_SCRATCH] = { "scratch", TRANSIENT },
		[SAMPLE_FIELD_DIRTY] = { "dirty", TRANSIENT },
	};

	for (uint32_t f = 0; f < SAMPLE_FIELD_COUNT; f++) {
		TEST_CHECK(t, strcmp(sample_fields[f].name, expected[f].name) ==
		    0, "field %u is %s, not %s", f, sample_fields[f].name,
		    expected[f].name);
		TEST_CHECK(t, sample_fields[f].sets == expected[f].sets,
		    "%s: sets 0x%x, not 0x%x", expected[f].name,
		    sample_fields[f].sets, expected[f].sets);
	}
}

/* Encode then parse gives a state that does not differ in the saved set. */
static void
test_round_trip(test_context_t *t)
{
	schema_rng_t rng = { 1 };
	schema_walk_t walk = make_walk(&rng, &base_context, SCHEMA_DRAW_RANDOM);

	for (size_t o = 0; o < OWNER_COUNT; o++) {
		const owner_t *owner = &owners[o];
		uint8_t *original = calloc(1, owner->size);
		uint8_t *parsed = calloc(1, owner->size);

		if (!TEST_REQUIRE(t, original != NULL && parsed != NULL,
		    "no memory"))
			goto next;
		for (int n = 0; n < STATES; n++) {
			cm2_schema_difference_t difference;
			cm2_schema_writer_t writer;
			cm2_error_t error;
			buffer_t form;

			if (!draw_state(t, owner, &walk, original) ||
			    !draw_state(t, owner, &walk, parsed))
				goto next;
			copy_parameters(owner->fields, owner->field_count,
			    parsed, original);
			writer = buffer_writer(&form);
			owner->encode(original, &base_context, &writer);
			if (!TEST_REQUIRE_STATUS(t, parse_form(owner, parsed,
			    &base_context, &form, &error), CM2_OK, &error))
				goto next;
			if (!TEST_REQUIRE(t, !owner->differs(original, parsed,
			    &base_context, CM2_SCHEMA_SAVED, &difference),
			    "%s: parsed state differs at %s", owner->name,
			    difference.path))
				goto next;
		}
next:
		free(original);
		free(parsed);
	}
}

/* Whether two states' saved forms differ. */
static bool
forms_differ(void (*write)(const void *, const schema_context_t *,
    const cm2_schema_writer_t *), const void *a, const void *b)
{
	static buffer_t form_a, form_b;
	cm2_schema_writer_t writer;

	writer = buffer_writer(&form_a);
	write(a, &base_context, &writer);
	writer = buffer_writer(&form_b);
	write(b, &base_context, &writer);
	return (form_a.length != form_b.length ||
	    bcmp(form_a.bytes, form_b.bytes, form_a.length) != 0);
}

/*
 * Flipping one element makes T_differs() report exactly its path in each
 * set holding it and nothing in the others; it changes the encoding when
 * the element is saved and leaves it when the element is transient, so
 * no transient element reaches a digest, which hashes the encoding.
 */
static void
test_flip(test_context_t *t)
{
	static const uint32_t sets[] = {
		CM2_SCHEMA_SAVED, CM2_SCHEMA_COMPARED, CM2_SCHEMA_RESET
	};
	schema_rng_t rng = { 2 };
	schema_walk_t walk = make_walk(&rng, &base_context, SCHEMA_DRAW_RANDOM);

	for (size_t o = 0; o < OWNER_COUNT; o++) {
		const owner_t *owner = &owners[o];
		uint8_t *original = calloc(1, owner->size);
		uint8_t *flipped = calloc(1, owner->size);

		if (!TEST_REQUIRE(t, original != NULL && flipped != NULL,
		    "no memory"))
			goto next;
		for (int n = 0; n < STATES; n++) {
			schema_flipped_t what;
			cm2_error_t error;
			bool found = false, saved;

			if (!draw_state(t, owner, &walk, original))
				goto next;
			for (int draw = 0; draw < DRAWS && !found; draw++) {
				bcopy(original, flipped, owner->size);
				if (!schema_flip(&walk, owner->fields,
				    owner->field_count, flipped, &what))
					continue;
				found = owner->check(flipped, &base_context,
				    &error) == CM2_OK;
			}
			if (!TEST_REQUIRE(t, found, "%s: no flip passed its "
			    "check", owner->name))
				goto next;

			for (size_t s = 0; s < sizeof(sets) / sizeof(sets[0]);
			    s++) {
				cm2_schema_difference_t difference;
				bool holds = (what.sets & sets[s]) != 0;
				bool differs = owner->differs(original, flipped,
				    &base_context, sets[s], &difference);

				TEST_CHECK(t, differs == holds, "%s: %s in "
				    "set 0x%x: differs %d, held %d",
				    owner->name, what.path, sets[s], differs,
				    holds);
				if (differs && holds)
					TEST_CHECK(t, strcmp(difference.path,
					    what.path) == 0, "%s: flipped %s, "
					    "differs names %s", owner->name,
					    what.path, difference.path);
			}

			saved = (what.sets & CM2_SCHEMA_SAVED) != 0;
			TEST_CHECK(t, forms_differ(owner->encode, original,
			    flipped) == saved, "%s: flipped %s, saved %d, and "
			    "the encoding does not follow", owner->name,
			    what.path, saved);
		}
next:
		free(original);
		free(flipped);
	}
}

/* An inner element as both reset kinds of sample_inner leave it. */
static void
expect_inner_reset(sample_inner_t *inner, sample_inner_reset_t kind)
{
	if (kind == SAMPLE_INNER_RESET_POWER_UP) {
		inner->level = 0;
		inner->mode = SAMPLE_MODE_SLOW;
	}
	inner->armed = false;
}

/*
 * After sample_reset() of each kind every value and nested rule of the
 * schema holds, the hook set marks alone, and the parameters are kept:
 * the reset state equals one built from the rules in every set, and the
 * power-up reset zeroed words past the length too.
 */
static void
test_reset(test_context_t *t)
{
	schema_rng_t rng = { 3 };
	schema_walk_t walk = make_walk(&rng, &base_context, SCHEMA_DRAW_RANDOM);
	const owner_t *owner = &owners[OWNER_COUNT - 1];

	for (int n = 0; n < STATES; n++) {
		sample_t state, reset, expected;
		cm2_schema_difference_t difference;
		cm2_error_t error;

		if (!draw_state(t, owner, &walk, &state))
			return;

		/* power_up */
		expected = state;
		expected.tick = 0;
		expected.used = 0;
		expected.flags = 5;
		expected.mode = SAMPLE_MODE_OFF;
		expected.valid = false;
		expected.data = 0;
		bzero(expected.tag, sizeof(expected.tag));
		expected.marks = febi_prov_of(CM2_INFERENCE_NEXUS_POWER_UP);
		cm2_inference_record_init(&expected.firsts);
		for (uint32_t i = 0; i < 2; i++) {
			expected.history[i] = febi_prov_none();
			expect_inner_reset(&expected.inner[i],
			    SAMPLE_INNER_RESET_POWER_UP);
		}
		expected.pair.low = 0;
		expected.pair.high = SAMPLE_PAIR_HIGH_POWER_UP;
		for (uint32_t i = 0; i < SAMPLE_SECTIONS_MAX; i++)
			expected.per_section[i] = 0;
		expected.scratch.busy = false;
		expected.scratch.cache[0] = SAMPLE_CACHE_EMPTY;
		expected.scratch.cache[1] = SAMPLE_CACHE_EMPTY;
		cm2_inference_record_init(&expected.scratch.recent);
		expected.dirty = false;
		reset = state;
		sample_reset(&reset, &base_context, SAMPLE_RESET_POWER_UP);
		for (uint32_t set = CM2_SCHEMA_SAVED; set <= CM2_SCHEMA_RESET;
		    set <<= 1)
			TEST_CHECK(t, !sample_differs(&expected, &reset,
			    &base_context, set, &difference), "power-up "
			    "reset: %s in set 0x%x", difference.path, set);
		for (uint32_t i = 0; i < SAMPLE_WORDS; i++)
			TEST_CHECK(t, reset.words[i] == 0, "power-up reset: "
			    "words[%u] = 0x%x", i, reset.words[i]);
		TEST_CHECK_STATUS(t, sample_check(&reset, &base_context,
		    &error), CM2_OK, &error);

		/* soft */
		expected = state;
		expected.used = 0;
		expected.valid = false;
		expected.data = 0;
		bzero(expected.tag, sizeof(expected.tag));
		expected.marks = febi_prov_none();
		cm2_inference_record_init(&expected.firsts);
		for (uint32_t i = 0; i < 2; i++)
			expect_inner_reset(&expected.inner[i],
			    SAMPLE_INNER_RESET_SOFT);
		reset = state;
		sample_reset(&reset, &base_context, SAMPLE_RESET_SOFT);
		for (uint32_t set = CM2_SCHEMA_SAVED; set <= CM2_SCHEMA_RESET;
		    set <<= 1)
			TEST_CHECK(t, !sample_differs(&expected, &reset,
			    &base_context, set, &difference), "soft reset: "
			    "%s in set 0x%x", difference.path, set);
		for (uint32_t i = 0; i < SAMPLE_WORDS; i++)
			TEST_CHECK(t, reset.words[i] == state.words[i],
			    "soft reset changed words[%u]", i);
	}
}

/*
 * The path T_check() names for element e of a field: "field" or
 * "field[e]".
 */
static void
element_path(const cm2_schema_field_t *field, uint32_t e, char *path,
    size_t size)
{
	if (field->array)
		(void)snprintf(path, size, "%s[%u]", field->name, e);
	else
		(void)snprintf(path, size, "%s", field->name);
}

/*
 * Whether a check refused, naming path, value and reason: the whole
 * reason, or only its start when the bound that ends it is not known.
 */
static void
expect_refusal(test_context_t *t, const owner_t *owner, const void *state,
    const char *path, uint64_t value, const char *why, bool whole)
{
	char expected[CM2_ERROR_MESSAGE_MAX];
	cm2_error_t error;
	size_t compared;

	(void)snprintf(expected, sizeof(expected), "%s = 0x%" PRIx64 ": %s",
	    path, value, why);
	if (!TEST_REQUIRE_STATUS(t, owner->check(state, &base_context,
	    &error), CM2_ERR_INVALID, &error))
		return;
	compared = whole ? sizeof(expected) : strlen(expected);
	TEST_CHECK(t, strncmp(error.message, expected, compared) == 0, "%s: "
	    "\"%s\", not \"%s\"", owner->name, error.message, expected);
}

/*
 * T_check() accepts every random state (draw_state() requires it) and
 * refuses each saved integer element just outside its maximum and just
 * outside its mask, where its storage can hold such a value.
 */
static void
test_check_bounds(test_context_t *t)
{
	schema_rng_t rng = { 4 };
	schema_walk_t walk = make_walk(&rng, &base_context, SCHEMA_DRAW_RANDOM);
	unsigned int refused = 0, mask_refused = 0;

	for (size_t o = 0; o < OWNER_COUNT; o++) {
		const owner_t *owner = &owners[o];
		uint8_t *state = calloc(1, owner->size);
		uint8_t *bad = calloc(1, owner->size);

		if (!TEST_REQUIRE(t, state != NULL && bad != NULL, "no memory"))
			goto next;
		for (uint32_t f = 0; f < owner->field_count; f++) {
			const cm2_schema_field_t *field = &owner->fields[f];
			uint64_t storable = field->size >= 8 ? UINT64_MAX :
			    (UINT64_C(1) << (8 * field->size)) - 1;
			uint64_t outside;
			uint32_t in_use;
			char path[64];

			if ((field->kind != CM2_SCHEMA_UINT &&
			    field->kind != CM2_SCHEMA_ENUM) ||
			    (field->sets & CM2_SCHEMA_SAVED) == 0)
				continue;
			if (!draw_state(t, owner, &walk, state))
				goto next;
			in_use = schema_in_use(&walk, owner->fields, f, state);
			if (in_use == 0)
				continue;
			element_path(field, in_use - 1, path, sizeof(path));

			if (field->maximum < storable) {
				bcopy(state, bad, owner->size);
				schema_set_integer(field, bad, in_use - 1,
				    field->maximum + 1);
				expect_refusal(t, owner, bad, path,
				    field->maximum + 1, "above its maximum ",
				    false);
				refused++;
			}

			/*
			 * The lowest storable bit outside the mask. The
			 * maximum is checked first, so a bit above it draws
			 * that reason instead.
			 */
			outside = storable & ~field->mask;
			if (outside != 0) {
				uint64_t bit = outside & (~outside + 1);

				bcopy(state, bad, owner->size);
				schema_set_integer(field, bad, in_use - 1, bit);
				expect_refusal(t, owner, bad, path, bit, bit >
				    field->maximum ? "above its maximum " :
				    "outside its mask ", false);
				if (bit <= field->maximum)
					mask_refused++;
			}
		}
next:
		free(state);
		free(bad);
	}
	TEST_CHECK(t, refused >= 6, "only %u bounds tried", refused);
	TEST_CHECK(t, mask_refused >= 1, "only %u masks tried", mask_refused);
}

/*
 * The same refusals with their exact reasons, which give the bound's
 * value, whether the schema gives it as a number or a C constant.
 */
static void
test_check_reasons(test_context_t *t)
{
	const owner_t *owner = &owners[OWNER_COUNT - 1];
	schema_rng_t rng = { 5 };
	schema_walk_t walk = make_walk(&rng, &base_context, SCHEMA_DRAW_RANDOM);
	sample_t state, bad;

	if (!draw_state(t, owner, &walk, &state))
		return;
	bad = state;
	bad.used = 6;
	expect_refusal(t, owner, &bad, "used", 6, "above its maximum 0x5",
	    true);
	bad = state;
	bad.flags = 0x10;
	expect_refusal(t, owner, &bad, "flags", 0x10, "outside its mask 0xf",
	    true);
	bad = state;
	bad.per_section[2] = SAMPLE_PER_SECTION_MAX + 1;
	expect_refusal(t, owner, &bad, "per_section[2]",
	    SAMPLE_PER_SECTION_MAX + 1, "above its maximum 0x3ff", true);
	bad = state;
	bad.tick = UINT64_MAX;
	expect_refusal(t, owner, &bad, "tick", UINT64_MAX,
	    "not below the context's tick limit", true);
	bad = state;
	bad.inner[1].level = 15;
	expect_refusal(t, owner, &bad, "inner[1].level", 15,
	    "above the context's level limit", true);
	bad = state;
	bad.sections = 5;
	expect_refusal(t, owner, &bad, "sections", 5, "above its maximum 0x4",
	    true);
}

/*
 * For every enumeration field of every public owner, found through
 * T_fields[], each value up to its maximum, in every element, encodes,
 * parses back to itself and passes T_check(), and the value after the
 * maximum, the enumeration's count when no max= narrows it, is refused.
 */
static void
test_enumerations(test_context_t *t)
{
	schema_rng_t rng = { 6 };
	schema_walk_t walk = make_walk(&rng, &base_context, SCHEMA_DRAW_RANDOM);
	unsigned int fields_seen = 0;

	for (size_t o = 0; o < OWNER_COUNT; o++) {
		const owner_t *owner = &owners[o];
		uint8_t *state = calloc(1, owner->size);
		uint8_t *parsed = calloc(1, owner->size);

		if (!TEST_REQUIRE(t, state != NULL && parsed != NULL,
		    "no memory"))
			goto next;
		for (uint32_t f = 0; f < owner->field_count; f++) {
			const cm2_schema_field_t *field = &owner->fields[f];

			if (field->kind != CM2_SCHEMA_ENUM)
				continue;
			fields_seen++;
			for (uint32_t e = 0; e < field->count; e++) {
				char path[64];

				for (uint64_t v = 0; v <= field->maximum; v++) {
					cm2_schema_writer_t writer;
					cm2_error_t error;
					buffer_t form;

					if (!draw_state(t, owner, &walk, state))
						goto next;
					schema_set_integer(field, state, e, v);
					if (owner->fix != NULL)
						owner->fix(state);
					TEST_CHECK_STATUS(t, owner->check(state,
					    &base_context, &error), CM2_OK,
					    &error);
					writer = buffer_writer(&form);
					owner->encode(state, &base_context,
					    &writer);
					bcopy(state, parsed, owner->size);
					schema_set_integer(field, parsed, e,
					    v == 0 ? 1 : 0);
					TEST_CHECK_STATUS(t, parse_form(owner,
					    parsed, &base_context, &form,
					    &error), CM2_OK, &error);
					TEST_CHECK(t, schema_get_integer(field,
					    parsed, e) == v, "%s.%s[%u]: %"
					    PRIu64 " parsed back as %" PRIu64,
					    owner->name, field->name, e, v,
					    schema_get_integer(field, parsed,
					    e));
				}
				if (!draw_state(t, owner, &walk, state))
					goto next;
				schema_set_integer(field, state, e,
				    field->maximum + 1);
				element_path(field, e, path, sizeof(path));
				TEST_CHECK(t, owner->check(state, &base_context,
				    NULL) == CM2_ERR_INVALID, "%s: %s = %"
				    PRIu64 " accepted", owner->name, path,
				    field->maximum + 1);
			}
		}
next:
		free(state);
		free(parsed);
	}
	TEST_CHECK(t, fields_seen == 2, "%u enumeration fields", fields_seen);
}

/*
 * Every random state's encoding is at most T_max_bytes() long, and a
 * state with every length, live count and provenance set at its bound
 * exactly that long.
 */
static void
test_max_bytes(test_context_t *t)
{
	schema_context_t widest = base_context;
	schema_rng_t rng = { 7 };
	schema_walk_t walk = make_walk(&rng, &base_context, SCHEMA_DRAW_RANDOM);
	schema_walk_t longest = make_walk(&rng, &widest, SCHEMA_DRAW_LONGEST);

	widest.sections = SAMPLE_SECTIONS_MAX;
	for (size_t o = 0; o < OWNER_COUNT; o++) {
		const owner_t *owner = &owners[o];
		uint8_t *state = calloc(1, owner->size);
		cm2_schema_writer_t writer;
		buffer_t form;

		if (!TEST_REQUIRE(t, state != NULL, "no memory"))
			continue;
		for (int n = 0; n < STATES; n++) {
			if (!draw_state(t, owner, &walk, state))
				break;
			writer = buffer_writer(&form);
			owner->encode(state, &base_context, &writer);
			TEST_CHECK(t, !form.overflow && form.length <=
			    owner->max_bytes(&base_context), "%s: %zu bytes, "
			    "longest %zu", owner->name, form.length,
			    owner->max_bytes(&base_context));
		}
		schema_random(&longest, owner->fields, owner->field_count,
		    state);
		writer = buffer_writer(&form);
		owner->encode(state, &widest, &writer);
		TEST_CHECK(t, !form.overflow && form.length ==
		    owner->max_bytes(&widest), "%s: longest state %zu bytes, "
		    "T_max_bytes() %zu", owner->name, form.length,
		    owner->max_bytes(&widest));
		free(state);
	}
}

/*
 * Whether one state's saved forms, written with context_a and with
 * context_b, differ.
 */
static bool
contexts_differ(void (*write)(const void *, const schema_context_t *,
    const cm2_schema_writer_t *), const void *state,
    const schema_context_t *context_a, const schema_context_t *context_b)
{
	static buffer_t form_a, form_b;
	cm2_schema_writer_t writer;

	writer = buffer_writer(&form_a);
	write(state, context_a, &writer);
	writer = buffer_writer(&form_b);
	write(state, context_b, &writer);
	return (form_a.length != form_b.length ||
	    bcmp(form_a.bytes, form_b.bytes, form_a.length) != 0);
}

/*
 * The constants state-gen derives for each owner. A fixed-size owner's
 * T_SAVED_BYTES is T_max_bytes() under every context and the length of
 * every random state's encoding. A context-free owner encodes and
 * compares with a NULL context as with one. sample, whose live
 * field reads the context, is neither.
 */
static void
test_owner_constants(test_context_t *t)
{
	schema_context_t widest = base_context;
	schema_rng_t rng = { 11 };
	schema_walk_t walk = make_walk(&rng, &base_context, SCHEMA_DRAW_RANDOM);

	widest.sections = SAMPLE_SECTIONS_MAX;
	TEST_CHECK(t, !SAMPLE_CONTEXT_FREE, "sample, whose live field reads "
	    "the context, is context-free");
	for (size_t o = 0; o < OWNER_COUNT; o++) {
		const owner_t *owner = &owners[o];
		bool fixed = owner->saved_bytes != NO_SAVED_BYTES;
		uint8_t *a = calloc(1, owner->size);
		uint8_t *b = calloc(1, owner->size);

		if (!TEST_REQUIRE(t, a != NULL && b != NULL, "no memory")) {
			free(a);
			free(b);
			continue;
		}
		if (fixed)
			TEST_CHECK(t, owner->max_bytes(&base_context) ==
			    owner->saved_bytes && owner->max_bytes(&widest) ==
			    owner->saved_bytes, "%s: T_SAVED_BYTES %zu, "
			    "T_max_bytes() %zu and %zu", owner->name,
			    owner->saved_bytes, owner->max_bytes(&base_context),
			    owner->max_bytes(&widest));
		for (int n = 0; n < STATES && t->failures == 0; n++) {
			static buffer_t form;
			cm2_schema_writer_t writer = buffer_writer(&form);

			if (!draw_state(t, owner, &walk, a) ||
			    !draw_state(t, owner, &walk, b))
				break;
			owner->encode(a, &base_context, &writer);
			if (fixed)
				TEST_CHECK(t, !form.overflow && form.length ==
				    owner->saved_bytes, "%s: a form of %zu "
				    "bytes, T_SAVED_BYTES %zu", owner->name,
				    form.length, owner->saved_bytes);
			if (!owner->context_free)
				continue;
			TEST_CHECK(t, !contexts_differ(owner->encode, a, NULL,
			    &base_context), "%s: a NULL context changed the "
			    "saved form", owner->name);
			TEST_CHECK(t, owner->differs(a, b, NULL,
			    CM2_SCHEMA_COMPARED, NULL) == owner->differs(a, b,
			    &base_context, CM2_SCHEMA_COMPARED, NULL) &&
			    !owner->differs(a, a, NULL, CM2_SCHEMA_COMPARED,
			    NULL), "%s: a NULL context changed a comparison",
			    owner->name);
		}
		free(a);
		free(b);
	}
}

/*
 * The library's decoders refuse input one byte short and a flag byte
 * of 2, and advance only past what they read.
 */
static void
test_library_decoders(test_context_t *t)
{
	static const uint8_t bytes[] = { 0x34, 0x12, 0x02 };
	cm2_schema_reader_t reader = { bytes, 2, 0 };
	cm2_error_t error;
	uint64_t value;
	uint8_t copy[4];

	TEST_CHECK_STATUS(t, cm2_schema_get_u(&reader, 4, &value, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK(t, reader.offset == 0, "a refused read advanced");
	TEST_CHECK(t, strcmp(error.message, "the form ends inside it, 2 of "
	    "its 4 bytes left") == 0, "message \"%s\"", error.message);
	TEST_CHECK_STATUS(t, cm2_schema_get_bytes(&reader, copy, 3, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(t, cm2_schema_get_u(&reader, 2, &value, &error),
	    CM2_OK, &error);
	TEST_CHECK(t, value == 0x1234 && reader.offset == 2, "read 0x%"
	    PRIx64 " to offset %zu", value, reader.offset);
	TEST_CHECK_STATUS(t, cm2_schema_get_bool(&reader, &value, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK(t, strcmp(error.message, "the form ends before it") == 0,
	    "message \"%s\"", error.message);

	reader.length = 3;
	TEST_CHECK_STATUS(t, cm2_schema_get_bool(&reader, &value, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK(t, strcmp(error.message, "a flag byte 0x02, not 0 or 1") ==
	    0, "message \"%s\"", error.message);
	TEST_CHECK(t, reader.offset == 2, "a refused flag advanced");

	/* A path in front of a message, and a NULL record keeps the status. */
	(void)cm2_error_set(&error, CM2_ERR_INVALID, "inner");
	TEST_CHECK(t, cm2_schema_prefix(&error, CM2_ERR_INVALID, "words", 3) ==
	    CM2_ERR_INVALID && strcmp(error.message, "words[3]: inner") == 0,
	    "prefix gave \"%s\"", error.message);
	TEST_CHECK(t, cm2_schema_nest(&error, CM2_ERR_MISMATCH, "cells",
	    CM2_SCHEMA_SCALAR) == CM2_ERR_MISMATCH && error.status ==
	    CM2_ERR_MISMATCH && strcmp(error.message,
	    "cells.words[3]: inner") == 0, "nest gave \"%s\"", error.message);
	TEST_CHECK(t, cm2_schema_nest(NULL, CM2_ERR_INVALID, "x", 0) ==
	    CM2_ERR_INVALID, "nest without a record lost the status");
}

/* Parse a provenance encoding given as 16-bit words. */
static cm2_status_t
parse_prov(const uint16_t *words, size_t count, febi_prov_t *prov,
    cm2_error_t *error, size_t *offset)
{
	uint8_t bytes[2 * (CM2_INFERENCE_COUNT + 2)];
	cm2_schema_reader_t reader = { bytes, 2 * count, 0 };
	cm2_status_t status;

	for (size_t i = 0; i < count; i++) {
		bytes[2 * i] = (uint8_t)words[i];
		bytes[2 * i + 1] = (uint8_t)(words[i] >> 8);
	}
	status = febi_prov_parse(&reader, prov, error);
	*offset = reader.offset;
	return (status);
}

/*
 * The provenance decoder refuses a count larger than the bytes left or
 * the registry, identifiers out of order or repeated, identifier 0 and
 * CM2_INFERENCE_COUNT, and reads back what the encoder wrote.
 */
static void
test_prov_decoder(test_context_t *t)
{
	const uint16_t last = CM2_INFERENCE_COUNT - 1;
	uint16_t words[CM2_INFERENCE_COUNT + 2];
	febi_prov_t prov, read;
	cm2_schema_writer_t writer;
	cm2_error_t error;
	buffer_t form;
	size_t offset;

	words[0] = 2;
	words[1] = 3;
	TEST_CHECK_STATUS(t, parse_prov(words, 2, &prov, &error, &offset),
	    CM2_ERR_INVALID, &error);
	words[0] = CM2_INFERENCE_COUNT;
	for (uint16_t i = 1; i <= CM2_INFERENCE_COUNT; i++)
		words[i] = i;
	TEST_CHECK_STATUS(t, parse_prov(words, CM2_INFERENCE_COUNT + 1, &prov,
	    &error, &offset), CM2_ERR_INVALID, &error);
	words[0] = 2;
	words[1] = 4;
	words[2] = 3;
	TEST_CHECK_STATUS(t, parse_prov(words, 3, &prov, &error, &offset),
	    CM2_ERR_INVALID, &error);
	words[2] = 4;
	TEST_CHECK_STATUS(t, parse_prov(words, 3, &prov, &error, &offset),
	    CM2_ERR_INVALID, &error);
	words[0] = 1;
	words[1] = 0;
	TEST_CHECK_STATUS(t, parse_prov(words, 2, &prov, &error, &offset),
	    CM2_ERR_INVALID, &error);
	words[1] = CM2_INFERENCE_COUNT;
	TEST_CHECK_STATUS(t, parse_prov(words, 2, &prov, &error, &offset),
	    CM2_ERR_INVALID, &error);
	words[1] = last;
	TEST_CHECK_STATUS(t, parse_prov(words, 2, &prov, &error, &offset),
	    CM2_OK, &error);
	TEST_CHECK(t, febi_prov_equal(prov, febi_prov_of(last)) &&
	    offset == 4, "read the wrong set, to offset %zu", offset);

	/* Every identifier: the longest set, FEBI_PROV_MAX_BYTES long. */
	prov = febi_prov_none();
	for (int id = 1; id < CM2_INFERENCE_COUNT; id++)
		febi_prov_add(&prov, (cm2_inference_t)id);
	writer = buffer_writer(&form);
	febi_prov_encode(&prov, &writer);
	TEST_CHECK(t, form.length == FEBI_PROV_MAX_BYTES, "the full set is "
	    "%zu bytes", form.length);
	{
		cm2_schema_reader_t reader = { form.bytes, form.length, 0 };

		TEST_CHECK_STATUS(t, febi_prov_parse(&reader, &read, &error),
		    CM2_OK, &error);
		TEST_CHECK(t, febi_prov_equal(prov, read) && reader.offset ==
		    form.length, "the full set did not read back");
	}
}

/* Whether a layout function wrote exactly the expected text. */
static void
expect_layout(test_context_t *t, void (*layout)(const cm2_schema_writer_t *),
    const char *name, const char *expected)
{
	cm2_schema_writer_t writer;
	buffer_t text;

	writer = buffer_writer(&text);
	layout(&writer);
	TEST_CHECK(t, !text.overflow && text.length == strlen(expected) &&
	    bcmp(text.bytes, expected, text.length) == 0, "%s: the layout "
	    "text is \"%.*s\"", name, (int)text.length,
	    (const char *)text.bytes);
}

/*
 * T_layout() writes the enumerations the saved fields use, then each owner
 * reached, an owner before those that hold it, with one field line per
 * saved field in encoding order: kind, the count formatted from its
 * constant, live or length= as declared. A transient field, sample's
 * scratch and dirty and a cell's fresh, pending, note and noted, has no
 * line; a private owner's text is the same as a public one's.
 */
static void
test_layout(test_context_t *t)
{
	expect_layout(t, sample_layout, "sample",
	    "enum sample_mode off=0 slow=1 fast=2\n"
	    "owner sample_pair\n"
	    "field low u8\n"
	    "field high u8\n"
	    "owner sample_config\n"
	    "field limit u16\n"
	    "field digest bytes:8\n"
	    "owner sample_inner\n"
	    "field level u4\n"
	    "field armed bool\n"
	    "field mode enum:sample_mode\n"
	    "owner sample\n"
	    "field tick u64\n"
	    "field sections u8\n"
	    "field used u3\n"
	    "field words u12 count=5 length=used\n"
	    "field flags u8\n"
	    "field mode enum:sample_mode\n"
	    "field valid bool\n"
	    "field data u32\n"
	    "field tag bytes:4\n"
	    "field marks prov\n"
	    "field history prov count=2\n"
	    "field firsts record\n"
	    "field inner owner:sample_inner count=2\n"
	    "field pair owner:sample_pair\n"
	    "field per_section u16 count=4 live\n"
	    "field config owner:sample_config\n");
	expect_layout(t, sample_box_layout_text, "sample_box",
	    "enum sample_mode off=0 slow=1 fast=2\n"
	    "owner sample_pair\n"
	    "field low u8\n"
	    "field high u8\n"
	    "owner sample_config\n"
	    "field limit u16\n"
	    "field digest bytes:8\n"
	    "owner sample_cell\n"
	    "field size u3\n"
	    "field slots u16 count=6 length=size\n"
	    "field stamp bytes:4\n"
	    "field marks prov\n"
	    "field seen record\n"
	    "owner sample_box\n"
	    "field cells_in_use u8\n"
	    "field generation u64\n"
	    "field cells owner:sample_cell count=3 live\n"
	    "field pairs owner:sample_pair count=3 live\n"
	    "field mode enum:sample_mode\n"
	    "field key bytes:4\n"
	    "field config owner:sample_config\n"
	    "field sealed bool\n"
	    "field seal u16\n"
	    "field seal_tag bytes:2\n");
	expect_layout(t, sample_pair_layout, "sample_pair",
	    "owner sample_pair\n"
	    "field low u8\n"
	    "field high u8\n");
}

/* Read a record from a byte form, with the offset the reader reached. */
static cm2_status_t
parse_record(const uint8_t *bytes, size_t length,
    cm2_inference_record_t *record, cm2_error_t *error, size_t *offset)
{
	cm2_schema_reader_t reader = { bytes, length, 0 };
	cm2_status_t status;

	status = cm2_schema_get_record(&reader, record, error);
	*offset = reader.offset;
	return (status);
}

/* Whether the record decoder refused bytes with the message expected. */
static void
expect_record_refused(test_context_t *t, const uint8_t *bytes,
    size_t length, const char *message)
{
	cm2_inference_record_t record;
	cm2_error_t error;
	size_t offset;

	if (TEST_REQUIRE_STATUS(t, parse_record(bytes, length, &record,
	    &error, &offset), CM2_ERR_INVALID, &error))
		TEST_CHECK(t, strcmp(error.message, message) == 0, "\"%s\", "
		    "not \"%s\"", error.message, message);
}

/*
 * The record codec: a 2-byte count, then entries of an increasing 2-byte
 * identifier and an 8-byte first cycle below 2^63, least significant byte
 * first. The decoder refuses a count above the registry or the bytes left,
 * identifiers 0 and CM2_INFERENCE_COUNT, identifiers repeated or
 * decreasing, and a cycle of 2^63; it reads back what the encoder wrote,
 * whose longest form is CM2_SCHEMA_RECORD_MAX_BYTES. The encoding line
 * names this form.
 */
static void
test_record_codec(test_context_t *t)
{
	/* inference 1 at cycle 0x0102030405060708, inference 3 at 2^63 - 1 */
	static const uint8_t golden[] = {
		0x02, 0x00,
		0x01, 0x00, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01,
		0x03, 0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f,
	};
	/* The offsets of the second entry's identifier and cycle. */
	enum { SECOND_ID = 12, SECOND_CYCLE = 14 };
	const unsigned past = CM2_INFERENCE_COUNT;
	cm2_inference_record_t record, read;
	cm2_schema_writer_t writer;
	cm2_error_t error;
	uint8_t bytes[sizeof(golden)];
	uint64_t cycle = 0;
	buffer_t form;
	size_t offset;
	char message[CM2_ERROR_MESSAGE_MAX];

	TEST_CHECK(t, strcmp(CM2_SCHEMA_ENCODING, "encoding "
	    "integer=little-endian,whole-bytes bool=byte enum=integer "
	    "prov=count2,id2 record=count2,id2,cycle8") == 0,
	    "the encoding line is \"%s\"", CM2_SCHEMA_ENCODING);

	cm2_inference_record_init(&record);
	cm2_inference_exercise(&record, (cm2_inference_t)3,
	    CM2_ARRAY_CYCLE_LIMIT - 1);
	cm2_inference_exercise(&record, (cm2_inference_t)1,
	    0x0102030405060708);
	writer = buffer_writer(&form);
	cm2_schema_put_record(&writer, &record);
	TEST_CHECK(t, form.length == sizeof(golden) &&
	    bcmp(form.bytes, golden, sizeof(golden)) == 0, "the record's "
	    "form is not the golden bytes");
	TEST_CHECK_STATUS(t, parse_record(golden, sizeof(golden), &read,
	    &error, &offset), CM2_OK, &error);
	TEST_CHECK(t, bcmp(&read, &record, sizeof(record)) == 0 && offset ==
	    sizeof(golden), "the golden record did not read back");

	/* An empty record is its count alone. */
	cm2_inference_record_init(&record);
	writer = buffer_writer(&form);
	cm2_schema_put_record(&writer, &record);
	TEST_CHECK(t, form.length == 2 && form.bytes[0] == 0 &&
	    form.bytes[1] == 0, "the empty record is %zu bytes", form.length);

	/* Refusals, each from a copy of the golden bytes. */
	bcopy(golden, bytes, sizeof(bytes));
	bytes[0] = (uint8_t)(past & 0xff);
	bytes[1] = (uint8_t)(past >> 8);
	(void)snprintf(message, sizeof(message), "a record of %u entries, "
	    "more than the registry's %d", past, CM2_INFERENCE_COUNT - 1);
	expect_record_refused(t, bytes, sizeof(bytes), message);
	expect_record_refused(t, golden, sizeof(golden) - 1,
	    "a record of 2 entries in 19 bytes");
	TEST_CHECK_STATUS(t, parse_record(golden, 1, &read, &error, &offset),
	    CM2_ERR_INVALID, &error);

	bcopy(golden, bytes, sizeof(bytes));
	bytes[2] = 0;
	expect_record_refused(t, bytes, sizeof(bytes), "inference identifier "
	    "0, which this build's registry does not hold");
	bytes[2] = (uint8_t)(past & 0xff);
	bytes[3] = (uint8_t)(past >> 8);
	(void)snprintf(message, sizeof(message), "inference identifier %u, "
	    "which this build's registry does not hold", past);
	expect_record_refused(t, bytes, sizeof(bytes), message);

	bcopy(golden, bytes, sizeof(bytes));
	bytes[SECOND_ID] = 0x01;
	expect_record_refused(t, bytes, sizeof(bytes), "inference identifier "
	    "1 after 1, not increasing");
	bytes[2] = 0x03;
	expect_record_refused(t, bytes, sizeof(bytes), "inference identifier "
	    "1 after 3, not increasing");

	bcopy(golden, bytes, sizeof(bytes));
	bzero(bytes + SECOND_CYCLE, 7);
	bytes[SECOND_CYCLE + 7] = 0x80;
	expect_record_refused(t, bytes, sizeof(bytes), "inference 3 first "
	    "exercised at cycle 0x8000000000000000, 2^63 or more");

	/* Every identifier: the longest record. */
	cm2_inference_record_init(&record);
	for (int id = 1; id < CM2_INFERENCE_COUNT; id++)
		cm2_inference_exercise(&record, (cm2_inference_t)id,
		    (uint64_t)id * 0x0101);
	writer = buffer_writer(&form);
	cm2_schema_put_record(&writer, &record);
	TEST_CHECK(t, form.length == CM2_SCHEMA_RECORD_MAX_BYTES, "the full "
	    "record is %zu bytes", form.length);
	TEST_CHECK_STATUS(t, parse_record(form.bytes, form.length, &read,
	    &error, &offset), CM2_OK, &error);
	TEST_CHECK(t, bcmp(&read, &record, sizeof(record)) == 0 && offset ==
	    form.length, "the full record did not read back");
	TEST_CHECK(t, cm2_inference_exercised(&read, (cm2_inference_t)2,
	    &cycle) && cycle == 0x0202, "inference 2 at cycle 0x%" PRIx64,
	    cycle);

	/* The check: NONE never exercised, every cycle below 2^63. */
	TEST_CHECK(t, cm2_schema_record_valid(&record), "a full record "
	    "refused");
	read = record;
	read.first_cycle[CM2_INFERENCE_NONE] = 0;
	TEST_CHECK(t, !cm2_schema_record_valid(&read), "NONE admitted");
	read = record;
	read.first_cycle[1] = CM2_ARRAY_CYCLE_LIMIT;
	TEST_CHECK(t, !cm2_schema_record_valid(&read), "a cycle of 2^63 "
	    "admitted");
}

/* A random sample its check accepts, and its saved form. */
static bool
sample_with_form(test_context_t *t, schema_rng_t *rng, sample_t *state,
    buffer_t *form)
{
	schema_walk_t walk = make_walk(rng, &base_context, SCHEMA_DRAW_RANDOM);
	cm2_schema_writer_t writer;

	if (!draw_state(t, &owners[OWNER_COUNT - 1], &walk, state))
		return (false);
	writer = buffer_writer(form);
	sample_encode(state, &base_context, &writer);
	return (true);
}

/*
 * A restore refused with status and message leaves the destination
 * byte for byte as it was. The copy is made with bcopy(), so its padding
 * equals the destination's too.
 */
static void
expect_restore_refused(test_context_t *t, const sample_t *destination,
    const uint8_t *bytes, size_t length, cm2_status_t status,
    const char *message)
{
	sample_t restored;
	cm2_error_t error;

	bcopy(destination, &restored, sizeof(restored));
	if (!TEST_REQUIRE_STATUS(t, sample_restore(&restored, &base_context,
	    bytes, length, &error), status, &error))
		return;
	TEST_CHECK(t, strcmp(error.message, message) == 0, "\"%s\", not "
	    "\"%s\"", error.message, message);
	TEST_CHECK(t, bcmp(&restored, destination, sizeof(restored)) == 0,
	    "a refused restore changed its destination");
	TEST_CHECK(t, sample_restore(&restored, &base_context, bytes, length,
	    NULL) == status, "without an error record, another status");
}

/*
 * sample_restore() reads a random state's form back, sets each transient
 * field to its restore= value, and refuses a form one byte short, one
 * byte long, or longer than the longest, leaving the destination as it
 * was.
 */
static void
test_restore(test_context_t *t)
{
	schema_rng_t rng = { 8 };

	for (int n = 0; n < STATES; n++) {
		sample_t state, restored;
		cm2_schema_difference_t difference;
		cm2_error_t error;
		buffer_t form;
		char message[CM2_ERROR_MESSAGE_MAX];
		size_t longest = sample_max_bytes(&base_context);

		if (!sample_with_form(t, &rng, &state, &form))
			return;
		restored = state;
		restored.scratch.busy = true;
		restored.dirty = false;
		cm2_inference_exercise(&restored.scratch.recent,
		    CM2_INFERENCE_POWER_UP_ZERO, 3);
		if (!TEST_REQUIRE_STATUS(t, sample_restore(&restored,
		    &base_context, form.bytes, form.length, &error), CM2_OK,
		    &error))
			return;
		TEST_CHECK(t, !sample_differs(&state, &restored, &base_context,
		    CM2_SCHEMA_SAVED, &difference), "restored state differs "
		    "at %s", difference.path);
		TEST_CHECK(t, !restored.scratch.busy && restored.dirty &&
		    restored.scratch.cache[0] == SAMPLE_CACHE_EMPTY &&
		    restored.scratch.cache[1] == SAMPLE_CACHE_EMPTY &&
		    cm2_inference_record_empty(&restored.scratch.recent),
		    "transient fields not at their restore= values");

		if (n % 10 == 0) {
			sample_t before;

			bcopy(&restored, &before, sizeof(before));
			TEST_CHECK_STATUS(t, sample_restore(&restored,
			    &base_context, form.bytes, form.length - 1, &error),
			    CM2_ERR_INVALID, &error);
			TEST_CHECK(t, bcmp(&restored, &before,
			    sizeof(restored)) == 0, "a refused short form "
			    "changed its destination");
		}
		if (form.length < longest && n % 10 == 0) {
			form.bytes[form.length] = 0;
			(void)snprintf(message, sizeof(message), "sample: 1 "
			    "bytes left over after its saved form");
			expect_restore_refused(t, &restored, form.bytes,
			    form.length + 1, CM2_ERR_INVALID, message);
		}
	}

	{
		static uint8_t long_form[BUFFER_BYTES];
		size_t longest = sample_max_bytes(&base_context);
		sample_t destination;
		char message[CM2_ERROR_MESSAGE_MAX];
		buffer_t form;

		if (!sample_with_form(t, &rng, &destination, &form))
			return;
		(void)snprintf(message, sizeof(message), "sample: a saved form "
		    "of %zu bytes, above its longest, %zu", longest + 1,
		    longest);
		expect_restore_refused(t, &destination, long_form, longest + 1,
		    CM2_ERR_INVALID, message);
	}
}

/*
 * A form refused at its last element, a parameter nested two owners
 * deep, leaves the destination unchanged and names both values; so does
 * one refused at its first, and one refused by a check hook. A form with
 * both, a parameter unlike the machine's at its end and an element its
 * check refuses at its start, is a mismatch: the preflight compares
 * every parameter before any element is checked.
 */
static void
test_restore_refusals(test_context_t *t)
{
	schema_rng_t rng = { 9 };
	sample_t state, destination;
	char message[CM2_ERROR_MESSAGE_MAX];
	buffer_t form;

	if (!sample_with_form(t, &rng, &state, &form))
		return;

	/* config.limit and config.digest end the form. */
	destination = state;
	destination.config.limit = (uint16_t)(state.config.limit ^ 0x100);
	(void)snprintf(message, sizeof(message), "sample.config.limit = 0x%x: "
	    "unlike the machine's 0x%x", state.config.limit,
	    destination.config.limit);
	expect_restore_refused(t, &destination, form.bytes, form.length,
	    CM2_ERR_MISMATCH, message);

	destination = state;
	bzero(destination.config.digest.bytes, 8);
	state.config.digest.bytes[0] |= 1;
	{
		cm2_schema_writer_t writer = buffer_writer(&form);

		sample_encode(&state, &base_context, &writer);
	}
	(void)snprintf(message, sizeof(message), "sample.config.digest = "
	    "%02x%02x%02x%02x%02x%02x%02x%02x: unlike the machine's "
	    "0000000000000000", state.config.digest.bytes[0],
	    state.config.digest.bytes[1], state.config.digest.bytes[2],
	    state.config.digest.bytes[3], state.config.digest.bytes[4],
	    state.config.digest.bytes[5], state.config.digest.bytes[6],
	    state.config.digest.bytes[7]);
	expect_restore_refused(t, &destination, form.bytes, form.length,
	    CM2_ERR_MISMATCH, message);

	/* The first element: a tick at the context's limit. */
	{
		schema_context_t strict = base_context;
		cm2_error_t error;
		sample_t restored = state;

		strict.tick_limit = state.tick;
		TEST_CHECK_STATUS(t, sample_restore(&restored, &strict,
		    form.bytes, form.length, &error), CM2_ERR_INVALID, &error);
		(void)snprintf(message, sizeof(message), "sample.tick = 0x%"
		    PRIx64 ": not below the context's tick limit", state.tick);
		TEST_CHECK(t, strcmp(error.message, message) == 0, "\"%s\"",
		    error.message);

		/* Both: the mismatch at the end outranks the tick. */
		restored = state;
		restored.config.limit = (uint16_t)(state.config.limit ^ 0x100);
		TEST_CHECK_STATUS(t, sample_restore(&restored, &strict,
		    form.bytes, form.length, &error), CM2_ERR_MISMATCH, &error);
		(void)snprintf(message, sizeof(message), "sample.config.limit = "
		    "0x%x: unlike the machine's 0x%x", state.config.limit,
		    restored.config.limit);
		TEST_CHECK(t, strcmp(error.message, message) == 0, "\"%s\"",
		    error.message);
	}
}

/* Encode a sample as it stands, checks or no, and restore it. */
static cm2_status_t
restore_unchecked(const sample_t *state, cm2_error_t *error)
{
	sample_t restored = *state;
	cm2_schema_writer_t writer;
	buffer_t form;

	writer = buffer_writer(&form);
	sample_encode(state, &base_context, &writer);
	return (sample_restore(&restored, &base_context, form.bytes,
	    form.length, error));
}

/*
 * Each relation and unless rule refuses two elements valid alone,
 * whichever comes first in the form: the restore runs them after its
 * element pass. data and tag follow valid, their flag; used precedes
 * valid, which the relation hook joins it to.
 */
static void
test_relations(test_context_t *t)
{
	static const char *const expected[] = {
		"sample.data = 0x5: nonzero while valid is false",
		"sample.tag: nonzero while valid is false",
		"sample.valid = 0x1: set while no word is in use",
		"sample.inner[0].mode = 0x2: fast while armed is false",
		"sample.inner[1]: the second element in fast mode",
		"sample.marks: holds power-up-zero",
		"sample.firsts: not empty while valid is false",
		"sample.firsts: holds power-up-zero",
	};
	schema_rng_t rng = { 10 };
	sample_t state, bad;
	cm2_error_t error;
	buffer_t form;

	if (!sample_with_form(t, &rng, &state, &form))
		return;
	state.valid = false;
	state.data = 0;
	bzero(state.tag, sizeof(state.tag));
	cm2_inference_record_init(&state.firsts);
	state.inner[0].mode = SAMPLE_MODE_SLOW;
	state.inner[1].mode = SAMPLE_MODE_SLOW;
	TEST_REQUIRE_STATUS(t, restore_unchecked(&state, &error), CM2_OK,
	    &error);

	for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
		bad = state;
		switch (i) {
		case 0:
			bad.data = 5;
			break;
		case 1:
			bad.tag[3] = 1;
			break;
		case 2:
			bad.valid = true;
			bad.used = 0;
			break;
		case 3:
			bad.inner[0].mode = SAMPLE_MODE_FAST;
			bad.inner[0].armed = false;
			break;
		case 4:
			bad.inner[1].mode = SAMPLE_MODE_FAST;
			bad.inner[1].armed = true;
			break;
		case 5:
			febi_prov_add(&bad.marks, CM2_INFERENCE_POWER_UP_ZERO);
			break;
		case 6:
			cm2_inference_exercise(&bad.firsts,
			    CM2_INFERENCE_NEXUS_POWER_UP, 9);
			break;
		default:
			bad.valid = true;
			bad.used = 1;
			cm2_inference_exercise(&bad.firsts,
			    CM2_INFERENCE_POWER_UP_ZERO, 9);
			break;
		}
		if (!TEST_REQUIRE_STATUS(t, restore_unchecked(&bad, &error),
		    CM2_ERR_INVALID, &error))
			continue;
		TEST_CHECK(t, strcmp(error.message, expected[i]) == 0,
		    "\"%s\", not \"%s\"", error.message, expected[i]);
	}
}

/*
 * A transient owner's relations hold where a public owner's do: after a
 * restore gives its fields their restore= values, and in T_check(). With
 * a cache limit below SAMPLE_CACHE_EMPTY, the restore= value of
 * sample_scratch.cache, every restore is refused and leaves its
 * destination as it was, and the check refuses a cache byte above the
 * limit.
 */
static void
test_transient_relations(test_context_t *t)
{
	schema_context_t strict = base_context;
	schema_rng_t rng = { 13 };
	sample_t state, restored, bad;
	cm2_error_t error;
	buffer_t form;

	if (!sample_with_form(t, &rng, &state, &form))
		return;
	strict.cache_limit = 0x80;

	bcopy(&state, &restored, sizeof(restored));
	if (TEST_REQUIRE_STATUS(t, sample_restore(&restored, &strict,
	    form.bytes, form.length, &error), CM2_ERR_INVALID, &error))
		TEST_CHECK(t, strcmp(error.message, "sample.scratch.cache[0] = "
		    "0xff: above the context's cache limit") == 0, "\"%s\"",
		    error.message);
	TEST_CHECK(t, bcmp(&restored, &state, sizeof(restored)) == 0,
	    "a refused restore changed its destination");

	bcopy(&state, &bad, sizeof(bad));
	bad.scratch.cache[0] = 0x10;
	bad.scratch.cache[1] = 0x90;
	if (TEST_REQUIRE_STATUS(t, sample_check(&bad, &strict, &error),
	    CM2_ERR_INVALID, &error))
		TEST_CHECK(t, strcmp(error.message, "scratch.cache[1] = 0x90: "
		    "above the context's cache limit") == 0, "\"%s\"",
		    error.message);
	bad.scratch.cache[1] = 0x80;
	TEST_CHECK_STATUS(t, sample_check(&bad, &strict, &error), CM2_OK,
	    &error);
}

/*
 * Where the box's last fields begin, counted back from the end of its
 * saved form: mode (1 byte), key (4), config (a 2-byte limit and an
 * 8-byte digest), sealed (1), seal (2) and seal_tag (2).
 */
#define BOX_TAIL_MODE		20
#define BOX_TAIL_SEAL		4
#define BOX_TAIL_SEAL_TAG	2

/* The values sample_box_put_configuration() takes. */
typedef struct box_configuration {
	sample_mode_t	mode;
	uint8_t		key[4];
	sample_config_t	config;
} box_configuration_t;

static box_configuration_t
draw_configuration(schema_rng_t *rng)
{
	box_configuration_t drawn;

	bzero(&drawn, sizeof(drawn));
	drawn.mode = (sample_mode_t)schema_rng_below(rng, SAMPLE_MODE_COUNT);
	for (size_t b = 0; b < sizeof(drawn.key); b++)
		drawn.key[b] = (uint8_t)schema_rng_next(rng);
	drawn.config.limit = (uint16_t)schema_rng_next(rng);
	for (size_t b = 0; b < sizeof(drawn.config.digest.bytes); b++)
		drawn.config.digest.bytes[b] = (uint8_t)schema_rng_next(rng);
	return (drawn);
}

static void
configure_box(sample_box_t *box, const box_configuration_t *configuration)
{
	sample_box_put_configuration(box, configuration->mode,
	    configuration->key, configuration->config);
}

/*
 * Fill a box with random words, stamps, marks, seen records, pairs and a
 * seal; whether
 * a cell took a word, and so is no longer fresh.
 */
static bool
fill_box(test_context_t *t, sample_box_t *box,
    const schema_context_t *context, schema_rng_t *rng)
{
	uint8_t tag[2] = { 0, 0 };
	uint16_t seal = 0;
	bool written = false, sealed;

	for (uint32_t c = 0; c < context->cells; c++) {
		uint64_t words = schema_rng_below(rng, SAMPLE_CELL_SLOTS + 1);
		cm2_inference_record_t seen;
		uint8_t stamp[4];
		sample_pair_t pair;

		for (uint64_t w = 0; w < words; w++)
			written |= sample_box_put_word(box, c,
			    (uint16_t)schema_rng_below(rng, 0xffff));
		for (size_t b = 0; b < sizeof(stamp); b++)
			stamp[b] = (uint8_t)schema_rng_next(rng);
		sample_box_put_stamp(box, c, stamp);
		sample_box_put_marks(box, c, febi_prov_of((cm2_inference_t)(1 +
		    schema_rng_below(rng, CM2_INFERENCE_COUNT - 1))));
		cm2_inference_record_init(&seen);
		cm2_inference_exercise(&seen, (cm2_inference_t)(1 +
		    schema_rng_below(rng, CM2_INFERENCE_COUNT - 1)),
		    schema_rng_below(rng, CM2_ARRAY_CYCLE_LIMIT));
		sample_box_put_seen(box, c, &seen);
		pair.low = (uint8_t)schema_rng_next(rng);
		pair.high = (uint8_t)schema_rng_next(rng);
		sample_box_put_pair(box, c, pair);
	}

	sealed = schema_rng_below(rng, 2) != 0;
	if (sealed) {
		seal = (uint16_t)schema_rng_next(rng);
		tag[0] = (uint8_t)schema_rng_next(rng);
		tag[1] = (uint8_t)schema_rng_next(rng);
	}
	TEST_CHECK(t, sample_box_put_seal(box, sealed, seal, tag), "the box "
	    "refused a seal of 0x%x, sealed %d", seal, sealed);
	return (written);
}

/*
 * A box saved and restored into a fresh box of the same configuration
 * does not differ in the saved set; its cells are fresh again, the
 * restore= value of their transient field, so the compared set names the
 * first cell that took a word. Each form is at most the longest.
 */
static void
test_box_round_trip(test_context_t *t)
{
	schema_context_t context = base_context;
	schema_rng_t rng = { 11 };

	for (uint32_t cells = 1; cells <= SAMPLE_BOX_CELLS; cells++) {
		context.cells = cells;
		for (int n = 0; n < STATES / 10; n++) {
			sample_box_t *box = sample_box_create(&context);
			sample_box_t *copy = sample_box_create(&context);
			box_configuration_t configuration;
			cm2_schema_difference_t difference;
			cm2_schema_writer_t writer;
			cm2_error_t error;
			buffer_t form;
			bool written, differs;

			if (!TEST_REQUIRE(t, box != NULL && copy != NULL,
			    "no memory"))
				goto next;
			configuration = draw_configuration(&rng);
			configure_box(box, &configuration);
			configure_box(copy, &configuration);
			written = fill_box(t, box, &context, &rng);
			writer = buffer_writer(&form);
			sample_box_save(box, &context, &writer);
			TEST_CHECK(t, form.length <= sample_box_longest(
			    &context), "box form %zu bytes", form.length);
			if (!TEST_REQUIRE_STATUS(t, sample_box_restore(copy,
			    &context, form.bytes, form.length, &error), CM2_OK,
			    &error))
				goto next;
			TEST_CHECK(t, !sample_box_compare(box, copy, &context,
			    CM2_SCHEMA_SAVED, &difference), "restored box "
			    "differs at %s", difference.path);
			differs = sample_box_compare(box, copy, &context,
			    CM2_SCHEMA_COMPARED, &difference);
			TEST_CHECK(t, differs == written, "a box %s written "
			    "%s from its restored copy", written ? "once" :
			    "never", differs ? "differs" : "does not differ");
			if (differs)
				TEST_CHECK(t, strstr(difference.path,
				    ".fresh") != NULL, "compared set names %s",
				    difference.path);
next:
			sample_box_destroy(box);
			sample_box_destroy(copy);
		}
	}
}

/* A full box's form is exactly the longest. */
static void
test_box_longest(test_context_t *t)
{
	schema_context_t context = base_context;
	febi_prov_t every = febi_prov_none();
	cm2_inference_record_t all_seen;
	sample_box_t *box;
	cm2_schema_writer_t writer;
	buffer_t form;

	context.cells = SAMPLE_BOX_CELLS;
	box = sample_box_create(&context);
	if (!TEST_REQUIRE(t, box != NULL, "no memory"))
		return;
	cm2_inference_record_init(&all_seen);
	for (int id = 1; id < CM2_INFERENCE_COUNT; id++) {
		febi_prov_add(&every, (cm2_inference_t)id);
		cm2_inference_exercise(&all_seen, (cm2_inference_t)id,
		    CM2_ARRAY_CYCLE_LIMIT - 1);
	}
	TEST_CHECK(t, !sample_box_put_word(box, 0, 0xffff), "a cell took the "
	    "word 0xffff");
	for (uint32_t c = 0; c < SAMPLE_BOX_CELLS; c++) {
		for (uint32_t w = 0; w < SAMPLE_CELL_SLOTS; w++)
			TEST_CHECK(t, sample_box_put_word(box, c,
			    (uint16_t)w), "cell %u refused word %u", c, w);
		TEST_CHECK(t, !sample_box_put_word(box, c, 7), "a full cell "
		    "took a word");
		sample_box_put_marks(box, c, every);
		sample_box_put_seen(box, c, &all_seen);
	}
	writer = buffer_writer(&form);
	sample_box_save(box, &context, &writer);
	TEST_CHECK(t, form.length == sample_box_longest(&context), "full box "
	    "%zu bytes, longest %zu", form.length,
	    sample_box_longest(&context));
	sample_box_destroy(box);
}

/*
 * A box restore refused with status and message, after the fault is
 * planted in the box it parses into, changes nothing in the box: it
 * equals a copy taken before in the compared set, transient fields
 * included.
 */
static void
expect_box_refused(test_context_t *t, sample_box_t *box,
    const schema_context_t *context, const buffer_t *form,
    sample_box_fault_t fault, cm2_status_t status, const char *message)
{
	cm2_schema_difference_t difference;
	sample_box_t *before;
	cm2_error_t error;

	before = sample_box_duplicate(box);
	if (!TEST_REQUIRE(t, before != NULL, "no memory for a box"))
		return;
	if (TEST_REQUIRE_STATUS(t, sample_box_restore_with_fault(box, context,
	    form->bytes, form->length, fault, &error), status, &error))
		TEST_CHECK(t, strcmp(error.message, message) == 0, "\"%s\", "
		    "not \"%s\"", error.message, message);
	TEST_CHECK(t, !sample_box_compare(box, before, context,
	    CM2_SCHEMA_COMPARED, &difference), "a refused restore changed "
	    "the box at %s", difference.path);
	sample_box_destroy(before);
}

/*
 * The box's restore refuses a word the slots check refuses, a cell
 * holding words with a zero generation, another cell count, and forms
 * too long; each leaves the box as it was. The refused word in a form
 * whose mode, after it, is unlike the machine's is a mismatch: the
 * private owner's preflight compares every parameter first.
 */
static void
test_box_refusals(test_context_t *t)
{
	static const uint8_t no_key[4] = { 0, 0, 0, 0 };
	sample_config_t config;
	schema_context_t context = base_context;
	schema_context_t wider = base_context;
	schema_rng_t rng = { 12 };
	sample_box_t *box = sample_box_create(&context);
	sample_box_t *other = sample_box_create(&context);
	sample_box_t *three;
	cm2_schema_writer_t writer;
	char message[CM2_ERROR_MESSAGE_MAX];
	buffer_t form;
	size_t slot_at;

	wider.cells = 3;
	three = sample_box_create(&wider);
	if (!TEST_REQUIRE(t, box != NULL && other != NULL && three != NULL,
	    "no memory"))
		goto out;
	fill_box(t, box, &context, &rng);

	/*
	 * A cell's first word: cells_in_use (1) and generation (8), cell 0
	 * whole, then cell 1's size (1).
	 */
	(void)sample_box_put_word(other, 1, 0x1234);
	writer = buffer_writer(&form);
	sample_box_save(other, &context, &writer);
	slot_at = 1 + 8 + (1 + 4 + 2 + 2) + 1;
	TEST_CHECK(t, form.bytes[slot_at] == 0x34 &&
	    form.bytes[slot_at + 1] == 0x12, "the slot is not where expected");
	form.bytes[slot_at] = 0xff;
	form.bytes[slot_at + 1] = 0xff;
	expect_box_refused(t, box, &context, &form, SAMPLE_BOX_FAULT_NONE,
	    CM2_ERR_INVALID, "cells[1].slots[0] = 0xffff: the word 0xffff, "
	    "which a cell never holds");

	bzero(&config, sizeof(config));
	sample_box_put_configuration(other, SAMPLE_MODE_FAST, no_key, config);
	writer = buffer_writer(&form);
	sample_box_save(other, &context, &writer);
	form.bytes[slot_at] = 0xff;
	form.bytes[slot_at + 1] = 0xff;
	expect_box_refused(t, box, &context, &form, SAMPLE_BOX_FAULT_NONE,
	    CM2_ERR_MISMATCH, "mode = 0x2: unlike the machine's 0x0");
	sample_box_put_configuration(other, SAMPLE_MODE_OFF, no_key, config);

	sample_box_put_generation(other, 0);
	writer = buffer_writer(&form);
	sample_box_save(other, &context, &writer);
	expect_box_refused(t, box, &context, &form, SAMPLE_BOX_FAULT_NONE,
	    CM2_ERR_INVALID, "generation = 0x0: zero while a cell in use "
	    "holds a word");

	/* A three-cell form, read with a context of three, into two. */
	writer = buffer_writer(&form);
	sample_box_save(three, &wider, &writer);
	{
		cm2_error_t error;

		TEST_CHECK_STATUS(t, sample_box_restore(box, &wider,
		    form.bytes, form.length, &error), CM2_ERR_MISMATCH,
		    &error);
		TEST_CHECK(t, strcmp(error.message, "cells_in_use = 0x3: "
		    "unlike the machine's 0x2") == 0, "\"%s\"", error.message);
	}

	bzero(&form, sizeof(form));
	form.length = sample_box_longest(&context) + 1;
	(void)snprintf(message, sizeof(message), "sample_box: a saved form of "
	    "%zu bytes, above its longest, %zu", form.length,
	    form.length - 1);
	expect_box_refused(t, box, &context, &form, SAMPLE_BOX_FAULT_NONE,
	    CM2_ERR_INVALID, message);

	writer = buffer_writer(&form);
	sample_box_save(other, &context, &writer);
	form.length++;
	expect_box_refused(t, box, &context, &form, SAMPLE_BOX_FAULT_NONE,
	    CM2_ERR_INVALID, "sample_box: 1 bytes left over after its saved "
	    "form");
out:
	sample_box_destroy(box);
	sample_box_destroy(other);
	sample_box_destroy(three);
}

/*
 * The box's parameters, an enumeration, a byte string and a nested
 * public owner, each refuse a form unlike the machine's, the
 * enumeration's value above its maximum among them, since it differs
 * from the machine's too; the unless= rules of the seal refuse a
 * nonzero number or tag while the box is unsealed.
 */
static void
test_box_parameters_and_unless(test_context_t *t)
{
	static const uint8_t no_key[4] = { 0, 0, 0, 0 };
	static const uint8_t key[4] = { 1, 2, 3, 4 };
	schema_context_t context = base_context;
	sample_box_t *box = sample_box_create(&context);
	sample_box_t *other = sample_box_create(&context);
	sample_config_t config;
	cm2_schema_writer_t writer;
	buffer_t form;

	if (!TEST_REQUIRE(t, box != NULL && other != NULL, "no memory"))
		goto out;
	bzero(&config, sizeof(config));

	sample_box_put_configuration(other, SAMPLE_MODE_FAST, no_key, config);
	writer = buffer_writer(&form);
	sample_box_save(other, &context, &writer);
	expect_box_refused(t, box, &context, &form, SAMPLE_BOX_FAULT_NONE,
	    CM2_ERR_MISMATCH, "mode = 0x2: unlike the machine's 0x0");

	form.bytes[form.length - BOX_TAIL_MODE] = SAMPLE_MODE_COUNT;
	expect_box_refused(t, box, &context, &form, SAMPLE_BOX_FAULT_NONE,
	    CM2_ERR_MISMATCH, "mode = 0x3: unlike the machine's 0x0");

	sample_box_put_configuration(other, SAMPLE_MODE_OFF, key, config);
	writer = buffer_writer(&form);
	sample_box_save(other, &context, &writer);
	expect_box_refused(t, box, &context, &form, SAMPLE_BOX_FAULT_NONE,
	    CM2_ERR_MISMATCH, "key = 01020304: unlike the machine's 00000000");

	config.limit = 7;
	sample_box_put_configuration(other, SAMPLE_MODE_OFF, no_key, config);
	writer = buffer_writer(&form);
	sample_box_save(other, &context, &writer);
	expect_box_refused(t, box, &context, &form, SAMPLE_BOX_FAULT_NONE,
	    CM2_ERR_MISMATCH, "config.limit = 0x7: unlike the machine's 0x0");

	/* An unsealed box's form, with a seal number, then a tag. */
	writer = buffer_writer(&form);
	sample_box_save(box, &context, &writer);
	form.bytes[form.length - BOX_TAIL_SEAL] = 0x34;
	form.bytes[form.length - BOX_TAIL_SEAL + 1] = 0x12;
	expect_box_refused(t, box, &context, &form, SAMPLE_BOX_FAULT_NONE,
	    CM2_ERR_INVALID, "seal = 0x1234: nonzero while sealed is false");
	writer = buffer_writer(&form);
	sample_box_save(box, &context, &writer);
	form.bytes[form.length - BOX_TAIL_SEAL_TAG + 1] = 1;
	expect_box_refused(t, box, &context, &form, SAMPLE_BOX_FAULT_NONE,
	    CM2_ERR_INVALID, "seal_tag: nonzero while sealed is false");
out:
	sample_box_destroy(box);
	sample_box_destroy(other);
}

/*
 * A restore checks what the owning file's writers leave: a slots hook
 * that does not count the word it stores, and a cell left not fresh,
 * with pending marks, with a note or with an inference noted, are each
 * a bug in the owning file, CM2_ERR_INTERNAL, and change nothing.
 */
static void
test_box_writer_faults(test_context_t *t)
{
	static const struct {
		sample_box_fault_t	 fault;
		const char		*message;
	} faults[] = {
		{ SAMPLE_BOX_FAULT_UNCOUNTED, "cells[0].size = 0x0: not the "
		    "count of the elements of slots stored" },
		{ SAMPLE_BOX_FAULT_WRITTEN, "cells[0].fresh = 0x0: not its "
		    "value after a restore" },
		{ SAMPLE_BOX_FAULT_PENDING, "cells[0].pending: not empty "
		    "after a restore" },
		{ SAMPLE_BOX_FAULT_NOTE, "cells[0].note: not zero after a "
		    "restore" },
		{ SAMPLE_BOX_FAULT_NOTED, "cells[0].noted: not empty after a "
		    "restore" },
	};
	schema_context_t context = base_context;
	sample_box_t *box = sample_box_create(&context);
	sample_box_t *other = sample_box_create(&context);
	cm2_schema_writer_t writer;
	cm2_error_t error;
	buffer_t form;

	if (!TEST_REQUIRE(t, box != NULL && other != NULL, "no memory"))
		goto out;
	(void)sample_box_put_word(other, 0, 0x55);
	writer = buffer_writer(&form);
	sample_box_save(other, &context, &writer);
	TEST_REQUIRE_STATUS(t, sample_box_restore_with_fault(box, &context,
	    form.bytes, form.length, SAMPLE_BOX_FAULT_NONE, &error), CM2_OK,
	    &error);
	for (size_t i = 0; i < sizeof(faults) / sizeof(faults[0]); i++)
		expect_box_refused(t, box, &context, &form, faults[i].fault,
		    CM2_ERR_INTERNAL, faults[i].message);
out:
	sample_box_destroy(box);
	sample_box_destroy(other);
}

/* A parse into a box with no restore open. */
typedef struct unopened_parse {
	sample_box_t		*box;
	const schema_context_t	*context;
	const buffer_t		*form;
} unopened_parse_t;

static void
parse_unopened(void *argument)
{
	const unopened_parse_t *parse = argument;

	sample_box_parse_unopened(parse->box, parse->context,
	    parse->form->bytes, parse->form->length);
}

/*
 * Whether parsing a form into a box with no restore open stops the
 * process: run in a child, whose abort the parent sees.
 */
static bool
unopened_parse_stops(sample_box_t *box, const schema_context_t *context,
    const buffer_t *form)
{
	unopened_parse_t parse = { box, context, form };

	return (test_child_aborts(parse_unopened, &parse));
}

/*
 * The box's set and mut hooks write only during a restore: a form that
 * restores parses into the box with no restore open only to stop at the
 * first set hook.
 */
static void
test_box_hooks_need_a_restore(test_context_t *t)
{
	schema_context_t context = base_context;
	sample_box_t *box = sample_box_create(&context);
	cm2_schema_writer_t writer;
	cm2_error_t error;
	buffer_t form;

	if (!TEST_REQUIRE(t, box != NULL, "no memory"))
		return;
	writer = buffer_writer(&form);
	sample_box_save(box, &context, &writer);
	TEST_CHECK_STATUS(t, sample_box_restore(box, &context, form.bytes,
	    form.length, &error), CM2_OK, &error);
	TEST_CHECK(t, unopened_parse_stops(box, &context, &form), "a parse "
	    "with no restore open did not stop");
	sample_box_destroy(box);
}

/*
 * T_differs() over a box names a nested private element's path, a
 * nested public parameter's and a byte string's.
 */
static void
test_box_differs(test_context_t *t)
{
	static const uint8_t no_key[4] = { 0, 0, 0, 0 };
	static const uint8_t tag_a[2] = { 1, 2 }, tag_b[2] = { 1, 3 };
	schema_context_t context = base_context;
	sample_box_t *a = sample_box_create(&context);
	sample_box_t *b = sample_box_create(&context);
	cm2_schema_difference_t difference;
	sample_config_t config;

	if (!TEST_REQUIRE(t, a != NULL && b != NULL, "no memory"))
		goto out;
	for (uint16_t w = 0; w < 3; w++) {
		(void)sample_box_put_word(a, 1, w);
		(void)sample_box_put_word(b, 1, w == 2 ? 9 : w);
	}
	TEST_CHECK(t, sample_box_compare(a, b, &context, CM2_SCHEMA_SAVED,
	    &difference) && strcmp(difference.path, "cells[1].slots[2]") == 0 &&
	    difference.a == 2 && difference.b == 9, "differs named %s",
	    difference.path);
	TEST_CHECK(t, !sample_box_compare(a, a, &context, CM2_SCHEMA_RESET,
	    NULL), "a box differs from itself");

	/* Two fresh boxes, unlike in config.limit, then in seal_tag. */
	sample_box_destroy(a);
	sample_box_destroy(b);
	a = sample_box_create(&context);
	b = sample_box_create(&context);
	if (!TEST_REQUIRE(t, a != NULL && b != NULL, "no memory"))
		goto out;
	bzero(&config, sizeof(config));
	config.limit = 1;
	sample_box_put_configuration(b, SAMPLE_MODE_OFF, no_key, config);
	sample_box_put_generation(b, 0);
	TEST_CHECK(t, sample_box_compare(a, b, &context, CM2_SCHEMA_SAVED,
	    &difference) && strcmp(difference.path, "config.limit") == 0,
	    "differs named %s", difference.path);
	TEST_CHECK(t, !sample_box_compare(a, b, &context, CM2_SCHEMA_RESET,
	    NULL), "a parameter differs in the reset set");

	config.limit = 0;
	sample_box_put_configuration(b, SAMPLE_MODE_OFF, no_key, config);
	TEST_CHECK(t, sample_box_put_seal(a, true, 5, tag_a) &&
	    sample_box_put_seal(b, true, 5, tag_b), "a seal was refused");
	sample_box_put_generation(a, 0);
	sample_box_put_generation(b, 0);
	TEST_CHECK(t, sample_box_compare(a, b, &context, CM2_SCHEMA_SAVED,
	    &difference) && strcmp(difference.path, "seal_tag") == 0,
	    "differs named %s", difference.path);
out:
	sample_box_destroy(a);
	sample_box_destroy(b);
}

int
main(void)
{
	static const test_case_t cases[] = {
		TEST_CASE(test_sample_sets),
		TEST_CASE(test_round_trip),
		TEST_CASE(test_flip),
		TEST_CASE(test_reset),
		TEST_CASE(test_check_bounds),
		TEST_CASE(test_check_reasons),
		TEST_CASE(test_enumerations),
		TEST_CASE(test_max_bytes),
		TEST_CASE(test_owner_constants),
		TEST_CASE(test_library_decoders),
		TEST_CASE(test_prov_decoder),
		TEST_CASE(test_record_codec),
		TEST_CASE(test_layout),
		TEST_CASE(test_restore),
		TEST_CASE(test_restore_refusals),
		TEST_CASE(test_relations),
		TEST_CASE(test_transient_relations),
		TEST_CASE(test_box_round_trip),
		TEST_CASE(test_box_longest),
		TEST_CASE(test_box_refusals),
		TEST_CASE(test_box_parameters_and_unless),
		TEST_CASE(test_box_writer_faults),
		TEST_CASE(test_box_hooks_need_a_restore),
		TEST_CASE(test_box_differs),
	};

	return (test_main("state_schema", cases,
	    sizeof(cases) / sizeof(cases[0])));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Random states of a public owner of the state schema, drawn through the
 * owner's field table, T_fields[], so one walker serves every owner and
 * every owner's test covers each of its fields without naming them.
 *
 * schema_random() draws every element of every field within its bounds:
 * an integer up to its maximum and within its mask, a flag 0 or 1, any
 * bytes, a provenance set of identifiers from the registry, an inference
 * record of registry entries with cycles below CM2_ARRAY_CYCLE_LIMIT, and a
 * nested owner's element field by field. Elements past a field's length or live
 * count are drawn too; they are not state, and nothing reads them. In
 * the longest mode every length field takes its maximum and every
 * provenance set and record every identifier, so the encoding is the
 * longest the context allows.
 *
 * schema_flip() changes one element in use, chosen at random, to another
 * value within its bounds, and names it: its path, as T_differs()
 * reports it, and the sets holding it, which for an element of a nested
 * owner are those both its field and the nesting field are in.
 *
 * Neither knows an owner's check or relation hooks; a caller draws again
 * while T_check() refuses, after its fix-up for the owner's relations.
 */

#ifndef CM2_TESTS_SUPPORT_SCHEMA_RANDOM_H
#define CM2_TESTS_SUPPORT_SCHEMA_RANDOM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/schema.h"

/* A small deterministic generator (splitmix64), seeded by the test. */
typedef struct schema_rng {
	uint64_t	state;
} schema_rng_t;

uint64_t	schema_rng_next(schema_rng_t *rng);
/* A value below bound, which must not be 0. */
uint64_t	schema_rng_below(schema_rng_t *rng, uint64_t bound);

/*
 * The elements in use of the live field index of the field table
 * fields, as the owner's live hook gives them for the walk's context.
 */
typedef uint32_t	schema_live_t(const cm2_schema_field_t *fields,
			    uint32_t index, const void *context);

typedef enum schema_draw {
	SCHEMA_DRAW_RANDOM,	/* every element at random */
	SCHEMA_DRAW_LONGEST	/* lengths, provenance sets and records full */
} schema_draw_t;

typedef struct schema_walk {
	schema_rng_t	*rng;
	schema_live_t	*live;		/* NULL when no field is live */
	const void	*context;	/* passed to live */
	schema_draw_t	 draw;
} schema_walk_t;

/* What schema_flip() changed. */
typedef struct schema_flipped {
	char		path[CM2_ERROR_MESSAGE_MAX];
	uint32_t	sets;		/* CM2_SCHEMA_ bits holding it */
} schema_flipped_t;

void		schema_random(const schema_walk_t *walk,
		    const cm2_schema_field_t *fields, uint32_t field_count,
		    void *state);
/* False, changing nothing, when no element in use can change. */
bool		schema_flip(const schema_walk_t *walk,
		    const cm2_schema_field_t *fields, uint32_t field_count,
		    void *state, schema_flipped_t *flipped);

/*
 * The elements in use of field index of a state: its length field's
 * value, its live count, or its count.
 */
uint32_t	schema_in_use(const schema_walk_t *walk,
		    const cm2_schema_field_t *fields, uint32_t index,
		    const void *state);

/*
 * An integer, flag or enumeration element of a state, read and written
 * at its field's offset and size, so a test can set a value just outside
 * a bound.
 */
uint64_t	schema_get_integer(const cm2_schema_field_t *field,
		    const void *state, uint32_t element);
void		schema_set_integer(const cm2_schema_field_t *field,
		    void *state, uint32_t element, uint64_t value);

#endif /* CM2_TESTS_SUPPORT_SCHEMA_RANDOM_H */

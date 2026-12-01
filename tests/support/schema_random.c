/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Random states of a public owner through its field table (see
 * schema_random.h).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/inference.h>

#include "core/internal.h"
#include "core/schema.h"
#include "febi/febi_prov.h"
#include "support/schema_random.h"

/* How many picks schema_flip() makes before it finds nothing to change. */
#define FLIP_TRIES	64

static size_t	 element_offset(const cm2_schema_field_t *field,
		    uint32_t element);
static uint64_t	 load_integer(const cm2_schema_field_t *field,
		    const void *at);
static void	 store_integer(const cm2_schema_field_t *field, void *at,
		    uint64_t value);
static bool	 is_length_field(const cm2_schema_field_t *fields,
		    uint32_t field_count, uint32_t index);
static uint64_t	 draw_integer(schema_rng_t *rng,
		    const cm2_schema_field_t *field);
static bool	 has_two_values(const cm2_schema_field_t *field);
static febi_prov_t draw_prov(const schema_walk_t *walk);
static void	 draw_record(const schema_walk_t *walk,
		    cm2_inference_record_t *record);
static bool	 flip_element(const schema_walk_t *walk,
		    const cm2_schema_field_t *field, void *element,
		    schema_flipped_t *flipped);

uint64_t
schema_rng_next(schema_rng_t *rng)
{
	uint64_t z;

	rng->state += UINT64_C(0x9e3779b97f4a7c15);
	z = rng->state;
	z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
	z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
	return (z ^ (z >> 31));
}

uint64_t
schema_rng_below(schema_rng_t *rng, uint64_t bound)
{
	if (bound == 0)
		cm2_fatal("schema_rng_below: a bound of 0");
	return (schema_rng_next(rng) % bound);
}

void
schema_random(const schema_walk_t *walk, const cm2_schema_field_t *fields,
    uint32_t field_count, void *state)
{
	for (uint32_t i = 0; i < field_count; i++) {
		const cm2_schema_field_t *field = &fields[i];
		bool longest = walk->draw == SCHEMA_DRAW_LONGEST;

		for (uint32_t e = 0; e < field->count; e++) {
			uint8_t *element = (uint8_t *)state +
			    element_offset(field, e);
			cm2_inference_record_t record;
			febi_prov_t prov;

			switch (field->kind) {
			case CM2_SCHEMA_UINT:
			case CM2_SCHEMA_BOOL:
			case CM2_SCHEMA_ENUM:
				if (longest && is_length_field(fields,
				    field_count, i))
					store_integer(field, element,
					    field->maximum & field->mask);
				else
					store_integer(field, element,
					    draw_integer(walk->rng, field));
				break;
			case CM2_SCHEMA_BYTES:
				for (size_t b = 0; b < field->size; b++)
					element[b] =
					    (uint8_t)schema_rng_next(walk->rng);
				break;
			case CM2_SCHEMA_PROV:
				prov = draw_prov(walk);
				bcopy(&prov, element, sizeof(prov));
				break;
			case CM2_SCHEMA_RECORD:
				draw_record(walk, &record);
				bcopy(&record, element, sizeof(record));
				break;
			case CM2_SCHEMA_OWNER:
				schema_random(walk, field->nested,
				    field->nested_count, element);
				break;
			}
		}
	}
}

bool
schema_flip(const schema_walk_t *walk, const cm2_schema_field_t *fields,
    uint32_t field_count, void *state, schema_flipped_t *flipped)
{
	for (int try = 0; try < FLIP_TRIES; try++) {
		uint32_t index = (uint32_t)schema_rng_below(walk->rng,
		    field_count);
		const cm2_schema_field_t *field = &fields[index];
		uint32_t in_use = schema_in_use(walk, fields, index, state);
		uint32_t element;
		schema_flipped_t inner;

		if (in_use == 0)
			continue;
		element = (uint32_t)schema_rng_below(walk->rng, in_use);
		if (!flip_element(walk, field, (uint8_t *)state +
		    element_offset(field, element), &inner))
			continue;

		/* The element's own path, then the nested element's. */
		if (field->array)
			(void)snprintf(flipped->path, sizeof(flipped->path),
			    "%s[%u]%s%s", field->name, element,
			    inner.path[0] != '\0' ? "." : "", inner.path);
		else
			(void)snprintf(flipped->path, sizeof(flipped->path),
			    "%s%s%s", field->name,
			    inner.path[0] != '\0' ? "." : "", inner.path);
		flipped->sets = field->sets & inner.sets;
		return (true);
	}
	return (false);
}

uint32_t
schema_in_use(const schema_walk_t *walk, const cm2_schema_field_t *fields,
    uint32_t index, const void *state)
{
	const cm2_schema_field_t *field = &fields[index];
	uint64_t length;

	if (field->length_field != CM2_SCHEMA_NO_FIELD) {
		length = schema_get_integer(&fields[field->length_field], state,
		    0);
		if (length > field->count)
			cm2_fatal("schema_in_use: %s holds %llu of %u",
			    field->name, (unsigned long long)length,
			    field->count);
		return ((uint32_t)length);
	}
	if (field->live) {
		if (walk->live == NULL)
			cm2_fatal("schema_in_use: %s is live, with no hook",
			    field->name);
		return (walk->live(fields, index, walk->context));
	}
	return (field->count);
}

uint64_t
schema_get_integer(const cm2_schema_field_t *field, const void *state,
    uint32_t element)
{
	return (load_integer(field, (const uint8_t *)state +
	    element_offset(field, element)));
}

void
schema_set_integer(const cm2_schema_field_t *field, void *state,
    uint32_t element, uint64_t value)
{
	store_integer(field, (uint8_t *)state + element_offset(field, element),
	    value);
}

/* Where an element of a field begins in its owner's struct. */
static size_t
element_offset(const cm2_schema_field_t *field, uint32_t element)
{
	return (field->offset + (size_t)element * field->size);
}

/*
 * An integer, flag or enumeration element at at, of its field's size; a
 * flag stored as a bool is read as one.
 */
static uint64_t
load_integer(const cm2_schema_field_t *field, const void *at)
{
	uint8_t u8;
	uint16_t u16;
	uint32_t u32;
	uint64_t u64;
	bool flag;

	if (field->kind == CM2_SCHEMA_BOOL && field->size == sizeof(bool)) {
		bcopy(at, &flag, sizeof(flag));
		return (flag);
	}
	switch (field->size) {
	case 1:
		bcopy(at, &u8, sizeof(u8));
		return (u8);
	case 2:
		bcopy(at, &u16, sizeof(u16));
		return (u16);
	case 4:
		bcopy(at, &u32, sizeof(u32));
		return (u32);
	case 8:
		bcopy(at, &u64, sizeof(u64));
		return (u64);
	}
	cm2_fatal("load_integer: %s has %zu bytes", field->name, field->size);
}

/* Store an integer, flag or enumeration element at at. */
static void
store_integer(const cm2_schema_field_t *field, void *at, uint64_t value)
{
	uint8_t u8 = (uint8_t)value;
	uint16_t u16 = (uint16_t)value;
	uint32_t u32 = (uint32_t)value;
	bool flag = value != 0;

	if (field->kind == CM2_SCHEMA_BOOL && field->size == sizeof(bool)) {
		bcopy(&flag, at, sizeof(flag));
		return;
	}
	switch (field->size) {
	case 1:
		bcopy(&u8, at, sizeof(u8));
		return;
	case 2:
		bcopy(&u16, at, sizeof(u16));
		return;
	case 4:
		bcopy(&u32, at, sizeof(u32));
		return;
	case 8:
		bcopy(&value, at, sizeof(value));
		return;
	}
	cm2_fatal("store_integer: %s has %zu bytes", field->name, field->size);
}

/* Whether another field of the table names field index as its length. */
static bool
is_length_field(const cm2_schema_field_t *fields, uint32_t field_count,
    uint32_t index)
{
	for (uint32_t i = 0; i < field_count; i++)
		if (fields[i].length_field == index)
			return (true);
	return (false);
}

/*
 * An integer up to the field's maximum and within its mask: 0 and the
 * maximum each a quarter of the time, since bounds find bugs, and any
 * value otherwise. Masking never raises a value, so it stays in bounds.
 */
static uint64_t
draw_integer(schema_rng_t *rng, const cm2_schema_field_t *field)
{
	uint64_t value;

	switch (schema_rng_below(rng, 4)) {
	case 0:
		value = 0;
		break;
	case 1:
		value = field->maximum;
		break;
	default:
		value = field->maximum == UINT64_MAX ? schema_rng_next(rng) :
		    schema_rng_below(rng, field->maximum + 1);
		break;
	}
	return (value & field->mask);
}

/*
 * Whether an integer field takes a value other than 0: the lowest bit
 * its mask allows is at most its maximum.
 */
static bool
has_two_values(const cm2_schema_field_t *field)
{
	uint64_t lowest = field->mask & (~field->mask + 1);

	return (lowest != 0 && lowest <= field->maximum);
}

/* A set of a quarter of the registry's identifiers, or all of them. */
static febi_prov_t
draw_prov(const schema_walk_t *walk)
{
	febi_prov_t prov = febi_prov_none();

	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++)
		if (walk->draw == SCHEMA_DRAW_LONGEST ||
		    schema_rng_below(walk->rng, 4) == 0)
			febi_prov_add(&prov, (cm2_inference_t)id);
	return (prov);
}

/*
 * A record holding a quarter of the registry's entries, or all of them,
 * each at a cycle below CM2_ARRAY_CYCLE_LIMIT.
 */
static void
draw_record(const schema_walk_t *walk, cm2_inference_record_t *record)
{
	cm2_inference_record_init(record);
	for (int id = CM2_INFERENCE_NONE + 1; id < CM2_INFERENCE_COUNT; id++)
		if (walk->draw == SCHEMA_DRAW_LONGEST ||
		    schema_rng_below(walk->rng, 4) == 0)
			record->first_cycle[id] = schema_rng_below(walk->rng,
			    CM2_ARRAY_CYCLE_LIMIT);
}

/*
 * Change one element to another value within its field's bounds. The
 * path left in flipped is the part below the element: empty unless the
 * element is a nested owner's.
 */
static bool
flip_element(const schema_walk_t *walk, const cm2_schema_field_t *field,
    void *element, schema_flipped_t *flipped)
{
	cm2_inference_record_t record;
	febi_prov_t prov;
	uint64_t old, value;
	size_t byte;
	int id;

	flipped->path[0] = '\0';
	flipped->sets = CM2_SCHEMA_SAVED | CM2_SCHEMA_COMPARED |
	    CM2_SCHEMA_RESET;
	switch (field->kind) {
	case CM2_SCHEMA_UINT:
	case CM2_SCHEMA_ENUM:
		if (!has_two_values(field))
			return (false);
		old = load_integer(field, element);
		do
			value = draw_integer(walk->rng, field);
		while (value == old);
		store_integer(field, element, value);
		return (true);
	case CM2_SCHEMA_BOOL:
		store_integer(field, element, !load_integer(field, element));
		return (true);
	case CM2_SCHEMA_BYTES:
		byte = (size_t)schema_rng_below(walk->rng, field->size);
		((uint8_t *)element)[byte] ^=
		    (uint8_t)(1 + schema_rng_below(walk->rng, 255));
		return (true);
	case CM2_SCHEMA_PROV:
		bcopy(element, &prov, sizeof(prov));
		id = 1 + (int)schema_rng_below(walk->rng,
		    CM2_INFERENCE_COUNT - 1);
		if (febi_prov_has(prov, (cm2_inference_t)id))
			febi_prov_remove(&prov, (cm2_inference_t)id);
		else
			febi_prov_add(&prov, (cm2_inference_t)id);
		bcopy(&prov, element, sizeof(prov));
		return (true);
	case CM2_SCHEMA_RECORD:
		/* An entry added, or one exercised moved to another cycle. */
		bcopy(element, &record, sizeof(record));
		id = 1 + (int)schema_rng_below(walk->rng,
		    CM2_INFERENCE_COUNT - 1);
		old = record.first_cycle[id];
		do
			value = schema_rng_below(walk->rng,
			    CM2_ARRAY_CYCLE_LIMIT);
		while (value == old);
		record.first_cycle[id] = value;
		bcopy(&record, element, sizeof(record));
		return (true);
	case CM2_SCHEMA_OWNER:
		return (schema_flip(walk, field->nested, field->nested_count,
		    element, flipped));
	}
	return (false);
}

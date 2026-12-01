/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The array's state digest (cm2_array_state_digest() in <cm2/array.h>),
 * the comparison of two arrays' parts that the engine pairs make beside
 * their canonical walk, and the list of a stop record's fields the digest
 * shares with the test runner's comparison of two stops.
 *
 * A modeled part whose state a schema declares takes part in both
 * through its encode and differs hooks, in part order, so neither names
 * a part: the digest hashes the part's saved form. Each takes the part
 * from array_part_settled(), so it reads the part's canonical state.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <cm2/array.h>
#include <cm2/error.h>

#include "array/array_impl.h"
#include "core/digest.h"

_Static_assert(ARRAY_STOP_WORDS + ARRAY_STOP_TEXTS ==
    CM2_ARRAY_STOP_INFO_FIELDS,
    "array_stop_fields() reads every field of cm2_array_stop_info_t");

static bool	digest_element(void *self, const cm2_array_item_t *item,
		    uint64_t value);
static void	digest_parts(cm2_array_t *array, uint64_t *digest);
static void	digest_sink(void *self, const uint8_t *bytes,
		    size_t length);
static uint64_t	digest_text(uint64_t digest, const char *text);

array_stop_fields_t
array_stop_fields(const cm2_array_stop_info_t *stop)
{
	array_stop_fields_t fields = {
		.word = { stop->cycle, stop->reason_value, stop->chip,
		    (uint64_t)stop->inference },
		.text = { stop->reason, stop->description, stop->action,
		    stop->part, stop->detail },
	};

	return (fields);
}

/*
 * The stop is part of how a run ended: the state it leaves is the state
 * before the stopping bundle, and in strict mode the stopping inference
 * is not in the record, so two runs that stop differently can leave the
 * same canonical state.
 */
cm2_status_t
cm2_array_state_digest(cm2_array_t *array, bool with_memory,
    uint64_t *digest, cm2_error_t *error)
{
	cm2_array_stop_info_t stop;
	array_stop_fields_t fields;
	cm2_array_view_t view;
	cm2_status_t status;
	uint64_t hash = CM2_DIGEST_BASIS;

	status = cm2_array_observe(array, CM2_ARRAY_NOW, &view, error);
	if (status != CM2_OK)
		return (status);
	array_canonical_state(array, digest_element, &hash,
	    ARRAY_STATE_CHANGED_ONLY |
	    (with_memory ? 0 : ARRAY_STATE_NO_MEMORY));
	digest_parts(array, &hash);
	if (cm2_array_run_state(array) == CM2_ARRAY_STOPPED) {
		status = cm2_array_read_stop(&view, &stop, error);
		if (status != CM2_OK)
			return (status);
		fields = array_stop_fields(&stop);
		for (int i = 0; i < ARRAY_STOP_WORDS; i++)
			hash = cm2_digest_word(hash, fields.word[i]);
		for (int i = 0; i < ARRAY_STOP_TEXTS; i++)
			hash = digest_text(hash, fields.text[i]);
	}
	*digest = hash;
	return (CM2_OK);
}

bool
array_parts_differ(cm2_array_t *a, cm2_array_t *b, char *text, size_t size)
{
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const cm2_array_part_ops_t *ops = a->params.part_ops[p];
		cm2_schema_difference_t difference;
		const void *a_self, *b_self;

		if (a->params.part_state[p] != b->params.part_state[p] ||
		    (a->params.part_state[p] == CM2_ARRAY_PART_MODELED &&
		    ops->differs != b->params.part_ops[p]->differs)) {
			(void)snprintf(text, size, "part %s is modeled in one "
			    "array and not in the other",
			    cm2_array_part_name((cm2_array_part_t)p));
			return (true);
		}
		if (a->params.part_state[p] != CM2_ARRAY_PART_MODELED ||
		    ops->differs == NULL)
			continue;
		a_self = array_part_settled(a, (cm2_array_part_t)p);
		b_self = array_part_settled(b, (cm2_array_part_t)p);
		if (a_self == NULL || b_self == NULL) {
			(void)snprintf(text, size, "part %s could not be read",
			    cm2_array_part_name((cm2_array_part_t)p));
			return (true);
		}
		if (ops->differs(a_self, b_self, &difference)) {
			(void)snprintf(text, size, "part %s: %s is 0x%llx in one "
			    "array and 0x%llx in the other",
			    cm2_array_part_name((cm2_array_part_t)p),
			    difference.path, (unsigned long long)difference.a,
			    (unsigned long long)difference.b);
			return (true);
		}
	}
	return (false);
}

/* Each modeled part's saved form, in part order, after its number. */
static void
digest_parts(cm2_array_t *array, uint64_t *digest)
{
	cm2_schema_writer_t writer = { .sink = digest_sink, .self = digest };

	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const cm2_array_part_ops_t *ops = array->params.part_ops[p];
		const void *self;

		if (array->params.part_state[p] != CM2_ARRAY_PART_MODELED ||
		    ops->encode == NULL)
			continue;
		self = array_part_settled(array, (cm2_array_part_t)p);
		if (self == NULL)
			continue;
		*digest = cm2_digest_word(*digest, (uint64_t)p);
		ops->encode(self, &writer);
	}
}

static void
digest_sink(void *self, const uint8_t *bytes, size_t length)
{
	uint64_t *digest = self;

	*digest = cm2_digest_bytes(*digest, bytes, length);
}

/*
 * Hash one element of the canonical state: its item and its value. The
 * walk visits the elements in a fixed order and leaves out power-up
 * values, so equal states hash alike.
 */
static bool
digest_element(void *self, const cm2_array_item_t *item, uint64_t value)
{
	uint64_t *digest = self;

	*digest = cm2_digest_word(*digest, (uint64_t)item->kind);
	*digest = cm2_digest_word(*digest, item->field);
	*digest = cm2_digest_word(*digest, item->chip);
	*digest = cm2_digest_word(*digest, item->row);
	*digest = cm2_digest_word(*digest, item->section);
	*digest = cm2_digest_word(*digest, item->entry);
	*digest = cm2_digest_word(*digest, value);
	return (true);
}

/*
 * Hash a string and its end, or for NULL the word UINT64_MAX, so NULL
 * and "" differ.
 */
static uint64_t
digest_text(uint64_t digest, const char *text)
{
	if (text == NULL)
		return (cm2_digest_word(digest, UINT64_MAX));
	for (; *text != '\0'; text++)
		digest = cm2_digest_bytes(digest, text, 1);
	return (digest * CM2_DIGEST_PRIME);
}

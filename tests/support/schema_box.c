/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The owning file of the test schema's private owners (see
 * schema_box.h). It declares their typedefs, includes the generated
 * private include, and defines the hooks the generated functions reach
 * the storage through. The storage differs from the fields on purpose:
 * a cell keeps whether it was written, which its fresh field inverts,
 * and the box's fields live in members of other names.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/inference.h>

#include "core/internal.h"
#include "core/schema.h"
#include "febi/febi_prov.h"
#include "support/schema_box.h"
#include "support/schema_context.h"
#include "support/state_gen.h"

typedef struct sample_cell sample_cell_t;

#include "support/state_private_gen.inc"

/* A word a cell never holds, which its slots check refuses. */
#define SAMPLE_CELL_NO_WORD	0xffff

static bool
sample_cell_check_slots(const schema_context_t *context CM2_UNUSED,
    uint32_t index CM2_UNUSED, const uint64_t *element, const char **why)
{
	if (*element == SAMPLE_CELL_NO_WORD) {
		*why = "the word 0xffff, which a cell never holds";
		return (false);
	}
	return (true);
}

static void
sample_cell_get_size(const sample_cell_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = state->used;
}

static void
sample_cell_get_slots(const sample_cell_t *state, uint32_t index,
    uint64_t *element)
{
	if (index >= state->used)
		cm2_fatal("sample_cell_get_slots: slot %u of %u in use", index,
		    state->used);
	*element = state->slot_words[index];
}

/*
 * A restore stores a cell's words in index order on a fresh cell, so
 * each lands at the end, and the count of words, the size field, follows.
 * A cell with the uncounted fault leaves the count behind.
 */
static void
sample_cell_set_slots(sample_cell_t *state, uint32_t index,
    const uint64_t *element)
{
	if (index != state->used || index >= SAMPLE_CELL_SLOTS)
		cm2_fatal("sample_cell_set_slots: slot %u, %u in use", index,
		    state->used);
	state->slot_words[index] = (uint16_t)*element;
	if (!state->uncounted)
		state->used++;
}

static void
sample_cell_get_stamp(const sample_cell_t *state, uint32_t index CM2_UNUSED,
    uint8_t *element)
{
	bcopy(state->stamp_bytes, element, sizeof(state->stamp_bytes));
}

static void
sample_cell_set_stamp(sample_cell_t *state, uint32_t index CM2_UNUSED,
    const uint8_t *element)
{
	bcopy(element, state->stamp_bytes, sizeof(state->stamp_bytes));
}

static void
sample_cell_get_marks(const sample_cell_t *state, uint32_t index CM2_UNUSED,
    febi_prov_t *element)
{
	*element = state->provenance;
}

static void
sample_cell_set_marks(sample_cell_t *state, uint32_t index CM2_UNUSED,
    const febi_prov_t *element)
{
	state->provenance = *element;
}

static void
sample_cell_get_seen(const sample_cell_t *state, uint32_t index CM2_UNUSED,
    cm2_inference_record_t *element)
{
	*element = state->seen_cycles;
}

static void
sample_cell_set_seen(sample_cell_t *state, uint32_t index CM2_UNUSED,
    const cm2_inference_record_t *element)
{
	state->seen_cycles = *element;
}

static void
sample_cell_get_fresh(const sample_cell_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = !state->written;
}

static void
sample_cell_get_pending(const sample_cell_t *state,
    uint32_t index CM2_UNUSED, febi_prov_t *element)
{
	*element = state->pending_marks;
}

static void
sample_cell_get_note(const sample_cell_t *state, uint32_t index CM2_UNUSED,
    uint8_t *element)
{
	bcopy(state->note_bytes, element, sizeof(state->note_bytes));
}

static void
sample_cell_get_noted(const sample_cell_t *state, uint32_t index CM2_UNUSED,
    cm2_inference_record_t *element)
{
	*element = state->noted_cycles;
}

/* A cell in use holding a word needs a nonzero generation. */
static cm2_status_t
sample_box_relations_hook(const sample_box_t *state,
    const schema_context_t *context CM2_UNUSED, cm2_error_t *error)
{
	for (uint32_t i = 0; i < state->cell_count; i++) {
		if (state->cell_storage[i].used > 0 &&
		    state->generation_storage == 0)
			return (cm2_schema_refuse(error, "generation",
			    CM2_SCHEMA_SCALAR, 0,
			    "zero while a cell in use holds a word"));
	}
	return (CM2_OK);
}

static uint32_t
sample_box_live(const schema_context_t *context, sample_box_field_t field)
{
	switch (field) {
	case SAMPLE_BOX_FIELD_CELLS:
	case SAMPLE_BOX_FIELD_PAIRS:
		return (context->cells);
	case SAMPLE_BOX_FIELD_CELLS_IN_USE:
	case SAMPLE_BOX_FIELD_GENERATION:
	case SAMPLE_BOX_FIELD_MODE:
	case SAMPLE_BOX_FIELD_KEY:
	case SAMPLE_BOX_FIELD_CONFIG:
	case SAMPLE_BOX_FIELD_SEALED:
	case SAMPLE_BOX_FIELD_SEAL:
	case SAMPLE_BOX_FIELD_SEAL_TAG:
		break;
	}
	cm2_fatal("sample_box_live: field %d has no live attribute",
	    (int)field);
}

/* The set and mut hooks write only during a restore. */
static void
require_restoring(const sample_box_t *state, const char *hook)
{
	if (!state->restoring)
		cm2_fatal("%s: no restore is open", hook);
}

static void
sample_box_get_cells_in_use(const sample_box_t *state,
    uint32_t index CM2_UNUSED, uint64_t *element)
{
	*element = state->cell_count;
}

static void
sample_box_get_generation(const sample_box_t *state,
    uint32_t index CM2_UNUSED, uint64_t *element)
{
	*element = state->generation_storage;
}

static void
sample_box_set_generation(sample_box_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	require_restoring(state, "sample_box_set_generation");
	state->generation_storage = *element;
}

static const sample_cell_t *
sample_box_ref_cells(const sample_box_t *state, uint32_t index)
{
	if (index >= state->cell_count)
		cm2_fatal("sample_box_ref_cells: cell %u of %u", index,
		    state->cell_count);
	return (&state->cell_storage[index]);
}

static sample_cell_t *
sample_box_mut_cells(sample_box_t *state, uint32_t index)
{
	require_restoring(state, "sample_box_mut_cells");
	if (index >= state->cell_count)
		cm2_fatal("sample_box_mut_cells: cell %u of %u", index,
		    state->cell_count);
	return (&state->cell_storage[index]);
}

static void
sample_box_get_pairs(const sample_box_t *state, uint32_t index,
    sample_pair_t *element)
{
	if (index >= state->cell_count)
		cm2_fatal("sample_box_get_pairs: pair %u of %u", index,
		    state->cell_count);
	*element = state->pair_storage[index];
}

static void
sample_box_set_pairs(sample_box_t *state, uint32_t index,
    const sample_pair_t *element)
{
	require_restoring(state, "sample_box_set_pairs");
	if (index >= state->cell_count)
		cm2_fatal("sample_box_set_pairs: pair %u of %u", index,
		    state->cell_count);
	state->pair_storage[index] = *element;
}

static void
sample_box_get_mode(const sample_box_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = state->mode_storage;
}

static void
sample_box_get_key(const sample_box_t *state, uint32_t index CM2_UNUSED,
    uint8_t *element)
{
	bcopy(state->key_bytes, element, sizeof(state->key_bytes));
}

static void
sample_box_get_config(const sample_box_t *state, uint32_t index CM2_UNUSED,
    sample_config_t *element)
{
	*element = state->config_storage;
}

static void
sample_box_get_sealed(const sample_box_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = state->sealed_storage;
}

static void
sample_box_set_sealed(sample_box_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	require_restoring(state, "sample_box_set_sealed");
	state->sealed_storage = *element != 0;
}

static void
sample_box_get_seal(const sample_box_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = state->seal_storage;
}

static void
sample_box_set_seal(sample_box_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	require_restoring(state, "sample_box_set_seal");
	state->seal_storage = (uint16_t)*element;
}

static void
sample_box_get_seal_tag(const sample_box_t *state, uint32_t index CM2_UNUSED,
    uint8_t *element)
{
	bcopy(state->seal_tag_bytes, element, sizeof(state->seal_tag_bytes));
}

static void
sample_box_set_seal_tag(sample_box_t *state, uint32_t index CM2_UNUSED,
    const uint8_t *element)
{
	require_restoring(state, "sample_box_set_seal_tag");
	bcopy(element, state->seal_tag_bytes, sizeof(state->seal_tag_bytes));
}

/*
 * A calloc'd box's cells hold all-zero inference records, which name
 * every inference at cycle 0; a cell starts with none exercised.
 */
static void
empty_records(sample_box_t *box)
{
	for (uint32_t i = 0; i < SAMPLE_BOX_CELLS; i++) {
		cm2_inference_record_init(&box->cell_storage[i].seen_cycles);
		cm2_inference_record_init(&box->cell_storage[i].noted_cycles);
	}
}

sample_box_t *
sample_box_create(const schema_context_t *context)
{
	sample_box_t *box;

	if (context->cells < 1 || context->cells > SAMPLE_BOX_CELLS)
		cm2_fatal("sample_box_create: %u cells in use", context->cells);
	box = calloc(1, sizeof(*box));
	if (box == NULL)
		return (NULL);
	box->cell_count = context->cells;
	box->mode_storage = SAMPLE_MODE_OFF;
	empty_records(box);
	return (box);
}

void
sample_box_destroy(sample_box_t *box)
{
	free(box);
}

/* A box's members are values, so a copy shares nothing with it. */
sample_box_t *
sample_box_duplicate(const sample_box_t *box)
{
	sample_box_t *copy;

	copy = malloc(sizeof(*copy));
	if (copy == NULL)
		return (NULL);
	bcopy(box, copy, sizeof(*copy));
	return (copy);
}

/* A writer's cell or pair index: one in use, or the process stops. */
static void
require_in_use(const sample_box_t *box, uint32_t index, const char *writer)
{
	if (index >= box->cell_count)
		cm2_fatal("%s: index %u of %u in use", writer, index,
		    box->cell_count);
}

bool
sample_box_put_word(sample_box_t *box, uint32_t cell, uint16_t word)
{
	sample_cell_t *target;

	if (cell >= box->cell_count || word == SAMPLE_CELL_NO_WORD)
		return (false);
	target = &box->cell_storage[cell];
	if (target->used == SAMPLE_CELL_SLOTS)
		return (false);
	target->slot_words[target->used++] = word;
	target->written = true;
	box->generation_storage++;
	return (true);
}

void
sample_box_put_stamp(sample_box_t *box, uint32_t cell,
    const uint8_t stamp[4])
{
	require_in_use(box, cell, "sample_box_put_stamp");
	bcopy(stamp, box->cell_storage[cell].stamp_bytes,
	    sizeof(box->cell_storage[cell].stamp_bytes));
	box->generation_storage++;
}

void
sample_box_put_marks(sample_box_t *box, uint32_t cell, febi_prov_t marks)
{
	require_in_use(box, cell, "sample_box_put_marks");
	box->cell_storage[cell].provenance = marks;
	box->generation_storage++;
}

void
sample_box_put_seen(sample_box_t *box, uint32_t cell,
    const cm2_inference_record_t *seen)
{
	require_in_use(box, cell, "sample_box_put_seen");
	box->cell_storage[cell].seen_cycles = *seen;
	box->generation_storage++;
}

void
sample_box_put_pair(sample_box_t *box, uint32_t index, sample_pair_t pair)
{
	require_in_use(box, index, "sample_box_put_pair");
	box->pair_storage[index] = pair;
	box->generation_storage++;
}

void
sample_box_put_configuration(sample_box_t *box, sample_mode_t mode,
    const uint8_t key[4], sample_config_t config)
{
	box->mode_storage = mode;
	bcopy(key, box->key_bytes, sizeof(box->key_bytes));
	box->config_storage = config;
	box->generation_storage++;
}

bool
sample_box_put_seal(sample_box_t *box, bool sealed, uint16_t seal,
    const uint8_t tag[2])
{
	if (!sealed && (seal != 0 || tag[0] != 0 || tag[1] != 0))
		return (false);
	box->sealed_storage = sealed;
	box->seal_storage = seal;
	bcopy(tag, box->seal_tag_bytes, sizeof(box->seal_tag_bytes));
	box->generation_storage++;
	return (true);
}

void
sample_box_put_generation(sample_box_t *box, uint64_t generation)
{
	box->generation_storage = generation;
}

void
sample_box_save(const sample_box_t *box, const schema_context_t *context,
    const cm2_schema_writer_t *writer)
{
	sample_box_encode(box, context, writer);
}

size_t
sample_box_longest(const schema_context_t *context)
{
	return (sample_box_max_bytes(context));
}

void
sample_box_layout_text(const cm2_schema_writer_t *writer)
{
	sample_box_layout(writer);
}

/* Leave in cell 0 what a buggy writer would. */
static void
plant_fault(sample_box_t *box, sample_box_fault_t fault)
{
	sample_cell_t *cell = &box->cell_storage[0];

	switch (fault) {
	case SAMPLE_BOX_FAULT_NONE:
		break;
	case SAMPLE_BOX_FAULT_UNCOUNTED:
		cell->uncounted = true;
		break;
	case SAMPLE_BOX_FAULT_WRITTEN:
		cell->written = true;
		break;
	case SAMPLE_BOX_FAULT_PENDING:
		cell->pending_marks = febi_prov_of((cm2_inference_t)1);
		break;
	case SAMPLE_BOX_FAULT_NOTE:
		cell->note_bytes[1] = 0x5a;
		break;
	case SAMPLE_BOX_FAULT_NOTED:
		cm2_inference_exercise(&cell->noted_cycles,
		    (cm2_inference_t)1, 7);
		break;
	}
}

cm2_status_t
sample_box_restore(sample_box_t *box, const schema_context_t *context,
    const uint8_t *bytes, size_t length, cm2_error_t *error)
{
	return (sample_box_restore_with_fault(box, context, bytes, length,
	    SAMPLE_BOX_FAULT_NONE, error));
}

cm2_status_t
sample_box_restore_with_fault(sample_box_t *box,
    const schema_context_t *context, const uint8_t *bytes, size_t length,
    sample_box_fault_t fault, cm2_error_t *error)
{
	cm2_schema_reader_t reader;
	sample_box_t *restored;
	cm2_status_t status;
	size_t longest;

	longest = sample_box_max_bytes(context);
	if (length > longest)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sample_box: a "
		    "saved form of %zu bytes, above its longest, %zu", length,
		    longest));
	restored = calloc(1, sizeof(*restored));
	if (restored == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM, "sample_box: no "
		    "memory for a restore"));
	empty_records(restored);
	restored->cell_count = box->cell_count;
	restored->mode_storage = box->mode_storage;
	bcopy(box->key_bytes, restored->key_bytes, sizeof(box->key_bytes));
	restored->config_storage = box->config_storage;
	restored->restoring = true;
	plant_fault(restored, fault);

	reader.bytes = bytes;
	reader.length = length;
	reader.offset = 0;
	status = sample_box_parse(restored, context, &reader, error);
	if (status == CM2_OK && reader.offset != length)
		status = cm2_error_set(error, CM2_ERR_INVALID,
		    "sample_box: %zu bytes left over after its saved form",
		    length - reader.offset);
	if (status == CM2_OK)
		status = sample_box_relations(restored, context, error);
	if (status == CM2_OK) {
		restored->restoring = false;
		*box = *restored;
	}
	free(restored);
	return (status);
}

void
sample_box_parse_unopened(sample_box_t *box,
    const schema_context_t *context, const uint8_t *bytes, size_t length)
{
	cm2_schema_reader_t reader;

	reader.bytes = bytes;
	reader.length = length;
	reader.offset = 0;
	(void)sample_box_parse(box, context, &reader, NULL);
}

bool
sample_box_compare(const sample_box_t *a, const sample_box_t *b,
    const schema_context_t *context, uint32_t set,
    cm2_schema_difference_t *difference)
{
	return (sample_box_differs(a, b, context, set, difference));
}

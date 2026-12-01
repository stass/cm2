/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The test schema's private owners, sample_box_t and its sample_cell_t
 * elements, as their owning file (schema_box.c) offers them: the only
 * file that includes state_private_gen.inc and so the only one that can
 * reach a box's storage or call its generated functions. The test of
 * state-gen's output (tests/test_state_schema.c) reaches a box only
 * through these.
 *
 * A box keeps SAMPLE_BOX_CELLS cells, of which the context's cells are
 * in use; each cell holds up to SAMPLE_CELL_SLOTS words, never 0xffff,
 * a 4-byte stamp and a provenance set, and each cell in use has a
 * declared pair beside it. A box also keeps copies of its
 * configuration (a mode, a 4-byte key and a sample_config_t) and a
 * seal: a flag, and a number and a 2-byte tag that are zero unless the
 * flag is set. Every write but a restore's counts in the box's
 * generation, and a cell that took a word is no longer fresh.
 */

#ifndef CM2_TESTS_SUPPORT_SCHEMA_BOX_H
#define CM2_TESTS_SUPPORT_SCHEMA_BOX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/inference.h>

#include "core/schema.h"
#include "febi/febi_prov.h"
#include "support/schema_context.h"
#include "support/state_types_gen.h"

typedef struct sample_box sample_box_t;

/*
 * A buggy writer's leftovers, which a test plants in cell 0 of the
 * fresh box a restore parses into, so that the restore's checks of the
 * owning file's writers show: the slots hook storing a word without
 * counting it, the cell left not fresh, left with pending marks, left
 * with a note, or left with an inference noted.
 */
typedef enum sample_box_fault {
	SAMPLE_BOX_FAULT_NONE,
	SAMPLE_BOX_FAULT_UNCOUNTED,
	SAMPLE_BOX_FAULT_WRITTEN,
	SAMPLE_BOX_FAULT_PENDING,
	SAMPLE_BOX_FAULT_NOTE,
	SAMPLE_BOX_FAULT_NOTED
} sample_box_fault_t;

/*
 * A box of context->cells cells in use, from 1 to SAMPLE_BOX_CELLS,
 * every cell empty and fresh, the mode off, the key and configuration
 * zero and the box unsealed; NULL when memory runs out.
 */
sample_box_t	*sample_box_create(const schema_context_t *context);
void		 sample_box_destroy(sample_box_t *box);
/* A copy of box, every field and member alike; NULL when memory runs out. */
sample_box_t	*sample_box_duplicate(const sample_box_t *box);

/*
 * The writers. sample_box_put_word() appends a word to a cell in use,
 * and returns false, changing nothing, for a cell not in use, a full
 * cell or the word 0xffff. sample_box_put_seal() returns false,
 * changing nothing, for a nonzero number or tag without the flag. The
 * others stop the process for a cell or pair not in use.
 */
bool		 sample_box_put_word(sample_box_t *box, uint32_t cell,
		    uint16_t word);
void		 sample_box_put_stamp(sample_box_t *box, uint32_t cell,
		    const uint8_t stamp[4]);
void		 sample_box_put_marks(sample_box_t *box, uint32_t cell,
		    febi_prov_t marks);
void		 sample_box_put_seen(sample_box_t *box, uint32_t cell,
		    const cm2_inference_record_t *seen);
void		 sample_box_put_pair(sample_box_t *box, uint32_t index,
		    sample_pair_t pair);
void		 sample_box_put_configuration(sample_box_t *box,
		    sample_mode_t mode, const uint8_t key[4],
		    sample_config_t config);
bool		 sample_box_put_seal(sample_box_t *box, bool sealed,
		    uint16_t seal, const uint8_t tag[2]);
/* Change the generation alone, as a relation test needs. */
void		 sample_box_put_generation(sample_box_t *box,
		    uint64_t generation);

/*
 * The box's saved form, the saved form's longest and the layout text of
 * the owners the saved form holds.
 */
void		 sample_box_save(const sample_box_t *box,
		    const schema_context_t *context,
		    const cm2_schema_writer_t *writer);
size_t		 sample_box_longest(const schema_context_t *context);
void		 sample_box_layout_text(const cm2_schema_writer_t *writer);

/*
 * Restore a box from a saved form: parsed into a fresh copy with the
 * box's parameters, so a refusal leaves the box unchanged.
 * sample_box_restore_with_fault() first plants the fault in the copy.
 */
cm2_status_t	 sample_box_restore(sample_box_t *box,
		    const schema_context_t *context, const uint8_t *bytes,
		    size_t length, cm2_error_t *error);
cm2_status_t	 sample_box_restore_with_fault(sample_box_t *box,
		    const schema_context_t *context, const uint8_t *bytes,
		    size_t length, sample_box_fault_t fault,
		    cm2_error_t *error);

/*
 * Parse a saved form straight into the box, with no restore open: the
 * first set or mut hook the parse reaches stops the process. Only a
 * test of that guard calls it.
 */
void		 sample_box_parse_unopened(sample_box_t *box,
		    const schema_context_t *context, const uint8_t *bytes,
		    size_t length);

/* Whether two boxes differ in a set, as the generated differs gives. */
bool		 sample_box_compare(const sample_box_t *a,
		    const sample_box_t *b, const schema_context_t *context,
		    uint32_t set, cm2_schema_difference_t *difference);

#endif /* CM2_TESTS_SUPPORT_SCHEMA_BOX_H */

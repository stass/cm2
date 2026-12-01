/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The I/O part's snapshot hooks: its saved form is io_state's form, the
 * board's position, followed on a machine with a board by fb_board's,
 * the whole board. The layout lists both owners on every machine, so
 * the snapshot's layout digest does not depend on the configuration;
 * a machine without a board saves, compares and restores io_state's two
 * bytes alone. io_state's fields are parameters, which a restore
 * requires to equal the machine's, so a form from a machine with
 * another board, or none, is refused before the board is read.
 *
 * Nothing here is a step hook: the restore writes the part of a machine
 * fresh from its creation, never one mid-step.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/budget.h>
#include <cm2/cdefs.h>
#include <cm2/error.h>

#include "core/schema.h"
#include "io/io_impl.h"
#include "io/io_state_gen.h"

/*
 * Two machines' parts agree in io_state first; then both have a board or
 * neither does, since a board's presence is a parameter there. Boards
 * whose bytes are equal agree in every field, so the field by field
 * walk over the board's 8 MiB, which finds the first difference, runs
 * only where the bytes differ.
 */
bool
io_part_differs(const void *self, const void *other,
    cm2_schema_difference_t *difference)
{
	const io_part_t *a = self, *b = other;

	if (io_state_differs(&a->state, &b->state, &a->config,
	    CM2_SCHEMA_COMPARED, difference))
		return (true);
	if (a->board == NULL || bcmp(a->board, b->board,
	    sizeof(*a->board)) == 0)
		return (false);
	return (fb_board_differs(a->board, b->board, &a->config,
	    CM2_SCHEMA_COMPARED, difference));
}

void
io_part_encode(const void *self, const cm2_schema_writer_t *out)
{
	const io_part_t *io = self;

	io_state_encode(&io->state, &io->config, out);
	if (io->board != NULL)
		fb_board_encode(io->board, &io->config, out);
}

/*
 * io_state's form has a fixed length and comes first, so its parameters
 * are compared before anything else: a form from a machine with another
 * board, or none, is a mismatch whatever follows. The board's form, on
 * a machine with a board, takes the rest; without one, nothing may
 * follow. The pending command is invalid between steps, so the restore
 * leaves it alone. The clocks do not enter: the raster is derived from
 * the section's clock where STATUS is read.
 *
 * fb_board_restore() parses into a copy of the board, which it allocates
 * and frees, so that a refused form leaves the board as it was; the
 * restore charges the copy to the budget while it exists. Every restore
 * advances the picture's generation once, a refused one too, which
 * costs an observer one render and never hides a change.
 */
cm2_status_t
io_part_restore(void *self, const uint64_t *clocks CM2_UNUSED,
    const uint8_t *bytes, size_t length, cm2_error_t *error)
{
	io_part_t *io = self;
	size_t state_bytes = length < IO_STATE_SAVED_BYTES ? length :
	    IO_STATE_SAVED_BYTES;
	cm2_status_t status;

	io->generation++;

	status = io_state_restore(&io->state, &io->config, bytes, state_bytes,
	    error);
	if (status != CM2_OK)
		return (status);
	if (io->board == NULL) {
		if (length != state_bytes)
			return (cm2_error_set(error, CM2_ERR_INVALID, "io: %zu "
			    "bytes after the form of a machine without a "
			    "board", length - state_bytes));
		return (CM2_OK);
	}
	status = cm2_budget_charge(io->budget, CM2_RESOURCE_HOST_MEMORY,
	    sizeof(*io->board), error);
	if (status != CM2_OK)
		return (status);
	status = fb_board_restore(io->board, &io->config, bytes + state_bytes,
	    length - state_bytes, error);
	cm2_budget_release(io->budget, CM2_RESOURCE_HOST_MEMORY,
	    sizeof(*io->board));
	return (status);
}

void
io_part_layout(const cm2_schema_writer_t *out)
{
	io_state_layout(out);
	fb_board_layout(out);
}

size_t
io_part_max_bytes(const void *self)
{
	const io_part_t *io = self;
	size_t bound = io_state_max_bytes(&io->config);

	if (io->board != NULL)
		bound += fb_board_max_bytes(&io->config);
	return (bound);
}

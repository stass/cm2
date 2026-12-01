/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the symbol-file parser.
 *
 * Every input must end in one of two well-formed outcomes:
 * - success, after which each routine is found by its own name, each
 *   address of a routine's nonempty range in a layout finds that routine
 *   at both ends, and the file is freed;
 * - CM2_ERR_INVALID or CM2_ERR_NOMEM, with no symbols returned and a
 *   non-empty, printable message, so that no input can put control bytes
 *   on the user's terminal.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <cm2/error.h>
#include <cm2/microcode.h>

#include "fuzz.h"

static bool	message_is_printable(const cm2_error_t *error);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	cm2_symbols_t *symbols;
	cm2_error_t error;
	cm2_status_t status;

	cm2_error_clear(&error);
	status = cm2_symbols_parse(data, size, &symbols, &error);
	if (status != CM2_OK) {
		if ((status != CM2_ERR_INVALID && status != CM2_ERR_NOMEM) ||
		    error.status != status || symbols != NULL ||
		    !message_is_printable(&error))
			abort();
		return (0);
	}

	for (size_t i = 0; i < cm2_symbols_count(symbols); i++) {
		const cm2_routine_t *routine = cm2_symbols_at(symbols, i);

		if (cm2_symbols_find(symbols, routine->name) != routine)
			abort();
		for (int layout = 0; layout < CM2_LAYOUT_COUNT; layout++) {
			const cm2_routine_place_t *place =
			    &routine->place[layout];

			if (!place->present || place->last < place->first)
				continue;
			if (cm2_symbols_containing(symbols,
			    (cm2_layout_t)layout, place->first) != routine ||
			    cm2_symbols_containing(symbols,
			    (cm2_layout_t)layout, place->last) != routine)
				abort();
		}
	}
	cm2_symbols_free(symbols);
	return (0);
}

static bool
message_is_printable(const cm2_error_t *error)
{
	size_t length;

	length = strnlen(error->message, sizeof(error->message));
	if (length == 0 || length == sizeof(error->message))
		return (false);
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)error->message[i];

		if (byte < 0x20 || byte > 0x7e)
			return (false);
	}
	return (true);
}

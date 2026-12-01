/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the microword generator's reader and checks
 * (tools/gen/field_table.c), on any table text.
 *
 * Every input must end in one of two well-formed outcomes: a table that
 * passes ft_read() and ft_check(), within the limits the generator's
 * output relies on; or a refusal with a non-empty, printable diagnostic
 * that names the table and a line.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "fuzz.h"
#include "../../tools/gen/field_table.h"

#define TABLE_NAME	"table"

static bool	message_is_well_formed(const ft_error_t *error);
static bool	read_sets_are_within_limits(const ft_table_t *table);
static bool	is_formed_field(const ft_member_t *member, int field);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	ft_table_t *table;
	ft_error_t error;
	bool accepted;

	table = malloc(sizeof(*table));
	if (table == NULL)
		return (0);
	memset(&error, 0, sizeof(error));
	accepted = ft_read(TABLE_NAME, (const char *)data, size, table,
	    &error) && ft_check(TABLE_NAME, table, &error);
	if (accepted) {
		if (table->nfields > FT_MAX_FIELDS ||
		    table->nzero_rules > FT_MAX_ZERO_RULES ||
		    table->nrequires_rules > FT_MAX_REQUIRES_RULES ||
		    table->nmembers > FT_MAX_MEMBERS ||
		    table->parity_field < 0 || table->clk_cntl_field < 0 ||
		    !read_sets_are_within_limits(table))
			abort();
	} else if (!message_is_well_formed(&error)) {
		abort();
	}
	free(table);
	return (0);
}

/*
 * The limits the generated read sets and input structures rely on: at
 * most 32 view members, each read naming one of them; at most 8 reads per
 * member and 8 gates per read, each gate a field of the member's formed=
 * list; and every reads=registers field at most 6 bits wide and present
 * in every word.
 */
static bool
read_sets_are_within_limits(const ft_table_t *table)
{
	if (table->nview_members > FT_MAX_VIEW_MEMBERS)
		return (false);
	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];

		if (field->reads_registers && (field->has_condition ||
		    field->width > FT_MAX_REGISTER_WIDTH))
			return (false);
	}
	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];

		if (member->nview_reads > FT_MAX_VIEW_READS)
			return (false);
		for (uint32_t r = 0; r < member->nview_reads; r++) {
			const ft_view_read_t *read = &member->view_reads[r];

			if (read->view >= table->nview_members ||
			    read->ngates > FT_MAX_GATES)
				return (false);
			for (uint32_t g = 0; g < read->ngates; g++) {
				if (!is_formed_field(member, read->gates[g]))
					return (false);
			}
		}
	}
	return (true);
}

/* Whether field is one of the member's formed= fields. */
static bool
is_formed_field(const ft_member_t *member, int field)
{
	if (member->source != FT_SOURCE_FORMED)
		return (false);
	for (uint32_t f = 0; f < member->nfields; f++) {
		if (member->fields[f] == field)
			return (true);
	}
	return (false);
}

/* "table:LINE: message" or "table:end: message", printable ASCII. */
static bool
message_is_well_formed(const ft_error_t *error)
{
	size_t length = strnlen(error->message, sizeof(error->message));

	if (length == 0 || length == sizeof(error->message) ||
	    strncmp(error->message, TABLE_NAME ":", strlen(TABLE_NAME) + 1) !=
	    0)
		return (false);
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)error->message[i];

		if (byte < 0x20 || byte > 0x7e)
			return (false);
	}
	return (true);
}

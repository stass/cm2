/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The bounded reader of lisp_list.h. A scanner walks the text from the
 * start, skipping comments and strings, to the defparameter it is asked
 * for; from its quote a reader takes the list, one level per call, as
 * deep as the caller's shape says and no deeper.
 */

#include <ctype.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>

#include "support/lisp_list.h"

/* The most integers one list holds, whatever its shape. */
#define LISP_LIST_VALUES_MAX	65536

/* The text being read, the read position and the list being filled. */
typedef struct lisp_reader {
	const char	*bytes;
	size_t		 length;
	size_t		 at;
	uint16_t	*values;
	size_t		 count;		/* integers read */
	size_t		 capacity;	/* integers values can hold */
} lisp_reader_t;

static bool	at_text(const lisp_reader_t *reader, const char *literal);
static cm2_status_t	skip_blank(lisp_reader_t *reader, cm2_error_t *error);
static cm2_status_t	skip_block_comment(lisp_reader_t *reader,
			    cm2_error_t *error);
static cm2_status_t	skip_string(lisp_reader_t *reader,
			    cm2_error_t *error);
static size_t	names_parameter(const lisp_reader_t *reader,
		    const char *name);
static cm2_status_t	find_parameter(lisp_reader_t *reader,
			    const char *name, cm2_error_t *error);
static cm2_status_t	read_integer(lisp_reader_t *reader, uint16_t *value,
			    cm2_error_t *error);
static cm2_status_t	append_value(lisp_reader_t *reader, uint16_t value,
			    cm2_error_t *error);
static cm2_status_t	read_list(lisp_reader_t *reader, const size_t *counts,
			    size_t levels, size_t *items, cm2_error_t *error);

/* Whether the text continues, at the read position, with literal. */
static bool
at_text(const lisp_reader_t *reader, const char *literal)
{
	size_t n = strlen(literal);

	return (reader->length - reader->at >= n &&
	    strncasecmp(reader->bytes + reader->at, literal, n) == 0);
}

/*
 * Move past white space and comments: ";" to the end of the line, and
 * "#|" to its matching "|#".
 */
static cm2_status_t
skip_blank(lisp_reader_t *reader, cm2_error_t *error)
{
	cm2_status_t status;

	while (reader->at < reader->length) {
		unsigned char c = (unsigned char)reader->bytes[reader->at];

		if (isspace(c)) {
			reader->at++;
		} else if (c == ';') {
			while (reader->at < reader->length &&
			    reader->bytes[reader->at] != '\n')
				reader->at++;
		} else if (at_text(reader, "#|")) {
			status = skip_block_comment(reader, error);
			if (status != CM2_OK)
				return (status);
		} else {
			break;
		}
	}
	return (CM2_OK);
}

/* Move past a "#|" comment, whose nesting is bounded. */
static cm2_status_t
skip_block_comment(lisp_reader_t *reader, cm2_error_t *error)
{
	unsigned depth = 0;

	do {
		if (at_text(reader, "#|")) {
			if (++depth > LISP_LIST_COMMENT_DEPTH_MAX)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "#| comments nest more than %d deep at "
				    "byte %zu", LISP_LIST_COMMENT_DEPTH_MAX,
				    reader->at));
			reader->at += 2;
		} else if (at_text(reader, "|#")) {
			depth--;
			reader->at += 2;
		} else if (reader->at < reader->length) {
			reader->at++;
		} else {
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "a #| comment does not end"));
		}
	} while (depth > 0);
	return (CM2_OK);
}

/* Move past a string, from its opening quote to its closing one. */
static cm2_status_t
skip_string(lisp_reader_t *reader, cm2_error_t *error)
{
	for (reader->at++; reader->at < reader->length; reader->at++) {
		if (reader->bytes[reader->at] == '\\')
			reader->at++;
		else if (reader->bytes[reader->at] == '"') {
			reader->at++;
			return (CM2_OK);
		}
	}
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "a string does not end"));
}

/*
 * Whether the text, at an opening parenthesis, holds "(defparameter",
 * white space, name, and then white space, a comment or a quote: the
 * position just past the name if so, and 0 if not.
 */
static size_t
names_parameter(const lisp_reader_t *reader, const char *name)
{
	lisp_reader_t probe = *reader;

	probe.at++;
	if (!at_text(&probe, "defparameter"))
		return (0);
	probe.at += strlen("defparameter");
	if (probe.at >= probe.length ||
	    !isspace((unsigned char)probe.bytes[probe.at]))
		return (0);
	while (probe.at < probe.length &&
	    isspace((unsigned char)probe.bytes[probe.at]))
		probe.at++;
	if (!at_text(&probe, name))
		return (0);
	probe.at += strlen(name);
	if (probe.at >= probe.length ||
	    (!isspace((unsigned char)probe.bytes[probe.at]) &&
	    strchr("';#", probe.bytes[probe.at]) == NULL))
		return (0);
	return (probe.at);
}

/*
 * Move past the quote of the first defparameter of name outside comments,
 * strings and character literals ("#\" and one character, which may be a
 * quote or a semicolon). The quote must come next after the name, past
 * white space and comments only: a defparameter whose value is not a
 * quoted list is refused, never read from a later form.
 */
static cm2_status_t
find_parameter(lisp_reader_t *reader, const char *name, cm2_error_t *error)
{
	cm2_status_t status;
	size_t after_name = 0;

	while (after_name == 0) {
		if ((status = skip_blank(reader, error)) != CM2_OK)
			return (status);
		if (reader->at >= reader->length)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "no defparameter of %s", name));
		if (reader->bytes[reader->at] == '"') {
			if ((status = skip_string(reader, error)) != CM2_OK)
				return (status);
		} else if (at_text(reader, "#\\")) {
			reader->at += reader->length - reader->at >= 3 ? 3 : 2;
		} else {
			if (reader->bytes[reader->at] == '(')
				after_name = names_parameter(reader, name);
			reader->at++;
		}
	}
	reader->at = after_name;
	if ((status = skip_blank(reader, error)) != CM2_OK)
		return (status);
	if (reader->at >= reader->length || reader->bytes[reader->at] != '\'')
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s has no quoted list at byte %zu", name, reader->at));
	reader->at++;
	return (CM2_OK);
}

/* A decimal or #x integer from 0 to 0xFFFF, which must end its atom. */
static cm2_status_t
read_integer(lisp_reader_t *reader, uint16_t *value, cm2_error_t *error)
{
	size_t start = reader->at;
	uint32_t base = 10, number = 0;
	size_t digits = 0;

	if (at_text(reader, "#x")) {
		base = 16;
		reader->at += 2;
	}
	while (reader->at < reader->length) {
		unsigned char c = (unsigned char)reader->bytes[reader->at];
		uint32_t digit;

		if (isdigit(c))
			digit = (uint32_t)(c - '0');
		else if (base == 16 && isxdigit(c))
			digit = (uint32_t)(tolower(c) - 'a' + 10);
		else
			break;
		number = number * base + digit;
		if (number > UINT16_MAX)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "an integer above %u at byte %zu", UINT16_MAX,
			    start));
		digits++;
		reader->at++;
	}
	if (digits == 0 || (reader->at < reader->length &&
	    !isspace((unsigned char)reader->bytes[reader->at]) &&
	    strchr("();", reader->bytes[reader->at]) == NULL))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "an item is not an integer from 0 to %u at byte %zu",
		    UINT16_MAX, start));
	*value = (uint16_t)number;
	return (CM2_OK);
}

/* Append one integer, growing the values within LISP_LIST_VALUES_MAX. */
static cm2_status_t
append_value(lisp_reader_t *reader, uint16_t value, cm2_error_t *error)
{
	if (reader->count == reader->capacity) {
		size_t capacity = reader->capacity == 0 ? 256 :
		    2 * reader->capacity;
		uint16_t *grown;

		if (reader->count >= LISP_LIST_VALUES_MAX)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "a list holds more than %d integers",
			    LISP_LIST_VALUES_MAX));
		if (capacity > LISP_LIST_VALUES_MAX)
			capacity = LISP_LIST_VALUES_MAX;
		/* capacity <= LISP_LIST_VALUES_MAX: the size cannot wrap. */
		grown = realloc(reader->values, capacity * sizeof(*grown));
		if (grown == NULL)
			return (cm2_error_set(error, CM2_ERR_NOMEM,
			    "no memory for a list"));
		reader->values = grown;
		reader->capacity = capacity;
	}
	reader->values[reader->count++] = value;
	return (CM2_OK);
}

/*
 * One list at the read position, of levels levels: counts[0] is the
 * number of items it must hold, 0 for any from 1 to LISP_LIST_ITEMS_MAX;
 * with levels 1 its items are integers, and otherwise lists of the shape
 * counts[1..] gives. The recursion is levels deep, which the caller
 * bounds. Sets items to the number of items read.
 */
static cm2_status_t
read_list(lisp_reader_t *reader, const size_t *counts, size_t levels,
    size_t *items, cm2_error_t *error)
{
	size_t start, limit = counts[0] != 0 ? counts[0] : LISP_LIST_ITEMS_MAX;
	cm2_status_t status;
	uint16_t value;

	*items = 0;
	if ((status = skip_blank(reader, error)) != CM2_OK)
		return (status);
	start = reader->at;
	if (reader->at >= reader->length || reader->bytes[reader->at] != '(')
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a list was expected at byte %zu", start));
	reader->at++;
	for (;;) {
		size_t inner_items;

		if ((status = skip_blank(reader, error)) != CM2_OK)
			return (status);
		if (reader->at >= reader->length)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "the list at byte %zu does not end", start));
		if (reader->bytes[reader->at] == ')') {
			reader->at++;
			break;
		}
		if (*items == limit)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "the list at byte %zu holds more than %zu items",
			    start, limit));
		if (levels == 1) {
			status = read_integer(reader, &value, error);
			if (status == CM2_OK)
				status = append_value(reader, value, error);
		} else {
			status = read_list(reader, counts + 1, levels - 1,
			    &inner_items, error);
		}
		if (status != CM2_OK)
			return (status);
		(*items)++;
	}
	if (*items == 0 || (counts[0] != 0 && *items != counts[0]))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the list at byte %zu holds %zu items, not %zu", start,
		    *items, counts[0] != 0 ? counts[0] : (size_t)1));
	return (CM2_OK);
}

cm2_status_t
lisp_parameter(const char *text, size_t length, const char *name,
    const size_t *inner, size_t inner_levels, lisp_list_t *list,
    cm2_error_t *error)
{
	lisp_reader_t reader = { .bytes = text, .length = length };
	size_t counts[LISP_LIST_LEVELS_MAX] = { 0 };
	size_t stride = 1, outer;
	cm2_status_t status;

	bzero(list, sizeof(*list));
	if (length > LISP_LIST_FILE_MAX_BYTES)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the text is longer than %d bytes",
		    LISP_LIST_FILE_MAX_BYTES));
	if (inner_levels >= LISP_LIST_LEVELS_MAX)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a shape of %zu levels", inner_levels + 1));
	for (size_t k = 0; k < inner_levels; k++) {
		if (inner[k] == 0 || inner[k] > LISP_LIST_ITEMS_MAX)
			return (cm2_error_set(error, CM2_ERR_INTERNAL,
			    "an inner count of %zu", inner[k]));
		counts[k + 1] = inner[k];
		stride *= inner[k];
	}
	if ((status = find_parameter(&reader, name, error)) == CM2_OK)
		status = read_list(&reader, counts, inner_levels + 1, &outer,
		    error);
	if (status != CM2_OK) {
		free(reader.values);
		return (status);
	}
	list->values = reader.values;
	list->outer = outer;
	list->stride = stride;
	return (CM2_OK);
}

void
lisp_list_free(lisp_list_t *list)
{
	free(list->values);
	bzero(list, sizeof(*list));
}

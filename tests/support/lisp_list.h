/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * A bounded reader for the quoted integer lists of TMC's Lisp sources,
 * such as the expected values a component tester keeps in a
 * defparameter. The caller reads the file at run time from the user's
 * copy; nothing of it is written into cm2's tree.
 *
 * The reader finds the form "(defparameter NAME '(...))" outside comments
 * and strings, wherever it is indented, and reads the quoted list as
 * data: nothing is evaluated. It reads decimal and #x integers and
 * nested lists, and nothing else; comments run from ";" to the end of
 * the line and between "#|" and "|#". The caller gives the list's shape:
 * the outermost list holds 1 to LISP_LIST_ITEMS_MAX items, and each list
 * below it the exact count the caller names, down to integer leaves from
 * 0 to 0xFFFF. The depth the reader descends is the caller's, whatever
 * the input holds.
 *
 * The file is untrusted input: every read is bounds-checked, every limit
 * is enforced with a diagnostic, and the reader fails cleanly, leaving
 * the list empty, on malformed, truncated or oversized input.
 */

#ifndef CM2_TESTS_LISP_LIST_H
#define CM2_TESTS_LISP_LIST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>

#define LISP_LIST_FILE_MAX_BYTES	(1024 * 1024)
#define LISP_LIST_ITEMS_MAX		4096	/* in the outermost list */
#define LISP_LIST_LEVELS_MAX		3	/* lists nested, outermost first */
#define LISP_LIST_COMMENT_DEPTH_MAX	8	/* "#|" comments nested */

/*
 * A list read with its shape: outer items in the outermost list, each
 * holding stride integers, row-major in values (stride is 1 for a flat
 * list of integers).
 */
typedef struct lisp_list {
	uint16_t	*values;
	size_t		 outer;
	size_t		 stride;
} lisp_list_t;

/*
 * Read the list the defparameter of name gives in text[0..length). inner
 * holds the exact counts of the levels below the outermost, inner_levels
 * of them (0 for a flat list). The name is matched without regard to
 * case. On success the list is the caller's to free with
 * lisp_list_free(); on failure it is empty and error says why.
 */
cm2_status_t	lisp_parameter(const char *text, size_t length,
		    const char *name, const size_t *inner, size_t inner_levels,
		    lisp_list_t *list, cm2_error_t *error);

/* Free a list's values and leave it empty; NULL values is allowed. */
void		lisp_list_free(lisp_list_t *list);

/* The integer at index k of outer item i, both bounds-checked by caller. */
static inline uint16_t
lisp_list_at(const lisp_list_t *list, size_t i, size_t k)
{
	return (list->values[i * list->stride + k]);
}

#endif /* CM2_TESTS_LISP_LIST_H */

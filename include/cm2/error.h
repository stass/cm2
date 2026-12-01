/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The cm2 error interface.
 *
 * Every fallible library function returns a cm2_status_t and, when the
 * caller passes a non-NULL cm2_error_t, fills it with the same status and a
 * one-line diagnostic. The status classifies the failure so callers can
 * react without parsing text; the message is for people.
 *
 * Diagnostics never contain host paths the library was given: a caller that
 * opened a file by path prefixes the path itself. Text taken from untrusted
 * input reaches a diagnostic only through cm2_quote(), which escapes it, so
 * a hostile file cannot put control characters on the user's terminal.
 */

#ifndef CM2_ERROR_H
#define CM2_ERROR_H

#include <stddef.h>
#include <stdio.h>

#include <cm2/cdefs.h>

CM2_BEGIN_DECLS

typedef enum cm2_status {
	CM2_OK = 0,
	CM2_ERR_INVALID,	/* malformed or inconsistent input */
	CM2_ERR_UNSUPPORTED,	/* well-formed, names something cm2 does not model */
	CM2_ERR_UNKNOWN_INPUT,	/* input file not in the table of known files */
	CM2_ERR_MISMATCH,	/* input does not match the configuration or role */
	CM2_ERR_NOMEM,		/* host memory allocation failed */
	CM2_ERR_BUDGET,		/* the machine's resource budget is exhausted */
	CM2_ERR_IO,		/* host I/O failed or a file changed */
	CM2_ERR_INTERNAL,	/* cm2 itself is inconsistent */
	CM2_STATUS_COUNT	/* not a status: the number of statuses */
} cm2_status_t;

/* Longest message, including the terminating NUL; longer ones are cut. */
#define CM2_ERROR_MESSAGE_MAX	256

typedef struct cm2_error {
	char		message[CM2_ERROR_MESSAGE_MAX];
	cm2_status_t	status;
	/*
	 * The errno of a failed host call recorded by cm2_error_set_errno()
	 * (as CM2_ERR_IO, or CM2_ERR_NOMEM for ENOMEM); 0 for every failure
	 * recorded by cm2_error_set().
	 */
	int		host_errno;
} cm2_error_t;

/* Longest quoted rendering, including quotes, ellipsis and NUL. */
#define CM2_QUOTED_MAX		64

/* A bounded, printable rendering of untrusted bytes; see cm2_quote(). */
typedef struct cm2_quoted {
	char	text[CM2_QUOTED_MAX];
} cm2_quoted_t;

/* Reset an error record to CM2_OK with an empty message. */
void		cm2_error_clear(cm2_error_t *error);

/*
 * Record a failure and return its status, so a caller can write
 * "return (cm2_error_set(error, CM2_ERR_INVALID, ...));". The status must
 * not be CM2_OK. error may be NULL; the status is still returned.
 */
cm2_status_t	cm2_error_set(cm2_error_t *error, cm2_status_t status,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);

/*
 * Record a failed host call as CM2_ERR_IO (or CM2_ERR_NOMEM for ENOMEM),
 * appending the host's description of host_errno to the message.
 */
cm2_status_t	cm2_error_set_errno(cm2_error_t *error, int host_errno,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);

/*
 * Render length bytes of untrusted text as a single-quoted, printable ASCII
 * string in quoted->text and return quoted->text. Printable characters
 * other than the quote and backslash appear as themselves; those two are
 * backslash-escaped and every other byte becomes \xNN. A rendering that
 * would not fit ends in "..." after the closing quote. This is the only way
 * input text enters a diagnostic.
 */
const char	*cm2_quote(cm2_quoted_t *quoted, const void *bytes,
		    size_t length);

/*
 * Write the same rendering as cm2_quote(), never cut, to stream. For text
 * that must appear whole, such as a file name in a tool's output; check
 * the stream for errors as usual.
 */
void		cm2_quote_print(FILE *stream, const void *bytes, size_t length);

/* A short, stable name for a status, such as "invalid input". */
const char	*cm2_status_name(cm2_status_t status);

CM2_END_DECLS

#endif /* CM2_ERROR_H */

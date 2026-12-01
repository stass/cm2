/* SPDX-License-Identifier: BSD-2-Clause */

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>

#include "core/internal.h"

/*
 * Space in cm2_quoted_t, not counting the NUL: the rendered bytes plus two
 * quotes, plus three dots when the rendering had to be cut.
 */
#define QUOTED_CHARS		(CM2_QUOTED_MAX - 1)
#define QUOTED_FULL_CONTENT	(QUOTED_CHARS - 2)
#define QUOTED_CUT_CONTENT	(QUOTED_CHARS - 2 - 3)

static size_t	quoted_byte_length(unsigned char byte);
static size_t	render_quoted_byte(unsigned char byte, char *out);
static void	set_message(cm2_error_t *error, cm2_status_t status,
		    int host_errno, const char *format, va_list arguments)
		    CM2_PRINTFLIKE(4, 0);

void
cm2_error_clear(cm2_error_t *error)
{
	bzero(error, sizeof(*error));
	error->status = CM2_OK;
}

cm2_status_t
cm2_error_set(cm2_error_t *error, cm2_status_t status, const char *format,
    ...)
{
	va_list arguments;

	if (status == CM2_OK)
		cm2_fatal("cm2_error_set called with CM2_OK");
	if (error == NULL)
		return (status);

	va_start(arguments, format);
	set_message(error, status, 0, format, arguments);
	va_end(arguments);
	return (status);
}

cm2_status_t
cm2_error_set_errno(cm2_error_t *error, int host_errno, const char *format,
    ...)
{
	va_list arguments;
	cm2_status_t status;
	size_t used;
	char description[128];

	status = host_errno == ENOMEM ? CM2_ERR_NOMEM : CM2_ERR_IO;
	if (error == NULL)
		return (status);

	va_start(arguments, format);
	set_message(error, status, host_errno, format, arguments);
	va_end(arguments);

	/* strerror_r is the thread-safe form; the XSI variant returns int. */
	if (strerror_r(host_errno, description, sizeof(description)) != 0)
		(void)snprintf(description, sizeof(description), "errno %d",
		    host_errno);
	used = strlen(error->message);
	(void)snprintf(error->message + used, sizeof(error->message) - used,
	    ": %s", description);
	return (status);
}

static void
set_message(cm2_error_t *error, cm2_status_t status, int host_errno,
    const char *format, va_list arguments)
{
	error->status = status;
	error->host_errno = host_errno;
	/* vsnprintf truncates and always terminates a non-empty buffer. */
	(void)vsnprintf(error->message, sizeof(error->message), format,
	    arguments);
}

const char *
cm2_quote(cm2_quoted_t *quoted, const void *bytes, size_t length)
{
	const unsigned char *input = bytes;
	size_t content_limit, rendered, total, i;
	char *out;
	bool cut;

	/*
	 * Measure first: if the whole rendering fits, show all of it;
	 * otherwise leave room for the "..." that marks the cut. Measuring
	 * stops as soon as the total is known to be too long, so a huge
	 * input costs no more than a short one.
	 */
	total = 0;
	for (i = 0; i < length && total <= QUOTED_FULL_CONTENT; i++)
		total += quoted_byte_length(input[i]);
	cut = total > QUOTED_FULL_CONTENT;
	content_limit = cut ? QUOTED_CUT_CONTENT : QUOTED_FULL_CONTENT;

	out = quoted->text;
	*out++ = '\'';
	rendered = 0;
	for (i = 0; i < length; i++) {
		if (rendered + quoted_byte_length(input[i]) > content_limit)
			break;
		rendered += render_quoted_byte(input[i], out + rendered);
	}
	out += rendered;
	*out++ = '\'';
	if (cut) {
		bcopy("...", out, 3);
		out += 3;
	}
	*out = '\0';
	return (quoted->text);
}

void
cm2_quote_print(FILE *stream, const void *bytes, size_t length)
{
	const unsigned char *input = bytes;
	char rendered[4];
	size_t rendered_length;

	(void)fputc('\'', stream);
	for (size_t i = 0; i < length; i++) {
		rendered_length = render_quoted_byte(input[i], rendered);
		(void)fwrite(rendered, 1, rendered_length, stream);
	}
	(void)fputc('\'', stream);
}

/* Characters render_quoted_byte() produces for one byte. */
static size_t
quoted_byte_length(unsigned char byte)
{
	if (byte == '\'' || byte == '\\')
		return (2);
	if (byte >= 0x20 && byte <= 0x7e)
		return (1);
	return (4);
}

static size_t
render_quoted_byte(unsigned char byte, char *out)
{
	static const char hex_digits[] = "0123456789abcdef";

	if (byte == '\'' || byte == '\\') {
		out[0] = '\\';
		out[1] = (char)byte;
		return (2);
	}
	if (byte >= 0x20 && byte <= 0x7e) {
		out[0] = (char)byte;
		return (1);
	}
	out[0] = '\\';
	out[1] = 'x';
	out[2] = hex_digits[byte >> 4];
	out[3] = hex_digits[byte & 0x0f];
	return (4);
}

const char *
cm2_status_name(cm2_status_t status)
{
	switch (status) {
	case CM2_OK:
		return ("success");
	case CM2_ERR_INVALID:
		return ("invalid input");
	case CM2_ERR_UNSUPPORTED:
		return ("not supported");
	case CM2_ERR_UNKNOWN_INPUT:
		return ("unknown input file");
	case CM2_ERR_MISMATCH:
		return ("mismatch");
	case CM2_ERR_NOMEM:
		return ("out of host memory");
	case CM2_ERR_BUDGET:
		return ("resource budget exhausted");
	case CM2_ERR_IO:
		return ("host I/O error");
	case CM2_ERR_INTERNAL:
		return ("internal error");
	case CM2_STATUS_COUNT:
		break;
	}
	return ("unrecognized status");
}

void
cm2_fatal(const char *format, ...)
{
	va_list arguments;

	(void)fputs("cm2: internal error: ", stderr);
	va_start(arguments, format);
	(void)vfprintf(stderr, format, arguments);
	va_end(arguments);
	(void)fputc('\n', stderr);
	abort();
}

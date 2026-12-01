/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Error-interface tests: status and message recording, host errors, and
 * cm2_quote() and cm2_quote_print(), the funnel through which input text
 * enters diagnostics and tool output.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/error.h>

#include "harness.h"

static void
test_set_records_status_and_message(test_context_t *context)
{
	cm2_error_t error;
	cm2_status_t status;

	cm2_error_clear(&error);
	TEST_CHECK(context, error.status == CM2_OK && error.message[0] == '\0',
	    "cleared record is not empty");

	status = cm2_error_set(&error, CM2_ERR_INVALID, "line %d: %s", 3,
	    "bad");
	TEST_CHECK(context, status == CM2_ERR_INVALID, "returned %s",
	    cm2_status_name(status));
	TEST_CHECK(context, error.status == CM2_ERR_INVALID, "recorded %s",
	    cm2_status_name(error.status));
	TEST_CHECK(context, strcmp(error.message, "line 3: bad") == 0,
	    "message \"%s\"", error.message);
	TEST_CHECK(context, error.host_errno == 0, "host_errno %d",
	    error.host_errno);
}

static void
test_null_record_still_returns_status(test_context_t *context)
{
	TEST_CHECK(context, cm2_error_set(NULL, CM2_ERR_BUDGET, "x") ==
	    CM2_ERR_BUDGET, "cm2_error_set(NULL) lost the status");
	TEST_CHECK(context, cm2_error_set_errno(NULL, EIO, "x") == CM2_ERR_IO,
	    "cm2_error_set_errno(NULL) lost the status");
}

static void
test_long_message_is_truncated(test_context_t *context)
{
	char long_text[CM2_ERROR_MESSAGE_MAX * 2];
	cm2_error_t error;

	memset(long_text, 'x', sizeof(long_text) - 1);
	long_text[sizeof(long_text) - 1] = '\0';
	(void)cm2_error_set(&error, CM2_ERR_INVALID, "%s", long_text);
	TEST_CHECK(context, strlen(error.message) == CM2_ERROR_MESSAGE_MAX - 1,
	    "message length %zu", strlen(error.message));
}

static void
test_host_errors(test_context_t *context)
{
	cm2_error_t error;

	cm2_error_clear(&error);
	TEST_CHECK(context, cm2_error_set_errno(&error, ENOENT,
	    "cannot open") == CM2_ERR_IO, "ENOENT is not CM2_ERR_IO");
	TEST_CHECK(context, error.host_errno == ENOENT, "host_errno %d",
	    error.host_errno);
	TEST_CHECK(context, strncmp(error.message, "cannot open: ", 13) == 0 &&
	    strlen(error.message) > 13, "message \"%s\"", error.message);

	/* Running out of host memory is resource exhaustion, not I/O. */
	TEST_CHECK(context, cm2_error_set_errno(&error, ENOMEM,
	    "cannot reserve") == CM2_ERR_NOMEM, "ENOMEM is not CM2_ERR_NOMEM");
	TEST_CHECK(context, error.status == CM2_ERR_NOMEM, "recorded %s",
	    cm2_status_name(error.status));
}

typedef struct quote_case {
	const char	*input;
	size_t		 length;
	const char	*expected;
} quote_case_t;

static const quote_case_t quote_cases[] = {
	{ "", 0, "''" },
	{ "model", 5, "'model'" },
	{ "it's", 4, "'it\\'s'" },
	{ "a\\b", 3, "'a\\\\b'" },
	{ "tab\there", 8, "'tab\\x09here'" },
	{ "\x1b[2J", 4, "'\\x1b[2J'" },
	{ "nul\0byte", 8, "'nul\\x00byte'" },
	{ "\x80\xff", 2, "'\\x80\\xff'" },
};

static void
test_quote_escapes(test_context_t *context)
{
	cm2_quoted_t quoted;

	for (size_t i = 0; i < CM2_NITEMS(quote_cases); i++) {
		const quote_case_t *c = &quote_cases[i];
		const char *result = cm2_quote(&quoted, c->input, c->length);

		TEST_CHECK(context, strcmp(result, c->expected) == 0,
		    "case %zu: got %s, expected %s", i, result, c->expected);
	}
}

/*
 * cm2_quoted_t holds 63 characters: a rendering of up to 61 characters
 * fits between the quotes; a longer one is cut to 58 and marked "...".
 */
static void
test_quote_limits(test_context_t *context)
{
	char input[200], expected[CM2_QUOTED_MAX];
	cm2_quoted_t quoted;
	const char *result;

	memset(input, 'a', sizeof(input));

	result = cm2_quote(&quoted, input, 61);
	TEST_CHECK(context, strlen(result) == 63 && result[62] == '\'',
	    "61 characters do not fit whole: %s", result);

	result = cm2_quote(&quoted, input, 62);
	expected[0] = '\'';
	memset(expected + 1, 'a', 58);
	bcopy("'...", expected + 59, 5);
	TEST_CHECK(context, strcmp(result, expected) == 0,
	    "62 characters: got %s, expected %s", result, expected);

	result = cm2_quote(&quoted, input, sizeof(input));
	TEST_CHECK(context, strcmp(result, expected) == 0,
	    "200 characters: got %s", result);

	/* An escape is never split by the cut. */
	memset(input, '\x01', sizeof(input));
	result = cm2_quote(&quoted, input, sizeof(input));
	TEST_CHECK(context, strlen(result) == 2 + 14 * 4 + 3,
	    "escaped cut has length %zu: %s", strlen(result), result);
}

/* What cm2_quote_print() writes for length bytes of input. */
static char *
printed_quote(const void *input, size_t length)
{
	char *printed;
	size_t printed_length;
	FILE *stream;

	stream = open_memstream(&printed, &printed_length);
	if (stream == NULL)
		return (NULL);
	cm2_quote_print(stream, input, length);
	if (fclose(stream) != 0) {
		free(printed);
		return (NULL);
	}
	return (printed);
}

/* The printed form is the quoted form, never cut. */
static void
test_quote_print(test_context_t *context)
{
	static const char escapes[] = "a'b\\c\n\x01\xff";
	cm2_quoted_t quoted;
	char long_input[300];
	char *printed;

	printed = printed_quote(escapes, sizeof(escapes) - 1);
	if (TEST_REQUIRE(context, printed != NULL, "cannot print to memory")) {
		TEST_CHECK(context, strcmp(printed, cm2_quote(&quoted, escapes,
		    sizeof(escapes) - 1)) == 0,
		    "printed %s, quoted %s", printed, quoted.text);
		free(printed);
	}

	memset(long_input, 'z', sizeof(long_input));
	long_input[150] = '\n';
	printed = printed_quote(long_input, sizeof(long_input));
	if (TEST_REQUIRE(context, printed != NULL, "cannot print to memory")) {
		TEST_CHECK(context,
		    strlen(printed) == sizeof(long_input) + 3 + 2,
		    "printed %zu characters for 300 bytes with one escape",
		    strlen(printed));
		TEST_CHECK(context, strchr(printed, '\n') == NULL &&
		    strstr(printed, "z\\x0az") != NULL,
		    "the newline was not escaped");
		free(printed);
	}
}

static void
test_status_names(test_context_t *context)
{
	for (int status = CM2_OK; status < CM2_STATUS_COUNT; status++) {
		const char *name = cm2_status_name((cm2_status_t)status);

		TEST_CHECK(context, name != NULL && name[0] != '\0' &&
		    strcmp(name, cm2_status_name(CM2_STATUS_COUNT)) != 0,
		    "status %d has no name", status);
		for (int other = CM2_OK; other < status; other++)
			TEST_CHECK(context, strcmp(name,
			    cm2_status_name((cm2_status_t)other)) != 0,
			    "statuses %d and %d share the name %s", other,
			    status, name);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_set_records_status_and_message),
	TEST_CASE(test_null_record_still_returns_status),
	TEST_CASE(test_long_message_is_truncated),
	TEST_CASE(test_host_errors),
	TEST_CASE(test_quote_escapes),
	TEST_CASE(test_quote_limits),
	TEST_CASE(test_quote_print),
	TEST_CASE(test_status_names),
};

int
main(void)
{
	return (test_main("error", cases, CM2_NITEMS(cases)));
}

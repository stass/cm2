/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The configuration file's syntax layer (load/config_syntax.h). The input
 * is untrusted.
 *
 * The reader works on one line at a time and never looks back: it checks
 * the line's length, then its bytes (comments included, so a comment
 * cannot carry a control byte to whoever reads the file), drops a
 * trailing comment, splits the rest into tokens and hands a two-token
 * line to the visitor as an entry. The first broken rule ends the read.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include <cm2/config.h>
#include <cm2/error.h>

#include "core/internal.h"
#include "load/config_syntax.h"

/* The shared corpus's names of the rules, by cm2_config_syntax_rule_t. */
static const char *const rule_names[CM2_CONFIG_SYNTAX_RULE_COUNT] = {
	[CM2_CONFIG_SYNTAX_FILE_SIZE] = "file-size",
	[CM2_CONFIG_SYNTAX_LINE_LENGTH] = "line-length",
	[CM2_CONFIG_SYNTAX_BYTE] = "byte",
	[CM2_CONFIG_SYNTAX_NO_VALUE] = "no-value",
	[CM2_CONFIG_SYNTAX_EXTRA_TOKEN] = "extra-token",
};

static cm2_status_t	break_rule(cm2_config_syntax_result_t *result,
			    cm2_config_syntax_rule_t rule, unsigned int line,
			    cm2_error_t *error, const char *format, ...)
			    CM2_PRINTFLIKE(5, 6);
static bool		next_token(const char *line, size_t length,
			    size_t *position, cm2_config_token_t *token);
static cm2_status_t	read_line(const char *line, size_t length,
			    unsigned int line_number,
			    cm2_config_entry_visitor_t *visit, void *context,
			    cm2_config_syntax_result_t *result,
			    cm2_error_t *error);

cm2_status_t
cm2_config_syntax_read(const char *text, size_t length,
    cm2_config_entry_visitor_t *visit, void *context,
    cm2_config_syntax_result_t *result, cm2_error_t *error)
{
	const char *newline;
	size_t line_start, line_length;
	cm2_status_t status;

	bzero(result, sizeof(*result));
	if (length > CM2_CONFIG_MAX_BYTES)
		return (break_rule(result, CM2_CONFIG_SYNTAX_FILE_SIZE, 0, error,
		    "configuration is %zu bytes, more than the %d-byte limit",
		    length, CM2_CONFIG_MAX_BYTES));

	/* A final line without a newline is still a line. */
	line_start = 0;
	while (line_start < length) {
		result->lines++;
		newline = memchr(text + line_start, '\n', length - line_start);
		if (newline != NULL)
			line_length = (size_t)(newline - (text + line_start));
		else
			line_length = length - line_start;

		status = read_line(text + line_start, line_length,
		    result->lines, visit, context, result, error);
		if (status != CM2_OK)
			return (status);
		line_start += line_length + 1;
	}
	return (CM2_OK);
}

const char *
cm2_config_syntax_rule_name(cm2_config_syntax_rule_t rule)
{
	if ((int)rule < 0 || rule >= CM2_CONFIG_SYNTAX_RULE_COUNT)
		cm2_fatal("configuration syntax rule %d out of range",
		    (int)rule);
	return (rule_names[rule]);
}

/* One line, without its newline: a blank line, or one entry. */
static cm2_status_t
read_line(const char *line, size_t length, unsigned int line_number,
    cm2_config_entry_visitor_t *visit, void *context,
    cm2_config_syntax_result_t *result, cm2_error_t *error)
{
	cm2_quoted_t quoted_key, quoted_extra;
	cm2_config_token_t extra_token;
	cm2_config_entry_t entry;
	const char *comment;
	size_t content_length, position;

	if (length > CM2_CONFIG_MAX_LINE)
		return (break_rule(result, CM2_CONFIG_SYNTAX_LINE_LENGTH,
		    line_number, error, "line %u: longer than %d bytes",
		    line_number, CM2_CONFIG_MAX_LINE));

	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)line[i];

		if (byte == '\t' || (byte >= 0x20 && byte <= 0x7e))
			continue;
		return (break_rule(result, CM2_CONFIG_SYNTAX_BYTE, line_number,
		    error, "line %u, column %zu: byte 0x%02x is not "
		    "printable ASCII", line_number, i + 1, byte));
	}

	comment = memchr(line, '#', length);
	content_length = comment != NULL ? (size_t)(comment - line) : length;

	bzero(&entry, sizeof(entry));
	entry.line = line_number;
	position = 0;
	if (!next_token(line, content_length, &position, &entry.key))
		return (CM2_OK);	/* blank or comment only */
	if (!next_token(line, content_length, &position, &entry.value))
		return (break_rule(result, CM2_CONFIG_SYNTAX_NO_VALUE,
		    line_number, error, "line %u: key %s has no value",
		    line_number, cm2_quote(&quoted_key, entry.key.text,
		    entry.key.length)));
	if (next_token(line, content_length, &position, &extra_token))
		return (break_rule(result, CM2_CONFIG_SYNTAX_EXTRA_TOKEN,
		    line_number, error,
		    "line %u: unexpected %s after the value of %s", line_number,
		    cm2_quote(&quoted_extra, extra_token.text,
		    extra_token.length), cm2_quote(&quoted_key, entry.key.text,
		    entry.key.length)));

	return (visit(context, &entry, error));
}

/*
 * Find the next run of characters other than space and tab at or after
 * *position, within the first length bytes of line. Returns false when
 * only blanks remain.
 */
static bool
next_token(const char *line, size_t length, size_t *position,
    cm2_config_token_t *token)
{
	size_t start, end;

	start = *position;
	while (start < length && (line[start] == ' ' || line[start] == '\t'))
		start++;
	if (start == length) {
		*position = start;
		return (false);
	}

	end = start;
	while (end < length && line[end] != ' ' && line[end] != '\t')
		end++;

	token->text = line + start;
	token->length = end - start;
	*position = end;
	return (true);
}

/* Note the broken rule in the result and fail with the diagnostic. */
static cm2_status_t
break_rule(cm2_config_syntax_result_t *result, cm2_config_syntax_rule_t rule,
    unsigned int line, cm2_error_t *error, const char *format, ...)
{
	char message[CM2_ERROR_MESSAGE_MAX];
	va_list arguments;

	va_start(arguments, format);
	(void)vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);

	result->broken = true;
	result->rule = rule;
	result->line = line;
	return (cm2_error_set(error, CM2_ERR_INVALID, "%s", message));
}

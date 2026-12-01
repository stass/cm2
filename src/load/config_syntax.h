/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The syntax of a configuration file, before any key is known.
 *
 * A file is at most CM2_CONFIG_MAX_BYTES of lines separated by line
 * feeds; a final line without one is still a line. Each line is at most
 * CM2_CONFIG_MAX_LINE bytes, all printable ASCII or tab. A '#' starts a
 * comment that runs to the end of its line. What remains of a line is
 * blank, or exactly two tokens separated by spaces or tabs: an entry of
 * a key and its value. The syntax layer turns the file into its entries
 * in order and names the first rule the file breaks; what a key means is
 * the entry layer's (config_parse.c).
 *
 * The launcher's reader of its own configuration applies the same rules
 * in Ruby. tests/data/config-syntax/ holds the cases both readers run,
 * naming each rule by cm2_config_syntax_rule_name(), so the names below
 * are part of that shared corpus and never change.
 */

#ifndef CM2_LOAD_CONFIG_SYNTAX_H
#define CM2_LOAD_CONFIG_SYNTAX_H

#include <stdbool.h>
#include <stddef.h>

#include <cm2/error.h>

/* The rules of the syntax, in the order a line is checked against them. */
typedef enum cm2_config_syntax_rule {
	CM2_CONFIG_SYNTAX_FILE_SIZE,	/* "file-size": the whole file */
	CM2_CONFIG_SYNTAX_LINE_LENGTH,	/* "line-length" */
	CM2_CONFIG_SYNTAX_BYTE,		/* "byte": not printable ASCII or tab */
	CM2_CONFIG_SYNTAX_NO_VALUE,	/* "no-value": a key alone */
	CM2_CONFIG_SYNTAX_EXTRA_TOKEN,	/* "extra-token": a third token */
	CM2_CONFIG_SYNTAX_RULE_COUNT
} cm2_config_syntax_rule_t;

/* A slice of the input; not NUL-terminated. */
typedef struct cm2_config_token {
	const char	*text;
	size_t		 length;
} cm2_config_token_t;

/* One entry of the file, at its line (counted from 1). */
typedef struct cm2_config_entry {
	cm2_config_token_t	key;
	cm2_config_token_t	value;
	unsigned int		line;
} cm2_config_entry_t;

/*
 * Called once per entry, in file order. A status other than CM2_OK, with
 * *error filled, stops the reading and is returned as it is.
 */
typedef cm2_status_t	cm2_config_entry_visitor_t(void *context,
			    const cm2_config_entry_t *entry,
			    cm2_error_t *error);

/* What reading a file came to. */
typedef struct cm2_config_syntax_result {
	unsigned int			lines;	/* lines read */
	unsigned int			line;	/* the broken rule's; 0: file */
	cm2_config_syntax_rule_t	rule;	/* if broken */
	bool				broken;	/* a syntax rule was broken */
} cm2_config_syntax_result_t;

/*
 * Read length bytes of text into entries, calling visit(context, entry)
 * for each. Returns CM2_OK when the whole file was read and every visit
 * succeeded. A broken rule stops the reading with CM2_ERR_INVALID, a
 * diagnostic that names the line ("line 3: ...", or the size for
 * file-size) and quotes input bytes only through cm2_quote(), and
 * result->broken set with the rule and its line; a visit that fails
 * stops it with the visit's status and result->broken clear. Either way
 * result->lines counts the lines read, the stopping one included. Every
 * loop is bounded by length, which is checked first, and nothing
 * recurses.
 */
cm2_status_t	cm2_config_syntax_read(const char *text, size_t length,
		    cm2_config_entry_visitor_t *visit, void *context,
		    cm2_config_syntax_result_t *result, cm2_error_t *error);

/* The rule's name as the shared corpus writes it, such as "no-value". */
const char	*cm2_config_syntax_rule_name(cm2_config_syntax_rule_t rule);

#endif /* CM2_LOAD_CONFIG_SYNTAX_H */

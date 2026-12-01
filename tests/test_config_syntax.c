/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The configuration syntax layer against the shared corpus.
 *
 * tests/data/config-syntax/ holds cases of the configuration file's
 * syntax: each NAME.conf with its outcome NAME.expect, a line
 * "entry LINE KEY VALUE" for each entry in file order, or, for a file that
 * breaks a rule, only the one line "error LINE RULE" for the first rule
 * broken (LINE 0 for a rule of the whole file). The launcher's Ruby reader runs the same cases, so
 * the two readers of the syntax cannot drift apart. This test runs every
 * case through cm2_config_syntax_read(), writes the outcome in the
 * corpus's form and compares it with the .expect file byte for byte.
 * The corpus must be complete: a .conf without its .expect, or the
 * reverse, fails, and so does a rule that no case breaks.
 *
 * The test runs with the tree's root as its working directory, as every
 * test that reads tests/data does.
 */

#include <sys/types.h>

#include <dirent.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/config.h>
#include <cm2/error.h>

#include "harness.h"
#include "load/config_syntax.h"
#include "load/file.h"

#define CORPUS_DIR		"tests/data/config-syntax"
/* A case may pass the file-size limit by a little, to test it. */
#define CASE_MAX_BYTES		(2 * CM2_CONFIG_MAX_BYTES)
#define EXPECT_MAX_BYTES	(8 * CASE_MAX_BYTES)
#define CASE_NAME_MAX		128
#define CASES_MAX		256

/*
 * One case's outcome as the corpus writes it. Each entry line holds at
 * most a line's bytes besides its number, and a line yields at most one
 * entry of at least 2 bytes ("k v"), so 8 bytes of outcome per byte of
 * input always suffice.
 */
typedef struct outcome {
	char	*text;
	size_t	 length;
	size_t	 capacity;
} outcome_t;

/* The corpus's case names, NAME of NAME.conf and NAME.expect. */
typedef struct corpus {
	char	conf[CASES_MAX][CASE_NAME_MAX];
	char	expect[CASES_MAX][CASE_NAME_MAX];
	size_t	conf_count;
	size_t	expect_count;
} corpus_t;

static void	outcome_append(outcome_t *outcome, const char *format, ...)
		    CM2_PRINTFLIKE(2, 3);

static void
outcome_append(outcome_t *outcome, const char *format, ...)
{
	size_t room = outcome->capacity - outcome->length;
	va_list arguments;
	int written;

	va_start(arguments, format);
	written = vsnprintf(outcome->text + outcome->length, room, format,
	    arguments);
	va_end(arguments);
	if (written < 0 || (size_t)written >= room)
		abort();
	outcome->length += (size_t)written;
}

/* The visitor: one "entry LINE KEY VALUE" line per entry. */
static cm2_status_t
write_entry(void *context, const cm2_config_entry_t *entry,
    cm2_error_t *error CM2_UNUSED)
{
	outcome_t *outcome = context;

	outcome_append(outcome, "entry %u %.*s %.*s\n", entry->line,
	    (int)entry->key.length, entry->key.text,
	    (int)entry->value.length, entry->value.text);
	return (CM2_OK);
}

/*
 * The name of path under the corpus without suffix, if it ends in
 * suffix; false for any other file.
 */
static bool
case_name(const char *file, const char *suffix, char name[CASE_NAME_MAX])
{
	size_t length = strlen(file), suffix_length = strlen(suffix);

	if (length <= suffix_length || length - suffix_length >= CASE_NAME_MAX ||
	    strcmp(file + length - suffix_length, suffix) != 0)
		return (false);
	bcopy(file, name, length - suffix_length);
	name[length - suffix_length] = '\0';
	return (true);
}

static bool
name_listed(char names[][CASE_NAME_MAX], size_t count, const char *name)
{
	for (size_t i = 0; i < count; i++) {
		if (strcmp(names[i], name) == 0)
			return (true);
	}
	return (false);
}

/* The corpus's .conf and .expect names; false if it cannot be listed. */
static bool
list_corpus(test_context_t *context, corpus_t *corpus)
{
	struct dirent *dirent;
	char name[CASE_NAME_MAX];
	DIR *dir;

	corpus->conf_count = 0;
	corpus->expect_count = 0;
	dir = opendir(CORPUS_DIR);
	if (!TEST_REQUIRE(context, dir != NULL, "cannot open %s", CORPUS_DIR))
		return (false);
	while ((dirent = readdir(dir)) != NULL) {
		if (case_name(dirent->d_name, ".conf", name)) {
			if (corpus->conf_count == CASES_MAX)
				abort();
			bcopy(name, corpus->conf[corpus->conf_count++],
			    sizeof(name));
		} else if (case_name(dirent->d_name, ".expect", name)) {
			if (corpus->expect_count == CASES_MAX)
				abort();
			bcopy(name, corpus->expect[corpus->expect_count++],
			    sizeof(name));
		}
	}
	(void)closedir(dir);
	return (true);
}

/* Read CORPUS_DIR/NAME.SUFFIX within max_bytes; false, reported, if not. */
static bool
read_case_file(test_context_t *context, const char *name, const char *suffix,
    size_t max_bytes, void **contents, size_t *length)
{
	char path[CASE_NAME_MAX + sizeof(CORPUS_DIR) + 16];
	cm2_error_t error;

	(void)snprintf(path, sizeof(path), "%s/%s%s", CORPUS_DIR, name,
	    suffix);
	cm2_error_clear(&error);
	return (TEST_REQUIRE_STATUS(context, cm2_read_input(path, max_bytes,
	    contents, length, &error), CM2_OK, &error));
}

/*
 * Run one case and compare its outcome with its .expect; set the bit of
 * the rule its outcome names in *rules_seen.
 */
static void
run_case(test_context_t *context, const char *name, unsigned int *rules_seen)
{
	cm2_config_syntax_result_t result;
	void *conf, *expect;
	size_t conf_length, expect_length;
	outcome_t outcome;
	cm2_error_t error;
	cm2_status_t status;

	if (!read_case_file(context, name, ".conf", CASE_MAX_BYTES, &conf,
	    &conf_length))
		return;
	if (!read_case_file(context, name, ".expect", EXPECT_MAX_BYTES,
	    &expect, &expect_length)) {
		free(conf);
		return;
	}
	outcome.capacity = 8 * conf_length + 64;
	outcome.length = 0;
	outcome.text = malloc(outcome.capacity);
	if (outcome.text == NULL)
		abort();

	cm2_error_clear(&error);
	status = cm2_config_syntax_read(conf, conf_length, write_entry,
	    &outcome, &result, &error);
	if (status != CM2_OK && result.broken) {
		/* A file that breaks a rule has that rule as its outcome. */
		outcome.length = 0;
		outcome_append(&outcome, "error %u %s\n", result.line,
		    cm2_config_syntax_rule_name(result.rule));
		*rules_seen |= 1u << result.rule;
	}
	TEST_CHECK(context, status == CM2_OK || result.broken,
	    "%s: the read failed outside the syntax: %s", name,
	    error.message);
	TEST_CHECK(context, outcome.length == expect_length &&
	    bcmp(outcome.text, expect, expect_length) == 0,
	    "%s: outcome\n%.*s\ninstead of\n%.*s", name,
	    (int)(outcome.length < 2048 ? outcome.length : 2048), outcome.text,
	    (int)(expect_length < 2048 ? expect_length : 2048),
	    (const char *)expect);

	free(outcome.text);
	free(expect);
	free(conf);
}

/* Every case gives the outcome it names, and the corpus is complete. */
static void
test_corpus(test_context_t *context)
{
	static corpus_t corpus;
	unsigned int rules_seen = 0;

	if (!list_corpus(context, &corpus))
		return;
	TEST_CHECK(context, corpus.conf_count > 0, "%s holds no case",
	    CORPUS_DIR);
	for (size_t i = 0; i < corpus.conf_count; i++) {
		if (!TEST_REQUIRE(context, name_listed(corpus.expect,
		    corpus.expect_count, corpus.conf[i]),
		    "%s.conf has no .expect", corpus.conf[i]))
			continue;
		run_case(context, corpus.conf[i], &rules_seen);
	}
	for (size_t i = 0; i < corpus.expect_count; i++)
		TEST_CHECK(context, name_listed(corpus.conf, corpus.conf_count,
		    corpus.expect[i]), "%s.expect has no .conf",
		    corpus.expect[i]);
	for (int rule = 0; rule < CM2_CONFIG_SYNTAX_RULE_COUNT; rule++)
		TEST_CHECK(context, (rules_seen & (1u << rule)) != 0,
		    "no case breaks the rule %s",
		    cm2_config_syntax_rule_name((cm2_config_syntax_rule_t)rule));
}

/*
 * A visitor's failure stops the read with its own status and no broken
 * rule, after the lines read so far.
 */
static cm2_status_t
refuse_second_entry(void *context, const cm2_config_entry_t *entry,
    cm2_error_t *error)
{
	unsigned int *visits = context;

	(*visits)++;
	if (entry->line < 2)
		return (CM2_OK);
	return (cm2_error_set(error, CM2_ERR_UNSUPPORTED, "refused"));
}

static void
test_visitor_failure_stops(test_context_t *context)
{
	static const char text[] = "a 1\n\nb 2\nc d e\n";
	cm2_config_syntax_result_t result;
	unsigned int visits = 0;
	cm2_error_t error;

	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_config_syntax_read(text,
	    sizeof(text) - 1, refuse_second_entry, &visits, &result, &error),
	    CM2_ERR_UNSUPPORTED, &error);
	TEST_CHECK(context, !result.broken && result.lines == 3 &&
	    visits == 2, "broken %d, lines %u, visits %u", (int)result.broken,
	    result.lines, visits);
}

static const test_case_t cases[] = {
	TEST_CASE(test_corpus),
	TEST_CASE(test_visitor_failure_stops),
};

int
main(void)
{
	return (test_main("config_syntax", cases, CM2_NITEMS(cases)));
}

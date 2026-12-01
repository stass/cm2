/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The test-program parser. The input is untrusted.
 *
 * The parser checks the whole text first (its size and its bytes), then
 * works through it one line at a time and never looks back: it checks the
 * line's length, drops a trailing comment, splits the rest into at most
 * CM2_TESTPROG_MAX_TOKENS tokens, and turns the line into one statement
 * of the program, a bundle with its repeat count, a set of restores or a
 * set of expectations. Every name is looked up in the tables the array itself
 * uses (the line names of program_syntax.c, the item table, the stop
 * reasons, the inference registry), and every number is checked against
 * its field's width before it is stored. The running total of bundles is
 * checked before each statement is added. Nothing is executed here, so a
 * malformed program runs nothing.
 *
 * The lines, in brief:
 *
 *	cm2-array-test 1			the header, exactly
 *	machine KEY VALUE ...			once, before anything else
 *	cite TEXT				after the machine line
 *	strict on|off				once, before any statement
 *	OP NAME[.S]=VALUE ...			a bundle
 *	repeat N OP NAME[.S]=VALUE ...		N copies of it
 *	repeat N period=P			N copies of the period of
 *						the P bundle lines after it
 *	init TARGET NAME=VALUE ...		restores
 *	init sprint PATH KEY=N ... value=V	SPRINT's state at power-up
 *	init inference NAME cycle=N		an inference record entry
 *	init written all			every written bit set
 *	expect TARGET NAME=VALUE ...		comparisons
 *	expect rug|sense NAME=VALUE ...
 *	expect sprint PATH KEY=N ... value=V	an element of SPRINT
 *	expect stop REASON [inference NAME]	the stop, and strict-
 *						inference's inference
 *	expect inference NAME			the record holds it
 *	expect inferences none | NAME ...	the record is exactly this
 *
 * A bundle's OP is an opcode name or raw, and its NAMEs are the names
 * syntax_line_fields() gives a line of that OP and clocked=, the mask of
 * the sections it clocks (every section when not named); each name sets
 * its field in every clocked section's record, or with the suffix .S in
 * section S's only, S a clocked section. An OP that takes no INSTR
 * field, nop or read, takes the INSTR names of the SPRINT operation the
 * line's sprint-op gives without a suffix. A TARGET is an item kind of
 * the item table (memory, plane NAME, chip, machine, written KIND
 * [NAME], pipeline, counter), and its NAMEs are the indices the kind uses
 * and the fields it holds. The sprint target's PATH is a field path of
 * SPRINT's schema, its KEYs the root element's key (node, block or
 * section) and index for an array inside it; init sprint lines come
 * before every other init, bundle and expect, on a machine line that
 * names sprint, and set the state the part is created in. The P lines of
 * a period are bundle lines, each statement a bundle, and nothing else,
 * not even an empty line, may stand among them. After expect stop come
 * only expectations and init inference lines, the entries of the
 * inference record a run wrote after its stop.
 *
 * Every loop is bounded by the input, itself bounded by
 * CM2_TESTPROG_MAX_BYTES, and nothing recurses. Program text reaches a
 * diagnostic only through cm2_quote().
 */

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>
#include <cm2/inference.h>
#include <cm2/testprog.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/program_syntax.h"
#include "array/testprog_impl.h"
#include "core/config_keys.h"
#include "core/internal.h"
#include "core/machine_sizes.h"
#include "sprint/sprint.h"

/* The first line of every program. */
#define PROGRAM_HEADER	"cm2-array-test 1"

/*
 * The largest cycle count a program may set: every bundle a program can
 * issue after it still ends below 2^63, where the array stops counting.
 */
#define MAX_PROGRAM_CYCLE						\
	(CM2_ARRAY_CYCLE_LIMIT - 1 - CM2_TESTPROG_MAX_BUNDLES)

_Static_assert(TESTPROG_SENSE_OUTPUTS == SYNTAX_OUTPUT_COUNT,
    "an expect sense line holds every sense output");

/* A slice of the input; not NUL-terminated. */
typedef struct token {
	const char	*text;
	size_t		 length;
} token_t;

/* A "name=value" token, with the name's optional ".s" section suffix. */
typedef struct assignment_token {
	token_t		name;
	token_t		value;
	int		section;	/* -1: no suffix */
} assignment_token_t;

/* A key=value token of a line, and whether its target took it. */
typedef struct target_key {
	assignment_token_t	assignment;
	bool			used;
} target_key_t;

typedef struct target_keys {
	target_key_t	key[CM2_TESTPROG_MAX_TOKENS];
	size_t		count;
} target_keys_t;

/* A name a bundle line has given, with its section suffix. */
typedef struct name_seen {
	token_t		name;
	int		section;	/* -1: no suffix */
} name_seen_t;

typedef struct names_seen {
	name_seen_t	seen[CM2_TESTPROG_MAX_TOKENS];
	size_t		count;
} names_seen_t;

typedef struct parser {
	cm2_testprog_t	*program;
	cm2_error_t	*error;
	uint32_t	*error_line;	/* the line a refusal concerns */
	uint32_t	 line_number;
	bool		 have_machine;
	bool		 have_strict;
	bool		 have_actions;	/* an init, bundle or expect so far */
	bool		 after_stop;	/* an expect stop so far */
	/* The open period: its line, its bundles and those still owed. */
	uint32_t	 period_line;
	uint32_t	 period_bundles;
	uint32_t	 period_owed;
	token_t		 tokens[CM2_TESTPROG_MAX_TOKENS];
	size_t		 token_count;
} parser_t;

/* Which of SPRINT's keys a machine line has given. */
typedef struct sprint_keys {
	bool	version;	/* sprint */
	bool	fpu;
} sprint_keys_t;

static cm2_status_t	add_assignment(parser_t *parser,
			    const cm2_array_item_t *item, uint64_t value,
			    uint64_t mask);
static cm2_status_t	add_records(parser_t *parser,
			    const cm2_bundle_t *records);
static cm2_status_t	add_sprint_assignment(parser_t *parser,
			    const sprint_assignment_t *assignment);
static cm2_status_t	add_statement(parser_t *parser,
			    const testprog_statement_t *statement);
static cm2_status_t	assignment_sections(parser_t *parser,
			    const assignment_token_t *assignment,
			    uint8_t clocked, uint32_t *first, uint32_t *end);
static cm2_status_t	check_keys_used(parser_t *parser,
			    const target_keys_t *keys);
static cm2_status_t	check_name_order(parser_t *parser,
			    names_seen_t *seen,
			    const assignment_token_t *assignment, bool shared);
static cm2_status_t	collect_keys(parser_t *parser, size_t from,
			    target_keys_t *keys);
static cm2_status_t	fail(parser_t *parser, const char *format, ...)
			    CM2_PRINTFLIKE(2, 3);
static bool		field_value(const syntax_field_t *field,
			    token_t text, uint32_t *value);
static cm2_status_t	find_op(parser_t *parser, token_t token,
			    syntax_op_t *op);
static cm2_array_part_t	find_part_key(token_t key);
static bool		name_shared(const syntax_field_t *fields,
			    size_t count, token_t name);
static bool		op_named(token_t token, syntax_op_t *op);
static cm2_status_t	parse_assignment(parser_t *parser, token_t token,
			    bool allow_suffix, assignment_token_t *assignment);
static cm2_status_t	parse_bundle(parser_t *parser, size_t first,
			    uint32_t count);
static cm2_status_t	parse_bundle_records(parser_t *parser, size_t first,
			    cm2_bundle_t *bundle);
static cm2_status_t	parse_clocked(parser_t *parser, size_t first,
			    uint8_t *clocked);
static cm2_status_t	parse_expect(parser_t *parser);
static cm2_status_t	parse_expect_inference_set(parser_t *parser,
			    testprog_statement_t *statement);
static cm2_status_t	parse_init_inference(parser_t *parser);
static cm2_status_t	parse_line_sprint_op(parser_t *parser, size_t first,
			    syntax_op_t op, uint32_t *sprint_op);
static cm2_status_t	parse_init_written_all(parser_t *parser);
static cm2_status_t	parse_expect_rug(parser_t *parser,
			    testprog_statement_t *statement);
static cm2_status_t	parse_expect_stop(parser_t *parser,
			    testprog_statement_t *statement);
static cm2_status_t	parse_expect_sense(parser_t *parser,
			    testprog_statement_t *statement);
static cm2_status_t	parse_field_value(parser_t *parser,
			    const assignment_token_t *assignment,
			    unsigned int width, const syntax_symbols_t *symbols,
			    uint64_t *value);
static cm2_status_t	parse_line(parser_t *parser, const char *line,
			    size_t length);
static cm2_status_t	check_sprint_keys(parser_t *parser,
			    const sprint_keys_t *given);
static cm2_status_t	parse_config_value(parser_t *parser,
			    cm2_config_key_t key, token_t word,
			    uint32_t *value);
static cm2_status_t	parse_machine(parser_t *parser);
static cm2_status_t	parse_sprint_key(parser_t *parser, token_t key,
			    token_t word, sprint_keys_t *given, bool *taken);
static cm2_status_t	parse_io_key(parser_t *parser, token_t key,
			    token_t word, bool *given, bool *taken);
static cm2_status_t	check_io_key(parser_t *parser);
static bool		parse_number(token_t token, uint64_t *value);
static cm2_status_t	parse_period_line(parser_t *parser);
static cm2_status_t	parse_repeat_period(parser_t *parser,
			    uint32_t count);
static cm2_status_t	parse_sprint_target(parser_t *parser, bool expect);
static cm2_status_t	parse_target(parser_t *parser, bool expect,
			    size_t first);
static cm2_status_t	resolve_assignment(parser_t *parser, syntax_op_t op,
			    const syntax_field_t *fields, size_t count,
			    const assignment_token_t *assignment,
			    const syntax_field_t **fieldp, uint32_t *value);
static unsigned int	section_lines(const cm2_testprog_t *program);
static cm2_status_t	store_value(parser_t *parser,
			    const syntax_field_t *field,
			    cm2_section_record_t *record, uint32_t value);
static cm2_status_t	take_chip(parser_t *parser, target_keys_t *keys,
			    uint32_t *chip);
static cm2_status_t	take_field(parser_t *parser, target_keys_t *keys,
			    cm2_array_item_kind_t kind, uint32_t field,
			    bool required, bool *found, uint64_t *value);
static cm2_status_t	take_index(parser_t *parser, target_keys_t *keys,
			    syntax_index_key_t key, bool required, bool *found,
			    uint64_t *value);
static cm2_status_t	take_key(parser_t *parser, target_keys_t *keys,
			    const char *name, unsigned int width,
			    const syntax_symbols_t *symbols, bool required,
			    bool *found, uint64_t *value);
static cm2_status_t	take_packed_keys(parser_t *parser,
			    target_keys_t *keys,
			    const syntax_packed_keys_t *table, uint64_t *packed,
			    uint64_t *mask);
static cm2_status_t	take_register(parser_t *parser, target_keys_t *keys,
			    uint8_t *reg);
static cm2_status_t	take_sections(parser_t *parser, target_keys_t *keys,
			    bool required, uint32_t *first, uint32_t *end);
static cm2_status_t	target_fields(parser_t *parser, target_keys_t *keys,
			    cm2_array_item_kind_t kind, bool expect);
static cm2_status_t	target_memory(parser_t *parser, target_keys_t *keys,
			    bool expect);
static cm2_status_t	target_pipeline(parser_t *parser,
			    target_keys_t *keys, bool expect);
static cm2_status_t	target_plane(parser_t *parser, target_keys_t *keys,
			    uint32_t plane);
static cm2_status_t	target_written(parser_t *parser,
			    target_keys_t *keys, uint32_t written);
static bool		token_is(token_t token, const char *word);
static cm2_status_t	tokenize(parser_t *parser, const char *line,
			    size_t length);

cm2_status_t
cm2_testprog_parse(const void *text_bytes, size_t length,
    cm2_testprog_t **programp, uint32_t *linep, cm2_error_t *error)
{
	const char *text = text_bytes;
	cm2_testprog_t *program;
	cm2_status_t status;
	size_t line_start;
	parser_t parser;

	*programp = NULL;
	*linep = 0;
	if (length > CM2_TESTPROG_MAX_BYTES)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the program is %zu bytes, more than the %u-byte limit",
		    length, CM2_TESTPROG_MAX_BYTES));
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)text[i];

		if ((byte >= 0x20 && byte < 0x7f) || byte == '\t' ||
		    byte == '\n')
			continue;
		*linep = 1;
		for (size_t j = 0; j < i; j++)
			*linep += text[j] == '\n';
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "byte 0x%02x is not printable ASCII, tab or LF", byte));
	}

	program = calloc(1, sizeof(*program));
	if (program == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the program"));
	bzero(&parser, sizeof(parser));
	parser.program = program;
	parser.error = error;
	parser.error_line = linep;

	/* Every line ends with an LF, the last one included. */
	line_start = 0;
	status = CM2_OK;
	while (line_start < length && status == CM2_OK) {
		const char *newline = memchr(text + line_start, '\n',
		    length - line_start);
		size_t line_length;

		parser.line_number++;
		if (newline == NULL) {
			status = fail(&parser, "the last line has no line end");
			break;
		}
		line_length = (size_t)(newline - (text + line_start));
		status = parse_line(&parser, text + line_start, line_length);
		line_start += line_length + 1;
	}
	if (status == CM2_OK && parser.line_number == 0) {
		parser.line_number = 1;
		status = fail(&parser, "the program is empty; it starts with "
		    "\"" PROGRAM_HEADER "\"");
	}
	if (status == CM2_OK && !parser.have_machine)
		status = fail(&parser, "the program has no machine line");
	if (status == CM2_OK && parser.period_owed != 0)
		status = fail(&parser, "the program ends before the period of "
		    "the repeat on line %u has its %u bundle lines",
		    parser.period_line, parser.period_bundles);
	if (status != CM2_OK) {
		cm2_testprog_free(program);
		return (status);
	}
	*programp = program;
	return (CM2_OK);
}

void
cm2_testprog_free(cm2_testprog_t *program)
{
	if (program == NULL)
		return;
	free(program->statements);
	free(program->assignments);
	free(program->sprint_assignments);
	free(program->records);
	free(program);
}

uint64_t
cm2_testprog_bundles(const cm2_testprog_t *program)
{
	return (program->bundles);
}

/*
 * One line, without its LF. The header is compared byte for byte; the
 * opening lines come in their order (machine, then cites and strict);
 * an open period takes only bundle lines; after an expect stop only
 * expectations and init inference lines follow.
 */
static cm2_status_t
parse_line(parser_t *parser, const char *line, size_t length)
{
	token_t first;
	uint64_t count;
	cm2_status_t status;

	if (parser->line_number == 1) {
		if (length != strlen(PROGRAM_HEADER) ||
		    memcmp(line, PROGRAM_HEADER, length) != 0)
			return (fail(parser, "the program does not start with "
			    "the line \"" PROGRAM_HEADER "\""));
		return (CM2_OK);
	}
	if (length > CM2_TESTPROG_MAX_LINE)
		return (fail(parser, "longer than %u bytes",
		    CM2_TESTPROG_MAX_LINE));
	status = tokenize(parser, line, length);
	if (status != CM2_OK)
		return (status);
	if (parser->period_owed != 0)
		return (parse_period_line(parser));
	if (parser->token_count == 0)
		return (CM2_OK);
	first = parser->tokens[0];

	if (token_is(first, "machine")) {
		if (parser->have_machine)
			return (fail(parser, "a second machine line"));
		return (parse_machine(parser));
	}
	if (!parser->have_machine)
		return (fail(parser, "the machine line comes before anything "
		    "else"));
	if (token_is(first, "cite")) {
		if (parser->token_count < 2)
			return (fail(parser, "cite takes the source it cites"));
		return (CM2_OK);
	}
	if (token_is(first, "strict")) {
		if (parser->have_strict)
			return (fail(parser, "strict given twice"));
		if (parser->have_actions ||
		    parser->program->sprint_init_count != 0)
			return (fail(parser, "strict comes before any init, "
			    "bundle or expect"));
		if (parser->token_count != 2 || (!token_is(parser->tokens[1],
		    "on") && !token_is(parser->tokens[1], "off")))
			return (fail(parser, "strict takes on or off"));
		parser->program->strict = token_is(parser->tokens[1], "on");
		parser->have_strict = true;
		return (CM2_OK);
	}

	/*
	 * init sprint lines come before every other init, bundle and expect
	 * line: the runner applies them together, in one checked restore,
	 * when it creates the machine, so their place in the text is their
	 * place in the run.
	 */
	if (token_is(first, "init") && parser->token_count >= 2 &&
	    token_is(parser->tokens[1],
	    cm2_array_part_name(CM2_ARRAY_PART_SPRINT))) {
		if (parser->have_actions)
			return (fail(parser, "init sprint comes before every "
			    "other init, bundle and expect"));
		return (parse_sprint_target(parser, false));
	}
	parser->have_actions = true;
	if (token_is(first, "expect"))
		return (parse_expect(parser));
	/*
	 * A stop freezes the array's state, not its inference record, so
	 * an entry recorded after the stop may follow it.
	 */
	if (token_is(first, "init") && parser->token_count >= 2 &&
	    token_is(parser->tokens[1], SYNTAX_INFERENCE_TARGET))
		return (parse_init_inference(parser));
	if (parser->after_stop)
		return (fail(parser, "only expect and init inference "
		    "statements may follow expect stop"));
	if (token_is(first, "init")) {
		if (parser->token_count >= 3 && token_is(parser->tokens[1],
		    "written") && token_is(parser->tokens[2], "all"))
			return (parse_init_written_all(parser));
		return (parse_target(parser, false, 1));
	}
	if (token_is(first, "repeat")) {
		if (parser->token_count < 3 ||
		    !parse_number(parser->tokens[1], &count) || count < 1 ||
		    count > CM2_TESTPROG_MAX_REPEAT)
			return (fail(parser, "repeat takes a count from 1 to "
			    "%u and a bundle or " SYNTAX_PERIOD_KEY "=",
			    CM2_TESTPROG_MAX_REPEAT));
		/*
		 * A bundle line starts with an opcode name, which holds no
		 * '='; a token with one is the period=P of the period form.
		 */
		if (memchr(parser->tokens[2].text, '=',
		    parser->tokens[2].length) != NULL)
			return (parse_repeat_period(parser, (uint32_t)count));
		return (parse_bundle(parser, 2, (uint32_t)count));
	}
	return (parse_bundle(parser, 0, 1));
}

/*
 * repeat N period=P: a period of P bundles, 2 to CM2_ARRAY_PERIOD_MAX,
 * issued N times through one cm2_array_repeat(). The statement is added
 * now with no records; the P lines that follow must be bundle lines, and
 * each adds one record to it (parse_period_line()).
 */
static cm2_status_t
parse_repeat_period(parser_t *parser, uint32_t count)
{
	cm2_testprog_t *program = parser->program;
	testprog_statement_t statement;
	assignment_token_t assignment;
	cm2_quoted_t quoted;
	cm2_status_t status;
	uint64_t period;

	status = parse_assignment(parser, parser->tokens[2], false,
	    &assignment);
	if (status != CM2_OK)
		return (status);
	if (!token_is(assignment.name, SYNTAX_PERIOD_KEY))
		return (fail(parser, "repeat takes a bundle or "
		    SYNTAX_PERIOD_KEY "=, not %s", cm2_quote(&quoted,
		    assignment.name.text, assignment.name.length)));
	if (!parse_number(assignment.value, &period) || period < 2 ||
	    period > CM2_ARRAY_PERIOD_MAX)
		return (fail(parser, SYNTAX_PERIOD_KEY " is a number of "
		    "bundles from 2 to %u", CM2_ARRAY_PERIOD_MAX));
	if (parser->token_count != 3)
		return (fail(parser, "repeat N " SYNTAX_PERIOD_KEY "=P takes "
		    "nothing more; the period's bundles follow on lines of "
		    "their own"));
	if ((uint64_t)count * period >
	    CM2_TESTPROG_MAX_BUNDLES - program->bundles)
		return (fail(parser, "the program issues more than 2^26 "
		    "bundles"));

	bzero(&statement, sizeof(statement));
	statement.kind = TESTPROG_BUNDLE;
	statement.line = parser->line_number;
	statement.u.bundle.first = program->record_count;
	statement.u.bundle.period = (uint32_t)period;
	statement.u.bundle.count = count;
	status = add_statement(parser, &statement);
	if (status != CM2_OK)
		return (status);
	program->bundles += (uint64_t)count * period;
	parser->period_line = parser->line_number;
	parser->period_bundles = (uint32_t)period;
	parser->period_owed = (uint32_t)period;
	return (CM2_OK);
}

/*
 * A line inside a period: a bundle line, whose records join the period
 * of the repeat statement before it. Any other statement, and a line
 * without one, is refused, so a period is always P consecutive bundles.
 */
static cm2_status_t
parse_period_line(parser_t *parser)
{
	cm2_bundle_t records;
	syntax_op_t op;
	cm2_status_t status;

	if (parser->token_count == 0 || !op_named(parser->tokens[0], &op))
		return (fail(parser, "the period of the repeat on line %u "
		    "needs %u more of its %u bundle lines, and this line is "
		    "not a bundle line", parser->period_line,
		    parser->period_owed, parser->period_bundles));
	status = parse_bundle_records(parser, 0, &records);
	if (status != CM2_OK)
		return (status);
	if (parser->period_owed < parser->period_bundles &&
	    records.clocked != parser->program->records[
	    parser->program->record_count - 1].clocked)
		return (fail(parser, "the period of the repeat on line %u "
		    "clocks other sections than this bundle; every bundle of "
		    "a period has the same " SYNTAX_CLOCKED_KEY " mask",
		    parser->period_line));
	status = add_records(parser, &records);
	if (status != CM2_OK)
		return (status);
	parser->period_owed--;
	return (CM2_OK);
}

/* Split a line into tokens, up to a comment. */
static cm2_status_t
tokenize(parser_t *parser, const char *line, size_t length)
{
	size_t position = 0;

	parser->token_count = 0;
	for (;;) {
		size_t start;

		while (position < length &&
		    (line[position] == ' ' || line[position] == '\t'))
			position++;
		if (position == length || line[position] == '#')
			return (CM2_OK);
		start = position;
		while (position < length && line[position] != ' ' &&
		    line[position] != '\t' && line[position] != '#')
			position++;
		if (parser->token_count == CM2_TESTPROG_MAX_TOKENS)
			return (fail(parser, "more than %u tokens",
			    CM2_TESTPROG_MAX_TOKENS));
		parser->tokens[parser->token_count].text = line + start;
		parser->tokens[parser->token_count].length = position - start;
		parser->token_count++;
	}
}

/*
 * The part whose state key is key (testprog_part_key()), or
 * CM2_ARRAY_PART_COUNT when key is no part's state key.
 */
static cm2_array_part_t
find_part_key(token_t key)
{
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		cm2_array_part_t part = (cm2_array_part_t)p;

		if (testprog_part_key(part) == TESTPROG_PART_STATE &&
		    token_is(key, cm2_array_part_name(part)))
			return (part);
	}
	return (CM2_ARRAY_PART_COUNT);
}

/*
 * The value of a configuration key's named value on the machine line,
 * which the key must support: a SPRINT version or an FPU type.
 */
static cm2_status_t
parse_config_value(parser_t *parser, cm2_config_key_t key, token_t word,
    uint32_t *value)
{
	const cm2_config_key_spec_t *spec = cm2_config_key_spec(key);
	const cm2_config_value_t *named;
	cm2_quoted_t quoted;

	named = cm2_config_value_by_name(spec, word.text, word.length);
	if (named == NULL || !named->supported)
		return (fail(parser, "%s takes no value %s", spec->name,
		    cm2_quote(&quoted, word.text, word.length)));
	*value = named->value;
	return (CM2_OK);
}

/*
 * A machine-line key of SPRINT, the one part keyed by its variant
 * (design-sprint-fpu.md 7.5): sprint, spelled as the part is named,
 * gives the version and makes the part modeled; fpu gives the FPU type
 * every node has, none when not given. Sets *taken when key is either.
 */
static cm2_status_t
parse_sprint_key(parser_t *parser, token_t key, token_t word,
    sprint_keys_t *given, bool *taken)
{
	cm2_testprog_t *program = parser->program;
	cm2_status_t status;
	uint32_t value;

	*taken = true;
	if (token_is(key, cm2_array_part_name(CM2_ARRAY_PART_SPRINT))) {
		if (given->version)
			return (fail(parser, "%s given twice",
			    cm2_array_part_name(CM2_ARRAY_PART_SPRINT)));
		status = parse_config_value(parser, CM2_CONFIG_KEY_SPRINT,
		    word, &value);
		if (status != CM2_OK)
			return (status);
		program->sprint = (cm2_sprint_t)value;
		program->parts[CM2_ARRAY_PART_SPRINT] = CM2_ARRAY_PART_MODELED;
		given->version = true;
		return (CM2_OK);
	}
	if (token_is(key, cm2_config_key_spec(CM2_CONFIG_KEY_FPU)->name)) {
		if (given->fpu)
			return (fail(parser, "fpu given twice"));
		status = parse_config_value(parser, CM2_CONFIG_KEY_FPU, word,
		    &value);
		if (status != CM2_OK)
			return (status);
		program->fpu = (cm2_fpu_t)value;
		given->fpu = true;
		return (CM2_OK);
	}
	*taken = false;
	return (CM2_OK);
}

/*
 * SPRINT's keys once the machine line and its sizes are read: fpu needs
 * sprint, and the parser refuses a variant this build does not model and
 * sizes no SPRINT has, which the runner could not build.
 */
static cm2_status_t
check_sprint_keys(parser_t *parser, const sprint_keys_t *given)
{
	cm2_testprog_t *program = parser->program;
	cm2_error_t sprint_error;

	if (!given->version) {
		if (given->fpu)
			return (fail(parser, "fpu names the FPUs of SPRINT, "
			    "and the line gives no sprint"));
		return (CM2_OK);
	}
	if (sprint_machine_supported(program->sprint, program->fpu,
	    program->processors, program->sections, &sprint_error) != CM2_OK)
		return (fail(parser, "%s", sprint_error.message));
	return (CM2_OK);
}

/*
 * The machine line's key of the I/O system, spelled as the part is named:
 * it takes the configuration's io values, none or framebuffer:B:I, and
 * makes the part modeled. Sets *taken when key is io.
 */
static cm2_status_t
parse_io_key(parser_t *parser, token_t key, token_t word, bool *given,
    bool *taken)
{
	cm2_testprog_t *program = parser->program;
	cm2_config_t decoded;
	cm2_status_t status;
	uint32_t value;

	*taken = token_is(key, cm2_array_part_name(CM2_ARRAY_PART_IO));
	if (!*taken)
		return (CM2_OK);
	if (*given)
		return (fail(parser, "%s given twice",
		    cm2_array_part_name(CM2_ARRAY_PART_IO)));
	status = parse_config_value(parser, CM2_CONFIG_KEY_IO, word, &value);
	if (status != CM2_OK)
		return (status);
	/* The configuration's own setter turns the value into the board. */
	bzero(&decoded, sizeof(decoded));
	cm2_config_set(&decoded, CM2_CONFIG_KEY_IO, value);
	program->io = decoded.io;
	program->parts[CM2_ARRAY_PART_IO] = CM2_ARRAY_PART_MODELED;
	*given = true;
	return (CM2_OK);
}

/*
 * The I/O key once the machine line and its sizes are read: a board needs
 * sections of whole backplanes and a backplane the machine has, by the
 * configuration's rule.
 */
static cm2_status_t
check_io_key(parser_t *parser)
{
	const cm2_testprog_t *program = parser->program;

	if (!program->io.framebuffer)
		return (CM2_OK);
	if (!cm2_backplane_present(program->processors, program->sections,
	    program->io.backplane))
		return (fail(parser, "io: backplane %u is not in a machine of "
		    "%u processors in %u sections of whole backplanes",
		    program->io.backplane, program->processors,
		    program->sections));
	return (CM2_OK);
}

/*
 * The machine line: processors, memory-bits and chip, and optionally
 * sections, first-chip and the part keys. Each key is known before its
 * value is read. The sizes are checked here as the array checks them,
 * and the parts as the runner builds them, so a program describes only
 * a machine that can exist.
 */
static cm2_status_t
parse_machine(parser_t *parser)
{
	cm2_testprog_t *program = parser->program;
	bool have_processors = false, have_memory = false, have_chip = false;
	bool have_sections = false, have_first = false, taken;
	sprint_keys_t sprint_given = { false, false };
	bool io_given = false;
	uint32_t chips, section_processors, kind;
	cm2_status_t status;
	bool part_given[CM2_ARRAY_PART_COUNT] = { false };
	cm2_error_t parts_error;
	cm2_quoted_t quoted;
	uint64_t value;

	program->sections = 1;
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++)
		program->parts[p] = testprog_part_fallback((cm2_array_part_t)p);
	if (parser->token_count % 2 != 1)
		return (fail(parser, "machine takes key and value pairs"));
	for (size_t t = 1; t < parser->token_count; t += 2) {
		token_t key = parser->tokens[t];
		token_t word = parser->tokens[t + 1];
		cm2_array_part_t part = find_part_key(key);
		uint32_t *number, state;
		bool *have;

		status = parse_sprint_key(parser, key, word, &sprint_given,
		    &taken);
		if (status != CM2_OK)
			return (status);
		if (taken)
			continue;
		status = parse_io_key(parser, key, word, &io_given, &taken);
		if (status != CM2_OK)
			return (status);
		if (taken)
			continue;
		if (part != CM2_ARRAY_PART_COUNT) {
			if (part_given[part])
				return (fail(parser, "%s given twice",
				    cm2_array_part_name(part)));
			if (!syntax_lookup(&syntax_part_states, word.text,
			    word.length, &state))
				return (fail(parser, "%s takes absent, "
				    "unmodeled or modeled, not %s",
				    cm2_array_part_name(part), cm2_quote(&quoted,
				    word.text, word.length)));
			program->parts[part] = (cm2_array_part_state_t)state;
			part_given[part] = true;
			continue;
		}
		if (token_is(key, "chip")) {
			if (have_chip)
				return (fail(parser, "chip given twice"));
			if (!syntax_lookup(&syntax_chip_kinds, word.text,
			    word.length, &kind))
				return (fail(parser, "unknown chip kind %s",
				    cm2_quote(&quoted, word.text,
				    word.length)));
			program->chip = (cm2_chip_kind_t)kind;
			have_chip = true;
			continue;
		}
		if (token_is(key, "processors")) {
			number = &program->processors;
			have = &have_processors;
		} else if (token_is(key, "memory-bits")) {
			number = &program->memory_bits;
			have = &have_memory;
		} else if (token_is(key, "sections")) {
			number = &program->sections;
			have = &have_sections;
		} else if (token_is(key, "first-chip")) {
			number = &program->first_chip;
			have = &have_first;
		} else {
			return (fail(parser, "unknown machine key %s",
			    cm2_quote(&quoted, key.text, key.length)));
		}
		if (*have)
			return (fail(parser, "%s given twice",
			    cm2_quote(&quoted, key.text, key.length)));
		if (!parse_number(word, &value) || value > UINT32_MAX)
			return (fail(parser, "%s is not a number",
			    cm2_quote(&quoted, word.text, word.length)));
		*number = (uint32_t)value;
		*have = true;
	}
	if (!have_processors || !have_memory || !have_chip)
		return (fail(parser, "machine needs processors, memory-bits "
		    "and chip"));

	if (program->processors < CM2_ARRAY_MIN_PROCESSORS ||
	    program->processors > CM2_ARRAY_MAX_PROCESSORS ||
	    program->processors % 32 != 0)
		return (fail(parser, "processors is a multiple of 32 from 32 "
		    "to 65536"));
	if (program->memory_bits < CM2_ARRAY_MIN_MEMORY_BITS ||
	    program->memory_bits > CM2_ARRAY_MAX_MEMORY_BITS ||
	    (program->memory_bits & (program->memory_bits - 1)) != 0)
		return (fail(parser, "memory-bits is a power of two from 64 "
		    "to 1048576"));
	if (program->sections < 1 ||
	    program->sections > CM2_ARRAY_MAX_SECTIONS ||
	    program->processors % program->sections != 0)
		return (fail(parser, "sections divides the processors into 1 "
		    "to 4 equal sections"));
	section_processors = program->processors / program->sections;
	if (section_processors % 32 != 0 ||
	    section_processors > CM2_ARRAY_MAX_SECTION_PROCESSORS ||
	    (program->sections > 1 &&
	    section_processors % ARRAY_BLOCK_PROCESSORS != 0))
		return (fail(parser, "a section holds whole nodes, at most "
		    "16384 processors, and whole 1024-processor blocks when "
		    "there are two or more"));
	chips = program->processors / 16;
	if (program->first_chip % 32 != 0 ||
	    program->first_chip > CM2_ARRAY_PHYSICAL_CHIPS - chips)
		return (fail(parser, "first-chip is a multiple of 32 from 0 "
		    "to 4096 minus the chip count"));
	if (testprog_check_part_states(program->parts, &parts_error) !=
	    CM2_OK)
		return (fail(parser, "%s", parts_error.message));
	status = check_sprint_keys(parser, &sprint_given);
	if (status != CM2_OK)
		return (status);
	status = check_io_key(parser);
	if (status != CM2_OK)
		return (status);
	parser->have_machine = true;
	return (CM2_OK);
}

/*
 * A bundle statement from tokens[first]: its records, issued count times
 * as a period of one bundle.
 */
static cm2_status_t
parse_bundle(parser_t *parser, size_t first, uint32_t count)
{
	cm2_testprog_t *program = parser->program;
	testprog_statement_t statement;
	cm2_bundle_t records;
	cm2_status_t status;

	status = parse_bundle_records(parser, first, &records);
	if (status != CM2_OK)
		return (status);
	if (count > CM2_TESTPROG_MAX_BUNDLES - program->bundles)
		return (fail(parser, "the program issues more than 2^26 "
		    "bundles"));

	bzero(&statement, sizeof(statement));
	statement.kind = TESTPROG_BUNDLE;
	statement.line = parser->line_number;
	statement.u.bundle.first = program->record_count;
	statement.u.bundle.period = 1;
	statement.u.bundle.count = count;
	status = add_records(parser, &records);
	if (status != CM2_OK)
		return (status);
	status = add_statement(parser, &statement);
	if (status != CM2_OK)
		return (status);
	program->bundles += count;
	return (CM2_OK);
}

/*
 * The records of a bundle line from tokens[first]: the opcode name, then
 * name[.s]=value tokens, each a name syntax_line_fields() gives the
 * opcode name, and clocked=, the mask of the sections the bundle clocks,
 * every section when the line does not name it. A name sets its field in
 * every clocked section's record; with a section suffix, given after it,
 * in that section's record only, which must be clocked. Fields not named
 * keep what the opcode name gives them, 0 but for the RUG bits a rug-*
 * name sets; the records of the sections outside the mask stay zero.
 */
static cm2_status_t
parse_bundle_records(parser_t *parser, size_t first, cm2_bundle_t *bundle)
{
	syntax_field_t fields[SYNTAX_LINE_FIELDS_MAX];
	names_seen_t seen = { .count = 0 };
	size_t field_count;
	cm2_status_t status;
	uint32_t sprint_op;
	syntax_op_t op;

	status = find_op(parser, parser->tokens[first], &op);
	if (status != CM2_OK)
		return (status);
	status = parse_line_sprint_op(parser, first, op, &sprint_op);
	if (status != CM2_OK)
		return (status);
	field_count = syntax_line_fields(op, sprint_op, fields);

	bzero(bundle, sizeof(*bundle));
	status = parse_clocked(parser, first, &bundle->clocked);
	if (status != CM2_OK)
		return (status);
	/* A program knows no partition: its sections run as one group. */
	cm2_bundle_set_one_group(bundle);
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked)
		syntax_line_start(op, &bundle->section[s]);

	for (size_t t = first + 1; t < parser->token_count; t++) {
		assignment_token_t assignment;
		const syntax_field_t *field;
		uint32_t value, s_first, s_end;

		status = parse_assignment(parser, parser->tokens[t], true,
		    &assignment);
		if (status != CM2_OK)
			return (status);
		if (token_is(assignment.name, SYNTAX_CLOCKED_KEY))
			continue;
		status = check_name_order(parser, &seen, &assignment,
		    name_shared(fields, field_count, assignment.name));
		if (status != CM2_OK)
			return (status);
		status = resolve_assignment(parser, op, fields, field_count,
		    &assignment, &field, &value);
		if (status != CM2_OK)
			return (status);
		status = assignment_sections(parser, &assignment,
		    bundle->clocked, &s_first, &s_end);
		if (status != CM2_OK)
			return (status);
		for (uint32_t s = s_first; s < s_end; s++) {
			if ((bundle->clocked >> s & 1) == 0)
				continue;
			status = store_value(parser, field,
			    &bundle->section[s], value);
			if (status != CM2_OK)
				return (status);
		}
	}
	return (CM2_OK);
}

/*
 * The SPRINT operation whose INSTR names a bundle line of op takes, from
 * the tokens after tokens[first]: the value of its sprint-op= without a
 * section suffix, or 0, whose layout names nothing, when the line gives
 * none. A value the field does not take leaves 0 here and is refused
 * when the line's names are resolved.
 */
static cm2_status_t
parse_line_sprint_op(parser_t *parser, size_t first, syntax_op_t op,
    uint32_t *sprint_op)
{
	syntax_field_t sprint_field;
	cm2_status_t status;
	uint32_t value;

	syntax_sprint_op_field(op, &sprint_field);
	*sprint_op = 0;
	for (size_t t = first + 1; t < parser->token_count; t++) {
		assignment_token_t assignment;

		status = parse_assignment(parser, parser->tokens[t], true,
		    &assignment);
		if (status != CM2_OK)
			return (status);
		if (assignment.section < 0 &&
		    token_is(assignment.name, sprint_field.name) &&
		    field_value(&sprint_field, assignment.value, &value))
			*sprint_op = value;
	}
	return (CM2_OK);
}

/*
 * A bundle line's clocked= from the tokens after tokens[first]: at most
 * once, without a section suffix, nonzero and naming sections of the
 * machine only; every section when the line does not name it. It is read
 * before the other names, which set only the clocked sections' records.
 */
static cm2_status_t
parse_clocked(parser_t *parser, size_t first, uint8_t *clocked)
{
	uint32_t sections = parser->program->sections;
	uint64_t every = (UINT64_C(1) << sections) - 1, value;
	bool named = false;
	cm2_status_t status;

	*clocked = (uint8_t)every;
	for (size_t t = first + 1; t < parser->token_count; t++) {
		assignment_token_t assignment;

		status = parse_assignment(parser, parser->tokens[t], true,
		    &assignment);
		if (status != CM2_OK)
			return (status);
		if (!token_is(assignment.name, SYNTAX_CLOCKED_KEY))
			continue;
		if (assignment.section >= 0)
			return (fail(parser, SYNTAX_CLOCKED_KEY " takes no "
			    "section suffix"));
		if (named)
			return (fail(parser, SYNTAX_CLOCKED_KEY " given "
			    "twice"));
		if (!parse_number(assignment.value, &value) || value == 0 ||
		    value > every)
			return (fail(parser, SYNTAX_CLOCKED_KEY " is a mask of "
			    "1 to all of the machine's %u sections, from 1 to "
			    "%" PRIu64, sections, every));
		*clocked = (uint8_t)value;
		named = true;
	}
	return (CM2_OK);
}

/* The opcode name that starts a bundle line. */
static cm2_status_t
find_op(parser_t *parser, token_t token, syntax_op_t *op)
{
	cm2_quoted_t quoted;

	if (op_named(token, op))
		return (CM2_OK);
	return (fail(parser, "unknown statement or opcode %s",
	    cm2_quote(&quoted, token.text, token.length)));
}

/* Whether a token is an opcode name, and which. */
static bool
op_named(token_t token, syntax_op_t *op)
{
	for (int o = 0; o < SYNTAX_OP_COUNT; o++) {
		if (token_is(token, syntax_ops[o].name)) {
			*op = (syntax_op_t)o;
			return (true);
		}
	}
	return (false);
}

/* Whether two or more of a line's fields have the name (enc does). */
static bool
name_shared(const syntax_field_t *fields, size_t count, token_t name)
{
	size_t named = 0;

	for (size_t f = 0; f < count; f++)
		named += token_is(name, fields[f].name);
	return (named > 1);
}

/*
 * Each name once per section, and a suffixed name after the same name
 * without a suffix, never before it. A name several fields share may
 * repeat, since each value then names its own field.
 */
static cm2_status_t
check_name_order(parser_t *parser, names_seen_t *seen,
    const assignment_token_t *assignment, bool shared)
{
	cm2_quoted_t quoted;

	if (shared)
		return (CM2_OK);
	for (size_t i = 0; i < seen->count; i++) {
		const name_seen_t *earlier = &seen->seen[i];

		if (earlier->name.length != assignment->name.length ||
		    memcmp(earlier->name.text, assignment->name.text,
		    assignment->name.length) != 0)
			continue;
		(void)cm2_quote(&quoted, assignment->name.text,
		    assignment->name.length);
		if (earlier->section == assignment->section)
			return (fail(parser, "%s given twice", quoted.text));
		if (assignment->section < 0)
			return (fail(parser, "%s without a section suffix "
			    "follows the same name with one", quoted.text));
	}
	seen->seen[seen->count].name = assignment->name;
	seen->seen[seen->count].section = assignment->section;
	seen->count++;
	return (CM2_OK);
}

/*
 * The field a name sets, and its value. When several fields share the
 * name, the value decides: a code belongs to one of them.
 */
static cm2_status_t
resolve_assignment(parser_t *parser, syntax_op_t op,
    const syntax_field_t *fields, size_t count,
    const assignment_token_t *assignment, const syntax_field_t **fieldp,
    uint32_t *value)
{
	const syntax_field_t *named = NULL;
	cm2_quoted_t quoted_name, quoted_value;

	for (size_t f = 0; f < count; f++) {
		if (!token_is(assignment->name, fields[f].name))
			continue;
		named = &fields[f];
		if (field_value(named, assignment->value, value)) {
			*fieldp = named;
			return (CM2_OK);
		}
	}
	(void)cm2_quote(&quoted_name, assignment->name.text,
	    assignment->name.length);
	(void)cm2_quote(&quoted_value, assignment->value.text,
	    assignment->value.length);
	if (named == NULL)
		return (fail(parser, "%s takes no field %s",
		    syntax_ops[op].name, quoted_name.text));
	if (named->values == SYNTAX_VALUES_CODES)
		return (fail(parser, "unknown %s code %s", named->name,
		    quoted_value.text));
	return (fail(parser, "%s: %s is not a number of %u bits%s",
	    quoted_name.text, quoted_value.text, named->width,
	    named->values != SYNTAX_VALUES_NUMBER ? " or a name" : ""));
}

/* A value of a field: one of its names or, but for codes, a number. */
static bool
field_value(const syntax_field_t *field, token_t text, uint32_t *value)
{
	uint64_t number;

	if (syntax_field_value_lookup(field, text.text, text.length, value))
		return (true);
	if (field->values == SYNTAX_VALUES_CODES ||
	    !parse_number(text, &number) || number >> field->width != 0)
		return (false);
	*value = (uint32_t)number;
	return (true);
}

/*
 * The sections an assignment's suffix names: one, which the bundle must
 * clock, or every section.
 */
static cm2_status_t
assignment_sections(parser_t *parser, const assignment_token_t *assignment,
    uint8_t clocked, uint32_t *first, uint32_t *end)
{
	uint32_t sections = parser->program->sections;

	if (assignment->section >= (int)sections)
		return (fail(parser, "section %d is beyond the machine's %u "
		    "sections", assignment->section, sections));
	if (assignment->section >= 0 &&
	    (clocked >> assignment->section & 1) == 0)
		return (fail(parser, "section %d is outside the bundle's "
		    SYNTAX_CLOCKED_KEY " mask %u", assignment->section,
		    clocked));
	if (assignment->section < 0) {
		*first = 0;
		*end = sections;
		return (CM2_OK);
	}
	*first = (uint32_t)assignment->section;
	*end = *first + 1;
	return (CM2_OK);
}

/*
 * Store a checked value in one section's record. A coded field takes one
 * code per record.
 */
static cm2_status_t
store_value(parser_t *parser, const syntax_field_t *field,
    cm2_section_record_t *record, uint32_t value)
{
	if (field->values == SYNTAX_VALUES_CODES &&
	    syntax_field_get(field, record) != 0)
		return (fail(parser, "two %s codes in one record",
		    bundle_fields[field->bundle].name));
	syntax_field_set(field, record, value);
	return (CM2_OK);
}

/*
 * init inference NAME cycle=N: an entry of the inference record, which a
 * trace restores as it restores the state. N is below 2^63, the bound of
 * the cycle count.
 */
static cm2_status_t
parse_init_inference(parser_t *parser)
{
	testprog_statement_t statement;
	assignment_token_t assignment;
	cm2_quoted_t quoted;
	cm2_status_t status;
	uint64_t cycle;

	if (parser->token_count != 4)
		return (fail(parser, "init inference takes a name and "
		    SYNTAX_INFERENCE_CYCLE_KEY "="));
	bzero(&statement, sizeof(statement));
	statement.line = parser->line_number;
	statement.kind = TESTPROG_INIT_INFERENCE;
	statement.u.restored.inference = cm2_inference_by_name(
	    parser->tokens[2].text, parser->tokens[2].length);
	if (statement.u.restored.inference == CM2_INFERENCE_NONE)
		return (fail(parser, "unknown inference %s", cm2_quote(&quoted,
		    parser->tokens[2].text, parser->tokens[2].length)));
	status = parse_assignment(parser, parser->tokens[3], false,
	    &assignment);
	if (status != CM2_OK)
		return (status);
	if (!token_is(assignment.name, SYNTAX_INFERENCE_CYCLE_KEY))
		return (fail(parser, "init inference takes "
		    SYNTAX_INFERENCE_CYCLE_KEY "=, not %s", cm2_quote(&quoted,
		    assignment.name.text, assignment.name.length)));
	if (!parse_number(assignment.value, &cycle) ||
	    cycle >= CM2_ARRAY_CYCLE_LIMIT)
		return (fail(parser, "init inference: %s is not a cycle below "
		    "2^63", cm2_quote(&quoted, assignment.value.text,
		    assignment.value.length)));
	statement.u.restored.cycle = cycle;
	return (add_statement(parser, &statement));
}

/*
 * init written all: every written bit of every section set, those of
 * every memory row included, so that no item a step reads counts as
 * unwritten. The runner expands it into one restore per written bit.
 */
static cm2_status_t
parse_init_written_all(parser_t *parser)
{
	testprog_statement_t statement;

	if (parser->token_count != 3)
		return (fail(parser, "init written all takes nothing after "
		    "all"));
	bzero(&statement, sizeof(statement));
	statement.line = parser->line_number;
	statement.kind = TESTPROG_INIT_WRITTEN_ALL;
	return (add_statement(parser, &statement));
}

/*
 * expect stop REASON [inference NAME]: the stop's reason and, for
 * strict-inference, which inference the stop names.
 */
static cm2_status_t
parse_expect_stop(parser_t *parser, testprog_statement_t *statement)
{
	cm2_quoted_t quoted;
	token_t name;

	if (parser->token_count != 3 && parser->token_count != 5)
		return (fail(parser, "expect stop takes a reason, and after "
		    "strict-inference may take inference NAME"));
	statement->kind = TESTPROG_EXPECT_STOP;
	statement->u.stop.reason = ARRAY_STOP_NONE;
	statement->u.stop.inference = CM2_INFERENCE_NONE;
	for (int r = ARRAY_STOP_NONE + 1; r < ARRAY_STOP_REASON_COUNT; r++) {
		if (token_is(parser->tokens[2], array_stop_reasons[r].name))
			statement->u.stop.reason = (array_stop_reason_t)r;
	}
	if (statement->u.stop.reason == ARRAY_STOP_NONE)
		return (fail(parser, "unknown stop reason %s",
		    cm2_quote(&quoted, parser->tokens[2].text,
		    parser->tokens[2].length)));
	if (parser->token_count == 3)
		return (CM2_OK);

	if (statement->u.stop.reason != ARRAY_STOP_STRICT_INFERENCE ||
	    !token_is(parser->tokens[3], "inference"))
		return (fail(parser, "expect stop names an inference only "
		    "after strict-inference, as inference NAME"));
	name = parser->tokens[4];
	statement->u.stop.inference = cm2_inference_by_name(name.text,
	    name.length);
	if (statement->u.stop.inference == CM2_INFERENCE_NONE)
		return (fail(parser, "unknown inference %s",
		    cm2_quote(&quoted, name.text, name.length)));
	return (CM2_OK);
}

/*
 * expect inferences none | NAME ...: the record holds exactly the named
 * inferences, each named once, and no other.
 */
static cm2_status_t
parse_expect_inference_set(parser_t *parser, testprog_statement_t *statement)
{
	cm2_quoted_t quoted;

	statement->kind = TESTPROG_EXPECT_INFERENCE_SET;
	bzero(&statement->u.inference_set, sizeof(statement->u.inference_set));
	if (parser->token_count < 3)
		return (fail(parser, "expect inferences takes none or the "
		    "names of the inferences recorded"));
	if (token_is(parser->tokens[2], "none")) {
		if (parser->token_count != 3)
			return (fail(parser, "expect inferences none takes "
			    "nothing after none"));
		return (CM2_OK);
	}
	for (size_t t = 2; t < parser->token_count; t++) {
		token_t name = parser->tokens[t];
		cm2_inference_t inference = cm2_inference_by_name(name.text,
		    name.length);

		if (inference == CM2_INFERENCE_NONE)
			return (fail(parser, "unknown inference %s",
			    cm2_quote(&quoted, name.text, name.length)));
		if (statement->u.inference_set.member[inference])
			return (fail(parser, "inference %s named twice",
			    cm2_quote(&quoted, name.text, name.length)));
		statement->u.inference_set.member[inference] = true;
	}
	return (CM2_OK);
}

/*
 * The expectations: a target read through the view, what a RUG read would
 * return, the sense outputs, the stop, and the inference record.
 */
static cm2_status_t
parse_expect(parser_t *parser)
{
	testprog_statement_t statement;
	cm2_quoted_t quoted;
	cm2_status_t status;
	token_t what;

	if (parser->token_count < 2)
		return (fail(parser, "expect what?"));
	bzero(&statement, sizeof(statement));
	statement.line = parser->line_number;
	what = parser->tokens[1];

	if (token_is(what, "stop")) {
		status = parse_expect_stop(parser, &statement);
		if (status != CM2_OK)
			return (status);
		parser->after_stop = true;
		return (add_statement(parser, &statement));
	}
	if (token_is(what, "inference")) {
		if (parser->token_count != 3)
			return (fail(parser, "expect inference takes a name"));
		statement.u.inference = cm2_inference_by_name(
		    parser->tokens[2].text, parser->tokens[2].length);
		if (statement.u.inference == CM2_INFERENCE_NONE)
			return (fail(parser, "unknown inference %s",
			    cm2_quote(&quoted, parser->tokens[2].text,
			    parser->tokens[2].length)));
		statement.kind = TESTPROG_EXPECT_INFERENCE;
		return (add_statement(parser, &statement));
	}
	if (token_is(what, "inferences")) {
		status = parse_expect_inference_set(parser, &statement);
		if (status != CM2_OK)
			return (status);
		return (add_statement(parser, &statement));
	}
	if (token_is(what, "rug")) {
		status = parse_expect_rug(parser, &statement);
		if (status != CM2_OK)
			return (status);
		return (add_statement(parser, &statement));
	}
	if (token_is(what, "sense")) {
		status = parse_expect_sense(parser, &statement);
		if (status != CM2_OK)
			return (status);
		return (add_statement(parser, &statement));
	}
	if (token_is(what, cm2_array_part_name(CM2_ARRAY_PART_SPRINT)))
		return (parse_sprint_target(parser, true));
	return (parse_target(parser, true, 1));
}

/* expect rug chip= reg= value=: every key required. */
static cm2_status_t
parse_expect_rug(parser_t *parser, testprog_statement_t *statement)
{
	target_keys_t keys;
	cm2_status_t status;
	uint64_t value;
	bool found;

	statement->kind = TESTPROG_EXPECT_RUG;
	status = collect_keys(parser, 2, &keys);
	if (status != CM2_OK)
		return (status);
	status = take_chip(parser, &keys, &statement->u.rug.chip);
	if (status != CM2_OK)
		return (status);
	status = take_register(parser, &keys, &statement->u.rug.reg);
	if (status != CM2_OK)
		return (status);
	status = take_key(parser, &keys, SYNTAX_VALUE_KEY, 16, NULL, true,
	    &found, &value);
	if (status != CM2_OK)
		return (status);
	statement->u.rug.value = (uint16_t)value;
	return (check_keys_used(parser, &keys));
}

/*
 * expect sense section= and at least one output: global=, error= and
 * halt= hold one bit per sense line of the section, read= the 16-bit
 * word. section= may be left out only when the machine has one section.
 */
static cm2_status_t
parse_expect_sense(parser_t *parser, testprog_statement_t *statement)
{
	unsigned int line_width = section_lines(parser->program);
	bool any = false;
	target_keys_t keys;
	cm2_status_t status;
	uint32_t s_end;

	statement->kind = TESTPROG_EXPECT_SENSE;
	status = collect_keys(parser, 2, &keys);
	if (status != CM2_OK)
		return (status);
	status = take_sections(parser, &keys, parser->program->sections > 1,
	    &statement->u.sense.section, &s_end);
	if (status != CM2_OK)
		return (status);
	for (int o = 0; o < TESTPROG_SENSE_OUTPUTS; o++) {
		unsigned int width = o == CM2_ARRAY_OUTPUT_READ_DATA ? 16 :
		    line_width;
		uint64_t value = 0;

		status = take_key(parser, &keys, syntax_output_names[o], width,
		    NULL, false, &statement->u.sense.given[o], &value);
		if (status != CM2_OK)
			return (status);
		statement->u.sense.value[o] = (uint16_t)value;
		any = any || statement->u.sense.given[o];
	}
	status = check_keys_used(parser, &keys);
	if (status != CM2_OK)
		return (status);
	if (!any)
		return (fail(parser, "expect sense names no output; it takes "
		    "global=, read=, error= or halt="));
	return (CM2_OK);
}

/* The number of sense lines of each of the program's sections. */
static unsigned int
section_lines(const cm2_testprog_t *program)
{
	return (array_section_lines(program->processors / 16 /
	    program->sections));
}

/*
 * The targets init restores and expect reads, by the item table's kind
 * names: memory, plane, chip, machine (the section-wide elements),
 * written, pipeline and counter. An init line becomes a list of restores,
 * an expect line a list of comparisons, each under a mask so that an
 * expectation can check some fields of a packed pipeline entry.
 */
static cm2_status_t
parse_target(parser_t *parser, bool expect, size_t first)
{
	cm2_testprog_t *program = parser->program;
	testprog_statement_t statement;
	cm2_array_item_kind_t kind = CM2_ARRAY_ITEM_KIND_COUNT;
	cm2_array_item_kind_t written_kind = CM2_ARRAY_ITEM_KIND_COUNT;
	uint32_t named_field = UINT32_MAX;
	target_keys_t keys;
	cm2_quoted_t quoted;
	cm2_status_t status;
	size_t keys_from;
	token_t target;

	if (parser->token_count <= first)
		return (fail(parser, "%s what?", expect ? "expect" : "init"));
	target = parser->tokens[first];
	for (int k = 0; k < CM2_ARRAY_ITEM_KIND_COUNT; k++) {
		if (token_is(target,
		    cm2_array_item_kind_name((cm2_array_item_kind_t)k)))
			kind = (cm2_array_item_kind_t)k;
	}
	if (kind == CM2_ARRAY_ITEM_KIND_COUNT)
		return (fail(parser, "unknown target %s", cm2_quote(&quoted,
		    target.text, target.length)));
	keys_from = first + 1;

	/* plane NAME, and written KIND [NAME]. */
	if (kind == CM2_ARRAY_ITEM_WRITTEN) {
		token_t written_target;

		if (parser->token_count <= keys_from)
			return (fail(parser, "written what?"));
		written_target = parser->tokens[keys_from++];
		for (int k = 0; k < CM2_ARRAY_ITEM_KIND_COUNT; k++) {
			if (token_is(written_target, cm2_array_item_kind_name(
			    (cm2_array_item_kind_t)k)))
				written_kind = (cm2_array_item_kind_t)k;
		}
		if (written_kind == CM2_ARRAY_ITEM_MEMORY) {
			named_field = CM2_ARRAY_WRITTEN_MEMORY;
		} else if (written_kind == CM2_ARRAY_ITEM_PLANE ||
		    written_kind == CM2_ARRAY_ITEM_CHIP ||
		    written_kind == CM2_ARRAY_ITEM_SECTION) {
			token_t name;

			if (parser->token_count <= keys_from)
				return (fail(parser, "written %s what?",
				    cm2_array_item_kind_name(written_kind)));
			name = parser->tokens[keys_from++];
			if (!array_field_find(CM2_ARRAY_ITEM_WRITTEN, name.text,
			    name.length, &named_field) ||
			    array_written_kind(
			    (cm2_array_written_t)named_field) != written_kind)
				return (fail(parser, "%s has no written item "
				    "%s", cm2_array_item_kind_name(
				    written_kind), cm2_quote(&quoted,
				    name.text, name.length)));
		} else {
			return (fail(parser, "written covers memory, plane, "
			    "chip and machine items"));
		}
	} else if (kind == CM2_ARRAY_ITEM_PLANE) {
		token_t name;

		if (parser->token_count <= keys_from)
			return (fail(parser, "plane what?"));
		name = parser->tokens[keys_from++];
		if (!array_field_find(CM2_ARRAY_ITEM_PLANE, name.text,
		    name.length, &named_field))
			return (fail(parser, "unknown plane %s",
			    cm2_quote(&quoted, name.text, name.length)));
	}

	status = collect_keys(parser, keys_from, &keys);
	if (status != CM2_OK)
		return (status);

	bzero(&statement, sizeof(statement));
	statement.kind = expect ? TESTPROG_EXPECT_ITEM : TESTPROG_INIT;
	statement.line = parser->line_number;
	statement.u.assignments.first = program->assignment_count;

	switch (kind) {
	case CM2_ARRAY_ITEM_MEMORY:
		status = target_memory(parser, &keys, expect);
		break;
	case CM2_ARRAY_ITEM_PLANE:
		status = target_plane(parser, &keys, named_field);
		break;
	case CM2_ARRAY_ITEM_CHIP:
	case CM2_ARRAY_ITEM_SECTION:
	case CM2_ARRAY_ITEM_COUNTER:
		status = target_fields(parser, &keys, kind, expect);
		break;
	case CM2_ARRAY_ITEM_WRITTEN:
		status = target_written(parser, &keys, named_field);
		break;
	case CM2_ARRAY_ITEM_PIPELINE:
		status = target_pipeline(parser, &keys, expect);
		break;
	case CM2_ARRAY_ITEM_KIND_COUNT:
		status = fail(parser, "unknown target");
		break;
	}
	if (status != CM2_OK)
		return (status);
	statement.u.assignments.count = program->assignment_count -
	    statement.u.assignments.first;
	return (add_statement(parser, &statement));
}

/*
 * init|expect sprint PATH KEY= [index=] value= (design-sprint-fpu.md
 * 7.5): one element of SPRINT's state by its schema path, KEY the root
 * element's index key the path's shape gives (section, block or node),
 * index= the index in the path's one array of several elements, if it
 * has one, and value= within the field's width. The shape holds the
 * machine's elements in use, so a path through an FPU model the machine
 * lacks is refused here; the model's owner of one element takes index 0.
 * The init lines, which parse_line() takes only before every other
 * init, bundle and expect line, make no statement of their own: the
 * runner applies the program's first sprint_init_count assignments
 * together, on the part at power-up, when it creates the part, before
 * the array.
 */
static cm2_status_t
parse_sprint_target(parser_t *parser, bool expect)
{
	cm2_testprog_t *program = parser->program;
	testprog_statement_t statement;
	sprint_assignment_t assignment;
	sprint_path_shape_t shape;
	cm2_error_t shape_error;
	bool index_taken = false;
	target_keys_t keys;
	cm2_status_t status;
	uint64_t value;
	token_t path;
	bool found;

	if (program->parts[CM2_ARRAY_PART_SPRINT] != CM2_ARRAY_PART_MODELED)
		return (fail(parser, "the machine line names no sprint"));
	if (parser->token_count < 3)
		return (fail(parser, "%s sprint takes a field path",
		    expect ? "expect" : "init"));
	path = parser->tokens[2];
	if (sprint_path_shape(path.text, path.length, program->processors,
	    program->sections, program->fpu, &shape, &shape_error) != CM2_OK)
		return (fail(parser, "%s", shape_error.message));
	status = collect_keys(parser, 3, &keys);
	if (status != CM2_OK)
		return (status);

	bzero(&assignment, sizeof(assignment));
	bcopy(path.text, assignment.path, path.length);
	status = take_key(parser, &keys, shape.root_key, 32, NULL, true,
	    &found, &value);
	if (status != CM2_OK)
		return (status);
	if (value >= shape.root_count)
		return (fail(parser, "%s %llu is beyond the machine's %u",
		    shape.root_key, (unsigned long long)value,
		    shape.root_count));
	assignment.indices[0] = (uint32_t)value;
	for (uint32_t a = 0; a < shape.arrays; a++) {
		value = 0;
		if (shape.count[a] > 1) {
			if (index_taken)
				return (fail(parser, "the path passes two "
				    "arrays of several elements; "
				    SYNTAX_SPRINT_INDEX_KEY "= gives one "
				    "index"));
			status = take_key(parser, &keys,
			    SYNTAX_SPRINT_INDEX_KEY, 32, NULL, true, &found,
			    &value);
			if (status != CM2_OK)
				return (status);
			if (value >= shape.count[a])
				return (fail(parser, SYNTAX_SPRINT_INDEX_KEY
				    " %llu is beyond the array's %u elements",
				    (unsigned long long)value,
				    shape.count[a]));
			index_taken = true;
		}
		assignment.indices[1 + a] = (uint32_t)value;
	}
	status = take_key(parser, &keys, SYNTAX_VALUE_KEY, shape.width, NULL,
	    true, &found, &assignment.value);
	if (status != CM2_OK)
		return (status);
	status = check_keys_used(parser, &keys);
	if (status != CM2_OK)
		return (status);

	status = add_sprint_assignment(parser, &assignment);
	if (status != CM2_OK)
		return (status);
	if (!expect) {
		if (program->sprint_init_count == 0)
			program->sprint_init_line = parser->line_number;
		program->sprint_init_count++;
		return (CM2_OK);
	}
	bzero(&statement, sizeof(statement));
	statement.kind = TESTPROG_EXPECT_SPRINT;
	statement.line = parser->line_number;
	statement.u.sprint = program->sprint_assignment_count - 1;
	return (add_statement(parser, &statement));
}

/* The key=value tokens of a line from tokens[from], each key once. */
static cm2_status_t
collect_keys(parser_t *parser, size_t from, target_keys_t *keys)
{
	cm2_quoted_t quoted;
	cm2_status_t status;

	keys->count = 0;
	for (size_t t = from; t < parser->token_count; t++) {
		target_key_t *key = &keys->key[keys->count];

		status = parse_assignment(parser, parser->tokens[t], false,
		    &key->assignment);
		if (status != CM2_OK)
			return (status);
		for (size_t i = 0; i < keys->count; i++) {
			const token_t *earlier = &keys->key[i].assignment.name;
			const token_t *name = &key->assignment.name;

			if (earlier->length == name->length &&
			    memcmp(earlier->text, name->text,
			    name->length) == 0)
				return (fail(parser, "%s given twice",
				    cm2_quote(&quoted, name->text,
				    name->length)));
		}
		key->used = false;
		keys->count++;
	}
	return (CM2_OK);
}

/*
 * Take a key's value, checked against width and the symbols; *found says
 * whether the line gives the key. A required key that is missing fails.
 */
static cm2_status_t
take_key(parser_t *parser, target_keys_t *keys, const char *name,
    unsigned int width, const syntax_symbols_t *symbols, bool required,
    bool *found, uint64_t *value)
{
	*found = false;
	for (size_t i = 0; i < keys->count; i++) {
		target_key_t *key = &keys->key[i];

		if (!token_is(key->assignment.name, name))
			continue;
		key->used = true;
		*found = true;
		return (parse_field_value(parser, &key->assignment, width,
		    symbols, value));
	}
	if (required)
		return (fail(parser, "%s= is required here", name));
	return (CM2_OK);
}

/* An index of an element, under its key from the shared table. */
static cm2_status_t
take_index(parser_t *parser, target_keys_t *keys, syntax_index_key_t key,
    bool required, bool *found, uint64_t *value)
{
	return (take_key(parser, keys, syntax_index_keys[key].name, 32, NULL,
	    required, found, value));
}

/* A field of an element, under its name and width in the item table. */
static cm2_status_t
take_field(parser_t *parser, target_keys_t *keys,
    cm2_array_item_kind_t kind, uint32_t field, bool required, bool *found,
    uint64_t *value)
{
	const cm2_array_field_info_t *info = cm2_array_field_info(kind, field);

	return (take_key(parser, keys, info->name, info->width,
	    syntax_item_symbols(kind, field), required, found, value));
}

/* Every key of the line must have been taken by its target. */
static cm2_status_t
check_keys_used(parser_t *parser, const target_keys_t *keys)
{
	cm2_quoted_t quoted;

	for (size_t i = 0; i < keys->count; i++) {
		const token_t *name = &keys->key[i].assignment.name;

		if (!keys->key[i].used)
			return (fail(parser, "this target takes no key %s",
			    cm2_quote(&quoted, name->text, name->length)));
	}
	return (CM2_OK);
}

/* A chip index, checked against the machine. */
static cm2_status_t
take_chip(parser_t *parser, target_keys_t *keys, uint32_t *chip)
{
	uint64_t value;
	cm2_status_t status;
	bool found;

	status = take_index(parser, keys, SYNTAX_KEY_CHIP, true, &found,
	    &value);
	if (status != CM2_OK)
		return (status);
	if (value >= parser->program->processors / 16)
		return (fail(parser, "chip %llu is beyond the machine's %u "
		    "chips", (unsigned long long)value,
		    parser->program->processors / 16));
	*chip = (uint32_t)value;
	return (CM2_OK);
}

/* reg=, a RUG register by name or by a number below 32; required. */
static cm2_status_t
take_register(parser_t *parser, target_keys_t *keys, uint8_t *reg)
{
	cm2_status_t status;
	uint64_t value;
	bool found;

	for (size_t i = 0; i < keys->count; i++) {
		target_key_t *key = &keys->key[i];

		if (token_is(key->assignment.name, "reg") &&
		    rug_register_find(key->assignment.value.text,
		    key->assignment.value.length, reg)) {
			key->used = true;
			return (CM2_OK);
		}
	}
	status = take_key(parser, keys, "reg", 5, NULL, true, &found, &value);
	if (status != CM2_OK)
		return (status);
	*reg = (uint8_t)value;
	return (CM2_OK);
}

/*
 * The sections a line applies to: the one section= names, or with none
 * given, every section. A required section= must be given.
 */
static cm2_status_t
take_sections(parser_t *parser, target_keys_t *keys, bool required,
    uint32_t *first, uint32_t *end)
{
	uint64_t value;
	cm2_status_t status;
	bool found;

	status = take_index(parser, keys, SYNTAX_KEY_SECTION, required, &found,
	    &value);
	if (status != CM2_OK)
		return (status);
	if (!found) {
		*first = 0;
		*end = parser->program->sections;
		return (CM2_OK);
	}
	if (value >= parser->program->sections)
		return (fail(parser, "section %llu is beyond the machine's %u "
		    "sections", (unsigned long long)value,
		    parser->program->sections));
	*first = (uint32_t)value;
	*end = *first + 1;
	return (CM2_OK);
}

/*
 * memory chip= row= data= [check=]: an init without check restores the
 * word with its ECC-mode check bits.
 */
static cm2_status_t
target_memory(parser_t *parser, target_keys_t *keys, bool expect)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_MEMORY };
	uint64_t row, data = 0, check = 0;
	bool have_data, have_check, found;
	cm2_status_t status;

	status = take_chip(parser, keys, &item.chip);
	if (status != CM2_OK)
		return (status);
	status = take_index(parser, keys, SYNTAX_KEY_ROW, true, &found, &row);
	if (status != CM2_OK)
		return (status);
	status = take_field(parser, keys, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_DATA, !expect, &have_data, &data);
	if (status != CM2_OK)
		return (status);
	status = take_field(parser, keys, CM2_ARRAY_ITEM_MEMORY,
	    CM2_ARRAY_MEMORY_CHECK, false, &have_check, &check);
	if (status != CM2_OK)
		return (status);
	status = check_keys_used(parser, keys);
	if (status != CM2_OK)
		return (status);
	if (row >= parser->program->memory_bits)
		return (fail(parser, "row %llu is beyond the machine's %u rows",
		    (unsigned long long)row, parser->program->memory_bits));
	if (expect && !have_data && !have_check)
		return (fail(parser, "expect memory needs data= or check="));
	item.row = (uint32_t)row;

	if (have_data) {
		item.field = CM2_ARRAY_MEMORY_DATA;
		status = add_assignment(parser, &item, data, UINT64_MAX);
		if (status != CM2_OK)
			return (status);
	}
	if (expect && !have_check)
		return (CM2_OK);
	if (!have_check)
		check = ecc_check_bits((uint16_t)data);
	item.field = CM2_ARRAY_MEMORY_CHECK;
	return (add_assignment(parser, &item, check, UINT64_MAX));
}

/* plane NAME chip= value=. */
static cm2_status_t
target_plane(parser_t *parser, target_keys_t *keys, uint32_t plane)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_PLANE,
	    .field = plane };
	cm2_status_t status;
	uint64_t value;
	bool found;

	status = take_chip(parser, keys, &item.chip);
	if (status != CM2_OK)
		return (status);
	status = take_key(parser, keys, SYNTAX_VALUE_KEY, 16, NULL, true,
	    &found, &value);
	if (status != CM2_OK)
		return (status);
	status = check_keys_used(parser, keys);
	if (status != CM2_OK)
		return (status);
	return (add_assignment(parser, &item, value, UINT64_MAX));
}

/*
 * chip chip= FIELD=..., machine [section=] FIELD=..., counter FIELD=...:
 * every other key names a field of the kind. An init refuses a read-only
 * field, which restore would refuse, and a cycle count above the largest a
 * program may set.
 */
static cm2_status_t
target_fields(parser_t *parser, target_keys_t *keys,
    cm2_array_item_kind_t kind, bool expect)
{
	cm2_array_item_t item = { .kind = kind };
	uint32_t s_first = 0, s_end = 1;
	cm2_quoted_t quoted;
	cm2_status_t status = CM2_OK;
	bool any = false;

	if (kind == CM2_ARRAY_ITEM_CHIP)
		status = take_chip(parser, keys, &item.chip);
	else if (kind == CM2_ARRAY_ITEM_SECTION)
		status = take_sections(parser, keys, false, &s_first, &s_end);
	if (status != CM2_OK)
		return (status);

	for (size_t i = 0; i < keys->count; i++) {
		target_key_t *key = &keys->key[i];
		const cm2_array_field_info_t *info;
		uint32_t field;
		uint64_t value;

		if (key->used)
			continue;
		if (!array_field_find(kind, key->assignment.name.text,
		    key->assignment.name.length, &field))
			return (fail(parser, "%s has no field %s",
			    cm2_array_item_kind_name(kind), cm2_quote(&quoted,
			    key->assignment.name.text,
			    key->assignment.name.length)));
		info = cm2_array_field_info(kind, field);
		if (!expect && info->read_only)
			return (fail(parser, "%s %s is read-only",
			    cm2_array_item_kind_name(kind), info->name));
		key->used = true;
		status = parse_field_value(parser, &key->assignment,
		    info->width, syntax_item_symbols(kind, field), &value);
		if (status != CM2_OK)
			return (status);
		if (!expect && kind == CM2_ARRAY_ITEM_COUNTER &&
		    field == CM2_ARRAY_COUNTER_CYCLE &&
		    value > MAX_PROGRAM_CYCLE)
			return (fail(parser, "counter cycle 0x%llx: a program "
			    "sets at most 0x%llx, so that its bundles end "
			    "below 2^63", (unsigned long long)value,
			    (unsigned long long)MAX_PROGRAM_CYCLE));
		item.field = field;
		for (uint32_t s = s_first; s < s_end; s++) {
			item.section = s;
			status = add_assignment(parser, &item, value,
			    UINT64_MAX);
			if (status != CM2_OK)
				return (status);
		}
		any = true;
	}
	if (!any)
		return (fail(parser, "%s needs at least one field",
		    cm2_array_item_kind_name(kind)));
	return (CM2_OK);
}

/* written KIND [NAME] [section=] [row=] value=. */
static cm2_status_t
target_written(parser_t *parser, target_keys_t *keys, uint32_t written)
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_WRITTEN,
	    .field = written };
	uint32_t s_first, s_end;
	uint64_t row = 0, value;
	cm2_status_t status;
	bool found;

	status = take_sections(parser, keys, false, &s_first, &s_end);
	if (status != CM2_OK)
		return (status);
	if ((cm2_array_field_info(CM2_ARRAY_ITEM_WRITTEN, written)->uses &
	    CM2_ARRAY_USES_ROW) != 0) {
		status = take_index(parser, keys, SYNTAX_KEY_ROW, true, &found,
		    &row);
		if (status != CM2_OK)
			return (status);
	}
	status = take_key(parser, keys, SYNTAX_VALUE_KEY, 1, NULL, true,
	    &found, &value);
	if (status != CM2_OK)
		return (status);
	status = check_keys_used(parser, keys);
	if (status != CM2_OK)
		return (status);
	if (row >= parser->program->memory_bits)
		return (fail(parser, "row %llu is beyond the machine's %u rows",
		    (unsigned long long)row, parser->program->memory_bits));
	item.row = (uint32_t)row;
	for (uint32_t s = s_first; s < s_end; s++) {
		item.section = s;
		status = add_assignment(parser, &item, value, UINT64_MAX);
		if (status != CM2_OK)
			return (status);
	}
	return (CM2_OK);
}

/*
 * pipeline section= entry= global= error= global-cycle= read= read-data=
 * late-global=, pipeline section= rdata= rdata-undriven=, or pipeline
 * section= clocked=: the keys of syntax_outputs_keys or syntax_rdata_keys,
 * packed as the array packs them, global=, error= and late-global= one
 * bit per sense line of the section, or the section's count of clocked
 * bundles under its name in the item table. An init sets the fields it
 * does not name to 0; an expect compares only the fields it names.
 */
static cm2_status_t
target_pipeline(parser_t *parser, target_keys_t *keys, bool expect)
{
	const char *entry_key = syntax_index_keys[SYNTAX_KEY_ENTRY].name;
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_PIPELINE };
	const syntax_packed_keys_t *table;
	uint32_t s_first, s_end;
	uint64_t entry = 0, packed, mask, count;
	cm2_status_t status;
	bool has_entry, has_count;

	status = take_sections(parser, keys, true, &s_first, &s_end);
	if (status != CM2_OK)
		return (status);
	status = take_key(parser, keys, entry_key, 2, NULL, false,
	    &has_entry, &entry);
	if (status != CM2_OK)
		return (status);
	if (has_entry && entry >= CM2_ARRAY_PIPELINE_RDATA_ENTRY)
		return (fail(parser, "entry is 0, 1 or 2"));
	item.section = s_first;
	if (!has_entry) {
		status = take_field(parser, keys, CM2_ARRAY_ITEM_PIPELINE,
		    CM2_ARRAY_PIPELINE_CLOCKED, false, &has_count, &count);
		if (status != CM2_OK)
			return (status);
		if (has_count) {
			status = check_keys_used(parser, keys);
			if (status != CM2_OK)
				return (status);
			item.field = CM2_ARRAY_PIPELINE_CLOCKED;
			item.entry = CM2_ARRAY_PIPELINE_CLOCKED_ENTRY;
			return (add_assignment(parser, &item, count,
			    UINT64_MAX));
		}
	}
	if (has_entry) {
		item.field = CM2_ARRAY_PIPELINE_OUTPUTS;
		item.entry = (uint32_t)entry;
		table = &syntax_outputs_keys;
	} else {
		item.field = CM2_ARRAY_PIPELINE_RDATA;
		item.entry = CM2_ARRAY_PIPELINE_RDATA_ENTRY;
		table = &syntax_rdata_keys;
	}

	status = take_packed_keys(parser, keys, table, &packed, &mask);
	if (status != CM2_OK)
		return (status);
	status = check_keys_used(parser, keys);
	if (status != CM2_OK)
		return (status);
	if (mask == 0)
		return (fail(parser, "pipeline needs at least one field"));
	return (add_assignment(parser, &item, packed,
	    expect ? mask : UINT64_MAX));
}

/*
 * The fields of a packed element, each checked against its width on the
 * line and packed at its place: *packed holds the values given, 0
 * elsewhere, and *mask the bits of the fields given.
 */
static cm2_status_t
take_packed_keys(parser_t *parser, target_keys_t *keys,
    const syntax_packed_keys_t *table, uint64_t *packed, uint64_t *mask)
{
	unsigned int lines = section_lines(parser->program);
	cm2_status_t status;
	uint64_t value;
	bool found;

	*packed = 0;
	*mask = 0;
	for (size_t k = 0; k < table->count; k++) {
		const syntax_packed_key_t *key = &table->keys[k];
		unsigned int width = key->per_line ? lines : key->width;

		value = 0;
		status = take_key(parser, keys, key->name, width,
		    key->symbols, false, &found, &value);
		if (status != CM2_OK)
			return (status);
		if (!found)
			continue;
		*packed |= value << key->shift;
		*mask |= ((UINT64_C(1) << width) - 1) << key->shift;
	}
	return (CM2_OK);
}

static cm2_status_t
parse_assignment(parser_t *parser, token_t token, bool allow_suffix,
    assignment_token_t *assignment)
{
	const char *equals = memchr(token.text, '=', token.length);
	cm2_quoted_t quoted;
	size_t name_length;

	if (equals == NULL || equals == token.text ||
	    equals == token.text + token.length - 1)
		return (fail(parser, "%s is not name=value",
		    cm2_quote(&quoted, token.text, token.length)));
	name_length = (size_t)(equals - token.text);
	assignment->name.text = token.text;
	assignment->name.length = name_length;
	assignment->value.text = equals + 1;
	assignment->value.length = token.length - name_length - 1;
	assignment->section = -1;
	if (name_length >= 3 && token.text[name_length - 2] == '.') {
		char digit = token.text[name_length - 1];

		if (!allow_suffix)
			return (fail(parser, "%s takes no section suffix here",
			    cm2_quote(&quoted, token.text, name_length)));
		if (digit < '0' || digit > '9')
			return (fail(parser, "%s has a bad section suffix",
			    cm2_quote(&quoted, token.text, name_length)));
		assignment->section = digit - '0';
		assignment->name.length = name_length - 2;
	}
	return (CM2_OK);
}

/* A value: a symbol of the field's table, a decimal or 0x hex number. */
static cm2_status_t
parse_field_value(parser_t *parser, const assignment_token_t *assignment,
    unsigned int width, const syntax_symbols_t *symbols, uint64_t *value)
{
	cm2_quoted_t quoted_name, quoted_value;
	uint32_t symbol_value;

	if (symbols != NULL && syntax_lookup(symbols, assignment->value.text,
	    assignment->value.length, &symbol_value)) {
		*value = symbol_value;
		return (CM2_OK);
	}
	if (!parse_number(assignment->value, value) ||
	    (width < 64 && *value >> width != 0))
		return (fail(parser, "%s: %s is not a number of %u bits%s",
		    cm2_quote(&quoted_name, assignment->name.text,
		    assignment->name.length),
		    cm2_quote(&quoted_value, assignment->value.text,
		    assignment->value.length), width,
		    symbols != NULL ? " or a name" : ""));
	return (CM2_OK);
}

/* A decimal or 0x hex number, with nothing after it, below 2^64. */
static bool
parse_number(token_t token, uint64_t *value)
{
	unsigned int base = 10;
	size_t position = 0;
	uint64_t result = 0;

	if (token.length > 2 && token.text[0] == '0' &&
	    (token.text[1] == 'x' || token.text[1] == 'X')) {
		base = 16;
		position = 2;
	}
	if (position == token.length)
		return (false);
	for (; position < token.length; position++) {
		char c = token.text[position];
		unsigned int digit;

		if (c >= '0' && c <= '9')
			digit = (unsigned int)(c - '0');
		else if (base == 16 && c >= 'a' && c <= 'f')
			digit = (unsigned int)(c - 'a' + 10);
		else if (base == 16 && c >= 'A' && c <= 'F')
			digit = (unsigned int)(c - 'A' + 10);
		else
			return (false);
		if (result > (UINT64_MAX - digit) / base)
			return (false);
		result = result * base + digit;
	}
	*value = result;
	return (true);
}

static bool
token_is(token_t token, const char *word)
{
	return (strlen(word) == token.length &&
	    memcmp(token.text, word, token.length) == 0);
}

static cm2_status_t
add_statement(parser_t *parser, const testprog_statement_t *statement)
{
	cm2_testprog_t *program = parser->program;

	if (program->statement_count == program->statement_capacity) {
		size_t capacity = program->statement_capacity == 0 ? 64 :
		    program->statement_capacity * 2;
		testprog_statement_t *grown = realloc(program->statements,
		    capacity * sizeof(*grown));

		if (grown == NULL)
			return (cm2_error_set(parser->error, CM2_ERR_NOMEM,
			    "out of memory for the program"));
		program->statements = grown;
		program->statement_capacity = capacity;
	}
	program->statements[program->statement_count++] = *statement;
	return (CM2_OK);
}

static cm2_status_t
add_records(parser_t *parser, const cm2_bundle_t *records)
{
	cm2_testprog_t *program = parser->program;

	if (program->record_count == program->record_capacity) {
		size_t capacity = program->record_capacity == 0 ? 64 :
		    program->record_capacity * 2;
		cm2_bundle_t *grown = realloc(program->records,
		    capacity * sizeof(*grown));

		if (grown == NULL)
			return (cm2_error_set(parser->error, CM2_ERR_NOMEM,
			    "out of memory for the program"));
		program->records = grown;
		program->record_capacity = capacity;
	}
	program->records[program->record_count++] = *records;
	return (CM2_OK);
}

const cm2_bundle_t *
testprog_statement_records(const cm2_testprog_t *program,
    const testprog_statement_t *statement)
{
	return (&program->records[statement->u.bundle.first]);
}

static cm2_status_t
add_assignment(parser_t *parser, const cm2_array_item_t *item,
    uint64_t value, uint64_t mask)
{
	cm2_testprog_t *program = parser->program;

	if (program->assignment_count == program->assignment_capacity) {
		size_t capacity = program->assignment_capacity == 0 ? 64 :
		    program->assignment_capacity * 2;
		testprog_assignment_t *grown = realloc(program->assignments,
		    capacity * sizeof(*grown));

		if (grown == NULL)
			return (cm2_error_set(parser->error, CM2_ERR_NOMEM,
			    "out of memory for the program"));
		program->assignments = grown;
		program->assignment_capacity = capacity;
	}
	program->assignments[program->assignment_count].item = *item;
	program->assignments[program->assignment_count].value = value;
	program->assignments[program->assignment_count].mask = mask;
	program->assignment_count++;
	return (CM2_OK);
}

static cm2_status_t
add_sprint_assignment(parser_t *parser, const sprint_assignment_t *assignment)
{
	cm2_testprog_t *program = parser->program;

	if (program->sprint_assignment_count ==
	    program->sprint_assignment_capacity) {
		size_t capacity = program->sprint_assignment_capacity == 0 ?
		    16 : program->sprint_assignment_capacity * 2;
		sprint_assignment_t *grown = realloc(
		    program->sprint_assignments, capacity * sizeof(*grown));

		if (grown == NULL)
			return (cm2_error_set(parser->error, CM2_ERR_NOMEM,
			    "out of memory for the program"));
		program->sprint_assignments = grown;
		program->sprint_assignment_capacity = capacity;
	}
	program->sprint_assignments[program->sprint_assignment_count++] =
	    *assignment;
	return (CM2_OK);
}

/* Refuse the program at the current line. */
static cm2_status_t
fail(parser_t *parser, const char *format, ...)
{
	char message[CM2_ERROR_MESSAGE_MAX];
	va_list arguments;

	va_start(arguments, format);
	(void)vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);
	*parser->error_line = parser->line_number;
	return (cm2_error_set(parser->error, CM2_ERR_INVALID, "%s", message));
}

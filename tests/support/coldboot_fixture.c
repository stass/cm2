/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Reading the cold-boot macroinstruction table (coldboot_fixture.h).
 *
 * The parse keeps one copy of the file in which every column ends in a
 * NUL, so the text columns a line points to need no allocation of their
 * own. Each column is then read by its own small parser, each of which
 * either reads its whole column or reports what it could not read: the
 * numeric columns and the layout fail the table, while the values column
 * stops at the first words outside its grammar and marks the line as
 * having residue, since those words are prose meant for a human reader.
 */

#include <ctype.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>

#include "support/coldboot_fixture.h"

/* The columns of a table line, in order. */
enum {
	COLUMN_SEQ,
	COLUMN_STEP,
	COLUMN_KIND,
	COLUMN_ROUTINE,
	COLUMN_CODE_A,
	COLUMN_CODE_B,
	COLUMN_WORDS,
	COLUMN_LAYOUT,
	COLUMN_VALUES,
	COLUMN_ORIGIN,
	COLUMN_READBACK,
	COLUMN_REPEAT,
	COLUMN_SITE,
	COLUMN_CONTEXT,
	COLUMN_STUB,
	COLUMN_STUB_READS
};

/* The fields set so far, then the caller's names. */
typedef struct field_scope {
	const coldboot_fields_t	*fields;
	coldboot_lookup_t	*lookup;
	void			*self;
} field_scope_t;

/*
 * An expression being evaluated. A sub-expression that a conditional,
 * && or || does not take is parsed with live false: it is checked for
 * form but names are not resolved and nothing can fail on its value.
 */
typedef struct expr_parser {
	const char		*text;
	size_t			 pos;
	coldboot_lookup_t	*lookup;
	void			*self;
	cm2_error_t		*error;
	uint32_t		 depth;
	bool			 failed;
} expr_parser_t;

static size_t		count_table_lines(const char *bytes, size_t length);
static cm2_status_t	parse_line(char *columns[COLDBOOT_COLUMNS],
			    uint32_t number, coldboot_line_t *line,
			    cm2_error_t *error);
static cm2_status_t	parse_number_column(const char *text,
			    uint32_t number, const char *what, uint32_t max,
			    uint32_t *value, cm2_error_t *error);
static cm2_status_t	parse_layout(const char *text, coldboot_line_t *line,
			    cm2_error_t *error);
static cm2_status_t	parse_split(const char *clause, size_t length,
			    coldboot_line_t *line, cm2_error_t *error);
static bool		take_literal(const char **pos, const char *literal);
static bool		take_token(const char **pos, const char *stops,
			    char dst[COLDBOOT_TEXT_MAX]);
static bool		take_number(const char **pos, const char *stops,
			    uint64_t *value);
static void		parse_values(const char *text, coldboot_line_t *line);
static const char	*parse_assignments(const char *pos,
			    coldboot_group_t *group, bool *residue);
static void		parse_repeat_form(const char *text,
			    coldboot_line_t *line);
static const char	*without_trailing_remark(const char *pos,
			    const char *end);
static bool		parse_number(const char *text, size_t length,
			    uint64_t *value);
static bool		copy_text(char dst[COLDBOOT_TEXT_MAX],
			    const char *src, size_t length);
static bool		trimmed_token(const char *text, size_t length,
			    char dst[COLDBOOT_TEXT_MAX]);
static const char	*skip_spaces(const char *pos);
static const char	*skip_parenthesized(const char *pos);
static bool		scope_lookup(void *self, const char *name,
			    size_t length, uint64_t *value);
static cm2_status_t	half_value(const coldboot_line_t *line,
			    const char *half, field_scope_t *scope,
			    uint64_t *value, cm2_error_t *error);
static uint64_t		eval_conditional(expr_parser_t *p, bool live);
static uint64_t		eval_binary(expr_parser_t *p, int level, bool live);
static uint64_t		eval_unary(expr_parser_t *p, bool live);
static uint64_t		eval_primary(expr_parser_t *p, bool live);
static bool		expr_fail(expr_parser_t *p, const char *what);
static void		expr_skip_spaces(expr_parser_t *p);

cm2_status_t
coldboot_fixture_parse(const char *bytes, size_t length,
    coldboot_fixture_t *fixture, cm2_error_t *error)
{
	char *columns[COLDBOOT_COLUMNS];
	char *cursor, *end, *next;
	cm2_status_t status;
	uint32_t number;
	size_t lines;

	bzero(fixture, sizeof(*fixture));
	if (length > COLDBOOT_FILE_MAX_BYTES)
		return (cm2_error_set(error, CM2_ERR_INVALID, "the table has "
		    "%zu bytes, more than %d", length,
		    COLDBOOT_FILE_MAX_BYTES));
	if (memchr(bytes, '\0', length) != NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the table holds a NUL byte"));

	lines = count_table_lines(bytes, length);
	if (lines > COLDBOOT_LINES_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID, "the table has "
		    "more than %d lines", COLDBOOT_LINES_MAX));

	fixture->text = malloc(length + 1);
	fixture->line = calloc(lines + 1, sizeof(*fixture->line));
	if (fixture->text == NULL || fixture->line == NULL) {
		coldboot_fixture_free(fixture);
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for the table"));
	}
	bcopy(bytes, fixture->text, length);
	fixture->text[length] = '\0';

	/* Each line ends at a newline or the end of the file. */
	end = fixture->text + length;
	for (cursor = fixture->text; cursor < end; cursor = next) {
		size_t column = 0;
		char *field;

		next = memchr(cursor, '\n', (size_t)(end - cursor));
		if (next == NULL)
			next = end;
		*next++ = '\0';
		if (cursor[0] == '#' || cursor[0] == '\0')
			continue;

		number = (uint32_t)fixture->count + 1;
		for (field = cursor; field != NULL && column < COLDBOOT_COLUMNS;
		    column++) {
			columns[column] = field;
			field = strchr(field, '\t');
			if (field != NULL)
				*field++ = '\0';
		}
		if (column != COLDBOOT_COLUMNS || field != NULL) {
			status = cm2_error_set(error, CM2_ERR_INVALID, "line "
			    "%" PRIu32 " does not have %d columns", number,
			    COLDBOOT_COLUMNS);
			goto fail;
		}
		status = parse_line(columns, number,
		    &fixture->line[fixture->count], error);
		if (status != CM2_OK)
			goto fail;
		fixture->count++;
	}
	return (CM2_OK);

fail:
	coldboot_fixture_free(fixture);
	return (status);
}

/*
 * The table lines in bytes, those that are neither empty nor comments,
 * so that the parse allocates exactly the lines it fills.
 */
static size_t
count_table_lines(const char *bytes, size_t length)
{
	const char *cursor = bytes, *end = bytes + length;
	size_t lines = 0;

	while (cursor < end) {
		const char *next = memchr(cursor, '\n', (size_t)(end - cursor));

		if (next == NULL)
			next = end;
		if (next > cursor && cursor[0] != '#')
			lines++;
		if (next == end)
			break;
		cursor = next + 1;
	}
	return (lines);
}

void
coldboot_fixture_free(coldboot_fixture_t *fixture)
{
	free(fixture->line);
	free(fixture->text);
	bzero(fixture, sizeof(*fixture));
}

const coldboot_line_t *
coldboot_fixture_line(const coldboot_fixture_t *fixture, uint32_t seq)
{
	if (seq == 0 || seq > fixture->count)
		return (NULL);
	return (&fixture->line[seq - 1]);
}

/*
 * One line's columns. The line's own number must be the expected one, so
 * that a caller that names a line by number names the line it means.
 * A use names a routine, two equal codes and a word count and has a
 * layout; a host action has "-" in each of those columns.
 */
static cm2_status_t
parse_line(char *columns[COLDBOOT_COLUMNS], uint32_t number,
    coldboot_line_t *line, cm2_error_t *error)
{
	uint32_t seq, code_b;
	cm2_status_t status;
	const char *c;

	status = parse_number_column(columns[COLUMN_SEQ], number, "seq",
	    UINT32_MAX, &seq, error);
	if (status != CM2_OK)
		return (status);
	if (seq != number)
		return (cm2_error_set(error, CM2_ERR_INVALID, "line %" PRIu32
		    " is numbered %" PRIu32, number, seq));
	line->seq = seq;
	status = parse_number_column(columns[COLUMN_STEP], number, "step", 9,
	    &line->step, error);
	if (status != CM2_OK)
		return (status);

	line->routine = columns[COLUMN_ROUTINE];
	line->values = columns[COLUMN_VALUES];
	line->origin = columns[COLUMN_ORIGIN];
	line->readback = columns[COLUMN_READBACK];
	line->repeat_text = columns[COLUMN_REPEAT];
	line->repeat_numeric = parse_number_column(columns[COLUMN_REPEAT],
	    number, "repeat", UINT32_MAX, &line->repeat_count, NULL) ==
	    CM2_OK;

	if (strcmp(columns[COLUMN_KIND], "H") == 0) {
		line->kind = COLDBOOT_HOST;
		for (int k = COLUMN_ROUTINE; k <= COLUMN_LAYOUT; k++) {
			if (strcmp(columns[k], "-") != 0)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "host action %" PRIu32 " has \"%s\" where "
				    "\"-\" belongs", number, columns[k]));
		}
		return (CM2_OK);
	}
	if (strcmp(columns[COLUMN_KIND], "M") != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "line %" PRIu32
		    " has kind \"%s\", neither M nor H", number,
		    columns[COLUMN_KIND]));

	line->kind = COLDBOOT_USE;
	if (line->routine[0] == '\0' || strcmp(line->routine, "-") == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "use %" PRIu32
		    " names no routine", number));
	for (c = line->routine; *c != '\0'; c++) {
		if (!isgraph((unsigned char)*c))
			return (cm2_error_set(error, CM2_ERR_INVALID, "use %"
			    PRIu32 ": the routine name is not printable",
			    number));
	}
	status = parse_number_column(columns[COLUMN_CODE_A], number,
	    "code A", COLDBOOT_CODE_MAX, &line->code, error);
	if (status == CM2_OK)
		status = parse_number_column(columns[COLUMN_CODE_B], number,
		    "code B", COLDBOOT_CODE_MAX, &code_b, error);
	if (status == CM2_OK)
		status = parse_number_column(columns[COLUMN_WORDS], number,
		    "words", COLDBOOT_TEMPLATES_MAX, &line->words, error);
	if (status != CM2_OK)
		return (status);
	if (code_b != line->code)
		return (cm2_error_set(error, CM2_ERR_INVALID, "use %" PRIu32
		    ": the two symbol files' codes differ", number));

	status = parse_layout(columns[COLUMN_LAYOUT], line, error);
	if (status != CM2_OK)
		return (status);
	if (line->words != 0 && line->words != line->templates)
		return (cm2_error_set(error, CM2_ERR_INVALID, "use %" PRIu32
		    ": %" PRIu32 " words but %zu in the layout", number,
		    line->words, line->templates));
	parse_values(line->values, line);
	return (CM2_OK);
}

/*
 * A column holding one number no larger than max. With error NULL the
 * caller only asks whether the column is numeric.
 */
static cm2_status_t
parse_number_column(const char *text, uint32_t number, const char *what,
    uint32_t max, uint32_t *value, cm2_error_t *error)
{
	uint64_t parsed;

	if (!parse_number(text, strlen(text), &parsed) || parsed > max) {
		if (error == NULL)
			return (CM2_ERR_INVALID);
		return (cm2_error_set(error, CM2_ERR_INVALID, "line %" PRIu32
		    ": %s \"%.40s\" is not a number up to %" PRIu32, number,
		    what, text, max));
	}
	*value = (uint32_t)parsed;
	return (CM2_OK);
}

/*
 * The layout column: "set" clauses, each ending in ';', then the word
 * templates separated by spaces. A clause other than an LDB split is
 * preprocessing the values column already reflects, and is passed over.
 */
static cm2_status_t
parse_layout(const char *text, coldboot_line_t *line, cm2_error_t *error)
{
	const char *pos = skip_spaces(text);
	cm2_status_t status;

	while (strncmp(pos, "set ", 4) == 0) {
		const char *semicolon = strchr(pos, ';');

		if (semicolon == NULL)
			return (cm2_error_set(error, CM2_ERR_INVALID, "use %"
			    PRIu32 ": a set clause has no ';'", line->seq));
		status = parse_split(pos, (size_t)(semicolon - pos), line,
		    error);
		if (status != CM2_OK)
			return (status);
		pos = skip_spaces(semicolon + 1);
	}

	while (*pos != '\0') {
		coldboot_template_t *t;
		char close;
		const char *bar, *end;

		if (*pos != '[' && *pos != '{')
			return (cm2_error_set(error, CM2_ERR_INVALID, "use %"
			    PRIu32 ": the layout has \"%.20s\" where a word "
			    "belongs", line->seq, pos));
		if (line->templates == COLDBOOT_TEMPLATES_MAX)
			return (cm2_error_set(error, CM2_ERR_INVALID, "use %"
			    PRIu32 ": more than %d words in the layout",
			    line->seq, COLDBOOT_TEMPLATES_MAX));
		t = &line->template[line->templates];
		t->halves_16 = *pos == '{';
		close = t->halves_16 ? '}' : ']';
		end = strchr(pos, close);
		bar = strchr(pos, '|');
		if (end == NULL || bar == NULL || bar > end ||
		    !trimmed_token(pos + 1, (size_t)(bar - pos - 1), t->high) ||
		    !trimmed_token(bar + 1, (size_t)(end - bar - 1), t->low))
			return (cm2_error_set(error, CM2_ERR_INVALID, "use %"
			    PRIu32 ": word %zu of the layout is not [H|L] or "
			    "{H|L}", line->seq, line->templates + 1));
		line->templates++;
		pos = skip_spaces(end + 1);
	}
	if (line->templates == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "use %" PRIu32
		    ": the layout has no word", line->seq));
	return (CM2_OK);
}

/*
 * One "set FIELD = RHS" clause, kept when RHS is an LDB split, "(LDB
 * (BYTE size position) SOURCE)" with single spaces as the table writes
 * it; any other clause is not a split and is passed over.
 */
static cm2_status_t
parse_split(const char *clause, size_t length, coldboot_line_t *line,
    cm2_error_t *error)
{
	char text[COLDBOOT_TEXT_MAX], field[COLDBOOT_TEXT_MAX];
	char source[COLDBOOT_TEXT_MAX];
	uint64_t size, position;
	coldboot_split_t *split;
	const char *pos = text;

	if (!copy_text(text, clause, length))
		return (CM2_OK);	/* longer than any split: not one */
	if (!take_literal(&pos, "set ") || !take_token(&pos, " ", field) ||
	    !take_literal(&pos, " = (LDB (BYTE ") ||
	    !take_number(&pos, " ", &size) || !take_literal(&pos, " ") ||
	    !take_number(&pos, ")", &position) || !take_literal(&pos, ") ") ||
	    !take_token(&pos, ")", source) || !take_literal(&pos, ")") ||
	    *pos != '\0')
		return (CM2_OK);
	if (size == 0 || size > 32 || position > 32 - size)
		return (cm2_error_set(error, CM2_ERR_INVALID, "use %" PRIu32
		    ": the split of %s is not inside 32 bits", line->seq,
		    field));
	if (line->splits == COLDBOOT_SPLITS_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID, "use %" PRIu32
		    ": more than %d splits", line->seq, COLDBOOT_SPLITS_MAX));
	split = &line->split[line->splits++];
	bcopy(field, split->field, sizeof(field));
	bcopy(source, split->source, sizeof(source));
	split->size = (uint32_t)size;
	split->position = (uint32_t)position;
	return (CM2_OK);
}

/* Whether *pos starts with literal; if so, *pos moves past it. */
static bool
take_literal(const char **pos, const char *literal)
{
	size_t length = strlen(literal);

	if (strncmp(*pos, literal, length) != 0)
		return (false);
	*pos += length;
	return (true);
}

/* The nonempty run of characters before any of stops, into dst. */
static bool
take_token(const char **pos, const char *stops, char dst[COLDBOOT_TEXT_MAX])
{
	size_t length = strcspn(*pos, stops);

	if (length == 0 || !copy_text(dst, *pos, length))
		return (false);
	*pos += length;
	return (true);
}

/* The number before any of stops. */
static bool
take_number(const char **pos, const char *stops, uint64_t *value)
{
	size_t length = strcspn(*pos, stops);

	if (!parse_number(*pos, length, value))
		return (false);
	*pos += length;
	return (true);
}

/*
 * The values column: groups of assignments separated by ", then ", and
 * after the last group's first ", " a repeat form. Reading stops at the
 * first words outside that grammar, which leave the line with residue.
 */
static void
parse_values(const char *text, coldboot_line_t *line)
{
	const char *pos = text;
	bool residue = false;

	for (;;) {
		if (line->groups == COLDBOOT_GROUPS_MAX) {
			line->residue = true;
			return;
		}
		pos = parse_assignments(pos, &line->group[line->groups],
		    &residue);
		line->groups++;
		if (residue) {
			line->residue = true;
			return;
		}
		if (*pos == '\0')
			return;
		/* parse_assignments() stopped at ", ". */
		pos += 2;
		if (strncmp(pos, "then ", 5) != 0)
			break;
		pos += 5;
	}
	parse_repeat_form(pos, line);
}

/*
 * Assignments up to the end of the text or a ", " outside parentheses,
 * where the returned pointer stops; *residue is set, and the pointer
 * stops, at anything else.
 */
static const char *
parse_assignments(const char *pos, coldboot_group_t *group, bool *residue)
{
	for (;;) {
		coldboot_assignment_t *a;
		const char *name, *expr;
		size_t name_length;
		int depth = 0;

		pos = skip_spaces(pos);
		if (*pos == '\0' || (pos[0] == ',' && pos[1] == ' '))
			return (pos);
		if (*pos == '(') {
			pos = skip_parenthesized(pos);
			if (pos == NULL)
				break;
			continue;
		}
		if (group->count == COLDBOOT_ASSIGNMENTS_MAX)
			break;
		a = &group->assignment[group->count];

		if (strncmp(pos, "value ", 6) == 0) {
			name = "VALUE";
			name_length = 5;
			expr = pos + 6;
		} else {
			name = pos;
			while (isalnum((unsigned char)*pos) || *pos == '-' ||
			    *pos == '_' || *pos == '%')
				pos++;
			name_length = (size_t)(pos - name);
			if (name_length == 0 || *pos != '=')
				break;
			expr = pos + 1;
		}

		/* The expression ends at a space or a comma outside (). */
		for (pos = expr; *pos != '\0'; pos++) {
			if (*pos == '(')
				depth++;
			else if (*pos == ')')
				depth--;
			else if (depth == 0 && (*pos == ' ' || *pos == ','))
				break;
		}
		if (pos == expr || depth != 0 ||
		    !copy_text(a->name, name, name_length) ||
		    !copy_text(a->expr, expr, (size_t)(pos - expr)))
			break;
		group->count++;
	}
	*residue = true;
	return (pos);
}

/*
 * The text from pos to end without a parenthesized remark at its end:
 * the group the final ')' closes, with the space before it. Text with no
 * such group, or an unbalanced one, is returned whole.
 */
static const char *
without_trailing_remark(const char *pos, const char *end)
{
	const char *open = end;
	int depth = 0;

	if (end == pos || end[-1] != ')')
		return (end);
	while (open > pos) {
		open--;
		if (*open == ')')
			depth++;
		else if (*open == '(' && --depth == 0)
			break;
	}
	if (depth != 0 || open == pos || open[-1] != ' ')
		return (end);
	return (open - 1);
}

/*
 * What follows the assignments: a raw word, "for v = E, E, ..." or
 * "v = first..last", each expression one token without spaces, and a
 * parenthesized remark at the end. Anything else is residue.
 */
static void
parse_repeat_form(const char *text, coldboot_line_t *line)
{
	static const char *const raw_forms[] = {
		"followed by one raw word ",
		"followed by one raw data word ",
	};
	coldboot_repeat_t *r = &line->repeat;
	const char *pos = text, *end, *dots;

	for (size_t i = 0; i < CM2_NITEMS(raw_forms); i++) {
		size_t length = strlen(raw_forms[i]);

		if (strncmp(pos, raw_forms[i], length) != 0)
			continue;
		if (!trimmed_token(pos + length, strlen(pos + length),
		    r->raw_word)) {
			line->residue = true;
			return;
		}
		r->form = COLDBOOT_REPEAT_RAW_WORD;
		return;
	}

	if (strncmp(pos, "for ", 4) == 0)
		pos += 4;
	if (!islower((unsigned char)pos[0]) || isalnum((unsigned char)pos[1]) ||
	    pos[1] == '_') {
		line->residue = true;
		return;
	}
	r->variable = pos[0];
	pos = skip_spaces(pos + 1);
	if (*pos != '=') {
		line->residue = true;
		return;
	}
	pos = skip_spaces(pos + 1);
	end = without_trailing_remark(pos, pos + strlen(pos));

	dots = strstr(pos, "..");
	if (dots != NULL && dots < end) {
		if (!trimmed_token(pos, (size_t)(dots - pos), r->first) ||
		    !trimmed_token(dots + 2, (size_t)(end - dots - 2),
		    r->last)) {
			line->residue = true;
			return;
		}
		r->form = COLDBOOT_REPEAT_RANGE;
		return;
	}
	while (pos < end) {
		const char *comma = memchr(pos, ',', (size_t)(end - pos));

		if (comma == NULL)
			comma = end;
		if (r->items == COLDBOOT_LIST_MAX ||
		    !trimmed_token(pos, (size_t)(comma - pos),
		    r->item[r->items])) {
			line->residue = true;
			return;
		}
		r->items++;
		pos = comma < end ? comma + 1 : end;
	}
	if (r->items == 0) {
		line->residue = true;
		return;
	}
	r->form = COLDBOOT_REPEAT_LIST;
}

/* A whole decimal or 0x hexadecimal number that fits 64 bits. */
static bool
parse_number(const char *text, size_t length, uint64_t *value)
{
	unsigned int base = 10;
	uint64_t result = 0;
	size_t i = 0;

	if (length > 2 && text[0] == '0' && (text[1] == 'x' ||
	    text[1] == 'X')) {
		base = 16;
		i = 2;
	}
	if (i == length)
		return (false);
	for (; i < length; i++) {
		unsigned int digit;
		char c = text[i];

		if (c >= '0' && c <= '9')
			digit = (unsigned int)(c - '0');
		else if (base == 16 && c >= 'a' && c <= 'f')
			digit = (unsigned int)(c - 'a') + 10;
		else if (base == 16 && c >= 'A' && c <= 'F')
			digit = (unsigned int)(c - 'A') + 10;
		else
			return (false);
		if (result > (UINT64_MAX - digit) / base)
			return (false);
		result = result * base + digit;
	}
	*value = result;
	return (true);
}

/* Copy length bytes and a NUL; false when they do not fit. */
static bool
copy_text(char dst[COLDBOOT_TEXT_MAX], const char *src, size_t length)
{
	if (length >= COLDBOOT_TEXT_MAX)
		return (false);
	bcopy(src, dst, length);
	dst[length] = '\0';
	return (true);
}

/*
 * The text without its surrounding spaces, which must be one nonempty
 * token: no space, comma or "..." inside.
 */
static bool
trimmed_token(const char *text, size_t length, char dst[COLDBOOT_TEXT_MAX])
{
	while (length > 0 && text[0] == ' ') {
		text++;
		length--;
	}
	while (length > 0 && text[length - 1] == ' ')
		length--;
	if (length == 0 || memchr(text, ' ', length) != NULL ||
	    memchr(text, ',', length) != NULL)
		return (false);
	for (size_t i = 0; i + 1 < length; i++) {
		if (text[i] == '.' && text[i + 1] == '.')
			return (false);
	}
	return (copy_text(dst, text, length));
}

static const char *
skip_spaces(const char *pos)
{
	while (*pos == ' ')
		pos++;
	return (pos);
}

/* Past the parenthesis that closes the one at pos, or NULL. */
static const char *
skip_parenthesized(const char *pos)
{
	int depth = 0;

	for (; *pos != '\0'; pos++) {
		if (*pos == '(')
			depth++;
		else if (*pos == ')' && --depth == 0)
			return (pos + 1);
	}
	return (NULL);
}

/* --- Fields ------------------------------------------------------------ */

bool
coldboot_fields_get(const coldboot_fields_t *fields, const char *name,
    size_t length, uint64_t *value)
{
	for (size_t i = 0; i < fields->count; i++) {
		const char *field = fields->entry[i].name;
		size_t k;

		if (strlen(field) != length)
			continue;
		for (k = 0; k < length; k++) {
			if (field[k] != name[k] &&
			    !(field[k] == '-' && name[k] == '_'))
				break;
		}
		if (k == length) {
			*value = fields->entry[i].value;
			return (true);
		}
	}
	return (false);
}

cm2_status_t
coldboot_fields_set(coldboot_fields_t *fields, const char *name,
    uint64_t value, cm2_error_t *error)
{
	size_t length = strlen(name);

	for (size_t i = 0; i < fields->count; i++) {
		if (strcmp(fields->entry[i].name, name) == 0) {
			fields->entry[i].value = value;
			return (CM2_OK);
		}
	}
	if (fields->count == COLDBOOT_FIELDS_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID, "more than %d "
		    "fields", COLDBOOT_FIELDS_MAX));
	if (!copy_text(fields->entry[fields->count].name, name, length))
		return (cm2_error_set(error, CM2_ERR_INVALID, "a field name "
		    "of %zu bytes", length));
	fields->entry[fields->count].value = value;
	fields->count++;
	return (CM2_OK);
}

cm2_status_t
coldboot_eval_group(const coldboot_line_t *line, size_t group,
    coldboot_lookup_t *lookup, void *self, coldboot_fields_t *fields,
    cm2_error_t *error)
{
	field_scope_t scope = { .fields = fields, .lookup = lookup,
	    .self = self };
	const coldboot_group_t *g = &line->group[group];
	cm2_status_t status;
	uint64_t value;

	for (size_t i = 0; i < g->count; i++) {
		const char *name = g->assignment[i].name;

		if (coldboot_fields_get(fields, name, strlen(name), &value))
			continue;	/* the caller's value replaces it */
		status = coldboot_eval(g->assignment[i].expr, scope_lookup,
		    &scope, &value, error);
		if (status != CM2_OK)
			return (status);
		status = coldboot_fields_set(fields, g->assignment[i].name,
		    value, error);
		if (status != CM2_OK)
			return (status);
	}
	return (CM2_OK);
}

static bool
scope_lookup(void *self, const char *name, size_t length, uint64_t *value)
{
	const field_scope_t *scope = self;

	if (scope->fields != NULL &&
	    coldboot_fields_get(scope->fields, name, length, value))
		return (true);
	return (scope->lookup(scope->self, name, length, value));
}

cm2_status_t
coldboot_pack(const coldboot_line_t *line, const coldboot_fields_t *fields,
    coldboot_lookup_t *lookup, void *self, uint32_t args[COLDBOOT_WORDS_MAX],
    size_t *nargs, cm2_error_t *error)
{
	field_scope_t scope = { .fields = fields, .lookup = lookup,
	    .self = self };
	uint64_t high, low, raw;
	cm2_status_t status;

	*nargs = 0;
	for (size_t i = 0; i < line->templates; i++) {
		const coldboot_template_t *t = &line->template[i];
		uint64_t high_max = t->halves_16 ? 0xffff : COLDBOOT_CODE_MAX;
		uint64_t low_max = t->halves_16 ? 0xffff :
		    COLDBOOT_ARGUMENT_MAX;
		unsigned int low_bits = t->halves_16 ? 16 : 20;

		status = half_value(line, t->high, &scope, &high, error);
		if (status == CM2_OK)
			status = half_value(line, t->low, &scope, &low, error);
		if (status != CM2_OK)
			return (status);
		if (high > high_max || low > low_max)
			return (cm2_error_set(error, CM2_ERR_INVALID, "use %"
			    PRIu32 ": word %zu's halves 0x%" PRIx64 " and 0x%"
			    PRIx64 " do not fit", line->seq, i + 1, high, low));
		if (i == 0) {
			/* The first word: the code and the argument. */
			if (t->halves_16 || high != line->code)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "use %" PRIu32 ": the first word does not "
				    "carry the code", line->seq));
			args[(*nargs)++] = (uint32_t)low;
			continue;
		}
		args[(*nargs)++] = (uint32_t)(high << low_bits | low);
	}

	if (line->repeat.form == COLDBOOT_REPEAT_RAW_WORD) {
		status = coldboot_eval(line->repeat.raw_word, scope_lookup,
		    &scope, &raw, error);
		if (status != CM2_OK)
			return (status);
		if (raw > UINT32_MAX)
			return (cm2_error_set(error, CM2_ERR_INVALID, "use %"
			    PRIu32 ": the raw word 0x%" PRIx64 " is wider than "
			    "32 bits", line->seq, raw));
		args[(*nargs)++] = (uint32_t)raw;
	}
	return (CM2_OK);
}

/*
 * One half of a template: a number, a field, a field a set clause splits
 * from a parameter, or a half of VALUE.
 */
static cm2_status_t
half_value(const coldboot_line_t *line, const char *half,
    field_scope_t *scope, uint64_t *value, cm2_error_t *error)
{
	uint64_t whole;

	if (parse_number(half, strlen(half), value))
		return (CM2_OK);
	if (coldboot_fields_get(scope->fields, half, strlen(half), value))
		return (CM2_OK);

	for (size_t i = 0; i < line->splits; i++) {
		const coldboot_split_t *s = &line->split[i];

		if (strcmp(s->field, half) != 0)
			continue;
		if (!scope_lookup(scope, s->source,
		    strlen(s->source), &whole))
			return (cm2_error_set(error, CM2_ERR_INVALID, "use %"
			    PRIu32 ": %s, which %s splits, has no value",
			    line->seq, s->source, half));
		*value = (whole >> s->position) &
		    ((UINT64_C(1) << s->size) - 1);
		return (CM2_OK);
	}

	if (coldboot_fields_get(scope->fields, "VALUE", 5, &whole)) {
		if (strcmp(half, "HIGH") == 0 ||
		    strcmp(half, "HI-VALUE") == 0) {
			*value = (whole >> 16) & 0xffff;
			return (CM2_OK);
		}
		if (strcmp(half, "LOW") == 0 || strcmp(half, "LO-VALUE") == 0) {
			*value = whole & 0xffff;
			return (CM2_OK);
		}
	}
	return (cm2_error_set(error, CM2_ERR_INVALID, "use %" PRIu32
	    ": field %s has no value", line->seq, half));
}

/* --- Expressions -------------------------------------------------------- */

cm2_status_t
coldboot_eval(const char *expr, coldboot_lookup_t *lookup, void *self,
    uint64_t *value, cm2_error_t *error)
{
	expr_parser_t p = { .text = expr, .lookup = lookup, .self = self,
	    .error = error };
	uint64_t result;

	result = eval_conditional(&p, true);
	expr_skip_spaces(&p);
	if (!p.failed && p.text[p.pos] != '\0')
		expr_fail(&p, "unexpected text");
	if (p.failed)
		return (CM2_ERR_INVALID);
	*value = result;
	return (CM2_OK);
}

/* cond ? a : b, right-associative. */
static uint64_t
eval_conditional(expr_parser_t *p, bool live)
{
	uint64_t condition, taken, other;

	if (++p->depth > COLDBOOT_EXPR_DEPTH_MAX) {
		expr_fail(p, "nested too deeply");
		return (0);
	}
	condition = eval_binary(p, 0, live);
	expr_skip_spaces(p);
	if (p->failed || p->text[p->pos] != '?') {
		p->depth--;
		return (condition);
	}
	p->pos++;
	taken = eval_conditional(p, live && condition != 0);
	expr_skip_spaces(p);
	if (p->failed)
		return (0);
	if (p->text[p->pos] != ':') {
		expr_fail(p, "a ? without its :");
		return (0);
	}
	p->pos++;
	other = eval_conditional(p, live && condition == 0);
	p->depth--;
	return (condition != 0 ? taken : other);
}

/* The binary operators. */
typedef enum binary_op {
	OP_NONE,
	OP_LOGICAL_OR, OP_LOGICAL_AND, OP_OR, OP_XOR, OP_AND,
	OP_EQ, OP_NE, OP_LE, OP_GE, OP_LT, OP_GT,
	OP_SHIFT_LEFT, OP_SHIFT_RIGHT, OP_ADD, OP_SUBTRACT,
	OP_MULTIPLY, OP_DIVIDE, OP_REMAINDER
} binary_op_t;

/*
 * Each operator's spelling and precedence level, loosest first. Within
 * a level the longer spellings come first, so that "<=" is not read as
 * "<"; an operator that begins one of a tighter level ("|" of "||", "<"
 * of "<<") is told apart in match_operator().
 */
#define BINARY_LEVELS	10

static const struct {
	const char	*spelling;
	int		 level;
	binary_op_t	 op;
} binary_operators[] = {
	{ "||", 0, OP_LOGICAL_OR },
	{ "&&", 1, OP_LOGICAL_AND },
	{ "|", 2, OP_OR },
	{ "^", 3, OP_XOR },
	{ "&", 4, OP_AND },
	{ "==", 5, OP_EQ },
	{ "!=", 5, OP_NE },
	{ "<=", 6, OP_LE },
	{ ">=", 6, OP_GE },
	{ "<", 6, OP_LT },
	{ ">", 6, OP_GT },
	{ "<<", 7, OP_SHIFT_LEFT },
	{ ">>", 7, OP_SHIFT_RIGHT },
	{ "+", 8, OP_ADD },
	{ "-", 8, OP_SUBTRACT },
	{ "*", 9, OP_MULTIPLY },
	{ "/", 9, OP_DIVIDE },
	{ "%", 9, OP_REMAINDER },
};

static uint64_t	apply_binary(expr_parser_t *p, binary_op_t op,
		    uint64_t left, uint64_t right, bool right_live);

/*
 * The operator of level at the parser's position, if any; *length is
 * its spelling's length.
 */
static binary_op_t
match_operator(const expr_parser_t *p, int level, size_t *length)
{
	const char *at = p->text + p->pos;

	for (size_t i = 0; i < CM2_NITEMS(binary_operators); i++) {
		const char *spelling = binary_operators[i].spelling;

		if (binary_operators[i].level != level)
			continue;
		*length = strlen(spelling);
		if (strncmp(at, spelling, *length) != 0)
			continue;
		/* A one-character operator that begins a longer one. */
		if (*length == 1 && strchr("|&<>", at[0]) != NULL &&
		    (at[1] == at[0] || at[1] == '='))
			continue;
		return (binary_operators[i].op);
	}
	return (OP_NONE);
}

/*
 * One level of left-associative binary operators. Each call recurses one
 * level tighter and ends at eval_unary(); a parenthesis or a function
 * call starts again at eval_conditional(), and a unary operator recurses
 * through eval_unary(), both of which count the depth, so every cycle of
 * the recursion is bounded by COLDBOOT_EXPR_DEPTH_MAX.
 *
 * live is false inside an operand that is not taken (the right of a
 * decided && or ||, the untaken arm of ?:): the operand is parsed for its
 * form, names are not looked up, and its value is never used.
 */
static uint64_t
eval_binary(expr_parser_t *p, int level, bool live)
{
	uint64_t left, right;
	binary_op_t op;
	size_t length;

	if (level == BINARY_LEVELS)
		return (eval_unary(p, live));
	left = eval_binary(p, level + 1, live);
	for (;;) {
		bool right_live = live;

		expr_skip_spaces(p);
		if (p->failed)
			return (0);
		op = match_operator(p, level, &length);
		if (op == OP_NONE)
			return (left);
		p->pos += length;
		if (op == OP_LOGICAL_AND)
			right_live = live && left != 0;
		else if (op == OP_LOGICAL_OR)
			right_live = live && left == 0;
		right = eval_binary(p, level + 1, right_live);
		if (p->failed)
			return (0);
		if (!live)
			left = 0;	/* parsed for its form only */
		else
			left = apply_binary(p, op, left, right, right_live);
	}
}

/*
 * left op right, wrapping like C's unsigned arithmetic. A shift by 64 or
 * more and a division by zero fail. For && and ||, right counts only when
 * right_live, since an operand not taken was not evaluated.
 */
static uint64_t
apply_binary(expr_parser_t *p, binary_op_t op, uint64_t left,
    uint64_t right, bool right_live)
{
	switch (op) {
	case OP_LOGICAL_OR:
		return (left != 0 || (right_live && right != 0));
	case OP_LOGICAL_AND:
		return (left != 0 && right_live && right != 0);
	case OP_OR:
		return (left | right);
	case OP_XOR:
		return (left ^ right);
	case OP_AND:
		return (left & right);
	case OP_EQ:
		return (left == right);
	case OP_NE:
		return (left != right);
	case OP_LE:
		return (left <= right);
	case OP_GE:
		return (left >= right);
	case OP_LT:
		return (left < right);
	case OP_GT:
		return (left > right);
	case OP_SHIFT_LEFT:
	case OP_SHIFT_RIGHT:
		if (right >= 64) {
			expr_fail(p, "a shift by 64 or more");
			return (0);
		}
		return (op == OP_SHIFT_LEFT ? left << right : left >> right);
	case OP_ADD:
		return (left + right);
	case OP_SUBTRACT:
		return (left - right);
	case OP_MULTIPLY:
		return (left * right);
	case OP_DIVIDE:
	case OP_REMAINDER:
		if (right == 0) {
			expr_fail(p, "a division by zero");
			return (0);
		}
		return (op == OP_DIVIDE ? left / right : left % right);
	case OP_NONE:
	default:
		expr_fail(p, "an unknown operator");
		return (0);
	}
}

static uint64_t
eval_unary(expr_parser_t *p, bool live)
{
	uint64_t operand;
	char op;

	expr_skip_spaces(p);
	op = p->text[p->pos];
	if (op != '-' && op != '~' && op != '!')
		return (eval_primary(p, live));
	if (++p->depth > COLDBOOT_EXPR_DEPTH_MAX) {
		expr_fail(p, "nested too deeply");
		return (0);
	}
	p->pos++;
	operand = eval_unary(p, live);
	p->depth--;
	if (op == '-')
		return (0 - operand);
	if (op == '~')
		return (~operand);
	return (operand == 0);
}

/* A number, a name, a function call or a parenthesized expression. */
static uint64_t
eval_primary(expr_parser_t *p, bool live)
{
	const char *start = p->text + p->pos;
	uint64_t value = 0;
	size_t length = 0;

	if (*start == '(') {
		p->pos++;
		value = eval_conditional(p, live);
		expr_skip_spaces(p);
		if (p->failed)
			return (0);
		if (p->text[p->pos] != ')') {
			expr_fail(p, "a ( without its )");
			return (0);
		}
		p->pos++;
		return (value);
	}
	if (isdigit((unsigned char)*start)) {
		while (isalnum((unsigned char)start[length]))
			length++;
		p->pos += length;
		if (!parse_number(start, length, &value))
			expr_fail(p, "a malformed number");
		return (value);
	}
	if (!isalpha((unsigned char)*start) && *start != '_') {
		expr_fail(p, "an operand expected");
		return (0);
	}
	while (isalnum((unsigned char)start[length]) || start[length] == '_')
		length++;
	p->pos += length;

	if (p->text[p->pos] == '(') {
		bool count = length == 8 && strncmp(start, "bitcount", 8) == 0;
		bool bits = length == 9 && strncmp(start, "bitlength", 9) == 0;
		uint64_t argument;
		unsigned int result = 0;

		if (!count && !bits) {
			expr_fail(p, "an unknown function");
			return (0);
		}
		argument = eval_primary(p, live);
		for (; argument != 0; argument >>= 1) {
			if (count)
				result += (unsigned int)(argument & 1);
			else
				result++;
		}
		return (result);
	}
	if (live && !p->lookup(p->self, start, length, &value)) {
		if (!p->failed)
			(void)cm2_error_set(p->error, CM2_ERR_INVALID,
			    "\"%s\": %.*s has no value", p->text, (int)length,
			    start);
		p->failed = true;
	}
	return (value);
}

static bool
expr_fail(expr_parser_t *p, const char *what)
{
	if (!p->failed)
		(void)cm2_error_set(p->error, CM2_ERR_INVALID, "\"%s\": %s at "
		    "offset %zu", p->text, what, p->pos);
	p->failed = true;
	return (false);
}

static void
expr_skip_spaces(expr_parser_t *p)
{
	while (p->text[p->pos] == ' ')
		p->pos++;
}

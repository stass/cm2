/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Reading and checking the microword field table.
 *
 * Reading follows the table's header line by line. A "#" starts a comment
 * that runs to the end of the line; what remains is split on spaces and
 * tabs into a directive and its operands. A field's block (its kind,
 * means, cite and code lines) ends at the next directive that is not part
 * of a block. The research directives (root, dispatch-entry, param,
 * refresh-inhibit, cycle-rule, cycle) describe entry points and the
 * assembler's cycle-length rule for the research reader; they describe
 * nothing the generated code uses, so the reader recognizes and skips
 * them. A name may be used before the line that defines it, so field
 * names in conditions, rules and members, and the sources of citations,
 * are resolved when the whole table has been read.
 *
 * The diagnostics are the research reader's wherever the two readers
 * check the same thing, so that one crafted table can be refused by both
 * with the same words.
 *
 * Checking then proves the properties the emitted C relies on, those of
 * the fields first, since the names and the rest build on them: fields,
 * names, conditions, nesting and tiling, rules, members.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/cdefs.h>

#include "field_table.h"

/* Operand tokens of one line: a line of 1,000 bytes has at most 500. */
#define MAX_TOKENS		(FT_MAX_LINE / 2 + 1)

/* Field conditions and rule selections: one per field, two per rule. */
#define MAX_SELECTIONS		(FT_MAX_FIELDS + FT_MAX_ZERO_RULES + \
				    2 * FT_MAX_REQUIRES_RULES)

/* A token of the line being read: bytes of the table text. */
typedef struct token {
	const char	*start;
	size_t		 length;
} token_t;

/* A citation, kept as bytes of the table text until sources are known. */
typedef struct cite {
	const char	*start;
	size_t		 length;
	unsigned int	 line;
} cite_t;

typedef struct reader {
	const char	*path;
	ft_table_t	*table;
	ft_error_t	*error;
	ft_field_t	*block;		/* the open field block, or NULL */
	cite_t		 cites[FT_MAX_CITES];
	token_t		 tokens[MAX_TOKENS];
	/* Every selection read, in line order, to be resolved at the end. */
	ft_selection_t	*selections[MAX_SELECTIONS];
	size_t		 ntokens;
	uint32_t	 ncites;
	uint32_t	 nselections;
	unsigned int	 line;		/* 0 once the whole table is read */
} reader_t;

static bool	read_line(reader_t *reader, const char *start, size_t length);
static bool	tokenize(reader_t *reader, const char *start, size_t length);
static bool	read_directive(reader_t *reader);
static bool	read_block_line(reader_t *reader);
static bool	read_kind(reader_t *reader);
static bool	read_cite(reader_t *reader);
static bool	read_source(reader_t *reader);
static bool	open_block(reader_t *reader);
static bool	read_field_options(reader_t *reader, ft_field_t *field);
static bool	read_code(reader_t *reader);
static bool	read_code_attributes(reader_t *reader, ft_code_t *code);
static bool	close_block(reader_t *reader);
static bool	read_zero_rule(reader_t *reader);
static bool	read_requires_rule(reader_t *reader);
static bool	read_member(reader_t *reader);
static bool	read_member_part(reader_t *reader, const token_t *token,
		    ft_part_t *part);
static bool	read_member_source(reader_t *reader, ft_member_t *member,
		    const token_t *token);
static bool	read_member_view_reads(reader_t *reader, ft_member_t *member,
		    const token_t *token);
static bool	read_view_read(reader_t *reader, const char *start,
		    size_t length, ft_view_read_t *read);
static bool	read_member_bits(reader_t *reader, ft_member_t *member,
		    const token_t *token);
static bool	expect_cite_operand(reader_t *reader, size_t count);
static bool	note_cite(reader_t *reader, const char *start, size_t length);
static bool	read_selection(reader_t *reader, const char *start,
		    size_t length, ft_selection_t *selection);
static bool	parse_ticks(const char *start, size_t length,
		    uint32_t *ticks);
static bool	read_number(reader_t *reader, const char *start,
		    size_t length, uint64_t max, uint32_t *value);
static bool	is_name_byte(char c);
static bool	is_name(const char *start, size_t length);
static bool	is_member_name(const char *start, size_t length);
static bool	read_name(reader_t *reader, const char *start, size_t length,
		    char name[FT_NAME_MAX + 1]);
static bool	read_bit_range(reader_t *reader, const token_t *token,
		    uint8_t *first, uint8_t *last);
static bool	refuse_repeated_zero_rule(reader_t *reader,
		    const ft_zero_rule_t *rule);
static bool	refuse_repeated_requires_rule(reader_t *reader,
		    const ft_requires_rule_t *rule);
static bool	finish(reader_t *reader);
static bool	resolve_selection(reader_t *reader, ft_selection_t *selection);
static bool	check_cites(reader_t *reader);
static bool	check_cite_reference(reader_t *reader, const cite_t *cite,
		    const char *item, size_t length, bool first);
static bool	is_declared_source(const ft_table_t *table, const char *id,
		    size_t length);
static bool	is_cite_location(const char *item, size_t length);
static bool	resolve_members(reader_t *reader);
static int	find_field(const ft_table_t *table, const char *name);
static bool	token_is(const token_t *token, const char *text);
static bool	token_starts(const token_t *token, const char *prefix);
static bool	refuse(reader_t *reader, const char *format, ...)
		    CM2_PRINTFLIKE(2, 3);
static bool	refuse_at(const char *path, unsigned int line,
		    ft_error_t *error, const char *format, ...)
		    CM2_PRINTFLIKE(4, 5);
static bool	refuse_va(const char *path, unsigned int line,
		    ft_error_t *error, const char *format, va_list arguments)
		    CM2_PRINTFLIKE(4, 0);

static bool	check_fields(const char *path, ft_table_t *table,
		    ft_error_t *error);
static bool	check_field_members(const char *path,
		    const ft_table_t *table, ft_error_t *error);
static bool	check_conditions(const char *path, const ft_table_t *table,
		    ft_error_t *error);
static bool	check_selector(const char *path, const ft_table_t *table,
		    const ft_selection_t *selection, ft_error_t *error);
static bool	check_nesting(const char *path, const ft_table_t *table,
		    ft_error_t *error);
static bool	check_tiling(const char *path, const ft_table_t *table,
		    ft_error_t *error);
static bool	check_rules(const char *path, const ft_table_t *table,
		    ft_error_t *error);
static bool	check_members(const char *path, const ft_table_t *table,
		    ft_error_t *error);
static bool	check_view_reads(const char *path, const ft_member_t *member,
		    ft_error_t *error);
static bool	check_register_reads(const char *path,
		    const ft_table_t *table, ft_error_t *error);
static bool	collect_view_members(const char *path, ft_table_t *table,
		    ft_error_t *error);
static bool	can_be_present_together(const ft_field_t *a,
		    const ft_field_t *b);
static bool	field_contains(const ft_table_t *table, uint32_t outer,
		    uint32_t inner);
static bool	is_c_keyword(const char *name);

/* Ordered as the field table's header lists the kinds. */
static const char *const kind_names[] = {
	[FT_KIND_ENUM] = "enum",
	[FT_KIND_NUMBER] = "number",
	[FT_KIND_SPARE] = "spare",
	[FT_KIND_PARITY] = "parity",
};

static const char *const part_names[] = {
	[FT_PART_CYCLE] = "cycle",
	[FT_PART_SELECT] = "select",
	[FT_PART_RECORDER] = "recorder",
	[FT_PART_TIMING] = "timing",
};

/* The attributes a code line may carry, each at most once. */
typedef enum code_attribute {
	CODE_ATTRIBUTE_COND,		/* the research reader's */
	CODE_ATTRIBUTE_FLOW,		/* the research reader's */
	CODE_ATTRIBUTE_READS,		/* reads=status */
	CODE_ATTRIBUTE_TICKS,		/* a CLK-CNTL code's length */
	CODE_ATTRIBUTE_USES,		/* uses=pm */
	CODE_ATTRIBUTE_Y,		/* the research reader's, y=a */
	CODE_ATTRIBUTE_COUNT
} code_attribute_t;

static const char *const code_attribute_names[CODE_ATTRIBUTE_COUNT] = {
	[CODE_ATTRIBUTE_COND] = "cond",
	[CODE_ATTRIBUTE_FLOW] = "flow",
	[CODE_ATTRIBUTE_READS] = "reads",
	[CODE_ATTRIBUTE_TICKS] = "ticks",
	[CODE_ATTRIBUTE_USES] = "uses",
	[CODE_ATTRIBUTE_Y] = "y",
};

/* Directives only the research reader acts on. */
static const char *const research_directives[] = {
	"root", "dispatch-entry", "param", "refresh-inhibit", "cycle-rule",
	"cycle",
};

bool
ft_read(const char *path, const char *text, size_t length,
    ft_table_t *table, ft_error_t *error)
{
	reader_t reader;
	size_t line_start, newlines;

	bzero(table, sizeof(*table));
	table->parity_field = -1;
	table->clk_cntl_field = -1;
	bzero(&reader, sizeof(reader));
	reader.path = path;
	reader.table = table;
	reader.error = error;
	error->message[0] = '\0';

	if (length > FT_TABLE_MAX_BYTES)
		return (refuse(&reader, "larger than %d bytes",
		    FT_TABLE_MAX_BYTES));
	newlines = 0;
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)text[i];

		if (byte == '\n')
			newlines++;
		else if (byte != '\t' && (byte < 0x20 || byte > 0x7e))
			return (refuse(&reader, "not printable ASCII text"));
	}
	if (newlines > FT_MAX_LINES)
		return (refuse(&reader, "more than %d lines", FT_MAX_LINES));

	line_start = 0;
	while (line_start < length) {
		size_t line_end = line_start;

		while (line_end < length && text[line_end] != '\n')
			line_end++;
		reader.line++;
		if (!read_line(&reader, text + line_start,
		    line_end - line_start))
			return (false);
		line_start = line_end + 1;
	}
	return (finish(&reader));
}

/* One line: drop the comment and the surrounding blanks, then act on it. */
static bool
read_line(reader_t *reader, const char *start, size_t length)
{
	const char *comment;

	if (length > FT_MAX_LINE)
		return (refuse(reader, "longer than %d bytes", FT_MAX_LINE));
	comment = memchr(start, '#', length);
	if (comment != NULL)
		length = (size_t)(comment - start);
	if (!tokenize(reader, start, length))
		return (false);
	if (reader->ntokens == 0)
		return (true);
	return (read_directive(reader));
}

static bool
tokenize(reader_t *reader, const char *start, size_t length)
{
	size_t i = 0;

	reader->ntokens = 0;
	for (;;) {
		size_t token_start;

		while (i < length && (start[i] == ' ' || start[i] == '\t'))
			i++;
		if (i == length)
			return (true);
		token_start = i;
		while (i < length && start[i] != ' ' && start[i] != '\t')
			i++;
		/* A 1,000-byte line cannot hold more tokens than this. */
		if (reader->ntokens == MAX_TOKENS)
			return (refuse(reader, "too many tokens"));
		reader->tokens[reader->ntokens].start = start + token_start;
		reader->tokens[reader->ntokens].length = i - token_start;
		reader->ntokens++;
	}
}

static bool
read_directive(reader_t *reader)
{
	const token_t *keyword = &reader->tokens[0];

	if (token_is(keyword, "kind") || token_is(keyword, "means") ||
	    token_is(keyword, "cite") || token_is(keyword, "code")) {
		if (reader->block == NULL)
			return (refuse(reader, "%.*s outside a field block",
			    (int)keyword->length, keyword->start));
		return (read_block_line(reader));
	}

	if (!close_block(reader))
		return (false);
	if (token_is(keyword, "source"))
		return (read_source(reader));
	if (token_is(keyword, "field"))
		return (open_block(reader));
	if (token_is(keyword, "zero"))
		return (read_zero_rule(reader));
	if (token_is(keyword, "requires"))
		return (read_requires_rule(reader));
	if (token_is(keyword, "member"))
		return (read_member(reader));
	for (size_t i = 0; i < CM2_NITEMS(research_directives); i++) {
		if (token_is(keyword, research_directives[i]))
			return (true);
	}
	return (refuse(reader, "unknown directive %.*s",
	    (int)keyword->length, keyword->start));
}

/*
 * A line inside a field block: "kind K", "means TEXT", "cite ID..." or
 * "code V NAME ...". read_directive() sends only these four keywords here.
 */
static bool
read_block_line(reader_t *reader)
{
	const token_t *keyword = &reader->tokens[0];

	if (token_is(keyword, "means"))
		return (true);
	if (token_is(keyword, "code"))
		return (read_code(reader));
	if (token_is(keyword, "kind"))
		return (read_kind(reader));
	return (read_cite(reader));
}

/* "kind K": one of kind_names, the whole rest of the line. */
static bool
read_kind(reader_t *reader)
{
	const token_t *kind = &reader->tokens[1], *last;
	ft_field_t *field = reader->block;

	for (size_t k = 0; reader->ntokens == 2 &&
	    k < CM2_NITEMS(kind_names); k++) {
		if (token_is(kind, kind_names[k])) {
			field->kind = (ft_kind_t)k;
			field->has_kind = true;
			return (true);
		}
	}
	if (reader->ntokens < 2)
		return (refuse(reader, "unknown kind "));
	last = &reader->tokens[reader->ntokens - 1];
	return (refuse(reader, "unknown kind %.*s",
	    (int)(last->start + last->length - kind->start), kind->start));
}

/* "cite ID...": the field's sources, each checked by finish(). */
static bool
read_cite(reader_t *reader)
{
	if (reader->ntokens < 2)
		return (refuse(reader, "cite needs a source"));
	for (size_t i = 1; i < reader->ntokens; i++) {
		if (!note_cite(reader, reader->tokens[i].start,
		    reader->tokens[i].length))
			return (false);
	}
	reader->block->cited = true;
	return (true);
}

/*
 * "source ID TEXT": a citation the other lines may refer to. An ID of
 * decimal digits alone is refused: a cite would read it as a bare
 * location, so every cite item has one reading.
 */
static bool
read_source(reader_t *reader)
{
	ft_table_t *table = reader->table;
	char id[FT_NAME_MAX + 1];

	if (reader->ntokens < 3)
		return (refuse(reader, "source needs an ID and a description"));
	if (!read_name(reader, reader->tokens[1].start,
	    reader->tokens[1].length, id))
		return (false);
	if (is_cite_location(id, strlen(id)))
		return (refuse(reader, "source %s: an ID of digits reads as a "
		    "location", id));
	for (uint32_t i = 0; i < table->nsources; i++) {
		if (strcmp(table->sources[i], id) == 0)
			return (refuse(reader, "source %s declared twice", id));
	}
	if (table->nsources == FT_MAX_SOURCES)
		return (refuse(reader, "more than %d sources",
		    FT_MAX_SOURCES));
	memcpy(table->sources[table->nsources], id, sizeof(id));
	table->nsources++;
	return (true);
}

/*
 * "field NAME FIRST WIDTH [when=FIELD:v,...] [show=always]
 * [reads=registers] [writes=registers]"
 */
static bool
open_block(reader_t *reader)
{
	ft_table_t *table = reader->table;
	ft_field_t *field;
	uint32_t first, width;
	char name[FT_NAME_MAX + 1];

	if (reader->ntokens < 4 || reader->ntokens > 8)
		return (refuse(reader, "field needs NAME FIRST WIDTH "
		    "[when=...] [show=always] [reads=registers] "
		    "[writes=registers]"));
	if (!read_name(reader, reader->tokens[1].start,
	    reader->tokens[1].length, name))
		return (false);
	if (find_field(table, name) >= 0)
		return (refuse(reader, "field %s defined twice", name));
	if (!read_number(reader, reader->tokens[2].start,
	    reader->tokens[2].length, FT_WORD_BITS - 1, &first))
		return (false);
	if (!read_number(reader, reader->tokens[3].start,
	    reader->tokens[3].length, FT_MAX_FIELD_WIDTH, &width))
		return (false);
	if (width == 0)
		return (refuse(reader, "zero width"));
	if (first + width > FT_WORD_BITS)
		return (refuse(reader, "field runs past bit %d",
		    FT_WORD_BITS - 1));
	if (table->nfields == FT_MAX_FIELDS)
		return (refuse(reader, "more than %d fields", FT_MAX_FIELDS));

	field = &table->fields[table->nfields];
	memcpy(field->name, name, sizeof(name));
	field->bit = (uint8_t)first;
	field->width = (uint8_t)width;
	field->line = reader->line;
	if (!read_field_options(reader, field))
		return (false);
	table->nfields++;
	reader->block = field;
	return (true);
}

/*
 * The KEY=VALUE options of a field line, each at most once: when=, show=
 * with its one value always, and reads= and writes= with their one value
 * registers.
 */
static bool
read_field_options(reader_t *reader, ft_field_t *field)
{
	const token_t *when = NULL;
	bool seen_show = false, seen_reads = false, seen_writes = false;

	for (size_t i = 4; i < reader->ntokens; i++) {
		const token_t *option = &reader->tokens[i];
		const char *equals = memchr(option->start, '=', option->length);
		token_t value;
		size_t key_length;

		if (equals == NULL)
			return (refuse(reader, "unknown field option %.*s",
			    (int)option->length, option->start));
		key_length = (size_t)(equals - option->start);
		value.start = equals + 1;
		value.length = option->length - key_length - 1;
		if (key_length == 4 && bcmp(option->start, "when", 4) == 0) {
			if (when != NULL)
				return (refuse(reader,
				    "field option when given twice"));
			when = option;
		} else if (key_length == 4 &&
		    bcmp(option->start, "show", 4) == 0) {
			if (seen_show)
				return (refuse(reader,
				    "field option show given twice"));
			seen_show = true;
			if (!token_is(&value, "always"))
				return (refuse(reader, "show=%.*s: the only "
				    "value is always", (int)value.length,
				    value.start));
			field->show_always = true;
		} else if (key_length == 5 &&
		    bcmp(option->start, "reads", 5) == 0) {
			if (seen_reads)
				return (refuse(reader,
				    "field option reads given twice"));
			seen_reads = true;
			if (!token_is(&value, "registers"))
				return (refuse(reader, "reads=%.*s: the only "
				    "value is registers", (int)value.length,
				    value.start));
			field->reads_registers = true;
		} else if (key_length == 6 &&
		    bcmp(option->start, "writes", 6) == 0) {
			if (seen_writes)
				return (refuse(reader,
				    "field option writes given twice"));
			seen_writes = true;
			if (!token_is(&value, "registers"))
				return (refuse(reader, "writes=%.*s: the only "
				    "value is registers", (int)value.length,
				    value.start));
			field->writes_registers = true;
		} else {
			return (refuse(reader, "unknown field option %.*s",
			    (int)option->length, option->start));
		}
	}

	/* The condition is read once every option is known to be valid. */
	if (when == NULL)
		return (true);
	if (!read_selection(reader, when->start + 5, when->length - 5,
	    &field->condition))
		return (false);
	field->has_condition = true;
	return (true);
}

/* "code V NAME [key=value...] MEANING" */
static bool
read_code(reader_t *reader)
{
	ft_field_t *field = reader->block;
	ft_code_t *code;
	uint32_t value;
	char name[FT_NAME_MAX + 1];

	if (reader->ntokens < 3)
		return (refuse(reader, "code needs a value and a name"));
	if (!read_number(reader, reader->tokens[1].start,
	    reader->tokens[1].length, ft_width_mask(field->width), &value))
		return (false);
	for (uint32_t c = 0; c < field->ncodes; c++) {
		if (field->codes[c].value == value)
			return (refuse(reader, "code %u defined twice",
			    (unsigned int)value));
	}
	if (!read_name(reader, reader->tokens[2].start,
	    reader->tokens[2].length, name))
		return (false);
	/* Only an enum's codes are kept, and an enum is at most 8 bits. */
	if (field->ncodes == FT_MAX_CODES)
		return (refuse(reader, "more than %d codes", FT_MAX_CODES));

	code = &field->codes[field->ncodes];
	memcpy(code->name, name, sizeof(name));
	code->value = value;
	if (!read_code_attributes(reader, code))
		return (false);

	/* Keep the codes ascending by value: insert in place. */
	for (uint32_t c = field->ncodes; c > 0 &&
	    field->codes[c - 1].value > value; c--) {
		ft_code_t moved = field->codes[c - 1];

		field->codes[c - 1] = field->codes[c];
		field->codes[c] = moved;
	}
	field->ncodes++;
	return (true);
}

/*
 * The KEY=VALUE attributes after a code's name, each at most once. They
 * end at the first word of the meaning, which is any word but lowercase
 * letters, "=" and a value. An unknown key is refused rather than
 * skipped: a misspelt reads= or uses= would otherwise leave the word
 * reading something its read set does not name. ticks= that is not a
 * number of one to three digits leaves the code without a length, which
 * ft_check() refuses for CLK-CNTL.
 */
static bool
read_code_attributes(reader_t *reader, ft_code_t *code)
{
	bool seen[CODE_ATTRIBUTE_COUNT] = { false };

	for (size_t i = 3; i < reader->ntokens; i++) {
		const token_t *attribute = &reader->tokens[i];
		token_t key = { attribute->start, 0 }, value;
		int a;

		while (key.length < attribute->length &&
		    key.start[key.length] >= 'a' && key.start[key.length] <= 'z')
			key.length++;
		if (key.length == 0 || key.length + 1 >= attribute->length ||
		    key.start[key.length] != '=')
			return (true);
		value.start = key.start + key.length + 1;
		value.length = attribute->length - key.length - 1;

		for (a = 0; a < CODE_ATTRIBUTE_COUNT; a++) {
			if (token_is(&key, code_attribute_names[a]))
				break;
		}
		if (a == CODE_ATTRIBUTE_COUNT)
			return (refuse(reader, "code %s: unknown attribute %.*s",
			    code->name, (int)key.length, key.start));
		if (seen[a])
			return (refuse(reader, "code %s: attribute %s given "
			    "twice", code->name, code_attribute_names[a]));
		seen[a] = true;

		switch ((code_attribute_t)a) {
		case CODE_ATTRIBUTE_COND:
		case CODE_ATTRIBUTE_FLOW:
			break;
		case CODE_ATTRIBUTE_READS:
			if (!token_is(&value, "status"))
				return (refuse(reader, "code %s: reads=%.*s: the "
				    "only value is status", code->name,
				    (int)value.length, value.start));
			code->reads_status = true;
			break;
		case CODE_ATTRIBUTE_TICKS:
			code->has_ticks = parse_ticks(value.start, value.length,
			    &code->ticks);
			break;
		case CODE_ATTRIBUTE_USES:
			if (!token_is(&value, "pm"))
				return (refuse(reader, "code %s: uses=%.*s: the "
				    "only value is pm", code->name,
				    (int)value.length, value.start));
			code->uses_pm = true;
			break;
		case CODE_ATTRIBUTE_Y:
			if (!token_is(&value, "a"))
				return (refuse(reader, "code %s: y=%.*s: the only "
				    "value is a", code->name, (int)value.length,
				    value.start));
			break;
		case CODE_ATTRIBUTE_COUNT:
			break;
		}
	}
	return (true);
}

static bool
close_block(reader_t *reader)
{
	ft_field_t *field = reader->block;

	if (field == NULL)
		return (true);
	reader->block = NULL;
	if (!field->has_kind)
		return (refuse(reader, "field %s has no kind", field->name));
	if (!field->cited)
		return (refuse(reader, "field %s has no cite", field->name));
	if (field->kind == FT_KIND_ENUM && field->ncodes == 0)
		return (refuse(reader, "enum field %s has no codes",
		    field->name));
	if (field->kind != FT_KIND_ENUM && field->ncodes != 0)
		return (refuse(reader, "field %s has codes but is not an enum",
		    field->name));
	return (true);
}

/* "zero BITS when=FIELD:v,... cite=ID", BITS being "B" or "B-B". */
static bool
read_zero_rule(reader_t *reader)
{
	ft_table_t *table = reader->table;
	ft_zero_rule_t *rule;
	const token_t *condition;

	if (!expect_cite_operand(reader, 2))
		return (false);
	if (table->nzero_rules == FT_MAX_ZERO_RULES)
		return (refuse(reader, "more than %d zero rules",
		    FT_MAX_ZERO_RULES));
	rule = &table->zero_rules[table->nzero_rules];
	rule->line = reader->line;
	if (!read_bit_range(reader, &reader->tokens[1], &rule->first,
	    &rule->last))
		return (false);
	condition = &reader->tokens[2];
	if (!token_starts(condition, "when="))
		return (refuse(reader, "expected when=FIELD:values"));
	if (!read_selection(reader, condition->start + 5,
	    condition->length - 5, &rule->condition))
		return (false);
	if (!refuse_repeated_zero_rule(reader, rule))
		return (false);
	table->nzero_rules++;
	return (true);
}

/* "requires FIELD:v,... => FIELD:v,... cite=ID" */
static bool
read_requires_rule(reader_t *reader)
{
	ft_table_t *table = reader->table;
	ft_requires_rule_t *rule;

	if (!expect_cite_operand(reader, 3))
		return (false);
	if (!token_is(&reader->tokens[2], "=>"))
		return (refuse(reader, "expected FIELD:values => FIELD:values"));
	if (table->nrequires_rules == FT_MAX_REQUIRES_RULES)
		return (refuse(reader, "more than %d requires rules",
		    FT_MAX_REQUIRES_RULES));
	rule = &table->requires_rules[table->nrequires_rules];
	rule->line = reader->line;
	if (!read_selection(reader, reader->tokens[1].start,
	    reader->tokens[1].length, &rule->premise))
		return (false);
	if (!read_selection(reader, reader->tokens[3].start,
	    reader->tokens[3].length, &rule->consequence))
		return (false);
	if (!refuse_repeated_requires_rule(reader, rule))
		return (false);
	table->nrequires_rules++;
	return (true);
}

/*
 * "member PART NAME WIDTH SOURCE [view=READ,...] [bits=BIT,...] cite=ID
 * TEXT": one value of a section's bundle entry. The two lists are
 * optional and come in this order. The citation is one token, a comma-
 * separated list of references; the text after it becomes the member's
 * comment.
 */
static bool
read_member(reader_t *reader)
{
	ft_table_t *table = reader->table;
	ft_member_t *member;
	const token_t *name, *view_list = NULL, *bits_list = NULL;
	size_t cite_index, text_length;
	uint32_t width;

	cite_index = 5;
	if (reader->ntokens > cite_index &&
	    token_starts(&reader->tokens[cite_index], "view="))
		view_list = &reader->tokens[cite_index++];
	if (reader->ntokens > cite_index &&
	    token_starts(&reader->tokens[cite_index], "bits="))
		bits_list = &reader->tokens[cite_index++];
	if (reader->ntokens < cite_index + 2 ||
	    !token_starts(&reader->tokens[cite_index], "cite="))
		return (refuse(reader, "member needs PART NAME WIDTH SOURCE "
		    "[view=...] [bits=...] cite=ID TEXT"));
	if (table->nmembers == FT_MAX_MEMBERS)
		return (refuse(reader, "more than %d members",
		    FT_MAX_MEMBERS));
	member = &table->members[table->nmembers];
	member->line = reader->line;

	if (!read_member_part(reader, &reader->tokens[1], &member->part))
		return (false);

	name = &reader->tokens[2];
	if (!is_member_name(name->start, name->length))
		return (refuse(reader, "bad member name %.*s",
		    (int)name->length, name->start));
	memcpy(member->name, name->start, name->length);

	if (!read_number(reader, reader->tokens[3].start,
	    reader->tokens[3].length, FT_MAX_FIELD_WIDTH, &width))
		return (false);
	if (width == 0)
		return (refuse(reader, "member %s has width 0", member->name));
	member->width = (uint8_t)width;

	if (!read_member_source(reader, member, &reader->tokens[4]))
		return (false);
	if (view_list != NULL &&
	    !read_member_view_reads(reader, member, view_list))
		return (false);
	if (bits_list != NULL &&
	    !read_member_bits(reader, member, bits_list))
		return (false);
	if (!note_cite(reader, reader->tokens[cite_index].start + 5,
	    reader->tokens[cite_index].length - 5))
		return (false);

	/* The text, its words joined by single spaces. */
	text_length = 0;
	for (size_t i = cite_index + 1; i < reader->ntokens; i++) {
		const token_t *word = &reader->tokens[i];

		if (text_length + word->length + 1 > FT_MEMBER_TEXT_MAX)
			return (refuse(reader, "member text too long"));
		if (text_length > 0)
			member->text[text_length++] = ' ';
		memcpy(member->text + text_length, word->start, word->length);
		text_length += word->length;
	}
	member->text[text_length] = '\0';
	table->nmembers++;
	return (true);
}

/* "cycle", "select", "recorder" or "timing". */
static bool
read_member_part(reader_t *reader, const token_t *token, ft_part_t *part)
{
	for (size_t p = 0; p < CM2_NITEMS(part_names); p++) {
		if (token_is(token, part_names[p])) {
			*part = (ft_part_t)p;
			return (true);
		}
	}
	return (refuse(reader, "unknown member part %.*s", (int)token->length,
	    token->start));
}

/*
 * "field=FIELD", "view" or "formed=FIELD,...". A view member copies the
 * view's member of its own name in every word, which is its one view
 * read.
 */
static bool
read_member_source(reader_t *reader, ft_member_t *member,
    const token_t *token)
{
	const char *list;
	size_t list_length, item_start;

	if (token_is(token, "view")) {
		member->source = FT_SOURCE_VIEW;
		memcpy(member->view_reads[0].member, member->name,
		    sizeof(member->name));
		member->nview_reads = 1;
		return (true);
	}
	if (token_starts(token, "field=")) {
		member->source = FT_SOURCE_FIELD;
		list = token->start + 6;
		list_length = token->length - 6;
	} else if (token_starts(token, "formed=")) {
		member->source = FT_SOURCE_FORMED;
		list = token->start + 7;
		list_length = token->length - 7;
	} else {
		return (refuse(reader, "member source %.*s is not field=, "
		    "view or formed=", (int)token->length, token->start));
	}
	if (list_length == 0)
		return (refuse(reader, "member %s reads no field",
		    member->name));

	item_start = 0;
	for (size_t i = 0; i <= list_length; i++) {
		if (i < list_length && list[i] != ',')
			continue;
		if (member->nfields == FT_MAX_FORMED)
			return (refuse(reader, "member %s reads more than %d "
			    "fields", member->name, FT_MAX_FORMED));
		if (!read_name(reader, list + item_start, i - item_start,
		    member->field_names[member->nfields]))
			return (false);
		member->nfields++;
		item_start = i + 1;
	}
	if (member->source == FT_SOURCE_FIELD && member->nfields != 1)
		return (refuse(reader, "member %s copies more than one field",
		    member->name));
	return (true);
}

/*
 * "view=READ,...", which only a formed member has: the members of the
 * datapath view its hook reads. The gate fields are resolved, and checked
 * against the member's formed= list, once the whole table is read.
 */
static bool
read_member_view_reads(reader_t *reader, ft_member_t *member,
    const token_t *token)
{
	const char *list = token->start + 5;
	size_t list_length = token->length - 5, item_start = 0;

	if (member->source != FT_SOURCE_FORMED)
		return (refuse(reader, "member %s: view= is for a formed member "
		    "only", member->name));
	for (size_t i = 0; i <= list_length; i++) {
		if (i < list_length && list[i] != ',')
			continue;
		if (member->nview_reads == FT_MAX_VIEW_READS)
			return (refuse(reader, "member %s reads more than %d "
			    "view members", member->name, FT_MAX_VIEW_READS));
		if (!read_view_read(reader, list + item_start, i - item_start,
		    &member->view_reads[member->nview_reads]))
			return (false);
		member->nview_reads++;
		item_start = i + 1;
	}
	return (true);
}

/*
 * One READ of a view= list: MEMBER, read in every word, or
 * MEMBER@FIELD+FIELD..., read only in a word in which one of the fields
 * is nonzero.
 */
static bool
read_view_read(reader_t *reader, const char *start, size_t length,
    ft_view_read_t *read)
{
	const char *at = memchr(start, '@', length);
	const char *gates;
	size_t member_length, gates_length, item_start;

	member_length = at != NULL ? (size_t)(at - start) : length;
	if (!is_member_name(start, member_length))
		return (refuse(reader, "bad view member %.*s",
		    (int)member_length, start));
	memcpy(read->member, start, member_length);
	read->member[member_length] = '\0';
	if (at == NULL)
		return (true);

	gates = at + 1;
	gates_length = length - member_length - 1;
	if (gates_length == 0)
		return (refuse(reader, "bad view read %.*s", (int)length,
		    start));
	item_start = 0;
	for (size_t i = 0; i <= gates_length; i++) {
		if (i < gates_length && gates[i] != '+')
			continue;
		if (read->ngates == FT_MAX_GATES)
			return (refuse(reader, "view read %.*s has more than %d "
			    "gate fields", (int)length, start, FT_MAX_GATES));
		if (!read_name(reader, gates + item_start, i - item_start,
		    read->gate_names[read->ngates]))
			return (false);
		read->ngates++;
		item_start = i + 1;
	}
	return (true);
}

/* "bits=BIT,...": names of the member's bits from bit 0 up. */
static bool
read_member_bits(reader_t *reader, ft_member_t *member, const token_t *token)
{
	const char *list = token->start + 5;
	size_t list_length = token->length - 5, item_start = 0;

	for (size_t i = 0; i <= list_length; i++) {
		size_t length = i - item_start;

		if (i < list_length && list[i] != ',')
			continue;
		if (member->nbits == FT_MAX_FIELD_WIDTH)
			return (refuse(reader, "member %s names more than %d "
			    "bits", member->name, FT_MAX_FIELD_WIDTH));
		if (!is_name(list + item_start, length))
			return (refuse(reader, "bad bit name %.*s",
			    (int)length, list + item_start));
		memcpy(member->bit_names[member->nbits], list + item_start,
		    length);
		member->bit_names[member->nbits][length] = '\0';
		member->nbits++;
		item_start = i + 1;
	}
	return (true);
}

/* The line holds count operands and then one "cite=" item. */
static bool
expect_cite_operand(reader_t *reader, size_t count)
{
	const token_t *last = &reader->tokens[reader->ntokens - 1];

	if (reader->ntokens != count + 2 || !token_starts(last, "cite="))
		return (refuse(reader, "expected %zu operands and a cite=",
		    count));
	return (note_cite(reader, last->start + 5, last->length - 5));
}

/* Keep a citation for finish() to check against the declared sources. */
static bool
note_cite(reader_t *reader, const char *start, size_t length)
{
	if (reader->ncites == FT_MAX_CITES)
		return (refuse(reader, "more than %d citations", FT_MAX_CITES));
	reader->cites[reader->ncites].start = start;
	reader->cites[reader->ncites].length = length;
	reader->cites[reader->ncites].line = reader->line;
	reader->ncites++;
	return (true);
}

/*
 * "FIELD:v,v,...". The values are checked before the name, as the
 * research reader checks them; the field is resolved by finish().
 */
static bool
read_selection(reader_t *reader, const char *start, size_t length,
    ft_selection_t *selection)
{
	const char *colon = memchr(start, ':', length);
	const char *values;
	size_t name_length, values_length, item_start;

	if (colon == NULL || colon + 1 == start + length)
		return (refuse(reader, "no values in %.*s", (int)length,
		    start));
	name_length = (size_t)(colon - start);
	values = colon + 1;
	values_length = length - name_length - 1;

	selection->nvalues = 0;
	item_start = 0;
	for (size_t i = 0; i <= values_length; i++) {
		uint32_t value;

		if (i < values_length && values[i] != ',')
			continue;
		if (!read_number(reader, values + item_start, i - item_start,
		    UINT32_MAX, &value))
			return (false);
		if (selection->nvalues == FT_MAX_VALUES)
			return (refuse(reader, "more than %d values in %.*s",
			    FT_MAX_VALUES, (int)name_length, start));
		selection->values[selection->nvalues++] = value;
		item_start = i + 1;
	}
	if (!read_name(reader, start, name_length, selection->field_name))
		return (false);
	selection->line = reader->line;
	selection->field = -1;
	/* The limits on fields and rules bound the selections. */
	reader->selections[reader->nselections++] = selection;
	return (true);
}

/*
 * A ticks= attribute: one to three decimal digits. Any other value leaves
 * the code without a length, which only CLK-CNTL's codes must have.
 */
static bool
parse_ticks(const char *start, size_t length, uint32_t *ticks)
{
	uint32_t value = 0;

	if (length == 0 || length > 3)
		return (false);
	for (size_t i = 0; i < length; i++) {
		if (start[i] < '0' || start[i] > '9')
			return (false);
		value = value * 10 + (uint32_t)(start[i] - '0');
	}
	*ticks = value;
	return (true);
}

/* One to ten decimal digits, at most max. */
static bool
read_number(reader_t *reader, const char *start, size_t length,
    uint64_t max, uint32_t *value)
{
	uint64_t number = 0;

	if (length == 0 || length > 10)
		return (refuse(reader, "bad number %.*s", (int)length, start));
	for (size_t i = 0; i < length; i++) {
		if (start[i] < '0' || start[i] > '9')
			return (refuse(reader, "bad number %.*s", (int)length,
			    start));
		number = number * 10 + (uint64_t)(start[i] - '0');
	}
	if (number > max)
		return (refuse(reader, "%llu is above %llu",
		    (unsigned long long)number, (unsigned long long)max));
	*value = (uint32_t)number;
	return (true);
}

/* An uppercase letter, a digit or "-". */
static bool
is_name_byte(char c)
{
	return ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-');
}

/* A name: an uppercase letter or digit, then up to 47 of those or "-". */
static bool
is_name(const char *start, size_t length)
{
	if (length == 0 || length > FT_NAME_MAX || start[0] == '-')
		return (false);
	for (size_t i = 0; i < length; i++) {
		if (!is_name_byte(start[i]))
			return (false);
	}
	return (true);
}

/*
 * A member name, of a bundle member or a view member: a lowercase letter,
 * then up to 47 lowercase letters, digits or "_".
 */
static bool
is_member_name(const char *start, size_t length)
{
	if (length == 0 || length > FT_NAME_MAX ||
	    start[0] < 'a' || start[0] > 'z')
		return (false);
	for (size_t i = 0; i < length; i++) {
		char c = start[i];

		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
		    c == '_'))
			return (false);
	}
	return (true);
}

static bool
read_name(reader_t *reader, const char *start, size_t length,
    char name[FT_NAME_MAX + 1])
{
	if (!is_name(start, length))
		return (refuse(reader, "bad name %.*s", (int)length, start));
	memcpy(name, start, length);
	name[length] = '\0';
	return (true);
}

/* "B" or "B-B", bits of the microword. */
static bool
read_bit_range(reader_t *reader, const token_t *token, uint8_t *first,
    uint8_t *last)
{
	const char *dash = memchr(token->start, '-', token->length);
	size_t first_length = dash != NULL ?
	    (size_t)(dash - token->start) : token->length;
	uint32_t first_bit, last_bit;

	if (!read_number(reader, token->start, first_length,
	    FT_WORD_BITS - 1, &first_bit))
		return (false);
	last_bit = first_bit;
	if (dash != NULL && !read_number(reader, dash + 1,
	    token->length - first_length - 1, FT_WORD_BITS - 1, &last_bit))
		return (false);
	if (last_bit < first_bit)
		return (refuse(reader, "empty bit range"));
	*first = (uint8_t)first_bit;
	*last = (uint8_t)last_bit;
	return (true);
}

/*
 * Each finding of a word comes from one rule: a zero rule for the same
 * bits as an earlier one, under the same selector, must share none of its
 * selector values, or a word would report the same reserved bits twice.
 */
static bool
refuse_repeated_zero_rule(reader_t *reader, const ft_zero_rule_t *rule)
{
	const ft_table_t *table = reader->table;
	const ft_selection_t *condition = &rule->condition;

	for (uint32_t v = 0; v < condition->nvalues; v++) {
		for (uint32_t r = 0; r < table->nzero_rules; r++) {
			const ft_zero_rule_t *earlier = &table->zero_rules[r];

			if (earlier->first != rule->first ||
			    earlier->last != rule->last ||
			    strcmp(earlier->condition.field_name,
			    condition->field_name) != 0)
				continue;
			for (uint32_t e = 0; e < earlier->condition.nvalues;
			    e++) {
				if (earlier->condition.values[e] ==
				    condition->values[v])
					return (refuse(reader, "zero rule for "
					    "bits %u-%u under %s %u repeats "
					    "line %u",
					    (unsigned int)rule->first,
					    (unsigned int)rule->last,
					    condition->field_name,
					    (unsigned int)condition->values[v],
					    earlier->line));
			}
		}
	}
	return (true);
}

/* The same for two requires rules on the same two fields. */
static bool
refuse_repeated_requires_rule(reader_t *reader,
    const ft_requires_rule_t *rule)
{
	const ft_table_t *table = reader->table;
	const ft_selection_t *premise = &rule->premise;

	for (uint32_t v = 0; v < premise->nvalues; v++) {
		for (uint32_t r = 0; r < table->nrequires_rules; r++) {
			const ft_requires_rule_t *earlier =
			    &table->requires_rules[r];

			if (strcmp(earlier->premise.field_name,
			    premise->field_name) != 0 ||
			    strcmp(earlier->consequence.field_name,
			    rule->consequence.field_name) != 0)
				continue;
			for (uint32_t e = 0; e < earlier->premise.nvalues;
			    e++) {
				if (earlier->premise.values[e] ==
				    premise->values[v])
					return (refuse(reader, "requires rule "
					    "for %s under %s %u repeats line "
					    "%u", rule->consequence.field_name,
					    premise->field_name,
					    (unsigned int)premise->values[v],
					    earlier->line));
			}
		}
	}
	return (true);
}

/*
 * The whole table has been read: close the last block, then resolve what
 * may have been named before its definition, in the research reader's
 * order (its finish: check_selections, check_member_fields, check_cites),
 * so a table with several faults gets the same first diagnostic from
 * both: the selections' fields, the members' fields, then the citations.
 */
static bool
finish(reader_t *reader)
{
	if (!close_block(reader))
		return (false);
	for (uint32_t s = 0; s < reader->nselections; s++) {
		if (!resolve_selection(reader, reader->selections[s]))
			return (false);
	}
	if (!resolve_members(reader))
		return (false);
	return (check_cites(reader));
}

static bool
resolve_selection(reader_t *reader, ft_selection_t *selection)
{
	const ft_field_t *field;
	int index;

	reader->line = selection->line;
	index = find_field(reader->table, selection->field_name);
	if (index < 0)
		return (refuse(reader, "undefined field %s",
		    selection->field_name));
	field = &reader->table->fields[index];
	for (uint32_t v = 0; v < selection->nvalues; v++) {
		if (selection->values[v] > ft_width_mask(field->width))
			return (refuse(reader, "a value is too wide for %s",
			    field->name));
	}
	selection->field = index;
	return (true);
}

/*
 * Each citation is a comma-separated list of references: ID or
 * ID:LOCATION, where ID is a declared source, or a bare LOCATION in the
 * source of the reference before it. Each item between commas is checked
 * by check_cite_reference().
 */
static bool
check_cites(reader_t *reader)
{
	for (uint32_t c = 0; c < reader->ncites; c++) {
		const cite_t *cite = &reader->cites[c];
		size_t item_start = 0;

		reader->line = cite->line;
		for (size_t i = 0; i <= cite->length; i++) {
			if (i < cite->length && cite->start[i] != ',')
				continue;
			if (!check_cite_reference(reader, cite,
			    cite->start + item_start, i - item_start,
			    item_start == 0))
				return (false);
			item_start = i + 1;
		}
	}
	return (true);
}

/*
 * One item of a citation. After the first item, an item that reads as a
 * location is one; read_source() refuses an ID that would read so, so
 * the 29 of "SEQSCH:sheet12,29" can only be a location. Any other item
 * is ID or ID:LOCATION, ID a declared source.
 */
static bool
check_cite_reference(reader_t *reader, const cite_t *cite, const char *item,
    size_t length, bool first)
{
	size_t id_length = 0;

	if (!first && is_cite_location(item, length))
		return (true);

	/* [A-Z0-9][A-Z0-9-]{0,47}, then optionally ":\S+". */
	while (id_length < length && is_name_byte(item[id_length]) &&
	    (item[id_length] != '-' || id_length > 0))
		id_length++;
	if (id_length == 0 || id_length > FT_NAME_MAX ||
	    (id_length < length && (item[id_length] != ':' ||
	    id_length + 1 == length)))
		return (refuse(reader, "bad citation %.*s", (int)cite->length,
		    cite->start));
	if (!is_declared_source(reader->table, item, id_length))
		return (refuse(reader, "cite of undeclared source %.*s",
		    (int)id_length, item));
	return (true);
}

/* Whether a source line declared the ID id[0..length). */
static bool
is_declared_source(const ft_table_t *table, const char *id, size_t length)
{
	for (uint32_t s = 0; s < table->nsources; s++) {
		const char *source = table->sources[s];

		if (strlen(source) == length && bcmp(source, id, length) == 0)
			return (true);
	}
	return (false);
}

/*
 * A bare location in a citation: 0x and hexadecimal digits, or decimal
 * digits.
 */
static bool
is_cite_location(const char *item, size_t length)
{
	if (length > 2 && item[0] == '0' && item[1] == 'x') {
		for (size_t k = 2; k < length; k++) {
			char h = item[k];

			if (!((h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') ||
			    (h >= 'A' && h <= 'F')))
				return (false);
		}
		return (true);
	}
	for (size_t k = 0; k < length; k++) {
		if (item[k] < '0' || item[k] > '9')
			return (false);
	}
	return (length > 0);
}

static bool
resolve_members(reader_t *reader)
{
	ft_table_t *table = reader->table;

	for (uint32_t m = 0; m < table->nmembers; m++) {
		ft_member_t *member = &table->members[m];

		reader->line = member->line;
		for (uint32_t i = 0; i < member->nfields; i++) {
			member->fields[i] = find_field(table,
			    member->field_names[i]);
			if (member->fields[i] < 0)
				return (refuse(reader, "member %s names "
				    "undefined field %s", member->name,
				    member->field_names[i]));
		}
		for (uint32_t r = 0; r < member->nview_reads; r++) {
			ft_view_read_t *read = &member->view_reads[r];

			for (uint32_t g = 0; g < read->ngates; g++) {
				read->gates[g] = find_field(table,
				    read->gate_names[g]);
				if (read->gates[g] < 0)
					return (refuse(reader, "member %s names "
					    "undefined field %s", member->name,
					    read->gate_names[g]));
			}
		}
	}
	return (true);
}

static int
find_field(const ft_table_t *table, const char *name)
{
	for (uint32_t f = 0; f < table->nfields; f++) {
		if (strcmp(table->fields[f].name, name) == 0)
			return ((int)f);
	}
	return (-1);
}

static bool
token_is(const token_t *token, const char *text)
{
	return (strlen(text) == token->length &&
	    bcmp(token->start, text, token->length) == 0);
}

static bool
token_starts(const token_t *token, const char *prefix)
{
	size_t length = strlen(prefix);

	return (token->length >= length &&
	    bcmp(token->start, prefix, length) == 0);
}

/* Record "TABLE:LINE: message" ("TABLE:end:" after reading); false. */
static bool
refuse(reader_t *reader, const char *format, ...)
{
	va_list arguments;

	va_start(arguments, format);
	(void)refuse_va(reader->path, reader->line, reader->error, format,
	    arguments);
	va_end(arguments);
	return (false);
}

static bool
refuse_at(const char *path, unsigned int line, ft_error_t *error,
    const char *format, ...)
{
	va_list arguments;

	va_start(arguments, format);
	(void)refuse_va(path, line, error, format, arguments);
	va_end(arguments);
	return (false);
}

static bool
refuse_va(const char *path, unsigned int line, ft_error_t *error,
    const char *format, va_list arguments)
{
	char message[FT_ERROR_MAX];

	(void)vsnprintf(message, sizeof(message), format, arguments);
	if (line == 0)
		(void)snprintf(error->message, sizeof(error->message),
		    "%s:end: %s", path, message);
	else
		(void)snprintf(error->message, sizeof(error->message),
		    "%s:%u: %s", path, line, message);
	return (false);
}

/* --- Checking ---------------------------------------------------------- */

bool
ft_check(const char *path, ft_table_t *table, ft_error_t *error)
{
	if (!check_fields(path, table, error))
		return (false);
	if (!check_conditions(path, table, error))
		return (false);
	if (!check_nesting(path, table, error))
		return (false);
	if (!check_tiling(path, table, error))
		return (false);
	if (!check_rules(path, table, error))
		return (false);
	if (!check_members(path, table, error))
		return (false);
	if (!check_field_members(path, table, error))
		return (false);
	if (!check_register_reads(path, table, error))
		return (false);
	return (collect_view_members(path, table, error));
}

/*
 * Each field lies in one 32-bit word, so it is extracted with one constant
 * shift and mask; an enum is at most 8 bits wide, so its defined-code
 * table has at most 256 entries; one 1-bit parity field exists; CLK-CNTL
 * exists, and every code of it gives its length in ticks.
 */
static bool
check_fields(const char *path, ft_table_t *table, ft_error_t *error)
{
	int clk_cntl = find_field(table, "CLK-CNTL");

	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];

		if (field->bit / 32 != (field->bit + field->width - 1) / 32)
			return (refuse_at(path, field->line, error,
			    "field %s crosses a 32-bit word boundary",
			    field->name));
		if (field->kind == FT_KIND_ENUM &&
		    field->width > FT_MAX_ENUM_WIDTH)
			return (refuse_at(path, field->line, error,
			    "enum field %s is wider than %d bits", field->name,
			    FT_MAX_ENUM_WIDTH));
		for (uint32_t c = 0; c < field->ncodes; c++) {
			for (uint32_t d = 0; d < c; d++) {
				if (strcmp(field->codes[c].name,
				    field->codes[d].name) == 0)
					return (refuse_at(path, field->line,
					    error, "field %s has two codes "
					    "named %s", field->name,
					    field->codes[c].name));
			}
		}
		if (field->kind != FT_KIND_PARITY)
			continue;
		if (field->width != 1)
			return (refuse_at(path, field->line, error,
			    "parity field %s is not 1 bit wide", field->name));
		if (table->parity_field >= 0)
			return (refuse_at(path, field->line, error,
			    "second parity field %s", field->name));
		table->parity_field = (int)f;
	}
	if (table->parity_field < 0)
		return (refuse_at(path, 0, error, "no parity field"));

	if (clk_cntl < 0)
		return (refuse_at(path, 0, error,
		    "the table defines no field CLK-CNTL"));
	if (table->fields[clk_cntl].kind != FT_KIND_ENUM ||
	    table->fields[clk_cntl].has_condition)
		return (refuse_at(path, table->fields[clk_cntl].line, error,
		    "CLK-CNTL is not an enum present in every word"));
	for (uint32_t c = 0; c < table->fields[clk_cntl].ncodes; c++) {
		const ft_code_t *code = &table->fields[clk_cntl].codes[c];

		if (!code->has_ticks || code->ticks < 1 || code->ticks > 255)
			return (refuse_at(path, table->fields[clk_cntl].line,
			    error, "CLK-CNTL code %s has no ticks= from 1 to "
			    "255", code->name));
	}
	table->clk_cntl_field = clk_cntl;
	return (true);
}

/*
 * Each field's member of microword_t is a valid C name, unique among the
 * fields' and other than "faults", the member that holds the word's
 * faults. The file-scope names the generated files declare are checked
 * by the generator as it emits them (check_declarations() in
 * microword-gen.c), so the names checked are the names declared.
 */
static bool
check_field_members(const char *path, const ft_table_t *table,
    ft_error_t *error)
{
	char members[FT_MAX_FIELDS][FT_NAME_MAX + 1];

	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];

		ft_lower_identifier(field->name, members[f]);
		if (members[f][0] < 'a' || members[f][0] > 'z' ||
		    is_c_keyword(members[f]) ||
		    strcmp(members[f], "faults") == 0)
			return (refuse_at(path, field->line, error,
			    "field %s does not make a valid member name %s",
			    field->name, members[f]));
		for (uint32_t g = 0; g < f; g++) {
			if (strcmp(members[f], members[g]) == 0)
				return (refuse_at(path, field->line, error,
				    "fields %s and %s make the same member "
				    "name %s", table->fields[g].name,
				    field->name, members[f]));
		}
	}
	return (true);
}

/*
 * A condition names its selector's values as a 32-bit set and is tested
 * by comparisons with the selector's decoded value, which must therefore
 * be decoded first: the selector is an enum of at most 5 bits that has no
 * condition itself.
 */
static bool
check_conditions(const char *path, const ft_table_t *table,
    ft_error_t *error)
{
	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];

		if (field->has_condition &&
		    !check_selector(path, table, &field->condition, error))
			return (false);
	}
	return (true);
}

static bool
check_selector(const char *path, const ft_table_t *table,
    const ft_selection_t *selection, ft_error_t *error)
{
	const ft_field_t *selector = &table->fields[selection->field];

	if (selector->kind != FT_KIND_ENUM)
		return (refuse_at(path, selection->line, error,
		    "condition on %s, which is not an enum", selector->name));
	if (selector->has_condition)
		return (refuse_at(path, selection->line, error,
		    "condition on %s, which has a condition itself",
		    selector->name));
	if (selector->width > FT_MAX_SELECTOR_WIDTH)
		return (refuse_at(path, selection->line, error,
		    "condition on %s, which is wider than %d bits",
		    selector->name, FT_MAX_SELECTOR_WIDTH));
	return (true);
}

/*
 * Two fields that can be present in the same word are disjoint or one
 * contains the other. Two fields cannot be present together only when
 * both are conditional on the same selector with disjoint value sets.
 */
static bool
check_nesting(const char *path, const ft_table_t *table, ft_error_t *error)
{
	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *later = &table->fields[f];
		unsigned int later_last = later->bit + later->width - 1u;

		for (uint32_t g = 0; g < f; g++) {
			const ft_field_t *earlier = &table->fields[g];
			unsigned int earlier_last =
			    earlier->bit + earlier->width - 1u;
			bool disjoint, nested;

			if (!can_be_present_together(earlier, later))
				continue;
			disjoint = later_last < earlier->bit ||
			    earlier_last < later->bit;
			nested = (earlier->bit <= later->bit &&
			    later_last <= earlier_last) ||
			    (later->bit <= earlier->bit &&
			    earlier_last <= later_last);
			if (!disjoint && !nested)
				return (refuse_at(path, later->line, error,
				    "field %s overlaps field %s without "
				    "nesting", later->name, earlier->name));
		}
	}
	return (true);
}

/*
 * The fields present in every word that no other such field contains
 * (the outermost ones) cover each of the 128 bits exactly once. Of two
 * fields with the same bits, the earlier one contains the later. No bit
 * can be covered twice: check_nesting() has made any two overlapping
 * fields present in every word nested, and of two nested fields only the
 * outer one is outermost. So the check looks for bits covered by none.
 */
static bool
check_tiling(const char *path, const ft_table_t *table, ft_error_t *error)
{
	bool covered[FT_WORD_BITS] = { false };

	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];
		bool outermost = !field->has_condition;

		for (uint32_t g = 0; outermost && g < table->nfields; g++) {
			if (g != f && !table->fields[g].has_condition &&
			    field_contains(table, g, f))
				outermost = false;
		}
		if (!outermost)
			continue;
		for (unsigned int b = field->bit;
		    b < (unsigned int)field->bit + field->width; b++)
			covered[b] = true;
	}
	for (unsigned int b = 0; b < FT_WORD_BITS; b++) {
		if (!covered[b])
			return (refuse_at(path, 0, error,
			    "bit %u is covered by no field present in every "
			    "word", b));
	}
	return (true);
}

/*
 * A zero rule's bits lie in one 32-bit word, so one constant mask tests
 * them, and its condition is a selector condition. A requires rule
 * compares two fields present in every word.
 */
static bool
check_rules(const char *path, const ft_table_t *table, ft_error_t *error)
{
	for (uint32_t r = 0; r < table->nzero_rules; r++) {
		const ft_zero_rule_t *rule = &table->zero_rules[r];

		if (rule->first / 32 != rule->last / 32)
			return (refuse_at(path, rule->line, error,
			    "zero rule for bits %u-%u crosses a 32-bit word "
			    "boundary", (unsigned int)rule->first,
			    (unsigned int)rule->last));
		if (!check_selector(path, table, &rule->condition, error))
			return (false);
	}
	for (uint32_t r = 0; r < table->nrequires_rules; r++) {
		const ft_requires_rule_t *rule = &table->requires_rules[r];
		const ft_field_t *premise = &table->fields[rule->premise.field];
		const ft_field_t *consequence =
		    &table->fields[rule->consequence.field];

		if (premise->has_condition || consequence->has_condition)
			return (refuse_at(path, rule->line, error,
			    "requires rule names %s, which is not present in "
			    "every word", premise->has_condition ?
			    premise->name : consequence->name));
	}
	return (true);
}

/*
 * Members: unique names that are valid C; exactly one select member and
 * at least one cycle and one timing member, so every generated structure
 * has members; a field= member as wide as its field; a formed= member
 * reading no field twice (the reader has seen that it reads at least one,
 * and a view member none); bit names no more than the width and
 * distinct; a recorder member with bit names; view reads that the hook
 * can make (check_view_reads()); and no comment delimiter in a member's
 * text. The generator checks the file-scope names members make as it
 * declares them.
 */
static bool
check_members(const char *path, const ft_table_t *table, ft_error_t *error)
{
	unsigned int counts[CM2_NITEMS(part_names)] = { 0 };

	for (uint32_t m = 0; m < table->nmembers; m++) {
		const ft_member_t *member = &table->members[m];

		counts[member->part]++;
		if (is_c_keyword(member->name) ||
		    strcmp(member->name, "fields") == 0)
			return (refuse_at(path, member->line, error,
			    "member name %s is not a valid C member name",
			    member->name));
		for (uint32_t n = 0; n < m; n++) {
			if (strcmp(table->members[n].name, member->name) == 0)
				return (refuse_at(path, member->line, error,
				    "member %s declared twice", member->name));
		}
		if (strstr(member->text, "/*") != NULL ||
		    strstr(member->text, "*/") != NULL)
			return (refuse_at(path, member->line, error,
			    "member %s: its text holds a comment delimiter",
			    member->name));

		switch (member->source) {
		case FT_SOURCE_FIELD:
			if (table->fields[member->fields[0]].width !=
			    member->width)
				return (refuse_at(path, member->line, error,
				    "member %s is %u bits wide, field %s %u",
				    member->name, (unsigned int)member->width,
				    member->field_names[0], (unsigned int)
				    table->fields[member->fields[0]].width));
			break;
		case FT_SOURCE_FORMED:
			for (uint32_t i = 0; i < member->nfields; i++) {
				for (uint32_t k = 0; k < i; k++) {
					if (member->fields[i] ==
					    member->fields[k])
						return (refuse_at(path,
						    member->line, error,
						    "member %s names field %s "
						    "twice", member->name,
						    member->field_names[i]));
				}
			}
			break;
		case FT_SOURCE_VIEW:
			break;
		}
		if (!check_view_reads(path, member, error))
			return (false);

		if (member->part == FT_PART_RECORDER && member->nbits == 0)
			return (refuse_at(path, member->line, error,
			    "recorder member %s has no bits=", member->name));
		if (member->nbits > member->width)
			return (refuse_at(path, member->line, error,
			    "member %s names %u bits but is %u bits wide",
			    member->name, (unsigned int)member->nbits,
			    (unsigned int)member->width));
		for (uint32_t i = 0; i < member->nbits; i++) {
			for (uint32_t k = 0; k < i; k++) {
				if (strcmp(member->bit_names[i],
				    member->bit_names[k]) == 0)
					return (refuse_at(path, member->line,
					    error, "member %s names bit %s "
					    "twice", member->name,
					    member->bit_names[i]));
			}
		}
	}

	if (counts[FT_PART_SELECT] != 1)
		return (refuse_at(path, 0, error,
		    "%u select members; exactly one is needed",
		    counts[FT_PART_SELECT]));
	if (counts[FT_PART_CYCLE] == 0)
		return (refuse_at(path, 0, error, "no cycle member"));
	if (counts[FT_PART_TIMING] == 0)
		return (refuse_at(path, 0, error, "no timing member"));
	return (true);
}

/*
 * A member's view reads name each view member once, with a valid C
 * member name, since the generated code names it as a member of
 * microword_datapath_t, and with a name none of its formed= fields has as
 * a C member, since the member's input structure holds both under their
 * names. Each gate field is one the hook reads, a field of
 * its formed= list, named once: the hook can only skip a read on a field
 * it tests, so a gate on any other field would claim a read the hook
 * cannot avoid.
 */
static bool
check_view_reads(const char *path, const ft_member_t *member,
    ft_error_t *error)
{
	for (uint32_t r = 0; r < member->nview_reads; r++) {
		const ft_view_read_t *read = &member->view_reads[r];

		if (is_c_keyword(read->member))
			return (refuse_at(path, member->line, error,
			    "view member %s is not a valid C member name",
			    read->member));
		for (uint32_t earlier = 0; earlier < r; earlier++) {
			if (strcmp(member->view_reads[earlier].member,
			    read->member) == 0)
				return (refuse_at(path, member->line, error,
				    "member %s reads view member %s twice",
				    member->name, read->member));
		}
		for (uint32_t f = 0; f < member->nfields; f++) {
			char field[FT_NAME_MAX + 1];

			ft_lower_identifier(member->field_names[f], field);
			if (strcmp(field, read->member) == 0)
				return (refuse_at(path, member->line, error,
				    "member %s reads field %s and view member "
				    "%s, one name in its input structure",
				    member->name, member->field_names[f],
				    read->member));
		}
		for (uint32_t g = 0; g < read->ngates; g++) {
			bool read_by_hook = false;

			for (uint32_t f = 0; f < member->nfields; f++) {
				if (member->fields[f] == read->gates[g])
					read_by_hook = true;
			}
			if (!read_by_hook)
				return (refuse_at(path, member->line, error,
				    "member %s gates view member %s on %s, "
				    "which its formed= list does not name",
				    member->name, read->member,
				    read->gate_names[g]));
			for (uint32_t earlier = 0; earlier < g; earlier++) {
				if (read->gates[earlier] == read->gates[g])
					return (refuse_at(path, member->line,
					    error, "member %s gates view member "
					    "%s on %s twice", member->name,
					    read->member, read->gate_names[g]));
			}
		}
	}
	return (true);
}

/*
 * A reads=registers field is at most 6 bits wide, so microword_reads()
 * can set the register its value names in a 64-bit set through a table
 * with an entry for every value the field can hold.
 *
 * It is also present in every word, as the register file's two address
 * fields, DP-A and DP-B, are (companion 2.6). microword_reads() reads the
 * decoded field without testing its presence, and a field absent from a
 * word decodes to 0, so a conditional field would add register 0 to the
 * read set of every word without it. The set would still be conservative,
 * but it would name a read the word does not make and so keep idle
 * skipping from proving a loop that never reads register 0. A conditional
 * register field would need a presence test in microword_reads(); without
 * one, the table is refused.
 *
 * A writes=registers field names the register a word's ALU writes, which
 * microword_written_register() returns; at most one field does, and it
 * must also read registers. So every register a word writes is in its
 * read set, which active skipping relies on: a slot whose read set holds
 * no varying register leaves every varying register as it found it.
 */
static bool
check_register_reads(const char *path, const ft_table_t *table,
    ft_error_t *error)
{
	const ft_field_t *writer = NULL;

	for (uint32_t f = 0; f < table->nfields; f++) {
		const ft_field_t *field = &table->fields[f];

		if (field->writes_registers) {
			if (writer != NULL)
				return (refuse_at(path, field->line, error,
				    "fields %s and %s both write registers",
				    writer->name, field->name));
			if (!field->reads_registers)
				return (refuse_at(path, field->line, error,
				    "field %s writes registers but does not "
				    "read them", field->name));
			writer = field;
		}
		if (!field->reads_registers)
			continue;
		if (field->width > FT_MAX_REGISTER_WIDTH)
			return (refuse_at(path, field->line, error,
			    "field %s reads registers but is wider than %d "
			    "bits", field->name, FT_MAX_REGISTER_WIDTH));
		if (field->has_condition)
			return (refuse_at(path, field->line, error,
			    "field %s reads registers but is not present in "
			    "every word", field->name));
	}
	return (true);
}

/*
 * The view members the members read, each once, in the order of their
 * first read, and each view read's index among them. The generated view
 * mask has a bit for each, in 32 bits.
 */
static bool
collect_view_members(const char *path, ft_table_t *table, ft_error_t *error)
{
	table->nview_members = 0;
	for (uint32_t m = 0; m < table->nmembers; m++) {
		ft_member_t *member = &table->members[m];

		for (uint32_t r = 0; r < member->nview_reads; r++) {
			ft_view_read_t *read = &member->view_reads[r];
			uint32_t v = 0;

			while (v < table->nview_members &&
			    strcmp(table->view_members[v], read->member) != 0)
				v++;
			if (v == table->nview_members) {
				if (v == FT_MAX_VIEW_MEMBERS)
					return (refuse_at(path, member->line,
					    error, "the table names more than "
					    "%d view members",
					    FT_MAX_VIEW_MEMBERS));
				memcpy(table->view_members[v], read->member,
				    sizeof(read->member));
				table->view_member_lines[v] = member->line;
				table->nview_members++;
			}
			read->view = v;
		}
	}
	return (true);
}

/* See check_nesting(). */
static bool
can_be_present_together(const ft_field_t *a, const ft_field_t *b)
{
	if (!a->has_condition || !b->has_condition ||
	    a->condition.field != b->condition.field)
		return (true);
	for (uint32_t i = 0; i < a->condition.nvalues; i++) {
		for (uint32_t k = 0; k < b->condition.nvalues; k++) {
			if (a->condition.values[i] == b->condition.values[k])
				return (true);
		}
	}
	return (false);
}

/* Field outer contains field inner; of equal fields, the earlier one. */
static bool
field_contains(const ft_table_t *table, uint32_t outer, uint32_t inner)
{
	const ft_field_t *o = &table->fields[outer];
	const ft_field_t *i = &table->fields[inner];

	if (o->bit == i->bit && o->width == i->width)
		return (outer < inner);
	return (o->bit <= i->bit &&
	    i->bit + i->width <= o->bit + o->width);
}

/* The keywords of C17 and C++17, and the names <stdbool.h> defines. */
static bool
is_c_keyword(const char *name)
{
	static const char *const keywords[] = {
		"alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand",
		"bitor", "bool", "break", "case", "catch", "char", "char16_t",
		"char32_t", "char8_t", "class", "compl", "concept", "const",
		"const_cast", "consteval", "constexpr", "constinit",
		"continue", "co_await", "co_return", "co_yield", "decltype",
		"default", "delete", "do", "double", "dynamic_cast", "else",
		"enum", "explicit", "export", "extern", "false", "float",
		"for", "friend", "goto", "if", "inline", "int", "long",
		"mutable", "namespace", "new", "noexcept", "not", "not_eq",
		"nullptr", "operator", "or", "or_eq", "private", "protected",
		"public", "register", "reinterpret_cast", "requires",
		"restrict", "return", "short", "signed", "sizeof", "static",
		"static_assert", "static_cast", "struct", "switch",
		"template", "this", "thread_local", "throw", "true", "try",
		"typedef", "typeid", "typename", "union", "unsigned", "using",
		"virtual", "void", "volatile", "wchar_t", "while", "xor",
		"xor_eq",
	};

	for (size_t i = 0; i < CM2_NITEMS(keywords); i++) {
		if (strcmp(keywords[i], name) == 0)
			return (true);
	}
	return (false);
}

/* --- Helpers shared with the generator ---------------------------------- */

bool
ft_field_present_at(const ft_field_t *field, uint32_t value)
{
	if (!field->has_condition)
		return (true);
	for (uint32_t v = 0; v < field->condition.nvalues; v++) {
		if (field->condition.values[v] == value)
			return (true);
	}
	return (false);
}

void
ft_lower_identifier(const char *name, char *out)
{
	size_t i;

	for (i = 0; name[i] != '\0' && i < FT_NAME_MAX; i++) {
		char c = name[i];

		if (c == '-')
			out[i] = '_';
		else if (c >= 'A' && c <= 'Z')
			out[i] = (char)(c - 'A' + 'a');
		else
			out[i] = c;
	}
	out[i] = '\0';
}

void
ft_upper_identifier(const char *name, char *out)
{
	size_t i;

	for (i = 0; name[i] != '\0' && i < FT_NAME_MAX; i++) {
		char c = name[i];

		if (c == '-')
			out[i] = '_';
		else if (c >= 'a' && c <= 'z')
			out[i] = (char)(c - 'a' + 'A');
		else
			out[i] = c;
	}
	out[i] = '\0';
}

const char *
ft_field_type(unsigned int width)
{
	if (width <= 8)
		return ("uint8_t");
	if (width <= 16)
		return ("uint16_t");
	return ("uint32_t");
}

const char *
ft_member_type(unsigned int width)
{
	if (width == 1)
		return ("bool");
	return (ft_field_type(width));
}

uint32_t
ft_width_mask(unsigned int width)
{
	if (width >= 32)
		return (UINT32_MAX);
	return ((UINT32_C(1) << width) - 1);
}

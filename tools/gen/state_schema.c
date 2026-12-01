/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The state schema's reader: one pass over the lines of a schema file
 * builds the model of state_schema.h.
 *
 * Each line is checked for its bytes and length, its comment cut off and
 * its words split in place in the reader's own copy of the file, so the
 * model's names point into that copy. A line is one directive; the
 * directive's handler checks everything one line decides and resolves
 * the names it gives against the declarations above it, which is why an
 * owner can only nest an owner declared before it. Two names wait for
 * their owner to end: unless=, which may name a field below, and the
 * check that every member has a means text.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/cdefs.h>

#include "state_schema.h"

/* A line of SS_MAX_LINE bytes has at most this many words. */
#define MAX_WORDS		(SS_MAX_LINE / 2 + 1)

/*
 * The reader's state while it walks the lines. means_target is where a
 * means line's text goes: the text of the owner, field or member on the
 * line above, or NULL when the line above is none of them.
 */
typedef struct reader {
	const char	*path;
	ss_schema_t	*schema;
	ss_error_t	*error;
	unsigned int	 line;
	char		*words[MAX_WORDS];
	uint32_t	 word_count;
	char		*rest;		/* the line after its first word */
	const char	**means_target;
	size_t		 means_used;
	size_t		 means_capacity;
	uint32_t	 owner;		/* the current owner, or SS_NONE */
	uint32_t	 enumeration;	/* the current one, or SS_NONE */
} reader_t;

/* One attribute of a line: key=value, or a bare key with value NULL. */
typedef struct attribute {
	const char	*key;
	const char	*value;
} attribute_t;

static bool	read_line(reader_t *reader, char *line, size_t length);
static bool	split_words(reader_t *reader, char *line);
static bool	read_directive(reader_t *reader);
static bool	read_output(reader_t *reader);
static bool	read_owning(reader_t *reader);
static bool	read_header(reader_t *reader, const char **headers,
		    uint32_t *count);
static bool	read_context(reader_t *reader);
static bool	read_enum(reader_t *reader);
static bool	read_value(reader_t *reader);
static bool	read_owner(reader_t *reader);
static bool	read_owner_attribute(reader_t *reader, ss_owner_t *owner,
		    const attribute_t *attribute);
static bool	read_hooks(reader_t *reader, ss_owner_t *owner,
		    const char *list);
static bool	read_reset(reader_t *reader);
static bool	member_name_taken(const reader_t *reader, const char *name);
static bool	read_field(reader_t *reader);
static bool	read_kind(reader_t *reader, ss_field_t *field,
		    const char *kind);
static bool	read_field_attribute(reader_t *reader, ss_field_t *field,
		    const attribute_t *attribute);
static bool	read_bound(reader_t *reader, ss_field_t *field,
		    const char *key, const char *text);
static bool	read_rule(reader_t *reader, ss_field_t *field,
		    const char *reset_kind, const char *text);
static bool	check_field(reader_t *reader, ss_field_t *field);
static bool	check_value(reader_t *reader, const ss_field_t *field,
		    const ss_value_t *value, const char *what);
static bool	value_is_zero(const ss_value_t *value);
static uint64_t	kind_largest(const ss_schema_t *schema,
		    const ss_field_t *field);
static bool	read_member(reader_t *reader);
static bool	read_member_attribute(reader_t *reader, ss_member_t *member,
		    const attribute_t *attribute);
static bool	read_means(reader_t *reader);
static bool	end_owner(reader_t *reader);
static bool	end_schema(reader_t *reader);
static bool	parse_attributes(reader_t *reader, uint32_t first,
		    attribute_t *attributes, uint32_t *count);
static bool	parse_name(reader_t *reader, const char *text,
		    const char *what);
static bool	parse_quantity(reader_t *reader, const char *text,
		    const char *what, ss_quantity_t *quantity);
static bool	parse_number(const char *text, uint64_t *number);
static bool	parse_value(reader_t *reader, const ss_field_t *field,
		    const char *text, ss_value_t *value);
static bool	parse_ctype(reader_t *reader, const char *text,
		    bool pointer_allowed);
static bool	parse_header(reader_t *reader, const char *text);
static bool	is_name(const char *text);
static bool	is_constant(const char *text);
static bool	is_keyword(const char *name);
static uint32_t	known_ctype_width(const char *ctype);
static bool	declared_name_taken(const ss_schema_t *schema,
		    const char *name);
static uint32_t	find_enum(const ss_schema_t *schema, const char *name);
static uint32_t	find_owner(const ss_schema_t *schema, const char *name);
static uint32_t	bits_for(uint64_t largest);
static bool	refuse(reader_t *reader, const char *format, ...)
		    CM2_PRINTFLIKE(2, 3);
static bool	refuse_at(reader_t *reader, unsigned int line,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
static bool	vrefuse_at(reader_t *reader, unsigned int line,
		    const char *format, va_list arguments)
		    CM2_PRINTFLIKE(3, 0);

bool
ss_read(const char *path, const char *text, size_t length,
    ss_schema_t *schema, ss_error_t *error)
{
	reader_t reader = {
		.path = path,
		.schema = schema,
		.error = error,
		.owner = SS_NONE,
		.enumeration = SS_NONE,
	};
	size_t lines = 1, start = 0;

	bzero(schema, sizeof(*schema));
	error->message[0] = '\0';
	if (length > SS_MAX_BYTES)
		return (refuse_at(&reader, 0, "longer than %d bytes",
		    SS_MAX_BYTES));

	/*
	 * The model points into this copy, and the means texts, which join
	 * the lines of one description, fit in as many bytes as the file.
	 * Every field or member has a line of its own, and a file of more
	 * lines than the limit is refused at the line past it, so that many
	 * entries suffice.
	 */
	for (size_t i = 0; i < length && lines <= SS_MAX_LINES; i++) {
		if (text[i] == '\n')
			lines++;
	}
	schema->text = malloc(length + 1);
	schema->means_text = malloc(length + 1);
	schema->fields = calloc(lines, sizeof(schema->fields[0]));
	schema->members = calloc(lines, sizeof(schema->members[0]));
	schema->enums = calloc(SS_MAX_ENUMS, sizeof(schema->enums[0]));
	if (schema->text == NULL || schema->means_text == NULL ||
	    schema->fields == NULL || schema->members == NULL ||
	    schema->enums == NULL)
		return (refuse_at(&reader, 0, "out of memory"));
	bcopy(text, schema->text, length);
	schema->text[length] = '\0';
	reader.means_capacity = length + 1;

	for (size_t i = 0; i <= length; i++) {
		if (i < length && schema->text[i] != '\n')
			continue;
		if (i == length && start == length)
			break;
		reader.line++;
		if (reader.line > SS_MAX_LINES)
			return (refuse(&reader, "more than %d lines",
			    SS_MAX_LINES));
		schema->text[i] = '\0';
		if (!read_line(&reader, schema->text + start, i - start))
			return (false);
		start = i + 1;
	}
	schema->line_count = reader.line;
	return (end_schema(&reader));
}

void
ss_free(ss_schema_t *schema)
{
	free(schema->text);
	free(schema->means_text);
	free(schema->fields);
	free(schema->members);
	free(schema->enums);
	bzero(schema, sizeof(*schema));
}

bool
ss_quantity_is_number(ss_quantity_t quantity)
{
	return (quantity.constant == NULL);
}

uint64_t
ss_width_max(uint32_t width)
{
	if (width >= 64)
		return (UINT64_MAX);
	return ((UINT64_C(1) << width) - 1);
}

uint32_t
ss_encoded_bytes(const ss_field_t *field)
{
	return ((field->width + 7) / 8);
}

bool
ss_owner_is_public(const ss_owner_t *owner)
{
	return (owner->form != SS_FORM_PRIVATE);
}

uint32_t
ss_find_field(const ss_schema_t *schema, uint32_t owner, const char *name)
{
	const ss_owner_t *declaring = &schema->owners[owner];

	for (uint32_t i = 0; i < declaring->field_count; i++) {
		uint32_t f = declaring->first_field + i;

		if (strcmp(schema->fields[f].name, name) == 0)
			return (f);
	}
	return (SS_NONE);
}

/*
 * Check one line's bytes, cut its comment and surrounding blanks, and
 * read the directive it holds; an empty line holds none.
 */
static bool
read_line(reader_t *reader, char *line, size_t length)
{
	char *comment;

	if (length > SS_MAX_LINE)
		return (refuse(reader, "longer than %d bytes", SS_MAX_LINE));
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)line[i];

		if (byte != '\t' && (byte < 0x20 || byte > 0x7e))
			return (refuse(reader, "a byte 0x%02x that is not "
			    "printable ASCII", byte));
	}

	comment = strchr(line, '#');
	if (comment != NULL)
		*comment = '\0';
	if (!split_words(reader, line))
		return (false);
	if (reader->word_count == 0)
		return (true);
	return (read_directive(reader));
}

/*
 * Split the line at blanks, in place. rest keeps the text after the
 * first word with its own spacing, for a means line, so it is taken
 * before the words after the first are cut apart.
 */
static bool
split_words(reader_t *reader, char *line)
{
	char *cursor = line;
	size_t end;

	reader->word_count = 0;
	reader->rest = NULL;
	for (;;) {
		while (*cursor == ' ' || *cursor == '\t')
			cursor++;
		if (*cursor == '\0')
			break;
		if (reader->word_count == 1) {
			/* The rest of the line, without trailing blanks. */
			reader->rest = cursor;
			end = strlen(cursor);
			while (end > 0 && (cursor[end - 1] == ' ' ||
			    cursor[end - 1] == '\t'))
				end--;
			if (strcmp(reader->words[0], "means") == 0) {
				cursor[end] = '\0';
				return (true);
			}
		}
		reader->words[reader->word_count++] = cursor;
		while (*cursor != '\0' && *cursor != ' ' && *cursor != '\t')
			cursor++;
		if (*cursor != '\0')
			*cursor++ = '\0';
	}
	return (true);
}

static bool
read_directive(reader_t *reader)
{
	const char *directive = reader->words[0];

	if (strcmp(directive, "means") == 0)
		return (read_means(reader));

	/* Only the line right above a means line can be described by it. */
	reader->means_target = NULL;
	if (strcmp(directive, "output") == 0)
		return (read_output(reader));
	if (strcmp(directive, "owning") == 0)
		return (read_owning(reader));
	if (strcmp(directive, "include") == 0)
		return (read_header(reader, reader->schema->includes,
		    &reader->schema->include_count));
	if (strcmp(directive, "uses") == 0)
		return (read_header(reader, reader->schema->uses,
		    &reader->schema->use_count));
	if (strcmp(directive, "context") == 0)
		return (read_context(reader));
	if (strcmp(directive, "enum") == 0)
		return (read_enum(reader));
	if (strcmp(directive, "value") == 0)
		return (read_value(reader));
	if (strcmp(directive, "owner") == 0)
		return (read_owner(reader));
	if (strcmp(directive, "reset") == 0)
		return (read_reset(reader));
	if (strcmp(directive, "field") == 0)
		return (read_field(reader));
	if (strcmp(directive, "member") == 0)
		return (read_member(reader));
	return (refuse(reader, "unknown directive %s", directive));
}

/* Whether path ends in suffix. */
static bool
ends_with(const char *path, const char *suffix)
{
	size_t length = strlen(path), suffix_length = strlen(suffix);

	return (length > suffix_length &&
	    strcmp(path + length - suffix_length, suffix) == 0);
}

/*
 * output TYPES FUNCTIONS [SOURCE] [PRIVATE-INCLUDE]: the two headers,
 * then the source, ending in .c, and the private include, ending in
 * .inc, each named or not by what the owners need (end_schema()), so
 * the suffix says which file a third word is.
 */
static bool
read_output(reader_t *reader)
{
	ss_schema_t *schema = reader->schema;

	if (schema->output_line != 0)
		return (refuse(reader, "a second output line"));
	if (reader->word_count < 3 || reader->word_count > 5)
		return (refuse(reader, "output names two to four files"));
	for (uint32_t i = 1; i < reader->word_count; i++) {
		const char *path = reader->words[i];
		ss_output_t slot;

		if (!parse_header(reader, path))
			return (false);
		for (uint32_t j = 1; j < i; j++) {
			if (strcmp(path, reader->words[j]) == 0)
				return (refuse(reader, "output names %s "
				    "twice", path));
		}
		if (i <= 2)
			slot = i == 1 ? SS_OUTPUT_TYPES : SS_OUTPUT_FUNCTIONS;
		else if (ends_with(path, ".c") &&
		    schema->outputs[SS_OUTPUT_SOURCE] == NULL &&
		    schema->outputs[SS_OUTPUT_PRIVATE] == NULL)
			slot = SS_OUTPUT_SOURCE;
		else if (ends_with(path, ".inc") &&
		    schema->outputs[SS_OUTPUT_PRIVATE] == NULL)
			slot = SS_OUTPUT_PRIVATE;
		else
			return (refuse(reader, "output's files after the two "
			    "headers are a source ending in .c, then a "
			    "private include ending in .inc, not %s", path));
		schema->outputs[slot] = path;
	}
	schema->output_line = reader->line;
	return (true);
}

/*
 * The owning file of the private owners: the one C file that includes
 * the private include, which make check-generated holds it to.
 */
static bool
read_owning(reader_t *reader)
{
	ss_schema_t *schema = reader->schema;

	if (schema->owning_line != 0)
		return (refuse(reader, "a second owning line"));
	if (reader->word_count != 2)
		return (refuse(reader, "owning names one file"));
	if (!parse_header(reader, reader->words[1]))
		return (false);
	schema->owning = reader->words[1];
	schema->owning_line = reader->line;
	return (true);
}

static bool
read_header(reader_t *reader, const char **headers, uint32_t *count)
{
	if (reader->word_count != 2)
		return (refuse(reader, "%s names one header",
		    reader->words[0]));
	if (!parse_header(reader, reader->words[1]))
		return (false);
	if (*count == SS_MAX_HEADERS)
		return (refuse(reader, "more than %d %s lines",
		    SS_MAX_HEADERS, reader->words[0]));
	headers[(*count)++] = reader->words[1];
	return (true);
}

static bool
read_context(reader_t *reader)
{
	if (reader->schema->context != NULL)
		return (refuse(reader, "a second context line"));
	if (reader->word_count != 2)
		return (refuse(reader, "context names one C type"));
	if (!parse_ctype(reader, reader->words[1], false))
		return (false);
	reader->schema->context = reader->words[1];
	return (true);
}

static bool
read_enum(reader_t *reader)
{
	ss_schema_t *schema = reader->schema;
	attribute_t attribute;
	ss_enum_t *enumeration;
	uint32_t attribute_count;

	if (!end_owner(reader))
		return (false);
	reader->enumeration = SS_NONE;
	if (reader->word_count != 3)
		return (refuse(reader, "enum takes a name and prefix="));
	if (!parse_name(reader, reader->words[1], "enumeration"))
		return (false);
	if (declared_name_taken(schema, reader->words[1]))
		return (refuse(reader, "%s is declared twice",
		    reader->words[1]));
	if (!parse_attributes(reader, 2, &attribute, &attribute_count))
		return (false);
	if (strcmp(attribute.key, "prefix") != 0 || attribute.value == NULL)
		return (refuse(reader, "enum takes a name and prefix="));
	if (!is_constant(attribute.value))
		return (refuse(reader, "prefix=%s is not an uppercase C name",
		    attribute.value));
	if (schema->enum_count == SS_MAX_ENUMS)
		return (refuse(reader, "more than %d enumerations",
		    SS_MAX_ENUMS));

	enumeration = &schema->enums[schema->enum_count];
	enumeration->name = reader->words[1];
	enumeration->prefix = attribute.value;
	enumeration->line = reader->line;
	schema->declarations[schema->declaration_count++] =
	    (ss_declaration_t){ .is_owner = false,
	    .index = schema->enum_count };
	reader->enumeration = schema->enum_count++;
	return (true);
}

static bool
read_value(reader_t *reader)
{
	ss_enum_t *enumeration;

	if (reader->enumeration == SS_NONE)
		return (refuse(reader, "a value line outside an enumeration"));
	enumeration = &reader->schema->enums[reader->enumeration];
	if (reader->word_count != 2)
		return (refuse(reader, "value takes a name"));
	if (!parse_name(reader, reader->words[1], "value"))
		return (false);
	for (uint32_t i = 0; i < enumeration->value_count; i++) {
		if (strcmp(enumeration->values[i], reader->words[1]) == 0)
			return (refuse(reader, "value %s is declared twice",
			    reader->words[1]));
	}
	if (enumeration->value_count == SS_MAX_VALUES)
		return (refuse(reader, "more than %d values in %s",
		    SS_MAX_VALUES, enumeration->name));
	enumeration->values[enumeration->value_count] = reader->words[1];
	enumeration->value_lines[enumeration->value_count] = reader->line;
	enumeration->value_count++;
	return (true);
}

static bool
read_owner(reader_t *reader)
{
	ss_schema_t *schema = reader->schema;
	attribute_t attributes[MAX_WORDS];
	uint32_t attribute_count;
	ss_owner_t *owner;

	if (!end_owner(reader))
		return (false);
	reader->enumeration = SS_NONE;
	if (reader->word_count < 2)
		return (refuse(reader, "owner takes a name"));
	if (!parse_name(reader, reader->words[1], "owner"))
		return (false);
	if (declared_name_taken(schema, reader->words[1]))
		return (refuse(reader, "%s is declared twice",
		    reader->words[1]));
	if (schema->owner_count == SS_MAX_OWNERS)
		return (refuse(reader, "more than %d owners", SS_MAX_OWNERS));
	if (!parse_attributes(reader, 2, attributes, &attribute_count))
		return (false);

	owner = &schema->owners[schema->owner_count];
	owner->name = reader->words[1];
	owner->line = reader->line;
	owner->form = SS_FORM_GENERATED;
	owner->first_field = schema->field_count;
	owner->first_member = schema->member_count;
	for (uint32_t i = 0; i < attribute_count; i++) {
		if (!read_owner_attribute(reader, owner, &attributes[i]))
			return (false);
	}
	if (owner->restore && owner->form == SS_FORM_PRIVATE)
		return (refuse(reader, "restore on a private owner, which "
		    "its owning file restores"));
	if (owner->form == SS_FORM_PRIVATE)
		schema->has_private = true;

	schema->declarations[schema->declaration_count++] =
	    (ss_declaration_t){ .is_owner = true,
	    .index = schema->owner_count };
	reader->owner = schema->owner_count++;
	reader->means_target = &owner->means;
	return (true);
}

static bool
read_owner_attribute(reader_t *reader, ss_owner_t *owner,
    const attribute_t *attribute)
{
	if (strcmp(attribute->key, "struct") == 0) {
		if (attribute->value == NULL)
			return (refuse(reader, "struct= takes a form"));
		if (strcmp(attribute->value, "generated") == 0)
			owner->form = SS_FORM_GENERATED;
		else if (strcmp(attribute->value, "private") == 0)
			owner->form = SS_FORM_PRIVATE;
		else if (strcmp(attribute->value, "declared") == 0)
			owner->form = SS_FORM_DECLARED;
		else
			return (refuse(reader, "unknown form struct=%s",
			    attribute->value));
		return (true);
	}
	if (strcmp(attribute->key, "hooks") == 0) {
		if (attribute->value == NULL)
			return (refuse(reader, "hooks= takes a list"));
		return (read_hooks(reader, owner, attribute->value));
	}
	if (strcmp(attribute->key, "restore") == 0) {
		if (attribute->value != NULL)
			return (refuse(reader, "restore takes no value"));
		owner->restore = true;
		return (true);
	}
	return (refuse(reader, "unknown owner attribute %s", attribute->key));
}

/* hooks=relations,reset,live: any of the three, each once. */
static bool
read_hooks(reader_t *reader, ss_owner_t *owner, const char *list)
{
	static const struct {
		const char	*name;
		uint32_t	 bit;
	} hooks[] = {
		{ "relations", SS_HOOK_RELATIONS },
		{ "reset", SS_HOOK_RESET },
		{ "live", SS_HOOK_LIVE },
	};
	const char *cursor = list;

	for (;;) {
		size_t length = strcspn(cursor, ",");
		uint32_t bit = 0;

		for (size_t i = 0; i < CM2_NITEMS(hooks); i++) {
			if (strlen(hooks[i].name) == length &&
			    strncmp(hooks[i].name, cursor, length) == 0)
				bit = hooks[i].bit;
		}
		if (bit == 0)
			return (refuse(reader, "unknown hook '%.*s' in hooks=",
			    (int)length, cursor));
		if ((owner->hooks & bit) != 0)
			return (refuse(reader, "hook %.*s named twice",
			    (int)length, cursor));
		owner->hooks |= bit;
		if (cursor[length] == '\0')
			return (true);
		cursor += length + 1;
	}
}

static bool
read_reset(reader_t *reader)
{
	ss_owner_t *owner;

	if (reader->owner == SS_NONE)
		return (refuse(reader, "a reset line outside an owner"));
	owner = &reader->schema->owners[reader->owner];
	if (reader->word_count != 2)
		return (refuse(reader, "reset takes a name"));
	if (!parse_name(reader, reader->words[1], "reset kind"))
		return (false);
	for (uint32_t i = 0; i < owner->reset_count; i++) {
		if (strcmp(owner->reset_kinds[i], reader->words[1]) == 0)
			return (refuse(reader, "reset kind %s is declared "
			    "twice", reader->words[1]));
	}
	if (owner->reset_count == SS_MAX_RESET_KINDS)
		return (refuse(reader, "more than %d reset kinds in %s",
		    SS_MAX_RESET_KINDS, owner->name));
	owner->reset_kinds[owner->reset_count] = reader->words[1];
	owner->reset_lines[owner->reset_count] = reader->line;
	owner->reset_count++;
	return (true);
}

/* Whether name is taken by a field or member of the current owner. */
static bool
member_name_taken(const reader_t *reader, const char *name)
{
	const ss_schema_t *schema = reader->schema;
	const ss_owner_t *owner = &schema->owners[reader->owner];

	if (ss_find_field(schema, reader->owner, name) != SS_NONE)
		return (true);
	for (uint32_t i = 0; i < owner->member_count; i++) {
		if (strcmp(schema->members[owner->first_member + i].name,
		    name) == 0)
			return (true);
	}
	return (false);
}

/*
 * field NAME KIND attributes: the kind first, since the attributes
 * allowed and the bounds of every value depend on it, then each
 * attribute, then the checks that need the whole line.
 */
static bool
read_field(reader_t *reader)
{
	ss_schema_t *schema = reader->schema;
	attribute_t attributes[MAX_WORDS];
	uint32_t attribute_count;
	ss_field_t *field;
	ss_owner_t *owner;
	bool role_given = false;

	if (reader->owner == SS_NONE)
		return (refuse(reader, "a field line outside an owner"));
	owner = &schema->owners[reader->owner];
	if (reader->word_count < 3)
		return (refuse(reader, "field takes a name and a kind"));
	if (!parse_name(reader, reader->words[1], "field"))
		return (false);
	if (member_name_taken(reader, reader->words[1]))
		return (refuse(reader, "%s is declared twice in %s",
		    reader->words[1], owner->name));
	if (owner->field_count == SS_MAX_FIELDS)
		return (refuse(reader, "more than %d fields in %s",
		    SS_MAX_FIELDS, owner->name));
	if (!parse_attributes(reader, 3, attributes, &attribute_count))
		return (false);

	field = &schema->fields[schema->field_count];
	field->name = reader->words[1];
	field->line = reader->line;
	field->owner = reader->owner;
	field->count.number = 1;
	field->length = SS_NONE;
	field->unless = SS_NONE;
	field->enum_index = SS_NONE;
	field->nested = SS_NONE;
	if (!read_kind(reader, field, reader->words[2]))
		return (false);
	for (uint32_t i = 0; i < attribute_count; i++) {
		if (strcmp(attributes[i].key, "role") == 0)
			role_given = true;
		if (!read_field_attribute(reader, field, &attributes[i]))
			return (false);
	}
	if (!role_given)
		return (refuse(reader, "field %s has no role=", field->name));
	if (!check_field(reader, field))
		return (false);

	schema->field_count++;
	owner->field_count++;
	reader->means_target = &field->means;
	return (true);
}

/* The kind, with the bounds it gives when no max= or mask= narrows them. */
static bool
read_kind(reader_t *reader, ss_field_t *field, const char *kind)
{
	const ss_schema_t *schema = reader->schema;
	uint64_t number;

	if (strcmp(kind, "bool") == 0) {
		field->kind = SS_KIND_BOOL;
		field->width = 1;
	} else if (strcmp(kind, "prov") == 0) {
		field->kind = SS_KIND_PROV;
		reader->schema->has_prov = true;
	} else if (strcmp(kind, "record") == 0) {
		field->kind = SS_KIND_RECORD;
		reader->schema->has_record = true;
	} else if (kind[0] == 'u' && kind[1] >= '0' && kind[1] <= '9') {
		if (!parse_number(kind + 1, &number) || number < 1 ||
		    number > 64)
			return (refuse(reader, "kind %s: N is from 1 to 64",
			    kind));
		field->kind = SS_KIND_UINT;
		field->width = (uint32_t)number;
	} else if (strncmp(kind, "bytes:", 6) == 0) {
		if (!parse_number(kind + 6, &number) || number < 1 ||
		    number > SS_MAX_BYTES_LENGTH)
			return (refuse(reader, "kind %s: N is from 1 to %d",
			    kind, SS_MAX_BYTES_LENGTH));
		field->kind = SS_KIND_BYTES;
		field->width = (uint32_t)number;
	} else if (strncmp(kind, "enum:", 5) == 0) {
		field->enum_index = find_enum(schema, kind + 5);
		if (field->enum_index == SS_NONE)
			return (refuse(reader, "kind %s names no enumeration "
			    "above", kind));
		field->kind = SS_KIND_ENUM;
		if (schema->enums[field->enum_index].value_count == 0)
			return (refuse(reader, "enumeration %s has no values",
			    kind + 5));
		field->width = bits_for(
		    schema->enums[field->enum_index].value_count - 1);
	} else if (strncmp(kind, "owner:", 6) == 0) {
		field->nested = find_owner(schema, kind + 6);
		if (field->nested == SS_NONE || field->nested == reader->owner)
			return (refuse(reader, "kind %s names no owner above "
			    "this one", kind));
		field->kind = SS_KIND_OWNER;
	} else {
		return (refuse(reader, "unknown kind %s", kind));
	}

	switch (field->kind) {
	case SS_KIND_ENUM:
		field->maximum.number =
		    schema->enums[field->enum_index].value_count - 1;
		field->mask.number = ss_width_max(field->width);
		break;
	case SS_KIND_UINT:
	case SS_KIND_BOOL:
		field->maximum.number = ss_width_max(field->width);
		field->mask.number = field->maximum.number;
		break;
	case SS_KIND_BYTES:
	case SS_KIND_PROV:
	case SS_KIND_RECORD:
	case SS_KIND_OWNER:
		break;
	}
	return (true);
}

static bool
read_field_attribute(reader_t *reader, ss_field_t *field,
    const attribute_t *attribute)
{
	const char *key = attribute->key, *value = attribute->value;
	bool integer = field->kind == SS_KIND_UINT ||
	    field->kind == SS_KIND_ENUM;

	/* The bare attributes. */
	if (strcmp(key, "check") == 0 || strcmp(key, "live") == 0) {
		if (value != NULL)
			return (refuse(reader, "%s takes no value", key));
		if (strcmp(key, "check") == 0)
			field->check = true;
		else
			field->live = true;
		return (true);
	}

	if (value == NULL)
		return (refuse(reader, "%s takes a value", key));
	if (strcmp(key, "role") == 0) {
		if (strcmp(value, "canonical") == 0)
			field->role = SS_ROLE_CANONICAL;
		else if (strcmp(value, "parameter") == 0)
			field->role = SS_ROLE_PARAMETER;
		else if (strcmp(value, "transient") == 0)
			field->role = SS_ROLE_TRANSIENT;
		else
			return (refuse(reader, "unknown role %s", value));
		return (true);
	}
	if (strcmp(key, "count") == 0) {
		if (!parse_quantity(reader, value, "count", &field->count))
			return (false);
		if (ss_quantity_is_number(field->count) &&
		    (field->count.number < 1 ||
		    field->count.number > UINT32_MAX))
			return (refuse(reader, "count=%s is not from 1 to "
			    "2^32 - 1", value));
		field->array = true;
		return (true);
	}
	if (strcmp(key, "ctype") == 0) {
		if (!integer && field->kind != SS_KIND_BYTES)
			return (refuse(reader, "ctype= on a field that is no "
			    "uN, enum or bytes"));
		if (!parse_ctype(reader, value, false))
			return (false);
		field->ctype = value;
		return (true);
	}
	if (strcmp(key, "max") == 0 || strcmp(key, "mask") == 0)
		return (read_bound(reader, field, key, value));
	if (strcmp(key, "length") == 0) {
		field->length = ss_find_field(reader->schema, reader->owner,
		    value);
		if (field->length == SS_NONE)
			return (refuse(reader, "length=%s names no field "
			    "above", value));
		return (true);
	}
	if (strcmp(key, "unless") == 0) {
		if (!parse_name(reader, value, "unless= field"))
			return (false);
		field->unless_name = value;
		return (true);
	}
	if (strcmp(key, "restore") == 0) {
		if (!parse_value(reader, field, value, &field->restore))
			return (false);
		field->restore_given = true;
		return (true);
	}
	if (strncmp(key, "reset.", 6) == 0)
		return (read_rule(reader, field, key + 6, value));
	return (refuse(reader, "unknown field attribute %s", key));
}

/*
 * max= or mask=, which narrow the kind's bounds: a maximum no larger
 * than the kind's largest value, a mask with no bit beyond its width.
 * A C constant is checked by a static assertion in the output.
 */
static bool
read_bound(reader_t *reader, ss_field_t *field, const char *key,
    const char *text)
{
	ss_quantity_t bound;

	if (field->kind != SS_KIND_UINT && field->kind != SS_KIND_ENUM)
		return (refuse(reader, "%s= on a field that is no uN or enum",
		    key));
	if (!parse_quantity(reader, text, key, &bound))
		return (false);
	if (strcmp(key, "max") == 0) {
		if (ss_quantity_is_number(bound) &&
		    bound.number > field->maximum.number)
			return (refuse(reader, "max=%s is above the kind's "
			    "largest value", text));
		field->maximum = bound;
		return (true);
	}
	if (ss_quantity_is_number(bound) &&
	    (bound.number & ~field->mask.number) != 0)
		return (refuse(reader, "mask=%s has bits beyond the kind's "
		    "width", text));
	field->mask = bound;
	field->mask_given = true;
	return (true);
}

/*
 * reset.KIND=RULE. Whether KIND is one of the owner's reset kinds, and
 * whether the rule suits the field, are constraints, since they relate
 * this line to others; parse_attributes() has refused a second rule for
 * one kind.
 */
static bool
read_rule(reader_t *reader, ss_field_t *field, const char *reset_kind,
    const char *text)
{
	ss_rule_t *rule;

	if (!parse_name(reader, reset_kind, "reset kind"))
		return (false);
	if (field->rule_count == SS_MAX_RESET_KINDS)
		return (refuse(reader, "more than %d reset rules",
		    SS_MAX_RESET_KINDS));
	rule = &field->rules[field->rule_count];
	rule->reset_kind = reset_kind;
	if (strcmp(text, "keep") == 0) {
		rule->kind = SS_RULE_KEEP;
	} else if (strcmp(text, "nested") == 0) {
		rule->kind = SS_RULE_NESTED;
	} else if (strcmp(text, "hook") == 0) {
		rule->kind = SS_RULE_HOOK;
	} else {
		if (!parse_value(reader, field, text, &rule->value))
			return (false);
		if (value_is_zero(&rule->value))
			rule->kind = SS_RULE_ZERO;
		else
			rule->kind = SS_RULE_VALUE;
	}
	field->rule_count++;
	return (true);
}

/* The checks a field line decides once all its attributes are read. */
static bool
check_field(reader_t *reader, ss_field_t *field)
{
	ss_field_t *length_field;

	if ((field->length != SS_NONE || field->live) && !field->array)
		return (refuse(reader, "length= or live on a field without "
		    "count="));
	if (field->length != SS_NONE && field->live)
		return (refuse(reader, "both length= and live"));
	if (field->kind == SS_KIND_PROV && field->role == SS_ROLE_PARAMETER)
		return (refuse(reader, "a provenance field cannot be a "
		    "parameter, a copy of the configuration"));
	if (field->kind == SS_KIND_RECORD && field->role == SS_ROLE_PARAMETER)
		return (refuse(reader, "a record field cannot be a parameter, "
		    "a copy of the configuration"));
	if (field->unless_name != NULL && field->kind == SS_KIND_OWNER)
		return (refuse(reader, "unless= on a field holding an owner"));

	if (field->length != SS_NONE) {
		length_field = &reader->schema->fields[field->length];
		length_field->is_length = true;
		if (length_field->kind == SS_KIND_UINT &&
		    ss_quantity_is_number(length_field->maximum) &&
		    ss_quantity_is_number(field->count) &&
		    length_field->maximum.number > field->count.number)
			return (refuse(reader, "length field %s can hold more "
			    "than the count", length_field->name));
	}
	if (field->restore_given && !check_value(reader, field,
	    &field->restore, "restore="))
		return (false);
	for (uint32_t i = 0; i < field->rule_count; i++) {
		const ss_rule_t *rule = &field->rules[i];

		if (rule->kind != SS_RULE_ZERO && rule->kind != SS_RULE_VALUE)
			continue;
		if (!check_value(reader, field, &rule->value, "reset value"))
			return (false);
	}
	if (field->ctype != NULL && field->kind != SS_KIND_BYTES) {
		uint32_t width = known_ctype_width(field->ctype);

		if (width != 0 && width < field->width)
			return (refuse(reader, "ctype=%s is narrower than %u "
			    "bits", field->ctype, field->width));
	}
	return (true);
}

/*
 * Whether a value is within the field's bounds. A number is checked
 * against the largest value of the field's kind always, and against max=
 * and mask= when they are numbers; the output asserts what a C constant
 * leaves open, on either side. A provenance set, record or byte string
 * takes only the number 0, the empty set or record or zero bytes, never a
 * constant; the constraints refuse other reset values of those kinds, so
 * only restore= is checked for them here. A field holding an owner takes
 * no value.
 */
static bool
check_value(reader_t *reader, const ss_field_t *field,
    const ss_value_t *value, const char *what)
{
	uint64_t number = value->quantity.number, kind_maximum;

	switch (field->kind) {
	case SS_KIND_UINT:
	case SS_KIND_BOOL:
	case SS_KIND_ENUM:
		if (!ss_quantity_is_number(value->quantity))
			return (true);
		kind_maximum = kind_largest(reader->schema, field);
		if (number > kind_maximum)
			return (refuse(reader, "%s 0x%llx is above the kind's "
			    "maximum 0x%llx", what, (unsigned long long)number,
			    (unsigned long long)kind_maximum));
		if (ss_quantity_is_number(field->maximum) &&
		    number > field->maximum.number)
			return (refuse(reader, "%s 0x%llx is above the "
			    "field's maximum", what,
			    (unsigned long long)number));
		if (ss_quantity_is_number(field->mask) &&
		    (number & ~field->mask.number) != 0)
			return (refuse(reader, "%s 0x%llx is outside the "
			    "field's mask", what,
			    (unsigned long long)number));
		return (true);
	case SS_KIND_BYTES:
	case SS_KIND_PROV:
	case SS_KIND_RECORD:
		if (value == &field->restore && !value_is_zero(value))
			return (refuse(reader, "restore= of a byte string, "
			    "set or record is only 0"));
		return (true);
	case SS_KIND_OWNER:
		return (true);
	}
	return (true);
}

/* The largest value of a field's kind: 2^N - 1, the count less one, 1. */
static uint64_t
kind_largest(const ss_schema_t *schema, const ss_field_t *field)
{
	switch (field->kind) {
	case SS_KIND_BOOL:
		return (1);
	case SS_KIND_ENUM:
		return (schema->enums[field->enum_index].value_count - 1);
	case SS_KIND_UINT:
	case SS_KIND_BYTES:
	case SS_KIND_PROV:
	case SS_KIND_RECORD:
	case SS_KIND_OWNER:
		break;
	}
	return (ss_width_max(field->width));
}

/* Whether a value is the number 0, not a constant or a named value. */
static bool
value_is_zero(const ss_value_t *value)
{
	return (value->enum_value == NULL &&
	    ss_quantity_is_number(value->quantity) &&
	    value->quantity.number == 0);
}

static bool
read_member(reader_t *reader)
{
	ss_schema_t *schema = reader->schema;
	attribute_t attributes[MAX_WORDS];
	uint32_t attribute_count;
	ss_member_t *member;
	ss_owner_t *owner;

	if (reader->owner == SS_NONE)
		return (refuse(reader, "a member line outside an owner"));
	owner = &schema->owners[reader->owner];
	if (reader->word_count < 3)
		return (refuse(reader, "member takes a name and type="));
	if (!parse_name(reader, reader->words[1], "member"))
		return (false);
	if (member_name_taken(reader, reader->words[1]))
		return (refuse(reader, "%s is declared twice in %s",
		    reader->words[1], owner->name));
	if (owner->member_count == SS_MAX_MEMBERS)
		return (refuse(reader, "more than %d members in %s",
		    SS_MAX_MEMBERS, owner->name));
	if (!parse_attributes(reader, 2, attributes, &attribute_count))
		return (false);

	member = &schema->members[schema->member_count];
	member->name = reader->words[1];
	member->line = reader->line;
	member->count.number = 1;
	for (uint32_t i = 0; i < attribute_count; i++) {
		if (!read_member_attribute(reader, member, &attributes[i]))
			return (false);
	}
	if (member->ctype == NULL)
		return (refuse(reader, "member %s has no type=",
		    member->name));

	schema->member_count++;
	owner->member_count++;
	reader->means_target = &member->means;
	return (true);
}

static bool
read_member_attribute(reader_t *reader, ss_member_t *member,
    const attribute_t *attribute)
{
	if (attribute->value == NULL)
		return (refuse(reader, "%s takes a value", attribute->key));
	if (strcmp(attribute->key, "type") == 0) {
		if (!parse_ctype(reader, attribute->value, true))
			return (false);
		member->ctype = attribute->value;
		return (true);
	}
	if (strcmp(attribute->key, "count") == 0) {
		if (!parse_quantity(reader, attribute->value, "count",
		    &member->count))
			return (false);
		if (ss_quantity_is_number(member->count) &&
		    member->count.number < 1)
			return (refuse(reader, "count=%s is below 1",
			    attribute->value));
		member->array = true;
		return (true);
	}
	return (refuse(reader, "unknown member attribute %s",
	    attribute->key));
}

/*
 * A means line adds its text to the description of the owner, field or
 * member above it, joined to an earlier line's by one space. The text
 * becomes a C comment, so it may not hold a comment's end.
 */
static bool
read_means(reader_t *reader)
{
	char *arena = reader->schema->means_text;
	const char *text = reader->rest;
	size_t length;

	if (reader->means_target == NULL)
		return (refuse(reader, "a means line that describes no "
		    "owner, field or member above it"));
	if (text == NULL)
		return (refuse(reader, "an empty means line"));
	if (strchr(text, '\t') != NULL)
		return (refuse(reader, "a tab in a means text"));
	if (strstr(text, "*/") != NULL)
		return (refuse(reader, "a means text holding */"));
	if (strstr(text, "/*") != NULL)
		return (refuse(reader, "a means text holding /*"));

	/*
	 * The lines of one description are consecutive, so its text is
	 * the arena's tail: a further line turns the NUL into a space. The
	 * arena holds the file's length, which no set of texts exceeds:
	 * each text is a line's tail and replaces its line's newline.
	 */
	length = strlen(text);
	if (reader->means_used + length + 1 > reader->means_capacity)
		return (refuse(reader, "means texts longer than the file"));
	if (*reader->means_target != NULL)
		arena[reader->means_used - 1] = ' ';
	else
		*reader->means_target = arena + reader->means_used;
	bcopy(text, arena + reader->means_used, length + 1);
	reader->means_used += length + 1;
	return (true);
}

/*
 * What waits for an owner's last line: the unless= names, which may name
 * a field below, and a means text for every member.
 */
static bool
end_owner(reader_t *reader)
{
	ss_schema_t *schema = reader->schema;
	const ss_owner_t *owner;

	if (reader->owner == SS_NONE)
		return (true);
	owner = &schema->owners[reader->owner];
	if (owner->field_count == 0)
		return (refuse_at(reader, owner->line, "owner %s has no fields",
		    owner->name));
	for (uint32_t i = 0; i < owner->field_count; i++) {
		ss_field_t *field = &schema->fields[owner->first_field + i];

		/*
		 * A restore checks a private owner's transient fields through
		 * get, which copies out no owner.
		 */
		if (owner->form == SS_FORM_PRIVATE &&
		    field->role == SS_ROLE_TRANSIENT &&
		    field->kind == SS_KIND_OWNER)
			return (refuse_at(reader, field->line, "a transient "
			    "field of a private owner cannot hold an owner"));
		if (field->unless_name == NULL)
			continue;
		field->unless = ss_find_field(schema, reader->owner,
		    field->unless_name);
		if (field->unless == SS_NONE)
			return (refuse_at(reader, field->line, "unless=%s "
			    "names no field of %s", field->unless_name,
			    owner->name));
	}
	for (uint32_t i = 0; i < owner->member_count; i++) {
		const ss_member_t *member =
		    &schema->members[owner->first_member + i];

		if (member->means == NULL)
			return (refuse_at(reader, member->line, "member %s "
			    "has no means line", member->name));
	}
	reader->owner = SS_NONE;
	return (true);
}

static bool
end_schema(reader_t *reader)
{
	const ss_schema_t *schema = reader->schema;
	bool source = schema->outputs[SS_OUTPUT_SOURCE] != NULL;
	bool private_include = schema->outputs[SS_OUTPUT_PRIVATE] != NULL;
	bool has_public = false;

	if (!end_owner(reader))
		return (false);
	if (schema->output_line == 0)
		return (refuse_at(reader, 0, "no output line"));
	if (schema->context == NULL)
		return (refuse_at(reader, 0, "no context line"));
	for (uint32_t o = 0; o < schema->owner_count; o++) {
		if (ss_owner_is_public(&schema->owners[o]))
			has_public = true;
	}
	if (source && !has_public)
		return (refuse_at(reader, schema->output_line, "output names "
		    "a source, but no owner is public"));
	if (!source && has_public)
		return (refuse_at(reader, schema->output_line, "output names "
		    "no source for the public owners"));
	if (private_include && !schema->has_private)
		return (refuse_at(reader, schema->output_line, "output names "
		    "a private include, but no owner is private"));
	if (!private_include && schema->has_private)
		return (refuse_at(reader, schema->output_line, "output names "
		    "no private include for the private owners"));
	if (schema->owning != NULL && !schema->has_private)
		return (refuse_at(reader, schema->owning_line, "owning names "
		    "an owning file, but no owner is private"));
	if (schema->owning == NULL && schema->has_private)
		return (refuse_at(reader, 0, "no owning line for the private "
		    "owners"));
	return (true);
}

/*
 * The attributes of a line from its word first on, each key=value or a
 * bare key. A key given twice is refused, so a second reset rule for one
 * kind is too.
 */
static bool
parse_attributes(reader_t *reader, uint32_t first, attribute_t *attributes,
    uint32_t *count)
{
	*count = 0;
	for (uint32_t i = first; i < reader->word_count; i++) {
		attribute_t *attribute = &attributes[*count];
		char *equals = strchr(reader->words[i], '=');

		attribute->key = reader->words[i];
		attribute->value = NULL;
		if (equals != NULL) {
			*equals = '\0';
			attribute->value = equals + 1;
			if (*attribute->value == '\0')
				return (refuse(reader, "%s= has no value",
				    attribute->key));
		}
		if (*attribute->key == '\0')
			return (refuse(reader, "an attribute with no name"));
		for (uint32_t j = 0; j < *count; j++) {
			if (strcmp(attributes[j].key, attribute->key) == 0)
				return (refuse(reader, "%s given twice",
				    attribute->key));
		}
		(*count)++;
	}
	return (true);
}

static bool
parse_name(reader_t *reader, const char *text, const char *what)
{
	if (!is_name(text))
		return (refuse(reader, "%s name %s is not lowercase letters, "
		    "digits and _, starting with a letter, at most %d bytes",
		    what, text, SS_NAME_MAX));
	if (is_keyword(text))
		return (refuse(reader, "%s name %s is a C or C++ keyword",
		    what, text));
	return (true);
}

/* A number, decimal or 0x hexadecimal, or a C constant. */
static bool
parse_quantity(reader_t *reader, const char *text, const char *what,
    ss_quantity_t *quantity)
{
	quantity->constant = NULL;
	quantity->number = 0;
	if (text[0] >= '0' && text[0] <= '9') {
		if (!parse_number(text, &quantity->number))
			return (refuse(reader, "%s=%s is a malformed number",
			    what, text));
		return (true);
	}
	if (!is_constant(text))
		return (refuse(reader, "%s=%s is neither a number nor a C "
		    "constant", what, text));
	quantity->constant = text;
	return (true);
}

/* Decimal digits, or 0x and hexadecimal digits, within 64 bits. */
static bool
parse_number(const char *text, uint64_t *number)
{
	unsigned int base = 10;
	uint64_t value = 0;

	if (text[0] == '0' && text[1] == 'x') {
		base = 16;
		text += 2;
	}
	if (*text == '\0')
		return (false);
	for (; *text != '\0'; text++) {
		unsigned int digit;

		if (*text >= '0' && *text <= '9')
			digit = (unsigned int)(*text - '0');
		else if (base == 16 && *text >= 'a' && *text <= 'f')
			digit = (unsigned int)(*text - 'a' + 10);
		else if (base == 16 && *text >= 'A' && *text <= 'F')
			digit = (unsigned int)(*text - 'A' + 10);
		else
			return (false);
		if (value > (UINT64_MAX - digit) / base)
			return (false);
		value = value * base + digit;
	}
	*number = value;
	return (true);
}

/*
 * A value for a reset rule or restore=: a number, a C constant, or for
 * an enumeration field the name of one of its values.
 */
static bool
parse_value(reader_t *reader, const ss_field_t *field, const char *text,
    ss_value_t *value)
{
	const ss_enum_t *enumeration;

	value->enum_value = NULL;
	if (text[0] < 'a' || text[0] > 'z')
		return (parse_quantity(reader, text, "value",
		    &value->quantity));
	if (field->kind != SS_KIND_ENUM)
		return (refuse(reader, "value %s names an enumeration value, "
		    "but %s is no enumeration", text, field->name));
	enumeration = &reader->schema->enums[field->enum_index];
	for (uint32_t i = 0; i < enumeration->value_count; i++) {
		if (strcmp(enumeration->values[i], text) == 0) {
			value->quantity.constant = NULL;
			value->quantity.number = i;
			value->enum_value = enumeration->values[i];
			return (true);
		}
	}
	return (refuse(reader, "value %s is no value of %s", text,
	    enumeration->name));
}

/* A C type name without blanks, ending in * for a pointer if allowed. */
static bool
parse_ctype(reader_t *reader, const char *text, bool pointer_allowed)
{
	size_t length = strlen(text);
	size_t name_length = length;

	if (length > 0 && text[length - 1] == '*') {
		if (!pointer_allowed)
			return (refuse(reader, "C type %s is a pointer", text));
		name_length--;
	}
	if (name_length == 0 || length > SS_TEXT_MAX)
		return (refuse(reader, "C type %s is malformed", text));
	for (size_t i = 0; i < name_length; i++) {
		char c = text[i];
		bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' &&
		    c <= 'Z') || c == '_';
		bool digit = c >= '0' && c <= '9';

		if (!letter && !(digit && i > 0))
			return (refuse(reader, "C type %s is malformed",
			    text));
	}
	return (true);
}

/*
 * A header or output path: letters, digits, '_', '-', '.' and '/',
 * relative, with no empty, "." or ".." component.
 */
static bool
parse_header(reader_t *reader, const char *text)
{
	size_t length = strlen(text);
	size_t component_start = 0;

	if (length == 0 || length > SS_TEXT_MAX)
		return (refuse(reader, "path %s is malformed", text));
	for (size_t i = 0; i <= length; i++) {
		char c = text[i];
		size_t component_length;

		if (c != '\0' && c != '/') {
			bool allowed = (c >= 'a' && c <= 'z') ||
			    (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
			    c == '_' || c == '-' || c == '.';

			if (!allowed)
				return (refuse(reader, "path %s is malformed",
				    text));
			continue;
		}
		component_length = i - component_start;
		if (component_length == 0 ||
		    (component_length == 1 && text[component_start] == '.') ||
		    (component_length == 2 && text[component_start] == '.' &&
		    text[component_start + 1] == '.'))
			return (refuse(reader, "path %s is malformed", text));
		component_start = i + 1;
	}
	return (true);
}

/* Lowercase letters, digits and '_', starting with a letter. */
static bool
is_name(const char *text)
{
	size_t length = strlen(text);

	if (length == 0 || length > SS_NAME_MAX)
		return (false);
	if (text[0] < 'a' || text[0] > 'z')
		return (false);
	for (size_t i = 1; i < length; i++) {
		char c = text[i];

		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
		    c == '_'))
			return (false);
	}
	return (true);
}

/* Uppercase letters, digits and '_', starting with a letter. */
static bool
is_constant(const char *text)
{
	size_t length = strlen(text);

	if (length == 0 || length > SS_TEXT_MAX)
		return (false);
	if (text[0] < 'A' || text[0] > 'Z')
		return (false);
	for (size_t i = 1; i < length; i++) {
		char c = text[i];

		if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		    c == '_'))
			return (false);
	}
	return (true);
}

/*
 * The keywords of C17 and C++, which no generated name may be; they
 * include awklog's reserved word "not", a C++ alternative token.
 */
static bool
is_keyword(const char *name)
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

/* The width of a standard unsigned type, or 0 for any other name. */
static uint32_t
known_ctype_width(const char *ctype)
{
	if (strcmp(ctype, "uint8_t") == 0)
		return (8);
	if (strcmp(ctype, "uint16_t") == 0)
		return (16);
	if (strcmp(ctype, "uint32_t") == 0)
		return (32);
	if (strcmp(ctype, "uint64_t") == 0)
		return (64);
	return (0);
}

/* Owners and enumerations share one name space: their types are NAME_t. */
static bool
declared_name_taken(const ss_schema_t *schema, const char *name)
{
	return (find_enum(schema, name) != SS_NONE ||
	    find_owner(schema, name) != SS_NONE);
}

static uint32_t
find_enum(const ss_schema_t *schema, const char *name)
{
	for (uint32_t i = 0; i < schema->enum_count; i++) {
		if (strcmp(schema->enums[i].name, name) == 0)
			return (i);
	}
	return (SS_NONE);
}

static uint32_t
find_owner(const ss_schema_t *schema, const char *name)
{
	for (uint32_t i = 0; i < schema->owner_count; i++) {
		if (strcmp(schema->owners[i].name, name) == 0)
			return (i);
	}
	return (SS_NONE);
}

/* The bits needed to hold largest, at least 1. */
static uint32_t
bits_for(uint64_t largest)
{
	uint32_t bits = 1;

	while (bits < 64 && (largest >> bits) != 0)
		bits++;
	return (bits);
}

static bool
refuse(reader_t *reader, const char *format, ...)
{
	va_list arguments;
	bool refused;

	va_start(arguments, format);
	refused = vrefuse_at(reader, reader->line, format, arguments);
	va_end(arguments);
	return (refused);
}

static bool
refuse_at(reader_t *reader, unsigned int line, const char *format, ...)
{
	va_list arguments;
	bool refused;

	va_start(arguments, format);
	refused = vrefuse_at(reader, line, format, arguments);
	va_end(arguments);
	return (refused);
}

/* Write "FILE:LINE: message" into the error record; returns false. */
static bool
vrefuse_at(reader_t *reader, unsigned int line, const char *format,
    va_list arguments)
{
	char *message = reader->error->message;
	size_t size = sizeof(reader->error->message);
	int used;

	used = snprintf(message, size, "%s:%u: ", reader->path, line);
	if (used < 0 || (size_t)used >= size)
		return (false);
	(void)vsnprintf(message + used, size - (size_t)used, format,
	    arguments);
	return (false);
}

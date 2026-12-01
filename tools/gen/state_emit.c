/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The state schema's emitter.
 *
 * Every generated function walks an owner's fields in line order and
 * writes one block per field it covers: a field is covered when its sets,
 * from the rules' covers rows, hold the function's set. A block reaches a
 * field's elements in one of two ways, the one distinction that runs
 * through this file (reach_t):
 *
 *   - a public owner's elements are members of its struct, read and
 *     written as STATE->field[i];
 *   - a private owner's elements are reached through its owning file's
 *     access hooks: get copies an element into a local, set stores one,
 *     ref and mut give an element of a nested private owner.
 *
 * The elements in use are the field's count, the value of its length
 * field, or what its owner's live hook gives, which the generated
 * T_live_count() keeps within the count.
 *
 * Each function's body is emitted into a text first, so the parameters
 * and locals the body never names can be found by reading it
 * (body_uses()): an unused parameter is marked CM2_UNUSED and an unused
 * local is not declared, with no list of which blocks use what.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/cdefs.h>

#include "core/schema.h"
#include "declared.h"
#include "state_emit.h"
#include "state_schema.h"

#define LINE_COLUMNS		80
#define TAB_COLUMNS		8
/* The column a header's prototype names start at, as in core/schema.h. */
#define PROTOTYPE_NAME_COLUMN	16

/* Room for a generated name, and for an expression or a line. */
#define NAME_BYTES		256
#define EXPRESSION_BYTES	1024

/* All three sets, which only a canonical field is in. */
#define SET_ALL			(CM2_SCHEMA_SAVED | CM2_SCHEMA_COMPARED | \
				    CM2_SCHEMA_RESET)

/* How a block reaches a field's elements. */
typedef enum reach {
	REACH_MEMBER,		/* STATE->field[i] */
	REACH_HOOKS		/* the owning file's access hooks */
} reach_t;

/* The generated functions of an owner, in the order they are emitted. */
typedef enum function {
	FUNCTION_ENCODE,
	FUNCTION_MAX_BYTES,
	FUNCTION_PARAMETERS,
	FUNCTION_PARSE,
	FUNCTION_RELATIONS,
	FUNCTION_DIFFERS,
	FUNCTION_LAYOUT,
	FUNCTION_CHECK,		/* public owners */
	FUNCTION_RESET,		/* public owners with reset kinds */
	FUNCTION_RESTORE,	/* public owners marked restore */
	FUNCTION_COUNT
} function_t;

#define MAX_PARAMETERS		5

/* A parameter of a generated function: its C type and its name. */
typedef struct parameter {
	char		type[NAME_BYTES];	/* "const T_t *", "uint32_t" */
	const char	*name;
} parameter_t;

/* A generated function's signature. */
typedef struct signature {
	char		return_type[NAME_BYTES];
	char		name[NAME_BYTES];
	parameter_t	parameters[MAX_PARAMETERS];
	size_t		parameter_count;
} signature_t;

/* A local a function declares if its body names it. */
typedef struct local {
	char		declaration[NAME_BYTES];	/* "uint64_t value" */
	char		name[NAME_BYTES];
} local_t;

#define MAX_LOCALS		(SS_MAX_FIELDS + 8)

/* A function's candidate locals, in an array of capacity entries. */
typedef struct locals {
	local_t	*entries;
	size_t	 capacity;
	size_t	 count;
} locals_t;

#define LOCALS(storage)	{ (storage), CM2_NITEMS(storage), 0 }

/*
 * What the emitter derives once per owner from its fields and the traits
 * of the owners it nests. Owners nest only owners declared above them,
 * so derive_traits() fills the table in declaration order, and no
 * question about an owner walks the owners it nests again.
 */
typedef struct owner_traits {
	/* No field is live and no reset rule is a hook, here or nested. */
	bool		context_free;
	/*
	 * Every saved form has one length: no saved field, here or nested,
	 * has a length field, a live count, a provenance set or a record.
	 */
	bool		fixed_size;
	/* A saved field, here or nested, is a parameter. */
	bool		has_parameters;
	/*
	 * Of a fixed-size owner: every count, here and nested, is a number,
	 * and numeric_bytes is the saved form's length.
	 */
	bool		numeric_size;
	uint64_t	numeric_bytes;
	/*
	 * T_check() can refuse: a relations hook or an unless rule here, or
	 * an element check in a field T_check() checks, here or nested. A
	 * T_check() that can refuse nothing is not called from its users'.
	 */
	bool		check_refuses;
} owner_traits_t;

/* The schema being emitted, for every emitter, and its owners' traits. */
typedef struct emitter {
	const ss_schema_t	*schema;
	const char		*schema_path;
	declared_t		*declared;
	owner_traits_t		 traits[SS_MAX_OWNERS];
} emitter_t;

/* One product of a symbolic saved length: (size_t)(factor) * multiplier. */
typedef struct length_term {
	char		factor[EXPRESSION_BYTES];
	char		multiplier[NAME_BYTES];
	uint32_t	nested;		/* the nested owner, or SS_NONE */
} length_term_t;

static void	emit_types_header(const emitter_t *e, text_t *out);
static void	emit_enumeration(const emitter_t *e, const ss_enum_t *en,
		    text_t *out);
static void	emit_struct(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	emit_owner_enums(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	emit_owner_constants(const emitter_t *e,
		    const ss_owner_t *owner, text_t *out);
static void	emit_symbolic_length(const emitter_t *e,
		    const ss_owner_t *owner, const char *name, text_t *out);
static void	emit_functions_header(const emitter_t *e, text_t *out);
static void	emit_hook_prototypes(const emitter_t *e,
		    const ss_owner_t *owner, text_t *out);
static void	emit_source(const emitter_t *e, text_t *out);
static void	emit_private_include(const emitter_t *e, text_t *out);
static void	emit_owner_functions(const emitter_t *e,
		    const ss_owner_t *owner, text_t *out);
static void	emit_assertions(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	emit_value_assertions(const ss_owner_t *owner,
		    const ss_field_t *field, text_t *out);
static bool	repeats_value(const ss_quantity_t *values, size_t v);
static void	emit_declared_assertions(const emitter_t *e,
		    const ss_owner_t *owner, text_t *out);
static void	emit_live_count(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	emit_encode(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	emit_put_element(const emitter_t *e, const ss_owner_t *owner,
		    const ss_field_t *field, unsigned int indent, text_t *body);
static void	emit_max_bytes(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	emit_parameters(const emitter_t *e,
		    const ss_owner_t *owner, text_t *out);
static void	emit_parameter_element(const emitter_t *e,
		    const ss_owner_t *owner, const ss_field_t *field,
		    unsigned int indent, text_t *body);
static void	emit_parse(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	put_status_return(text_t *body, unsigned int indent,
		    const char *how, const char *field, const char *path);
static void	emit_parse_integer(const emitter_t *e, const ss_owner_t *owner,
		    const ss_field_t *field, unsigned int indent, text_t *body);
static void	emit_parse_public_object(const emitter_t *e,
		    const ss_owner_t *owner, const ss_field_t *field,
		    unsigned int indent, text_t *body);
static void	emit_parse_private_object(const emitter_t *e,
		    const ss_owner_t *owner, const ss_field_t *field,
		    unsigned int indent, text_t *body);
static void	emit_decode_object(const emitter_t *e,
		    const ss_owner_t *owner, const ss_field_t *field,
		    const char *pointer, unsigned int at, text_t *body);
static void	emit_length_check(const emitter_t *e, const ss_owner_t *owner,
		    const ss_field_t *field, text_t *body);
static void	emit_restore_values(const emitter_t *e,
		    const ss_owner_t *owner, const char *base,
		    const char *separator, unsigned int indent,
		    unsigned int depth, const char *nest_prefix,
		    const char *nest_suffix, text_t *body);
static void	emit_transient_checks(const emitter_t *e,
		    const ss_owner_t *owner, text_t *body);
static void	emit_relations(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	emit_unless(const emitter_t *e, const ss_owner_t *owner,
		    const ss_field_t *field, text_t *body);
static void	emit_differs(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	emit_differs_element(const emitter_t *e,
		    const ss_owner_t *owner, const ss_field_t *field,
		    unsigned int indent, text_t *body);
static void	emit_layout(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	mark_layout_reach(const emitter_t *e, const ss_owner_t *owner,
		    bool *reached_owners, bool *used_enums);
static void	emit_layout_enum(const ss_enum_t *en, text_t *body);
static void	emit_layout_owner(const emitter_t *e, const ss_owner_t *owner,
		    text_t *body);
static void	layout_kind_text(const emitter_t *e, const ss_field_t *field,
		    char *out, size_t size);
static void	put_text_call(text_t *body, const char *text);
static void	emit_check(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	emit_check_field(const emitter_t *e, const ss_owner_t *owner,
		    const ss_field_t *field, text_t *body);
static void	emit_reset(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	emit_reset_rule(const emitter_t *e, const ss_owner_t *owner,
		    const ss_field_t *field, const ss_rule_t *rule,
		    text_t *body);
static void	emit_restore(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static void	emit_fields_table(const emitter_t *e, const ss_owner_t *owner,
		    text_t *out);
static bool	max_check_needed(const ss_field_t *field, bool in_memory);
static void	emit_bound_checks(const ss_field_t *field, bool in_memory,
		    unsigned int indent, text_t *body);
static void	emit_check_hook(const ss_owner_t *owner,
		    const ss_field_t *field, const char *element_pointer,
		    unsigned int indent, text_t *body);
static unsigned int open_in_use(const emitter_t *e, const ss_owner_t *owner,
		    const ss_field_t *field, const char *base,
		    const char *length_local, unsigned int indent,
		    text_t *body);
static unsigned int open_every(const ss_field_t *field, const char *index,
		    unsigned int indent, text_t *body);
static void	close_loop(const ss_field_t *field, unsigned int indent,
		    text_t *body);
static unsigned int open_block(const ss_field_t *field, unsigned int indent,
		    text_t *body);
static void	close_block(const ss_field_t *field, unsigned int indent,
		    text_t *body);
static bool	make_signature(const emitter_t *e, const ss_owner_t *owner,
		    function_t function, signature_t *signature);
static const char *function_storage(const ss_owner_t *owner);
static void	put_owner_function(const emitter_t *e,
		    const ss_owner_t *owner, function_t function,
		    const locals_t *locals, const text_t *body, text_t *out);
static void	put_function(text_t *out, const char *storage,
		    const signature_t *signature, const locals_t *locals,
		    const text_t *body);
static void	put_prototype(text_t *out, const char *storage,
		    const signature_t *signature);
static void	add_local(locals_t *locals, const char *declaration,
		    const char *name);
static void	put_file_comment(const emitter_t *e, text_t *out,
		    const char *purpose);
static int	compare_strings(const void *a, const void *b);
static void	put_system_includes(text_t *out, bool allocates);
static void	put_includes(text_t *out, const char **headers,
		    size_t count);
static void	put_line(text_t *out, unsigned int indent,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
static void	put_wrapped(text_t *out, const char *lead,
		    const char *continuation, const char *text);
static void	put_comment(text_t *out, unsigned int indent,
		    const char *text);
static void	put_comment_lines(text_t *out, const char *lead,
		    unsigned int start, const char *text);
static unsigned int columns_after(unsigned int column, const char *text,
		    size_t length);
static bool	body_uses(const char *body, const char *name);
static bool	is_word_char(char c);
static const char *declare(const emitter_t *e, unsigned int line,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
static void	format_into(char *out, size_t size, const char *format, ...)
		    CM2_PRINTFLIKE(3, 4);
static void	upper(const char *name, char *out, size_t size);
static const ss_field_t *owner_field(const emitter_t *e,
		    const ss_owner_t *owner, uint32_t i);
static const ss_owner_t *nested_owner(const emitter_t *e,
		    const ss_field_t *field);
static bool	owner_has_live(const emitter_t *e, const ss_owner_t *owner);
static void	derive_traits(emitter_t *e);
static const owner_traits_t *traits_of(const emitter_t *e,
		    const ss_owner_t *owner);
static uint64_t	element_bytes(const emitter_t *e, const ss_field_t *field);
static uint64_t	checked_add(const ss_owner_t *owner, uint64_t a, uint64_t b);
static uint64_t	checked_mul(const ss_owner_t *owner, uint64_t a, uint64_t b);
static bool	kind_has_hook_rule(const emitter_t *e, const ss_owner_t *owner,
		    const char *reset_kind);
static reach_t	owner_reach(const ss_owner_t *owner);
static bool	is_integer(const ss_field_t *field);
static bool	is_raw_bytes(const ss_field_t *field);
static bool	nests_private(const emitter_t *e, const ss_field_t *field);
static bool	has_set_hook(const emitter_t *e, const ss_field_t *field);
static bool	check_emits_field(const emitter_t *e,
		    const ss_field_t *field);
static bool	needs_memory_check(const emitter_t *e,
		    const ss_field_t *field);
static void	storage_type(const emitter_t *e, const ss_field_t *field,
		    char *out, size_t size);
static void	element_type(const emitter_t *e, const ss_field_t *field,
		    char *out, size_t size);
static void	element_local(const emitter_t *e, const ss_field_t *field,
		    const char *name, char *out, size_t size);
static void	access(const ss_field_t *field, const char *base,
		    const char *separator, const char *index, char *out,
		    size_t size);
static void	pointer_to(const ss_field_t *field, const char *element,
		    char *out, size_t size);
static const char *path_index(const ss_field_t *field);
static const char *hook_index(const ss_field_t *field);
static void	quantity_text(ss_quantity_t quantity, char *out, size_t size);
static void	decimal_count_text(ss_quantity_t count, char *out, size_t size);
static void	bound_text(ss_quantity_t quantity, char *out, size_t size);
static void	number_text(uint64_t number, char *out, size_t size);
static void	value_text(const emitter_t *e, const ss_field_t *field,
		    const ss_value_t *value, bool for_comparison, char *out,
		    size_t size);
static void	sets_text(uint32_t sets, char *out, size_t size);
static uint32_t	storage_width(const ss_field_t *field);

void
text_put(text_t *out, const char *format, ...)
{
	va_list arguments;

	va_start(arguments, format);
	text_vput(out, format, arguments);
	va_end(arguments);
}

void
text_vput(text_t *out, const char *format, va_list arguments)
{
	int needed;

	for (;;) {
		size_t room = out->capacity - out->length;
		va_list attempt;

		va_copy(attempt, arguments);
		needed = vsnprintf(out->bytes == NULL ? NULL :
		    out->bytes + out->length, room, format, attempt);
		va_end(attempt);
		if (needed < 0)
			se_fail("cannot format output");
		if ((size_t)needed < room)
			break;
		out->capacity = (out->capacity + (size_t)needed + 1) * 2;
		out->bytes = realloc(out->bytes, out->capacity);
		if (out->bytes == NULL)
			se_fail("out of memory");
	}
	out->length += (size_t)needed;
}

const char *
text_string(const text_t *text)
{
	return (text->bytes != NULL ? text->bytes : "");
}

void
text_free(text_t *text)
{
	free(text->bytes);
	bzero(text, sizeof(*text));
}

const char *
se_include_name(const char *path)
{
	const char *slash = strchr(path, '/');

	return (slash != NULL ? slash + 1 : path);
}

void
se_fail(const char *format, ...)
{
	va_list arguments;

	(void)fputs("state-gen: ", stderr);
	va_start(arguments, format);
	(void)vfprintf(stderr, format, arguments);
	va_end(arguments);
	(void)fputs("\n", stderr);
	exit(1);
}

void
se_emit(const ss_schema_t *schema, const char *schema_path,
    text_t outputs[SS_OUTPUT_COUNT], declared_t *declared)
{
	emitter_t e = {
		.schema = schema,
		.schema_path = schema_path,
		.declared = declared,
	};

	derive_traits(&e);
	declared->emitting = SS_OUTPUT_TYPES;
	emit_types_header(&e, &outputs[SS_OUTPUT_TYPES]);
	declared->emitting = SS_OUTPUT_FUNCTIONS;
	emit_functions_header(&e, &outputs[SS_OUTPUT_FUNCTIONS]);
	if (schema->outputs[SS_OUTPUT_SOURCE] != NULL) {
		declared->emitting = SS_OUTPUT_SOURCE;
		emit_source(&e, &outputs[SS_OUTPUT_SOURCE]);
	}
	if (schema->outputs[SS_OUTPUT_PRIVATE] != NULL) {
		declared->emitting = SS_OUTPUT_PRIVATE;
		emit_private_include(&e, &outputs[SS_OUTPUT_PRIVATE]);
	}
}

/*
 * The types header: the enumerations, and the public owners' structs and
 * field and reset constants, in line order. It includes only the
 * standard headers and the schema's include lines, so low-level headers
 * can include it without a cycle.
 */
static void
emit_types_header(const emitter_t *e, text_t *out)
{
	const ss_schema_t *schema = e->schema;
	const char *headers[SS_MAX_HEADERS + 1];
	const char *guard;
	char guard_name[NAME_BYTES];
	size_t header_count = 0;

	put_file_comment(e, out, "The owners' types: the "
	    "enumerations, the generated owners' structs, and the constants "
	    "naming the public owners' fields and reset kinds.");
	upper(se_include_name(schema->outputs[SS_OUTPUT_TYPES]), guard_name,
	    sizeof(guard_name));
	guard = declare(e, 0, "CM2_%s", guard_name);
	text_put(out, "#ifndef %s\n#define %s\n\n", guard, guard);
	text_put(out, "#include <stdbool.h>\n#include <stddef.h>\n"
	    "#include <stdint.h>\n\n");
	if (schema->has_prov)
		headers[header_count++] = "febi/febi_prov.h";
	if (schema->has_record)
		headers[header_count++] = "cm2/inference.h";
	for (uint32_t i = 0; i < schema->include_count; i++)
		headers[header_count++] = schema->includes[i];
	put_includes(out, headers, header_count);

	for (uint32_t d = 0; d < schema->declaration_count; d++) {
		const ss_declaration_t *declaration =
		    &schema->declarations[d];
		const ss_owner_t *owner;

		if (!declaration->is_owner) {
			emit_enumeration(e, &schema->enums[declaration->index],
			    out);
			continue;
		}
		owner = &schema->owners[declaration->index];
		if (!ss_owner_is_public(owner))
			continue;
		if (owner->form == SS_FORM_GENERATED)
			emit_struct(e, owner, out);
		emit_owner_enums(e, owner, out);
	}
	text_put(out, "#endif /* %s */\n", guard);
}

static void
emit_enumeration(const emitter_t *e, const ss_enum_t *en, text_t *out)
{
	char upper_name[NAME_BYTES];

	upper(en->name, upper_name, sizeof(upper_name));
	text_put(out, "typedef enum %s {\n", en->name);
	for (uint32_t v = 0; v < en->value_count; v++) {
		char upper_value[NAME_BYTES];

		upper(en->values[v], upper_value, sizeof(upper_value));
		text_put(out, "\t%s%s\n", declare(e, en->value_lines[v],
		    "%s%s", en->prefix, upper_value),
		    v + 1 < en->value_count ? "," : "");
	}
	text_put(out, "} %s;\n\n", declare(e, en->line, "%s_t", en->name));
	text_put(out, "#define %s\t%u\n\n", declare(e, en->line, "%s_COUNT",
	    upper_name), en->value_count);
}

/*
 * A generated owner's struct holds its fields; a private owner's holds
 * its members, which store its fields or hold what is not state. Each
 * member carries its means text as a comment above it.
 */
static void
emit_struct(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	const ss_schema_t *schema = e->schema;
	bool private_owner = owner->form == SS_FORM_PRIVATE;
	uint32_t count = private_owner ? owner->member_count :
	    owner->field_count;
	unsigned int name_column = 2 * TAB_COLUMNS;

	/* Names start at the first tab stop past every type that fits. */
	for (uint32_t i = 0; i < count; i++) {
		char type[NAME_BYTES];
		unsigned int end;

		if (private_owner)
			format_into(type, sizeof(type), "%s",
			    schema->members[owner->first_member + i].ctype);
		else
			storage_type(e, owner_field(e, owner, i), type,
			    sizeof(type));
		end = TAB_COLUMNS + (unsigned int)strlen(type);
		while (name_column <= end && name_column < 5 * TAB_COLUMNS)
			name_column += TAB_COLUMNS;
	}

	if (owner->means != NULL)
		put_comment(out, 0, owner->means);
	if (private_owner)
		text_put(out, "struct %s {\n", owner->name);
	else
		text_put(out, "typedef struct %s {\n", owner->name);
	for (uint32_t i = 0; i < count; i++) {
		char type[NAME_BYTES], count_text[EXPRESSION_BYTES];
		char dimensions[EXPRESSION_BYTES + 32];
		const char *name, *means, *star = "";
		unsigned int column;
		size_t length;

		dimensions[0] = '\0';
		if (private_owner) {
			const ss_member_t *member =
			    &schema->members[owner->first_member + i];

			format_into(type, sizeof(type), "%s", member->ctype);
			length = strlen(type);
			if (type[length - 1] == '*') {
				type[length - 1] = '\0';
				star = "*";
			}
			decimal_count_text(member->count, count_text,
			    sizeof(count_text));
			if (member->array)
				format_into(dimensions, sizeof(dimensions),
				    "[%s]", count_text);
			name = member->name;
			means = member->means;
		} else {
			const ss_field_t *field = owner_field(e, owner, i);

			storage_type(e, field, type, sizeof(type));
			decimal_count_text(field->count, count_text,
			    sizeof(count_text));
			if (field->array && is_raw_bytes(field))
				format_into(dimensions, sizeof(dimensions),
				    "[%s][%u]", count_text, field->width);
			else if (field->array)
				format_into(dimensions, sizeof(dimensions),
				    "[%s]", count_text);
			else if (is_raw_bytes(field))
				format_into(dimensions, sizeof(dimensions),
				    "[%u]", field->width);
			name = field->name;
			means = field->means;
		}

		if (means != NULL)
			put_comment(out, 1, means);
		text_put(out, "\t%s", type);
		column = TAB_COLUMNS + (unsigned int)strlen(type);
		if (column >= name_column)
			text_put(out, " ");
		while (column < name_column) {
			text_put(out, "\t");
			column = (column / TAB_COLUMNS + 1) * TAB_COLUMNS;
		}
		text_put(out, "%s%s%s;\n", star, name, dimensions);
	}
	if (private_owner)
		text_put(out, "};\n\n");
	else
		text_put(out, "} %s;\n\n", declare(e, owner->line, "%s_t",
		    owner->name));
}

/*
 * The T_FIELD_ constants, naming each field in schema order, and for an
 * owner with reset kinds the T_RESET_ constants.
 */
static void
emit_owner_enums(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	char upper_owner[NAME_BYTES];

	upper(owner->name, upper_owner, sizeof(upper_owner));
	text_put(out, "/* The fields of %s_t, in schema order. */\n",
	    owner->name);
	text_put(out, "typedef enum %s_field {\n", owner->name);
	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		char upper_field[NAME_BYTES];

		upper(field->name, upper_field, sizeof(upper_field));
		text_put(out, "\t%s%s\n", declare(e, field->line,
		    "%s_FIELD_%s", upper_owner, upper_field),
		    i + 1 < owner->field_count ? "," : "");
	}
	text_put(out, "} %s;\n\n", declare(e, owner->line, "%s_field_t",
	    owner->name));
	text_put(out, "#define %s\t%u\n\n", declare(e, owner->line,
	    "%s_FIELD_COUNT", upper_owner), owner->field_count);
	emit_owner_constants(e, owner, out);

	if (owner->reset_count == 0)
		return;
	text_put(out, "/* The reset kinds of %s_t. */\n", owner->name);
	text_put(out, "typedef enum %s_reset {\n", owner->name);
	for (uint32_t k = 0; k < owner->reset_count; k++) {
		char upper_kind[NAME_BYTES];

		upper(owner->reset_kinds[k], upper_kind, sizeof(upper_kind));
		text_put(out, "\t%s%s\n", declare(e, owner->reset_lines[k],
		    "%s_RESET_%s", upper_owner, upper_kind),
		    k + 1 < owner->reset_count ? "," : "");
	}
	text_put(out, "} %s;\n\n", declare(e, owner->line, "%s_reset_t",
	    owner->name));
	text_put(out, "#define %s\t%u\n\n", declare(e, owner->line,
	    "%s_RESET_COUNT", upper_owner), owner->reset_count);
}

/*
 * T_CONTEXT_FREE, whether the owner's encoding, comparisons and resets
 * read their context, so that a caller without one may pass NULL and say
 * so in a static assertion; and, for an owner whose saved form has one
 * length, T_SAVED_BYTES, that length as a size_t constant expression, so
 * no hand-written constant has to follow the schema. A length every count
 * of which is a number is folded here, in 64 bits; one with a C constant
 * count is a sum of products, which a static assertion holds within
 * size_t.
 */
static void
emit_owner_constants(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	const owner_traits_t *traits = traits_of(e, owner);
	char upper_owner[NAME_BYTES];
	const char *name;

	upper(owner->name, upper_owner, sizeof(upper_owner));
	put_comment(out, 0, "Whether encoding, the comparisons and the "
	    "resets read no context: no field is live and no reset "
	    "rule is a hook, here or in a nested owner.");
	text_put(out, "#define %s\t%d\n\n", declare(e, owner->line,
	    "%s_CONTEXT_FREE", upper_owner), traits->context_free ? 1 : 0);
	if (!traits->fixed_size)
		return;

	put_comment(out, 0, "The length of every saved form: no field has a "
	    "length field, a live count, a provenance set or a record.");
	name = declare(e, owner->line, "%s_SAVED_BYTES", upper_owner);
	if (traits->numeric_size)
		text_put(out, "#define %s\t((size_t)%llu)\n\n", name,
		    (unsigned long long)traits->numeric_bytes);
	else
		emit_symbolic_length(e, owner, name, out);
}

/*
 * The saved length of a fixed-size owner with a C constant count: the
 * numbers' part folded into one term, then one product per field with a
 * constant count, and one per nested owner whose own length is symbolic,
 * its fields' counts added, so each nested constant is named once. Every
 * operand is a size_t, and the assertion after it holds each product and
 * each partial sum below SIZE_MAX, so the constant cannot wrap.
 */
static void
emit_symbolic_length(const emitter_t *e, const ss_owner_t *owner,
    const char *name, text_t *out)
{
	length_term_t *terms;
	uint32_t term_count = 0;
	uint64_t numbers = 0;
	text_t assertion = { 0 }, sum = { 0 };

	/* At most one term per field. */
	terms = calloc(owner->field_count, sizeof(*terms));
	if (terms == NULL)
		se_fail("no memory for %s's saved length", owner->name);
	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		const ss_owner_t *nested = nested_owner(e, field);
		length_term_t *term = NULL;
		char count[EXPRESSION_BYTES], upper_nested[NAME_BYTES];

		if ((field->sets & CM2_SCHEMA_SAVED) == 0)
			continue;
		if (nested == NULL || traits_of(e, nested)->numeric_size) {
			if (field->count.constant == NULL) {
				numbers = checked_add(owner, numbers,
				    checked_mul(owner, field->count.number,
				    element_bytes(e, field)));
				continue;
			}
			term = &terms[term_count++];
			format_into(term->factor, sizeof(term->factor), "%s",
			    field->count.constant);
			format_into(term->multiplier,
			    sizeof(term->multiplier), "(size_t)%llu",
			    (unsigned long long)element_bytes(e, field));
			term->nested = SS_NONE;
			continue;
		}
		decimal_count_text(field->count, count, sizeof(count));
		for (uint32_t t = 0; t < term_count; t++) {
			if (terms[t].nested == field->nested)
				term = &terms[t];
		}
		if (term != NULL) {
			format_into(term->factor + strlen(term->factor),
			    sizeof(term->factor) - strlen(term->factor),
			    " + %s", count);
			continue;
		}
		term = &terms[term_count++];
		upper(nested->name, upper_nested, sizeof(upper_nested));
		format_into(term->factor, sizeof(term->factor), "%s", count);
		format_into(term->multiplier, sizeof(term->multiplier),
		    "%s_SAVED_BYTES", upper_nested);
		term->nested = field->nested;
	}

	text_put(out, "#define %s \\\n    ((size_t)%llu", name,
	    (unsigned long long)numbers);
	for (uint32_t t = 0; t < term_count; t++)
		text_put(out, " + \\\n    (size_t)(%s) * %s", terms[t].factor,
		    terms[t].multiplier);
	text_put(out, ")\n");

	text_put(&sum, "(size_t)%llu", (unsigned long long)numbers);
	for (uint32_t t = 0; t < term_count; t++) {
		if (t > 0)
			text_put(&assertion, " && ");
		text_put(&assertion, "(size_t)(%s) <= SIZE_MAX / %s && "
		    "(size_t)(%s) * %s <= SIZE_MAX - (%s)", terms[t].factor,
		    terms[t].multiplier, terms[t].factor, terms[t].multiplier,
		    text_string(&sum));
		text_put(&sum, " + (size_t)(%s) * %s", terms[t].factor,
		    terms[t].multiplier);
	}
	text_put(&assertion, ", \"%s: its saved length fits size_t\");",
	    owner->name);
	put_wrapped(out, "_Static_assert(", "    ", text_string(&assertion));
	text_put(out, "\n");
	text_free(&assertion);
	text_free(&sum);
	free(terms);
}

/*
 * The functions header: each public owner's functions and field table,
 * and the prototypes of the hooks its subsystem defines.
 */
static void
emit_functions_header(const emitter_t *e, text_t *out)
{
	const ss_schema_t *schema = e->schema;
	const char *headers[SS_MAX_HEADERS + 2];
	const char *guard;
	const char *table_type = "extern const cm2_schema_field_t\t";
	char guard_name[NAME_BYTES], upper_owner[NAME_BYTES];
	char table[2 * NAME_BYTES + 32];
	size_t header_count = 0;

	put_file_comment(e, out, "The public owners' "
	    "functions, described in core/schema.h, their field tables, and "
	    "the hooks their subsystem defines.");
	upper(se_include_name(schema->outputs[SS_OUTPUT_FUNCTIONS]),
	    guard_name, sizeof(guard_name));
	guard = declare(e, 0, "CM2_%s", guard_name);
	text_put(out, "#ifndef %s\n#define %s\n\n", guard, guard);
	text_put(out, "#include <stdbool.h>\n#include <stddef.h>\n"
	    "#include <stdint.h>\n\n#include <cm2/error.h>\n\n");
	headers[header_count++] = "core/schema.h";
	headers[header_count++] =
	    se_include_name(schema->outputs[SS_OUTPUT_TYPES]);
	for (uint32_t i = 0; i < schema->use_count; i++)
		headers[header_count++] = schema->uses[i];
	put_includes(out, headers, header_count);

	for (uint32_t o = 0; o < schema->owner_count; o++) {
		const ss_owner_t *owner = &schema->owners[o];
		signature_t signature;

		if (!ss_owner_is_public(owner))
			continue;
		text_put(out, "/* %s_t */\n", owner->name);
		for (function_t f = 0; f < FUNCTION_COUNT; f++) {
			if (!make_signature(e, owner, f, &signature))
				continue;
			declare(e, owner->line, "%s", signature.name);
			put_prototype(out, "", &signature);
		}
		upper(owner->name, upper_owner, sizeof(upper_owner));
		format_into(table, sizeof(table), "%s[%s_FIELD_COUNT];",
		    declare(e, owner->line, "%s_fields", owner->name),
		    upper_owner);
		/* Past the line's end, the table goes on a line of its own. */
		if (columns_after(0, table_type, strlen(table_type)) +
		    strlen(table) <= LINE_COLUMNS)
			text_put(out, "%s%s\n\n", table_type, table);
		else
			text_put(out, "extern const cm2_schema_field_t\n"
			    "\t\t%s\n\n", table);
		emit_hook_prototypes(e, owner, out);
	}
	text_put(out, "#endif /* %s */\n", guard);
}

/*
 * The hooks an owner's subsystem defines: a check per field marked
 * check, the relation, reset and live hooks it names, and for a private
 * owner the access hooks. A private owner's are static, in its private
 * include, so only its owning file can define and call them.
 */
static void
emit_hook_prototypes(const emitter_t *e, const ss_owner_t *owner,
    text_t *out)
{
	const char *storage = ss_owner_is_public(owner) ? "" : "static ";
	char type[NAME_BYTES];
	signature_t hook;
	bool any = false;

	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);

		if (!field->check)
			continue;
		element_type(e, field, type, sizeof(type));
		bzero(&hook, sizeof(hook));
		format_into(hook.return_type, sizeof(hook.return_type), "bool");
		format_into(hook.name, sizeof(hook.name), "%s",
		    declare(e, field->line, "%s_check_%s", owner->name,
		    field->name));
		format_into(hook.parameters[0].type, NAME_BYTES, "const %s *",
		    e->schema->context);
		hook.parameters[0].name = "context";
		format_into(hook.parameters[1].type, NAME_BYTES, "uint32_t");
		hook.parameters[1].name = "index";
		format_into(hook.parameters[2].type, NAME_BYTES, "const %s *",
		    type);
		hook.parameters[2].name = "element";
		format_into(hook.parameters[3].type, NAME_BYTES,
		    "const char **");
		hook.parameters[3].name = "why";
		hook.parameter_count = 4;
		put_prototype(out, storage, &hook);
		any = true;
	}
	if ((owner->hooks & SS_HOOK_RELATIONS) != 0) {
		bzero(&hook, sizeof(hook));
		format_into(hook.return_type, NAME_BYTES, "cm2_status_t");
		format_into(hook.name, NAME_BYTES, "%s", declare(e,
		    owner->line, "%s_relations_hook", owner->name));
		format_into(hook.parameters[0].type, NAME_BYTES, "const %s_t *",
		    owner->name);
		hook.parameters[0].name = "state";
		format_into(hook.parameters[1].type, NAME_BYTES, "const %s *",
		    e->schema->context);
		hook.parameters[1].name = "context";
		format_into(hook.parameters[2].type, NAME_BYTES,
		    "cm2_error_t *");
		hook.parameters[2].name = "error";
		hook.parameter_count = 3;
		put_prototype(out, storage, &hook);
		any = true;
	}
	if ((owner->hooks & SS_HOOK_RESET) != 0 && owner->reset_count > 0) {
		bzero(&hook, sizeof(hook));
		format_into(hook.return_type, NAME_BYTES, "void");
		format_into(hook.name, NAME_BYTES, "%s", declare(e,
		    owner->line, "%s_reset_hook", owner->name));
		format_into(hook.parameters[0].type, NAME_BYTES, "%s_t *",
		    owner->name);
		hook.parameters[0].name = "state";
		format_into(hook.parameters[1].type, NAME_BYTES, "const %s *",
		    e->schema->context);
		hook.parameters[1].name = "context";
		format_into(hook.parameters[2].type, NAME_BYTES, "%s_reset_t",
		    owner->name);
		hook.parameters[2].name = "kind";
		hook.parameter_count = 3;
		put_prototype(out, storage, &hook);
		any = true;
	}
	if ((owner->hooks & SS_HOOK_LIVE) != 0) {
		bzero(&hook, sizeof(hook));
		format_into(hook.return_type, NAME_BYTES, "uint32_t");
		format_into(hook.name, NAME_BYTES, "%s", declare(e,
		    owner->line, "%s_live", owner->name));
		format_into(hook.parameters[0].type, NAME_BYTES, "const %s *",
		    e->schema->context);
		hook.parameters[0].name = "context";
		format_into(hook.parameters[1].type, NAME_BYTES, "%s_field_t",
		    owner->name);
		hook.parameters[1].name = "field";
		hook.parameter_count = 2;
		put_prototype(out, storage, &hook);
		any = true;
	}

	/* A private owner's access hooks. */
	for (uint32_t i = 0; i < owner->field_count && !ss_owner_is_public(
	    owner); i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		const ss_owner_t *nested = nested_owner(e, field);

		bzero(&hook, sizeof(hook));
		format_into(hook.parameters[1].type, NAME_BYTES, "uint32_t");
		hook.parameters[1].name = "index";
		hook.parameter_count = 2;
		if (nests_private(e, field)) {
			format_into(hook.return_type, NAME_BYTES,
			    "const %s_t *", nested->name);
			format_into(hook.name, NAME_BYTES, "%s", declare(e,
			    field->line, "%s_ref_%s", owner->name,
			    field->name));
			format_into(hook.parameters[0].type, NAME_BYTES,
			    "const %s_t *", owner->name);
			hook.parameters[0].name = "state";
			put_prototype(out, storage, &hook);
			if ((field->sets & CM2_SCHEMA_SAVED) == 0)
				continue;
			format_into(hook.return_type, NAME_BYTES, "%s_t *",
			    nested->name);
			format_into(hook.name, NAME_BYTES, "%s", declare(e,
			    field->line, "%s_mut_%s", owner->name,
			    field->name));
			format_into(hook.parameters[0].type, NAME_BYTES,
			    "%s_t *", owner->name);
			put_prototype(out, storage, &hook);
			continue;
		}

		element_type(e, field, type, sizeof(type));
		format_into(hook.return_type, NAME_BYTES, "void");
		format_into(hook.name, NAME_BYTES, "%s", declare(e,
		    field->line, "%s_get_%s", owner->name, field->name));
		format_into(hook.parameters[0].type, NAME_BYTES,
		    "const %s_t *", owner->name);
		hook.parameters[0].name = "state";
		format_into(hook.parameters[2].type, NAME_BYTES, "%s *", type);
		hook.parameters[2].name = "element";
		hook.parameter_count = 3;
		put_prototype(out, storage, &hook);
		if (!has_set_hook(e, field))
			continue;
		format_into(hook.name, NAME_BYTES, "%s", declare(e,
		    field->line, "%s_set_%s", owner->name, field->name));
		format_into(hook.parameters[0].type, NAME_BYTES, "%s_t *",
		    owner->name);
		format_into(hook.parameters[2].type, NAME_BYTES, "const %s *",
		    type);
		put_prototype(out, storage, &hook);
	}
	if (any || !ss_owner_is_public(owner))
		text_put(out, "\n");
}

/*
 * The source: the public owners' functions and field tables, after the
 * static assertions that check what the generator cannot evaluate.
 */
static void
emit_source(const emitter_t *e, text_t *out)
{
	const ss_schema_t *schema = e->schema;
	const char *headers[3];
	bool restores = false;

	/* A restore allocates its copy. */
	for (uint32_t o = 0; o < schema->owner_count; o++) {
		if (ss_owner_is_public(&schema->owners[o]) &&
		    schema->owners[o].restore)
			restores = true;
	}
	put_file_comment(e, out, "The public owners' "
	    "functions and field tables.");
	put_system_includes(out, restores);
	headers[0] = "core/internal.h";
	headers[1] = "core/schema.h";
	headers[2] = se_include_name(schema->outputs[SS_OUTPUT_FUNCTIONS]);
	put_includes(out, headers, CM2_NITEMS(headers));

	for (uint32_t o = 0; o < schema->owner_count; o++) {
		const ss_owner_t *owner = &schema->owners[o];

		if (!ss_owner_is_public(owner))
			continue;
		emit_owner_functions(e, owner, out);
	}
	/* The last function's blank line is the file's end. */
	if (out->length > 0 && out->bytes[out->length - 1] == '\n' &&
	    out->length > 1 && out->bytes[out->length - 2] == '\n')
		out->bytes[--out->length] = '\0';
}

/*
 * The private include: the private owners' structs, field constants,
 * hooks and functions, all static, for the one file that owns them.
 */
static void
emit_private_include(const emitter_t *e, text_t *out)
{
	const ss_schema_t *schema = e->schema;
	const char *headers[3];
	char upper_owner[NAME_BYTES], purpose[EXPRESSION_BYTES];

	format_into(purpose, sizeof(purpose), "The private owners' structs, "
	    "hooks and functions. Exactly one C file, %s, the owning file of "
	    "the private owners, includes it: it declares their typedefs "
	    "before the include and defines the hooks after it, so no other "
	    "file can call a hook or reach a private struct.", schema->owning);
	put_file_comment(e, out, purpose);
	put_system_includes(out, false);
	headers[0] = "core/internal.h";
	headers[1] = "core/schema.h";
	headers[2] = se_include_name(schema->outputs[SS_OUTPUT_FUNCTIONS]);
	put_includes(out, headers, CM2_NITEMS(headers));

	for (uint32_t o = 0; o < schema->owner_count; o++) {
		const ss_owner_t *owner = &schema->owners[o];

		if (ss_owner_is_public(owner))
			continue;
		emit_struct(e, owner, out);
		upper(owner->name, upper_owner, sizeof(upper_owner));
		text_put(out, "/* The fields of %s_t, in schema order. */\n",
		    owner->name);
		text_put(out, "typedef enum %s_field {\n", owner->name);
		for (uint32_t i = 0; i < owner->field_count; i++) {
			const ss_field_t *field = owner_field(e, owner, i);
			char upper_field[NAME_BYTES];

			upper(field->name, upper_field, sizeof(upper_field));
			text_put(out, "\t%s%s\n", declare(e, field->line,
			    "%s_FIELD_%s", upper_owner, upper_field),
			    i + 1 < owner->field_count ? "," : "");
		}
		text_put(out, "} %s;\n\n", declare(e, owner->line,
		    "%s_field_t", owner->name));
		emit_hook_prototypes(e, owner, out);
	}
	for (uint32_t o = 0; o < schema->owner_count; o++) {
		const ss_owner_t *owner = &schema->owners[o];

		if (ss_owner_is_public(owner))
			continue;
		emit_owner_functions(e, owner, out);
	}
	if (out->length > 1 && out->bytes[out->length - 1] == '\n' &&
	    out->bytes[out->length - 2] == '\n')
		out->bytes[--out->length] = '\0';
}

/* An owner's assertions and functions, in the order of function_t. */
static void
emit_owner_functions(const emitter_t *e, const ss_owner_t *owner,
    text_t *out)
{
	emit_assertions(e, owner, out);
	if (owner->form == SS_FORM_DECLARED)
		emit_declared_assertions(e, owner, out);
	if (owner_has_live(e, owner))
		emit_live_count(e, owner, out);
	emit_encode(e, owner, out);
	emit_max_bytes(e, owner, out);
	emit_parameters(e, owner, out);
	emit_parse(e, owner, out);
	emit_relations(e, owner, out);
	emit_differs(e, owner, out);
	emit_layout(e, owner, out);
	if (!ss_owner_is_public(owner))
		return;
	emit_check(e, owner, out);
	if (owner->reset_count > 0)
		emit_reset(e, owner, out);
	if (owner->restore)
		emit_restore(e, owner, out);
	emit_fields_table(e, owner, out);
}

/*
 * The bounds a C constant leaves open, which the reader could not check:
 * counts, maxima, masks, values, a length field's maximum against its
 * array's count, and the size of a ctype= the reader does not know.
 */
static void
emit_assertions(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	char text[EXPRESSION_BYTES], other[EXPRESSION_BYTES];
	char kind_bound[64];
	size_t before = out->length;

	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		char where[NAME_BYTES];

		format_into(where, sizeof(where), "%s.%s", owner->name,
		    field->name);
		if (!ss_quantity_is_number(field->count))
			put_line(out, 0, "_Static_assert(%s >= 1 && %s <= "
			    "UINT32_MAX, \"%s: count= from 1 to 2^32 - 1\");",
			    field->count.constant, field->count.constant,
			    where);
		if (is_integer(field) && field->kind != SS_KIND_BOOL) {
			if (field->kind == SS_KIND_ENUM)
				number_text(e->schema->enums[
				    field->enum_index].value_count - 1,
				    kind_bound, sizeof(kind_bound));
			else
				number_text(ss_width_max(field->width),
				    kind_bound, sizeof(kind_bound));
			bound_text(field->maximum, text, sizeof(text));
			if (!ss_quantity_is_number(field->maximum))
				put_line(out, 0, "_Static_assert(%s <= %s, "
				    "\"%s: max= within the kind\");", text,
				    kind_bound, where);
			number_text(ss_width_max(field->width), kind_bound,
			    sizeof(kind_bound));
			bound_text(field->mask, text, sizeof(text));
			if (!ss_quantity_is_number(field->mask))
				put_line(out, 0, "_Static_assert((%s & "
				    "~(uint64_t)%s) == 0, \"%s: mask= within "
				    "the kind\");", text, kind_bound, where);
		}
		emit_value_assertions(owner, field, out);
		if (field->length != SS_NONE) {
			const ss_field_t *length =
			    &e->schema->fields[field->length];

			bound_text(length->maximum, text, sizeof(text));
			bound_text(field->count, other, sizeof(other));
			/* The reader compares two numbers; one name holds. */
			if ((!ss_quantity_is_number(length->maximum) ||
			    !ss_quantity_is_number(field->count)) &&
			    strcmp(text, other) != 0)
				put_line(out, 0, "_Static_assert(%s <= %s, "
				    "\"%s: its length field %s within the "
				    "count\");", text, other, where,
				    length->name);
		}
		if (field->ctype != NULL && field->kind == SS_KIND_BYTES)
			put_line(out, 0, "_Static_assert(sizeof(%s) == %u, "
			    "\"%s: ctype= of %u bytes\");", field->ctype,
			    field->width, where, field->width);
		else if (field->ctype != NULL && storage_width(field) == 0) {
			/*
			 * A type the generator does not know: unsigned, and
			 * holding the field's maximum, so it holds every
			 * value up to it, as bool, for one, does not.
			 */
			bound_text(field->maximum, text, sizeof(text));
			put_line(out, 0, "_Static_assert((uint64_t)(%s)(%s) == "
			    "%s, \"%s: ctype= holds its maximum\");",
			    field->ctype, text, text, where);
			put_line(out, 0, "_Static_assert((%s)-1 > 0, "
			    "\"%s: ctype= is unsigned\");", field->ctype,
			    where);
		}
	}
	if (out->length != before)
		text_put(out, "\n");
}

/*
 * Each value a field's restore= or reset rules give must be within the
 * field's bounds. The reader checks a number against numeric bounds;
 * whatever a C constant leaves open, a value or a max= or mask= given as
 * one, is asserted here, each value once. A value of 0 is within any
 * bound and needs no assertion.
 */
static void
emit_value_assertions(const ss_owner_t *owner, const ss_field_t *field,
    text_t *out)
{
	ss_quantity_t values[1 + SS_MAX_RESET_KINDS];
	char maximum[EXPRESSION_BYTES], mask[EXPRESSION_BYTES];
	char mask_bound[EXPRESSION_BYTES];
	char value[EXPRESSION_BYTES], label[EXPRESSION_BYTES];
	size_t value_count = 0;

	if (!is_integer(field))
		return;
	if (field->restore_given)
		values[value_count++] = field->restore.quantity;
	for (uint32_t r = 0; r < field->rule_count; r++) {
		const ss_rule_t *rule = &field->rules[r];

		if (rule->kind == SS_RULE_ZERO || rule->kind == SS_RULE_VALUE)
			values[value_count++] = rule->value.quantity;
	}

	bound_text(field->maximum, maximum, sizeof(maximum));
	/*
	 * The mask is complemented, so it must be 64 bits wide first: a
	 * constant's bound text is cast already, a literal is cast here.
	 */
	bound_text(field->mask, mask_bound, sizeof(mask_bound));
	if (ss_quantity_is_number(field->mask))
		format_into(mask, sizeof(mask), "(uint64_t)%s", mask_bound);
	else
		format_into(mask, sizeof(mask), "%s", mask_bound);
	for (size_t v = 0; v < value_count; v++) {
		bool constant = !ss_quantity_is_number(values[v]);

		if (!constant && values[v].number == 0)
			continue;
		if (repeats_value(values, v))
			continue;
		bound_text(values[v], value, sizeof(value));
		quantity_text(values[v], label, sizeof(label));
		if (constant || !ss_quantity_is_number(field->maximum))
			put_line(out, 0, "_Static_assert(%s <= %s, \"%s.%s: %s "
			    "within its maximum\");", value, maximum,
			    owner->name, field->name, label);
		if (field->mask_given &&
		    (constant || !ss_quantity_is_number(field->mask)))
			put_line(out, 0, "_Static_assert((%s & ~%s) == 0, "
			    "\"%s.%s: %s within its mask\");", value, mask,
			    owner->name, field->name, label);
	}
}

/* Whether values[v] equals a value before it, as a number or a constant. */
static bool
repeats_value(const ss_quantity_t *values, size_t v)
{
	for (size_t u = 0; u < v; u++) {
		bool both_numbers = ss_quantity_is_number(values[u]) &&
		    ss_quantity_is_number(values[v]);
		bool both_constants = !ss_quantity_is_number(values[u]) &&
		    !ss_quantity_is_number(values[v]);

		if (both_numbers && values[u].number == values[v].number)
			return (true);
		if (both_constants &&
		    strcmp(values[u].constant, values[v].constant) == 0)
			return (true);
	}
	return (false);
}

/*
 * A declared owner's struct comes from another header; these assertions
 * hold it to exactly its fields, in schema order, each of its kind's
 * size, with no padding.
 */
static void
emit_declared_assertions(const emitter_t *e, const ss_owner_t *owner,
    text_t *out)
{
	const ss_field_t *previous = NULL;
	char type[NAME_BYTES], count[EXPRESSION_BYTES];
	char pointer_type[NAME_BYTES + 8];

	put_comment(out, 0, "The declared struct holds exactly its fields, "
	    "in schema order, unpadded.");
	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		char size[EXPRESSION_BYTES];

		storage_type(e, field, type, sizeof(type));
		decimal_count_text(field->count, count, sizeof(count));
		if (is_raw_bytes(field))
			format_into(size, sizeof(size), "%s * %u", count,
			    field->width);
		else
			format_into(size, sizeof(size), "%s * sizeof(%s)",
			    count, type);
		if (previous == NULL)
			put_line(out, 0, "_Static_assert(offsetof(%s_t, %s) == "
			    "0, \"%s: %s first\");", owner->name, field->name,
			    owner->name, field->name);
		else
			put_line(out, 0, "_Static_assert(offsetof(%s_t, %s) == "
			    "offsetof(%s_t, %s) + sizeof(((%s_t *)0)->%s), "
			    "\"%s: %s after %s\");", owner->name, field->name,
			    owner->name, previous->name, owner->name,
			    previous->name, owner->name, field->name,
			    previous->name);
		put_line(out, 0, "_Static_assert(sizeof(((%s_t *)0)->%s) == "
		    "%s, \"%s: %s of its kind's size\");", owner->name,
		    field->name, size, owner->name, field->name);
		/*
		 * A size alone misses a change between types of one size,
		 * such as bool and uint8_t. _Generic compares the type of a
		 * pointer to one element, an array's first, which keeps an
		 * element that is itself an array, such as a byte string or
		 * an array typedef, from decaying to a pointer.
		 */
		if (is_raw_bytes(field)) {
			format_into(pointer_type, sizeof(pointer_type),
			    "uint8_t (*)[%u]", field->width);
			format_into(type, sizeof(type), "uint8_t[%u]",
			    field->width);
		} else {
			format_into(pointer_type, sizeof(pointer_type), "%s *",
			    type);
		}
		put_line(out, 0, "_Static_assert(_Generic(&((%s_t *)0)->%s%s, "
		    "%s: 1, default: 0), \"%s: %s of type %s\");",
		    owner->name, field->name, field->array ? "[0]" : "",
		    pointer_type, owner->name, field->name, type);
		previous = field;
	}
	if (previous != NULL)
		put_line(out, 0, "_Static_assert(sizeof(%s_t) == "
		    "offsetof(%s_t, %s) + sizeof(((%s_t *)0)->%s), \"%s: "
		    "nothing after %s\");", owner->name, owner->name,
		    previous->name,
		    owner->name, previous->name, owner->name, previous->name);
	text_put(out, "\n");
}

/*
 * T_live_count(): what the owner's live hook gives for a field, which
 * every loop over the field's elements bounds itself by, so a hook that
 * gave more than the count would stop the process rather than reach
 * past the array.
 */
static void
emit_live_count(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	signature_t signature;
	local_t local_storage[1];
	locals_t locals = LOCALS(local_storage);
	text_t body = { 0 };

	bzero(&signature, sizeof(signature));
	format_into(signature.return_type, NAME_BYTES, "uint32_t");
	format_into(signature.name, NAME_BYTES, "%s", declare(e, owner->line,
	    "%s_live_count", owner->name));
	format_into(signature.parameters[0].type, NAME_BYTES, "const %s *",
	    e->schema->context);
	signature.parameters[0].name = "context";
	format_into(signature.parameters[1].type, NAME_BYTES, "%s_field_t",
	    owner->name);
	signature.parameters[1].name = "field";
	format_into(signature.parameters[2].type, NAME_BYTES, "uint32_t");
	signature.parameters[2].name = "count";
	signature.parameter_count = 3;

	add_local(&locals, "uint32_t live", "live");
	put_line(&body, 1, "live = %s_live(context, field);", owner->name);
	put_line(&body, 1, "if (live > count)");
	put_line(&body, 2, "cm2_fatal(\"%%s: %%u elements in use of field %%d, "
	    "beyond its %%u\", \"%s_live\", live, (int)field, count);",
	    owner->name);
	put_line(&body, 1, "return (live);");
	put_comment(out, 0, "The live hook's count of a field's elements in "
	    "use, which never passes the field's count.");
	put_function(out, "static ", &signature, &locals, &body);
	text_free(&body);
}

/*
 * The signature of one of an owner's functions, or false when the owner
 * has no such function. Its parameters' names are the ones the bodies
 * use.
 */
static bool
make_signature(const emitter_t *e, const ss_owner_t *owner,
    function_t function, signature_t *s)
{
	static const char *const names[FUNCTION_COUNT] = {
		[FUNCTION_ENCODE] = "encode",
		[FUNCTION_MAX_BYTES] = "max_bytes",
		[FUNCTION_PARAMETERS] = "parameters",
		[FUNCTION_PARSE] = "parse",
		[FUNCTION_RELATIONS] = "relations",
		[FUNCTION_DIFFERS] = "differs",
		[FUNCTION_LAYOUT] = "layout",
		[FUNCTION_CHECK] = "check",
		[FUNCTION_RESET] = "reset",
		[FUNCTION_RESTORE] = "restore",
	};
	const char *t = owner->name, *c = e->schema->context;
	parameter_t *p = s->parameters;

	if (function == FUNCTION_CHECK && !ss_owner_is_public(owner))
		return (false);
	if (function == FUNCTION_RESET && (!ss_owner_is_public(owner) ||
	    owner->reset_count == 0))
		return (false);
	if (function == FUNCTION_RESTORE && !owner->restore)
		return (false);

	bzero(s, sizeof(*s));
	format_into(s->name, NAME_BYTES, "%s_%s", t, names[function]);
	switch (function) {
	case FUNCTION_ENCODE:
		format_into(s->return_type, NAME_BYTES, "void");
		format_into(p[0].type, NAME_BYTES, "const %s_t *", t);
		p[0].name = "state";
		format_into(p[1].type, NAME_BYTES, "const %s *", c);
		p[1].name = "context";
		format_into(p[2].type, NAME_BYTES,
		    "const cm2_schema_writer_t *");
		p[2].name = "writer";
		s->parameter_count = 3;
		break;
	case FUNCTION_MAX_BYTES:
		format_into(s->return_type, NAME_BYTES, "size_t");
		format_into(p[0].type, NAME_BYTES, "const %s *", c);
		p[0].name = "context";
		s->parameter_count = 1;
		break;
	case FUNCTION_PARAMETERS:
		format_into(s->return_type, NAME_BYTES, "cm2_status_t");
		format_into(p[0].type, NAME_BYTES, "const %s_t *", t);
		p[0].name = "state";
		format_into(p[1].type, NAME_BYTES, "const %s *", c);
		p[1].name = "context";
		format_into(p[2].type, NAME_BYTES, "cm2_schema_reader_t *");
		p[2].name = "reader";
		format_into(p[3].type, NAME_BYTES, "cm2_error_t *");
		p[3].name = "error";
		s->parameter_count = 4;
		break;
	case FUNCTION_PARSE:
		format_into(s->return_type, NAME_BYTES, "cm2_status_t");
		format_into(p[0].type, NAME_BYTES, "%s_t *", t);
		p[0].name = "state";
		format_into(p[1].type, NAME_BYTES, "const %s *", c);
		p[1].name = "context";
		format_into(p[2].type, NAME_BYTES, "cm2_schema_reader_t *");
		p[2].name = "reader";
		format_into(p[3].type, NAME_BYTES, "cm2_error_t *");
		p[3].name = "error";
		s->parameter_count = 4;
		break;
	case FUNCTION_RELATIONS:
	case FUNCTION_CHECK:
		format_into(s->return_type, NAME_BYTES, "cm2_status_t");
		format_into(p[0].type, NAME_BYTES, "const %s_t *", t);
		p[0].name = "state";
		format_into(p[1].type, NAME_BYTES, "const %s *", c);
		p[1].name = "context";
		format_into(p[2].type, NAME_BYTES, "cm2_error_t *");
		p[2].name = "error";
		s->parameter_count = 3;
		break;
	case FUNCTION_DIFFERS:
		format_into(s->return_type, NAME_BYTES, "bool");
		format_into(p[0].type, NAME_BYTES, "const %s_t *", t);
		p[0].name = "a";
		format_into(p[1].type, NAME_BYTES, "const %s_t *", t);
		p[1].name = "b";
		format_into(p[2].type, NAME_BYTES, "const %s *", c);
		p[2].name = "context";
		format_into(p[3].type, NAME_BYTES, "uint32_t");
		p[3].name = "set";
		format_into(p[4].type, NAME_BYTES,
		    "cm2_schema_difference_t *");
		p[4].name = "difference";
		s->parameter_count = 5;
		break;
	case FUNCTION_LAYOUT:
		format_into(s->return_type, NAME_BYTES, "void");
		format_into(p[0].type, NAME_BYTES,
		    "const cm2_schema_writer_t *");
		p[0].name = "writer";
		s->parameter_count = 1;
		break;
	case FUNCTION_RESET:
		format_into(s->return_type, NAME_BYTES, "void");
		format_into(p[0].type, NAME_BYTES, "%s_t *", t);
		p[0].name = "state";
		format_into(p[1].type, NAME_BYTES, "const %s *", c);
		p[1].name = "context";
		format_into(p[2].type, NAME_BYTES, "%s_reset_t", t);
		p[2].name = "kind";
		s->parameter_count = 3;
		break;
	case FUNCTION_RESTORE:
		format_into(s->return_type, NAME_BYTES, "cm2_status_t");
		format_into(p[0].type, NAME_BYTES, "%s_t *", t);
		p[0].name = "state";
		format_into(p[1].type, NAME_BYTES, "const %s *", c);
		p[1].name = "context";
		format_into(p[2].type, NAME_BYTES, "const uint8_t *");
		p[2].name = "bytes";
		format_into(p[3].type, NAME_BYTES, "size_t");
		p[3].name = "length";
		format_into(p[4].type, NAME_BYTES, "cm2_error_t *");
		p[4].name = "error";
		s->parameter_count = 5;
		break;
	case FUNCTION_COUNT:
		return (false);
	}
	return (true);
}

/*
 * The storage class of an owner's functions: external for a public
 * owner, whose header declares them; static for a private owner, whose
 * functions the owning file may leave unused.
 */
static const char *
function_storage(const ss_owner_t *owner)
{
	return (ss_owner_is_public(owner) ? "" : "static CM2_UNUSED ");
}

/* Emit a function of owner from its body; locals may be NULL. */
static void
put_owner_function(const emitter_t *e, const ss_owner_t *owner,
    function_t function, const locals_t *locals, const text_t *body,
    text_t *out)
{
	signature_t signature;

	if (!make_signature(e, owner, function, &signature))
		se_fail("no signature for %s", owner->name);
	if (!ss_owner_is_public(owner))
		declare(e, owner->line, "%s", signature.name);
	put_function(out, function_storage(owner), &signature, locals, body);
}

/*
 * T_encode() writes the saved fields' elements in use, in schema order. It
 * cannot fail: every state is canonical. It is also the one form a state
 * digest hashes, so no field outside the saved set, a transient one least
 * of all, reaches a digest, and a restored state digests as the state that
 * was saved.
 */
static void
emit_encode(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	local_t local_storage[2];
	locals_t locals = LOCALS(local_storage);
	text_t body = { 0 };

	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		unsigned int indent;

		if ((field->sets & CM2_SCHEMA_SAVED) == 0)
			continue;
		indent = open_in_use(e, owner, field, "state", NULL, 1, &body);
		emit_put_element(e, owner, field, indent, &body);
		close_loop(field, 1, &body);
	}
	add_local(&locals, "uint64_t length", "length");
	add_local(&locals, "uint64_t value", "value");
	put_owner_function(e, owner, FUNCTION_ENCODE, &locals, &body, out);
	text_free(&body);
}

/* One element's encoding, by kind. */
static void
emit_put_element(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, unsigned int indent, text_t *body)
{
	const ss_owner_t *nested = nested_owner(e, field);
	char element[EXPRESSION_BYTES], pointer[EXPRESSION_BYTES];
	char declaration[EXPRESSION_BYTES];
	unsigned int at = indent;
	bool in_block = false;

	/*
	 * Find the element: a member; a copy taken through get, an
	 * integer's into value and any other into a block's local; or a
	 * nested private owner's element through ref.
	 */
	if (owner_reach(owner) == REACH_MEMBER) {
		access(field, "state", "->", "i", element, sizeof(element));
		pointer_to(field, element, pointer, sizeof(pointer));
	} else if (is_integer(field)) {
		put_line(body, indent, "%s_get_%s(state, %s, &value);",
		    owner->name, field->name, hook_index(field));
		format_into(element, sizeof(element), "value");
	} else if (nests_private(e, field)) {
		format_into(pointer, sizeof(pointer), "%s_ref_%s(state, %s)",
		    owner->name, field->name, hook_index(field));
	} else {
		at = open_block(field, indent, body);
		in_block = true;
		element_local(e, field, "element", declaration,
		    sizeof(declaration));
		put_line(body, at, "%s;", declaration);
		text_put(body, "\n");
		format_into(element, sizeof(element), "element");
		pointer_to(field, element, pointer, sizeof(pointer));
		put_line(body, at, "%s_get_%s(state, %s, %s);", owner->name,
		    field->name, hook_index(field), pointer);
	}

	switch (field->kind) {
	case SS_KIND_UINT:
		put_line(body, at, "cm2_schema_put_u(writer, %u, %s);",
		    ss_encoded_bytes(field), element);
		break;
	case SS_KIND_ENUM:
		put_line(body, at, "cm2_schema_put_u(writer, %u, "
		    "(uint64_t)%s);", ss_encoded_bytes(field), element);
		break;
	case SS_KIND_BOOL:
		if (owner_reach(owner) == REACH_MEMBER)
			put_line(body, at, "cm2_schema_put_bool(writer, %s);",
			    element);
		else
			put_line(body, at, "cm2_schema_put_bool(writer, "
			    "%s != 0);", element);
		break;
	case SS_KIND_BYTES:
		put_line(body, at, "cm2_schema_put_bytes(writer, %s, %u);",
		    pointer, field->width);
		break;
	case SS_KIND_PROV:
		put_line(body, at, "febi_prov_encode(%s, writer);", pointer);
		break;
	case SS_KIND_RECORD:
		put_line(body, at, "cm2_schema_put_record(writer, %s);",
		    pointer);
		break;
	case SS_KIND_OWNER:
		put_line(body, at, "%s_encode(%s, context, writer);",
		    nested->name, pointer);
		break;
	}
	if (in_block)
		close_block(field, indent, body);
}

/*
 * T_max_bytes(): the longest saved form for a context, from the bounds
 * the parse enforces: every array at its count, or its live count.
 */
static void
emit_max_bytes(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	local_t local_storage[1];
	locals_t locals = LOCALS(local_storage);
	text_t body = { 0 };

	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		char element[EXPRESSION_BYTES], count[EXPRESSION_BYTES];
		char upper_owner[NAME_BYTES], upper_field[NAME_BYTES];
		char elements[2 * EXPRESSION_BYTES];

		if ((field->sets & CM2_SCHEMA_SAVED) == 0)
			continue;
		switch (field->kind) {
		case SS_KIND_UINT:
		case SS_KIND_ENUM:
			format_into(element, sizeof(element), "%u",
			    ss_encoded_bytes(field));
			break;
		case SS_KIND_BOOL:
			format_into(element, sizeof(element), "1");
			break;
		case SS_KIND_BYTES:
			format_into(element, sizeof(element), "%u",
			    field->width);
			break;
		case SS_KIND_PROV:
			format_into(element, sizeof(element),
			    "FEBI_PROV_MAX_BYTES");
			break;
		case SS_KIND_RECORD:
			format_into(element, sizeof(element),
			    "CM2_SCHEMA_RECORD_MAX_BYTES");
			break;
		case SS_KIND_OWNER:
			format_into(element, sizeof(element),
			    "%s_max_bytes(context)",
			    nested_owner(e, field)->name);
			break;
		}
		decimal_count_text(field->count, count, sizeof(count));
		if (!field->array) {
			put_line(&body, 1, "bytes += %s;\t/* %s */", element,
			    field->name);
			continue;
		}
		if (field->live) {
			upper(owner->name, upper_owner, sizeof(upper_owner));
			upper(field->name, upper_field, sizeof(upper_field));
			format_into(elements, sizeof(elements),
			    "%s_live_count(context, %s_FIELD_%s, %s)",
			    owner->name, upper_owner, upper_field, count);
		} else {
			format_into(elements, sizeof(elements), "%s", count);
		}
		put_line(&body, 1, "bytes += (size_t)%s * %s;\t/* %s */",
		    elements, element, field->name);
	}
	put_line(&body, 1, "return (bytes);");
	add_local(&locals, "size_t bytes = 0", "bytes");
	put_owner_function(e, owner, FUNCTION_MAX_BYTES, &locals,
	    &body, out);
	text_free(&body);
}

/*
 * T_parse(), the element pass: each saved element in use, in schema
 * order, decoded, checked against its bounds and check hook, compared
 * with the destination's value if a parameter, and stored; then the
 * transient fields as a restore leaves them. A length field comes before
 * its array, so the array's loop is bounded by a checked value.
 */
static void
emit_parse(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	local_t local_storage[MAX_LOCALS];
	locals_t locals = LOCALS(local_storage);
	text_t body = { 0 };
	char length_local[NAME_BYTES];

	if (traits_of(e, owner)->has_parameters) {
		put_comment(&body, 1, "Every parameter the form locates is "
		    "compared with the machine's first, so a form from another "
		    "machine is a mismatch whatever else in it is wrong.");
		put_line(&body, 1, "preflight = *reader;");
		put_line(&body, 1, "status = %s_parameters(state, context, "
		    "&preflight, &preflight_error);", owner->name);
		put_line(&body, 1, "if (status == CM2_ERR_MISMATCH) {");
		put_line(&body, 2, "if (error != NULL)");
		put_line(&body, 3, "*error = preflight_error;");
		put_line(&body, 2, "return (status);");
		put_line(&body, 1, "}");
	}
	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		const char *bound = NULL;
		unsigned int indent;

		if ((field->sets & CM2_SCHEMA_SAVED) == 0)
			continue;
		if (body.length > 0)
			text_put(&body, "\n");
		if (owner_reach(owner) == REACH_HOOKS &&
		    field->length != SS_NONE) {
			format_into(length_local, sizeof(length_local),
			    "length_%s", e->schema->fields[field->length].name);
			bound = length_local;
		}
		indent = open_in_use(e, owner, field, "state", bound, 1, &body);
		if (is_integer(field))
			emit_parse_integer(e, owner, field, indent, &body);
		else if (owner_reach(owner) == REACH_MEMBER)
			emit_parse_public_object(e, owner, field, indent,
			    &body);
		else
			emit_parse_private_object(e, owner, field, indent,
			    &body);
		close_loop(field, 1, &body);
		if (bound != NULL)
			emit_length_check(e, owner, field, &body);
	}

	if (owner_reach(owner) == REACH_MEMBER)
		emit_restore_values(e, owner, "state", "->", 1, 0, "", "",
		    &body);
	else
		emit_transient_checks(e, owner, &body);
	if (body.length > 0)
		text_put(&body, "\n");
	put_line(&body, 1, "return (CM2_OK);");

	add_local(&locals, "const char *why", "why");
	add_local(&locals, "uint64_t length", "length");
	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		char declaration[NAME_BYTES];

		if (!field->is_length || owner_reach(owner) != REACH_HOOKS)
			continue;
		format_into(length_local, sizeof(length_local), "length_%s",
		    field->name);
		format_into(declaration, sizeof(declaration), "uint64_t %s",
		    length_local);
		add_local(&locals, declaration, length_local);
	}
	add_local(&locals, "cm2_error_t preflight_error", "preflight_error");
	add_local(&locals, "cm2_schema_reader_t preflight", "preflight");
	add_local(&locals, "cm2_status_t status", "status");
	add_local(&locals, "uint64_t machine", "machine");
	add_local(&locals, "uint64_t value", "value");
	put_owner_function(e, owner, FUNCTION_PARSE, &locals,
	    &body, out);
	text_free(&body);
}

/*
 * T_parameters(): the parameter preflight. It walks the saved form as
 * the parse does, leaving the reader after it, but checks nothing a
 * parse would refuse in a value: it compares each parameter it meets
 * with the machine's, in state, and steps over every other element. A
 * length field's bound is the one check it keeps, since the elements
 * that follow it depend on it. It returns CM2_ERR_MISMATCH for the first
 * parameter unlike the machine's, CM2_ERR_INVALID when the form ends or
 * a length field leaves its bound, so the walk cannot go on, and CM2_OK
 * otherwise; the parse that calls it acts on the mismatch alone, and
 * finds anything else itself.
 */
static void
emit_parameters(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	local_t local_storage[MAX_LOCALS];
	locals_t locals = LOCALS(local_storage);
	text_t body = { 0 };
	char length_local[NAME_BYTES], declaration[NAME_BYTES];

	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		const char *bound = NULL;
		unsigned int indent;

		if ((field->sets & CM2_SCHEMA_SAVED) == 0)
			continue;
		if (body.length > 0)
			text_put(&body, "\n");
		if (field->length != SS_NONE) {
			format_into(length_local, sizeof(length_local),
			    "length_%s", e->schema->fields[field->length].name);
			bound = length_local;
		}
		indent = open_in_use(e, owner, field, "state", bound, 1, &body);
		emit_parameter_element(e, owner, field, indent, &body);
		close_loop(field, 1, &body);
	}
	if (body.length > 0)
		text_put(&body, "\n");
	put_line(&body, 1, "return (CM2_OK);");

	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);

		if (!field->is_length)
			continue;
		format_into(length_local, sizeof(length_local), "length_%s",
		    field->name);
		format_into(declaration, sizeof(declaration), "uint64_t %s",
		    length_local);
		add_local(&locals, declaration, length_local);
	}
	add_local(&locals, "cm2_status_t status", "status");
	add_local(&locals, "uint64_t machine", "machine");
	add_local(&locals, "uint64_t value", "value");
	put_owner_function(e, owner, FUNCTION_PARAMETERS, &locals, &body,
	    out);
	text_free(&body);
}

/*
 * One element of the preflight: an integer, flag or enumeration read as
 * raw bytes, a flag byte unchecked; a byte string read whole; a
 * provenance set stepped over; a nested owner's element walked by its
 * own preflight, against the machine's element. A parameter compares
 * with the machine's value, a member or, for a private owner, a copy
 * taken through get.
 */
static void
emit_parameter_element(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, unsigned int indent, text_t *body)
{
	const ss_owner_t *nested = nested_owner(e, field);
	const char *path = path_index(field), *index = hook_index(field);
	bool parameter = field->role == SS_ROLE_PARAMETER;
	bool member = owner_reach(owner) == REACH_MEMBER;
	char element[EXPRESSION_BYTES], pointer[EXPRESSION_BYTES];
	char declaration[EXPRESSION_BYTES], machine[EXPRESSION_BYTES];
	unsigned int at;

	switch (field->kind) {
	case SS_KIND_UINT:
	case SS_KIND_ENUM:
	case SS_KIND_BOOL:
		put_line(body, indent, "status = cm2_schema_get_u(reader, %u, "
		    "&value, error);", ss_encoded_bytes(field));
		put_status_return(body, indent, "prefix", field->name, path);
		if (field->is_length) {
			emit_bound_checks(field, false, indent, body);
			put_line(body, indent, "length_%s = value;",
			    field->name);
		}
		if (!parameter)
			return;
		if (member) {
			access(field, "state", "->", "i", element,
			    sizeof(element));
			format_into(machine, sizeof(machine), "(uint64_t)%s",
			    element);
		} else {
			put_line(body, indent, "%s_get_%s(state, %s, "
			    "&machine);", owner->name, field->name, index);
			format_into(machine, sizeof(machine), "machine");
		}
		put_line(body, indent, "if (value != %s)", machine);
		put_line(body, indent + 1, "return (cm2_schema_mismatch(error, "
		    "\"%s\", %s, value, %s));", field->name, path, machine);
		return;
	case SS_KIND_BYTES:
		at = open_block(field, indent, body);
		element_local(e, field, "element", declaration,
		    sizeof(declaration));
		put_line(body, at, "%s;", declaration);
		if (parameter && !member) {
			element_local(e, field, "machine_bytes", declaration,
			    sizeof(declaration));
			put_line(body, at, "%s;", declaration);
		}
		text_put(body, "\n");
		pointer_to(field, "element", pointer, sizeof(pointer));
		put_line(body, at, "status = cm2_schema_get_bytes(reader, %s, "
		    "%u, error);", pointer, field->width);
		put_status_return(body, at, "prefix", field->name, path);
		if (parameter) {
			if (member) {
				access(field, "state", "->", "i", element,
				    sizeof(element));
				pointer_to(field, element, machine,
				    sizeof(machine));
			} else {
				pointer_to(field, "machine_bytes", machine,
				    sizeof(machine));
				put_line(body, at, "%s_get_%s(state, %s, %s);",
				    owner->name, field->name, index, machine);
			}
			put_line(body, at, "if (bcmp(%s, %s, %u) != 0)",
			    pointer, machine, field->width);
			put_line(body, at + 1, "return (cm2_schema_mismatch_"
			    "bytes(error, \"%s\", %s, %s, %s, %u));",
			    field->name, path, pointer, machine, field->width);
		}
		close_block(field, indent, body);
		return;
	case SS_KIND_PROV:
		put_line(body, indent, "status = febi_prov_skip(reader, "
		    "error);");
		put_status_return(body, indent, "prefix", field->name, path);
		return;
	case SS_KIND_RECORD:
		put_line(body, indent, "status = cm2_schema_skip_record("
		    "reader, error);");
		put_status_return(body, indent, "prefix", field->name, path);
		return;
	case SS_KIND_OWNER:
		break;
	}

	/* A nested owner's element, against the machine's. */
	if (member) {
		access(field, "state", "->", "i", element, sizeof(element));
		pointer_to(field, element, pointer, sizeof(pointer));
		put_line(body, indent, "status = %s_parameters(%s, context, "
		    "reader, error);", nested->name, pointer);
		put_status_return(body, indent, "nest", field->name, path);
		return;
	}
	if (nests_private(e, field)) {
		put_line(body, indent, "status = %s_parameters(%s_ref_%s(state, "
		    "%s), context, reader, error);", nested->name, owner->name,
		    field->name, index);
		put_status_return(body, indent, "nest", field->name, path);
		return;
	}
	at = open_block(field, indent, body);
	put_line(body, at, "%s_t element;", nested->name);
	text_put(body, "\n");
	put_line(body, at, "%s_get_%s(state, %s, &element);", owner->name,
	    field->name, index);
	put_line(body, at, "status = %s_parameters(&element, context, reader, "
	    "error);", nested->name);
	put_status_return(body, at, "nest", field->name, path);
	close_block(field, indent, body);
}

/*
 * The return of a failed call whose status is in the local status: the
 * error's message gains the element's path through cm2_schema_prefix()
 * or cm2_schema_nest(), named by how, which keep the status even for a
 * caller that passes no error record.
 */
static void
put_status_return(text_t *body, unsigned int indent, const char *how,
    const char *field, const char *path)
{
	put_line(body, indent, "if (status != CM2_OK)");
	put_line(body, indent + 1, "return (cm2_schema_%s(error, status, "
	    "\"%s\", %s));", how, field, path);
}

/* Parse an integer, flag or enumeration element into value. */
static void
emit_parse_integer(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, unsigned int indent, text_t *body)
{
	const char *path = path_index(field), *index = hook_index(field);
	char element[EXPRESSION_BYTES], type[NAME_BYTES];

	if (field->kind == SS_KIND_BOOL)
		put_line(body, indent, "status = cm2_schema_get_bool(reader, "
		    "&value, error);");
	else
		put_line(body, indent, "status = cm2_schema_get_u(reader, %u, "
		    "&value, error);", ss_encoded_bytes(field));
	put_status_return(body, indent, "prefix", field->name, path);
	emit_bound_checks(field, false, indent, body);
	if (field->check)
		emit_check_hook(owner, field, "&value", indent, body);

	/*
	 * A parameter must equal the destination's value, the machine's;
	 * anything else is stored, or for a private owner's length field
	 * kept until its array's elements are stored.
	 */
	if (owner_reach(owner) == REACH_HOOKS) {
		if (field->role == SS_ROLE_PARAMETER) {
			put_line(body, indent, "%s_get_%s(state, %s, "
			    "&machine);", owner->name, field->name, index);
			put_line(body, indent, "if (value != machine)");
			put_line(body, indent + 1, "return ("
			    "cm2_schema_mismatch(error, \"%s\", %s, value, "
			    "machine));", field->name, path);
		}
		if (field->is_length)
			put_line(body, indent, "length_%s = value;",
			    field->name);
		else if (field->role != SS_ROLE_PARAMETER)
			put_line(body, indent, "%s_set_%s(state, %s, &value);",
			    owner->name, field->name, index);
		return;
	}

	access(field, "state", "->", "i", element, sizeof(element));
	if (field->role == SS_ROLE_PARAMETER) {
		put_line(body, indent, "if (value != (uint64_t)%s)", element);
		put_line(body, indent + 1, "return (cm2_schema_mismatch(error, "
		    "\"%s\", %s, value, (uint64_t)%s));", field->name, path,
		    element);
		return;
	}
	storage_type(e, field, type, sizeof(type));
	if (field->kind == SS_KIND_BOOL)
		put_line(body, indent, "%s = value != 0;", element);
	else if (strcmp(type, "uint64_t") == 0)
		put_line(body, indent, "%s = value;", element);
	else
		put_line(body, indent, "%s = (%s)value;", element, type);
}

/*
 * Parse a public owner's byte string, provenance set or nested owner's
 * element in three steps: find it, as a block's local; decode and check
 * it whole; then publish it, by comparing a parameter with the machine's
 * value or storing anything else. A nested owner's element starts as a
 * copy of its destination, so its own parameters compare with the
 * machine's.
 */
static void
emit_parse_public_object(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, unsigned int indent, text_t *body)
{
	const ss_owner_t *nested = nested_owner(e, field);
	const char *path = path_index(field);
	char declaration[EXPRESSION_BYTES], pointer[EXPRESSION_BYTES];
	char destination[EXPRESSION_BYTES];
	char destination_pointer[EXPRESSION_BYTES];
	unsigned int at;

	/* Find the element. */
	at = open_block(field, indent, body);
	access(field, "state", "->", "i", destination, sizeof(destination));
	pointer_to(field, destination, destination_pointer,
	    sizeof(destination_pointer));
	if (field->kind == SS_KIND_OWNER) {
		put_line(body, at, "%s_t element = %s;", nested->name,
		    destination);
	} else {
		element_local(e, field, "element", declaration,
		    sizeof(declaration));
		put_line(body, at, "%s;", declaration);
	}
	pointer_to(field, "element", pointer, sizeof(pointer));
	text_put(body, "\n");

	emit_decode_object(e, owner, field, pointer, at, body);

	/* Publish it. */
	if (field->kind == SS_KIND_BYTES &&
	    field->role == SS_ROLE_PARAMETER) {
		put_line(body, at, "if (bcmp(%s, %s, %u) != 0)", pointer,
		    destination_pointer, field->width);
		put_line(body, at + 1, "return (cm2_schema_mismatch_bytes("
		    "error, \"%s\", %s, %s, %s, %u));", field->name, path,
		    pointer, destination_pointer, field->width);
	} else if (field->kind == SS_KIND_BYTES) {
		put_line(body, at, "bcopy(%s, %s, %u);", pointer,
		    destination_pointer, field->width);
	} else {
		put_line(body, at, "%s = element;", destination);
	}
	close_block(field, indent, body);
}

/*
 * Parse a private owner's byte string, provenance set or nested owner's
 * element in the same three steps, through the owning file's hooks. A
 * nested private element is found through mut and parsed in place; any
 * other is a block's local, a nested public element's copied out through
 * get so its parameters compare with the machine's. A byte-string
 * parameter is published by comparing it with the machine's value, read
 * through get into a second local; anything else with a set hook through
 * set.
 */
static void
emit_parse_private_object(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, unsigned int indent, text_t *body)
{
	const ss_owner_t *nested = nested_owner(e, field);
	const char *path = path_index(field), *index = hook_index(field);
	char declaration[EXPRESSION_BYTES], pointer[EXPRESSION_BYTES];
	char machine_pointer[EXPRESSION_BYTES];
	bool bytes_parameter = field->kind == SS_KIND_BYTES &&
	    field->role == SS_ROLE_PARAMETER;
	unsigned int at;

	/* Find the element. */
	at = open_block(field, indent, body);
	if (nests_private(e, field)) {
		put_line(body, at, "%s_t *element = %s_mut_%s(state, %s);",
		    nested->name, owner->name, field->name, index);
		format_into(pointer, sizeof(pointer), "element");
	} else {
		element_local(e, field, "element", declaration,
		    sizeof(declaration));
		put_line(body, at, "%s;", declaration);
		if (bytes_parameter) {
			element_local(e, field, "machine_bytes", declaration,
			    sizeof(declaration));
			put_line(body, at, "%s;", declaration);
		}
		pointer_to(field, "element", pointer, sizeof(pointer));
	}
	text_put(body, "\n");
	if (field->kind == SS_KIND_OWNER && !nests_private(e, field))
		put_line(body, at, "%s_get_%s(state, %s, %s);", owner->name,
		    field->name, index, pointer);

	emit_decode_object(e, owner, field, pointer, at, body);

	/* Publish it. */
	if (bytes_parameter) {
		pointer_to(field, "machine_bytes", machine_pointer,
		    sizeof(machine_pointer));
		put_line(body, at, "%s_get_%s(state, %s, %s);", owner->name,
		    field->name, index, machine_pointer);
		put_line(body, at, "if (bcmp(%s, %s, %u) != 0)", pointer,
		    machine_pointer, field->width);
		put_line(body, at + 1, "return (cm2_schema_mismatch_bytes("
		    "error, \"%s\", %s, %s, %s, %u));", field->name, path,
		    pointer, machine_pointer, field->width);
	} else if (has_set_hook(e, field)) {
		put_line(body, at, "%s_set_%s(state, %s, %s);", owner->name,
		    field->name, index, pointer);
	}
	close_block(field, indent, body);
}

/*
 * Decode a byte string, provenance set or nested owner's element at
 * pointer, running a nested owner's relations, then call the field's
 * check hook on it.
 */
static void
emit_decode_object(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, const char *pointer, unsigned int at,
    text_t *body)
{
	const ss_owner_t *nested = nested_owner(e, field);
	const char *path = path_index(field);

	switch (field->kind) {
	case SS_KIND_BYTES:
		put_line(body, at, "status = cm2_schema_get_bytes(reader, %s, "
		    "%u, error);", pointer, field->width);
		put_status_return(body, at, "prefix", field->name, path);
		break;
	case SS_KIND_PROV:
		put_line(body, at, "status = febi_prov_parse(reader, %s, "
		    "error);", pointer);
		put_status_return(body, at, "prefix", field->name, path);
		break;
	case SS_KIND_RECORD:
		put_line(body, at, "status = cm2_schema_get_record(reader, %s, "
		    "error);", pointer);
		put_status_return(body, at, "prefix", field->name, path);
		break;
	case SS_KIND_OWNER:
		put_line(body, at, "status = %s_parse(%s, context, reader, "
		    "error);", nested->name, pointer);
		put_status_return(body, at, "nest", field->name, path);
		put_line(body, at, "status = %s_relations(%s, context, error);",
		    nested->name, pointer);
		put_status_return(body, at, "nest", field->name, path);
		break;
	case SS_KIND_UINT:
	case SS_KIND_BOOL:
	case SS_KIND_ENUM:
		se_fail("%s.%s is no object", owner->name, field->name);
	}
	if (field->check)
		emit_check_hook(owner, field, pointer, at, body);
}

/*
 * A private owner's length field has no set hook: storing its array's
 * elements in index order on a fresh owner gives it its value, which
 * this checks against the count the form gave.
 */
static void
emit_length_check(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, text_t *body)
{
	const ss_field_t *length = &e->schema->fields[field->length];

	put_line(body, 1, "%s_get_%s(state, 0, &value);", owner->name,
	    length->name);
	put_line(body, 1, "if (value != length_%s)", length->name);
	put_line(body, 2, "return (cm2_schema_unexpected(error, \"%s\", "
	    "CM2_SCHEMA_SCALAR, value, \"not the count of the elements of %s "
	    "stored\"));", length->name, field->name);
}

/*
 * Give a public owner's transient fields their restore= values, and the
 * fields nested in a transient field holding an owner theirs, which are
 * transient too; then run each such nested element's relations, which
 * must hold on the values it was given, as a parsed element's do. base
 * and separator reach the owner: "state" and "->" at the top, an
 * element and "." below, with one index name per depth. nest_prefix and
 * nest_suffix wrap a failed status in the cm2_schema_nest() calls that
 * put the paths of the enclosing elements in front of its message: both
 * empty at the top.
 */
static void
emit_restore_values(const emitter_t *e, const ss_owner_t *owner,
    const char *base, const char *separator, unsigned int indent,
    unsigned int depth, const char *nest_prefix, const char *nest_suffix,
    text_t *body)
{
	char index[16], element[EXPRESSION_BYTES], value[EXPRESSION_BYTES];
	char prefix[EXPRESSION_BYTES], suffix[EXPRESSION_BYTES];
	const ss_owner_t *nested;
	bool first = true;

	if (depth == 0)
		format_into(index, sizeof(index), "i");
	else
		format_into(index, sizeof(index), "i%u", depth);
	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		unsigned int at;

		if (field->role != SS_ROLE_TRANSIENT)
			continue;
		if (depth == 0 && first) {
			if (body->length > 0)
				text_put(body, "\n");
			put_comment(body, indent, "What a restore leaves in "
			    "the fields it does not read.");
		}
		first = false;
		access(field, base, separator, index, element, sizeof(element));
		switch (field->kind) {
		case SS_KIND_OWNER:
			nested = nested_owner(e, field);
			format_into(prefix, sizeof(prefix),
			    "%scm2_schema_nest(error, ", nest_prefix);
			format_into(suffix, sizeof(suffix), ", \"%s\", %s)%s",
			    field->name, field->array ? index :
			    "CM2_SCHEMA_SCALAR", nest_suffix);
			at = open_every(field, index, indent, body);
			emit_restore_values(e, nested, element, ".", at,
			    depth + 1, prefix, suffix, body);
			put_line(body, at, "status = %s_relations(&%s, "
			    "context, error);", nested->name, element);
			put_line(body, at, "if (status != CM2_OK)");
			put_line(body, at + 1, "return (%sstatus%s);", prefix,
			    suffix);
			close_loop(field, indent, body);
			break;
		case SS_KIND_BYTES:
			put_line(body, indent, "bzero(&%s%s%s, "
			    "sizeof(%s%s%s));", base, separator, field->name,
			    base, separator, field->name);
			break;
		case SS_KIND_PROV:
			at = open_every(field, index, indent, body);
			put_line(body, at, "%s = febi_prov_none();", element);
			close_loop(field, indent, body);
			break;
		case SS_KIND_RECORD:
			at = open_every(field, index, indent, body);
			put_line(body, at, "cm2_inference_record_init(&%s);",
			    element);
			close_loop(field, indent, body);
			break;
		case SS_KIND_UINT:
		case SS_KIND_BOOL:
		case SS_KIND_ENUM:
			value_text(e, field, &field->restore, false, value,
			    sizeof(value));
			at = open_every(field, index, indent, body);
			put_line(body, at, "%s = %s;", element, value);
			close_loop(field, indent, body);
			break;
		}
	}
}

/*
 * A private owner's transient fields have no set hook: its owning
 * file's writers leave them as a restore must, which this checks
 * through get.
 */
static void
emit_transient_checks(const emitter_t *e, const ss_owner_t *owner,
    text_t *body)
{
	char expected[EXPRESSION_BYTES], declaration[EXPRESSION_BYTES];
	char pointer[EXPRESSION_BYTES];
	bool first = true;

	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		unsigned int indent, at;
		const char *why;

		if (field->role != SS_ROLE_TRANSIENT)
			continue;
		if (field->kind == SS_KIND_OWNER)
			se_fail("%s.%s: a private owner's transient field "
			    "holds an owner", owner->name, field->name);
		if (first) {
			if (body->length > 0)
				text_put(body, "\n");
			put_comment(body, 1, "The owning file's writers leave "
			    "the fields a restore does not read as a restore "
			    "must.");
		}
		first = false;
		indent = open_in_use(e, owner, field, "state", NULL, 1, body);
		if (is_integer(field)) {
			value_text(e, field, &field->restore, true, expected,
			    sizeof(expected));
			put_line(body, indent, "%s_get_%s(state, %s, &value);",
			    owner->name, field->name, hook_index(field));
			put_line(body, indent, "if (value != %s)", expected);
			put_line(body, indent + 1, "return (cm2_schema_"
			    "unexpected(error, \"%s\", %s, value, \"not its "
			    "value after a restore\"));", field->name,
			    path_index(field));
			close_loop(field, 1, body);
			continue;
		}
		at = open_block(field, indent, body);
		element_local(e, field, "element", declaration,
		    sizeof(declaration));
		put_line(body, at, "%s;", declaration);
		text_put(body, "\n");
		pointer_to(field, "element", pointer, sizeof(pointer));
		put_line(body, at, "%s_get_%s(state, %s, %s);", owner->name,
		    field->name, hook_index(field), pointer);
		if (field->kind == SS_KIND_BYTES) {
			put_line(body, at, "if (!cm2_schema_zero(%s, %u))",
			    pointer, field->width);
			why = "not zero after a restore";
		} else if (field->kind == SS_KIND_RECORD) {
			put_line(body, at, "if (!cm2_inference_record_empty("
			    "%s))", pointer);
			why = "not empty after a restore";
		} else {
			put_line(body, at, "if (!febi_prov_empty(element))");
			why = "not empty after a restore";
		}
		put_line(body, at + 1, "return (cm2_schema_unexpected_element("
		    "error, \"%s\", %s, \"%s\"));", field->name,
		    path_index(field), why);
		close_block(field, indent, body);
		close_loop(field, 1, body);
	}
}

/*
 * T_relations(): the owner's unless= rules, then its relation hook.
 * Nested owners' relations ran when each element was parsed, given its
 * restore= values or checked.
 */
static void
emit_relations(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	local_t local_storage[3];
	locals_t locals = LOCALS(local_storage);
	text_t body = { 0 };

	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);

		if (field->unless != SS_NONE)
			emit_unless(e, owner, field, &body);
	}
	if ((owner->hooks & SS_HOOK_RELATIONS) != 0)
		put_line(&body, 1, "return (%s_relations_hook(state, context, "
		    "error));", owner->name);
	else
		put_line(&body, 1, "return (CM2_OK);");
	add_local(&locals, "uint64_t flag", "flag");
	add_local(&locals, "uint64_t length", "length");
	add_local(&locals, "uint64_t value", "value");
	put_owner_function(e, owner, FUNCTION_RELATIONS, &locals,
	    &body, out);
	text_free(&body);
}

/*
 * While the unless= flag is false, every element in use is zero, a set
 * or record empty. The test runs inside a block taken while the flag is
 * false, but for a public owner's scalar field, whose test names the
 * flag itself. A private owner's element is copied out through get into
 * a local, which the flag's block or the loop over the elements holds.
 */
static void
emit_unless(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, text_t *body)
{
	const ss_field_t *flag = &e->schema->fields[field->unless];
	const char *path = path_index(field);
	char element[EXPRESSION_BYTES], pointer[EXPRESSION_BYTES];
	char test[2 * EXPRESSION_BYTES], value[EXPRESSION_BYTES];
	char declaration[EXPRESSION_BYTES], why[NAME_BYTES];
	bool hooks = owner_reach(owner) == REACH_HOOKS;
	bool flag_block = hooks || field->array;
	unsigned int loop_indent = flag_block ? 2 : 1;
	unsigned int at;

	format_into(why, sizeof(why), "%s while %s is false",
	    field->kind == SS_KIND_PROV || field->kind == SS_KIND_RECORD ?
	    "not empty" : "nonzero", flag->name);
	if (hooks) {
		put_line(body, 1, "%s_get_%s(state, 0, &flag);", owner->name,
		    flag->name);
		put_line(body, 1, "if (flag == 0) {");
	} else if (field->array) {
		put_line(body, 1, "if (!state->%s) {", flag->name);
	}
	at = open_in_use(e, owner, field, "state", NULL, loop_indent, body);

	/* The element, and the test that it is not zero. */
	if (!hooks) {
		access(field, "state", "->", "i", element, sizeof(element));
		format_into(value, sizeof(value), "(uint64_t)%s", element);
	} else if (is_integer(field)) {
		put_line(body, at, "%s_get_%s(state, %s, &value);", owner->name,
		    field->name, hook_index(field));
		format_into(element, sizeof(element), "value");
		format_into(value, sizeof(value), "value");
	} else {
		element_local(e, field, "element", declaration,
		    sizeof(declaration));
		put_line(body, at, "%s;", declaration);
		text_put(body, "\n");
		format_into(element, sizeof(element), "element");
		pointer_to(field, element, pointer, sizeof(pointer));
		put_line(body, at, "%s_get_%s(state, %s, %s);", owner->name,
		    field->name, hook_index(field), pointer);
	}
	pointer_to(field, element, pointer, sizeof(pointer));
	switch (field->kind) {
	case SS_KIND_UINT:
	case SS_KIND_ENUM:
	case SS_KIND_BOOL:
		format_into(test, sizeof(test), "%s != 0", element);
		break;
	case SS_KIND_BYTES:
		format_into(test, sizeof(test), "!cm2_schema_zero(%s, %u)",
		    pointer, field->width);
		break;
	case SS_KIND_PROV:
		format_into(test, sizeof(test), "!febi_prov_empty(%s)",
		    element);
		break;
	case SS_KIND_RECORD:
		format_into(test, sizeof(test),
		    "!cm2_inference_record_empty(%s)", pointer);
		break;
	case SS_KIND_OWNER:
		se_fail("%s.%s: unless= on an owner", owner->name,
		    field->name);
	}

	if (flag_block)
		put_line(body, at, "if (%s)", test);
	else
		put_line(body, at, "if (!state->%s && %s)", flag->name, test);
	if (is_integer(field))
		put_line(body, at + 1, "return (cm2_schema_refuse(error, "
		    "\"%s\", %s, %s, \"%s\"));", field->name, path, value, why);
	else
		put_line(body, at + 1, "return (cm2_schema_refuse_element("
		    "error, \"%s\", %s, \"%s\"));", field->name, path, why);
	close_loop(field, loop_indent, body);
	if (flag_block)
		put_line(body, 1, "}");
}

/*
 * T_differs(): the first difference between two states over one set, in
 * schema order, a length field before its array.
 */
static void
emit_differs(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	local_t local_storage[3];
	locals_t locals = LOCALS(local_storage);
	text_t body = { 0 };
	char sets[NAME_BYTES];

	put_line(&body, 1, "cm2_schema_require_set(set, \"%s_differs\");",
	    owner->name);
	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		unsigned int at = 1, indent;

		if ((field->sets & SET_ALL) != SET_ALL) {
			sets_text(field->sets, sets, sizeof(sets));
			put_line(&body, 1, "if ((set & (%s)) != 0) {", sets);
			at = 2;
		}
		indent = open_in_use(e, owner, field, "a", NULL, at, &body);
		emit_differs_element(e, owner, field, indent, &body);
		close_loop(field, at, &body);
		if (at == 2)
			put_line(&body, 1, "}");
	}
	put_line(&body, 1, "return (false);");
	add_local(&locals, "uint64_t a_value", "a_value");
	add_local(&locals, "uint64_t b_value", "b_value");
	add_local(&locals, "uint64_t length", "length");
	put_owner_function(e, owner, FUNCTION_DIFFERS, &locals,
	    &body, out);
	text_free(&body);
}

static void
emit_differs_element(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, unsigned int indent, text_t *body)
{
	const ss_owner_t *nested = nested_owner(e, field);
	const char *path = path_index(field), *index = hook_index(field);
	const char *cast;
	char a[EXPRESSION_BYTES], b[EXPRESSION_BYTES];
	char a_pointer[EXPRESSION_BYTES], b_pointer[EXPRESSION_BYTES];
	char declaration[EXPRESSION_BYTES];
	unsigned int at = indent;
	bool in_block = false;

	if (owner_reach(owner) == REACH_MEMBER) {
		access(field, "a", "->", "i", a, sizeof(a));
		access(field, "b", "->", "i", b, sizeof(b));
	} else if (is_integer(field)) {
		put_line(body, indent, "%s_get_%s(a, %s, &a_value);",
		    owner->name, field->name, index);
		put_line(body, indent, "%s_get_%s(b, %s, &b_value);",
		    owner->name, field->name, index);
		format_into(a, sizeof(a), "a_value");
		format_into(b, sizeof(b), "b_value");
	} else if (nests_private(e, field)) {
		put_line(body, indent, "if (%s_differs(%s_ref_%s(a, %s), "
		    "%s_ref_%s(b, %s), context, set, difference))",
		    nested->name, owner->name, field->name, index, owner->name,
		    field->name, index);
		put_line(body, indent + 1, "return (cm2_schema_differ_nest("
		    "difference, \"%s\", %s));", field->name, path);
		return;
	} else {
		at = open_block(field, indent, body);
		in_block = true;
		element_local(e, field, "a_element", declaration,
		    sizeof(declaration));
		put_line(body, at, "%s;", declaration);
		element_local(e, field, "b_element", declaration,
		    sizeof(declaration));
		put_line(body, at, "%s;", declaration);
		text_put(body, "\n");
		format_into(a, sizeof(a), "a_element");
		format_into(b, sizeof(b), "b_element");
		pointer_to(field, a, a_pointer, sizeof(a_pointer));
		pointer_to(field, b, b_pointer, sizeof(b_pointer));
		put_line(body, at, "%s_get_%s(a, %s, %s);", owner->name,
		    field->name, index, a_pointer);
		put_line(body, at, "%s_get_%s(b, %s, %s);", owner->name,
		    field->name, index, b_pointer);
	}
	pointer_to(field, a, a_pointer, sizeof(a_pointer));
	pointer_to(field, b, b_pointer, sizeof(b_pointer));

	switch (field->kind) {
	case SS_KIND_UINT:
	case SS_KIND_BOOL:
	case SS_KIND_ENUM:
		/* A member needs a cast; a get hook's value is a uint64_t. */
		cast = owner_reach(owner) == REACH_MEMBER ? "(uint64_t)" : "";
		put_line(body, at, "if (%s != %s)", a, b);
		put_line(body, at + 1, "return (cm2_schema_differ(difference, "
		    "\"%s\", %s, %s%s, %s%s));", field->name, path, cast, a,
		    cast, b);
		break;
	case SS_KIND_BYTES:
		put_line(body, at, "if (bcmp(%s, %s, %u) != 0)", a_pointer,
		    b_pointer, field->width);
		put_line(body, at + 1, "return (cm2_schema_differ(difference, "
		    "\"%s\", %s, 0, 0));", field->name, path);
		break;
	case SS_KIND_PROV:
		put_line(body, at, "if (!febi_prov_equal(%s, %s))", a, b);
		put_line(body, at + 1, "return (cm2_schema_differ(difference, "
		    "\"%s\", %s, 0, 0));", field->name, path);
		break;
	case SS_KIND_RECORD:
		put_line(body, at, "if (bcmp(%s, %s, "
		    "sizeof(cm2_inference_record_t)) != 0)", a_pointer,
		    b_pointer);
		put_line(body, at + 1, "return (cm2_schema_differ(difference, "
		    "\"%s\", %s, 0, 0));", field->name, path);
		break;
	case SS_KIND_OWNER:
		put_line(body, at, "if (%s_differs(%s, %s, context, set, "
		    "difference))", nested->name, a_pointer, b_pointer);
		put_line(body, at + 1, "return (cm2_schema_differ_nest("
		    "difference, \"%s\", %s));", field->name, path);
		break;
	}
	if (in_block)
		close_block(field, indent, body);
}

/*
 * T_layout(): the owner's lines of a snapshot's layout text, the rules by
 * which its saved form is read. It writes every owner the owner reaches
 * through its saved fields, itself among them, and every enumeration a
 * saved field of those owners uses, each once and in declaration order, so
 * each comes before the owners that use it: an enumeration as "enum NAME
 * value=NUMBER ...", an owner as "owner NAME" followed by one "field" line
 * per saved field in encoding order. The lines come from the model the
 * encode and parse come from, so a change to how the form is read changes
 * the text.
 */
static void
emit_layout(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	const ss_schema_t *schema = e->schema;
	bool reached_owners[SS_MAX_OWNERS], used_enums[SS_MAX_ENUMS];
	text_t body = { 0 };

	mark_layout_reach(e, owner, reached_owners, used_enums);
	for (uint32_t d = 0; d < schema->declaration_count; d++) {
		const ss_declaration_t *declaration = &schema->declarations[d];

		if (!declaration->is_owner && used_enums[declaration->index])
			emit_layout_enum(&schema->enums[declaration->index],
			    &body);
		else if (declaration->is_owner &&
		    reached_owners[declaration->index])
			emit_layout_owner(e,
			    &schema->owners[declaration->index], &body);
	}
	put_owner_function(e, owner, FUNCTION_LAYOUT, NULL, &body, out);
	text_free(&body);
}

/*
 * Mark the owners owner reaches through saved fields, and the
 * enumerations their saved fields use. An owner nests only owners
 * declared above it, so one pass from owner down to the first owner
 * meets every reached owner after the owner that reaches it.
 */
static void
mark_layout_reach(const emitter_t *e, const ss_owner_t *owner,
    bool *reached_owners, bool *used_enums)
{
	uint32_t first = (uint32_t)(owner - e->schema->owners);

	bzero(reached_owners, SS_MAX_OWNERS * sizeof(*reached_owners));
	bzero(used_enums, SS_MAX_ENUMS * sizeof(*used_enums));
	reached_owners[first] = true;
	for (uint32_t o = first + 1; o-- > 0;) {
		const ss_owner_t *reached = &e->schema->owners[o];

		if (!reached_owners[o])
			continue;
		for (uint32_t i = 0; i < reached->field_count; i++) {
			const ss_field_t *field = owner_field(e, reached, i);

			if ((field->sets & CM2_SCHEMA_SAVED) == 0)
				continue;
			if (field->kind == SS_KIND_OWNER)
				reached_owners[field->nested] = true;
			else if (field->kind == SS_KIND_ENUM)
				used_enums[field->enum_index] = true;
		}
	}
}

/* An enumeration's line: each value's name and its number. */
static void
emit_layout_enum(const ss_enum_t *en, text_t *body)
{
	text_t line = { 0 };

	text_put(&line, "enum %s", en->name);
	for (uint32_t v = 0; v < en->value_count; v++)
		text_put(&line, " %s=%u", en->values[v], v);
	text_put(&line, "\\n");
	put_text_call(body, text_string(&line));
	text_free(&line);
}

/*
 * An owner's lines: its name, then each saved field's name, kind, count,
 * and live or length field. A count the schema gives as a C constant is
 * formatted from the constant when the text is written.
 */
static void
emit_layout_owner(const emitter_t *e, const ss_owner_t *owner, text_t *body)
{
	char line[EXPRESSION_BYTES], kind[NAME_BYTES], tail[NAME_BYTES];

	format_into(line, sizeof(line), "owner %s\\n", owner->name);
	put_text_call(body, line);
	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);

		if ((field->sets & CM2_SCHEMA_SAVED) == 0)
			continue;
		layout_kind_text(e, field, kind, sizeof(kind));
		if (field->live)
			format_into(tail, sizeof(tail), " live\\n");
		else if (field->length != SS_NONE)
			format_into(tail, sizeof(tail), " length=%s\\n",
			    e->schema->fields[field->length].name);
		else
			format_into(tail, sizeof(tail), "\\n");

		if (!field->array) {
			format_into(line, sizeof(line), "field %s %s%s",
			    field->name, kind, tail);
			put_text_call(body, line);
		} else if (field->count.constant == NULL) {
			format_into(line, sizeof(line),
			    "field %s %s count=%llu%s", field->name, kind,
			    (unsigned long long)field->count.number, tail);
			put_text_call(body, line);
		} else {
			format_into(line, sizeof(line), "field %s %s count=",
			    field->name, kind);
			put_text_call(body, line);
			put_line(body, 1, "cm2_schema_put_decimal(writer, "
			    "(uint64_t)(%s));", field->count.constant);
			put_text_call(body, tail);
		}
	}
}

/* A field's kind as the layout text names it. */
static void
layout_kind_text(const emitter_t *e, const ss_field_t *field, char *out,
    size_t size)
{
	switch (field->kind) {
	case SS_KIND_UINT:
		format_into(out, size, "u%u", field->width);
		return;
	case SS_KIND_BOOL:
		format_into(out, size, "bool");
		return;
	case SS_KIND_ENUM:
		format_into(out, size, "enum:%s",
		    e->schema->enums[field->enum_index].name);
		return;
	case SS_KIND_BYTES:
		format_into(out, size, "bytes:%u", field->width);
		return;
	case SS_KIND_PROV:
		format_into(out, size, "prov");
		return;
	case SS_KIND_RECORD:
		format_into(out, size, "record");
		return;
	case SS_KIND_OWNER:
		format_into(out, size, "owner:%s",
		    nested_owner(e, field)->name);
		return;
	}
}

/*
 * A statement writing text, already escaped for a C string literal, to
 * the layout's writer. A literal too long for its line is split at its
 * spaces into adjacent literals on continuation lines, which C joins.
 */
static void
put_text_call(text_t *body, const char *text)
{
	static const char lead[] = "\tcm2_schema_put_text(writer, \"";
	static const char continuation[] = "\t    \"";
	const char *rest = text;
	const char *prefix = lead;

	for (;;) {
		unsigned int start = columns_after(0, prefix, strlen(prefix));
		size_t length = strlen(rest), cut = 0;

		/* The last piece ends the call: a quote, ");" and a newline. */
		if (columns_after(start, rest, length) + 3 <= LINE_COLUMNS) {
			text_put(body, "%s%s\");\n", prefix, rest);
			return;
		}
		/* Take as many words, each with its space, as fit. */
		for (size_t i = 0; i < length; i++) {
			if (rest[i] != ' ')
				continue;
			if (columns_after(start, rest, i + 1) + 1 >
			    LINE_COLUMNS)
				break;
			cut = i + 1;
		}
		if (cut == 0) {
			text_put(body, "%s%s\");\n", prefix, rest);
			return;
		}
		text_put(body, "%s%.*s\"\n", prefix, (int)cut, rest);
		rest += cut;
		prefix = continuation;
	}
}

/*
 * T_check(): a parse's element checks on a state in memory, nested
 * owners, transient ones included, through their own check when it can
 * refuse anything (owner_traits_t.check_refuses), then T_relations().
 */
static void
emit_check(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	local_t local_storage[3];
	locals_t locals = LOCALS(local_storage);
	text_t body = { 0 };

	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);

		if (check_emits_field(e, field))
			emit_check_field(e, owner, field, &body);
	}
	put_line(&body, 1, "return (%s_relations(state, context, error));",
	    owner->name);
	add_local(&locals, "const char *why", "why");
	add_local(&locals, "cm2_status_t status", "status");
	add_local(&locals, "uint64_t value", "value");
	put_owner_function(e, owner, FUNCTION_CHECK, &locals,
	    &body, out);
	text_free(&body);
}

static void
emit_check_field(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, text_t *body)
{
	const ss_owner_t *nested = nested_owner(e, field);
	const char *path = path_index(field);
	char element[EXPRESSION_BYTES], pointer[EXPRESSION_BYTES];
	unsigned int at;

	at = open_in_use(e, owner, field, "state", NULL, 1, body);
	access(field, "state", "->", "i", element, sizeof(element));
	pointer_to(field, element, pointer, sizeof(pointer));
	switch (field->kind) {
	case SS_KIND_UINT:
	case SS_KIND_BOOL:
	case SS_KIND_ENUM:
		if (field->kind == SS_KIND_ENUM)
			put_line(body, at, "value = (uint64_t)%s;", element);
		else
			put_line(body, at, "value = %s;", element);
		emit_bound_checks(field, true, at, body);
		if (field->check)
			emit_check_hook(owner, field, "&value", at, body);
		break;
	case SS_KIND_BYTES:
		emit_check_hook(owner, field, pointer, at, body);
		break;
	case SS_KIND_PROV:
		put_line(body, at, "if (!febi_prov_valid(%s))", element);
		put_line(body, at + 1, "return (cm2_schema_refuse_element("
		    "error, \"%s\", %s, \"names an inference outside the "
		    "registry\"));", field->name, path);
		if (field->check)
			emit_check_hook(owner, field, pointer, at, body);
		break;
	case SS_KIND_RECORD:
		put_line(body, at, "if (!cm2_schema_record_valid(%s))",
		    pointer);
		put_line(body, at + 1, "return (cm2_schema_refuse_element("
		    "error, \"%s\", %s, \"holds NONE or a cycle of 2^63 or "
		    "more\"));", field->name, path);
		if (field->check)
			emit_check_hook(owner, field, pointer, at, body);
		break;
	case SS_KIND_OWNER:
		put_line(body, at, "status = %s_check(%s, context, error);",
		    nested->name, pointer);
		put_status_return(body, at, "nest", field->name, path);
		if (field->check)
			emit_check_hook(owner, field, pointer, at, body);
		break;
	}
	close_loop(field, 1, body);
}

/*
 * T_reset(): one reset kind's rules, each field's in schema order, then
 * the reset hook if any rule of the kind leaves a field to it.
 */
static void
emit_reset(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	char upper_owner[NAME_BYTES], upper_kind[NAME_BYTES];
	text_t body = { 0 };

	upper(owner->name, upper_owner, sizeof(upper_owner));
	put_line(&body, 1, "switch (kind) {");
	for (uint32_t k = 0; k < owner->reset_count; k++) {
		const char *kind = owner->reset_kinds[k];

		upper(kind, upper_kind, sizeof(upper_kind));
		put_line(&body, 1, "case %s_RESET_%s:", upper_owner,
		    upper_kind);
		for (uint32_t i = 0; i < owner->field_count; i++) {
			const ss_field_t *field = owner_field(e, owner, i);

			for (uint32_t r = 0; r < field->rule_count; r++) {
				if (strcmp(field->rules[r].reset_kind,
				    kind) == 0)
					emit_reset_rule(e, owner, field,
					    &field->rules[r], &body);
			}
		}
		if (kind_has_hook_rule(e, owner, kind))
			put_line(&body, 2, "%s_reset_hook(state, context, "
			    "kind);", owner->name);
		put_line(&body, 2, "return;");
	}
	put_line(&body, 1, "}");
	put_line(&body, 1, "cm2_fatal(\"%s_reset: reset kind %%d\", "
	    "(int)kind);", owner->name);
	put_owner_function(e, owner, FUNCTION_RESET, NULL, &body, out);
	text_free(&body);
}

static void
emit_reset_rule(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, const ss_rule_t *rule, text_t *body)
{
	const ss_owner_t *nested = nested_owner(e, field);
	char element[EXPRESSION_BYTES], value[EXPRESSION_BYTES];
	char upper_nested[NAME_BYTES], upper_kind[NAME_BYTES];
	unsigned int at;

	access(field, "state", "->", "i", element, sizeof(element));
	switch (rule->kind) {
	case SS_RULE_KEEP:
	case SS_RULE_HOOK:
		return;
	case SS_RULE_NESTED:
		upper(nested->name, upper_nested, sizeof(upper_nested));
		upper(rule->reset_kind, upper_kind, sizeof(upper_kind));
		at = open_in_use(e, owner, field, "state", NULL, 2, body);
		put_line(body, at, "%s_reset(&%s, context, %s_RESET_%s);",
		    nested->name, element, upper_nested, upper_kind);
		close_loop(field, 2, body);
		return;
	case SS_RULE_ZERO:
	case SS_RULE_VALUE:
		break;
	}

	switch (field->kind) {
	case SS_KIND_BYTES:
		put_line(body, 2, "bzero(&state->%s, sizeof(state->%s));",
		    field->name, field->name);
		break;
	case SS_KIND_PROV:
		at = open_every(field, "i", 2, body);
		put_line(body, at, "%s = febi_prov_none();", element);
		close_loop(field, 2, body);
		break;
	case SS_KIND_RECORD:
		at = open_every(field, "i", 2, body);
		put_line(body, at, "cm2_inference_record_init(&%s);", element);
		close_loop(field, 2, body);
		break;
	case SS_KIND_UINT:
	case SS_KIND_BOOL:
	case SS_KIND_ENUM:
		value_text(e, field, &rule->value, false, value, sizeof(value));
		at = open_every(field, "i", 2, body);
		put_line(body, at, "%s = %s;", element, value);
		close_loop(field, 2, body);
		break;
	case SS_KIND_OWNER:
		se_fail("%s.%s: a value for an owner", owner->name,
		    field->name);
	}
}

/*
 * T_restore(): parse into a copy, refuse bytes left over, check the
 * relations, and only then assign the copy, so a refusal changes
 * nothing. The copy is on the heap, since a state can be larger than a
 * thread's stack allows (the router state, of 4096 chips, is 360 KiB); every
 * outcome after the allocation reaches the one free at the end.
 */
static void
emit_restore(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	const char *t = owner->name;
	local_t local_storage[4];
	locals_t locals = LOCALS(local_storage);
	text_t body = { 0 };
	char declaration[NAME_BYTES];

	put_line(&body, 1, "longest = %s_max_bytes(context);", t);
	put_line(&body, 1, "if (length > longest)");
	put_line(&body, 2, "return (cm2_error_set(error, CM2_ERR_INVALID, "
	    "\"%%s: a saved form of %%zu bytes, above its longest, %%zu\", "
	    "\"%s\", length, longest));", t);
	put_line(&body, 1, "restored = malloc(sizeof(*restored));");
	put_line(&body, 1, "if (restored == NULL)");
	put_line(&body, 2, "return (cm2_error_set(error, CM2_ERR_NOMEM, "
	    "\"%%s: no memory for a restore's copy\", \"%s\"));", t);
	text_put(&body, "\n");
	put_line(&body, 1, "reader.bytes = bytes;");
	put_line(&body, 1, "reader.length = length;");
	put_line(&body, 1, "reader.offset = 0;");
	put_line(&body, 1, "*restored = *state;");
	put_line(&body, 1, "status = %s_parse(restored, context, &reader, "
	    "error);", t);
	put_line(&body, 1, "if (status != CM2_OK) {");
	put_line(&body, 2, "status = cm2_schema_nest(error, status, \"%s\", "
	    "CM2_SCHEMA_SCALAR);", t);
	put_line(&body, 1, "} else if (reader.offset != length) {");
	put_line(&body, 2, "status = cm2_error_set(error, CM2_ERR_INVALID, "
	    "\"%%s: %%zu bytes left over after its saved form\", \"%s\", "
	    "length - reader.offset);", t);
	put_line(&body, 1, "} else {");
	put_line(&body, 2, "status = %s_relations(restored, context, error);",
	    t);
	put_line(&body, 2, "if (status != CM2_OK)");
	put_line(&body, 3, "status = cm2_schema_nest(error, status, "
	    "\"%s\", CM2_SCHEMA_SCALAR);", t);
	put_line(&body, 1, "}");
	text_put(&body, "\n");
	put_line(&body, 1, "if (status == CM2_OK)");
	put_line(&body, 2, "*state = *restored;");
	put_line(&body, 1, "free(restored);");
	put_line(&body, 1, "return (status);");

	add_local(&locals, "cm2_schema_reader_t reader", "reader");
	add_local(&locals, "cm2_status_t status", "status");
	add_local(&locals, "size_t longest", "longest");
	format_into(declaration, sizeof(declaration), "%s_t *restored", t);
	add_local(&locals, declaration, "restored");
	put_owner_function(e, owner, FUNCTION_RESTORE, &locals,
	    &body, out);
	text_free(&body);
}

/* T_fields[]: each field's entry, in schema order. */
static void
emit_fields_table(const emitter_t *e, const ss_owner_t *owner, text_t *out)
{
	static const char *const kinds[] = {
		[SS_KIND_UINT] = "CM2_SCHEMA_UINT",
		[SS_KIND_BOOL] = "CM2_SCHEMA_BOOL",
		[SS_KIND_ENUM] = "CM2_SCHEMA_ENUM",
		[SS_KIND_BYTES] = "CM2_SCHEMA_BYTES",
		[SS_KIND_PROV] = "CM2_SCHEMA_PROV",
		[SS_KIND_RECORD] = "CM2_SCHEMA_RECORD",
		[SS_KIND_OWNER] = "CM2_SCHEMA_OWNER",
	};
	char upper_owner[NAME_BYTES], upper_field[NAME_BYTES];
	char text[EXPRESSION_BYTES];

	upper(owner->name, upper_owner, sizeof(upper_owner));
	text_put(out, "const cm2_schema_field_t %s_fields[%s_FIELD_COUNT] = "
	    "{\n", owner->name, upper_owner);
	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);
		const ss_owner_t *nested = nested_owner(e, field);

		upper(field->name, upper_field, sizeof(upper_field));
		put_line(out, 1, "[%s_FIELD_%s] = {", upper_owner, upper_field);
		put_line(out, 2, ".name = \"%s\",", field->name);
		if (nested != NULL) {
			upper(nested->name, text, sizeof(text));
			put_line(out, 2, ".nested = %s_fields,", nested->name);
			put_line(out, 2, ".nested_count = %s_FIELD_COUNT,",
			    text);
		}
		put_line(out, 2, ".kind = %s,", kinds[field->kind]);
		sets_text(field->sets, text, sizeof(text));
		put_line(out, 2, ".sets = %s,", text);
		put_line(out, 2, ".width = %u,", is_integer(field) ?
		    field->width : 0);
		decimal_count_text(field->count, text, sizeof(text));
		put_line(out, 2, ".count = %s,", text);
		if (is_integer(field)) {
			quantity_text(field->maximum, text, sizeof(text));
			put_line(out, 2, ".maximum = %s,", text);
			quantity_text(field->mask, text, sizeof(text));
			put_line(out, 2, ".mask = %s,", text);
		}
		put_line(out, 2, ".offset = offsetof(%s_t, %s),", owner->name,
		    field->name);
		put_line(out, 2, ".size = sizeof(((%s_t *)0)->%s%s),",
		    owner->name, field->name, field->array ? "[0]" : "");
		if (field->length != SS_NONE) {
			upper(e->schema->fields[field->length].name, text,
			    sizeof(text));
			put_line(out, 2, ".length_field = %s_FIELD_%s,",
			    upper_owner, text);
		} else {
			put_line(out, 2, ".length_field = "
			    "CM2_SCHEMA_NO_FIELD,");
		}
		if (field->unless != SS_NONE) {
			upper(e->schema->fields[field->unless].name, text,
			    sizeof(text));
			put_line(out, 2, ".unless_field = %s_FIELD_%s,",
			    upper_owner, text);
		} else {
			put_line(out, 2, ".unless_field = "
			    "CM2_SCHEMA_NO_FIELD,");
		}
		if (field->array)
			put_line(out, 2, ".array = true,");
		if (field->live)
			put_line(out, 2, ".live = true,");
		put_line(out, 1, "},");
	}
	text_put(out, "};\n\n");
}

/* Whether an element's bound needs a test where it is read. */
static bool
max_check_needed(const ss_field_t *field, bool in_memory)
{
	uint32_t width;

	if (field->kind != SS_KIND_UINT && field->kind != SS_KIND_ENUM)
		return (false);
	if (!ss_quantity_is_number(field->maximum))
		return (true);
	if (!in_memory)
		return (field->maximum.number <
		    ss_width_max(8 * ss_encoded_bytes(field)));
	width = storage_width(field);
	return (width == 0 || field->maximum.number < ss_width_max(width));
}

/*
 * Refuse value above the field's maximum or outside its mask. A test
 * that the value's source cannot fail, such as a maximum of 0xff on one
 * byte read, is left out.
 */
static void
emit_bound_checks(const ss_field_t *field, bool in_memory, unsigned int indent,
    text_t *body)
{
	char bound[EXPRESSION_BYTES];

	if (max_check_needed(field, in_memory)) {
		bound_text(field->maximum, bound, sizeof(bound));
		put_line(body, indent, "if (value > %s)", bound);
		put_line(body, indent + 1, "return (cm2_schema_refuse_above("
		    "error, \"%s\", %s, value, %s));", field->name,
		    path_index(field), bound);
	}
	if (field->mask_given) {
		quantity_text(field->mask, bound, sizeof(bound));
		put_line(body, indent, "if ((value & ~(uint64_t)(%s)) != 0)",
		    bound);
		put_line(body, indent + 1, "return (cm2_schema_refuse_mask("
		    "error, \"%s\", %s, value, (uint64_t)(%s)));", field->name,
		    path_index(field), bound);
	}
}

/* Call the field's check hook on an element, refusing as it says. */
static void
emit_check_hook(const ss_owner_t *owner,
    const ss_field_t *field, const char *element_pointer,
    unsigned int indent, text_t *body)
{
	put_line(body, indent, "if (!%s_check_%s(context, %s, %s, &why))",
	    owner->name, field->name, hook_index(field), element_pointer);
	if (is_integer(field))
		put_line(body, indent + 1, "return (cm2_schema_refuse(error, "
		    "\"%s\", %s, value, why));", field->name,
		    path_index(field));
	else
		put_line(body, indent + 1, "return (cm2_schema_refuse_element("
		    "error, \"%s\", %s, why));", field->name,
		    path_index(field));
}

/*
 * Open the loop over an array's elements in use and return the indent
 * inside it; a scalar opens nothing. A caller that holds the length
 * field's value names its local in length_local; otherwise base names
 * the state the loop reads the length field from, a private owner's
 * through get into the local "length".
 */
static unsigned int
open_in_use(const emitter_t *e, const ss_owner_t *owner,
    const ss_field_t *field, const char *base, const char *length_local,
    unsigned int indent, text_t *body)
{
	char count[EXPRESSION_BYTES];
	char upper_owner[NAME_BYTES], upper_field[NAME_BYTES];
	const ss_field_t *length;

	if (!field->array)
		return (indent);
	decimal_count_text(field->count, count, sizeof(count));
	if (field->live) {
		upper(owner->name, upper_owner, sizeof(upper_owner));
		upper(field->name, upper_field, sizeof(upper_field));
		put_line(body, indent, "for (uint32_t i = 0, live = "
		    "%s_live_count(context, %s_FIELD_%s, %s); i < live; i++) {",
		    owner->name, upper_owner, upper_field, count);
	} else if (field->length == SS_NONE) {
		put_line(body, indent, "for (uint32_t i = 0; i < %s; i++) {",
		    count);
	} else {
		length = &e->schema->fields[field->length];
		if (length_local != NULL) {
			put_line(body, indent, "for (uint32_t i = 0; i < %s; "
			    "i++) {", length_local);
		} else if (owner_reach(owner) == REACH_MEMBER) {
			put_line(body, indent, "for (uint32_t i = 0; i < "
			    "%s->%s; i++) {", base, length->name);
		} else {
			put_line(body, indent, "%s_get_%s(%s, 0, &length);",
			    owner->name, length->name, base);
			put_line(body, indent, "for (uint32_t i = 0; i < "
			    "length; i++) {");
		}
	}
	return (indent + 1);
}

/* Open the loop over every element of an array, with its index name. */
static unsigned int
open_every(const ss_field_t *field, const char *index, unsigned int indent,
    text_t *body)
{
	char count[EXPRESSION_BYTES];

	if (!field->array)
		return (indent);
	decimal_count_text(field->count, count, sizeof(count));
	put_line(body, indent, "for (uint32_t %s = 0; %s < %s; %s++) {",
	    index, index, count, index);
	return (indent + 1);
}

static void
close_loop(const ss_field_t *field, unsigned int indent, text_t *body)
{
	if (field->array)
		put_line(body, indent, "}");
}

/*
 * A block for an element's locals: an array's loop body already is
 * one, so only a scalar opens its own.
 */
static unsigned int
open_block(const ss_field_t *field, unsigned int indent, text_t *body)
{
	if (field->array)
		return (indent);
	put_line(body, indent, "{");
	return (indent + 1);
}

static void
close_block(const ss_field_t *field, unsigned int indent, text_t *body)
{
	if (!field->array)
		put_line(body, indent, "}");
}

/*
 * A function definition: its return type on a line of its own, then its
 * name and parameters, each parameter its body never names marked
 * CM2_UNUSED, then the locals, if any, its body names, then the body.
 */
static void
put_function(text_t *out, const char *storage, const signature_t *signature,
    const locals_t *locals, const text_t *body)
{
	const char *text = text_string(body);
	text_t line = { 0 };
	bool any_local = false;

	text_put(out, "%s%s\n", storage, signature->return_type);
	text_put(&line, "%s(", signature->name);
	for (size_t i = 0; i < signature->parameter_count; i++) {
		const parameter_t *parameter = &signature->parameters[i];
		size_t length = strlen(parameter->type);
		const char *space = parameter->type[length - 1] == '*' ? "" :
		    " ";

		text_put(&line, "%s%s%s%s%s", i > 0 ? ", " : "",
		    parameter->type, space, parameter->name,
		    body_uses(text, parameter->name) ? "" : " CM2_UNUSED");
	}
	text_put(&line, ")");
	put_wrapped(out, "", "    ", text_string(&line));
	text_free(&line);

	text_put(out, "{\n");
	for (size_t i = 0; locals != NULL && i < locals->count; i++) {
		const local_t *local = &locals->entries[i];

		if (!body_uses(text, local->name))
			continue;
		text_put(out, "\t%s;\n", local->declaration);
		any_local = true;
	}
	if (any_local)
		text_put(out, "\n");
	text_put(out, "%s}\n\n", text);
}

/*
 * A prototype in a header's layout: the name at PROTOTYPE_NAME_COLUMN,
 * or a tab past a longer type, a pointer's star against the name.
 */
static void
put_prototype(text_t *out, const char *storage, const signature_t *signature)
{
	char type[2 * NAME_BYTES];
	const char *star = "";
	text_t line = { 0 };
	unsigned int column;
	size_t length;

	format_into(type, sizeof(type), "%s%s", storage,
	    signature->return_type);
	length = strlen(type);
	if (type[length - 1] == '*') {
		star = "*";
		type[--length] = '\0';
		while (length > 0 && type[length - 1] == ' ')
			type[--length] = '\0';
	}
	text_put(&line, "%s", type);
	column = (unsigned int)length;
	do {
		text_put(&line, "\t");
		column = (column / TAB_COLUMNS + 1) * TAB_COLUMNS;
	} while (column < PROTOTYPE_NAME_COLUMN);
	text_put(&line, "%s%s(", star, signature->name);
	for (size_t i = 0; i < signature->parameter_count; i++) {
		const parameter_t *parameter = &signature->parameters[i];
		size_t type_length = strlen(parameter->type);
		const char *space = parameter->type[type_length - 1] == '*' ?
		    "" : " ";

		text_put(&line, "%s%s%s%s", i > 0 ? ", " : "",
		    parameter->type, space, parameter->name);
	}
	text_put(&line, ");");
	put_wrapped(out, "", "\t\t    ", text_string(&line));
	text_free(&line);
}

/* Add a candidate local; one more than the array holds stops the generator. */
static void
add_local(locals_t *locals, const char *declaration, const char *name)
{
	local_t *local;

	if (locals->count >= locals->capacity)
		se_fail("more than %zu locals for %s", locals->capacity, name);
	local = &locals->entries[locals->count++];
	format_into(local->declaration, NAME_BYTES, "%s", declaration);
	format_into(local->name, NAME_BYTES, "%s", name);
}

/*
 * Whether body names the identifier name outside string and character
 * literals and comments, other than as a member after "->" or ".".
 */
static bool
body_uses(const char *body, const char *name)
{
	size_t name_length = strlen(name);
	/* Whether the last token was "." or "->". */
	bool after_member_access = false;
	const char *c = body;

	while (*c != '\0') {
		const char *start = c;

		if (*c == ' ' || *c == '\t' || *c == '\n') {
			c++;
		} else if (c[0] == '/' && c[1] == '*') {
			const char *end = strstr(c + 2, "*/");

			c = end != NULL ? end + 2 : c + strlen(c);
		} else if (*c == '"' || *c == '\'') {
			for (c++; *c != '\0' && *c != *start; c++) {
				if (*c == '\\' && c[1] != '\0')
					c++;
			}
			if (*c == *start)
				c++;
			after_member_access = false;
		} else if (is_word_char(*c)) {
			while (is_word_char(*c))
				c++;
			/* A word starting with a digit is a number. */
			if (!after_member_access &&
			    !(*start >= '0' && *start <= '9') &&
			    (size_t)(c - start) == name_length &&
			    strncmp(start, name, name_length) == 0)
				return (true);
			after_member_access = false;
		} else if (c[0] == '-' && c[1] == '>') {
			c += 2;
			after_member_access = true;
		} else {
			after_member_access = *c == '.';
			c++;
		}
	}
	return (false);
}

/* A letter, digit or '_': a character of an identifier or a number. */
static bool
is_word_char(char c)
{
	return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	    (c >= '0' && c <= '9') || c == '_');
}

/*
 * The comment each output starts with: the license, where it comes
 * from, how to change it, and what it holds.
 */
static void
put_file_comment(const emitter_t *e, text_t *out, const char *purpose)
{
	text_put(out, "/* SPDX-License-Identifier: BSD-2-Clause */\n\n");
	text_put(out, "/*\n * Generated by tools/gen/state-gen from %s.\n"
	    " * Change the schema and run \"make generate\"; do not edit this "
	    "file.\n *\n", e->schema_path);
	put_comment_lines(out, "", 0, purpose);
	text_put(out, " */\n\n");
}

/*
 * Include lines: the cm2/ headers in angle brackets, then the project's
 * own in quotes, each group sorted.
 */
static int
compare_strings(const void *a, const void *b)
{
	const char *const *left = a, *const *right = b;

	return (strcmp(*left, *right));
}

/*
 * The headers the source and the private include both begin with: the
 * system headers their functions use, the allocator's for a file whose
 * functions allocate, then cm2's error type.
 */
static void
put_system_includes(text_t *out, bool allocates)
{
	text_put(out, "#include <stdbool.h>\n#include <stddef.h>\n"
	    "#include <stdint.h>\n");
	if (allocates)
		text_put(out, "#include <stdlib.h>\n");
	text_put(out, "#include <strings.h>\n\n#include <cm2/error.h>\n\n");
}

static void
put_includes(text_t *out, const char **headers, size_t count)
{
	bool any_angle = false, any_quoted = false;

	qsort(headers, count, sizeof(headers[0]), compare_strings);
	for (size_t i = 0; i < count; i++) {
		if (strncmp(headers[i], "cm2/", 4) != 0)
			continue;
		text_put(out, "#include <%s>\n", headers[i]);
		any_angle = true;
	}
	if (any_angle)
		text_put(out, "\n");
	for (size_t i = 0; i < count; i++) {
		if (strncmp(headers[i], "cm2/", 4) == 0)
			continue;
		text_put(out, "#include \"%s\"\n", headers[i]);
		any_quoted = true;
	}
	if (any_quoted)
		text_put(out, "\n");
}

/* A statement at an indent, wrapped as put_wrapped() does. */
static void
put_line(text_t *out, unsigned int indent, const char *format, ...)
{
	char lead[32], continuation[40];
	text_t line = { 0 };
	va_list arguments;

	if (indent > 16)
		se_fail("an indent of %u", indent);
	for (unsigned int i = 0; i < indent; i++)
		lead[i] = '\t';
	lead[indent] = '\0';
	format_into(continuation, sizeof(continuation), "%s    ", lead);
	va_start(arguments, format);
	text_vput(&line, format, arguments);
	va_end(arguments);
	put_wrapped(out, lead, continuation, text_string(&line));
	text_free(&line);
}

/*
 * Write lead and text as lines of at most LINE_COLUMNS columns, the
 * later ones starting with continuation. A line ends after a ", ", an
 * "&& ", an "|| " or a " | " outside string literals, taking as much
 * text as fits. When no such place fits, as when a long function name
 * leaves no room for its first parameter, the line ends after the first
 * parenthesis that opens a call or a declarator's parameters, which is
 * as short as that line can be; text with neither stays on a longer
 * line.
 */
static void
put_wrapped(text_t *out, const char *lead, const char *continuation,
    const char *text)
{
	const char *prefix = lead, *rest = text;

	for (;;) {
		unsigned int start = columns_after(0, prefix, strlen(prefix));
		size_t length = strlen(rest), line_end = 0, next = 0;
		size_t call_end = 0;
		bool in_string = false;

		if (columns_after(start, rest, length) <= LINE_COLUMNS) {
			text_put(out, "%s%s\n", prefix, rest);
			return;
		}
		for (size_t i = 0; i + 2 < length; i++) {
			size_t end;

			if (in_string) {
				if (rest[i] == '\\')
					i++;
				else if (rest[i] == '"')
					in_string = false;
				continue;
			}
			if (rest[i] == '"') {
				in_string = true;
				continue;
			}
			if (call_end == 0 && rest[i] == '(' && i > 0 &&
			    is_word_char(rest[i - 1]) && rest[i + 1] != ')')
				call_end = i + 1;
			if (rest[i] == ',' && rest[i + 1] == ' ')
				end = i + 1;
			else if ((rest[i] == '&' || rest[i] == '|') &&
			    rest[i + 1] == rest[i] && rest[i + 2] == ' ')
				end = i + 2;
			else if (rest[i] == ' ' && rest[i + 1] == '|' &&
			    rest[i + 2] == ' ')
				end = i + 2;
			else
				continue;
			if (columns_after(start, rest, end) > LINE_COLUMNS)
				break;
			line_end = end;
			next = end + 1;
		}
		if (next == 0 && call_end != 0) {
			line_end = call_end;
			next = call_end;
		}
		if (next == 0) {
			text_put(out, "%s%s\n", prefix, rest);
			return;
		}
		text_put(out, "%s%.*s\n", prefix, (int)line_end, rest);
		rest += next;
		prefix = continuation;
	}
}

/*
 * A comment at an indent: on one line when it fits, else a block of
 * " * " lines with the words wrapped at LINE_COLUMNS.
 */
static void
put_comment(text_t *out, unsigned int indent, const char *text)
{
	char lead[32];

	if (indent > 16)
		se_fail("an indent of %u", indent);
	for (unsigned int i = 0; i < indent; i++)
		lead[i] = '\t';
	lead[indent] = '\0';
	if (indent * TAB_COLUMNS + 6 + strlen(text) <= LINE_COLUMNS) {
		text_put(out, "%s/* %s */\n", lead, text);
		return;
	}
	text_put(out, "%s/*\n", lead);
	put_comment_lines(out, lead, indent * TAB_COLUMNS, text);
	text_put(out, "%s */\n", lead);
}

/*
 * The inside of a block comment whose lines start with lead, which ends
 * at column start: the words of text on " * " lines, wrapped at
 * LINE_COLUMNS.
 */
static void
put_comment_lines(text_t *out, const char *lead, unsigned int start,
    const char *text)
{
	const char *word = text;
	unsigned int column;

	text_put(out, "%s *", lead);
	column = start + 2;
	while (*word != '\0') {
		size_t length = strcspn(word, " ");

		if (column > start + 2 && column + 1 + length > LINE_COLUMNS) {
			text_put(out, "\n%s *", lead);
			column = start + 2;
		}
		text_put(out, " %.*s", (int)length, word);
		column += 1 + (unsigned int)length;
		word += length;
		while (*word == ' ')
			word++;
	}
	text_put(out, "\n");
}

/* The column after length bytes of text written from column. */
static unsigned int
columns_after(unsigned int column, const char *text, size_t length)
{
	for (size_t i = 0; i < length; i++) {
		if (text[i] == '\t')
			column = (column / TAB_COLUMNS + 1) * TAB_COLUMNS;
		else
			column++;
	}
	return (column);
}

/*
 * Record a file-scope name the output being emitted declares, made from
 * schema line line (0 for a fixed name), and return it for printing.
 */
static const char *
declare(const emitter_t *e, unsigned int line, const char *format, ...)
{
	va_list arguments;
	const char *name;

	va_start(arguments, format);
	name = declared_vadd(e->declared, line, format, arguments);
	va_end(arguments);
	if (name == NULL)
		se_fail("a generated name is too long, or memory ran out");
	return (name);
}

/*
 * Format into a fixed buffer that must hold the whole text: a text cut
 * short would make wrong C, so one that does not fit stops the program.
 */
static void
format_into(char *out, size_t size, const char *format, ...)
{
	va_list arguments;
	int needed;

	va_start(arguments, format);
	needed = vsnprintf(out, size, format, arguments);
	va_end(arguments);
	if (needed < 0 || (size_t)needed >= size)
		se_fail("a generated text does not fit its buffer");
}

/* A name in uppercase, every character but a letter or digit as '_'. */
static void
upper(const char *name, char *out, size_t size)
{
	size_t length = strlen(name);

	if (length >= size)
		se_fail("a name does not fit its buffer");
	for (size_t i = 0; i < length; i++) {
		char c = name[i];

		if (c >= 'a' && c <= 'z')
			out[i] = (char)(c - 'a' + 'A');
		else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
			out[i] = c;
		else
			out[i] = '_';
	}
	out[length] = '\0';
}

static const ss_field_t *
owner_field(const emitter_t *e, const ss_owner_t *owner, uint32_t i)
{
	return (&e->schema->fields[owner->first_field + i]);
}

/* The owner a field of kind owner holds, or NULL. */
static const ss_owner_t *
nested_owner(const emitter_t *e, const ss_field_t *field)
{
	if (field->kind != SS_KIND_OWNER)
		return (NULL);
	return (&e->schema->owners[field->nested]);
}

static bool
owner_has_live(const emitter_t *e, const ss_owner_t *owner)
{
	for (uint32_t i = 0; i < owner->field_count; i++) {
		if (owner_field(e, owner, i)->live)
			return (true);
	}
	return (false);
}

/*
 * Fill the traits table: each owner's from its own fields and the traits
 * of the owners they nest, which are declared above it and so already
 * derived. Each owner is visited once, however often it is nested.
 */
static void
derive_traits(emitter_t *e)
{
	for (uint32_t o = 0; o < e->schema->owner_count; o++) {
		const ss_owner_t *owner = &e->schema->owners[o];
		owner_traits_t *traits = &e->traits[o];

		traits->context_free = true;
		traits->fixed_size = true;
		traits->has_parameters = false;
		traits->numeric_size = true;
		traits->numeric_bytes = 0;
		traits->check_refuses =
		    (owner->hooks & SS_HOOK_RELATIONS) != 0;
		for (uint32_t i = 0; i < owner->field_count; i++) {
			const ss_field_t *field = owner_field(e, owner, i);
			const ss_owner_t *nested = nested_owner(e, field);
			const owner_traits_t *inner = NULL;

			if (nested != NULL) {
				if ((uint32_t)(nested - e->schema->owners) >= o)
					se_fail("%s nests %s, declared below it",
					    owner->name, nested->name);
				inner = traits_of(e, nested);
			}
			if (field->live)
				traits->context_free = false;
			for (uint32_t r = 0; r < field->rule_count; r++) {
				if (field->rules[r].kind == SS_RULE_HOOK)
					traits->context_free = false;
			}
			if (inner != NULL && !inner->context_free)
				traits->context_free = false;
			if (field->unless != SS_NONE ||
			    check_emits_field(e, field))
				traits->check_refuses = true;

			if ((field->sets & CM2_SCHEMA_SAVED) == 0)
				continue;
			if ((nested == NULL &&
			    field->role == SS_ROLE_PARAMETER) ||
			    (inner != NULL && inner->has_parameters))
				traits->has_parameters = true;
			if (field->live || field->length != SS_NONE ||
			    field->kind == SS_KIND_PROV ||
			    field->kind == SS_KIND_RECORD ||
			    (inner != NULL && !inner->fixed_size)) {
				traits->fixed_size = false;
				continue;
			}
			if (field->count.constant != NULL ||
			    (inner != NULL && !inner->numeric_size)) {
				traits->numeric_size = false;
				continue;
			}
			traits->numeric_bytes = checked_add(owner,
			    traits->numeric_bytes, checked_mul(owner,
			    field->count.number, element_bytes(e, field)));
		}
		if (!traits->fixed_size)
			traits->numeric_size = false;
	}
}

static const owner_traits_t *
traits_of(const emitter_t *e, const ss_owner_t *owner)
{
	return (&e->traits[owner - e->schema->owners]);
}

/*
 * The saved bytes of one element of a field in a fixed-size owner whose
 * nested owner, if any, has a numeric length.
 */
static uint64_t
element_bytes(const emitter_t *e, const ss_field_t *field)
{
	switch (field->kind) {
	case SS_KIND_UINT:
	case SS_KIND_ENUM:
	case SS_KIND_BOOL:
		return (ss_encoded_bytes(field));
	case SS_KIND_BYTES:
		return (field->width);
	case SS_KIND_OWNER:
		return (traits_of(e, nested_owner(e, field))->numeric_bytes);
	case SS_KIND_PROV:
	case SS_KIND_RECORD:
		break;
	}
	se_fail("%s: a provenance set or record has no fixed length",
	    field->name);
}

/* Sums and products of saved lengths, refusing one past 64 bits. */
static uint64_t
checked_add(const ss_owner_t *owner, uint64_t a, uint64_t b)
{
	if (a > UINT64_MAX - b)
		se_fail("%s: a saved form longer than 2^64 - 1 bytes",
		    owner->name);
	return (a + b);
}

static uint64_t
checked_mul(const ss_owner_t *owner, uint64_t a, uint64_t b)
{
	if (b != 0 && a > UINT64_MAX / b)
		se_fail("%s: a saved form longer than 2^64 - 1 bytes",
		    owner->name);
	return (a * b);
}

/* Whether a rule of reset_kind leaves a field to the reset hook. */
static bool
kind_has_hook_rule(const emitter_t *e, const ss_owner_t *owner,
    const char *reset_kind)
{
	for (uint32_t i = 0; i < owner->field_count; i++) {
		const ss_field_t *field = owner_field(e, owner, i);

		for (uint32_t r = 0; r < field->rule_count; r++) {
			if (field->rules[r].kind == SS_RULE_HOOK &&
			    strcmp(field->rules[r].reset_kind,
			    reset_kind) == 0)
				return (true);
		}
	}
	return (false);
}

static reach_t
owner_reach(const ss_owner_t *owner)
{
	return (ss_owner_is_public(owner) ? REACH_MEMBER : REACH_HOOKS);
}

/* An integer, flag or enumeration: an element held as a number. */
static bool
is_integer(const ss_field_t *field)
{
	return (field->kind == SS_KIND_UINT || field->kind == SS_KIND_BOOL ||
	    field->kind == SS_KIND_ENUM);
}

/* A byte string with no ctype=, held as uint8_t[N]. */
static bool
is_raw_bytes(const ss_field_t *field)
{
	return (field->kind == SS_KIND_BYTES && field->ctype == NULL);
}

static bool
nests_private(const emitter_t *e, const ss_field_t *field)
{
	const ss_owner_t *nested = nested_owner(e, field);

	return (nested != NULL && !ss_owner_is_public(nested));
}

/*
 * Whether a private owner's field has a set hook: a saved field the
 * parse stores, so not a length field, which its array's elements give
 * its value, not a parameter, which must equal the machine's already,
 * and not a nested private owner, reached through mut.
 */
static bool
has_set_hook(const emitter_t *e, const ss_field_t *field)
{
	return ((field->sets & CM2_SCHEMA_SAVED) != 0 && !field->is_length &&
	    field->role != SS_ROLE_PARAMETER && !nests_private(e, field));
}

/*
 * Whether T_check() checks a field: a saved field's elements, and a
 * transient owner's, whose check holds no element checks but its
 * relations, when there is something to check. emit_check() and the
 * check_refuses trait both ask here, so the trait is what the emitter
 * emits.
 */
static bool
check_emits_field(const emitter_t *e, const ss_field_t *field)
{
	return (((field->sets & CM2_SCHEMA_SAVED) != 0 ||
	    field->kind == SS_KIND_OWNER) && needs_memory_check(e, field));
}

/*
 * Whether T_check() has anything to check in a field. A nested owner's
 * traits are derived before its users' (derive_traits()), as it is
 * declared above them.
 */
static bool
needs_memory_check(const emitter_t *e, const ss_field_t *field)
{
	switch (field->kind) {
	case SS_KIND_UINT:
	case SS_KIND_ENUM:
		return (field->check || field->mask_given ||
		    max_check_needed(field, true));
	case SS_KIND_BOOL:
	case SS_KIND_BYTES:
		return (field->check);
	case SS_KIND_PROV:
	case SS_KIND_RECORD:
		return (true);
	case SS_KIND_OWNER:
		return (field->check ||
		    traits_of(e, nested_owner(e, field))->check_refuses);
	}
	return (true);
}

/*
 * The C type of a public owner's member for a field, without a byte
 * string's dimension.
 */
static void
storage_type(const emitter_t *e, const ss_field_t *field, char *out,
    size_t size)
{
	switch (field->kind) {
	case SS_KIND_UINT:
		if (field->ctype != NULL)
			format_into(out, size, "%s", field->ctype);
		else if (field->width <= 8)
			format_into(out, size, "uint8_t");
		else if (field->width <= 16)
			format_into(out, size, "uint16_t");
		else if (field->width <= 32)
			format_into(out, size, "uint32_t");
		else
			format_into(out, size, "uint64_t");
		return;
	case SS_KIND_BOOL:
		format_into(out, size, "bool");
		return;
	case SS_KIND_ENUM:
		if (field->ctype != NULL)
			format_into(out, size, "%s", field->ctype);
		else
			format_into(out, size, "%s_t",
			    e->schema->enums[field->enum_index].name);
		return;
	case SS_KIND_BYTES:
		format_into(out, size, "%s", field->ctype != NULL ?
		    field->ctype : "uint8_t");
		return;
	case SS_KIND_PROV:
		format_into(out, size, "febi_prov_t");
		return;
	case SS_KIND_RECORD:
		format_into(out, size, "cm2_inference_record_t");
		return;
	case SS_KIND_OWNER:
		format_into(out, size, "%s_t", nested_owner(e, field)->name);
		return;
	}
}

/*
 * The type a hook receives an element as: uint64_t for an integer, flag
 * or enumeration, so every bound is tested on one type; uint8_t for a
 * raw byte string, whose N bytes the pointer addresses; otherwise the
 * element's own type.
 */
static void
element_type(const emitter_t *e, const ss_field_t *field, char *out,
    size_t size)
{
	if (is_integer(field))
		format_into(out, size, "uint64_t");
	else
		storage_type(e, field, out, size);
}

/* The declaration of a local holding one element, without its ';'. */
static void
element_local(const emitter_t *e, const ss_field_t *field, const char *name,
    char *out, size_t size)
{
	char type[NAME_BYTES];

	element_type(e, field, type, sizeof(type));
	if (is_raw_bytes(field))
		format_into(out, size, "uint8_t %s[%u]", name, field->width);
	else
		format_into(out, size, "%s %s", type, name);
}

/* The element of field at index in the owner base reaches. */
static void
access(const ss_field_t *field, const char *base, const char *separator,
    const char *index, char *out, size_t size)
{
	if (field->array)
		format_into(out, size, "%s%s%s[%s]", base, separator,
		    field->name, index);
	else
		format_into(out, size, "%s%s%s", base, separator, field->name);
}

/* A pointer to an element: a raw byte string is its own. */
static void
pointer_to(const ss_field_t *field, const char *element, char *out,
    size_t size)
{
	if (is_raw_bytes(field))
		format_into(out, size, "%s", element);
	else
		format_into(out, size, "&%s", element);
}

/* The index an element's path names, and the one its hooks receive. */
static const char *
path_index(const ss_field_t *field)
{
	return (field->array ? "i" : "CM2_SCHEMA_SCALAR");
}

static const char *
hook_index(const ss_field_t *field)
{
	return (field->array ? "i" : "0");
}

static void
quantity_text(ss_quantity_t quantity, char *out, size_t size)
{
	if (quantity.constant != NULL)
		format_into(out, size, "%s", quantity.constant);
	else
		number_text(quantity.number, out, size);
}

/*
 * A count as C: a C constant as the schema names it, a number in
 * decimal, as the schema writes it, where a mask or maximum is
 * hexadecimal (number_text()). A count is at most 2^32 - 1; one above
 * INT32_MAX takes the suffix u, so its literal is unsigned.
 */
static void
decimal_count_text(ss_quantity_t count, char *out, size_t size)
{
	if (count.constant != NULL)
		format_into(out, size, "%s", count.constant);
	else if (count.number <= INT32_MAX)
		format_into(out, size, "%llu",
		    (unsigned long long)count.number);
	else
		format_into(out, size, "%lluu",
		    (unsigned long long)count.number);
}

/*
 * A bound or value as an unsigned 64-bit expression: a C constant cast,
 * so a negative one compares as the huge value it becomes and fails its
 * static assertion, rather than slipping below a comparison with a
 * uint64_t; a number as its literal.
 */
static void
bound_text(ss_quantity_t quantity, char *out, size_t size)
{
	if (quantity.constant != NULL)
		format_into(out, size, "(uint64_t)(%s)", quantity.constant);
	else
		number_text(quantity.number, out, size);
}

/*
 * A number as a C literal: small ones in decimal, others in hexadecimal,
 * past 32 bits through UINT64_C so the literal is unsigned and wide.
 */
static void
number_text(uint64_t number, char *out, size_t size)
{
	if (number <= 9)
		format_into(out, size, "%llu", (unsigned long long)number);
	else if (number <= UINT32_MAX)
		format_into(out, size, "0x%llx", (unsigned long long)number);
	else
		format_into(out, size, "UINT64_C(0x%llx)",
		    (unsigned long long)number);
}

/*
 * A value as C: an enumeration's constant, a C constant, a flag as
 * false or true (or 0 and 1 for_comparison with a uint64_t), or a
 * number.
 */
static void
value_text(const emitter_t *e, const ss_field_t *field,
    const ss_value_t *value, bool for_comparison, char *out, size_t size)
{
	const ss_enum_t *enumeration;
	char name[NAME_BYTES];

	if (value->quantity.constant != NULL) {
		format_into(out, size, "%s", value->quantity.constant);
		return;
	}
	if (field->kind == SS_KIND_ENUM) {
		enumeration = &e->schema->enums[field->enum_index];
		upper(enumeration->values[value->quantity.number], name,
		    sizeof(name));
		format_into(out, size, "%s%s", enumeration->prefix, name);
		return;
	}
	if (field->kind == SS_KIND_BOOL && !for_comparison) {
		format_into(out, size, "%s", value->quantity.number != 0 ?
		    "true" : "false");
		return;
	}
	number_text(value->quantity.number, out, size);
}

/* The C expression of a set of CM2_SCHEMA_ bits: "A | B", or "0". */
static void
sets_text(uint32_t sets, char *out, size_t size)
{
	static const struct {
		uint32_t	 bit;
		const char	*name;
	} names[] = {
		{ CM2_SCHEMA_SAVED, "CM2_SCHEMA_SAVED" },
		{ CM2_SCHEMA_COMPARED, "CM2_SCHEMA_COMPARED" },
		{ CM2_SCHEMA_RESET, "CM2_SCHEMA_RESET" },
	};
	char joined[EXPRESSION_BYTES] = "";

	for (size_t i = 0; i < CM2_NITEMS(names); i++) {
		if ((sets & names[i].bit) == 0)
			continue;
		format_into(out, size, "%s%s%s", joined,
		    joined[0] != '\0' ? " | " : "", names[i].name);
		format_into(joined, sizeof(joined), "%s", out);
	}
	if (joined[0] == '\0')
		format_into(out, size, "0");
}

/*
 * The width of a public member holding an integer, when known: a
 * standard type's, or the default type's for a uN without ctype=; 0 for
 * an enumeration type or another ctype=, whose width C decides.
 */
static uint32_t
storage_width(const ss_field_t *field)
{
	char type[NAME_BYTES];

	if (field->kind == SS_KIND_BOOL)
		return (1);
	if (field->kind == SS_KIND_ENUM && field->ctype == NULL)
		return (0);
	if (field->kind != SS_KIND_UINT && field->kind != SS_KIND_ENUM)
		return (0);
	if (field->ctype == NULL) {
		if (field->width <= 8)
			return (8);
		if (field->width <= 16)
			return (16);
		if (field->width <= 32)
			return (32);
		return (64);
	}
	format_into(type, sizeof(type), "%s", field->ctype);
	if (strcmp(type, "uint8_t") == 0)
		return (8);
	if (strcmp(type, "uint16_t") == 0)
		return (16);
	if (strcmp(type, "uint32_t") == 0)
		return (32);
	if (strcmp(type, "uint64_t") == 0)
		return (64);
	return (0);
}

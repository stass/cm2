/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The test-program syntax the parser and the renderer share. The text
 * trace writes every bundle as a line of a test program, so the longest
 * line it can write must fit the parser's line and token limits and parse
 * back to the records it was rendered from. The case below builds that
 * line for every form of line, an opcode name with, on a line whose
 * opcode takes no INSTR field, the SPRINT operation whose INSTR names it
 * takes: each field, mask bits included, takes its longest value in
 * section 0 and a different longest value in the other three sections, a
 * coded field takes a code without a name in the last section so that
 * the trailing comment appears, and the line is a repeat of the largest
 * count ending at the largest cycle.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/testprog.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/program_syntax.h"
#include "array/testprog_impl.h"

#include "harness.h"

/* Fields this wide or narrower have each of their values tried. */
#define ENUMERATED_WIDTH	8

/* SPRINT-OP's values, each of which may give a line its INSTR names. */
#define SPRINT_OPS		8

/* A form of bundle line: its opcode name and its SPRINT operation. */
typedef struct line_form {
	syntax_op_t	op;
	uint32_t	sprint_op;
} line_form_t;

#define FORM_COUNT		(SYNTAX_OP_COUNT * SPRINT_OPS)

/* The form numbered f, from 0 to FORM_COUNT - 1. */
static line_form_t
form_of(int f)
{
	line_form_t form = {
		.op = (syntax_op_t)(f / SPRINT_OPS),
		.sprint_op = (uint32_t)(f % SPRINT_OPS),
	};

	return (form);
}

/* The names a line of the form takes. */
static size_t
form_fields(line_form_t form, syntax_field_t *fields)
{
	return (syntax_line_fields(form.op, form.sprint_op, fields));
}

/* The machine of the worst-case line: four sections. */
#define WORST_MACHINE							\
	"cm2-array-test 1\n"						\
	"machine processors 4096 memory-bits 64 sections 4 chip beta\n"

/* The largest cycle a trace line can name. */
#define LAST_CYCLE	(CM2_ARRAY_CYCLE_LIMIT - 1)

/* The bound of the longest trace line, as testprog.h states it. */
#define LINE_BOUND_BYTES	6293
#define LINE_BOUND_TOKENS	240

/*
 * The length a field's value takes on a line, without the name; 0 for a
 * value the line cannot write (a coded field's code without a name).
 */
static size_t
value_length(const syntax_field_t *field, uint32_t value)
{
	const char *name = syntax_field_value_name(field, value);
	char number[16];

	if (name != NULL)
		return (strlen(name));
	if (field->values == SYNTAX_VALUES_CODES)
		return (0);
	return ((size_t)snprintf(number, sizeof(number),
	    field->hex ? "0x%x" : "%u", value));
}

/*
 * The longest value of a field other than avoid (UINT32_MAX: none), and
 * not 0: every value of a narrow field, the four largest of a wide one,
 * whose numbers are its longest.
 */
static uint32_t
longest_value(const syntax_field_t *field, uint32_t avoid)
{
	uint32_t largest = (uint32_t)((UINT64_C(1) << field->width) - 1);
	uint32_t first = field->width <= ENUMERATED_WIDTH ? 1 : largest - 3;
	uint32_t best = 0;
	size_t best_length = 0;

	for (uint32_t value = first; value <= largest && value != 0;
	    value++) {
		size_t length = value_length(field, value);

		if (value != avoid && length > best_length) {
			best = value;
			best_length = length;
		}
	}
	return (best);
}

/*
 * A code of a coded field that has no name, or 0 when every code has
 * one.
 */
static uint32_t
unnamed_code(const syntax_field_t *field)
{
	uint32_t largest = (uint32_t)((UINT64_C(1) << field->width) - 1);

	if (field->values != SYNTAX_VALUES_CODES)
		return (0);
	for (uint32_t value = 1; value <= largest; value++) {
		if (syntax_field_value_name(field, value) == NULL)
			return (value);
	}
	return (0);
}

/*
 * The worst-case bundle of a form: every named field set in every
 * section, section 0 to its longest value and the others to the longest
 * other value, but SPRINT-OP, which is the form's in section 0, so the
 * line takes the form's names; and in the last section each coded field
 * that has a code without a name set to it. expected receives the
 * records a parsed line gives: the same, with the unnamed codes 0.
 */
static void
worst_bundle(line_form_t form, cm2_bundle_t *bundle, cm2_bundle_t *expected)
{
	const uint32_t last = CM2_ARRAY_MAX_SECTIONS - 1;
	syntax_field_t fields[SYNTAX_LINE_FIELDS_MAX];
	size_t count = form_fields(form, fields);

	bzero(bundle, sizeof(*bundle));
	bundle->clocked = (1U << CM2_ARRAY_MAX_SECTIONS) - 1;
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		syntax_line_start(form.op, &bundle->section[s]);
	for (size_t f = 0; f < count; f++) {
		bool sprint_op = fields[f].kind == SYNTAX_FIELD_BUNDLE &&
		    fields[f].bundle == BUNDLE_FIELD_SPRINT_OP;
		uint32_t value0 = sprint_op ? form.sprint_op :
		    longest_value(&fields[f], UINT32_MAX);
		uint32_t other = longest_value(&fields[f], value0);

		syntax_field_set(&fields[f], &bundle->section[0], value0);
		for (uint32_t s = 1; s < CM2_ARRAY_MAX_SECTIONS; s++)
			syntax_field_set(&fields[f], &bundle->section[s],
			    other);
	}
	*expected = *bundle;
	for (size_t f = 0; f < count; f++) {
		uint32_t code = unnamed_code(&fields[f]);

		if (code == 0)
			continue;
		syntax_field_set(&fields[f], &bundle->section[last], code);
		syntax_field_set(&fields[f], &expected->section[last], 0);
	}
}

/*
 * The repeat line and the stopping lines the text trace writes for a
 * bundle, as one program after the worst-case machine line. Returns the
 * text, which the caller frees, or NULL.
 */
static char *
render_trace(const cm2_bundle_t *bundle)
{
	cm2_array_stop_info_t stop = { .cycle = LAST_CYCLE,
	    .reason_value = ARRAY_STOP_PART_UNMODELED,
	    .reason = array_stop_reasons[ARRAY_STOP_PART_UNMODELED].name };
	cm2_array_text_trace_t trace;
	cm2_array_trace_sink_t sink;
	char *text = NULL;
	size_t size = 0;
	FILE *stream;

	stream = open_memstream(&text, &size);
	if (stream == NULL)
		return (NULL);
	(void)fputs(WORST_MACHINE, stream);
	cm2_array_text_trace(&trace, stream, false, 0, &sink);
	sink.repeat(sink.self, LAST_CYCLE - (CM2_TESTPROG_MAX_REPEAT - 1),
	    CM2_TESTPROG_MAX_REPEAT, 1, CM2_ARRAY_MAX_SECTIONS, bundle);
	sink.stop(sink.self, &stop, CM2_ARRAY_MAX_SECTIONS, bundle);
	if (fclose(stream) != 0) {
		free(text);
		return (NULL);
	}
	return (text);
}

/* The longest line of text, without its line end. */
static size_t
longest_line(const char *text)
{
	size_t longest = 0;

	while (*text != '\0') {
		size_t length = strcspn(text, "\n");

		if (length > longest)
			longest = length;
		text += length;
		if (*text == '\n')
			text++;
	}
	return (longest);
}

/* The same mask and records: fields, chip selects and inference masks. */
static bool
records_equal(const cm2_bundle_t *a, const cm2_bundle_t *b)
{
	if (a->clocked != b->clocked)
		return (false);
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		const cm2_section_record_t *x = &a->section[s];
		const cm2_section_record_t *y = &b->section[s];

		if (!cm2_cycle_fields_equal(&x->fields, &y->fields) ||
		    x->chip_select != y->chip_select ||
		    x->provenance != y->provenance ||
		    x->inferred != y->inferred ||
		    x->seq_marks != y->seq_marks)
			return (false);
	}
	return (true);
}

/*
 * For every form of line, the worst-case lines fit the parser's limits
 * and parse back: the repeat with its count, then the stopping bundle,
 * each with the records rendered, then expect stop.
 */
static void
test_longest_line(test_context_t *context)
{
	for (int f = 0; f < FORM_COUNT; f++) {
		line_form_t form = form_of(f);
		syntax_op_t op = form.op;
		cm2_bundle_t bundle, expected;
		cm2_testprog_t *program = NULL;
		const testprog_statement_t *statement;
		uint32_t error_line;
		cm2_error_t error;
		size_t longest;
		char *text;

		worst_bundle(form, &bundle, &expected);
		text = render_trace(&bundle);
		if (!TEST_REQUIRE(context, text != NULL, "%s: the trace could "
		    "not be written", syntax_ops[op].name))
			return;
		/* The line takes the form's opcode name. */
		TEST_CHECK(context, strstr(text, "\nrepeat 1048576 ") != NULL &&
		    strncmp(strstr(text, "\nrepeat 1048576 ") + 16,
		    syntax_ops[op].name, strlen(syntax_ops[op].name)) == 0,
		    "%s, sprint-op %u: the line takes another opcode name:\n%s",
		    syntax_ops[op].name, form.sprint_op, text);
		/* The comment shows that every field was rendered. */
		TEST_CHECK(context, strstr(text, " # fields without") != NULL,
		    "%s: no comment for the unnamed fields:\n%s",
		    syntax_ops[op].name, text);
		longest = longest_line(text);
		TEST_CHECK(context, longest <= CM2_TESTPROG_MAX_LINE,
		    "%s: a %zu-byte line, beyond the %u-byte limit",
		    syntax_ops[op].name, longest, CM2_TESTPROG_MAX_LINE);
		if (!TEST_REQUIRE_STATUS(context, cm2_testprog_parse(text,
		    strlen(text), &program, &error_line, &error), CM2_OK,
		    &error)) {
			test_fail(context, __FILE__, __LINE__, "%s: line %u of"
			    "\n%s", syntax_ops[op].name, error_line, text);
			free(text);
			continue;
		}
		TEST_CHECK(context, program->statement_count == 3,
		    "%s: %zu statements, not 3", syntax_ops[op].name,
		    program->statement_count);
		for (size_t i = 0; i < program->statement_count && i < 2;
		    i++) {
			statement = &program->statements[i];
			TEST_CHECK(context, statement->kind ==
			    TESTPROG_BUNDLE && statement->u.bundle.count ==
			    (i == 0 ? CM2_TESTPROG_MAX_REPEAT : 1) &&
			    statement->u.bundle.period == 1 &&
			    records_equal(testprog_statement_records(program,
			    statement), &expected), "%s: statement %zu does "
			    "not give the rendered records:\n%s",
			    syntax_ops[op].name, i, text);
		}
		cm2_testprog_free(program);
		free(text);
	}
}

/*
 * The bound testprog.h derives for CM2_TESTPROG_MAX_LINE, recomputed
 * from the tables: for the form of line that is longest, each name
 * the line takes once per section, with a section suffix and its own
 * longest value, around the longest repeat prefix, a clocked= token, and
 * the comments a trace line has. The line of a bundle that clocks fewer
 * sections names its fields fewer times, so four sections bound it.
 */
static void
test_line_bound(test_context_t *context)
{
	static const char repeat_prefix[] = "repeat 1048576 ";
	static const char cycles_comment[] = "\t# cycles  to ";
	static const char clocked_token[] = " " SYNTAX_CLOCKED_KEY "=15";
	char last_cycle[24];
	size_t longest_line = 0, most_tokens = 0, bound, tokens;

	for (int f = 0; f < FORM_COUNT; f++) {
		syntax_field_t fields[SYNTAX_LINE_FIELDS_MAX];
		size_t count = form_fields(form_of(f), fields);
		size_t line = strlen(syntax_ops[form_of(f).op].name);

		/* Each token is " name.s=value". */
		for (size_t n = 0; n < count; n++)
			line += CM2_ARRAY_MAX_SECTIONS * (1 +
			    strlen(fields[n].name) + 2 + 1 +
			    value_length(&fields[n], longest_value(&fields[n],
			    UINT32_MAX)));
		if (line > longest_line)
			longest_line = line;
		if (count > most_tokens)
			most_tokens = count;
	}
	(void)snprintf(last_cycle, sizeof(last_cycle), "%llu",
	    (unsigned long long)LAST_CYCLE);

	bound = strlen(repeat_prefix) + longest_line + strlen(clocked_token) +
	    strlen(SYNTAX_UNNAMED_COMMENT) + strlen(cycles_comment) +
	    2 * strlen(last_cycle);
	tokens = 2 + 1 + 1 + most_tokens * CM2_ARRAY_MAX_SECTIONS;
	TEST_CHECK(context, bound <= CM2_TESTPROG_MAX_LINE, "a trace line "
	    "may take %zu bytes, beyond the %u-byte limit", bound,
	    CM2_TESTPROG_MAX_LINE);
	TEST_CHECK(context, tokens <= CM2_TESTPROG_MAX_TOKENS, "a trace "
	    "line may take %zu tokens, beyond the %u-token limit", tokens,
	    CM2_TESTPROG_MAX_TOKENS);
	/* The figures testprog.h states. */
	TEST_CHECK(context, bound == LINE_BOUND_BYTES &&
	    tokens == LINE_BOUND_TOKENS, "the bound is %zu bytes and %zu "
	    "tokens, not the %u and %u testprog.h derives", bound, tokens,
	    LINE_BOUND_BYTES, LINE_BOUND_TOKENS);
}

/* No code name of field a is a code name of field b. */
static void
check_codes_disjoint(test_context_t *context, const char *op,
    const bundle_field_t *a, const bundle_field_t *b)
{
	for (size_t i = 0; i < a->code_count; i++) {
		for (size_t j = 0; j < b->code_count; j++) {
			TEST_CHECK(context, strcmp(a->codes[i].name,
			    b->codes[j].name) != 0, "%s: %s and %s share the "
			    "code name %s", op, a->name, b->name,
			    a->codes[i].name);
		}
	}
}

/* Two fields of one line that share a name take distinct codes only. */
static void
check_shared_name(test_context_t *context, const char *op,
    const syntax_field_t *first, const syntax_field_t *second)
{
	bool codes = first->values == SYNTAX_VALUES_CODES &&
	    second->values == SYNTAX_VALUES_CODES;

	if (strcmp(first->name, second->name) != 0)
		return;
	TEST_CHECK(context, codes, "%s: %s names fields that take values "
	    "other than codes", op, first->name);
	if (codes)
		check_codes_disjoint(context, op, &bundle_fields[first->bundle],
		    &bundle_fields[second->bundle]);
}

/*
 * The parser lets the value decide between fields that share a name, and
 * then skips the order checks for that name (testprog.c,
 * resolve_assignment() and name_shared()). That is sound only while every
 * such field takes named codes only and no code name is shared, so each
 * value names exactly one field. Checked for every form of line, the
 * SPRINT layouts' names included.
 */
static void
test_shared_names(test_context_t *context)
{
	for (int f = 0; f < FORM_COUNT; f++) {
		syntax_field_t fields[SYNTAX_LINE_FIELDS_MAX];
		size_t count = form_fields(form_of(f), fields);

		for (size_t a = 0; a < count; a++) {
			for (size_t b = a + 1; b < count; b++)
				check_shared_name(context,
				    syntax_ops[form_of(f).op].name, &fields[a],
				    &fields[b]);
		}
	}
}

/*
 * The packed keys of pipeline lines place each field where the array's
 * packing macros put it.
 */
static void
test_packed_keys(test_context_t *context)
{
	const uint64_t outputs[] = {
		CM2_ARRAY_OUTPUTS_PACK(3, 0, 0, 0, 0, 0),
		CM2_ARRAY_OUTPUTS_PACK(0, 3, 0, 0, 0, 0),
		CM2_ARRAY_OUTPUTS_PACK(0, 0, 1, 0, 0, 0),
		CM2_ARRAY_OUTPUTS_PACK(0, 0, 0, 3, 0, 0),
		CM2_ARRAY_OUTPUTS_PACK(0, 0, 0, 0, 0xffff, 0),
		CM2_ARRAY_OUTPUTS_PACK(0, 0, 0, 0, 0, 3),
	};
	const uint64_t rdata[] = {
		CM2_ARRAY_RDATA_PACK(0xffff, 0),
		CM2_ARRAY_RDATA_PACK(0, 1),
	};
	const struct {
		const syntax_packed_keys_t	*keys;
		const uint64_t			*fields;
		size_t				 count;
	} tables[] = {
		{ &syntax_outputs_keys, outputs, CM2_NITEMS(outputs) },
		{ &syntax_rdata_keys, rdata, CM2_NITEMS(rdata) },
	};

	for (size_t t = 0; t < CM2_NITEMS(tables); t++) {
		if (!TEST_REQUIRE(context, tables[t].keys->count ==
		    tables[t].count, "table %zu has %zu keys, not %zu", t,
		    tables[t].keys->count, tables[t].count))
			continue;
		for (size_t k = 0; k < tables[t].count; k++) {
			const syntax_packed_key_t *key =
			    &tables[t].keys->keys[k];
			uint64_t bits = ((UINT64_C(1) << key->width) - 1) <<
			    key->shift;

			TEST_CHECK(context, bits == tables[t].fields[k],
			    "%s packs at 0x%llx, the array at 0x%llx",
			    key->name, (unsigned long long)bits,
			    (unsigned long long)tables[t].fields[k]);
		}
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_longest_line),
	TEST_CASE(test_line_bound),
	TEST_CASE(test_shared_names),
	TEST_CASE(test_packed_keys),
};

int
main(void)
{
	return (test_main("program_syntax", cases, CM2_NITEMS(cases)));
}

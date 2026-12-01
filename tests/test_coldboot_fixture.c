/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The cold-boot table reader (tests/support/coldboot_fixture.h) on tables
 * written here: the columns, the layout's words and splits, the values
 * column's assignments, groups, repeat forms and residue, the expression
 * evaluator, the packing of FIFO words, and hostile input -- malformed,
 * truncated, oversized and deeply nested. Routine names and codes are
 * invented; the real table is read only by test_coldboot_replay.c.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>

#include "support/coldboot_fixture.h"
#include "harness.h"

/* The seven columns a use line carries after its values column. */
#define REST_OF_LINE	"\torigin\treadback\t1\tsite\tctx\tstub\t-"

/* Names an expression may use in these tests: a = 5, big = 2^40. */
static bool
test_lookup(void *self CM2_UNUSED, const char *name, size_t length,
    uint64_t *value)
{
	if (length == 1 && name[0] == 'a') {
		*value = 5;
		return (true);
	}
	if (length == 3 && strncmp(name, "big", 3) == 0) {
		*value = UINT64_C(1) << 40;
		return (true);
	}
	return (false);
}

/* Parse text as a table; the status, with *fixture set on success. */
static cm2_status_t
parse_text(const char *text, coldboot_fixture_t *fixture, cm2_error_t *error)
{
	return (coldboot_fixture_parse(text, strlen(text), fixture, error));
}

/* An expression's value, which must evaluate. */
static uint64_t
value_of(test_context_t *context, const char *expr)
{
	cm2_error_t error = { 0 };
	uint64_t value = 0;

	TEST_CHECK_STATUS(context, coldboot_eval(expr, test_lookup, NULL,
	    &value, &error), CM2_OK, &error);
	return (value);
}

/* An expression that must fail, with message text in the diagnostic. */
static void
check_eval_fails(test_context_t *context, const char *expr, const char *text)
{
	cm2_error_t error = { 0 };
	uint64_t value;

	if (!TEST_REQUIRE(context, coldboot_eval(expr, test_lookup, NULL,
	    &value, &error) == CM2_ERR_INVALID, "\"%s\" evaluated", expr))
		return;
	TEST_CHECK(context, strstr(error.message, text) != NULL, "\"%s\": "
	    "the diagnostic \"%s\" does not say \"%s\"", expr, error.message,
	    text);
}

/* The evaluator's operators, precedence, functions and short cuts. */
static void
test_expressions(test_context_t *context)
{
	TEST_CHECK(context, value_of(context, "0x2004|(a<<3)") == 0x202c,
	    "or of a shift");
	TEST_CHECK(context, value_of(context, "1+2*3-4/2%3") == 5,
	    "arithmetic precedence");
	TEST_CHECK(context, value_of(context, "a==5&&a!=4||0") == 1,
	    "comparison and logic");
	TEST_CHECK(context, value_of(context, "a<=5") == 1 &&
	    value_of(context, "a>=6") == 0 && value_of(context, "a<6") == 1 &&
	    value_of(context, "a>4") == 1, "the four orderings");
	TEST_CHECK(context, value_of(context, "~0x43&0xff") == 0xbc,
	    "complement");
	TEST_CHECK(context, value_of(context, "-1") == UINT64_MAX,
	    "negation wraps");
	TEST_CHECK(context, value_of(context, "!0+!a") == 1, "not");
	TEST_CHECK(context, value_of(context, "a&1?0xff:0") == 0xff,
	    "conditional");
	TEST_CHECK(context, value_of(context, "0?1:a==5?2:3") == 2,
	    "nested conditional, right-associative");
	TEST_CHECK(context, value_of(context, "a^3") == 6, "exclusive or");
	TEST_CHECK(context, value_of(context, "bitlength(511)") == 9 &&
	    value_of(context, "bitlength(0)") == 0 &&
	    value_of(context, "bitcount(0xf0f)") == 8, "the functions");
	TEST_CHECK(context, value_of(context, "big>>40") == 1,
	    "64-bit values");
	TEST_CHECK(context, value_of(context, " ( a + 1 ) * 2 ") == 12,
	    "spaces inside");

	/* What is not taken is checked for form only. */
	TEST_CHECK(context, value_of(context, "1?a:nothing") == 5 &&
	    value_of(context, "0&&nothing") == 0 &&
	    value_of(context, "1||1/0") == 1 &&
	    value_of(context, "0?1<<64:2") == 2, "short cuts");
}

/* Malformed and hostile expressions fail with a diagnostic. */
static void
test_expression_errors(test_context_t *context)
{
	char deep[4 * COLDBOOT_EXPR_DEPTH_MAX + 8];
	size_t n = 0;

	check_eval_fails(context, "nothing+1", "nothing has no value");
	check_eval_fails(context, "1/0", "division by zero");
	check_eval_fails(context, "a%0", "division by zero");
	check_eval_fails(context, "1<<64", "shift by 64");
	check_eval_fails(context, "1?2", "without its :");
	check_eval_fails(context, "(1", "without its )");
	check_eval_fails(context, "1)", "unexpected text");
	check_eval_fails(context, "", "operand expected");
	check_eval_fails(context, "1+", "operand expected");
	check_eval_fails(context, "0x", "malformed number");
	check_eval_fails(context, "12ab", "malformed number");
	check_eval_fails(context, "0x10000000000000000", "malformed number");
	check_eval_fails(context, "a=1", "unexpected text");
	check_eval_fails(context, "f(1)", "unknown function");
	check_eval_fails(context, "1?(2:3", "without its )");

	/* Nesting deeper than the limit, by parentheses and by unary -. */
	for (int i = 0; i < COLDBOOT_EXPR_DEPTH_MAX + 1; i++)
		deep[n++] = '(';
	deep[n++] = '1';
	for (int i = 0; i < COLDBOOT_EXPR_DEPTH_MAX + 1; i++)
		deep[n++] = ')';
	deep[n] = '\0';
	check_eval_fails(context, deep, "nested too deeply");
	memset(deep, '-', COLDBOOT_EXPR_DEPTH_MAX + 2);
	deep[COLDBOOT_EXPR_DEPTH_MAX + 2] = '1';
	deep[COLDBOOT_EXPR_DEPTH_MAX + 3] = '\0';
	check_eval_fails(context, deep, "nested too deeply");
}

/*
 * A table of every form the reader takes: a host action, a use with set
 * clauses and both word forms, a range, a list, groups, a raw word, a
 * remark holding commas, and residue.
 */
static const char good_table[] =
    "# a comment line\n"
    "1\t3\tH\t-\t-\t-\t-\t-\ta host action\tflags\t-\t1\tsite\t-\t-\t-\n"
    "2\t3\tM\tROUTINE-A\t2561\t2561\t2\tset X = (ASH X 4); "
    "[2561|SOURCE] {X|DATA}\tSOURCE=700 X=0x110 (REMARK 17, WITH COMMA) "
    "DATA=0" REST_OF_LINE "\n"
    "3\t4\tM\tROUTINE-B\t2562\t2562\t2\t[2562|SOURCE] {DATA|SEL}\t"
    "SOURCE=0 SEL=0x2004|(b<<3) DATA=0, b = 0..41" REST_OF_LINE "\n"
    "4\t4\tM\tROUTINE-C\t2563\t2563\t3\tset LO = (LDB (BYTE 16 0) "
    "BOUND); set HI = (LDB (BYTE 16 16) BOUND); [2563|0] {HI|LO} {0|LO}\t"
    "BOUND=0x12345678" REST_OF_LINE "\n"
    "5\t6\tM\tROUTINE-D\t2564\t2564\t2\t[2564|INSTR] "
    "{HI-VALUE|LO-VALUE}\tINSTR=r<<2 HI-VALUE=0 LO-VALUE=0, for r = "
    "6,4,2 (NAMES, OF, THEM)" REST_OF_LINE "\n"
    "6\t7\tM\tROUTINE-E\t2565\t2565\t2\t[2565|DEST] [LENGTH|VALUE]\t"
    "DEST=3000 LENGTH=12 VALUE=1, then DEST=3012 LENGTH=12 VALUE=0"
    REST_OF_LINE "\n"
    "7\t8\tM\tROUTINE-F\t2566\t2566\t0\t[2566|0]\t(no argument), "
    "followed by one raw word TOP" REST_OF_LINE "\n"
    "8\t7\tM\tROUTINE-G\t2567\t2567\t2\t[2567|LOCATION] {HIGH|LOW}\t"
    "LOCATION=555 value 0x12345678" REST_OF_LINE "\n"
    "9\t7\tM\tROUTINE-H\t2568\t2568\t2\t[2568|SOURCE] {X|DATA}\t"
    "SOURCE=0 DATA=ones in some of its bits" REST_OF_LINE "\n"
    "10\t5\tM\tROUTINE-I\t2569\t2569\t2\t[2569|SOURCE] {0|ITEM}\t"
    "SOURCE=1 ITEM=c, c = FIRST, FIRST+8, ... below LAST" REST_OF_LINE "\n"
    "11\t8\tM\tROUTINE-J\t2570\t2570\t2\t[2570|SOURCE] {0|ITEM}\t"
    "SOURCE=700 ITEM=c, c = 0 .. LAST-1" REST_OF_LINE "\n"
    "12\t8\tM\tROUTINE-K\t2571\t2571\t1\t[2571|A]\t"
    "A=r, for r = 6 (X), 4 (Y), 2 (Z)" REST_OF_LINE "\n";

/* The columns, layouts, groups and repeat forms of good_table. */
static void
test_parse_forms(test_context_t *context)
{
	const coldboot_line_t *line;
	coldboot_fixture_t fixture;
	cm2_error_t error = { 0 };

	if (!TEST_REQUIRE_STATUS(context, parse_text(good_table, &fixture,
	    &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, fixture.count == 12, "%zu lines", fixture.count);

	line = coldboot_fixture_line(&fixture, 1);
	TEST_CHECK(context, line != NULL && line->kind == COLDBOOT_HOST &&
	    line->step == 3 && strcmp(line->values, "a host action") == 0,
	    "the host action");

	line = coldboot_fixture_line(&fixture, 2);
	TEST_CHECK(context, line->kind == COLDBOOT_USE &&
	    strcmp(line->routine, "ROUTINE-A") == 0 && line->code == 2561 &&
	    line->words == 2 && line->templates == 2 && line->splits == 0 &&
	    !line->template[0].halves_16 && line->template[1].halves_16 &&
	    strcmp(line->template[1].high, "X") == 0 && line->groups == 1 &&
	    line->group[0].count == 3 && !line->residue &&
	    line->repeat.form == COLDBOOT_REPEAT_NONE &&
	    line->repeat_numeric && line->repeat_count == 1,
	    "a use with a set clause and a remark");

	line = coldboot_fixture_line(&fixture, 3);
	TEST_CHECK(context, line->repeat.form == COLDBOOT_REPEAT_RANGE &&
	    line->repeat.variable == 'b' &&
	    strcmp(line->repeat.first, "0") == 0 &&
	    strcmp(line->repeat.last, "41") == 0 &&
	    strcmp(line->group[0].assignment[1].expr, "0x2004|(b<<3)") == 0,
	    "a range");

	line = coldboot_fixture_line(&fixture, 4);
	TEST_CHECK(context, line->splits == 2 &&
	    strcmp(line->split[1].field, "HI") == 0 &&
	    strcmp(line->split[1].source, "BOUND") == 0 &&
	    line->split[1].size == 16 && line->split[1].position == 16,
	    "two LDB splits");

	line = coldboot_fixture_line(&fixture, 5);
	TEST_CHECK(context, line->repeat.form == COLDBOOT_REPEAT_LIST &&
	    line->repeat.items == 3 && strcmp(line->repeat.item[2], "2") == 0,
	    "a list with a remark");

	line = coldboot_fixture_line(&fixture, 6);
	TEST_CHECK(context, line->groups == 2 &&
	    strcmp(line->group[1].assignment[0].expr, "3012") == 0,
	    "two groups");

	line = coldboot_fixture_line(&fixture, 7);
	TEST_CHECK(context, line->words == 0 && line->group[0].count == 0 &&
	    line->repeat.form == COLDBOOT_REPEAT_RAW_WORD &&
	    strcmp(line->repeat.raw_word, "TOP") == 0, "a raw word");

	line = coldboot_fixture_line(&fixture, 8);
	TEST_CHECK(context, line->group[0].count == 2 &&
	    strcmp(line->group[0].assignment[1].name, "VALUE") == 0,
	    "the value form");

	TEST_CHECK(context, coldboot_fixture_line(&fixture, 9)->residue &&
	    coldboot_fixture_line(&fixture, 10)->residue,
	    "prose leaves residue");
	line = coldboot_fixture_line(&fixture, 11);
	TEST_CHECK(context, !line->residue &&
	    line->repeat.form == COLDBOOT_REPEAT_RANGE &&
	    strcmp(line->repeat.last, "LAST-1") == 0, "a range with spaces");
	line = coldboot_fixture_line(&fixture, 12);
	TEST_CHECK(context, line->residue, "a list whose items carry "
	    "remarks leaves residue, not a shorter list");
	TEST_CHECK(context, coldboot_fixture_line(&fixture, 0) == NULL &&
	    coldboot_fixture_line(&fixture, 13) == NULL, "lines out of range");
	coldboot_fixture_free(&fixture);
}

/* A use's words, packed from its fields and lookup. */
static bool
pack_line(test_context_t *context, const coldboot_fixture_t *fixture,
    uint32_t seq, size_t group, uint32_t args[COLDBOOT_WORDS_MAX],
    size_t *nargs)
{
	const coldboot_line_t *line = coldboot_fixture_line(fixture, seq);
	coldboot_fields_t fields;
	cm2_error_t error = { 0 };

	bzero(&fields, sizeof(fields));
	return (TEST_REQUIRE_STATUS(context, coldboot_eval_group(line, group,
	    test_lookup, NULL, &fields, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, coldboot_pack(line, &fields,
	    test_lookup, NULL, args, nargs, &error), CM2_OK, &error));
}

/* Names for line 7's raw word and line 11's range, beside a and big. */
static bool
pack_lookup(void *self, const char *name, size_t length, uint64_t *value)
{
	if (length == 3 && strncmp(name, "TOP", 3) == 0) {
		*value = 0x2a5c;
		return (true);
	}
	return (test_lookup(self, name, length, value));
}

/* The FIFO words of good_table's uses. */
static void
test_pack(test_context_t *context)
{
	uint32_t args[COLDBOOT_WORDS_MAX];
	coldboot_fixture_t fixture;
	coldboot_fields_t fields;
	cm2_error_t error = { 0 };
	size_t nargs;

	if (!TEST_REQUIRE_STATUS(context, parse_text(good_table, &fixture,
	    &error), CM2_OK, &error))
		return;

	if (pack_line(context, &fixture, 2, 0, args, &nargs))
		TEST_CHECK(context, nargs == 2 && args[0] == 700 &&
		    args[1] == 0x01100000, "16/16: 0x%08x", args[1]);
	if (pack_line(context, &fixture, 4, 0, args, &nargs))
		TEST_CHECK(context, nargs == 3 && args[0] == 0 &&
		    args[1] == 0x12345678 && args[2] == 0x5678,
		    "splits: 0x%08x 0x%08x", args[1], args[2]);
	if (pack_line(context, &fixture, 6, 1, args, &nargs))
		TEST_CHECK(context, nargs == 2 && args[0] == 3012 &&
		    args[1] == (UINT32_C(12) << 20),
		    "12/20 of the second group: 0x%08x", args[1]);
	if (pack_line(context, &fixture, 8, 0, args, &nargs))
		TEST_CHECK(context, args[0] == 555 && args[1] == 0x12345678,
		    "the halves of VALUE: 0x%08x", args[1]);

	/* A raw word, from the caller's names. */
	bzero(&fields, sizeof(fields));
	if (TEST_REQUIRE_STATUS(context, coldboot_pack(
	    coldboot_fixture_line(&fixture, 7), &fields, pack_lookup, NULL,
	    args, &nargs, &error), CM2_OK, &error))
		TEST_CHECK(context, nargs == 2 && args[0] == 0 &&
		    args[1] == 0x2a5c, "the raw word");

	/* A field the caller sets first replaces the column's. */
	bzero(&fields, sizeof(fields));
	if (TEST_REQUIRE_STATUS(context, coldboot_fields_set(&fields, "DATA",
	    0xe00, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, coldboot_fields_set(&fields, "X",
	    0x180, &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, coldboot_eval_group(
	    coldboot_fixture_line(&fixture, 9), 0, test_lookup, NULL, &fields,
	    &error), CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, coldboot_pack(
	    coldboot_fixture_line(&fixture, 9), &fields, test_lookup, NULL,
	    args, &nargs, &error), CM2_OK, &error))
		TEST_CHECK(context, args[1] == 0x01800e00, "the caller's DATA: "
		    "0x%08x", args[1]);
	coldboot_fixture_free(&fixture);
}

/* Words that do not fit, a missing field and a wrong code fail. */
static void
test_pack_errors(test_context_t *context)
{
	static const char table[] =
	    "1\t3\tM\tR\t9\t9\t2\t[9|A] {B|C}\tA=0x100000 B=0 C=0"
	    REST_OF_LINE "\n"
	    "2\t3\tM\tR\t9\t9\t2\t[9|A] {B|C}\tA=0 B=0x10000 C=0"
	    REST_OF_LINE "\n"
	    "3\t3\tM\tR\t9\t9\t2\t[9|A] [B|C]\tA=0 B=0x1000 C=0"
	    REST_OF_LINE "\n"
	    "4\t3\tM\tR\t9\t9\t2\t[9|A] {B|C}\tA=0 B=0"
	    REST_OF_LINE "\n"
	    "5\t3\tM\tR\t9\t9\t1\t[8|A]\tA=0" REST_OF_LINE "\n"
	    "6\t3\tM\tR\t9\t9\t1\t[9|A]\tA=nothing" REST_OF_LINE "\n"
	    "7\t3\tM\tR\t9\t9\t0\t[9|0]\t(no argument), followed by one "
	    "raw word big" REST_OF_LINE "\n";
	static const char *const why[] = {
		"do not fit", "do not fit", "do not fit", "C has no value",
		"does not carry the code", "nothing has no value",
		"wider than 32 bits",
	};
	uint32_t args[COLDBOOT_WORDS_MAX];
	coldboot_fixture_t fixture;
	coldboot_fields_t fields;
	cm2_error_t error = { 0 };
	cm2_status_t status;
	size_t nargs;

	if (!TEST_REQUIRE_STATUS(context, parse_text(table, &fixture, &error),
	    CM2_OK, &error))
		return;
	for (uint32_t seq = 1; seq <= CM2_NITEMS(why); seq++) {
		const coldboot_line_t *line = coldboot_fixture_line(&fixture,
		    seq);

		bzero(&fields, sizeof(fields));
		bzero(&error, sizeof(error));
		status = coldboot_eval_group(line, 0, test_lookup, NULL,
		    &fields, &error);
		if (status == CM2_OK)
			status = coldboot_pack(line, &fields, test_lookup, NULL,
			    args, &nargs, &error);
		TEST_CHECK(context, status == CM2_ERR_INVALID &&
		    strstr(error.message, why[seq - 1]) != NULL, "line %u: "
		    "status %d, \"%s\", expected \"%s\"", (unsigned int)seq,
		    (int)status, status == CM2_OK ? "" : error.message,
		    why[seq - 1]);
	}
	coldboot_fixture_free(&fixture);
}

/* One malformed table and the words its diagnostic must hold. */
typedef struct bad_table {
	const char	*text;
	const char	*why;
} bad_table_t;

/* Malformed and truncated tables fail, naming the line. */
static void
test_malformed_tables(test_context_t *context)
{
	static const bad_table_t bad[] = {
		{ "1\t3\tM\tR\t9\t9\t1\t[9|0]\t-\n", "does not have 16" },
		{ "1\t3\tM\tR\t9\t9\t1\t[9|0]\t-" REST_OF_LINE "\textra\n",
		    "does not have 16" },
		{ "2\t3\tM\tR\t9\t9\t1\t[9|0]\t-" REST_OF_LINE "\n",
		    "is numbered 2" },
		{ "1\t10\tM\tR\t9\t9\t1\t[9|0]\t-" REST_OF_LINE "\n", "step" },
		{ "1\t3\tX\tR\t9\t9\t1\t[9|0]\t-" REST_OF_LINE "\n",
		    "neither M nor H" },
		{ "1\t3\tM\t-\t9\t9\t1\t[9|0]\t-" REST_OF_LINE "\n",
		    "names no routine" },
		{ "1\t3\tM\tR\t9\t8\t1\t[9|0]\t-" REST_OF_LINE "\n",
		    "codes differ" },
		{ "1\t3\tM\tR\t4096\t4096\t1\t[9|0]\t-" REST_OF_LINE "\n",
		    "code A" },
		{ "1\t3\tM\tR\t9\t9\t2\t[9|0]\t-" REST_OF_LINE "\n",
		    "2 words but 1" },
		{ "1\t3\tM\tR\t9\t9\t1\t[9 0]\t-" REST_OF_LINE "\n",
		    "not [H|L]" },
		{ "1\t3\tM\tR\t9\t9\t1\t[9|0] junk\t-" REST_OF_LINE "\n",
		    "where a word belongs" },
		{ "1\t3\tM\tR\t9\t9\t1\tset A = (B\t-" REST_OF_LINE "\n",
		    "has no ';'" },
		{ "1\t3\tM\tR\t9\t9\t1\tset A = (LDB (BYTE 40 0) B); [9|A]\t-"
		    REST_OF_LINE "\n", "not inside 32 bits" },
		{ "1\t3\tM\tR\t9\t9\t1\tset A = (LDB (BYTE 16 20) B); [9|A]\t-"
		    REST_OF_LINE "\n", "not inside 32 bits" },
		{ "1\t3\tM\tR\t9\t9\t1\t\t-" REST_OF_LINE "\n", "no word" },
		{ "1\t3\tM\tR\t9\t9\t0\t[9|0] [1|2] [1|2] [1|2] [1|2] [1|2] "
		    "[1|2] [1|2] [1|2]\t-" REST_OF_LINE "\n",
		    "more than 8 words" },
		{ "1\t3\tH\t-\t9\t-\t-\t-\tx\t-\t-\t1\t-\t-\t-\t-\n",
		    "where \"-\" belongs" },
		{ "1\t3\tM\tR\x01\t9\t9\t1\t[9|0]\t-" REST_OF_LINE "\n",
		    "not printable" },
	};
	coldboot_fixture_t fixture;
	cm2_error_t error = { 0 };

	for (size_t i = 0; i < CM2_NITEMS(bad); i++) {
		cm2_status_t status;

		bzero(&error, sizeof(error));
		status = parse_text(bad[i].text, &fixture, &error);

		if (status == CM2_OK)
			coldboot_fixture_free(&fixture);
		TEST_CHECK(context, status == CM2_ERR_INVALID &&
		    strstr(error.message, bad[i].why) != NULL, "table %zu: "
		    "status %d, \"%s\", expected \"%s\"", i, (int)status,
		    status == CM2_OK ? "" : error.message, bad[i].why);
		TEST_CHECK(context, fixture.line == NULL &&
		    fixture.text == NULL,
		    "table %zu left memory behind", i);
	}

	/* A NUL byte inside. */
	TEST_CHECK(context, coldboot_fixture_parse("1\0", 2, &fixture,
	    &error) == CM2_ERR_INVALID && strstr(error.message, "NUL") != NULL,
	    "a NUL byte was accepted");
}

/* More lines than the limit, and more bytes, fail. */
static void
test_oversized_tables(test_context_t *context)
{
	static const char use[] = "\t3\tM\tR\t9\t9\t1\t[9|0]\t-" REST_OF_LINE
	    "\n";
	size_t size = (COLDBOOT_LINES_MAX + 1) * (sizeof(use) + 8) + 1;
	coldboot_fixture_t fixture;
	cm2_error_t error = { 0 };
	size_t length = 0;
	char *text;

	text = malloc(COLDBOOT_FILE_MAX_BYTES + 2);
	if (!TEST_REQUIRE(context, text != NULL && size <
	    COLDBOOT_FILE_MAX_BYTES, "no memory"))
		goto out;
	for (int seq = 1; seq <= COLDBOOT_LINES_MAX + 1; seq++)
		length += (size_t)snprintf(text + length, size - length,
		    "%d%s", seq, use);
	TEST_CHECK(context, coldboot_fixture_parse(text, length, &fixture,
	    &error) == CM2_ERR_INVALID && strstr(error.message, "more than") !=
	    NULL, "%d lines were accepted", COLDBOOT_LINES_MAX + 1);

	memset(text, '#', COLDBOOT_FILE_MAX_BYTES + 1);
	TEST_CHECK(context, coldboot_fixture_parse(text,
	    COLDBOOT_FILE_MAX_BYTES + 1, &fixture, &error) == CM2_ERR_INVALID,
	    "an oversized table was accepted");
out:
	free(text);
}

/* A values column too long for the reader's buffers is residue. */
static void
test_long_values(test_context_t *context)
{
	char text[COLDBOOT_TEXT_MAX * 4];
	char expr[COLDBOOT_TEXT_MAX + 8];
	coldboot_fixture_t fixture;
	cm2_error_t error = { 0 };

	memset(expr, '1', sizeof(expr) - 1);
	expr[sizeof(expr) - 1] = '\0';
	(void)snprintf(text, sizeof(text), "1\t3\tM\tR\t9\t9\t1\t[9|A]\tA=%s"
	    REST_OF_LINE "\n", expr);
	if (!TEST_REQUIRE_STATUS(context, parse_text(text, &fixture, &error),
	    CM2_OK, &error))
		return;
	TEST_CHECK(context, fixture.line[0].residue &&
	    fixture.line[0].group[0].count == 0, "an overlong expression");
	coldboot_fixture_free(&fixture);
}

static const test_case_t cases[] = {
	TEST_CASE(test_expressions),
	TEST_CASE(test_expression_errors),
	TEST_CASE(test_parse_forms),
	TEST_CASE(test_pack),
	TEST_CASE(test_pack_errors),
	TEST_CASE(test_malformed_tables),
	TEST_CASE(test_oversized_tables),
	TEST_CASE(test_long_values),
};

int
main(void)
{
	return (test_main("coldboot_fixture", cases, CM2_NITEMS(cases)));
}

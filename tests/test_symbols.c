/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Symbol-file tests: a valid file written here and its lookups, the two
 * that return a name alone among them, a marker entry whose last address
 * lies below its first, each defect the parser refuses, and the limits on
 * names, lines, size and entries.
 *
 * The recovered symbol files are parsed too when CM2_RUNTIME_DIR names the
 * cm-runtime-6104 directory of the cmss611 archive and
 * CM2_CMSS61_F6104_DIR the macrocode/cm2/paris/f6104 directory of CMSS 6.1
 * tape 2; the test prints counts only. Without the variables those checks
 * are skipped with a message.
 */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cm2/assets.h>
#include <cm2/microcode.h>

#include "harness.h"

/*
 * Five routines: ALPHA in both layouts with its entries at its first
 * address; BETA in the primary layout with an IMP entry and an entry
 * after the pops inside its range; MARK, a marker in both layouts that
 * occupies no address; GAMMA in the alternate layout only; and ZERO,
 * which has a dispatch code and no address.
 */
static const char valid_file[] =
    "(ALPHA 4294967295 51 0 0 10 12 0 0 20 22)\n"
    "(BETA 0 52 14 15 13 16 0 0 0 0)\n"
    "(MARK 0 0 0 0 30 29 0 0 30 29)\n"
    "(GAMMA 1 0 0 0 0 0 23 24 23 40)\n"
    "(ZERO 0 53 0 0 0 0 0 0 0 0)\n";

static bool
parse(test_context_t *context, const char *text, size_t size,
    cm2_symbols_t **symbols)
{
	cm2_error_t error;

	cm2_error_clear(&error);
	return (TEST_REQUIRE_STATUS(context, cm2_symbols_parse(
	    (const uint8_t *)text, size, symbols, &error), CM2_OK, &error));
}

static const char *
name_or_null(const cm2_routine_t *routine)
{
	return (routine != NULL ? routine->name : "(none)");
}

static void
test_valid_file(test_context_t *context)
{
	cm2_symbols_t *symbols;
	const cm2_routine_t *alpha, *beta, *gamma;

	if (!parse(context, valid_file, sizeof(valid_file) - 1, &symbols))
		return;
	TEST_CHECK(context, cm2_symbols_count(symbols) == 5, "%zu routines",
	    cm2_symbols_count(symbols));
	alpha = cm2_symbols_at(symbols, 0);
	beta = cm2_symbols_at(symbols, 1);
	gamma = cm2_symbols_at(symbols, 3);
	TEST_CHECK(context, strcmp(alpha->name, "ALPHA") == 0 &&
	    alpha->properties == UINT32_MAX && alpha->dispatch == 51 &&
	    alpha->place[CM2_LAYOUT_PRIMARY].first == 10 &&
	    alpha->place[CM2_LAYOUT_PRIMARY].last == 12 &&
	    alpha->place[CM2_LAYOUT_ALTERNATE].first == 20 &&
	    alpha->place[CM2_LAYOUT_ALTERNATE].present,
	    "ALPHA parses wrong");
	TEST_CHECK(context, strcmp(beta->name, "BETA") == 0 &&
	    beta->place[CM2_LAYOUT_PRIMARY].imp_entry == 14 &&
	    beta->place[CM2_LAYOUT_PRIMARY].after_pops == 15 &&
	    beta->place[CM2_LAYOUT_PRIMARY].present &&
	    !beta->place[CM2_LAYOUT_ALTERNATE].present,
	    "BETA parses wrong");
	TEST_CHECK(context, !cm2_symbols_at(symbols, 4)->place[0].present &&
	    !cm2_symbols_at(symbols, 4)->place[1].present &&
	    cm2_symbols_at(symbols, 4)->dispatch == 53,
	    "ZERO is present somewhere");

	/* By name. */
	TEST_CHECK(context, cm2_symbols_find(symbols, "BETA") == beta,
	    "BETA not found by name");
	TEST_CHECK(context, cm2_symbols_find(symbols, "GAMMA") == gamma,
	    "GAMMA not found by name");
	TEST_CHECK(context, cm2_symbols_find(symbols, "BET") == NULL &&
	    cm2_symbols_find(symbols, "") == NULL,
	    "a name not in the file is found");

	/* By address: ranges are inclusive; the marker occupies nothing. */
	TEST_CHECK(context, cm2_symbols_containing(symbols, CM2_LAYOUT_PRIMARY,
	    10) == alpha && cm2_symbols_containing(symbols,
	    CM2_LAYOUT_PRIMARY, 12) == alpha, "ALPHA does not hold 10-12");
	TEST_CHECK(context, cm2_symbols_containing(symbols, CM2_LAYOUT_PRIMARY,
	    13) == beta && cm2_symbols_containing(symbols, CM2_LAYOUT_PRIMARY,
	    16) == beta, "BETA does not hold 13-16");
	TEST_CHECK(context, cm2_symbols_containing(symbols, CM2_LAYOUT_PRIMARY,
	    9) == NULL && cm2_symbols_containing(symbols,
	    CM2_LAYOUT_PRIMARY, 17) == NULL, "an address outside every "
	    "range is held: %s", name_or_null(cm2_symbols_containing(symbols,
	    CM2_LAYOUT_PRIMARY, 17)));
	TEST_CHECK(context, cm2_symbols_containing(symbols, CM2_LAYOUT_PRIMARY,
	    30) == NULL && cm2_symbols_containing(symbols,
	    CM2_LAYOUT_PRIMARY, 29) == NULL, "the marker holds an address");
	TEST_CHECK(context, cm2_symbols_containing(symbols,
	    CM2_LAYOUT_ALTERNATE, 23) == gamma &&
	    cm2_symbols_containing(symbols, CM2_LAYOUT_ALTERNATE, 22) ==
	    alpha && cm2_symbols_containing(symbols, CM2_LAYOUT_ALTERNATE,
	    40) == gamma && cm2_symbols_containing(symbols,
	    CM2_LAYOUT_ALTERNATE, 41) == NULL &&
	    cm2_symbols_containing(symbols, CM2_LAYOUT_ALTERNATE, 0) == NULL,
	    "alternate ranges are wrong");
	cm2_symbols_free(symbols);
	cm2_symbols_free(NULL);
}

/* Whether name is expected, both NULL or both the same text. */
static bool
same_name(const char *name, const char *expected)
{
	if (name == NULL || expected == NULL)
		return (name == expected);
	return (strcmp(name, expected) == 0);
}

/*
 * The two name-only lookups. By address, as cm2_symbols_containing()
 * answers, in each layout. By code: each routine's code gives its name,
 * the routine without an address among them; code 0, which marks no
 * code, a code no routine has, the last code, 4,095, and the first code
 * past them, 4,096, give none; and 4,095 does give a name in a file
 * whose routine has it.
 */
static void
test_name_lookups(test_context_t *context)
{
	static const char last_code[] = "(LAST 0 4095 0 0 0 0 0 0 0 0)\n";
	static const struct {
		uint32_t	 code;
		const char	*name;
	} codes[] = {
		{ 51, "ALPHA" }, { 52, "BETA" }, { 53, "ZERO" }, { 0, NULL },
		{ 54, NULL }, { 4095, NULL }, { 4096, NULL },
		{ UINT32_MAX, NULL },
	};
	cm2_symbols_t *symbols;

	if (!parse(context, valid_file, sizeof(valid_file) - 1, &symbols))
		return;
	TEST_CHECK(context, same_name(cm2_symbols_name_containing(symbols,
	    CM2_LAYOUT_PRIMARY, 14), "BETA") &&
	    same_name(cm2_symbols_name_containing(symbols,
	    CM2_LAYOUT_ALTERNATE, 14), NULL) &&
	    same_name(cm2_symbols_name_containing(symbols,
	    CM2_LAYOUT_ALTERNATE, 41), NULL) &&
	    same_name(cm2_symbols_name_containing(symbols,
	    CM2_LAYOUT_ALTERNATE, 23), "GAMMA"), "a name by address");
	for (size_t i = 0; i < CM2_NITEMS(codes); i++) {
		const char *name = cm2_symbols_name_of_code(symbols,
		    codes[i].code);

		TEST_CHECK(context, same_name(name, codes[i].name), "code %u "
		    "names %s", (unsigned int)codes[i].code,
		    name != NULL ? name : "nothing");
	}
	cm2_symbols_free(symbols);

	if (!parse(context, last_code, sizeof(last_code) - 1, &symbols))
		return;
	TEST_CHECK(context, same_name(cm2_symbols_name_of_code(symbols, 4095),
	    "LAST") && same_name(cm2_symbols_name_of_code(symbols, 4096),
	    NULL), "the last code");
	cm2_symbols_free(symbols);
}

/* One refused file, and what it shows. */
typedef struct refusal {
	const char	*label;
	const char	*text;
} refusal_t;

static const refusal_t refusals[] = {
	{ "an empty file", "" },
	{ "a missing opening parenthesis", "ALPHA 0 0 0 0 0 0 0 0 0 0)\n" },
	{ "a missing closing parenthesis", "(ALPHA 0 0 0 0 0 0 0 0 0 0\n" },
	{ "nine numbers", "(ALPHA 0 0 0 0 0 0 0 0 0)\n" },
	{ "eleven numbers", "(ALPHA 0 0 0 0 0 0 0 0 0 0 0)\n" },
	{ "two spaces before a number", "(ALPHA  0 0 0 0 0 0 0 0 0 0)\n" },
	{ "a tab before a number", "(ALPHA\t0 0 0 0 0 0 0 0 0 0)\n" },
	{ "a space before the closing parenthesis",
	    "(ALPHA 0 0 0 0 0 0 0 0 0 0 )\n" },
	{ "an 11-digit number", "(ALPHA 00000000000 0 0 0 0 0 0 0 0 0)\n" },
	{ "4,294,967,296", "(ALPHA 4294967296 0 0 0 0 0 0 0 0 0)\n" },
	{ "a negative number", "(ALPHA -1 0 0 0 0 0 0 0 0 0)\n" },
	{ "an empty name", "( 0 0 0 0 0 0 0 0 0 0)\n" },
	{ "a parenthesis in a name", "(AL(PHA 0 0 0 0 0 0 0 0 0 0)\n" },
	{ "a CR", "(ALPHA 0 0 0 0 0 0 0 0 0 0)\r\n" },
	{ "a missing final LF", "(ALPHA 0 0 0 0 0 0 0 0 0 0)" },
	{ "a blank line", "(ALPHA 0 0 0 0 0 0 0 0 0 0)\n\n" },
	{ "a dispatch code of 4,096", "(ALPHA 0 4096 0 0 0 0 0 0 0 0)\n" },
	{ "a repeated name", "(ALPHA 0 51 0 0 1 2 0 0 0 0)\n"
	    "(ALPHA 0 52 0 0 3 4 0 0 0 0)\n" },
	{ "a repeated dispatch code", "(ALPHA 0 51 0 0 1 2 0 0 0 0)\n"
	    "(BETA 0 51 0 0 3 4 0 0 0 0)\n" },
	{ "an address of 65,536", "(ALPHA 0 0 0 0 1 65536 0 0 0 0)\n" },
	{ "an IMP entry of 65,536", "(ALPHA 0 0 0 0 0 0 65536 0 0 0)\n" },
	{ "overlapping ranges in the primary layout",
	    "(ALPHA 0 0 0 0 1 5 0 0 0 0)\n(BETA 0 0 0 0 5 9 0 0 0 0)\n" },
	{ "overlapping ranges in the alternate layout",
	    "(ALPHA 0 0 0 0 0 0 0 0 1 9)\n(BETA 0 0 0 0 0 0 0 0 3 4)\n" },
};

static void
test_refusals(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(refusals); i++) {
		cm2_symbols_t *symbols = (cm2_symbols_t *)&symbols;
		cm2_error_t error;

		cm2_error_clear(&error);
		TEST_CHECK(context, cm2_symbols_parse(
		    (const uint8_t *)refusals[i].text,
		    strlen(refusals[i].text), &symbols, &error) ==
		    CM2_ERR_INVALID && symbols == NULL &&
		    error.message[0] != '\0', "%s: not refused",
		    refusals[i].label);
	}
}

/*
 * The length limits: a 128-byte name is accepted and a 129-byte name
 * refused, and a 257-byte line is refused for its length. The size and
 * entry limits are tested in test_file_limits().
 */
static void
test_limits(test_context_t *context)
{
	static const char numbers[] = " 0 0 0 0 0 0 0 0 0 0)\n";
	char line[400];
	cm2_symbols_t *symbols;

	for (int name_length = 128; name_length <= 129; name_length++) {
		line[0] = '(';
		memset(line + 1, 'N', (size_t)name_length);
		memcpy(line + 1 + name_length, numbers, sizeof(numbers));
		TEST_CHECK(context, (cm2_symbols_parse((const uint8_t *)line,
		    strlen(line), &symbols, NULL) == CM2_OK) ==
		    (name_length == 128), "a %d-byte name", name_length);
		cm2_symbols_free(symbols);
	}

	/*
	 * The longest entry the grammar allows has 240 bytes, so a line of
	 * 256 bytes is refused for its contents and one of 257 for its
	 * length, before its contents are read.
	 */
	for (size_t line_length = 256; line_length <= 257; line_length++) {
		cm2_error_t error;
		bool too_long;

		memset(line, 'N', line_length);
		memcpy(line + line_length, "\n", 2);
		cm2_error_clear(&error);
		TEST_CHECK(context, cm2_symbols_parse((const uint8_t *)line,
		    line_length + 1, &symbols, &error) == CM2_ERR_INVALID,
		    "a %zu-byte line is accepted", line_length);
		too_long = strstr(error.message, "longer than 256") != NULL;
		TEST_CHECK(context, too_long == (line_length == 257),
		    "a %zu-byte line: %s", line_length, error.message);
	}
}

/* The most entries src/load/symbols.c accepts. */
#define MAX_ENTRIES_TESTED	65536

/* One entry with a name made unique by its index, and its length. */
#define ENTRY_FORMAT	"(N%05zu 0 0 0 0 0 0 0 0 0 0)\n"
#define ENTRY_BYTES	(sizeof("(N00000 0 0 0 0 0 0 0 0 0 0)\n") - 1)

/*
 * The file limits. Valid entries up to 1 MiB are accepted, and one entry
 * more is refused for the file's size, which nothing else in the file
 * would refuse. 65,537 entries cannot fit in 1 MiB, so the entry limit is
 * met only by short lines that are invalid anyway; it refuses them before
 * anything is allocated, with its own diagnostic, which tells it from the
 * refusal of the first line.
 */
static void
test_file_limits(test_context_t *context)
{
	size_t fit = CM2_SYMBOLS_MAX_BYTES / ENTRY_BYTES;
	size_t size = (fit + 1) * ENTRY_BYTES;
	cm2_symbols_t *symbols;
	cm2_error_t error;
	char *text;

	text = malloc(size + 1);
	if (!TEST_REQUIRE(context, text != NULL, "no memory"))
		return;
	for (size_t i = 0; i <= fit; i++)
		(void)snprintf(text + i * ENTRY_BYTES, ENTRY_BYTES + 1,
		    ENTRY_FORMAT, i);

	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_symbols_parse(
	    (const uint8_t *)text, fit * ENTRY_BYTES, &symbols, &error),
	    CM2_OK, &error)) {
		TEST_CHECK(context, cm2_symbols_count(symbols) == fit,
		    "%zu of %zu entries", cm2_symbols_count(symbols), fit);
		cm2_symbols_free(symbols);
	}
	cm2_error_clear(&error);
	TEST_CHECK(context, cm2_symbols_parse((const uint8_t *)text, size,
	    &symbols, &error) == CM2_ERR_INVALID &&
	    strstr(error.message, "more than 1048576") != NULL,
	    "%zu bytes of valid entries: %s", size, error.message);

	memset(text, '\n', MAX_ENTRIES_TESTED + 1);
	cm2_error_clear(&error);
	TEST_CHECK(context, cm2_symbols_parse((const uint8_t *)text,
	    MAX_ENTRIES_TESTED + 1, &symbols, &error) == CM2_ERR_INVALID &&
	    strstr(error.message, "65537 entries, more than 65536") != NULL,
	    "65,537 lines: %s", error.message);
	cm2_error_clear(&error);
	TEST_CHECK(context, cm2_symbols_parse((const uint8_t *)text,
	    MAX_ENTRIES_TESTED, &symbols, &error) == CM2_ERR_INVALID &&
	    strstr(error.message, "line 1:") != NULL,
	    "65,536 lines: %s", error.message);
	free(text);
}

/* --- The recovered symbol files ----------------------------------------- */

typedef struct recovered_file {
	const char	*variable;
	const char	*file;
	const char	*label;
} recovered_file_t;

static const recovered_file_t recovered_files[] = {
	{ "CM2_RUNTIME_DIR", "microcode-cm2/paris-ucode.mis", "CMOST 6.1.1" },
	{ "CM2_CMSS61_F6104_DIR", "paris-ucode.mis", "CMSS 6.1 tape 2" },
};

/* Both files hold 5,751 entries (research survey section 21, finding 10). */
#define RECOVERED_ENTRIES	5751

static void
test_recovered_files(test_context_t *context)
{
	static bool reported[CM2_NITEMS(recovered_files)];

	for (size_t i = 0; i < CM2_NITEMS(recovered_files); i++) {
		const recovered_file_t *recovered = &recovered_files[i];
		const char *directory = getenv(recovered->variable);
		cm2_input_request_t request = {
			.role = CM2_INPUT_SYMBOL_FILE,
			.max_bytes = CM2_SYMBOLS_MAX_BYTES,
			.fastpaths = context->fastpaths,
		};
		cm2_symbols_t *symbols;
		char path[PATH_MAX];
		cm2_input_t input;
		cm2_error_t error;
		int length;

		if (directory == NULL || directory[0] == '\0') {
			if (!reported[i])
				printf("symbols: %s checks skipped: %s is not "
				    "set\n", recovered->label,
				    recovered->variable);
			reported[i] = true;
			continue;
		}
		length = snprintf(path, sizeof(path), "%s/%s", directory,
		    recovered->file);
		if (!TEST_REQUIRE(context, length > 0 &&
		    (size_t)length < sizeof(path), "%s: path too long",
		    recovered->variable))
			continue;
		cm2_error_clear(&error);
		if (!TEST_REQUIRE_STATUS(context, cm2_input_load(path,
		    &request, &input, &error), CM2_OK, &error))
			continue;
		/* An unknown file loads too; these must be the known ones. */
		TEST_CHECK(context, input.identity.known != NULL,
		    "%s: %s is not a known symbol file", recovered->label,
		    recovered->variable);
		if (TEST_REQUIRE_STATUS(context, cm2_symbols_parse(input.bytes,
		    input.identity.size, &symbols, &error), CM2_OK, &error)) {
			TEST_CHECK(context, cm2_symbols_count(symbols) ==
			    RECOVERED_ENTRIES, "%s: %zu entries",
			    recovered->label, cm2_symbols_count(symbols));
			cm2_symbols_free(symbols);
		}
		cm2_input_free(&input);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_valid_file),
	TEST_CASE(test_name_lookups),
	TEST_CASE(test_refusals),
	TEST_CASE(test_limits),
	TEST_CASE(test_file_limits),
	TEST_CASE(test_recovered_files),
};

int
main(void)
{
	return (test_main("symbols", cases, CM2_NITEMS(cases)));
}

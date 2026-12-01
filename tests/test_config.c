/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Configuration parser and validator tests.
 *
 * Each case starts from the configuration of the first supported machine
 * (a CM-2 partition of 8,192 processors with one sequencer and no FPU),
 * changes one thing, and checks the status and the diagnostic, in the
 * file form and, where the per-entry rules are concerned, as -s
 * settings too. The lists of keys
 * below are written out independently of the parser's key table, so a
 * key the parser forgot to require, or one it accepts without being
 * listed here, makes test_every_key_is_required or
 * test_every_key_has_a_spec fail.
 */

#include <sys/stat.h>

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>

#include "core/config_keys.h"
#include "harness.h"

/*
 * The first machine. memory-bits, chip and sprint are placeholders: no
 * source fixes them for it, and the roadmap's target-machine research
 * replaces them (design 9.4).
 */
static const char *const first_machine_lines[] = {
	"model cm-2",
	"clock-hz 7000000",
	"processors 8192",
	"sequencers 1",
	"memory-bits 65536",
	"chip beta",
	"sprint version-1",
	"fpu none",
	"io none",
	"microcontroller rev-4",
	"nexus rev-3",
	"febi sun-vme-rev-2",
	"febi-units 1",
	"febi-vme-base 8388608",
	"febi-vme-am 61",
};

/* Every key, in the order of cm2_config_key_t. */
static const char *const every_key[] = {
	"model",
	"clock-hz",
	"processors",
	"sequencers",
	"memory-bits",
	"chip",
	"sprint",
	"fpu",
	"io",
	"microcontroller",
	"nexus",
	"febi",
	"febi-units",
	"febi-vme-base",
	"febi-vme-am",
};

typedef struct config_text {
	size_t	length;
	char	bytes[CM2_CONFIG_MAX_BYTES + 2];
} config_text_t;

/* A machine's text with the line that sets key replaced by line. */
typedef struct malformed_case {
	const char	*description;
	const char	*key;
	const char	*line;
	cm2_status_t	 status;
	const char	*message;	/* expected substring of the message */
} malformed_case_t;

static void
text_clear(config_text_t *text)
{
	text->length = 0;
}

static void
text_append(config_text_t *text, const char *bytes, size_t length)
{
	if (length > sizeof(text->bytes) - text->length)
		abort();
	bcopy(bytes, text->bytes + text->length, length);
	text->length += length;
}

static void
text_append_line(config_text_t *text, const char *line)
{
	text_append(text, line, strlen(line));
	text_append(text, "\n", 1);
}

static bool
line_sets_key(const char *line, const char *key)
{
	size_t key_length = strlen(key);

	return (strncmp(line, key, key_length) == 0 && line[key_length] == ' ');
}

/*
 * The text of count configuration lines, with the line that sets key
 * replaced by replacement, or left out when replacement is NULL. A NULL
 * key changes nothing.
 */
static void
lines_text(config_text_t *text, const char *const *lines, size_t count,
    const char *key, const char *replacement)
{
	text_clear(text);
	for (size_t i = 0; i < count; i++) {
		if (key == NULL || !line_sets_key(lines[i], key))
			text_append_line(text, lines[i]);
		else if (replacement != NULL)
			text_append_line(text, replacement);
	}
}

/* The first machine's text, one line per key in first_machine_lines. */
static void
first_machine(config_text_t *text)
{
	lines_text(text, first_machine_lines, CM2_NITEMS(first_machine_lines),
	    NULL, NULL);
}

/* The first machine's text with the line that sets key replaced by line. */
static void
first_machine_replacing(config_text_t *text, const char *key,
    const char *line)
{
	lines_text(text, first_machine_lines, CM2_NITEMS(first_machine_lines),
	    key, line);
}

/* The first machine's text without the line that sets key. */
static void
first_machine_without(config_text_t *text, const char *key)
{
	lines_text(text, first_machine_lines, CM2_NITEMS(first_machine_lines),
	    key, NULL);
}

/* The first machine's text with line added after its last line. */
static void
first_machine_appending(config_text_t *text, const char *line)
{
	first_machine(text);
	text_append_line(text, line);
}

/*
 * The text of count configuration lines with each of the given
 * "key value" lines in place of the line that sets the same key.
 */
static void
lines_changed(config_text_t *text, const char *const *lines, size_t count,
    const char *const *changes, size_t change_count)
{
	text_clear(text);
	for (size_t i = 0; i < count; i++) {
		const char *line = lines[i];
		char key[32];

		(void)sscanf(line, "%31s", key);
		for (size_t c = 0; c < change_count; c++) {
			if (line_sets_key(changes[c], key))
				line = changes[c];
		}
		text_append_line(text, line);
	}
}

/* The first machine's text with the given lines in place of its own. */
static void
first_machine_changed(config_text_t *text, const char *const *changes,
    size_t change_count)
{
	lines_changed(text, first_machine_lines,
	    CM2_NITEMS(first_machine_lines), changes, change_count);
}

static cm2_status_t
parse_text(const config_text_t *text, cm2_config_t *config,
    cm2_error_t *error)
{
	cm2_error_clear(error);
	return (cm2_config_parse(text->bytes, text->length, config, error));
}

static void
check_rejected(test_context_t *context, const char *description,
    const config_text_t *text, cm2_status_t expected_status,
    const char *expected_message)
{
	cm2_config_t config;
	cm2_error_t error;
	cm2_status_t status;

	status = parse_text(text, &config, &error);
	TEST_CHECK(context, status == expected_status,
	    "%s: status %s, expected %s (message: %s)", description,
	    cm2_status_name(status), cm2_status_name(expected_status),
	    error.message);
	TEST_CHECK(context, error.status == status,
	    "%s: error record holds %s", description,
	    cm2_status_name(error.status));
	TEST_CHECK(context, strstr(error.message, expected_message) != NULL,
	    "%s: message \"%s\" lacks \"%s\"", description, error.message,
	    expected_message);
}

static void
check_accepted(test_context_t *context, const char *description,
    const config_text_t *text)
{
	cm2_config_t config;
	cm2_error_t error;

	TEST_CHECK(context, parse_text(text, &config, &error) == CM2_OK,
	    "%s: rejected: %s", description, error.message);
}

static void
test_first_machine(test_context_t *context)
{
	config_text_t text;
	cm2_config_t config;
	cm2_error_t error;

	first_machine(&text);
	if (!TEST_REQUIRE_STATUS(context, parse_text(&text, &config, &error),
	    CM2_OK, &error))
		return;
	TEST_CHECK(context, config.model == CM2_MODEL_CM2, "model");
	TEST_CHECK(context, config.clock_hz == 7000000, "clock_hz %u",
	    config.clock_hz);
	TEST_CHECK(context, config.processors == 8192, "processors %u",
	    config.processors);
	TEST_CHECK(context, config.sequencers == 1, "sequencers %u",
	    config.sequencers);
	TEST_CHECK(context, config.memory_bits == 65536, "memory_bits %u",
	    config.memory_bits);
	TEST_CHECK(context, config.chip == CM2_CHIP_BETA, "chip");
	TEST_CHECK(context, config.sprint == CM2_SPRINT_VERSION_1, "sprint");
	TEST_CHECK(context, config.fpu == CM2_FPU_NONE, "fpu");
	TEST_CHECK(context, !config.io.framebuffer &&
	    config.io.backplane == 0 && config.io.board_id == 0, "io");
	TEST_CHECK(context,
	    config.microcontroller == CM2_MICROCONTROLLER_REV_4,
	    "microcontroller");
	TEST_CHECK(context, config.nexus == CM2_NEXUS_REV_3, "nexus");
	TEST_CHECK(context, config.febi == CM2_FEBI_SUN_VME_REV_2, "febi");
	TEST_CHECK(context, config.febi_units == 1, "febi_units %u",
	    config.febi_units);
	TEST_CHECK(context, config.febi_vme_base == 8388608,
	    "febi_vme_base %u", config.febi_vme_base);
	TEST_CHECK(context, config.febi_vme_am == 61, "febi_vme_am %u",
	    config.febi_vme_am);

	/* 8,192 processors of 64 Kbit each: 64 MiB of CM memory. */
	TEST_CHECK(context, cm2_config_array_memory_bytes(&config) ==
	    UINT64_C(64) << 20, "array memory %llu bytes",
	    (unsigned long long)cm2_config_array_memory_bytes(&config));
}

/* Comments, blank lines, tabs, any key order, no final newline. */
static void
test_layout_freedom(test_context_t *context)
{
	static const char layout[] =
	    "# The first machine, keys reversed.\n"
	    "\n"
	    "febi-vme-am 61\n"
	    "febi-vme-base\t8388608\n"
	    "febi-units 1\n"
	    "febi\tsun-vme-rev-2\n"
	    "   nexus    rev-3   # trailing comment\n"
	    "microcontroller rev-4\n"
	    "io none\n"
	    "fpu none\n"
	    "\t\n"
	    "sprint version-1\n"
	    "chip   beta\n"
	    "memory-bits 65536\n"
	    "sequencers 1\n"
	    "processors 8192\n"
	    "clock-hz 7000000#comment right after the value\n"
	    "model cm-2";
	cm2_config_t config;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_config_parse(layout,
	    strlen(layout), &config, &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, config.clock_hz == 7000000, "clock_hz %u",
	    config.clock_hz);
}

static void
test_every_key_is_required(test_context_t *context)
{
	char expected[128];
	config_text_t text;

	for (size_t i = 0; i < CM2_NITEMS(first_machine_lines); i++) {
		char key[32];

		(void)sscanf(first_machine_lines[i], "%31s", key);
		first_machine_without(&text, key);
		(void)snprintf(expected, sizeof(expected),
		    "end of configuration after line 14: missing key %s", key);
		check_rejected(context, key, &text, CM2_ERR_INVALID, expected);
	}

	/* No other key exists: an unknown one is rejected by name. */
	first_machine_appending(&text, "turbo on");
	check_rejected(context, "extra key", &text, CM2_ERR_INVALID,
	    "line 16: unknown key 'turbo'");

	/* Nor may a key appear twice. */
	first_machine_appending(&text, "fpu none");
	check_rejected(context, "duplicate key", &text, CM2_ERR_INVALID,
	    "line 16: duplicate key fpu, first set on line 8");
}

static const malformed_case_t malformed_cases[] = {
	{ "key without value", "fpu", "fpu", CM2_ERR_INVALID,
	    "line 8: key 'fpu' has no value" },
	{ "extra token", "fpu", "fpu none please", CM2_ERR_INVALID,
	    "line 8: unexpected 'please' after the value of 'fpu'" },
	{ "unknown value", "fpu", "fpu wtl1164", CM2_ERR_INVALID,
	    "line 8: unknown fpu value 'wtl1164'" },
	{ "value case matters", "model", "model CM-2", CM2_ERR_INVALID,
	    "line 1: unknown model value 'CM-2'" },
	{ "key case matters", "model", "Model cm-2", CM2_ERR_INVALID,
	    "line 1: unknown key 'Model'" },
	{ "CM-200 not modeled", "model", "model cm-200", CM2_ERR_UNSUPPORTED,
	    "line 1: model cm-200 is not supported" },
	{ "CM-2a not modeled", "model", "model cm-2a", CM2_ERR_UNSUPPORTED,
	    "line 1: model cm-2a is not supported" },
	/* TMC's name for the Beta is refused; cm2 has no alias. */
	{ "unknown chip kind", "chip", "chip eunuch", CM2_ERR_INVALID,
	    "line 6: unknown chip value 'eunuch'" },
	/* A mixed population is a reserved form, rejected until specified. */
	{ "mixed chip list", "chip", "chip beta,stud", CM2_ERR_INVALID,
	    "line 6: unknown chip value" },
	{ "mixed FPU list", "fpu", "fpu wtl3132,wtl3164", CM2_ERR_INVALID,
	    "line 8: unknown fpu value" },
	{ "empty number", "clock-hz", "clock-hz #", CM2_ERR_INVALID,
	    "line 2: key 'clock-hz' has no value" },
	{ "plus sign", "clock-hz", "clock-hz +7000000", CM2_ERR_INVALID,
	    "line 2: clock-hz value '+7000000' is not a decimal number" },
	{ "minus sign", "sequencers", "sequencers -1", CM2_ERR_INVALID,
	    "line 4: sequencers value '-1' is not a decimal number" },
	{ "leading zero", "clock-hz", "clock-hz 07000000", CM2_ERR_INVALID,
	    "is not a decimal number" },
	{ "trailing junk", "clock-hz", "clock-hz 7000000Hz", CM2_ERR_INVALID,
	    "is not a decimal number" },
	{ "hexadecimal", "clock-hz", "clock-hz 0x6acfc0", CM2_ERR_INVALID,
	    "is not a decimal number" },
	{ "exponent", "clock-hz", "clock-hz 7e6", CM2_ERR_INVALID,
	    "is not a decimal number" },
	{ "2^32", "processors", "processors 4294967296", CM2_ERR_INVALID,
	    "is not a decimal number" },
	{ "eleven digits", "processors", "processors 99999999999",
	    CM2_ERR_INVALID, "is not a decimal number" },
	{ "digit groups", "clock-hz", "clock-hz 7 000 000", CM2_ERR_INVALID,
	    "unexpected '000'" },
	{ "CM-2 clock", "clock-hz", "clock-hz 8000000", CM2_ERR_INVALID,
	    "lines 1 and 2: clock-hz 8000000 is not the CM-2 clock of "
	    "7000000 Hz" },
	{ "8K with two sequencers", "sequencers", "sequencers 2",
	    CM2_ERR_INVALID, "lines 3 and 4: processors 8192 with sequencers 2 "
	    "is not a CM-2 partition; processors/sequencers must be one of "
	    "8192/1 16384/1 16384/2 32768/2 32768/4 65536/4" },
	{ "4K CM-2", "processors", "processors 4096", CM2_ERR_INVALID,
	    "is not a CM-2 partition" },
	{ "zero sequencers", "sequencers", "sequencers 0", CM2_ERR_INVALID,
	    "is not a CM-2 partition" },
	{ "128 Kbit memory", "memory-bits", "memory-bits 131072",
	    CM2_ERR_INVALID, "line 5: memory-bits 131072 is not a memory size "
	    "that was built; it must be one of 65536 262144 1048576" },
	{ "no machine without SPRINT", "sprint", "sprint none",
	    CM2_ERR_INVALID, "line 7: unknown sprint value 'none'" },
	{ "rev 2 Nexus not modeled", "nexus", "nexus rev-2",
	    CM2_ERR_UNSUPPORTED, "line 11: nexus rev-2 is not supported" },
	{ "single-channel Nexus not modeled", "nexus", "nexus single-channel",
	    CM2_ERR_UNSUPPORTED,
	    "line 11: nexus single-channel is not supported" },
	{ "unnamed earlier Nexus is not a value", "nexus",
	    "nexus before-rev-2", CM2_ERR_INVALID,
	    "line 11: unknown nexus value 'before-rev-2'" },
	{ "no FEBI unit", "febi-units", "febi-units 0", CM2_ERR_INVALID,
	    "line 13: febi-units 0 is not from 1 to 4" },
	{ "five FEBI units", "febi-units", "febi-units 5", CM2_ERR_INVALID,
	    "line 13: febi-units 5 is not from 1 to 4" },
	{ "units as a word", "febi-units", "febi-units one", CM2_ERR_INVALID,
	    "line 13: febi-units value 'one' is not a decimal number" },
	{ "base in hexadecimal", "febi-vme-base", "febi-vme-base 0x800000",
	    CM2_ERR_INVALID, "line 14: febi-vme-base value '0x800000' is not "
	    "a decimal number" },
	{ "base off a 64 KB boundary", "febi-vme-base",
	    "febi-vme-base 8388609", CM2_ERR_INVALID,
	    "line 14: febi-vme-base 8388609 is not a multiple of 65536" },
	{ "base half a block off", "febi-vme-base", "febi-vme-base 8421376",
	    CM2_ERR_INVALID, "is not a multiple of 65536" },
	{ "base at the end of A24", "febi-vme-base", "febi-vme-base 16777216",
	    CM2_ERR_INVALID, "lines 13 and 14: febi-vme-base 16777216 with "
	    "febi-units 1 does not fit in VME A24 space: the base must be at "
	    "most 16711680" },
	/* Aligned, and so large that base + 65,536 would wrap 32 bits. */
	{ "base near 2^32", "febi-vme-base", "febi-vme-base 4294901760",
	    CM2_ERR_INVALID, "lines 13 and 14: febi-vme-base 4294901760 with "
	    "febi-units 1 does not fit" },
	{ "A16 modifier", "febi-vme-am", "febi-vme-am 45", CM2_ERR_INVALID,
	    "line 15: febi-vme-am 45 is not 61 (0x3D, A24 supervisor data)" },
	{ "A24 user data", "febi-vme-am", "febi-vme-am 57", CM2_ERR_INVALID,
	    "line 15: febi-vme-am 57 is not 61" },
	{ "modifier in hexadecimal", "febi-vme-am", "febi-vme-am 0x3d",
	    CM2_ERR_INVALID, "line 15: febi-vme-am value '0x3d' is not a "
	    "decimal number" },
};

static void
test_malformed_entries(test_context_t *context)
{
	config_text_t text;

	for (size_t i = 0; i < CM2_NITEMS(malformed_cases); i++) {
		const malformed_case_t *c = &malformed_cases[i];

		first_machine_replacing(&text, c->key, c->line);
		check_rejected(context, c->description, &text, c->status,
		    c->message);
	}
}

/*
 * The first machine with units_line and base_line in place of its FEBI
 * placement, accepted when
 * expected_message is NULL and otherwise rejected with it. A
 * configuration built in code with the same values gets the same answer
 * from cm2_config_check(), and a rejection names the rule's keys.
 */
static void
check_placement(test_context_t *context, const char *units_line,
    const char *base_line, const char *expected_message)
{
	const char *const changes[] = { units_line, base_line };
	cm2_config_key_set_t expected_failed, failed;
	char description[96];
	cm2_config_t config;
	config_text_t text;
	cm2_error_t error;
	cm2_status_t status;
	unsigned int base, units;

	if (sscanf(units_line, "febi-units %u", &units) != 1 ||
	    sscanf(base_line, "febi-vme-base %u", &base) != 1)
		abort();
	expected_failed = expected_message == NULL ? 0 :
	    CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_FEBI_UNITS) |
	    CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_FEBI_VME_BASE);

	(void)snprintf(description, sizeof(description), "%s, %s", units_line,
	    base_line);
	first_machine_changed(&text, changes, CM2_NITEMS(changes));
	if (expected_message == NULL)
		check_accepted(context, description, &text);
	else
		check_rejected(context, description, &text, CM2_ERR_INVALID,
		    expected_message);

	/* The same values in a configuration built in code. */
	first_machine(&text);
	if (!TEST_REQUIRE_STATUS(context, parse_text(&text, &config, &error),
	    CM2_OK, &error))
		return;
	config.febi_units = units;
	config.febi_vme_base = base;
	cm2_error_clear(&error);
	status = cm2_config_check(&config, &failed, &error);
	TEST_CHECK(context, failed == expected_failed &&
	    (expected_message == NULL ? status == CM2_OK :
	    status == CM2_ERR_INVALID &&
	    strstr(error.message, expected_message) != NULL),
	    "%s in code: status %s, failed keys %#x, message %s", description,
	    cm2_status_name(status), (unsigned int)failed, error.message);
}

/*
 * Each unit count with the bases at the ends of its range, unit 0's block
 * at A24 address 0 and the last unit's block ending at the top of A24
 * space, 16,777,216, and with the driver's base; one block higher does
 * not fit.
 */
static void
test_febi_placement(test_context_t *context)
{
	static const struct {
		const char	*units;
		const char	*highest_base;	/* 16777216 - 65536 x units */
		const char	*too_high;	/* one block above it */
		const char	*message;
	} placements[] = {
		{ "febi-units 1", "febi-vme-base 16711680",
		    "febi-vme-base 16777216", "the base must be at most "
		    "16711680" },
		{ "febi-units 2", "febi-vme-base 16646144",
		    "febi-vme-base 16711680", "the base must be at most "
		    "16646144" },
		{ "febi-units 3", "febi-vme-base 16580608",
		    "febi-vme-base 16646144", "the base must be at most "
		    "16580608" },
		{ "febi-units 4", "febi-vme-base 16515072",
		    "febi-vme-base 16580608", "the base must be at most "
		    "16515072" },
	};
	static const char *const four_units_highest[] = {
		"febi-units 4", "febi-vme-base 16515072",
	};
	config_text_t text;
	cm2_config_t config;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(placements); i++) {
		const char *units = placements[i].units;

		check_placement(context, units, "febi-vme-base 0", NULL);
		check_placement(context, units, "febi-vme-base 8388608", NULL);
		check_placement(context, units, placements[i].highest_base,
		    NULL);
		check_placement(context, units, placements[i].too_high,
		    placements[i].message);
	}

	/* The parsed values are the ones written. */
	first_machine_changed(&text, four_units_highest,
	    CM2_NITEMS(four_units_highest));
	if (!TEST_REQUIRE_STATUS(context, parse_text(&text, &config, &error),
	    CM2_OK, &error))
		return;
	TEST_CHECK(context, config.febi_units == 4 &&
	    config.febi_vme_base == 16515072, "febi_units %u, febi_vme_base %u",
	    config.febi_units, config.febi_vme_base);
}

/*
 * A failed rule names the lines that set its keys, wherever they are, in
 * ascending order.
 */
static void
test_rule_names_the_lines_of_its_keys(test_context_t *context)
{
	config_text_t text;

	first_machine_without(&text, "sequencers");
	text_append_line(&text, "sequencers 2");
	check_rejected(context, "sequencers moved to the end", &text,
	    CM2_ERR_INVALID, "lines 3 and 15: processors 8192 with "
	    "sequencers 2");

	first_machine_without(&text, "processors");
	text_append_line(&text, "processors 4096");
	check_rejected(context, "processors moved to the end", &text,
	    CM2_ERR_INVALID, "lines 3 and 15: processors 4096 with "
	    "sequencers 1");
}

/*
 * One violation of each cross-field rule, with the line prefix its
 * diagnostic must start with, written out independently of the rule
 * table's key sets.
 */
typedef struct rule_example {
	const char	*rule;		/* the rule's table name */
	const char	*key;		/* the line replaced */
	const char	*line;
	const char	*prefix;
} rule_example_t;

static const rule_example_t rule_examples[] = {
	{ "clock", "clock-hz", "clock-hz 8000000", "lines 1 and 2: " },
	{ "partition", "sequencers", "sequencers 2", "lines 3 and 4: " },
	{ "memory size", "memory-bits", "memory-bits 131072", "line 5: " },
	{ "FEBI units", "febi-units", "febi-units 0", "line 13: " },
	{ "VME base", "febi-vme-base", "febi-vme-base 8392704", "line 14: " },
	{ "VME placement", "febi-vme-base", "febi-vme-base 16777216",
	    "lines 13 and 14: " },
	{ "VME address modifier", "febi-vme-am", "febi-vme-am 62",
	    "line 15: " },
	{ "I/O backplane", "io", "io framebuffer:2:1",
	    "lines 3, 4 and 9: " },
};

/*
 * Every rule in the table is well formed and has an example above, and
 * its diagnostic starts with exactly the lines of the keys it relates. A
 * rule added without an example, or with the wrong keys, fails here.
 */
static void
test_every_rule_names_its_keys(test_context_t *context)
{
	cm2_config_key_set_t all_keys;
	config_text_t text;
	cm2_config_t config;
	cm2_error_t error;

	all_keys = CM2_CONFIG_KEY_BIT(CM2_CONFIG_KEY_COUNT) - 1;
	for (size_t i = 0; i < cm2_config_rule_count(); i++) {
		const cm2_config_rule_t *rule = cm2_config_rule_at(i);
		const rule_example_t *example = NULL;

		if (!TEST_REQUIRE(context, rule->name != NULL &&
		    rule->check != NULL, "rule %zu lacks a name or check", i))
			continue;
		TEST_CHECK(context, rule->keys != 0 &&
		    (rule->keys & ~all_keys) == 0,
		    "rule %s has key set %#x", rule->name,
		    (unsigned int)rule->keys);
		for (size_t e = 0; e < CM2_NITEMS(rule_examples); e++) {
			if (strcmp(rule_examples[e].rule, rule->name) == 0)
				example = &rule_examples[e];
		}
		if (!TEST_REQUIRE(context, example != NULL,
		    "rule %s has no example in the test", rule->name))
			continue;

		first_machine_replacing(&text, example->key, example->line);
		if (!TEST_REQUIRE(context, parse_text(&text, &config,
		    &error) != CM2_OK, "rule %s: %s accepted", rule->name,
		    example->line))
			continue;
		TEST_CHECK(context, strncmp(error.message, example->prefix,
		    strlen(example->prefix)) == 0,
		    "rule %s: message \"%s\" does not start with \"%s\"",
		    rule->name, error.message, example->prefix);
	}
	TEST_CHECK(context, cm2_config_rule_count() ==
	    CM2_NITEMS(rule_examples), "%zu rules, %zu examples",
	    cm2_config_rule_count(), CM2_NITEMS(rule_examples));
}

/*
 * The parser's key table describes every key of cm2_config_key_t, in the
 * order and under the names this test lists independently.
 */
static void
test_every_key_has_a_spec(test_context_t *context)
{
	TEST_CHECK(context, CM2_CONFIG_KEY_COUNT == CM2_NITEMS(every_key),
	    "%d keys, %zu in the test's list", (int)CM2_CONFIG_KEY_COUNT,
	    CM2_NITEMS(every_key));
	TEST_CHECK(context, CM2_NITEMS(first_machine_lines) ==
	    CM2_NITEMS(every_key), "%zu first-machine lines for %zu keys",
	    CM2_NITEMS(first_machine_lines), CM2_NITEMS(every_key));

	for (int key = 0; key < CM2_CONFIG_KEY_COUNT; key++) {
		const cm2_config_key_spec_t *spec =
		    cm2_config_key_spec((cm2_config_key_t)key);

		if (!TEST_REQUIRE(context, spec->name != NULL &&
		    spec->name[0] != '\0', "key %d has no name", key))
			continue;
		if (!TEST_REQUIRE(context, (size_t)key < CM2_NITEMS(every_key),
		    "key %s is not in the test's list", spec->name))
			continue;
		TEST_CHECK(context, strcmp(every_key[key], spec->name) == 0,
		    "key %d is named %s, not %s", key, spec->name,
		    every_key[key]);
		TEST_CHECK(context, (size_t)key >=
		    CM2_NITEMS(first_machine_lines) ||
		    line_sets_key(first_machine_lines[key], spec->name),
		    "first-machine line %d does not set %s", key + 1,
		    spec->name);

		TEST_CHECK(context, (spec->values == NULL) ==
		    (spec->value_count == 0),
		    "key %s: value list and count disagree", spec->name);
		for (size_t i = 0; i < spec->value_count; i++) {
			for (size_t j = 0; j < i; j++)
				TEST_CHECK(context, strcmp(spec->values[i].name,
				    spec->values[j].name) != 0,
				    "key %s lists value %s twice", spec->name,
				    spec->values[i].name);
		}
		for (int other = 0; other < key; other++)
			TEST_CHECK(context, strcmp(spec->name,
			    cm2_config_key_spec((cm2_config_key_t)other)->name)
			    != 0, "keys %d and %d share a name", other, key);
	}
}

/* Every partition the CM-2 offered, and every memory size cm2 models. */
static void
test_valid_sizes(test_context_t *context)
{
	static const char *const partitions[][2] = {
		{ "processors 8192", "sequencers 1" },
		{ "processors 16384", "sequencers 1" },
		{ "processors 16384", "sequencers 2" },
		{ "processors 32768", "sequencers 2" },
		{ "processors 32768", "sequencers 4" },
		{ "processors 65536", "sequencers 4" },
	};
	static const char *const memories[] = {
		"memory-bits 65536", "memory-bits 262144",
		"memory-bits 1048576",
	};
	config_text_t text;

	for (size_t i = 0; i < CM2_NITEMS(partitions); i++) {
		first_machine_changed(&text, partitions[i], 2);
		check_accepted(context, partitions[i][0], &text);
	}
	for (size_t i = 0; i < CM2_NITEMS(memories); i++) {
		first_machine_changed(&text, &memories[i], 1);
		check_accepted(context, memories[i], &text);
	}
}

/*
 * Every node has a SPRINT chip, so each SPRINT version goes with each FPU
 * population, no FPU included.
 */
static void
test_sprint_and_fpu(test_context_t *context)
{
	static const struct {
		const char	*line;
		cm2_sprint_t	 version;
	} sprints[] = {
		{ "sprint version-1", CM2_SPRINT_VERSION_1 },
		{ "sprint version-2", CM2_SPRINT_VERSION_2 },
	};
	static const struct {
		const char	*line;
		cm2_fpu_t	 fpu;
	} fpus[] = {
		{ "fpu none", CM2_FPU_NONE },
		{ "fpu wtl3132", CM2_FPU_WTL3132 },
		{ "fpu wtl3164", CM2_FPU_WTL3164 },
	};
	config_text_t text;
	cm2_config_t config;
	cm2_error_t error;

	for (size_t s = 0; s < CM2_NITEMS(sprints); s++) {
		for (size_t f = 0; f < CM2_NITEMS(fpus); f++) {
			const char *const changes[] = {
				sprints[s].line, fpus[f].line,
			};

			first_machine_changed(&text, changes, 2);
			if (!TEST_REQUIRE_STATUS(context, parse_text(&text,
			    &config, &error), CM2_OK, &error))
				continue;
			TEST_CHECK(context, config.sprint ==
			    sprints[s].version && config.fpu == fpus[f].fpu,
			    "%s with %s parsed as sprint %d, fpu %d",
			    sprints[s].line, fpus[f].line, (int)config.sprint,
			    (int)config.fpu);
		}
	}
}

/*
 * The io key: none, or framebuffer:B:I with I/O board number I from 1 to
 * 3 in backplane B, which the partition must have. The backplanes each
 * partition has are written out here, apart from the rule: a section's
 * sequencer sits in odd backplane 2u + 1, and a section of 16,384
 * processors adds backplane 2u + 2 [manual 16.6].
 */
static void
test_io_key(test_context_t *context)
{
	static const struct {
		const char	*processors;
		const char	*sequencers;
		uint32_t	 backplanes;	/* bit b: backplane b */
	} machines[] = {
		{ "processors 8192", "sequencers 1", 0x002 },
		{ "processors 16384", "sequencers 1", 0x006 },
		{ "processors 16384", "sequencers 2", 0x00a },
		{ "processors 32768", "sequencers 2", 0x01e },
		{ "processors 32768", "sequencers 4", 0x0aa },
		{ "processors 65536", "sequencers 4", 0x1fe },
	};
	static const char *const malformed[] = {
		"io framebuffer", "io framebuffer:1", "io framebuffer:0:1",
		"io framebuffer:9:1", "io framebuffer:1:0",
		"io framebuffer:1:4", "io framebuffer:01:1",
		"io framebuffer:1:1:1",
		"io Framebuffer:1:1", "io framebuffer:1:1,framebuffer:3:1",
	};
	config_text_t text;
	cm2_config_t config;
	cm2_error_t error;
	char line[48], description[96];

	for (size_t m = 0; m < CM2_NITEMS(machines); m++) {
		for (uint32_t b = 1; b <= CM2_IO_BACKPLANES; b++) {
			for (uint32_t i = 1; i <= CM2_IO_BOARD_IDS; i++) {
				const char *const changes[] = {
					machines[m].processors,
					machines[m].sequencers, line,
				};
				bool present =
				    (machines[m].backplanes >> b & 1u) != 0;

				(void)snprintf(line, sizeof(line),
				    "io framebuffer:%u:%u", b, i);
				(void)snprintf(description,
				    sizeof(description), "%s, %s, %s",
				    machines[m].processors,
				    machines[m].sequencers, line);
				first_machine_changed(&text, changes, 3);
				if (!present) {
					check_rejected(context, description,
					    &text, CM2_ERR_INVALID,
					    "is not in a machine");
					continue;
				}
				if (!TEST_REQUIRE_STATUS(context,
				    parse_text(&text, &config, &error),
				    CM2_OK, &error))
					continue;
				TEST_CHECK(context, config.io.framebuffer &&
				    config.io.backplane == b &&
				    config.io.board_id == i,
				    "%s: parsed as backplane %u, board %u",
				    description, config.io.backplane,
				    config.io.board_id);
			}
		}
	}
	for (size_t k = 0; k < CM2_NITEMS(malformed); k++) {
		first_machine_replacing(&text, "io", malformed[k]);
		check_rejected(context, malformed[k], &text, CM2_ERR_INVALID,
		    "unknown io value");
	}
}

/* Each of the three chip kinds is accepted. */
static void
test_chip_kinds(test_context_t *context)
{
	static const struct {
		const char	*line;
		cm2_chip_kind_t	 kind;
	} kinds[] = {
		{ "chip beta", CM2_CHIP_BETA },
		{ "chip boxer", CM2_CHIP_BOXER },
		{ "chip stud", CM2_CHIP_STUD },
	};
	config_text_t text;
	cm2_config_t config;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(kinds); i++) {
		first_machine_changed(&text, &kinds[i].line, 1);
		if (!TEST_REQUIRE_STATUS(context, parse_text(&text, &config,
		    &error), CM2_OK, &error))
			continue;
		TEST_CHECK(context, config.chip == kinds[i].kind,
		    "%s parsed as kind %d", kinds[i].line, (int)config.chip);
	}
}

static void
test_line_bytes(test_context_t *context)
{
	config_text_t text;
	char long_line[CM2_CONFIG_MAX_LINE + 2];

	first_machine_replacing(&text, "fpu", "fpu none\r");
	check_rejected(context, "CR LF line end", &text, CM2_ERR_INVALID,
	    "line 8, column 9: byte 0x0d is not printable ASCII");

	first_machine(&text);
	text_append(&text, "# caf\xc3\xa9\n", 8);
	check_rejected(context, "UTF-8 in a comment", &text, CM2_ERR_INVALID,
	    "line 16, column 6: byte 0xc3");

	first_machine(&text);
	text_append(&text, "io\0none\n", 8);
	check_rejected(context, "NUL byte", &text, CM2_ERR_INVALID,
	    "line 16, column 3: byte 0x00");

	first_machine(&text);
	text_append(&text, "\x1b[31m\n", 6);
	check_rejected(context, "terminal escape", &text, CM2_ERR_INVALID,
	    "byte 0x1b");

	/* A comment of exactly the maximum length is fine; one more is not. */
	memset(long_line, '#', CM2_CONFIG_MAX_LINE);
	long_line[CM2_CONFIG_MAX_LINE] = '\0';
	first_machine_appending(&text, long_line);
	check_accepted(context, "line of maximum length", &text);

	long_line[CM2_CONFIG_MAX_LINE] = '#';
	long_line[CM2_CONFIG_MAX_LINE + 1] = '\0';
	first_machine_appending(&text, long_line);
	check_rejected(context, "line one byte too long", &text,
	    CM2_ERR_INVALID, "line 16: longer than 256 bytes");
}

/* An over-long token is quoted, escaped and cut in the diagnostic. */
static void
test_long_token_is_cut(test_context_t *context)
{
	char line[CM2_CONFIG_MAX_LINE + 1];
	config_text_t text;
	cm2_config_t config;
	cm2_error_t error;

	memset(line, 'k', 200);
	bcopy(" v", line + 200, 3);
	first_machine_appending(&text, line);
	(void)parse_text(&text, &config, &error);
	TEST_CHECK(context, strstr(error.message, "kkkk'...") != NULL,
	    "message \"%s\" does not end the token with '...",
	    error.message);
	TEST_CHECK(context, strlen(error.message) < 100,
	    "message is %zu bytes long", strlen(error.message));
}

static void
test_size_limit(test_context_t *context)
{
	config_text_t text;

	/* Pad with blank lines up to exactly the limit: accepted. */
	first_machine(&text);
	while (text.length < CM2_CONFIG_MAX_BYTES)
		text_append(&text, "\n", 1);
	check_accepted(context, "file of maximum size", &text);

	text_append(&text, "\n", 1);
	check_rejected(context, "file one byte too long", &text,
	    CM2_ERR_INVALID, "more than the 65536-byte limit");
}

static void
test_empty_inputs(test_context_t *context)
{
	config_text_t text;

	text_clear(&text);
	check_rejected(context, "empty file", &text, CM2_ERR_INVALID,
	    "empty configuration: missing key model");

	text_clear(&text);
	text_append(&text, "\n\n# only comments\n\t \n", 21);
	check_rejected(context, "blank file", &text, CM2_ERR_INVALID,
	    "end of configuration after line 4: missing key model");
}

/* Configurations built in code go through the same checks. */
static void
test_validate_in_code(test_context_t *context)
{
	static const struct {
		cm2_nexus_t	 nexus;
		const char	*message;
	} refused_nexus[] = {
		{ CM2_NEXUS_REV_2, "nexus rev-2 is not supported" },
		{ CM2_NEXUS_SINGLE_CHANNEL,
		    "nexus single-channel is not supported" },
	};
	config_text_t text;
	cm2_config_t config, changed;
	cm2_error_t error;

	first_machine(&text);
	if (!TEST_REQUIRE_STATUS(context, parse_text(&text, &config, &error),
	    CM2_OK, &error))
		return;

	changed = config;
	changed.model = CM2_MODEL_CM200;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_config_validate(&changed, &error),
	    CM2_ERR_UNSUPPORTED, &error);

	for (size_t i = 0; i < CM2_NITEMS(refused_nexus); i++) {
		changed = config;
		changed.nexus = refused_nexus[i].nexus;
		cm2_error_clear(&error);
		if (TEST_REQUIRE_STATUS(context, cm2_config_validate(&changed,
		    &error), CM2_ERR_UNSUPPORTED, &error))
			TEST_CHECK(context, strstr(error.message,
			    refused_nexus[i].message) != NULL, "message: %s",
			    error.message);
	}

	changed = config;
	changed.fpu = (cm2_fpu_t)7;
	cm2_error_clear(&error);
	if (TEST_REQUIRE_STATUS(context, cm2_config_validate(&changed,
	    &error), CM2_ERR_INVALID, &error))
		TEST_CHECK(context, strstr(error.message,
		    "fpu: 7 is not a defined value") != NULL, "message: %s",
		    error.message);

	changed = config;
	changed.processors = 0;
	TEST_CHECK(context, cm2_config_validate(&changed, NULL) ==
	    CM2_ERR_INVALID, "zero processors accepted");

	changed = config;
	changed.febi_units = 0;
	TEST_CHECK(context, cm2_config_validate(&changed, NULL) ==
	    CM2_ERR_INVALID, "zero FEBI units accepted");
}

/*
 * The FEBI rules for a configuration built in code: each value the
 * parser refuses is refused here too, naming the rule's keys.
 */
static void
test_febi_rules_in_code(test_context_t *context)
{
	static const struct {
		const char		*description;
		uint32_t		 units;
		uint32_t		 base;
		uint32_t		 am;
		cm2_config_key_t	 failed_key;	/* with failed_key_2 */
		cm2_config_key_t	 failed_key_2;
		const char		*message;
	} cases[] = {
		{ "no FEBI unit", 0, 8388608, 61, CM2_CONFIG_KEY_FEBI_UNITS,
		    CM2_CONFIG_KEY_FEBI_UNITS,
		    "febi-units 0 is not from 1 to 4" },
		{ "five FEBI units", 5, 8388608, 61, CM2_CONFIG_KEY_FEBI_UNITS,
		    CM2_CONFIG_KEY_FEBI_UNITS,
		    "febi-units 5 is not from 1 to 4" },
		{ "base off a 64 KB boundary", 1, 8388609, 61,
		    CM2_CONFIG_KEY_FEBI_VME_BASE, CM2_CONFIG_KEY_FEBI_VME_BASE,
		    "febi-vme-base 8388609 is not a multiple of 65536" },
		{ "base at the end of A24", 1, 16777216, 61,
		    CM2_CONFIG_KEY_FEBI_UNITS, CM2_CONFIG_KEY_FEBI_VME_BASE,
		    "the base must be at most 16711680" },
		{ "base near 2^32", 1, 4294901760u, 61,
		    CM2_CONFIG_KEY_FEBI_UNITS, CM2_CONFIG_KEY_FEBI_VME_BASE,
		    "the base must be at most 16711680" },
		{ "A24 user data", 1, 8388608, 57, CM2_CONFIG_KEY_FEBI_VME_AM,
		    CM2_CONFIG_KEY_FEBI_VME_AM, "febi-vme-am 57 is not 61" },
	};
	cm2_config_key_set_t expected_failed, failed;
	cm2_config_t machine, changed;
	config_text_t text;
	cm2_error_t error;
	cm2_status_t status;

	first_machine(&text);
	if (!TEST_REQUIRE_STATUS(context, parse_text(&text, &machine, &error),
	    CM2_OK, &error))
		return;
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		changed = machine;
		changed.febi_units = cases[i].units;
		changed.febi_vme_base = cases[i].base;
		changed.febi_vme_am = cases[i].am;
		expected_failed = CM2_CONFIG_KEY_BIT(cases[i].failed_key) |
		    CM2_CONFIG_KEY_BIT(cases[i].failed_key_2);
		cm2_error_clear(&error);
		status = cm2_config_check(&changed, &failed, &error);
		TEST_CHECK(context, status == CM2_ERR_INVALID &&
		    failed == expected_failed &&
		    strstr(error.message, cases[i].message) != NULL,
		    "%s: status %s, failed keys %#x, message %s",
		    cases[i].description, cm2_status_name(status),
		    (unsigned int)failed, error.message);
	}
}

/* The CM memory a configuration describes is charged to the budget. */
static void
test_memory_against_budget(test_context_t *context)
{
	cm2_budget_limits_t limits;
	config_text_t text;
	cm2_budget_t budget;
	cm2_config_t config;
	cm2_error_t error;
	uint64_t needed;

	first_machine_replacing(&text, "memory-bits", "memory-bits 1048576");
	if (!TEST_REQUIRE_STATUS(context, parse_text(&text, &config, &error),
	    CM2_OK, &error))
		return;
	needed = cm2_config_array_memory_bytes(&config);
	TEST_CHECK(context, needed == UINT64_C(1) << 30,
	    "8K processors of 1 Mbit need 1 GiB, got %llu",
	    (unsigned long long)needed);

	memset(&limits, 0, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = needed - 1;
	cm2_budget_init(&budget, &limits);
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_budget_charge(&budget,
	    CM2_RESOURCE_HOST_MEMORY, needed, &error), CM2_ERR_BUDGET, &error);
}

/*
 * The first machine as -s settings: one "key=value" per line of
 * first_machine_lines, in that order, with room for a few more. Each
 * setting is a string of its own, so a test can replace or add one.
 */
#define SETTINGS_MAX		(CM2_NITEMS(first_machine_lines) + 4)
#define SETTING_BYTES		(CM2_CONFIG_MAX_LINE + 8)

typedef struct config_settings {
	const char	*items[SETTINGS_MAX];
	char		 storage[SETTINGS_MAX][SETTING_BYTES];
	size_t		 count;
} config_settings_t;

/* Add one setting after the others. */
static void
settings_append(config_settings_t *settings, const char *setting)
{
	char *slot;

	if (settings->count >= SETTINGS_MAX ||
	    strlen(setting) >= SETTING_BYTES)
		abort();
	slot = settings->storage[settings->count];
	(void)strlcpy(slot, setting, SETTING_BYTES);
	settings->items[settings->count] = slot;
	settings->count++;
}

/*
 * The first machine's settings with the one for key replaced by
 * replacement, or left out when replacement is NULL; a NULL key changes
 * nothing. A line "key value" becomes the setting "key=value".
 */
static void
first_machine_settings(config_settings_t *settings, const char *key,
    const char *replacement)
{
	char setting[SETTING_BYTES];

	settings->count = 0;
	for (size_t i = 0; i < CM2_NITEMS(first_machine_lines); i++) {
		const char *line = first_machine_lines[i];

		if (key != NULL && line_sets_key(line, key)) {
			if (replacement != NULL)
				settings_append(settings, replacement);
			continue;
		}
		(void)strlcpy(setting, line, sizeof(setting));
		*strchr(setting, ' ') = '=';
		settings_append(settings, setting);
	}
}

static void
check_settings_rejected(test_context_t *context, const char *description,
    const config_settings_t *settings, cm2_status_t expected_status,
    const char *expected_message)
{
	cm2_config_t config;
	cm2_error_t error;
	cm2_status_t status;

	cm2_error_clear(&error);
	status = cm2_config_parse_settings(settings->items, settings->count,
	    &config, &error);
	TEST_CHECK(context, status == expected_status,
	    "%s: status %s, expected %s (message: %s)", description,
	    cm2_status_name(status), cm2_status_name(expected_status),
	    error.message);
	TEST_CHECK(context, error.status == status,
	    "%s: error record holds %s", description,
	    cm2_status_name(error.status));
	TEST_CHECK(context, strstr(error.message, expected_message) != NULL,
	    "%s: message \"%s\" lacks \"%s\"", description, error.message,
	    expected_message);
}

/*
 * The first machine as settings parses to the configuration its file
 * gives, and so does the same list in reverse order.
 */
static void
test_settings_first_machine(test_context_t *context)
{
	config_settings_t settings, reversed;
	cm2_config_t from_file, from_settings;
	config_text_t text;
	cm2_error_t error;

	first_machine(&text);
	if (!TEST_REQUIRE_STATUS(context, parse_text(&text, &from_file,
	    &error), CM2_OK, &error))
		return;

	first_machine_settings(&settings, NULL, NULL);
	reversed.count = 0;
	for (size_t i = settings.count; i > 0; i--)
		settings_append(&reversed, settings.items[i - 1]);

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_config_parse_settings(
	    settings.items, settings.count, &from_settings, &error), CM2_OK,
	    &error))
		return;
	TEST_CHECK(context, bcmp(&from_file, &from_settings,
	    sizeof(from_file)) == 0, "settings parse to another configuration");

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_config_parse_settings(
	    reversed.items, reversed.count, &from_settings, &error), CM2_OK,
	    &error))
		return;
	TEST_CHECK(context, bcmp(&from_file, &from_settings,
	    sizeof(from_file)) == 0,
	    "reversed settings parse to another configuration");
}

/* A setting put in place of the first machine's one for key. */
typedef struct setting_case {
	const char	*description;
	const char	*key;
	const char	*setting;
	cm2_status_t	 status;
	const char	*message;
} setting_case_t;

/*
 * The setting of io is the ninth, fpu's the eighth. A malformed setting
 * names its position and its key: the text before its first '=', or the
 * whole setting without one, quoted unless it is a known key.
 */
static const setting_case_t setting_cases[] = {
	{ "no '='", "io", "io", CM2_ERR_INVALID,
	    "setting 9 (io): no '=' between key and value" },
	{ "empty key", "io", "=none", CM2_ERR_INVALID,
	    "setting 9 (''): empty key" },
	{ "empty value", "io", "io=", CM2_ERR_INVALID,
	    "setting 9 (io): empty value" },
	{ "blank in the value", "io", "io= none", CM2_ERR_INVALID,
	    "setting 9 (io), column 4: a blank" },
	{ "blank in the key", "io", "i o=none", CM2_ERR_INVALID,
	    "setting 9 ('i o'), column 2: a blank" },
	{ "'#' in the value", "io", "io=none#x", CM2_ERR_INVALID,
	    "setting 9 (io), column 8: a '#'" },
	{ "'#' in the key", "io", "#io=none", CM2_ERR_INVALID,
	    "setting 9 ('#io'), column 1: a '#'" },
	{ "'#' alone after '='", "io", "io=#", CM2_ERR_INVALID,
	    "setting 9 (io), column 4: a '#'" },
	{ "tab", "io", "io=\tnone", CM2_ERR_INVALID,
	    "setting 9 (io), column 4: byte 0x09 is not printable ASCII" },
	{ "line feed", "io", "io=none\n", CM2_ERR_INVALID,
	    "setting 9 (io), column 8: byte 0x0a is not printable ASCII" },
	{ "byte above 0x7e", "io", "io=n\xc3\xa9", CM2_ERR_INVALID,
	    "setting 9 (io), column 5: byte 0xc3 is not printable ASCII" },
	{ "unknown key", "io", "turbo=on", CM2_ERR_INVALID,
	    "setting 9 ('turbo'): unknown key 'turbo'" },
	{ "unknown value", "fpu", "fpu=wtl1164", CM2_ERR_INVALID,
	    "setting 8 (fpu): unknown fpu value 'wtl1164'" },
	{ "value with a second '='", "fpu", "fpu=none=x", CM2_ERR_INVALID,
	    "setting 8 (fpu): unknown fpu value 'none=x'" },
	{ "unsupported value", "model", "model=cm-200", CM2_ERR_UNSUPPORTED,
	    "setting 1 (model): model cm-200 is not supported" },
	{ "leading zero", "febi-units", "febi-units=01", CM2_ERR_INVALID,
	    "setting 13 (febi-units): febi-units value '01' is not a decimal "
	    "number" },
	{ "one setting's rule", "febi-units", "febi-units=5",
	    CM2_ERR_INVALID, "setting 13 (febi-units): febi-units 5 is not "
	    "from 1 to 4" },
	{ "two settings' rule", "sequencers", "sequencers=2",
	    CM2_ERR_INVALID, "settings 3 (processors) and 4 (sequencers): "
	    "processors 8192 with sequencers 2 is not a CM-2 partition" },
};

static void
test_settings_malformed(test_context_t *context)
{
	char longest[CM2_CONFIG_MAX_LINE + 2];
	config_settings_t settings;

	for (size_t i = 0; i < CM2_NITEMS(setting_cases); i++) {
		const setting_case_t *c = &setting_cases[i];

		first_machine_settings(&settings, c->key, c->setting);
		check_settings_rejected(context, c->description, &settings,
		    c->status, c->message);
	}

	/*
	 * A setting of 256 bytes, the longest a line can be, is read and its
	 * value refused by its key's rule; one of 257 is too long.
	 */
	memset(longest, 'x', sizeof(longest) - 1);
	bcopy("fpu=", longest, 4);
	longest[CM2_CONFIG_MAX_LINE] = '\0';
	first_machine_settings(&settings, "fpu", longest);
	check_settings_rejected(context, "256 bytes", &settings,
	    CM2_ERR_INVALID, "setting 8 (fpu): unknown fpu value 'xxx");
	longest[CM2_CONFIG_MAX_LINE] = 'x';
	longest[CM2_CONFIG_MAX_LINE + 1] = '\0';
	first_machine_settings(&settings, "fpu", longest);
	check_settings_rejected(context, "257 bytes", &settings,
	    CM2_ERR_INVALID, "setting 8 (fpu): longer than 256 bytes");
}

/*
 * A repeated key names both settings; a missing one the last setting;
 * a rule the settings of its keys wherever they are.
 */
static void
test_settings_keys(test_context_t *context)
{
	config_settings_t settings;

	first_machine_settings(&settings, NULL, NULL);
	settings_append(&settings, "fpu=none");
	check_settings_rejected(context, "repeated key", &settings,
	    CM2_ERR_INVALID, "setting 16 (fpu): duplicate key fpu, first set "
	    "on setting 8 (fpu)");

	first_machine_settings(&settings, "sequencers", NULL);
	check_settings_rejected(context, "missing key", &settings,
	    CM2_ERR_INVALID,
	    "end of settings after setting 14: missing key sequencers");

	settings.count = 0;
	check_settings_rejected(context, "no settings", &settings,
	    CM2_ERR_INVALID, "no settings: missing key model");

	first_machine_settings(&settings, "sequencers", NULL);
	settings_append(&settings, "sequencers=2");
	check_settings_rejected(context, "rule across the list", &settings,
	    CM2_ERR_INVALID, "settings 3 (processors) and 15 (sequencers): "
	    "processors 8192 with sequencers 2");
}

static void
test_load_files(test_context_t *context)
{
	char path[PATH_MAX], dir[PATH_MAX], fifo[PATH_MAX + 8];
	config_text_t text;
	cm2_config_t config;
	cm2_error_t error;

	first_machine(&text);
	if (test_write_temp_file(context, text.bytes, text.length, path)) {
		cm2_error_clear(&error);
		TEST_CHECK_STATUS(context, cm2_config_load(path, &config,
		    &error), CM2_OK, &error);
		(void)unlink(path);
	}

	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_config_load("/nonexistent/cm2.conf",
	    &config, &error), CM2_ERR_IO, &error);
	TEST_CHECK(context, strstr(error.message, "nonexistent") == NULL,
	    "message names the path: %s", error.message);

	if (!test_make_temp_dir(context, dir))
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_config_load(dir, &config, &error),
	    CM2_ERR_INVALID, &error);

	/* A FIFO with no writer must be rejected, not waited on. */
	(void)snprintf(fifo, sizeof(fifo), "%s/fifo", dir);
	if (TEST_REQUIRE(context, mkfifo(fifo, 0600) == 0, "mkfifo failed")) {
		cm2_error_clear(&error);
		TEST_CHECK_STATUS(context, cm2_config_load(fifo, &config,
		    &error), CM2_ERR_INVALID, &error);
		(void)unlink(fifo);
	}
	(void)rmdir(dir);

	/* A file over the limit is rejected before it is read. */
	text_clear(&text);
	while (text.length <= CM2_CONFIG_MAX_BYTES)
		text_append(&text, "\n", 1);
	if (test_write_temp_file(context, text.bytes, text.length, path)) {
		cm2_error_clear(&error);
		TEST_CHECK_STATUS(context, cm2_config_load(path, &config,
		    &error), CM2_ERR_INVALID, &error);
		(void)unlink(path);
	}
}

static const test_case_t cases[] = {
	TEST_CASE(test_first_machine),
	TEST_CASE(test_layout_freedom),
	TEST_CASE(test_every_key_is_required),
	TEST_CASE(test_malformed_entries),
	TEST_CASE(test_febi_placement),
	TEST_CASE(test_rule_names_the_lines_of_its_keys),
	TEST_CASE(test_every_rule_names_its_keys),
	TEST_CASE(test_every_key_has_a_spec),
	TEST_CASE(test_valid_sizes),
	TEST_CASE(test_chip_kinds),
	TEST_CASE(test_sprint_and_fpu),
	TEST_CASE(test_io_key),
	TEST_CASE(test_line_bytes),
	TEST_CASE(test_long_token_is_cut),
	TEST_CASE(test_size_limit),
	TEST_CASE(test_empty_inputs),
	TEST_CASE(test_validate_in_code),
	TEST_CASE(test_febi_rules_in_code),
	TEST_CASE(test_memory_against_budget),
	TEST_CASE(test_load_files),
	TEST_CASE(test_settings_first_machine),
	TEST_CASE(test_settings_malformed),
	TEST_CASE(test_settings_keys),
};

int
main(void)
{
	return (test_main("config", cases, CM2_NITEMS(cases)));
}

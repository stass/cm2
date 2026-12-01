/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The configuration's canonical text and hash (cm2_config_format(),
 * cm2_config_hash()).
 *
 * The exact text and hash of the configuration in tests/data are
 * written out here, the hashes as sha256sum(1) prints them for the
 * texts, so the format is pinned independently of the formatter. Layout
 * (comments, blank lines, spacing, key order) must not change the hash.
 * Random valid configurations must parse back from their text to
 * themselves, and changing any one key to another valid value must change
 * the hash. In the random configurations a named key takes one of the
 * supported names in config.c's value table, and a numeric key one of the
 * values its rule allows, written out below apart from config.c's rules;
 * validation of every drawn configuration checks the two agree. A file
 * and -s settings that hold the same configuration in any order and
 * layout give it the same text and hash (invariant I15).
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/sha256.h>

#include "core/config_keys.h"
#include "core/machine_sizes.h"
#include "harness.h"

#define RANDOM_CONFIGS	512
#define REDRAWS		16

/* The configuration of tests/data/cm2-8k.conf, as canonical text. */
static const char first_machine_text[] =
    "model cm-2\n"
    "clock-hz 7000000\n"
    "processors 8192\n"
    "sequencers 1\n"
    "memory-bits 65536\n"
    "chip beta\n"
    "sprint version-1\n"
    "fpu none\n"
    "io none\n"
    "microcontroller rev-4\n"
    "nexus rev-3\n"
    "febi sun-vme-rev-2\n"
    "febi-units 1\n"
    "febi-vme-base 8388608\n"
    "febi-vme-am 61\n";
static const char first_machine_sha256[] =
    "41418a887c4a56dffd295b240ccc4c845d8a72e8791ac46d57a18e3b84acd74a";

/*
 * The partitions a CM-2 offered and the memory sizes that were built
 * (design 9.4), and the A24 space and FEBI register block the placement
 * rule works in.
 */
static const struct {
	uint32_t	processors;
	uint32_t	sequencers;
} partitions[] = {
	{ 8192, 1 }, { 16384, 1 }, { 16384, 2 }, { 32768, 2 }, { 32768, 4 },
	{ 65536, 4 },
};
static const uint32_t memory_bits[] = { 65536, 262144, 1048576 };
#define A24_BLOCKS	256u		/* 64 KB blocks in A24 space */
#define BLOCK_BYTES	65536u

/* A fixed xorshift sequence, so every run draws the same configurations. */
static uint32_t
next_random(uint32_t *state)
{
	uint32_t x = *state;

	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	*state = x;
	return (x);
}

static uint32_t
random_below(uint32_t *state, uint32_t bound)
{
	return (next_random(state) % bound);
}

/*
 * Whether a supported name of a named key is valid beside the keys drawn
 * before it: io names a backplane the partition has.
 */
static bool
named_value_allowed(const cm2_config_t *config, cm2_config_key_t key,
    uint32_t value)
{
	cm2_config_t candidate = *config;

	if (key != CM2_CONFIG_KEY_IO)
		return (true);
	cm2_config_set(&candidate, key, value);
	return (!candidate.io.framebuffer ||
	    cm2_backplane_present(candidate.processors, candidate.sequencers,
	    candidate.io.backplane));
}

/*
 * A random valid value of key in config, whose keys before key in the
 * table are set: a supported name of a named key that is valid beside
 * them, or one of the numbers the key's rule allows. A numeric key
 * without a case here is a key this test does not know yet; it reports
 * it and the configuration fails.
 */
static uint32_t
random_value(test_context_t *context, uint32_t *state,
    const cm2_config_t *config, cm2_config_key_t key)
{
	const cm2_config_key_spec_t *spec = cm2_config_key_spec(key);
	size_t index, choices;

	if (spec->values != NULL) {
		/* The index-th allowed name, counting only those. */
		choices = 0;
		for (size_t v = 0; v < spec->value_count; v++)
			if (spec->values[v].supported &&
			    named_value_allowed(config, key,
			    spec->values[v].value))
				choices++;
		if (!TEST_REQUIRE(context, choices > 0,
		    "key %s: no supported value", spec->name))
			return (0);
		index = random_below(state, (uint32_t)choices);
		for (size_t v = 0; v < spec->value_count; v++) {
			if (!spec->values[v].supported ||
			    !named_value_allowed(config, key,
			    spec->values[v].value))
				continue;
			if (index == 0)
				return (spec->values[v].value);
			index--;
		}
		return (0);
	}

	switch ((int)key) {
	case CM2_CONFIG_KEY_CLOCK_HZ:
		return (7000000);
	case CM2_CONFIG_KEY_PROCESSORS:
		index = random_below(state, CM2_NITEMS(partitions));
		return (partitions[index].processors);
	case CM2_CONFIG_KEY_SEQUENCERS:
		/* One of the partitions of the processors drawn before. */
		choices = 0;
		for (size_t i = 0; i < CM2_NITEMS(partitions); i++)
			if (partitions[i].processors == config->processors)
				choices++;
		if (choices == 0)
			return (0);
		index = random_below(state, (uint32_t)choices);
		for (size_t i = 0; i < CM2_NITEMS(partitions); i++) {
			if (partitions[i].processors != config->processors)
				continue;
			if (index == 0)
				return (partitions[i].sequencers);
			index--;
		}
		return (0);
	case CM2_CONFIG_KEY_MEMORY_BITS:
		return (memory_bits[random_below(state,
		    CM2_NITEMS(memory_bits))]);
	case CM2_CONFIG_KEY_FEBI_UNITS:
		return (1 + random_below(state, 4));
	case CM2_CONFIG_KEY_FEBI_VME_BASE:
		/* Every unit's block inside A24 space. */
		return (BLOCK_BYTES * random_below(state,
		    A24_BLOCKS - config->febi_units + 1));
	case CM2_CONFIG_KEY_FEBI_VME_AM:
		return (61);
	default:
		TEST_CHECK(context, false, "key %s: no valid values listed",
		    spec->name);
		return (0);
	}
}

/*
 * A random valid configuration: every key set to a random valid value,
 * in table order. The table lists each numeric key after the keys its
 * rule depends on, so each draw sees the keys it depends on.
 */
static void
random_config(test_context_t *context, uint32_t *state, cm2_config_t *config)
{
	bzero(config, sizeof(*config));
	for (int key = 0; key < CM2_CONFIG_KEY_COUNT; key++)
		cm2_config_set(config, (cm2_config_key_t)key,
		    random_value(context, state, config, (cm2_config_key_t)key));
}

/* Whether two configurations hold the same value for every key. */
static bool
configs_equal(const cm2_config_t *a, const cm2_config_t *b)
{
	for (int key = 0; key < CM2_CONFIG_KEY_COUNT; key++) {
		if (cm2_config_get(a, (cm2_config_key_t)key) !=
		    cm2_config_get(b, (cm2_config_key_t)key))
			return (false);
	}
	return (true);
}

static size_t
lines_in(const char *text)
{
	size_t count = 0;

	for (; *text != '\0'; text++)
		if (*text == '\n')
			count++;
	return (count);
}

/*
 * Load a configuration from tests/data and check its canonical text and
 * hash against the ones written out above.
 */
static void
check_data_file(test_context_t *context, const char *path,
    const char *expected_text, const char *expected_sha256)
{
	char text[CM2_CONFIG_TEXT_MAX], hex[CM2_SHA256_HEX_SIZE];
	cm2_sha256_digest_t digest;
	cm2_config_t config;
	cm2_error_t error;
	size_t length;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_config_load(path, &config,
	    &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_config_format(&config, text,
	    &length, &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, length == strlen(expected_text) &&
	    strcmp(text, expected_text) == 0,
	    "%s: canonical text\n%s\nis not\n%s", path, text, expected_text);

	if (!TEST_REQUIRE_STATUS(context, cm2_config_hash(&config,
	    context->fastpaths, &digest, &error), CM2_OK, &error))
		return;
	cm2_sha256_format_hex(&digest, hex);
	TEST_CHECK(context, strcmp(hex, expected_sha256) == 0,
	    "%s: hash %s, expected %s", path, hex, expected_sha256);
}

static void
test_data_files(test_context_t *context)
{
	check_data_file(context, "tests/data/cm2-8k.conf", first_machine_text,
	    first_machine_sha256);
}

/* Comments, blank lines, tabs and the key order leave the hash as it is. */
static void
test_layout_leaves_the_hash(test_context_t *context)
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
	char text[CM2_CONFIG_TEXT_MAX], hex[CM2_SHA256_HEX_SIZE];
	cm2_sha256_digest_t digest;
	cm2_config_t config;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_config_parse(layout,
	    strlen(layout), &config, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE_STATUS(context, cm2_config_format(&config, text,
	    NULL, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, cm2_config_hash(&config,
	    context->fastpaths, &digest, &error), CM2_OK, &error))
		return;
	cm2_sha256_format_hex(&digest, hex);
	TEST_CHECK(context, strcmp(text, first_machine_text) == 0,
	    "canonical text of the reordered file:\n%s", text);
	TEST_CHECK(context, strcmp(hex, first_machine_sha256) == 0,
	    "hash of the reordered file: %s", hex);
}

/*
 * Every random valid configuration parses back from its canonical text
 * to itself, its text has one line per key, and the text of the
 * parsed configuration is the same text.
 */
static void
test_text_parses_back(test_context_t *context)
{
	char text[CM2_CONFIG_TEXT_MAX], again[CM2_CONFIG_TEXT_MAX];
	cm2_config_t config, parsed;
	uint32_t state = 0x9e3779b9u;
	cm2_error_t error;
	size_t length;

	for (int i = 0; i < RANDOM_CONFIGS; i++) {
		random_config(context, &state, &config);
		cm2_error_clear(&error);
		if (!TEST_REQUIRE_STATUS(context, cm2_config_format(&config,
		    text, &length, &error), CM2_OK, &error))
			return;
		TEST_CHECK(context, lines_in(text) == CM2_CONFIG_KEY_COUNT,
		    "configuration %d: %zu lines for %d keys:\n%s", i,
		    lines_in(text), (int)CM2_CONFIG_KEY_COUNT, text);
		if (!TEST_REQUIRE_STATUS(context, cm2_config_parse(text, length,
		    &parsed, &error), CM2_OK, &error))
			return;
		TEST_CHECK(context, configs_equal(&config, &parsed),
		    "configuration %d does not parse back to itself:\n%s", i,
		    text);
		if (!TEST_REQUIRE_STATUS(context, cm2_config_format(&parsed,
		    again, NULL, &error), CM2_OK, &error))
			return;
		TEST_CHECK(context, strcmp(text, again) == 0,
		    "configuration %d: the parsed text differs:\n%s\n%s", i,
		    text, again);
	}
}

/* The canonical text's lines, each "key value", pointing into a copy. */
typedef struct text_lines {
	char		 copy[CM2_CONFIG_TEXT_MAX];
	const char	*lines[CM2_CONFIG_KEY_COUNT];
	size_t		 count;
} text_lines_t;

/* Split a canonical text of one line per key into its lines. */
static void
split_lines(const char *text, text_lines_t *split)
{
	char *line, *newline;

	(void)strlcpy(split->copy, text, sizeof(split->copy));
	split->count = 0;
	for (line = split->copy; *line != '\0'; line = newline + 1) {
		newline = strchr(line, '\n');
		if (newline == NULL || split->count == CM2_CONFIG_KEY_COUNT)
			abort();
		*newline = '\0';
		split->lines[split->count++] = line;
	}
}

/* Shuffle the lines in place, Fisher-Yates over the fixed sequence. */
static void
shuffle_lines(uint32_t *state, text_lines_t *split)
{
	const char *moving;
	size_t other;

	for (size_t i = split->count; i > 1; i--) {
		other = random_below(state, (uint32_t)i);
		moving = split->lines[i - 1];
		split->lines[i - 1] = split->lines[other];
		split->lines[other] = moving;
	}
}

/* Append text to a buffer of CM2_CONFIG_MAX_BYTES, which it fits. */
static void
file_append(char *file, size_t *used, const char *text)
{
	size_t length = strlen(text);

	if (length > CM2_CONFIG_MAX_BYTES - *used)
		abort();
	bcopy(text, file + *used, length);
	*used += length;
}

/*
 * The lines as a file: in their present order, each written with a tab
 * or several spaces between key and value, and comments and blank lines
 * drawn in between and after values.
 */
static void
write_messy_file(uint32_t *state, const text_lines_t *split, char *file,
    size_t *used)
{
	static const char *const separators[] = { " ", "\t", "   ", " \t " };
	static const char *const fillers[] = {
		"", "\n", "# a comment\n", "\t \n", "#\n",
	};
	char key[CM2_CONFIG_MAX_LINE + 1];
	const char *value;
	size_t key_length;

	*used = 0;
	for (size_t i = 0; i < split->count; i++) {
		file_append(file, used, fillers[random_below(state,
		    CM2_NITEMS(fillers))]);
		value = strchr(split->lines[i], ' ') + 1;
		key_length = (size_t)(value - 1 - split->lines[i]);
		bcopy(split->lines[i], key, key_length);
		key[key_length] = '\0';
		file_append(file, used, key);
		file_append(file, used, separators[random_below(state,
		    CM2_NITEMS(separators))]);
		file_append(file, used, value);
		if (random_below(state, 2) == 0)
			file_append(file, used, "  # after the value");
		file_append(file, used, "\n");
	}
}

/*
 * The lines as -s settings, in their present order: "key value" becomes
 * "key=value".
 */
static void
write_settings(const text_lines_t *split,
    char settings[CM2_CONFIG_KEY_COUNT][CM2_CONFIG_MAX_LINE + 1],
    const char *pointers[CM2_CONFIG_KEY_COUNT])
{
	for (size_t i = 0; i < split->count; i++) {
		(void)strlcpy(settings[i], split->lines[i],
		    CM2_CONFIG_MAX_LINE + 1);
		*strchr(settings[i], ' ') = '=';
		pointers[i] = settings[i];
	}
}

/*
 * The canonical text and hash of a parse, compared with the expected
 * ones; form names the input's form in a failure.
 */
static void
check_same_name(test_context_t *context, int index, const char *form,
    const cm2_config_t *parsed, const char *expected_text,
    const cm2_sha256_digest_t *expected_digest)
{
	char text[CM2_CONFIG_TEXT_MAX];
	cm2_sha256_digest_t digest;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (!TEST_REQUIRE_STATUS(context, cm2_config_format(parsed, text, NULL,
	    &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, cm2_config_hash(parsed,
	    context->fastpaths, &digest, &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, strcmp(text, expected_text) == 0,
	    "configuration %d as %s: canonical text\n%s\ninstead of\n%s",
	    index, form, text, expected_text);
	TEST_CHECK(context, bcmp(&digest, expected_digest,
	    sizeof(digest)) == 0, "configuration %d as %s: another hash", index,
	    form);
}

/*
 * Invariant I15 of design-frontend.md: one configuration has one name
 * whatever form gives it. Each random valid configuration, written as a
 * file with its lines shuffled and comments, blank lines and spacing
 * drawn in, and as -s settings in another shuffled order, parses to
 * configurations with its own canonical text and hash. The oracle is the
 * configuration drawn in code, not anything the parser produced.
 */
static void
test_forms_give_one_name(test_context_t *context)
{
	static char file[CM2_CONFIG_MAX_BYTES];
	char settings[CM2_CONFIG_KEY_COUNT][CM2_CONFIG_MAX_LINE + 1];
	const char *pointers[CM2_CONFIG_KEY_COUNT];
	char text[CM2_CONFIG_TEXT_MAX];
	cm2_sha256_digest_t digest;
	cm2_config_t config, parsed;
	uint32_t state = 0x6d2b79f5u;
	text_lines_t split;
	cm2_error_t error;
	size_t used;

	for (int i = 0; i < RANDOM_CONFIGS; i++) {
		random_config(context, &state, &config);
		cm2_error_clear(&error);
		if (!TEST_REQUIRE_STATUS(context, cm2_config_format(&config,
		    text, NULL, &error), CM2_OK, &error) ||
		    !TEST_REQUIRE_STATUS(context, cm2_config_hash(&config,
		    context->fastpaths, &digest, &error), CM2_OK, &error))
			return;
		split_lines(text, &split);

		shuffle_lines(&state, &split);
		write_messy_file(&state, &split, file, &used);
		if (!TEST_REQUIRE_STATUS(context, cm2_config_parse(file, used,
		    &parsed, &error), CM2_OK, &error))
			return;
		check_same_name(context, i, "a file", &parsed, text, &digest);

		shuffle_lines(&state, &split);
		write_settings(&split, settings, pointers);
		if (!TEST_REQUIRE_STATUS(context, cm2_config_parse_settings(
		    pointers, split.count, &parsed, &error), CM2_OK, &error))
			return;
		check_same_name(context, i, "settings", &parsed, text,
		    &digest);
	}
}

/*
 * A valid configuration that differs from base in key alone; false when
 * REDRAWS draws found none. A draw may break a rule that relates key to
 * another key, such as the partition's, and is then drawn again.
 */
static bool
change_one_key(test_context_t *context, uint32_t *state,
    const cm2_config_t *base, cm2_config_key_t key, cm2_config_t *changed)
{
	for (int redraw = 0; redraw < REDRAWS; redraw++) {
		*changed = *base;
		cm2_config_set(changed, key, random_value(context, state,
		    changed, key));
		if (cm2_config_get(changed, key) == cm2_config_get(base, key))
			continue;
		if (cm2_config_validate(changed, NULL) == CM2_OK)
			return (true);
	}
	return (false);
}

/*
 * Changing one key of a valid configuration to another valid value
 * changes the hash. A key with one valid value cannot change, which the
 * test cannot help; every key the random
 * configurations show with two values must change at least once.
 */
static void
test_hash_follows_every_key(test_context_t *context)
{
	cm2_sha256_digest_t base_digest, changed_digest;
	unsigned int changes[CM2_CONFIG_KEY_COUNT];
	uint32_t first_value[CM2_CONFIG_KEY_COUNT];
	bool seen[CM2_CONFIG_KEY_COUNT], varies[CM2_CONFIG_KEY_COUNT];
	cm2_config_t base, changed;
	uint32_t state = 0x2545f491u;
	cm2_error_t error;

	bzero(changes, sizeof(changes));
	bzero(seen, sizeof(seen));
	bzero(varies, sizeof(varies));
	for (int i = 0; i < RANDOM_CONFIGS; i++) {
		random_config(context, &state, &base);
		cm2_error_clear(&error);
		if (!TEST_REQUIRE_STATUS(context, cm2_config_hash(&base,
		    context->fastpaths, &base_digest, &error), CM2_OK, &error))
			return;
		for (int key = 0; key < CM2_CONFIG_KEY_COUNT; key++) {
			uint32_t value = cm2_config_get(&base,
			    (cm2_config_key_t)key);

			if (!seen[key]) {
				seen[key] = true;
				first_value[key] = value;
			} else if (value != first_value[key]) {
				varies[key] = true;
			}
			if (!change_one_key(context, &state, &base,
			    (cm2_config_key_t)key, &changed))
				continue;
			changes[key]++;
			if (!TEST_REQUIRE_STATUS(context, cm2_config_hash(
			    &changed, context->fastpaths, &changed_digest,
			    &error), CM2_OK, &error))
				return;
			TEST_CHECK(context, bcmp(&base_digest, &changed_digest,
			    sizeof(base_digest)) != 0,
			    "configuration %d: changing %s leaves the hash", i,
			    cm2_config_key_spec((cm2_config_key_t)key)->name);
		}
	}

	for (int key = 0; key < CM2_CONFIG_KEY_COUNT; key++)
		TEST_CHECK(context, !varies[key] || changes[key] > 0,
		    "%s takes several values but never changed alone",
		    cm2_config_key_spec((cm2_config_key_t)key)->name);
}

/*
 * CM2_CONFIG_TEXT_MAX holds the longest text the key table allows: every
 * key, each with its longest value name or a ten-digit number, and the
 * NUL.
 */
static void
test_text_bound_holds_every_key(test_context_t *context)
{
	size_t longest_text = 1;

	for (int key = 0; key < CM2_CONFIG_KEY_COUNT; key++) {
		const cm2_config_key_spec_t *spec =
		    cm2_config_key_spec((cm2_config_key_t)key);
		size_t longest_value = strlen("4294967295");

		if (spec->values != NULL) {
			longest_value = 0;
			for (size_t v = 0; v < spec->value_count; v++) {
				size_t length = strlen(spec->values[v].name);

				if (length > longest_value)
					longest_value = length;
			}
		}
		longest_text += strlen(spec->name) + 1 + longest_value + 1;
	}
	TEST_CHECK(context, longest_text <= CM2_CONFIG_TEXT_MAX,
	    "the longest canonical text takes %zu bytes, above %d",
	    longest_text, CM2_CONFIG_TEXT_MAX);
}

/*
 * A configuration that fails validation has no text and no hash: the
 * call fails as cm2_config_validate() does, leaving an empty text and a
 * zero digest.
 */
static void
test_invalid_configuration_has_no_hash(test_context_t *context)
{
	static const cm2_sha256_digest_t zero;
	char text[CM2_CONFIG_TEXT_MAX];
	cm2_sha256_digest_t digest;
	cm2_config_t config;
	cm2_error_t error;
	size_t length;
	uint32_t state = 1;

	random_config(context, &state, &config);
	config.fpu = (cm2_fpu_t)7;

	cm2_error_clear(&error);
	memset(text, 'x', sizeof(text));
	length = 99;
	TEST_CHECK_STATUS(context, cm2_config_format(&config, text, &length,
	    &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, text[0] == '\0' && length == 0,
	    "a refused text is not empty");
	TEST_CHECK(context, strstr(error.message, "fpu: 7 is not a defined "
	    "value") != NULL, "message: %s", error.message);

	cm2_error_clear(&error);
	memset(&digest, 0xa5, sizeof(digest));
	TEST_CHECK_STATUS(context, cm2_config_hash(&config,
	    context->fastpaths, &digest, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK(context, bcmp(&digest, &zero, sizeof(digest)) == 0,
	    "a refused hash is not zero");

	config.fpu = CM2_FPU_NONE;
	config.model = CM2_MODEL_CM200;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, cm2_config_hash(&config,
	    context->fastpaths, &digest, &error), CM2_ERR_UNSUPPORTED, &error);
}

static const test_case_t cases[] = {
	TEST_CASE(test_data_files),
	TEST_CASE(test_layout_leaves_the_hash),
	TEST_CASE(test_text_parses_back),
	TEST_CASE(test_forms_give_one_name),
	TEST_CASE(test_hash_follows_every_key),
	TEST_CASE(test_text_bound_holds_every_key),
	TEST_CASE(test_invalid_configuration_has_no_hash),
};

int
main(void)
{
	return (test_main("config_text", cases, CM2_NITEMS(cases)));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The configuration parser: the entry layer, over two forms of input.
 * The input is untrusted.
 *
 * A configuration arrives as a file, whose lines the syntax layer
 * (load/config_syntax.h) turns into entries, or as -s settings, each
 * "key=value" one entry. Both forms meet in apply_entry(), which applies
 * the per-entry rules: a known key, given once, with a value of that
 * key's form. Each key records the place that set it, its line or its
 * setting's position, which rejects duplicates and, once every entry is
 * read, finds missing keys. Only then are the cross-field rules checked,
 * because they relate keys that may come in any order; a failed rule's
 * diagnostic names the places that set the keys it relates. So equal
 * entries give an equal configuration whatever their form and order.
 *
 * The first problem found ends the parse with a diagnostic that names
 * its place: "line 5" for a file, "setting 5 (febi-units)" for settings.
 * Bytes from the input reach a diagnostic only through cm2_quote().
 *
 * Every loop is bounded by the input, whose size is checked first, and
 * nothing recurses.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/config.h>

#include "core/config_keys.h"
#include "core/internal.h"
#include "load/config_syntax.h"
#include "load/file.h"

/* Where the entries come from, which decides how a place is named. */
typedef enum entry_source {
	FROM_FILE,		/* places are line numbers */
	FROM_SETTINGS		/* places are settings' positions, from 1 */
} entry_source_t;

/* One entry, in either form, at its place. */
typedef struct entry {
	cm2_config_token_t	key;
	cm2_config_token_t	value;
	unsigned int		place;
} entry_t;

typedef struct config_parser {
	cm2_config_t	*config;
	cm2_error_t	*error;
	entry_source_t	 source;
	/* The place that set each key, or 0 while the key is unset. */
	unsigned int	 key_place[CM2_CONFIG_KEY_COUNT];
} config_parser_t;

/* The place of one key, for a diagnostic that names several. */
typedef struct key_place {
	unsigned int		place;
	cm2_config_key_t	key;
} key_place_t;

/* Room for "setting N" and a quoted key: CM2_QUOTED_MAX and digits. */
#define PLACE_TEXT_MAX		(CM2_QUOTED_MAX + 32)

static cm2_status_t	apply_entry(config_parser_t *parser,
			    const entry_t *entry);
static cm2_status_t	apply_file_entry(void *context,
			    const cm2_config_entry_t *line_entry,
			    cm2_error_t *error CM2_UNUSED);
static cm2_status_t	check_missing_keys(const config_parser_t *parser,
			    unsigned int places);
static cm2_status_t	check_rules(const config_parser_t *parser);
static cm2_status_t	check_setting(const config_parser_t *parser,
			    const char *setting, unsigned int place,
			    entry_t *entry);
static bool		find_key(cm2_config_token_t token,
			    cm2_config_key_t *key);
static void		format_place(const config_parser_t *parser,
			    unsigned int place, cm2_config_token_t key_token,
			    char text[PLACE_TEXT_MAX]);
static void		format_place_list(const config_parser_t *parser,
			    key_place_t *places, size_t count, char *text,
			    size_t size);
static void		parser_init(config_parser_t *parser,
			    entry_source_t source, cm2_config_t *config,
			    cm2_error_t *error);
static bool		parse_decimal(cm2_config_token_t token,
			    uint32_t *value);
static cm2_status_t	store_named_value(config_parser_t *parser,
			    const entry_t *entry, cm2_config_key_t key,
			    const char *place);
static cm2_status_t	store_number(config_parser_t *parser,
			    const entry_t *entry, cm2_config_key_t key,
			    const char *place);

cm2_status_t
cm2_config_parse(const char *text, size_t length, cm2_config_t *config,
    cm2_error_t *error)
{
	cm2_config_syntax_result_t syntax;
	config_parser_t parser;
	cm2_status_t status;

	parser_init(&parser, FROM_FILE, config, error);
	status = cm2_config_syntax_read(text, length, apply_file_entry,
	    &parser, &syntax, error);
	if (status != CM2_OK)
		return (status);

	status = check_missing_keys(&parser, syntax.lines);
	if (status != CM2_OK)
		return (status);

	return (check_rules(&parser));
}

cm2_status_t
cm2_config_parse_settings(const char *const *settings, size_t count,
    cm2_config_t *config, cm2_error_t *error)
{
	config_parser_t parser;
	cm2_status_t status;
	entry_t entry;

	parser_init(&parser, FROM_SETTINGS, config, error);

	/*
	 * Each key can be given once and there are CM2_CONFIG_KEY_COUNT of
	 * them, so a longer list fails at a duplicate or an unknown key
	 * long before a position could pass what an unsigned int holds.
	 */
	for (size_t i = 0; i < count; i++) {
		status = check_setting(&parser, settings[i],
		    (unsigned int)(i + 1), &entry);
		if (status != CM2_OK)
			return (status);
		status = apply_entry(&parser, &entry);
		if (status != CM2_OK)
			return (status);
	}

	status = check_missing_keys(&parser, (unsigned int)count);
	if (status != CM2_OK)
		return (status);

	return (check_rules(&parser));
}

cm2_status_t
cm2_config_load(const char *path, cm2_config_t *config, cm2_error_t *error)
{
	cm2_status_t status;
	size_t length;
	void *text;

	status = cm2_read_input(path, CM2_CONFIG_MAX_BYTES, &text, &length,
	    error);
	if (status != CM2_OK)
		return (status);

	status = cm2_config_parse(text, length, config, error);
	free(text);
	return (status);
}

static void
parser_init(config_parser_t *parser, entry_source_t source,
    cm2_config_t *config, cm2_error_t *error)
{
	bzero(config, sizeof(*config));
	bzero(parser, sizeof(*parser));
	parser->config = config;
	parser->error = error;
	parser->source = source;
}

/*
 * The syntax layer's visitor: a file's entry, placed at its line. The
 * parser reports through its own error record, which is the one
 * cm2_config_parse() gave the syntax layer too.
 */
static cm2_status_t
apply_file_entry(void *context, const cm2_config_entry_t *line_entry,
    cm2_error_t *error CM2_UNUSED)
{
	config_parser_t *parser = context;
	entry_t entry = {
		.key = line_entry->key,
		.value = line_entry->value,
		.place = line_entry->line,
	};

	return (apply_entry(parser, &entry));
}

/*
 * One setting as a -s flag gives it, split at its first '=' into an
 * entry. A setting has no comment syntax and no blanks, so a '#' or a
 * blank anywhere makes it malformed: no text means one thing as a flag
 * and another as a file's line. The key named in a refusal is the text
 * before the first '=', or the whole setting when it has none.
 */
static cm2_status_t
check_setting(const config_parser_t *parser, const char *setting,
    unsigned int place, entry_t *entry)
{
	char place_text[PLACE_TEXT_MAX];
	cm2_config_token_t key_token;
	const char *equals;
	size_t length;

	length = strnlen(setting, CM2_CONFIG_MAX_LINE + 1);
	equals = memchr(setting, '=', length);
	key_token.text = setting;
	key_token.length = equals != NULL ? (size_t)(equals - setting) :
	    length;
	format_place(parser, place, key_token, place_text);

	if (length > CM2_CONFIG_MAX_LINE)
		return (cm2_error_set(parser->error, CM2_ERR_INVALID,
		    "%s: longer than %d bytes", place_text,
		    CM2_CONFIG_MAX_LINE));
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)setting[i];

		if (byte < 0x20 || byte > 0x7e)
			return (cm2_error_set(parser->error, CM2_ERR_INVALID,
			    "%s, column %zu: byte 0x%02x is not printable "
			    "ASCII", place_text, i + 1, byte));
		if (byte == ' ')
			return (cm2_error_set(parser->error, CM2_ERR_INVALID,
			    "%s, column %zu: a blank, which a setting cannot "
			    "hold", place_text, i + 1));
		if (byte == '#')
			return (cm2_error_set(parser->error, CM2_ERR_INVALID,
			    "%s, column %zu: a '#', which a setting cannot "
			    "hold: it has no comments", place_text, i + 1));
	}
	if (equals == NULL)
		return (cm2_error_set(parser->error, CM2_ERR_INVALID,
		    "%s: no '=' between key and value", place_text));
	if (key_token.length == 0)
		return (cm2_error_set(parser->error, CM2_ERR_INVALID,
		    "%s: empty key", place_text));
	if (key_token.length + 1 == length)
		return (cm2_error_set(parser->error, CM2_ERR_INVALID,
		    "%s: empty value", place_text));

	entry->key = key_token;
	entry->value.text = equals + 1;
	entry->value.length = length - key_token.length - 1;
	entry->place = place;
	return (CM2_OK);
}

/* The per-entry rules: a known key, given once, a value of its form. */
static cm2_status_t
apply_entry(config_parser_t *parser, const entry_t *entry)
{
	char place[PLACE_TEXT_MAX], first_place[PLACE_TEXT_MAX];
	cm2_quoted_t quoted_key;
	cm2_config_key_t key;
	cm2_status_t status;

	format_place(parser, entry->place, entry->key, place);
	if (!find_key(entry->key, &key))
		return (cm2_error_set(parser->error, CM2_ERR_INVALID,
		    "%s: unknown key %s", place, cm2_quote(&quoted_key,
		    entry->key.text, entry->key.length)));
	if (parser->key_place[key] != 0) {
		format_place(parser, parser->key_place[key], entry->key,
		    first_place);
		return (cm2_error_set(parser->error, CM2_ERR_INVALID,
		    "%s: duplicate key %s, first set on %s", place,
		    cm2_config_key_spec(key)->name, first_place));
	}

	if (cm2_config_key_spec(key)->values != NULL)
		status = store_named_value(parser, entry, key, place);
	else
		status = store_number(parser, entry, key, place);
	if (status != CM2_OK)
		return (status);

	parser->key_place[key] = entry->place;
	return (CM2_OK);
}

static bool
find_key(cm2_config_token_t token, cm2_config_key_t *key)
{
	for (int candidate = 0; candidate < CM2_CONFIG_KEY_COUNT;
	    candidate++) {
		const char *name =
		    cm2_config_key_spec((cm2_config_key_t)candidate)->name;

		if (strlen(name) == token.length &&
		    memcmp(name, token.text, token.length) == 0) {
			*key = (cm2_config_key_t)candidate;
			return (true);
		}
	}
	return (false);
}

/* One of the key's names, and a supported one. */
static cm2_status_t
store_named_value(config_parser_t *parser, const entry_t *entry,
    cm2_config_key_t key, const char *place)
{
	const cm2_config_key_spec_t *spec = cm2_config_key_spec(key);
	const cm2_config_value_t *named;
	cm2_quoted_t quoted_value;

	named = cm2_config_value_by_name(spec, entry->value.text,
	    entry->value.length);
	if (named == NULL)
		return (cm2_error_set(parser->error, CM2_ERR_INVALID,
		    "%s: unknown %s value %s", place, spec->name,
		    cm2_quote(&quoted_value, entry->value.text,
		    entry->value.length)));
	if (!named->supported)
		return (cm2_error_set(parser->error, CM2_ERR_UNSUPPORTED,
		    "%s: %s %s is not supported by cm2", place, spec->name,
		    named->name));

	cm2_config_set(parser->config, key, named->value);
	return (CM2_OK);
}

static cm2_status_t
store_number(config_parser_t *parser, const entry_t *entry,
    cm2_config_key_t key, const char *place)
{
	const cm2_config_key_spec_t *spec = cm2_config_key_spec(key);
	cm2_quoted_t quoted_value;
	uint32_t value;

	if (!parse_decimal(entry->value, &value))
		return (cm2_error_set(parser->error, CM2_ERR_INVALID,
		    "%s: %s value %s is not a decimal number from 0 to "
		    "4294967295 without sign or leading zeros", place,
		    spec->name, cm2_quote(&quoted_value, entry->value.text,
		    entry->value.length)));

	cm2_config_set(parser->config, key, value);
	return (CM2_OK);
}

/*
 * Decimal digits only, at most ten of them, no leading zero unless the
 * number is 0, and no more than UINT32_MAX. Ten digits cannot overflow
 * the 64-bit accumulator.
 */
static bool
parse_decimal(cm2_config_token_t token, uint32_t *value)
{
	uint64_t accumulated;

	if (token.length == 0 || token.length > 10)
		return (false);
	if (token.text[0] == '0' && token.length > 1)
		return (false);

	accumulated = 0;
	for (size_t i = 0; i < token.length; i++) {
		char digit = token.text[i];

		if (digit < '0' || digit > '9')
			return (false);
		accumulated = accumulated * 10 + (uint64_t)(digit - '0');
	}
	if (accumulated > UINT32_MAX)
		return (false);

	*value = (uint32_t)accumulated;
	return (true);
}

/*
 * A missing key is found at the end of the input, after places entries
 * or lines; the message says so.
 */
static cm2_status_t
check_missing_keys(const config_parser_t *parser, unsigned int places)
{
	const char *name;

	for (int key = 0; key < CM2_CONFIG_KEY_COUNT; key++) {
		if (parser->key_place[key] != 0)
			continue;
		name = cm2_config_key_spec((cm2_config_key_t)key)->name;
		if (parser->source == FROM_SETTINGS && places == 0)
			return (cm2_error_set(parser->error, CM2_ERR_INVALID,
			    "no settings: missing key %s", name));
		if (parser->source == FROM_SETTINGS)
			return (cm2_error_set(parser->error, CM2_ERR_INVALID,
			    "end of settings after setting %u: missing key %s",
			    places, name));
		if (places == 0)
			return (cm2_error_set(parser->error, CM2_ERR_INVALID,
			    "empty configuration: missing key %s", name));
		return (cm2_error_set(parser->error, CM2_ERR_INVALID,
		    "end of configuration after line %u: missing key %s",
		    places, name));
	}
	return (CM2_OK);
}

/*
 * The value checks and cross-field rules (cm2_config_check()), with the
 * places that set the failed check's keys put in front of its message in
 * ascending order: "line 5: ...", "lines 3 and 4: ...", "settings 3
 * (processors) and 4 (sequencers): ...". Every key is set by now, so
 * each key a failed check names has a place.
 */
static cm2_status_t
check_rules(const config_parser_t *parser)
{
	key_place_t places[CM2_CONFIG_KEY_COUNT];
	char place_list[CM2_ERROR_MESSAGE_MAX];
	cm2_config_key_set_t failed;
	cm2_error_t rule_error;
	cm2_status_t status;
	size_t place_count;

	cm2_error_clear(&rule_error);
	status = cm2_config_check(parser->config, &failed, &rule_error);
	if (status == CM2_OK)
		return (CM2_OK);

	place_count = 0;
	for (int key = 0; key < CM2_CONFIG_KEY_COUNT; key++) {
		if ((failed & CM2_CONFIG_KEY_BIT(key)) == 0)
			continue;
		places[place_count].place = parser->key_place[key];
		places[place_count].key = (cm2_config_key_t)key;
		place_count++;
	}
	format_place_list(parser, places, place_count, place_list,
	    sizeof(place_list));
	return (cm2_error_set(parser->error, status, "%s: %s", place_list,
	    rule_error.message));
}

/*
 * One place: "line 5" for a file, "setting 5 (KEY)" for settings, KEY
 * being the key's own name when the token is a known key and the token
 * quoted otherwise.
 */
static void
format_place(const config_parser_t *parser, unsigned int place,
    cm2_config_token_t key_token, char text[PLACE_TEXT_MAX])
{
	cm2_quoted_t quoted_key;
	cm2_config_key_t key;
	const char *key_text;

	if (parser->source == FROM_FILE) {
		(void)snprintf(text, PLACE_TEXT_MAX, "line %u", place);
		return;
	}
	if (find_key(key_token, &key))
		key_text = cm2_config_key_spec(key)->name;
	else
		key_text = cm2_quote(&quoted_key, key_token.text,
		    key_token.length);
	(void)snprintf(text, PLACE_TEXT_MAX, "setting %u (%s)", place,
	    key_text);
}

/*
 * "line 5", "lines 3 and 4" or "lines 1, 2 and 6", and for settings
 * "setting 5 (memory-bits)" or "settings 3 (processors) and 4
 * (sequencers)": the places sorted ascending (in place) and joined.
 */
static void
format_place_list(const config_parser_t *parser, key_place_t *places,
    size_t count, char *text, size_t size)
{
	const char *plural, *singular;
	key_place_t moving;
	size_t used;

	if (count == 0)
		cm2_fatal("a configuration check failed without naming a key");

	for (size_t i = 1; i < count; i++) {
		moving = places[i];
		for (size_t j = i; j > 0 && places[j - 1].place > moving.place;
		    j--) {
			places[j] = places[j - 1];
			places[j - 1] = moving;
		}
	}

	singular = parser->source == FROM_FILE ? "line" : "setting";
	plural = parser->source == FROM_FILE ? "lines" : "settings";
	used = (size_t)snprintf(text, size, "%s",
	    count == 1 ? singular : plural);
	for (size_t i = 0; i < count && used < size; i++) {
		if (i > 0)
			used += (size_t)snprintf(text + used, size - used,
			    "%s", i + 1 == count ? " and" : ",");
		if (used >= size)
			break;
		used += (size_t)snprintf(text + used, size - used, " %u",
		    places[i].place);
		if (parser->source == FROM_SETTINGS && used < size)
			used += (size_t)snprintf(text + used, size - used,
			    " (%s)", cm2_config_key_spec(places[i].key)->name);
	}
}

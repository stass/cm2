/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the configuration parser, through both of its forms:
 * the input as a file, and the input cut at its NUL bytes into -s
 * settings for cm2_config_parse_settings(), an empty input giving none.
 *
 * Besides "no crash, no sanitizer report", every parse must end in one of
 * two well-formed outcomes:
 * - success, with a configuration that passes validation on its own, an
 *   error record left untouched, and a canonical text that parses back to
 *   the same configuration and the same text;
 * - CM2_ERR_INVALID or CM2_ERR_UNSUPPORTED, with the same status in the
 *   error record and a non-empty, terminated, printable ASCII message, so
 *   no input can put control bytes on the user's terminal.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/config.h>
#include <cm2/error.h>

#include "core/config_keys.h"
#include "fuzz.h"

static void	check_canonical_text(const cm2_config_t *config);
static void	check_outcome(cm2_status_t status, const cm2_config_t *config,
		    const cm2_error_t *error);
static bool	message_is_printable(const cm2_error_t *error);
static void	parse_as_settings(const uint8_t *data, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	cm2_config_t config;
	cm2_error_t error;
	cm2_status_t status;

	cm2_error_clear(&error);
	status = cm2_config_parse((const char *)data, size, &config, &error);
	check_outcome(status, &config, &error);

	parse_as_settings(data, size);
	return (0);
}

/*
 * The input as settings: a copy with a NUL after it, so each piece
 * between NUL bytes is a C string, and an array that points at each
 * piece. The copy and the array are this function's and freed here.
 */
static void
parse_as_settings(const uint8_t *data, size_t size)
{
	const char **settings;
	cm2_config_t config;
	cm2_error_t error;
	cm2_status_t status;
	size_t count;
	char *copy;

	copy = malloc(size + 1);
	settings = calloc(size + 1, sizeof(*settings));
	if (copy == NULL || settings == NULL) {
		free(copy);
		free(settings);
		return;
	}
	if (size > 0)
		bcopy(data, copy, size);
	copy[size] = '\0';

	count = 0;
	if (size > 0) {
		settings[count++] = copy;
		for (size_t i = 0; i < size; i++) {
			if (copy[i] == '\0')
				settings[count++] = copy + i + 1;
		}
	}

	cm2_error_clear(&error);
	status = cm2_config_parse_settings(settings, count, &config, &error);
	check_outcome(status, &config, &error);
	free(settings);
	free(copy);
}

/* One parse's outcome, which must be one of the two of the file comment. */
static void
check_outcome(cm2_status_t status, const cm2_config_t *config,
    const cm2_error_t *error)
{
	if (status == CM2_OK) {
		if (cm2_config_validate(config, NULL) != CM2_OK)
			abort();
		if (error->status != CM2_OK || error->message[0] != '\0')
			abort();
		check_canonical_text(config);
		return;
	}

	if (status != CM2_ERR_INVALID && status != CM2_ERR_UNSUPPORTED)
		abort();
	if (error->status != status)
		abort();
	if (!message_is_printable(error))
		abort();
}

/*
 * The canonical text of a parsed configuration parses back to a
 * configuration with every key's value the same, whose own text is the
 * same text.
 */
static void
check_canonical_text(const cm2_config_t *config)
{
	char text[CM2_CONFIG_TEXT_MAX], again[CM2_CONFIG_TEXT_MAX];
	cm2_config_t parsed;
	size_t length;

	if (cm2_config_format(config, text, &length, NULL) != CM2_OK)
		abort();
	if (cm2_config_parse(text, length, &parsed, NULL) != CM2_OK)
		abort();
	for (int key = 0; key < CM2_CONFIG_KEY_COUNT; key++) {
		if (cm2_config_get(config, (cm2_config_key_t)key) !=
		    cm2_config_get(&parsed, (cm2_config_key_t)key))
			abort();
	}
	if (cm2_config_format(&parsed, again, NULL, NULL) != CM2_OK)
		abort();
	if (strcmp(text, again) != 0)
		abort();
}

static bool
message_is_printable(const cm2_error_t *error)
{
	size_t length;

	length = strnlen(error->message, sizeof(error->message));
	if (length == 0 || length == sizeof(error->message))
		return (false);
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)error->message[i];

		if (byte < 0x20 || byte > 0x7e)
			return (false);
	}
	return (true);
}

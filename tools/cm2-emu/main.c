/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * cm2-emu: the emulator's program.
 *
 *	cm2-emu command [argument ...]
 *
 * runs one command, found by name in the command table below. Each
 * command lives in its own file and documents its synopsis, output and
 * exit status there; this file holds the table and the helpers the
 * commands share, among them the one way every command takes the CM-2's
 * settings: a configuration file (-c) or -s flags, never both.
 *
 * Exit status: the command's, or 1 for a missing or unknown command.
 */

#include <err.h>
#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cm2/config.h>
#include <cm2/error.h>

#include "cm2-emu.h"

/* One command: the word that selects it, its function and its synopsis. */
typedef struct command {
	const char	*name;
	int		(*run)(int argc, char *argv[]);
	const char	*synopsis;	/* the arguments after "cm2-emu" */
} command_t;

static const command_t commands[] = {
	{ "boot", boot_command, boot_synopsis },
	{ "config", config_command, config_synopsis },
	{ "replay", replay_command, replay_synopsis },
	{ "serve", serve_command, serve_synopsis },
};

static void	usage(void) CM2_NORETURN;

int
main(int argc, char *argv[])
{
	cm2_quoted_t quoted;

	if (argc < 2)
		usage();
	for (size_t i = 0; i < CM2_NITEMS(commands); i++) {
		if (strcmp(argv[1], commands[i].name) == 0)
			return (commands[i].run(argc - 1, argv + 1));
	}
	warnx("unknown command %s", cm2_quote(&quoted, argv[1],
	    strlen(argv[1])));
	usage();
}

void
warn_file(const char *path, const char *message)
{
	(void)fflush(stdout);
	(void)fputs("cm2-emu: ", stderr);
	cm2_quote_print(stderr, path, strlen(path));
	(void)fprintf(stderr, ": %s\n", message);
}

cm2_fastpath_t
parse_fastpath(const char *name, const char *synopsis)
{
	cm2_quoted_t quoted;

	for (int i = 0; i < CM2_FASTPATH_COUNT; i++) {
		if (strcmp(cm2_fastpath_info((cm2_fastpath_t)i)->name,
		    name) == 0)
			return ((cm2_fastpath_t)i);
	}
	warnx("unknown fast path %s", cm2_quote(&quoted, name, strlen(name)));
	command_usage(synopsis);
}

/*
 * The operand must be digits only: strtoull() would skip leading blanks
 * and accept a sign behind them, negating the value.
 */
uint64_t
parse_number(const char *text, uint64_t low, uint64_t high, const char *what)
{
	unsigned long long value = 0;
	cm2_quoted_t quoted;
	char *end = NULL;

	errno = 0;
	if (text[0] >= '0' && text[0] <= '9')
		value = strtoull(text, &end, 10);
	if (end == NULL || errno != 0 || *end != '\0' || value < low ||
	    value > high)
		errx(1, "%s: %s is not a number from %" PRIu64 " to %" PRIu64,
		    what, cm2_quote(&quoted, text, strlen(text)), low, high);
	return ((uint64_t)value);
}

bool
finish_output(void)
{
	if (fflush(stdout) != 0 || ferror(stdout)) {
		warnx("cannot write standard output");
		return (false);
	}
	return (true);
}

void
command_usage(const char *synopsis)
{
	(void)fprintf(stderr, "usage: cm2-emu %s\n", synopsis);
	exit(1);
}

/*
 * Room for every -s flag the command line can hold: no more than its
 * arguments.
 */
void
settings_init(machine_settings_t *settings, int argc)
{
	settings->config_path = NULL;
	settings->count = 0;
	settings->settings = calloc((size_t)argc + 1,
	    sizeof(*settings->settings));
	if (settings->settings == NULL)
		errx(1, "out of memory for the settings");
}

void
settings_add(machine_settings_t *settings, const char *setting)
{
	settings->settings[settings->count++] = setting;
}

void
settings_free(machine_settings_t *settings)
{
	free(settings->settings);
	settings->settings = NULL;
}

bool
settings_given(const machine_settings_t *settings)
{
	return (settings->config_path != NULL || settings->count != 0);
}

/*
 * One source of settings per run: giving -c and -s together is the usage
 * error, so every diagnostic points at one place.
 */
void
settings_check(const machine_settings_t *settings, const char *synopsis)
{
	if (settings->config_path != NULL && settings->count != 0) {
		warnx("-c and -s cannot be given together");
		command_usage(synopsis);
	}
}

bool
settings_load(const machine_settings_t *settings, cm2_config_t *config)
{
	cm2_error_t error;

	cm2_error_clear(&error);
	if (settings->config_path != NULL) {
		if (cm2_config_load(settings->config_path, config, &error) ==
		    CM2_OK)
			return (true);
		warn_file(settings->config_path, error.message);
		return (false);
	}
	if (cm2_config_parse_settings(settings->settings, settings->count,
	    config, &error) == CM2_OK)
		return (true);
	warnx("-s: %s", error.message);
	return (false);
}

/*
 * Every command's synopsis: "usage: cm2-emu SYNOPSIS", then
 * "       cm2-emu SYNOPSIS" for each further one.
 */
static void
usage(void)
{
	for (size_t i = 0; i < CM2_NITEMS(commands); i++)
		(void)fprintf(stderr, "%s cm2-emu %s\n", i == 0 ? "usage:" :
		    "      ", commands[i].synopsis);
	exit(1);
}

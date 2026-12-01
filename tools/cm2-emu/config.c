/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * "cm2-emu config", what a program that runs a front end needs to know of
 * the machine (design-frontend.md 7.1):
 *
 *	cm2-emu config (-c config | -s key=value ...)
 *
 * parses the configuration and prints, on standard output, ASCII lines:
 *
 *	cm2-config 2
 *	config-sha256 HASH
 *	key NAME VALUE			one per line of the canonical text
 *	felink-window BASE SIZE AMMASK
 *	quantum-ns QUANTUM
 *
 * HASH is the configuration hash; the key lines are the canonical text,
 * each line led by "key "; BASE and SIZE are the felink window of the
 * configured units in decimal and AMMASK the address modifiers they
 * answer, "0x" and 16 lowercase hexadecimal digits; QUANTUM is the
 * quantum of the cost model serve's machine uses. The window and the
 * quantum are the facts serve checks HELLO against
 * (felink_machine_facts()), computed here from the same configuration
 * and the cost model a machine built with serve's parameters uses
 * (cm2_machine_params_cost_model()), so what this prints and what serve
 * accepts cannot differ. Nothing names an instruction time: that is the
 * front-end machine's, and serve takes whatever HELLO reports. The first
 * line keeps its form in every version.
 *
 * Exit status: 0, or 1 with the parser's diagnostic and nothing on
 * standard output.
 */

#include <err.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/machine.h>
#include <cm2/sha256.h>
#include <cm2/timing.h>

#include "cm2-emu.h"
#include "felink/session.h"

const char config_synopsis[] = "config (-c config | -s key=value ...)";

/* The version of the output, in its first line. */
#define CONFIG_OUTPUT_VERSION	2

static bool	print_facts(const cm2_config_t *config);
static void	print_key_lines(const char *text);

int
config_command(int argc, char *argv[])
{
	machine_settings_t settings;
	cm2_config_t config;
	bool succeeded;
	int option;

	settings_init(&settings, argc);
	while ((option = getopt(argc, argv, "c:s:")) != -1) {
		switch (option) {
		case 'c':
			settings.config_path = optarg;
			break;
		case 's':
			settings_add(&settings, optarg);
			break;
		default:
			command_usage(config_synopsis);
		}
	}
	if (argc != optind || !settings_given(&settings))
		command_usage(config_synopsis);
	settings_check(&settings, config_synopsis);

	succeeded = settings_load(&settings, &config);
	if (succeeded)
		succeeded = print_facts(&config);
	if (!finish_output())
		succeeded = false;
	settings_free(&settings);
	return (succeeded ? 0 : 1);
}

/*
 * Compute everything before printing anything, so a failure prints
 * nothing on standard output.
 */
static bool
print_facts(const cm2_config_t *config)
{
	char text[CM2_CONFIG_TEXT_MAX], hex[CM2_SHA256_HEX_SIZE];
	cm2_machine_params_t params;
	cm2_sha256_digest_t hash;
	felink_machine_t machine;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (cm2_config_format(config, text, NULL, &error) != CM2_OK) {
		warnx("%s", error.message);
		return (false);
	}
	if (cm2_config_hash(config, cm2_fastpath_set_default(), &hash,
	    &error) != CM2_OK) {
		warnx("%s", error.message);
		return (false);
	}
	machine_serve_params(&params);
	if (felink_machine_facts(config, cm2_machine_params_cost_model(&params),
	    &machine, &error) != CM2_OK) {
		warnx("%s", error.message);
		return (false);
	}
	cm2_sha256_format_hex(&hash, hex);

	printf("cm2-config %d\n", CONFIG_OUTPUT_VERSION);
	printf("config-sha256 %s\n", hex);
	print_key_lines(text);
	printf("felink-window %" PRIu32 " %" PRIu32 " 0x%016" PRIx64 "\n",
	    machine.base, machine.size, machine.am_mask);
	printf("quantum-ns %" PRIu64 "\n", machine.quantum_ns);
	return (true);
}

/* Each line of the canonical text, led by "key ". */
static void
print_key_lines(const char *text)
{
	const char *line, *newline;

	for (line = text; *line != '\0'; line = newline + 1) {
		newline = strchr(line, '\n');
		if (newline == NULL)
			errx(1, "the canonical text has a line without its "
			    "line feed");
		printf("key %.*s\n", (int)(newline - line), line);
	}
}

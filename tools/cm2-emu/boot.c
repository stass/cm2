/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * "cm2-emu boot", the native loader (design-sequencer.md 7.4):
 *
 *	cm2-emu boot [-FI] [-D address] [-u ns]
 *	    (-c config | -s key=value ...) image
 *
 * builds the machine the configuration, a file or -s settings,
 * describes, downloads the
 * control-store image into every sequencer through FEBI unit 0's
 * registers as the host's loader does, starts the sequencers, and
 * reports what it loaded: on standard output, the store's digest and,
 * for a store the known-contents table holds, the image's name, the
 * layout and the dispatch cycle. -D rewrites address 13 to jump to the
 * dispatch cycle at address, 14 to 18, before the start. -u then runs ns
 * nanoseconds of modeled time and reports each sequencer's micro-address
 * and run state. A run that ends in a modeled stop prints the stop
 * record. -F runs with no fast paths. -I is the strict switch: an image
 * that would draw a warning is refused, and every exercised inference
 * stops the run, the boot's own among them.
 *
 * The machine's warnings, the loader's among them, go to standard error
 * after the report, one line each, "cm2-emu: warning: TEXT". Diagnostics
 * about a file name it through warn_file().
 *
 * Exit status: 0 when the image loaded, no modeled stop ended the run
 * and the output was written; 1 otherwise. A warning does not change it.
 */

#include <err.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/assets.h>
#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "cm2-emu.h"

const char boot_synopsis[] =
    "boot [-FI] [-D address] [-u ns] (-c config | -s key=value ...) image";

/* The dispatch cycles -D accepts (design-sequencer.md 6.11). */
#define DISPATCH_FIRST		14
#define DISPATCH_LAST		18

/* What "cm2-emu boot" was asked to do. */
typedef struct boot_request {
	machine_settings_t	 settings;
	const char		*image_path;
	cm2_fastpath_set_t	 fastpaths;
	uint64_t		 run_ns;	/* with run */
	uint16_t		 dispatch;	/* 0: the image's own */
	bool			 run;		/* -u given */
	bool			 strict;
} boot_request_t;

static bool	boot_machine(const boot_request_t *request,
		    const cm2_config_t *config);
static void	warn_machine(const boot_request_t *request,
		    const char *message);
static bool	run_ended(const cm2_machine_t *m);
static void	print_identity(const cm2_seq_identity_t *identity);
static bool	print_cores(cm2_machine_t *m, uint32_t cores);
static void	print_stop(const cm2_machine_t *m);
static void	print_warnings(const cm2_machine_t *m);
static const char *run_state_name(uint64_t state);
static const cm2_known_file_t *known_image(const char *sha256_hex);

/* "cm2-emu boot": parse the flags, load the configuration, boot. */
int
boot_command(int argc, char *argv[])
{
	boot_request_t request;
	cm2_config_t config;
	bool succeeded;
	int option;

	bzero(&request, sizeof(request));
	settings_init(&request.settings, argc);
	request.fastpaths = cm2_fastpath_set_default();
	while ((option = getopt(argc, argv, "D:FIc:s:u:")) != -1) {
		switch (option) {
		case 'D':
			request.dispatch = (uint16_t)parse_number(optarg,
			    DISPATCH_FIRST, DISPATCH_LAST, "-D address");
			break;
		case 'F':
			request.fastpaths = cm2_fastpath_set_none();
			break;
		case 'I':
			request.strict = true;
			break;
		case 'c':
			request.settings.config_path = optarg;
			break;
		case 's':
			settings_add(&request.settings, optarg);
			break;
		case 'u':
			request.run_ns = parse_number(optarg, 0, UINT64_MAX,
			    "-u ns");
			request.run = true;
			break;
		default:
			command_usage(boot_synopsis);
		}
	}
	argc -= optind;
	argv += optind;
	if (argc != 1 || !settings_given(&request.settings))
		command_usage(boot_synopsis);
	settings_check(&request.settings, boot_synopsis);
	request.image_path = argv[0];

	succeeded = settings_load(&request.settings, &config);
	if (succeeded)
		succeeded = boot_machine(&request, &config);
	if (!finish_output())
		succeeded = false;
	settings_free(&request.settings);
	return (succeeded ? 0 : 1);
}

/*
 * Build the machine, boot it and, with -u, run it; print the report and
 * then the warnings. Returns whether the image loaded and no modeled
 * stop ended the run.
 */
static bool
boot_machine(const boot_request_t *request, const cm2_config_t *config)
{
	cm2_boot_options_t options = {
		.image_path = request->image_path,
		.dispatch = request->dispatch,
	};
	cm2_machine_params_t params;
	cm2_seq_identity_t identity;
	cm2_machine_run_t run;
	cm2_machine_t *m;
	cm2_error_t error;
	bool succeeded = false;

	bzero(&params, sizeof(params));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		params.limits.limit[r] = CM2_BUDGET_UNLIMITED;
	params.fastpaths = request->fastpaths;
	params.strict = request->strict;
	cm2_error_clear(&error);
	if (cm2_machine_create(config, &params, &m, &error) != CM2_OK) {
		warn_machine(request, error.message);
		return (false);
	}

	if (cm2_machine_boot(m, &options, &identity, &error) != CM2_OK) {
		/* A failure of cm2's own names no file. */
		if (error.status == CM2_ERR_INTERNAL ||
		    error.status == CM2_ERR_NOMEM)
			warnx("boot: %s", error.message);
		else
			warn_file(request->image_path, error.message);
		goto out;
	}
	/*
	 * Only a strict boot can end at a stop, before its store is
	 * identified; without strict a stop fails the boot.
	 */
	if (request->strict && run_ended(m)) {
		print_stop(m);
		goto out;
	}
	print_identity(&identity);
	if (!request->run) {
		succeeded = true;
		goto out;
	}

	if (cm2_machine_run(m, request->run_ns, &run, &error) != CM2_OK) {
		warnx("-u %" PRIu64 ": %s", request->run_ns, error.message);
		goto out;
	}
	if (!print_cores(m, config->sequencers))
		goto out;
	if (run == CM2_MACHINE_STOPPED) {
		print_stop(m);
		goto out;
	}
	succeeded = true;
out:
	print_warnings(m);
	cm2_machine_destroy(m);
	return (succeeded);
}

/*
 * A machine that could not be built: its configuration's file names the
 * diagnostic when there is one.
 */
static void
warn_machine(const boot_request_t *request, const char *message)
{
	if (request->settings.config_path != NULL)
		warn_file(request->settings.config_path, message);
	else
		warnx("%s", message);
}

/* Whether the run has ended in a modeled stop or a failure. */
static bool
run_ended(const cm2_machine_t *m)
{
	cm2_machine_stop_t stop;

	return (cm2_machine_stop(m, &stop, NULL) == CM2_OK);
}

/*
 * The store: its digest, and for a known store the image it is, the
 * layout and the cycle address 13 jumps to.
 */
static void
print_identity(const cm2_seq_identity_t *identity)
{
	const cm2_known_file_t *known;
	char hex[CM2_SHA256_HEX_SIZE];

	cm2_sha256_format_hex(&identity->digest, hex);
	printf("store %s\n", hex);
	if (identity->image == NULL) {
		printf("image unknown: not in the known-contents table\n");
		return;
	}
	known = known_image(identity->image);
	printf("image %s, %s %s (sha256 %s)\n",
	    known != NULL ? known->name : "?",
	    known != NULL ? cm2_model_display_name(known->microcode.model) :
	    "?",
	    known != NULL ? known->release : "?", identity->image);
	printf("layout %s\n", cm2_layout_name(identity->layout));
	printf("dispatch %u\n", (unsigned int)identity->dispatch);
}

/* Each core's micro-address and run state; false if one cannot be read. */
static bool
print_cores(cm2_machine_t *m, uint32_t cores)
{
	uint64_t address, state;
	cm2_error_t error;

	for (uint32_t x = 0; x < cores; x++) {
		cm2_error_clear(&error);
		if (cm2_machine_seq_read(m, x, "micro-address", 0, &address,
		    &error) != CM2_OK ||
		    cm2_machine_seq_read(m, x, "run-state", 0, &state,
		    &error) != CM2_OK) {
			warnx("sequencer %u: %s", (unsigned int)x,
			    error.message);
			return (false);
		}
		printf("sequencer %u micro-address 0x%05" PRIx64 " %s\n",
		    (unsigned int)x, address, run_state_name(state));
	}
	return (true);
}

/* The stop record: its code, where and when, and its explanation. */
static void
print_stop(const cm2_machine_t *m)
{
	cm2_machine_stop_t stop;
	cm2_error_t error;

	if (cm2_machine_stop(m, &stop, &error) != CM2_OK) {
		warnx("%s", error.message);
		return;
	}
	printf("stop 0x%08" PRIx32 " at cycle %" PRIu64 ", %" PRIu64 " ns: "
	    "%s\n", cm2_machine_stop_code(&stop), stop.cycle, stop.time_ns,
	    stop.explanation.message);
}

/*
 * The warning log, kept entries then the count of the rest, on standard
 * error after everything the report printed.
 */
static void
print_warnings(const cm2_machine_t *m)
{
	cm2_machine_warning_t warning;
	uint64_t count = cm2_machine_warning_count(m);
	uint64_t kept = 0;

	(void)fflush(stdout);
	for (uint64_t i = 0; i < count; i++) {
		if (cm2_machine_warning(m, i, &warning, NULL) != CM2_OK)
			break;
		(void)fprintf(stderr, "cm2-emu: warning: %s\n", warning.text);
		kept++;
	}
	if (kept < count)
		(void)fprintf(stderr, "cm2-emu: warning: %" PRIu64 " more "
		    "warnings not kept\n", count - kept);
}

static const char *
run_state_name(uint64_t state)
{
	switch (state) {
	case CM2_SEQ_RUN_RESET:
		return ("reset");
	case CM2_SEQ_RUN_HALTED:
		return ("halted");
	case CM2_SEQ_RUN_RUNNING:
		return ("running");
	case CM2_SEQ_RUN_HELD:
		return ("held");
	default:
		return ("unknown");
	}
}

/* The asset table's control-store image with this SHA-256, or NULL. */
static const cm2_known_file_t *
known_image(const char *sha256_hex)
{
	for (size_t i = 0; i < cm2_known_file_count(); i++) {
		const cm2_known_file_t *known = cm2_known_file_at(i);

		if (known->kind == CM2_ASSET_CONTROL_STORE_IMAGE &&
		    strcmp(known->sha256_hex, sha256_hex) == 0)
			return (known);
	}
	return (NULL);
}

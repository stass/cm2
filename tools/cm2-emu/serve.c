/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * "cm2-emu serve", the FEBI served over felink (design-frontend.md 7.1):
 *
 *	cm2-emu serve [-FIR] -E bus-timeout [-G picture]
 *	    [-M resource=limit] [-P fd] [-U interval]
 *	    [-c config | -s key=value ...] [-n fastpath] [-o recording]
 *	    [-y symbols]
 *
 * builds the machine the configuration describes, with the empty-log
 * FEBI EEPROM, and serves its FEBI to the felink peer on descriptor 3,
 * with the control channel to the program that started it on descriptor
 * 4. Both must be open stream sockets. It reads nothing on standard
 * input, writes nothing on standard output, spawns nothing and knows
 * nothing about the program at either end; its diagnostics go to
 * standard error.
 *
 *	-E ns		the bus timer period the front end must report in
 *			HELLO, 1 to 1,000,000,000 ns
 *	-F		no fast paths
 *	-G file		when the run ends, write the framebuffer's picture to
 *			file as a binary PPM; the machine must have a
 *			framebuffer, and file must not exist when serve
 *			starts
 *	-I		the strict switch
 *	-M r=limit	the budget's limit of resource r (host-memory,
 *			microcycles or trace-bytes), in decimal; may repeat;
 *			a resource no -M names has no limit
 *	-P fd		write the lights to the front panel's channel, the
 *			open stream socket on descriptor fd, 5 or above
 *	-R		pace modeled time to host time
 *	-U s		report the front end's clock each time it passes a
 *			multiple of s seconds of virtual time, 1 to 86,400
 *	-c, -s		the CM-2's settings: a configuration file, or one
 *			-s flag per key; never both
 *	-n name		disable one fast path; may repeat
 *	-o file		write the recording to file, which must not exist
 *			when serve starts or when the session begins
 *	-y symbols	the symbol file the front panel names routines from,
 *			only with -P: read and checked before "ready", and
 *			refused under -I when unknown or of another model
 *
 * The run, in order: the control channel's version line; the symbol
 * file and the front panel, with -P; the machine, its recording and the
 * "ready" report; the session (felink/session.h), which writes the time
 * reports and "ended"; the panel's last flush and -G's picture; then
 * each kept entry of the machine's warning log as a "warning" report and
 * "end" last, after which the channel is closed. A failure before
 * "ready" is explained on standard error alone. serve catches no signal:
 * every orderly end comes through the control channel.
 *
 * Exit status: 0 when the run ended with the front end's exit (EXIT) and
 * -G's picture, if asked for, was written; 1 otherwise, also when the
 * machine could not start.
 */

#include <sys/types.h>
#include <sys/stat.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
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
#include <cm2/fastpath.h>
#include <cm2/machine.h>
#include <cm2/sha256.h>

#include "cm2-emu.h"
#include "core/machine_impl.h"
#include "felink/control.h"
#include "felink/session.h"
#include "frontend/frontend.h"
#include "platform/socket.h"

const char serve_synopsis[] =
    "serve [-FIR] -E bus-timeout [-G picture] [-M resource=limit] [-P fd]\n"
    "        [-U interval] [-c config | -s key=value ...] [-n fastpath]\n"
    "        [-o recording] [-y symbols]";

/* The descriptors serve inherits. */
#define FELINK_FD		3
#define CONTROL_FD		4

#define BUS_TIMEOUT_MAX_NS	UINT64_C(1000000000)
#define REPORT_INTERVAL_MAX_S	UINT64_C(86400)
#define NS_PER_S		UINT64_C(1000000000)

/*
 * The recording's files. serve writes the recording under a name of its
 * own beside the -o path, created exclusively, and gives it the -o name,
 * which must not exist, when the session begins: so a session that never
 * begins leaves nothing at the -o path, and serve only ever removes the
 * name it made. A file at the -o path when the session begins is another
 * program's; the recording then keeps serve's name.
 */
typedef struct recording_files {
	const char	*path;		/* -o */
	char		*own_path;	/* serve's name, until it is given up */
	int		 fd;
} recording_files_t;

/* What the session's callbacks reach: the machine and its recording. */
typedef struct serve_run {
	cm2_machine_t		*m;
	recording_files_t	 recording;
} serve_run_t;

/* What "cm2-emu serve" was asked to do. */
typedef struct serve_request {
	machine_settings_t	 settings;
	cm2_machine_params_t	 params;
	const char		*recording_path;	/* -o, or NULL */
	const char		*picture_path;		/* -G, or NULL */
	uint64_t		 bus_timeout_ns;	/* -E */
	uint64_t		 report_interval_ns;	/* -U, or 0 */
	int			 panel_fd;		/* -P, or -1 */
	const char		*symbols_path;		/* -y, or NULL */
	bool			 paced;			/* -R */
} serve_request_t;

static void	adopt_descriptors(int panel_fd);
static bool	same_file(const struct stat *a, const struct stat *b);
static bool	check_recording_path(const char *path);
static bool	create_recording(recording_files_t *recording,
		    const char *path);
static void	name_recording(void *context);
static void	remove_unbegun_recording(recording_files_t *recording);
static void	parse_limit(serve_request_t *request, const char *text);
static void	report_warnings(felink_control_t *control,
		    const cm2_machine_t *m);
static bool	serve_machine(const serve_request_t *request,
		    const cm2_config_t *config, felink_control_t *control,
		    emu_panel_t *panel);
static bool	store_digests(void *context,
		    felink_store_digests_t *digests);

int
serve_command(int argc, char *argv[])
{
	emu_panel_options_t panel_options;
	felink_control_t control;
	serve_request_t request;
	cm2_config_t config;
	emu_panel_t panel;
	bool bus_timeout_given, exited;
	int option;

	bzero(&request, sizeof(request));
	request.panel_fd = -1;
	settings_init(&request.settings, argc);
	machine_serve_params(&request.params);
	bus_timeout_given = false;
	while ((option = getopt(argc, argv, "E:FG:IM:P:RU:c:n:o:s:y:")) != -1) {
		switch (option) {
		case 'E':
			request.bus_timeout_ns = parse_number(optarg, 1,
			    BUS_TIMEOUT_MAX_NS, "-E bus-timeout");
			bus_timeout_given = true;
			break;
		case 'F':
			request.params.fastpaths = cm2_fastpath_set_none();
			break;
		case 'G':
			request.picture_path = parse_picture_path(optarg,
			    serve_synopsis);
			break;
		case 'I':
			request.params.strict = true;
			break;
		case 'M':
			parse_limit(&request, optarg);
			break;
		case 'P':
			request.panel_fd = parse_panel_fd(optarg);
			break;
		case 'R':
			request.paced = true;
			break;
		case 'U':
			request.report_interval_ns = parse_number(optarg, 1,
			    REPORT_INTERVAL_MAX_S, "-U interval") * NS_PER_S;
			break;
		case 'c':
			request.settings.config_path = optarg;
			break;
		case 'n':
			request.params.fastpaths = cm2_fastpath_set_without(
			    request.params.fastpaths, parse_fastpath(optarg,
			    serve_synopsis));
			break;
		case 'o':
			if (optarg[0] == '\0') {
				warnx("-o: the recording's path is empty");
				command_usage(serve_synopsis);
			}
			request.recording_path = optarg;
			break;
		case 's':
			settings_add(&request.settings, optarg);
			break;
		case 'y':
			request.symbols_path = optarg;
			break;
		default:
			command_usage(serve_synopsis);
		}
	}
	if (argc != optind || !bus_timeout_given ||
	    !settings_given(&request.settings))
		command_usage(serve_synopsis);
	if (request.symbols_path != NULL && request.panel_fd < 0) {
		warnx("-y needs -P: the symbol file names routines on the "
		    "front panel");
		command_usage(serve_synopsis);
	}
	settings_check(&request.settings, serve_synopsis);

	adopt_descriptors(request.panel_fd);
	felink_control_open(&control, CONTROL_FD);
	(void)felink_control_report_version(&control);

	panel_options = (emu_panel_options_t){ .fd = request.panel_fd,
	    .paced = request.paced, .symbols_path = request.symbols_path,
	    .strict = request.params.strict,
	    .picture_path = request.picture_path };
	exited = false;
	if (settings_load(&request.settings, &config) &&
	    emu_panel_open(&panel, &panel_options, &config))
		exited = serve_machine(&request, &config, &control, &panel);
	(void)close(CONTROL_FD);
	(void)close(FELINK_FD);
	settings_free(&request.settings);
	return (exited ? 0 : 1);
}

void
machine_serve_params(cm2_machine_params_t *params)
{
	bzero(params, sizeof(*params));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		params->limits.limit[r] = CM2_BUDGET_UNLIMITED;
	params->fastpaths = cm2_fastpath_set_default();
}

/*
 * Descriptors 3 and 4 must be open stream sockets, and two of them,
 * before anything is written to either; each then raises no SIGPIPE when
 * its peer goes. felink is made non-blocking, as the session needs; the
 * control channel's reports go out whole either way. -P's descriptor,
 * if given, must be neither of them under another number: the panel
 * would shut it down for reading and write frames into it. The panel
 * checks the rest of it when it opens.
 */
static void
adopt_descriptors(int panel_fd)
{
	struct stat felink_stat, control_stat, panel_stat;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (cm2_socket_adopt(FELINK_FD, &error) != CM2_OK)
		errx(1, "felink: %s", error.message);
	if (cm2_socket_adopt(CONTROL_FD, &error) != CM2_OK)
		errx(1, "control channel: %s", error.message);
	if (fstat(FELINK_FD, &felink_stat) != 0 ||
	    fstat(CONTROL_FD, &control_stat) != 0)
		err(1, "descriptors 3 and 4");
	if (same_file(&felink_stat, &control_stat))
		errx(1, "descriptors 3 and 4 are the same socket");
	if (panel_fd >= 0 && fstat(panel_fd, &panel_stat) == 0 &&
	    (same_file(&panel_stat, &felink_stat) ||
	    same_file(&panel_stat, &control_stat)))
		errx(1, "-P %d is the same socket as descriptor 3 or 4",
		    panel_fd);
	if (cm2_socket_nonblocking(FELINK_FD, &error) != CM2_OK)
		errx(1, "felink: %s", error.message);
}

static bool
same_file(const struct stat *a, const struct stat *b)
{
	return (a->st_dev == b->st_dev && a->st_ino == b->st_ino);
}

/*
 * Build the machine and its recording, report "ready", serve the session
 * with the panel's observer, close the panel, which writes -G's picture,
 * and report the end. Returns whether the run ended with EXIT and the
 * picture, if asked for, was written.
 */
static bool
serve_machine(const serve_request_t *request, const cm2_config_t *config,
    felink_control_t *control, emu_panel_t *panel)
{
	cm2_sha256_digest_t config_hash;
	cm2_machine_identity_t identity;
	const fe_end_info_t *end;
	felink_outcome_t outcome;
	fe_record_ident_t ident;
	felink_launch_t launch;
	serve_run_t run;
	cm2_machine_t *m;
	fe_funnel_t *funnel;
	cm2_error_t error;
	cm2_status_t status;
	bool exited, pictured;

	cm2_error_clear(&error);
	if (machine_create_unbegun(config, &request->params, &m, &funnel,
	    &error) != CM2_OK) {
		warnx("the machine cannot be built: %s", error.message);
		(void)emu_panel_close(panel, false);
		return (false);
	}
	machine_record_ident(m, &ident);
	cm2_machine_identity(m, &identity);

	bzero(&launch, sizeof(launch));
	if (felink_machine_facts(config, identity.cost_model, &launch.machine,
	    &error) != CM2_OK) {
		warnx("%s", error.message);
		(void)emu_panel_close(panel, false);
		cm2_machine_destroy(m);
		return (false);
	}
	bzero(&run, sizeof(run));
	run.m = m;
	run.recording.fd = -1;
	if (request->recording_path != NULL) {
		if (!check_recording_path(request->recording_path) ||
		    !create_recording(&run.recording,
		    request->recording_path)) {
			(void)emu_panel_close(panel, false);
			cm2_machine_destroy(m);
			return (false);
		}
		launch.record_ident = &ident;
		launch.began = name_recording;
	}
	launch.record_fd = run.recording.fd;
	launch.control = control;
	launch.diagnostics = stderr;
	launch.store_digests = store_digests;
	launch.context = &run;
	launch.bus_timeout_ns = request->bus_timeout_ns;
	launch.report_interval_ns = request->report_interval_ns;
	launch.posting = cm2_fastpath_enabled(request->params.fastpaths,
	    CM2_FASTPATH_FE_POSTING);
	launch.observer = emu_panel_observer(panel);
	launch.observed = m;

	bcopy(ident.config_sha256, config_hash.bytes,
	    sizeof(config_hash.bytes));
	(void)felink_control_report_ready(control, &config_hash);

	status = felink_serve(FELINK_FD, funnel, &launch, &outcome, &error);
	/* A session refused at its launch read nothing: no route started. */
	pictured = emu_panel_close(panel, status == CM2_OK);
	if (!outcome.accepted)
		remove_unbegun_recording(&run.recording);
	free(run.recording.own_path);
	if (status != CM2_OK) {
		warnx("felink: %s", error.message);
		cm2_machine_destroy(m);
		return (false);
	}

	end = fe_ended(funnel);
	exited = outcome.accepted && end != NULL && end->why == FE_END_EXIT;
	if (!exited)
		warnx("%s: %s", outcome.end.reason, outcome.end.text);
	if (end != NULL && end->recording.status != CM2_OK)
		warnx("the recording is incomplete: %s",
		    end->recording.message);
	report_warnings(control, m);
	(void)felink_control_report_end(control, outcome.have_final,
	    outcome.final_ns, outcome.clock_clean);
	cm2_machine_destroy(m);
	return (exited && pictured);
}

/*
 * The -o path must not exist when serve starts, as it must not when the
 * session begins (name_recording()), so that a name already taken is
 * refused before "ready".
 */
static bool
check_recording_path(const char *path)
{
	struct stat existing;

	if (lstat(path, &existing) == 0) {
		warn_file(path, strerror(EEXIST));
		return (false);
	}
	if (errno != ENOENT) {
		warn_file(path, strerror(errno));
		return (false);
	}
	return (true);
}

/*
 * The recording's own file: "PATH.XXXXXX" beside the -o path, which
 * mkstemp(3) creates exclusively, with mode 0600, so it is new and
 * serve's. serve spawns nothing, so the descriptor needs no
 * close-on-exec.
 */
static bool
create_recording(recording_files_t *recording, const char *path)
{
	size_t own_size;

	recording->path = path;
	own_size = strlen(path) + sizeof(".XXXXXX");
	recording->own_path = malloc(own_size);
	if (recording->own_path == NULL) {
		warn_file(path, strerror(errno));
		return (false);
	}
	(void)snprintf(recording->own_path, own_size, "%s.XXXXXX", path);
	recording->fd = mkstemp(recording->own_path);
	if (recording->fd < 0) {
		warn_file(recording->own_path, strerror(errno));
		free(recording->own_path);
		recording->own_path = NULL;
		return (false);
	}
	return (true);
}

/*
 * The session has begun, so the recording holds a stream: give it the
 * -o name with linkat(2), which takes no name that is already taken and,
 * with no flag, never follows a link at serve's own name on any host,
 * and then give up serve's own name. A name taken since "ready" is
 * another program's file, which stays; and on a file system without hard
 * links the link fails too. The recording then keeps serve's name, which
 * standard error gives whole.
 */
static void
name_recording(void *context)
{
	recording_files_t *recording = &((serve_run_t *)context)->recording;
	int error;

	if (linkat(AT_FDCWD, recording->own_path, AT_FDCWD, recording->path,
	    0) != 0) {
		error = errno;
		(void)fflush(stdout);
		(void)fputs("cm2-emu: ", stderr);
		cm2_quote_print(stderr, recording->path,
		    strlen(recording->path));
		(void)fprintf(stderr, ": %s; the recording keeps the name ",
		    strerror(error));
		cm2_quote_print(stderr, recording->own_path,
		    strlen(recording->own_path));
		(void)fputc('\n', stderr);
		return;
	}
	if (unlink(recording->own_path) != 0)
		warn_file(recording->own_path, strerror(errno));
	free(recording->own_path);
	recording->own_path = NULL;
}

/*
 * A session that never began recorded no stream, so the file serve made
 * holds nothing: remove it, by the name serve made, which no other
 * program's file has.
 */
static void
remove_unbegun_recording(recording_files_t *recording)
{
	if (recording->own_path == NULL)
		return;
	if (unlink(recording->own_path) != 0)
		warn_file(recording->own_path, strerror(errno));
}

/*
 * The warning log's kept entries, one report each, at most
 * CM2_MACHINE_WARNINGS_MAX; then, when the log counted more than it
 * kept, one more report that says how many it did not keep.
 */
static void
report_warnings(felink_control_t *control, const cm2_machine_t *m)
{
	char not_kept[CM2_MACHINE_WARNING_TEXT];
	cm2_machine_warning_t warning;
	uint64_t count = cm2_machine_warning_count(m);
	uint64_t kept = 0;

	for (uint64_t i = 0; i < count; i++) {
		if (cm2_machine_warning(m, i, &warning, NULL) != CM2_OK)
			break;
		(void)felink_control_report_warning(control, warning.text);
		kept++;
	}
	if (kept < count) {
		(void)snprintf(not_kept, sizeof(not_kept), "%" PRIu64 " more "
		    "warnings not kept", count - kept);
		(void)felink_control_report_warning(control, not_kept);
	}
}

/*
 * The control stores' digests for "ended": one per sequencer, in
 * sequencer order, each core's store hashed on its own, since nothing
 * makes the stores of a machine agree.
 */
static bool
store_digests(void *context, felink_store_digests_t *digests)
{
	cm2_machine_t *m = ((serve_run_t *)context)->m;
	uint32_t sequencers = machine_config(m)->sequencers;
	cm2_seq_identity_t identity;
	cm2_error_t error;

	/* Keeps the writes below inside digests->digest[]. */
	if (sequencers < 1 || sequencers > FELINK_STORE_DIGESTS_MAX)
		errx(1, "serve: internal error: a machine of %u sequencers",
		    sequencers);
	digests->count = sequencers;
	for (uint32_t core = 0; core < sequencers; core++) {
		cm2_error_clear(&error);
		if (cm2_machine_store_identity(m, core, &identity,
		    &error) != CM2_OK) {
			warnx("STORE: sequencer %u: %s", core, error.message);
			return (false);
		}
		digests->digest[core] = identity.digest;
	}
	return (true);
}

/* "-M resource=limit": a resource's key and a decimal limit. */
static void
parse_limit(serve_request_t *request, const char *text)
{
	const char *equals = strchr(text, '=');
	cm2_quoted_t quoted;

	if (equals != NULL) {
		for (int r = 0; r < CM2_RESOURCE_COUNT; r++) {
			const char *key = cm2_resource_key((cm2_resource_t)r);

			if (strlen(key) != (size_t)(equals - text) ||
			    memcmp(key, text, strlen(key)) != 0)
				continue;
			request->params.limits.limit[r] = parse_number(
			    equals + 1, 0, UINT64_MAX, "-M limit");
			return;
		}
	}
	warnx("-M: %s is not resource=limit with a resource of host-memory, "
	    "microcycles or trace-bytes", cm2_quote(&quoted, text,
	    strlen(text)));
	command_usage(serve_synopsis);
}

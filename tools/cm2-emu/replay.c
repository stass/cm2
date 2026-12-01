/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * "cm2-emu replay", a recording fed back through the funnel
 * (design-frontend.md 5.3, 7.1):
 *
 *	cm2-emu replay [-FR] [-G picture] [-P fd]
 *	    [-c config | -s key=value ...] [-n fastpath] [-y symbols]
 *	    recording [snapshot]
 *
 * checks the recording's header, builds the machine from the
 * configuration the header carries, with the empty-log FEBI EEPROM,
 * starts the stream from the header's, feeds every record through the
 * funnel, pause requests included, and compares every reply field and
 * the END record. A configuration given with -c or -s is a cross-check:
 * it must be the one the recording carries, or replay refuses before it
 * builds anything, naming both hashes. A header that names a cost model
 * version this build lacks, or 0, is refused and nothing is replayed;
 * one with another initial EEPROM is refused before the first access.
 * -F and -n turn the machine's fast paths off; fe-posting changes
 * nothing here, since the recorded stream says whether it posts. They
 * are the only settings replay takes that the header does not hold, and
 * they can make replay refuse a recording but never diverge from it:
 * host memory is charged when the machine is built and differs by
 * engine, so a tight host-memory limit can refuse a build under -F, and
 * otherwise a replay with fewer fast paths is a direct differential
 * check.
 *
 * A binary trace, a recording whose header names a starting snapshot,
 * replays from that machine snapshot, given as the second operand. The
 * machine is restored from it first, on the route the header names; a
 * snapshot that carries another configuration than the header is
 * refused before anything is built, and one of another initial EEPROM
 * by the build. The restore hashes exactly the bytes it parses, so the
 * replay then checks the digest of what was restored against the
 * header's, and the restored stream against the header's, before it
 * begins the stream: one pass over the file, and no gap between the
 * check and the use. A recording that names a snapshot is refused
 * without the operand, one that starts at power-up with it, and one of
 * the user-mode route, which has no snapshots, whenever its header
 * names one, before anything is built.
 *
 * -P fd writes the lights to the front panel's channel, the open stream
 * socket on descriptor fd, 5 or above, opened from the header's
 * configuration before the machine is built; -R paces modeled time to host
 * time, so the replay takes as long as the session it recorded; -y,
 * only with -P, gives the panel the symbol file it names routines from,
 * read and checked before the first record. -G picture writes the
 * framebuffer's picture at the replay's end to the file picture, as a
 * binary PPM; the header's configuration must have a framebuffer, and
 * the file must not exist when replay starts. None of them changes what
 * is compared.
 *
 * Nothing is printed when every reply matched and END was reproduced;
 * otherwise standard error names the first divergence (record, field,
 * recorded and replayed values), the truncation, or what is wrong with
 * the recording or the snapshot.
 *
 * Exit status: 0 when the replay matched and -G's picture, if asked for,
 * was written; 1 otherwise.
 */

#include <sys/types.h>
#include <sys/stat.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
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
#include "frontend/frontend.h"
#include "frontend/recording.h"

const char replay_synopsis[] =
    "replay [-FR] [-G picture] [-P fd] [-c config | -s key=value ...]\n"
    "        [-n fastpath] [-y symbols] recording [snapshot]";

/* What "cm2-emu replay" was asked to do. */
typedef struct replay_request {
	machine_settings_t	 settings;
	const char		*snapshot_path;	/* or NULL */
	const char		*picture_path;	/* -G, or NULL */
	cm2_fastpath_set_t	 fastpaths;
	int			 panel_fd;	/* -P, or -1 */
	const char		*symbols_path;	/* -y, or NULL */
	bool			 paced;		/* -R */
} replay_request_t;

static bool	build_machine(const fe_record_header_t *header,
		    const cm2_config_t *config, cm2_fastpath_set_t fastpaths,
		    cm2_machine_t **machinep);
static bool	check_given_settings(const machine_settings_t *settings,
		    const fe_record_header_t *header);
static bool	check_snapshot_configuration(const char *snapshot_path,
		    const cm2_config_t *carried,
		    const fe_record_header_t *header);
static bool	check_snapshot_operand(const char *path,
		    const fe_record_header_t *header,
		    const char *snapshot_path);
static int	open_regular_file(const char *path);
static bool	read_file_start(int fd, uint8_t *bytes, size_t length,
		    size_t *got);
static bool	read_header(int fd, const char *path,
		    fe_record_header_t *header, cm2_config_t *config);
static bool	replay_file(const char *path,
		    const replay_request_t *request);
static bool	replay_machine(int fd, const char *path,
		    const fe_record_header_t *header,
		    const cm2_config_t *config,
		    const replay_request_t *request, emu_panel_t *panel);
static bool	restore_machine(const char *snapshot_path,
		    const fe_record_header_t *header,
		    cm2_fastpath_set_t fastpaths, cm2_machine_t **machinep);

int
replay_command(int argc, char *argv[])
{
	replay_request_t request;
	bool matched;
	int option;

	settings_init(&request.settings, argc);
	request.fastpaths = cm2_fastpath_set_default();
	request.picture_path = NULL;
	request.panel_fd = -1;
	request.paced = false;
	request.symbols_path = NULL;
	while ((option = getopt(argc, argv, "FG:P:Rc:n:s:y:")) != -1) {
		switch (option) {
		case 'F':
			request.fastpaths = cm2_fastpath_set_none();
			break;
		case 'G':
			request.picture_path = parse_picture_path(optarg,
			    replay_synopsis);
			break;
		case 'P':
			request.panel_fd = parse_panel_fd(optarg);
			break;
		case 'R':
			request.paced = true;
			break;
		case 'c':
			request.settings.config_path = optarg;
			break;
		case 'n':
			request.fastpaths = cm2_fastpath_set_without(
			    request.fastpaths, parse_fastpath(optarg,
			    replay_synopsis));
			break;
		case 's':
			settings_add(&request.settings, optarg);
			break;
		case 'y':
			request.symbols_path = optarg;
			break;
		default:
			command_usage(replay_synopsis);
		}
	}
	argc -= optind;
	argv += optind;
	if (argc != 1 && argc != 2)
		command_usage(replay_synopsis);
	if (request.symbols_path != NULL && request.panel_fd < 0) {
		warnx("-y needs -P: the symbol file names routines on the "
		    "front panel");
		command_usage(replay_synopsis);
	}
	request.snapshot_path = argc == 2 ? argv[1] : NULL;
	settings_check(&request.settings, replay_synopsis);

	matched = replay_file(argv[0], &request);
	settings_free(&request.settings);
	return (matched ? 0 : 1);
}

/*
 * Open the recording, take the configuration its header carries, check
 * any given settings and the snapshot operand against it, open the panel
 * from it, then replay; each stage explains its own failure. Returns
 * whether the replay matched.
 */
static bool
replay_file(const char *path, const replay_request_t *request)
{
	emu_panel_options_t panel_options;
	fe_record_header_t header;
	cm2_config_t config;
	emu_panel_t panel;
	bool matched;
	int fd;

	fd = open_regular_file(path);
	if (fd < 0)
		return (false);

	matched = false;
	if (!read_header(fd, path, &header, &config))
		goto out;
	if (!check_given_settings(&request->settings, &header))
		goto out;
	if (!check_snapshot_operand(path, &header, request->snapshot_path))
		goto out;
	panel_options = (emu_panel_options_t){ .fd = request->panel_fd,
	    .paced = request->paced, .symbols_path = request->symbols_path,
	    .picture_path = request->picture_path };
	if (!emu_panel_open(&panel, &panel_options, &config))
		goto out;
	matched = replay_machine(fd, path, &header, &config, request, &panel);
out:
	(void)close(fd);
	return (matched);
}

/*
 * A recording or a snapshot opens only as a regular file: a FIFO or a
 * device could block or never end. The open does not wait (O_NONBLOCK),
 * so a FIFO without a writer, or a link to one, is refused here rather
 * than holding replay inside open(2); the flag is cleared once the file
 * is known to be regular, though it changes nothing for a regular file's
 * reads.
 */
static int
open_regular_file(const char *path)
{
	struct stat status;
	int fd, flags;

	fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		warn_file(path, strerror(errno));
		return (-1);
	}
	if (fstat(fd, &status) != 0) {
		warn_file(path, strerror(errno));
		(void)close(fd);
		return (-1);
	}
	if (!S_ISREG(status.st_mode)) {
		warn_file(path, "not a regular file");
		(void)close(fd);
		return (-1);
	}
	flags = fcntl(fd, F_GETFL);
	if (flags < 0 || fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) < 0) {
		warn_file(path, strerror(errno));
		(void)close(fd);
		return (-1);
	}
	return (fd);
}

/*
 * Read the header without moving the file's offset, which fe_replay()
 * then reads from the start, and take the configuration it carries. The
 * prefix is checked before the length, so that a recording of another
 * format version is refused by its version even when it is short. The
 * decoder checks the text, which must parse, render back to the same
 * bytes and hash to the header's configuration hash, and gives the
 * configuration it parsed.
 */
static bool
read_header(int fd, const char *path, fe_record_header_t *header,
    cm2_config_t *config)
{
	uint8_t bytes[FE_RECORD_HEADER_BYTES];
	cm2_error_t error;
	size_t got;

	if (!read_file_start(fd, bytes, sizeof(bytes), &got)) {
		warn_file(path, strerror(errno));
		return (false);
	}
	cm2_error_clear(&error);
	if (got >= FE_RECORD_PREFIX_BYTES &&
	    fe_record_prefix_check(bytes, &error) != CM2_OK) {
		warn_file(path, error.message);
		return (false);
	}
	if (got < sizeof(bytes)) {
		warn_file(path, "the recording ends inside its header");
		return (false);
	}

	if (fe_record_header_decode(bytes, header, config, &error) != CM2_OK) {
		warn_file(path, error.message);
		return (false);
	}
	return (true);
}

/*
 * Read the file's first length bytes into bytes without moving its
 * offset, setting *got to the count, which is less than length only at
 * the end of the file: a read that transfers fewer bytes than asked is
 * followed by another from where it stopped, and one interrupted before
 * it transferred any is retried; no read asks for more than the bytes
 * still missing. False, with errno set, when a read fails.
 */
static bool
read_file_start(int fd, uint8_t *bytes, size_t length, size_t *got)
{
	ssize_t transferred;

	*got = 0;
	while (*got < length) {
		transferred = pread(fd, bytes + *got, length - *got,
		    (off_t)*got);
		if (transferred < 0 && errno == EINTR)
			continue;
		if (transferred < 0)
			return (false);
		if (transferred == 0)
			break;
		*got += (size_t)transferred;
	}
	return (true);
}

/*
 * Settings given to replay must name the configuration the recording
 * carries: the same hash, whatever their form.
 */
static bool
check_given_settings(const machine_settings_t *settings,
    const fe_record_header_t *header)
{
	char recorded[CM2_SHA256_HEX_SIZE], given[CM2_SHA256_HEX_SIZE];
	cm2_sha256_digest_t given_hash, recorded_hash;
	cm2_config_t config;
	cm2_error_t error;

	if (!settings_given(settings))
		return (true);
	if (!settings_load(settings, &config))
		return (false);
	cm2_error_clear(&error);
	if (cm2_config_hash(&config, cm2_fastpath_set_default(), &given_hash,
	    &error) != CM2_OK) {
		warnx("%s", error.message);
		return (false);
	}
	bcopy(header->ident.config_sha256, recorded_hash.bytes,
	    sizeof(recorded_hash.bytes));
	if (bcmp(given_hash.bytes, recorded_hash.bytes,
	    sizeof(given_hash.bytes)) == 0)
		return (true);
	cm2_sha256_format_hex(&recorded_hash, recorded);
	cm2_sha256_format_hex(&given_hash, given);
	warnx("the recording was made with configuration hash %s, but the "
	    "given configuration's is %s", recorded, given);
	return (false);
}

/*
 * The snapshot operand must agree with the recording's starting point:
 * a recording that starts from a snapshot needs it, and one that starts
 * at power-up takes none; a recording of a route that has no snapshots,
 * the user-mode route, takes none whatever its header names. fe_replay()
 * refuses a disagreement too, as it refuses every starting point but the
 * funnel's; checking here names the operand and spares the restore of a
 * snapshot the replay would refuse.
 */
static bool
check_snapshot_operand(const char *path, const fe_record_header_t *header,
    const char *snapshot_path)
{
	char message[CM2_ERROR_MESSAGE_MAX + 128], hex[CM2_SHA256_HEX_SIZE];
	cm2_sha256_digest_t start;
	cm2_error_t error;

	if (fe_record_header_from_power_up(header)) {
		if (snapshot_path == NULL)
			return (true);
		warn_file(path, "the recording starts at power-up and takes no "
		    "snapshot");
		return (false);
	}

	bcopy(header->start_snapshot, start.bytes, sizeof(start.bytes));
	cm2_sha256_format_hex(&start, hex);
	cm2_error_clear(&error);
	if (machine_check_snapshot_route(header->stream.route, &error) !=
	    CM2_OK) {
		(void)snprintf(message, sizeof(message), "%s, so its "
		    "recordings take no snapshot, but the header names "
		    "snapshot %s", error.message, hex);
		warn_file(path, message);
		return (false);
	}
	if (snapshot_path != NULL)
		return (true);
	(void)snprintf(message, sizeof(message), "the recording starts from "
	    "snapshot %s, which must be given as the second operand", hex);
	warn_file(path, message);
	return (false);
}

/*
 * Get the machine the replay runs, from power-up or restored from the
 * snapshot operand, then replay into its funnel with the panel's
 * observer. The machine's identity, which the replay checks the header
 * against, is read from the machine itself, so a restored machine is
 * checked by the cost model and strict switch its snapshot gave it. The
 * panel is closed before the verdict is printed.
 */
static bool
replay_machine(int fd, const char *path, const fe_record_header_t *header,
    const cm2_config_t *config, const replay_request_t *request,
    emu_panel_t *panel)
{
	fe_replay_options_t options;
	fe_divergence_t divergence;
	fe_record_ident_t ident;
	cm2_machine_t *m;
	cm2_status_t status;
	bool built, pictured;

	if (request->snapshot_path != NULL)
		built = restore_machine(request->snapshot_path, header,
		    request->fastpaths, &m);
	else
		built = build_machine(header, config, request->fastpaths, &m);
	if (!built) {
		(void)emu_panel_close(panel, false);
		return (false);
	}

	machine_record_ident(m, &ident);
	bzero(&options, sizeof(options));
	bcopy(ident.config_sha256, options.config_sha256,
	    sizeof(options.config_sha256));
	bcopy(ident.febi_eeprom_sha256, options.febi_eeprom_sha256,
	    sizeof(options.febi_eeprom_sha256));
	options.cost_model_version = ident.cost_model_version;
	options.run = ident.run;
	options.observer = emu_panel_observer(panel);
	options.observed = m;

	status = fe_replay(machine_funnel(m), fd, &options, &divergence);
	if (status != CM2_OK)
		warn_file(path, divergence.error.message);
	pictured = emu_panel_close(panel, true);
	cm2_machine_destroy(m);
	return (status == CM2_OK && pictured);
}

/*
 * Build the machine the recording names, unbegun, with the parameters
 * the run had and nothing given here but the fast paths, which cannot
 * change a run, so that a run a limit or the strict switch stopped
 * replays to the same stop.
 */
static bool
build_machine(const fe_record_header_t *header, const cm2_config_t *config,
    cm2_fastpath_set_t fastpaths, cm2_machine_t **machinep)
{
	cm2_machine_params_t params;
	fe_funnel_t *funnel;
	cm2_error_t error;

	machine_params_of_recording(&header->ident, &params);
	params.fastpaths = fastpaths;
	cm2_error_clear(&error);
	if (machine_create_unbegun(config, &params, machinep, &funnel,
	    &error) != CM2_OK) {
		warnx("the machine cannot be built: %s", error.message);
		return (false);
	}
	return (true);
}

/*
 * Restore the machine from the snapshot at snapshot_path, of the route
 * the header names, in the restore's two steps. The first reads the
 * header and the identity, which must carry the recording's
 * configuration: a snapshot of another one is not of the recording's
 * machine, refused naming both hashes before anything is built. The
 * second builds the machine with the header's budget limits and the
 * empty-log EEPROM input, as a build of the recording's machine has
 * them, and the given fast paths, and reads the rest, refusing a
 * snapshot of another initial EEPROM among its other checks. The
 * restore leaves the stream restored and not begun, for fe_replay() to
 * begin.
 */
static bool
restore_machine(const char *snapshot_path, const fe_record_header_t *header,
    cm2_fastpath_set_t fastpaths, cm2_machine_t **machinep)
{
	cm2_machine_restore_params_t restore_params;
	const cm2_config_t *carried;
	cm2_machine_params_t params;
	machine_restore_t *restore;
	cm2_status_t status;
	cm2_error_t error;
	int fd;

	fd = open_regular_file(snapshot_path);
	if (fd < 0)
		return (false);

	cm2_error_clear(&error);
	status = machine_restore_begin(fd, header->stream.route, NULL,
	    &restore, &carried, &error);
	if (status != CM2_OK) {
		warn_file(snapshot_path, error.message);
		(void)close(fd);
		return (false);
	}
	if (!check_snapshot_configuration(snapshot_path, carried, header)) {
		machine_restore_abandon(restore);
		(void)close(fd);
		return (false);
	}

	machine_params_of_recording(&header->ident, &params);
	bzero(&restore_params, sizeof(restore_params));
	restore_params.limits = params.limits;
	restore_params.fastpaths = fastpaths;
	restore_params.febi_eeprom = params.febi_eeprom;
	status = machine_restore_finish(restore, &restore_params, machinep,
	    NULL, &error);
	(void)close(fd);
	if (status != CM2_OK) {
		warn_file(snapshot_path, error.message);
		return (false);
	}
	return (true);
}

/*
 * The configuration a snapshot carries must be the one the recording
 * carries, by hash, the form in which the recording's header holds it.
 */
static bool
check_snapshot_configuration(const char *snapshot_path,
    const cm2_config_t *carried, const fe_record_header_t *header)
{
	char message[CM2_ERROR_MESSAGE_MAX], recorded[CM2_SHA256_HEX_SIZE];
	char snapshot[CM2_SHA256_HEX_SIZE];
	cm2_sha256_digest_t carried_hash, recorded_hash;
	cm2_error_t error;

	cm2_error_clear(&error);
	if (cm2_config_hash(carried, cm2_fastpath_set_default(),
	    &carried_hash, &error) != CM2_OK) {
		warn_file(snapshot_path, error.message);
		return (false);
	}
	bcopy(header->ident.config_sha256, recorded_hash.bytes,
	    sizeof(recorded_hash.bytes));
	if (bcmp(carried_hash.bytes, recorded_hash.bytes,
	    sizeof(carried_hash.bytes)) == 0)
		return (true);
	cm2_sha256_format_hex(&carried_hash, snapshot);
	cm2_sha256_format_hex(&recorded_hash, recorded);
	(void)snprintf(message, sizeof(message), "not a snapshot of the "
	    "recording's machine: the snapshot carries configuration hash %s, "
	    "the recording %s", snapshot, recorded);
	warn_file(snapshot_path, message);
	return (false);
}

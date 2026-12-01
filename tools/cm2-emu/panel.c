/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * What watches the commands that run a route, serve and replay: -P's
 * descriptor, -R and -y's symbol file, the panel opened from the
 * configuration before the machine is built; -G, the picture rendered
 * when the run ends and written once the route has finished; and the
 * observer the route is handed.
 */

#include <sys/types.h>
#include <sys/stat.h>

#include <err.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/assets.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inspect.h>
#include <cm2/microcode.h>
#include <cm2/sha256.h>

#include "cm2-emu.h"
#include "core/config_keys.h"
#include "frontend/frontend.h"
#include "frontend/observer.h"
#include "panel/panel.h"

static bool	check_picture_path(const char *path,
		    const cm2_config_t *config);
static void	forward_before_reply(void *context, uint64_t time_ns);
static void	forward_after_reply(void *context,
		    cm2_inspection_t *inspection, uint64_t time_ns);
static void	render_at_end(void *context, cm2_inspection_t *inspection,
		    fe_end_t why, const char *reason);
static bool	write_picture(const char *path, const cm2_picture_t *picture);
static int	write_whole(int fd, const void *bytes, size_t length);

int
parse_panel_fd(const char *text)
{
	return ((int)parse_number(text, EMU_PANEL_FD_MIN, INT_MAX, "-P fd"));
}

const char *
parse_picture_path(const char *text, const char *synopsis)
{
	if (text[0] == '\0') {
		warnx("-G: the picture's path is empty");
		command_usage(synopsis);
	}
	return (text);
}

/*
 * HELLO names the machine by the configuration's own values: the model's
 * and the chip kind's names, the model's title, its sizes, its hash and
 * its canonical text, written into text. The array starts at physical
 * chip 0 in every machine this build assembles. A validated
 * configuration names everything; panel_open() refuses a missing name.
 */
static cm2_status_t
fill_identity(const cm2_config_t *config, panel_identity_t *identity,
    char text[CM2_CONFIG_TEXT_MAX], cm2_error_t *error)
{
	cm2_sha256_digest_t hash;
	cm2_status_t status;

	status = cm2_config_hash(config, cm2_fastpath_set_default(), &hash,
	    error);
	if (status != CM2_OK)
		return (status);
	status = cm2_config_format(config, text, NULL, error);
	if (status != CM2_OK)
		return (status);
	identity->model = cm2_config_value_name(config, CM2_CONFIG_KEY_MODEL);
	identity->chip = cm2_config_value_name(config, CM2_CONFIG_KEY_CHIP);
	identity->title = cm2_model_display_name(config->model);
	identity->processors = config->processors;
	identity->sequencers = config->sequencers;
	identity->first_chip = 0;
	identity->clock_hz = config->clock_hz;
	identity->memory_bits = config->memory_bits;
	bcopy(hash.bytes, identity->config_sha256,
	    sizeof(identity->config_sha256));
	identity->config_text = text;
	return (CM2_OK);
}

/*
 * The symbol file -y names, read as every input file is: refused when it
 * is not a regular file, is larger than CM2_SYMBOLS_MAX_BYTES or cannot
 * be read; warned about, or refused under strict, when the known-file
 * table lacks it or it is built for another model than config's; and
 * refused when it does not parse. On success *symbols is the parsed
 * file, *known its table entry or NULL, and sha256 its hash. The library's
 * messages name no path.
 */
static bool
load_symbols(const char *path, bool strict, const cm2_config_t *config,
    cm2_symbols_t **symbols, const cm2_known_file_t **known,
    uint8_t sha256[32])
{
	const cm2_input_request_t request = {
		.role = CM2_INPUT_SYMBOL_FILE,
		.max_bytes = CM2_SYMBOLS_MAX_BYTES,
		.fastpaths = cm2_fastpath_set_default(),
	};
	cm2_error_t error, warning;
	cm2_input_t input;
	bool loaded = false;

	cm2_error_clear(&error);
	if (cm2_input_load(path, &request, &input, &error) != CM2_OK) {
		warnx("panel: -y: %s", error.message);
		return (false);
	}
	cm2_error_clear(&warning);
	if (!cm2_input_unknown_warning(&input.identity, &warning))
		(void)cm2_input_check_config(&input.identity, config,
		    &warning);
	if (warning.status != CM2_OK) {
		if (strict) {
			warnx("panel: -y: %s; refused under the strict "
			    "switch", warning.message);
			goto out;
		}
		warnx("panel: -y: warning: %s", warning.message);
	}
	if (cm2_symbols_parse(input.bytes, input.identity.size, symbols,
	    &error) != CM2_OK) {
		warnx("panel: -y: %s", error.message);
		goto out;
	}
	*known = input.identity.known;
	bcopy(input.identity.digest.bytes, sha256, 32);
	loaded = true;
out:
	cm2_input_free(&input);
	return (loaded);
}

/*
 * HELLO is written before panel_open() returns, so the canonical text
 * need not outlive this call; the symbol file must, and
 * emu_panel_close() frees it after the panel.
 */
bool
emu_panel_open(emu_panel_t *emu, const emu_panel_options_t *options,
    const cm2_config_t *config)
{
	char text[CM2_CONFIG_TEXT_MAX];
	panel_params_t params;
	cm2_error_t error;

	bzero(emu, sizeof(*emu));
	panel_pace_init_host(&emu->pace);
	emu->paced = options->paced;
	if (options->picture_path != NULL) {
		if (!check_picture_path(options->picture_path, config))
			return (false);
		emu->picture.rgb = malloc(CM2_PICTURE_MAX_BYTES);
		if (emu->picture.rgb == NULL) {
			warn_file(options->picture_path, strerror(errno));
			return (false);
		}
		emu->picture_path = options->picture_path;
		(void)strlcpy(emu->render_failure, EMU_NO_PICTURE "the run "
		    "did not end", sizeof(emu->render_failure));
	}
	if (options->fd >= 0) {
		bzero(&params, sizeof(params));
		if (options->symbols_path != NULL) {
			if (!load_symbols(options->symbols_path,
			    options->strict, config, &emu->symbols,
			    &params.symbols.known, params.symbols_sha256))
				goto refused;
			params.symbols.symbols = emu->symbols;
		}
		cm2_error_clear(&error);
		if (fill_identity(config, &params.identity, text, &error) !=
		    CM2_OK) {
			warnx("panel: %s", error.message);
			goto refused;
		}
		params.fd = options->fd;
		params.paced = options->paced;
		params.flush_ms = PANEL_FLUSH_MS;
		if (panel_open(&params, &emu->panel, &error) != CM2_OK) {
			warnx("panel: -P %d: %s", options->fd, error.message);
			goto refused;
		}
	}
	panel_observer_init(&emu->panel_observer, emu->panel,
	    options->paced ? &emu->pace : NULL);
	emu->route_observer.before_reply = forward_before_reply;
	emu->route_observer.after_reply = forward_after_reply;
	emu->route_observer.ended = render_at_end;
	emu->route_observer.context = emu;
	return (true);

refused:
	cm2_symbols_free(emu->symbols);
	emu->symbols = NULL;
	free(emu->picture.rgb);
	emu->picture.rgb = NULL;
	return (false);
}

/*
 * -G's path, before anything is built: the machine must have a
 * framebuffer, and the name must not exist, so that the file written at
 * the end is new.
 */
static bool
check_picture_path(const char *path, const cm2_config_t *config)
{
	struct stat existing;

	if (!config->io.framebuffer) {
		warn_file(path, "-G: the machine has no framebuffer");
		return (false);
	}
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

const fe_observer_t *
emu_panel_observer(emu_panel_t *emu)
{
	if (emu->panel == NULL && !emu->paced && emu->picture_path == NULL)
		return (NULL);
	return (&emu->route_observer);
}

static void
forward_before_reply(void *context, uint64_t time_ns)
{
	const emu_panel_t *emu = context;
	const fe_observer_t *panel = &emu->panel_observer;

	if (panel->before_reply != NULL)
		panel->before_reply(panel->context, time_ns);
}

static void
forward_after_reply(void *context, cm2_inspection_t *inspection,
    uint64_t time_ns)
{
	const emu_panel_t *emu = context;
	const fe_observer_t *panel = &emu->panel_observer;

	if (panel->after_reply != NULL)
		panel->after_reply(panel->context, inspection, time_ns);
}

/*
 * The run has ended: render -G's picture into memory through the handle,
 * which neither blocks nor writes a file, then tell the panel and the
 * pacer. A run in which nothing ran has no handle and no picture.
 */
static void
render_at_end(void *context, cm2_inspection_t *inspection, fe_end_t why,
    const char *reason)
{
	emu_panel_t *emu = context;
	cm2_error_t error;

	if (emu->picture_path != NULL) {
		cm2_error_clear(&error);
		if (inspection == NULL)
			(void)strlcpy(emu->render_failure, EMU_NO_PICTURE
			    "nothing ran", sizeof(emu->render_failure));
		else if (cm2_inspect_picture(inspection, &emu->picture,
		    &error) == CM2_OK)
			emu->rendered = true;
		else
			(void)snprintf(emu->render_failure,
			    sizeof(emu->render_failure), EMU_NO_PICTURE "%s",
			    error.message);
	}
	if (emu->panel_observer.ended != NULL)
		emu->panel_observer.ended(emu->panel_observer.context,
		    inspection, why, reason);
}

/*
 * A route that started called ended itself; for one that never started
 * the command does, with no handle, so the panel sends its final STATE
 * alone. The picture is written after the panel's last flush.
 */
bool
emu_panel_close(emu_panel_t *emu, bool route_started)
{
	bool written = true;

	if (!route_started)
		emu->route_observer.ended(emu->route_observer.context, NULL,
		    FE_END_INTERRUPTED, FE_OBSERVER_NOT_BEGUN);
	panel_close(emu->panel);
	emu->panel = NULL;
	cm2_symbols_free(emu->symbols);
	emu->symbols = NULL;
	if (route_started && emu->picture_path != NULL) {
		if (emu->rendered) {
			written = write_picture(emu->picture_path,
			    &emu->picture);
		} else {
			warn_file(emu->picture_path, emu->render_failure);
			written = false;
		}
	}
	free(emu->picture.rgb);
	emu->picture.rgb = NULL;
	return (written);
}

/*
 * The picture as a binary PPM in a file of its own: created only where
 * no name exists and no link is followed, readable by the user alone,
 * and unlinked if a write or the close fails, so that no partial picture
 * stays under the name.
 */
static bool
write_picture(const char *path, const cm2_picture_t *picture)
{
	char header[32];
	int fd, header_length, failure;

	/* Two numbers of at most four digits: the header always fits. */
	header_length = snprintf(header, sizeof(header), "P6\n%u\n%u\n255\n",
	    (unsigned)picture->width, (unsigned)picture->height);
	if (header_length < 0 || (size_t)header_length >= sizeof(header)) {
		warn_file(path, "the picture's header does not fit");
		return (false);
	}

	fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
	    0600);
	if (fd < 0) {
		warn_file(path, strerror(errno));
		return (false);
	}
	failure = write_whole(fd, header, (size_t)header_length);
	if (failure == 0)
		failure = write_whole(fd, picture->rgb,
		    (size_t)3 * picture->width * picture->height);
	if (close(fd) != 0 && failure == 0)
		failure = errno;
	if (failure == 0)
		return (true);
	warn_file(path, strerror(failure));
	if (unlink(path) != 0)
		warn_file(path, "the partial picture remains");
	return (false);
}

/* Write bytes whole; 0, or the errno of the write that failed. */
static int
write_whole(int fd, const void *bytes, size_t length)
{
	const uint8_t *next = bytes;

	while (length > 0) {
		ssize_t written = write(fd, next, length);

		if (written < 0 && errno == EINTR)
			continue;
		if (written <= 0)
			return (written < 0 ? errno : EIO);
		next += written;
		length -= (size_t)written;
	}
	return (0);
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Fuzz target for the recording format and the replay.
 *
 * An input is a recording of at most 64 KB. It is replayed three times,
 * each time into a fresh funnel over the stub machine: four units, a
 * credit of 4, posted writes accepted, every other knob off. Two replays
 * expect the configuration hash, cost model, initial FEBI EEPROM digest
 * and run parameters the input's header names, so inputs get past the
 * header's identity check to the records: one as recorded and one with
 * its posted writes sent synchronously (the synchronous transform). The
 * third expects a fixed identity, the one the seed corpus's recordings
 * name, so the identity refusals are reachable too; a header that names
 * a starting snapshot is refused in every replay.
 *
 * Besides "no crash, no sanitizer report", every replay must end in a
 * well-formed outcome: CM2_OK, CM2_ERR_MISMATCH for a divergence or a
 * refusal, or CM2_ERR_INVALID for a truncated or invalid recording, with
 * the failure set to match and a printable message. CM2_ERR_IO cannot
 * happen on the input's pipe and fails the input. The disconnected image
 * is selected at most once, only on a run that ended other than by the
 * front end's exit on a stream whose header names the full-system route,
 * and as often in the two replays of the header's identity when both
 * succeed. A refusal, which only the header can draw, leaves the machine
 * untouched: no operation, no time and no trace allowance used, and the
 * run neither begun nor ended.
 *
 * The replay reads the input from a pipe, sequentially, as it reads a
 * recording. A thread of its own writes the input into the pipe, so the
 * input need not fit the pipe's buffer, whose size differs between hosts.
 */

#include <sys/types.h>

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/budget.h>
#include <cm2/cdefs.h>
#include <cm2/error.h>

#include "frontend/frontend.h"
#include "frontend/le.h"
#include "frontend/port.h"
#include "frontend/recording.h"
#include "support/fe_stub.h"
#include "support/machine_drive.h"
#include "fuzz.h"
#include "platform/platform.h"

/* Where the header keeps the identity the replay checks. */
#define HEADER_CONFIG_SHA256	16
#define HEADER_COST_MODEL	48
#define HEADER_ROUTE		52
#define HEADER_STRICT		58
#define HEADER_EEPROM_SHA256	136
/* The limits, one u64 per resource, in the header's own order. */
#define HEADER_LIMITS_END	224
static const size_t limit_offsets[CM2_RESOURCE_COUNT] = {
	[CM2_RESOURCE_HOST_MEMORY] = 200,
	[CM2_RESOURCE_MICROCYCLES] = 208,
	[CM2_RESOURCE_TRACE_BYTES] = 216,
};

/*
 * The fixed identity of the third replay: the configuration hash of the
 * first machine of support/machine_drive.h, cost model 1 and an EEPROM
 * digest of 0xee bytes, as the seeds name
 * (tests/fuzz/make-frontend-corpus.rb).
 */
#define FIXED_COST_MODEL	1
#define FIXED_EEPROM_BYTE	0xee

#define STUB_UNITS		4
#define STUB_CREDIT		4

/*
 * Longer inputs are skipped: 2,000 records exercise everything a longer
 * recording would, and longer inputs only slow the fuzzer down.
 */
#define INPUT_MAX		65536

/* The writing end of the input's pipe, fed by a thread of its own. */
typedef struct feeder {
	const uint8_t	*data;
	size_t		 size;
	int		 fd;
} feeder_t;

static void	drain(int fd);
static void	fail_input(const char *what, const char *message)
		    CM2_NORETURN;
static void	feed_input(void *argument);
static cm2_status_t replay_input(const uint8_t *data, size_t size,
		    const fe_replay_options_t *options, uint64_t *selections);
static cm2_status_t replay_once(int fd, const fe_replay_options_t *options,
		    uint8_t route, uint64_t *selections);
static bool	text_is_printable(const char *text, size_t limit);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	fe_replay_options_t options, fixed;
	fe_record_ident_t fixed_ident;
	cm2_status_t status[2];
	uint64_t selections[2], fixed_selections;

	if (size > INPUT_MAX)
		return (0);
	bzero(&fixed, sizeof(fixed));
	machine_drive_config_ident(&fixed_ident);
	bcopy(fixed_ident.config_sha256, fixed.config_sha256,
	    sizeof(fixed.config_sha256));
	fixed.cost_model_version = FIXED_COST_MODEL;
	fixed.run = fixed_ident.run;
	memset(fixed.febi_eeprom_sha256, FIXED_EEPROM_BYTE,
	    sizeof(fixed.febi_eeprom_sha256));
	(void)replay_input(data, size, &fixed, &fixed_selections);

	bzero(&options, sizeof(options));
	if (size >= HEADER_COST_MODEL + 4) {
		bcopy(data + HEADER_CONFIG_SHA256, options.config_sha256,
		    sizeof(options.config_sha256));
		options.cost_model_version = le32_get(data +
		    HEADER_COST_MODEL);
	}
	if (size >= HEADER_EEPROM_SHA256 + sizeof(options.febi_eeprom_sha256))
		bcopy(data + HEADER_EEPROM_SHA256, options.febi_eeprom_sha256,
		    sizeof(options.febi_eeprom_sha256));
	if (size > HEADER_STRICT)
		options.run.strict = data[HEADER_STRICT] == 1;
	if (size >= HEADER_LIMITS_END) {
		for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
			options.run.limits.limit[r] = le64_get(data +
			    limit_offsets[r]);
	}

	for (int synchronous = 0; synchronous < 2; synchronous++) {
		options.synchronous = synchronous == 1;
		status[synchronous] = replay_input(data, size, &options,
		    &selections[synchronous]);
	}
	if (status[0] == CM2_OK && status[1] == CM2_OK &&
	    selections[0] != selections[1])
		fail_input("the two replays selected the image another number "
		    "of times", "");
	return (0);
}

/*
 * Replay the input from a pipe that a thread fills. The replay may stop
 * reading early, so the rest is drained before the thread is joined: the
 * writer always finishes, and never writes into a pipe nobody reads.
 */
static cm2_status_t
replay_input(const uint8_t *data, size_t size,
    const fe_replay_options_t *options, uint64_t *selections)
{
	uint8_t route = size > HEADER_ROUTE ? data[HEADER_ROUTE] : 0;
	cm2_thread_t thread;
	cm2_status_t status;
	feeder_t feeder;
	cm2_error_t error;
	int fds[2];

	if (pipe(fds) != 0)
		fail_input("cannot make the input pipe", strerror(errno));
	feeder = (feeder_t){ .data = data, .size = size, .fd = fds[1] };
	cm2_error_clear(&error);
	if (cm2_thread_start(&thread, feed_input, &feeder, &error) != CM2_OK)
		fail_input("cannot start the input's writer", error.message);
	status = replay_once(fds[0], options, route, selections);
	drain(fds[0]);
	cm2_thread_join(&thread);
	(void)close(fds[0]);
	return (status);
}

/* The writer: the whole input, then end of file. */
static void
feed_input(void *argument)
{
	feeder_t *feeder = argument;
	size_t done;
	ssize_t written;

	done = 0;
	while (done < feeder->size) {
		written = write(feeder->fd, feeder->data + done,
		    feeder->size - done);
		if (written < 0 && errno == EINTR)
			continue;
		if (written <= 0)
			fail_input("cannot write the input pipe",
			    strerror(errno));
		done += (size_t)written;
	}
	(void)close(feeder->fd);
}

/* Read fd to its end. */
static void
drain(int fd)
{
	uint8_t bytes[4096];
	ssize_t got;

	do {
		got = read(fd, bytes, sizeof(bytes));
	} while (got > 0 || (got < 0 && errno == EINTR));
}

/*
 * Replay once into a fresh funnel and check its outcome; route is the
 * one the input's header names. Returns the replay's status, and the
 * selections of the disconnected image it made in *selections.
 */
static cm2_status_t
replay_once(int fd, const fe_replay_options_t *options, uint8_t route,
    uint64_t *selections)
{
	const fe_end_info_t *end;
	fe_divergence_t divergence;
	fe_stub_params_t params;
	fe_funnel_t *funnel;
	cm2_status_t status;
	cm2_error_t error;
	fe_stub_t stub;
	fe_port_t port;
	bool matches;

	fe_stub_default_params(&params, STUB_UNITS);
	params.credit = STUB_CREDIT;
	params.accept_posts = true;
	fe_stub_init(&stub, &params);
	fe_stub_port(&stub, &port);
	cm2_error_clear(&error);
	if (fe_funnel_create(&port, &funnel, &error) != CM2_OK)
		fail_input("cannot make the funnel", error.message);

	bzero(&divergence, sizeof(divergence));
	status = fe_replay(funnel, fd, options, &divergence);
	end = fe_ended(funnel);
	*selections = stub.image_selections;
	if (stub.image_selections > 1 || (stub.image_selections == 1 &&
	    (end == NULL || end->why == FE_END_EXIT ||
	    route != FE_ROUTE_FULL_SYSTEM)))
		fail_input("the disconnected image was selected out of turn",
		    "");
	if (status == CM2_ERR_MISMATCH &&
	    divergence.failure == FE_REPLAY_REFUSED && (end != NULL ||
	    stub.operations != 0 || stub.time_ns != 0 || stub.trace_used != 0))
		fail_input("a refused recording reached the machine",
		    divergence.error.message);
	fe_funnel_free(funnel);
	if (status == CM2_OK)
		return (status);
	if (status == CM2_ERR_MISMATCH)
		matches = divergence.failure == FE_REPLAY_DIVERGED ||
		    divergence.failure == FE_REPLAY_REFUSED;
	else if (status == CM2_ERR_INVALID)
		matches = divergence.failure == FE_REPLAY_TRUNCATED ||
		    divergence.failure == FE_REPLAY_INVALID;
	else
		fail_input("the replay failed unexpectedly",
		    divergence.error.message);
	if (!matches)
		fail_input("the failure does not match the status",
		    divergence.error.message);
	if (!text_is_printable(divergence.error.message,
	    sizeof(divergence.error.message)))
		fail_input("the report is not printable", "");
	return (status);
}

/* Say why the input fails, for the one who reproduces it, and abort. */
static void
fail_input(const char *what, const char *message)
{
	(void)fprintf(stderr, "fuzz_recording: %s: %s\n", what, message);
	abort();
}

static bool
text_is_printable(const char *text, size_t limit)
{
	size_t length = strnlen(text, limit);

	if (length == 0 || length == limit)
		return (false);
	for (size_t i = 0; i < length; i++) {
		unsigned char byte = (unsigned char)text[i];

		if (byte < 0x20 || byte > 0x7e)
			return (false);
	}
	return (true);
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * binary-trace: the files of the tests of "cm2-emu replay"'s snapshot
 * operand (tests/tools/cm2-emu.sh). It writes them with the machine's
 * own code, so the command is checked against snapshots and recordings
 * that cm2 itself makes, not against a second writer of the formats.
 *
 *	binary-trace directory
 *
 * writes into directory, which must exist:
 *
 *	snapshot, restored.rec
 *		A binary trace: a native API snapshot of the 8,192-processor
 *		machine of tests/data/cm2-8k.conf, saved at a rest point of
 *		a posting stream that runs the copy loop, and the recording
 *		of the machine restored from it, from the restored delivery
 *		point to the end of the stream. The snapshot pair of
 *		support/machine_pairs.h makes them, and has replayed the
 *		recording from the snapshot before it hands them over.
 *	full-system.snapshot, full-system.rec
 *		The same on a full-system stream, with a quantum and a bus
 *		timeout, of a core that never pops, so that its pushes fill
 *		its input FIFO: a full-system snapshot and its recording.
 *	power-up.rec, power-up.snapshot
 *		A recording of the same machine's stream from power-up, a
 *		few register accesses and yields, and a snapshot saved part
 *		way through it: a snapshot of the same configuration as the
 *		binary trace's with another digest.
 *	other.snapshot
 *		A snapshot of another configuration, the same machine with
 *		its FEBI unit one block higher in VME space, saved at the
 *		same point of the same accesses.
 *
 * TMPDIR is set to directory, so every temporary file the pairs make
 * lies there too, and a caller that removes directory removes them
 * however this ends.
 *
 * Exit status 0 when every file was written, 1 otherwise, after a
 * diagnostic on standard error.
 */

#include <err.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/machine.h>

#include "core/machine_impl.h"
#include "frontend/frontend.h"
#include "support/machine_drive.h"
#include "support/machine_pairs.h"
#include "support/machine_scripts.h"

/* A microcycle limit no run here reaches. */
#define MICROCYCLES		UINT64_C(50000000)

/* The binary traces' scripts: their steps, timed runs and seed. */
#define TRACE_STEPS		40
#define TRACE_RUN_NS		UINT64_C(50000)
#define TRACE_SEED		UINT64_C(0x5eedb17a)
/* Scripts drawn until one is saved, as test_snapshot_continue draws. */
#define TRACE_SCRIPTS_MAX	8

/* The plain runs: their accesses, each after a yield, and the save. */
#define PLAIN_ACCESSES		6
#define PLAIN_SAVE_AT		3
#define PLAIN_YIELD_NS		UINT64_C(5000)

/* The FEBI's address block, by which the other configuration moves. */
#define FEBI_BLOCK		65536u

static void	usage(void) CM2_NORETURN;
static void	write_binary_trace(const char *directory, bool full_system,
		    const char *snapshot_name, const char *recording_name);
static void	write_plain_run(const cm2_config_t *config,
		    const char *recording_path, const char *snapshot_path);
static void	path_in(char path[PATH_MAX], const char *directory,
		    const char *name);
static int	create_file(const char *path);

int
main(int argc, char *argv[])
{
	char recording[PATH_MAX], snapshot[PATH_MAX];
	cm2_config_t config;

	if (argc != 2)
		usage();
	if (setenv("TMPDIR", argv[1], 1) != 0)
		err(1, "TMPDIR");

	write_binary_trace(argv[1], false, "snapshot", "restored.rec");
	write_binary_trace(argv[1], true, "full-system.snapshot",
	    "full-system.rec");

	machine_drive_config(&config);
	path_in(recording, argv[1], "power-up.rec");
	path_in(snapshot, argv[1], "power-up.snapshot");
	write_plain_run(&config, recording, snapshot);

	config.febi_vme_base += FEBI_BLOCK;
	path_in(snapshot, argv[1], "other.snapshot");
	write_plain_run(&config, NULL, snapshot);
	return (0);
}

static void
usage(void)
{
	(void)fprintf(stderr, "usage: binary-trace directory\n");
	exit(1);
}

/*
 * The snapshot pair of the posting stream, on the full-system route with
 * full_system and otherwise on the native route, kept and then moved
 * into directory as snapshot_name and recording_name. The native pair
 * runs scripts of the copy loop, the full-system pair scripts of a core
 * that never pops, each drawn from a fixed seed until one is saved (a
 * script may end its run before the save). The kept files lie in
 * TMPDIR, which is directory, so the move is a rename.
 */
static void
write_binary_trace(const char *directory, bool full_system,
    const char *snapshot_name, const char *recording_name)
{
	const machine_script_extent_t extent = { .run_ns = TRACE_RUN_NS,
	    .long_run_ns = TRACE_RUN_NS };
	machine_script_workload_t workload = full_system ?
	    MACHINE_SCRIPT_POP_NOTHING : MACHINE_SCRIPT_COPY;
	char kept[2][PATH_MAX], snapshot[PATH_MAX], recording[PATH_MAX];
	machine_pair_tally_t tally;
	machine_script_t *script;
	uint64_t rng = TRACE_SEED;
	const char *difference;
	char why[512];

	script = calloc(1, sizeof(*script));
	if (script == NULL)
		errx(1, "no memory for a script");
	for (int trial = 0; trial < TRACE_SCRIPTS_MAX; trial++) {
		machine_script_build(&rng, script, &extent, workload, NULL,
		    TRACE_STEPS, MICROCYCLES, false);
		difference = machine_snapshot_posting_run(&script->pair,
		    cm2_fastpath_set_default(), full_system,
		    script->pair.count / 2, &tally, kept, why, sizeof(why));
		if (difference != NULL)
			errx(1, "the %s snapshot pair: %s", full_system ?
			    "full-system" : "native", difference);
		/* A run that ended before its save made no files. */
		if (tally.saved)
			break;
	}
	free(script);
	if (!tally.saved)
		errx(1, "no %s script of %d was saved", full_system ?
		    "full-system" : "native", TRACE_SCRIPTS_MAX);

	path_in(snapshot, directory, snapshot_name);
	path_in(recording, directory, recording_name);
	if (rename(kept[0], snapshot) != 0)
		err(1, "%s", snapshot);
	if (rename(kept[1], recording) != 0)
		err(1, "%s", recording);
}

/*
 * A machine of config built unbegun, its stream begun from power-up on
 * the native API's shape and recorded to recording_path unless it is
 * NULL: the CSR's set-up word, then reads of the CSR and of HSTAT, each
 * after a yield, with a native API snapshot saved to snapshot_path after
 * the first PLAIN_SAVE_AT of them. The stream then ends at its last
 * completion, which writes END.
 */
static void
write_plain_run(const cm2_config_t *config, const char *recording_path,
    const char *snapshot_path)
{
	const fe_stream_t native_shape = { .route = FE_ROUTE_NATIVE_API };
	cm2_machine_params_t params;
	uint32_t offset, value;
	fe_funnel_t *funnel;
	cm2_machine_t *m;
	cm2_error_t error;
	fe_reply_t reply;
	int recording_fd, snapshot_fd;

	machine_drive_params(&params, cm2_fastpath_set_default(), MICROCYCLES);
	if (recording_path != NULL) {
		recording_fd = create_file(recording_path);
		if (machine_drive_create_recorded(config, &params,
		    recording_fd, &m, &funnel, &error) != CM2_OK)
			errx(1, "%s: %s", recording_path, error.message);
	} else {
		if (machine_create_unbegun(config, &params, &m, &funnel,
		    &error) != CM2_OK)
			errx(1, "the machine: %s", error.message);
		if (fe_begin(funnel, &native_shape, &reply, &error) != CM2_OK)
			errx(1, "the stream: %s", error.message);
	}

	if (machine_drive_funnel_write(funnel, MACHINE_DRIVE_CSR,
	    MACHINE_DRIVE_CSR_SETUP, &error) != CM2_OK)
		errx(1, "the set-up write: %s", error.message);
	for (int i = 0; i < PLAIN_ACCESSES; i++) {
		if (i == PLAIN_SAVE_AT) {
			snapshot_fd = create_file(snapshot_path);
			if (machine_snapshot_write(m, FE_ROUTE_NATIVE_API,
			    snapshot_fd, NULL, &error) != CM2_OK)
				errx(1, "%s: %s", snapshot_path, error.message);
			if (close(snapshot_fd) != 0)
				err(1, "%s", snapshot_path);
		}
		(void)fe_yield(funnel, fe_last_completion(funnel) +
		    PLAIN_YIELD_NS, false, false, &reply);
		offset = i % 2 == 0 ? MACHINE_DRIVE_CSR : MACHINE_DRIVE_HSTAT;
		if (machine_drive_funnel_read(funnel, offset, &value,
		    &error) != CM2_OK)
			errx(1, "access %d: %s", i, error.message);
	}
	fe_end(funnel, FE_END_EXIT, fe_last_completion(funnel));
	cm2_machine_destroy(m);
}

static void
path_in(char path[PATH_MAX], const char *directory, const char *name)
{
	if (snprintf(path, PATH_MAX, "%s/%s", directory, name) >= PATH_MAX)
		errx(1, "%s: the path is too long", directory);
}

/* A new file at path, which must not exist, open for writing. */
static int
create_file(const char *path)
{
	int fd;

	fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0)
		err(1, "%s", path);
	return (fd);
}

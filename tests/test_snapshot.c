/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Machine snapshots through the machine layer and the native API:
 *
 *  - the layout text and its pinned digest, the text printed when the
 *    digest differs; the root table's order, the constant lines, the
 *    routes line and the totals line;
 *  - the golden snapshot: a machine driven to a fixed state saves to a
 *    pinned digest under every fast-path set, and a restore of it saves
 *    to the same bytes;
 *  - the totals: distinct totals restore each to the resource the totals
 *    line names at its position;
 *  - identity: a restore builds from the carried text with no
 *    configuration given, accepts an equal one and refuses another; the
 *    two steps through a pipe, which cannot seek, and the first step
 *    abandoned;
 *  - save refusals and restore refusals, each with nothing left behind.
 *
 * A snapshot of the test machine, 8,192 processors of 65,536 bits, is
 * about 35 MB and takes about a second to read back, so the cases that
 * test parsing rather than engines run in the default fast-path set
 * only.
 */

#include <sys/types.h>
#include <sys/wait.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/febi.h>
#include <cm2/machine.h>
#include <cm2/sha256.h>

#include "array/array_tables.h"
#include "array/array_types.h"
#include "core/machine_impl.h"
#include "core/schema.h"
#include "frontend/frontend.h"
#include "seq/seq.h"
#include "seq/seq_limits.h"
#include "snap/snap.h"
#include "support/machine_drive.h"
#include "support/machine_inspect.h"
#include "support/machine_pairs.h"
#include "support/machine_scripts.h"
#include "support/seq_form.h"
#include "harness.h"

#define MICROCYCLES	UINT64_C(50000000)

/*
 * The layout digest of this build. A change to any saved form, to the
 * framing or to the encoding changes it; the test then prints the text,
 * and the new digest is pinned here with the change that made it.
 */
#define LAYOUT_DIGEST_HEX						\
	"0d099b952a56b83363c3243aa0f534dd192cb13698e8253b2fa72d75e0220c94"

/*
 * The golden snapshot's digest: the machine of golden_machine() saved
 * after its script, the same under every fast-path set.
 */
#define GOLDEN_DIGEST_HEX						\
	"060eaac03e4883959cac763755db9361cb93ec86351bd33f8ee77ba47be237b5"

/* Where the small roots' payloads lie in a machine snapshot. */
#define HEADER_ROUTE		8
#define HEADER_LAYOUT		9
#define IDENTITY_PAYLOAD	(SNAP_HEADER_BYTES + SNAP_ID_BYTES + \
				    SNAP_LENGTH_BYTES)
#define IDENTITY_TEXT		(IDENTITY_PAYLOAD + 32)
#define IDENTITY_COST_MODEL	(IDENTITY_TEXT + CM2_CONFIG_TEXT_MAX)
#define IDENTITY_STRICT		(IDENTITY_COST_MODEL + 4)

/* The funnel's fields in its payload (src/frontend/funnel.schema). */
#define FUNNEL_START		0
#define FUNNEL_POSTING		28
#define FUNNEL_LAST_COMPLETION	29
#define FUNNEL_CREDIT		61

/*
 * The machine row's inference record, after its two 8-byte budget
 * totals: a 2-byte count, then entries of a 2-byte identifier and an
 * 8-byte first cycle.
 */
#define RECORD			16
#define ENTRY			10

/*
 * The sequencer form's first flag, core 0's zero status bit, after its
 * 64 4-byte registers and its 4-byte q (src/seq/state.schema).
 */
#define SEQ_FIRST_FLAG		(64 * 4 + 4)

/* A file's bytes in memory. */
typedef struct file_bytes {
	uint8_t	*bytes;
	size_t	 length;
} file_bytes_t;

/* A growing text, a schema writer's sink. */
typedef struct text {
	char	*s;
	size_t	 length;
	size_t	 size;
	bool	 failed;
} text_t;

static void
text_sink(void *self, const uint8_t *bytes, size_t length)
{
	text_t *t = self;
	char *grown;
	size_t size;

	if (t->failed)
		return;
	if (length + 1 > t->size - t->length) {
		size = t->size == 0 ? 4096 : t->size;
		while (length + 1 > size - t->length)
			size *= 2;
		grown = realloc(t->s, size);
		if (grown == NULL) {
			t->failed = true;
			return;
		}
		t->s = grown;
		t->size = size;
	}
	bcopy(bytes, t->s + t->length, length);
	t->length += length;
	t->s[t->length] = '\0';
}

static bool
default_set_only(const test_context_t *context)
{
	return (cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()));
}

/* A temporary file, unlinked, open for reading and writing. */
static int
temp_fd(test_context_t *context)
{
	char path[PATH_MAX];
	int fd;

	if (!test_write_temp_file(context, "", 0, path))
		return (-1);
	fd = open(path, O_RDWR);
	(void)unlink(path);
	if (fd < 0)
		test_fail(context, __FILE__, __LINE__, "open: %s",
		    strerror(errno));
	return (fd);
}

/* A descriptor at offset 0 of a file holding exactly the bytes. */
static int
fd_of(test_context_t *context, const uint8_t *bytes, size_t length)
{
	int fd = temp_fd(context);
	size_t done = 0;

	while (fd >= 0 && done < length) {
		ssize_t wrote = write(fd, bytes + done, length - done);

		if (wrote <= 0) {
			test_fail(context, __FILE__, __LINE__, "write: %s",
			    strerror(errno));
			(void)close(fd);
			return (-1);
		}
		done += (size_t)wrote;
	}
	if (fd >= 0 && lseek(fd, 0, SEEK_SET) != 0) {
		(void)close(fd);
		return (-1);
	}
	return (fd);
}

/* Everything in fd from offset 0. */
static bool
read_back(int fd, file_bytes_t *file)
{
	off_t end = lseek(fd, 0, SEEK_END);
	size_t done = 0;

	file->bytes = NULL;
	file->length = 0;
	if (end < 0 || lseek(fd, 0, SEEK_SET) != 0)
		return (false);
	file->bytes = malloc(end == 0 ? 1 : (size_t)end);
	if (file->bytes == NULL)
		return (false);
	while (done < (size_t)end) {
		ssize_t got = read(fd, file->bytes + done, (size_t)end - done);

		if (got <= 0) {
			free(file->bytes);
			file->bytes = NULL;
			return (false);
		}
		done += (size_t)got;
	}
	file->length = done;
	return (true);
}

static void
hex_of(const cm2_sha256_digest_t *digest, char hex[CM2_SHA256_HEX_SIZE])
{
	cm2_sha256_format_hex(digest, hex);
}

static void
restore_params(const test_context_t *context,
    cm2_machine_restore_params_t *params)
{
	cm2_machine_params_t built;

	machine_drive_params(&built, context->fastpaths, MICROCYCLES);
	bzero(params, sizeof(*params));
	params->limits = built.limits;
	params->fastpaths = context->fastpaths;
}

/*
 * The golden machine: a random loop program's script of a fixed seed,
 * run through the native API, which leaves words in the array's memory,
 * the sequencer's registers and FIFOs, and the inference record.
 */
static bool
golden_machine(test_context_t *context, cm2_machine_t **m)
{
	static const machine_script_extent_t runs = { .run_ns = 50000,
	    .long_run_ns = 500000 };
	cm2_machine_params_t params;
	machine_script_t *script;
	cm2_config_t config;
	cm2_error_t error;
	uint64_t rng = 0x5eed601d3au;
	bool ok;

	script = calloc(1, sizeof(*script));
	if (!TEST_REQUIRE(context, script != NULL, "no memory for a script"))
		return (false);
	machine_script_build(&rng, script, &runs, MACHINE_SCRIPT_LOOPS, NULL,
	    30, MICROCYCLES, false);
	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	ok = TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    m, &error), CM2_OK, &error);
	if (ok && !TEST_REQUIRE_STATUS(context, machine_drive_load(*m,
	    script->pair.program, &error), CM2_OK, &error)) {
		cm2_machine_destroy(*m);
		ok = false;
	}
	for (size_t i = 0; ok && i < script->pair.count; i++)
		machine_pair_step(*m, &script->steps[i]);
	free(script);
	return (ok);
}

/* Save m through the native API into file; false after a failed check. */
static bool
save_to_memory(test_context_t *context, cm2_machine_t *m,
    file_bytes_t *file, cm2_sha256_digest_t *digest)
{
	cm2_error_t error;
	bool saved, read;
	int fd;

	fd = temp_fd(context);
	if (fd < 0)
		return (false);
	saved = TEST_REQUIRE_STATUS(context, cm2_machine_save(m, fd, digest,
	    &error), CM2_OK, &error);
	read = saved && TEST_REQUIRE(context, read_back(fd, file),
	    "the snapshot does not read back");
	(void)close(fd);
	return (read);
}

static bool
printable_lines(const char *s, size_t length)
{
	if (length == 0 || s[length - 1] != '\n')
		return (false);
	for (size_t i = 0; i < length; i++) {
		if (s[i] != '\n' && (s[i] < 0x20 || s[i] > 0x7e))
			return (false);
	}
	return (true);
}

/*
 * The layout text: printable lines; the preamble, the framing line and
 * the encoding line first; every root's line, in id order 1 to 7; the
 * routes line, naming exactly the routes the save accepts; the totals
 * line; the array's runs and parts lines with the router and SPRINT; its
 * SHA-256 the layout digest; and that digest pinned.
 */
static void
test_snapshot_layout(test_context_t *context)
{
	static const char preamble[] = "cm2-snapshot\n"
	    "frame magic=CM2SNAP route-bytes=1 digest-bytes=32 id-bytes=4 "
	    "length-bytes=4 block-bytes=1048576 blocks=full-then-short\n"
	    CM2_SCHEMA_ENCODING "\n"
	    "root 1 identity\n";
	static const char *const roots[] = {
	    "\nroot 1 identity\n", "\nroot 2 funnel\n", "\nroot 3 timing\n",
	    "\nroot 4 array\n", "\nroot 5 machine\n",
	    "\nroot 6 sequencer\n", "\nroot 7 febi\n",
	};
	static const char *const lines[] = {
	    "\nenum fe_route full-system=1 native-api=3\n",
	    "\nenum cm2_resource microcycles=0 trace-bytes=1\n",
	    "\nruns skip=8 count=8 value=little-endian,whole-bytes "
	    "skipped=zero order=chip,row,section,entry run-max=65536\n",
	    "\nparts length=4\n", "\npart router\n", "\npart sprint\n",
	    "\npart io\nowner io_state\n",
	    "\nowner cm2_machine\nfield budget_totals u64 count=2\n"
	    "field inferences record\n",
	};
	text_t text = { 0 };
	cm2_schema_writer_t writer = { text_sink, &text };
	cm2_sha256_digest_t digest, computed;
	char hex[CM2_SHA256_HEX_SIZE];
	const char *at, *previous;

	machine_snapshot_layout(&writer);
	if (!TEST_REQUIRE(context, !text.failed && text.s != NULL, "out of "
	    "memory"))
		return;
	TEST_CHECK(context, printable_lines(text.s, text.length), "the "
	    "layout text is not printable lines");
	TEST_CHECK(context, strncmp(text.s, preamble, sizeof(preamble) - 1) ==
	    0, "the layout text begins otherwise: %.300s", text.s);
	previous = text.s;
	for (size_t i = 0; i < CM2_NITEMS(roots); i++) {
		at = strstr(text.s, roots[i] + (i == 0 ? 1 : 0));
		TEST_CHECK(context, at != NULL && at >= previous &&
		    strstr(at + 1, roots[i]) == NULL, "%s is missing, out of "
		    "order or doubled", roots[i] + 1);
		if (at != NULL)
			previous = at;
	}
	TEST_CHECK(context, strstr(text.s, "\nroot 8 ") == NULL, "a root "
	    "beyond 7");
	for (size_t i = 0; i < CM2_NITEMS(lines); i++)
		TEST_CHECK(context, strstr(text.s, lines[i]) != NULL, "no "
		    "line %s", lines[i] + 1);

	cm2_sha256(text.s, text.length, context->fastpaths, &computed);
	machine_snapshot_layout_digest(&digest);
	TEST_CHECK(context, bcmp(&digest, &computed, sizeof(digest)) == 0,
	    "the layout digest is not the SHA-256 of the layout text");
	hex_of(&digest, hex);
	if (!TEST_REQUIRE(context, strcmp(hex, LAYOUT_DIGEST_HEX) == 0,
	    "the layout digest is %s, not the pinned %s; the text is "
	    "printed below", hex, LAYOUT_DIGEST_HEX))
		(void)fprintf(stderr, "%s", text.s);
	free(text.s);
}

/*
 * The golden machine saves to the pinned digest in every fast-path set;
 * the restore reports that digest, gives a machine with the same saved
 * state and state digest, and that machine saves to the same bytes.
 */
static void
test_golden_snapshot(test_context_t *context)
{
	cm2_machine_restore_params_t params;
	cm2_sha256_digest_t saved, read, again;
	char hex[CM2_SHA256_HEX_SIZE];
	cm2_machine_t *m, *r;
	file_bytes_t file;
	cm2_error_t error;
	const char *root;
	int fd;

	if (!golden_machine(context, &m))
		return;
	if (!save_to_memory(context, m, &file, &saved)) {
		cm2_machine_destroy(m);
		return;
	}
	hex_of(&saved, hex);
	TEST_CHECK(context, strcmp(hex, GOLDEN_DIGEST_HEX) == 0, "the golden "
	    "snapshot's digest is %s, not the pinned %s", hex,
	    GOLDEN_DIGEST_HEX);
	cm2_sha256(file.bytes, file.length, context->fastpaths, &read);
	TEST_CHECK(context, bcmp(&read, &saved, sizeof(read)) == 0, "the "
	    "snapshot digest is not the SHA-256 of the file");

	restore_params(context, &params);
	fd = fd_of(context, file.bytes, file.length);
	free(file.bytes);
	if (fd < 0 || !TEST_REQUIRE_STATUS(context, cm2_machine_restore(fd,
	    NULL, &params, &r, &read, &error), CM2_OK, &error)) {
		if (fd >= 0)
			(void)close(fd);
		cm2_machine_destroy(m);
		return;
	}
	(void)close(fd);
	TEST_CHECK(context, bcmp(&read, &saved, sizeof(read)) == 0, "the "
	    "restore's digest differs from the save's");
	TEST_CHECK_STATUS(context, machine_saved_differs(m, r, &root, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, root == NULL, "the restored machine differs in "
	    "the %s root", root != NULL ? root : "");
	machine_inspect_same_digest(context, m, r, "restored");
	if (save_to_memory(context, r, &file, &again)) {
		TEST_CHECK(context, bcmp(&again, &saved, sizeof(again)) == 0,
		    "the restored machine saves to other bytes");
		free(file.bytes);
	}
	cm2_machine_destroy(m);
	cm2_machine_destroy(r);
}

/*
 * The totals line's positions: a machine whose microcycles and trace
 * bytes hold distinct values restores each to its own resource.
 */
static void
test_totals(test_context_t *context)
{
	cm2_machine_restore_params_t params;
	cm2_sha256_digest_t saved;
	cm2_machine_t *m, *r;
	file_bytes_t file;
	cm2_error_t error;
	uint64_t microcycles, trace_bytes;
	int fd;

	if (!default_set_only(context) || !golden_machine(context, &m))
		return;
	microcycles = machine_budget_used(m, CM2_RESOURCE_MICROCYCLES);
	trace_bytes = machine_budget_used(m, CM2_RESOURCE_TRACE_BYTES);
	TEST_CHECK(context, microcycles != trace_bytes && microcycles > 0 &&
	    trace_bytes > 0, "totals %llu and %llu are not distinct",
	    (unsigned long long)microcycles, (unsigned long long)trace_bytes);
	if (!save_to_memory(context, m, &file, &saved)) {
		cm2_machine_destroy(m);
		return;
	}
	cm2_machine_destroy(m);
	restore_params(context, &params);
	fd = fd_of(context, file.bytes, file.length);
	free(file.bytes);
	if (fd >= 0 && TEST_REQUIRE_STATUS(context, cm2_machine_restore(fd,
	    NULL, &params, &r, NULL, &error), CM2_OK, &error)) {
		TEST_CHECK(context, machine_budget_used(r,
		    CM2_RESOURCE_MICROCYCLES) == microcycles &&
		    machine_budget_used(r, CM2_RESOURCE_TRACE_BYTES) ==
		    trace_bytes, "restored totals %llu and %llu, saved %llu "
		    "and %llu", (unsigned long long)machine_budget_used(r,
		    CM2_RESOURCE_MICROCYCLES),
		    (unsigned long long)machine_budget_used(r,
		    CM2_RESOURCE_TRACE_BYTES), (unsigned long long)microcycles,
		    (unsigned long long)trace_bytes);
		cm2_machine_destroy(r);
	}
	if (fd >= 0)
		(void)close(fd);
}

/* The golden machine's snapshot in memory, and the machine. */
typedef struct saved_machine {
	cm2_machine_t		*m;
	file_bytes_t		 file;
	cm2_sha256_digest_t	 digest;
} saved_machine_t;

static bool
saved_golden(test_context_t *context, saved_machine_t *saved)
{
	bzero(saved, sizeof(*saved));
	if (!golden_machine(context, &saved->m))
		return (false);
	if (!save_to_memory(context, saved->m, &saved->file,
	    &saved->digest)) {
		cm2_machine_destroy(saved->m);
		return (false);
	}
	return (true);
}

static void
saved_free(saved_machine_t *saved)
{
	cm2_machine_destroy(saved->m);
	free(saved->file.bytes);
}

/*
 * Restore bytes through machine_snapshot_read() on route with config
 * given; the status, and the machine, NULL after a refusal.
 */
static cm2_status_t
restore_bytes(test_context_t *context, const uint8_t *bytes, size_t length,
    fe_route_t route, const cm2_config_t *config,
    const cm2_machine_restore_params_t *params, cm2_machine_t **m,
    cm2_error_t *error)
{
	cm2_status_t status;
	int fd;

	*m = NULL;
	fd = fd_of(context, bytes, length);
	if (fd < 0)
		return (cm2_error_set(error, CM2_ERR_IO, "no file"));
	status = machine_snapshot_read(fd, route, config, params, m, NULL,
	    error);
	(void)close(fd);
	return (status);
}

/*
 * A restore with no configuration builds from the carried text; one
 * given an equal configuration succeeds; one given another is refused
 * with both hashes named, building nothing.
 */
static void
test_identity_configuration(test_context_t *context)
{
	cm2_machine_restore_params_t params;
	saved_machine_t saved;
	cm2_config_t config;
	cm2_machine_t *r;
	cm2_error_t error;
	const char *root;

	if (!default_set_only(context) || !saved_golden(context, &saved))
		return;
	restore_params(context, &params);
	machine_drive_config(&config);
	if (TEST_REQUIRE_STATUS(context, restore_bytes(context,
	    saved.file.bytes, saved.file.length, FE_ROUTE_NATIVE_API, &config,
	    &params, &r, &error), CM2_OK, &error)) {
		TEST_CHECK(context, fe_begin_restored(machine_funnel(r),
		    &error) == CM2_OK, "begin: %s", error.message);
		TEST_CHECK_STATUS(context, machine_saved_differs(saved.m, r,
		    &root, &error), CM2_OK, &error);
		TEST_CHECK(context, root == NULL, "differs in %s",
		    root != NULL ? root : "");
		cm2_machine_destroy(r);
	}
	config.memory_bits = 262144;
	TEST_CHECK_STATUS(context, restore_bytes(context, saved.file.bytes,
	    saved.file.length, FE_ROUTE_NATIVE_API, &config, &params, &r,
	    &error), CM2_ERR_MISMATCH, &error);
	TEST_CHECK(context, r == NULL && strstr(error.message,
	    "configuration hash") != NULL, "another configuration: %s",
	    error.message);
	saved_free(&saved);
}

/*
 * The two steps through a pipe, which cannot seek: the first returns
 * the carried configuration with nothing built, the second the machine;
 * and the first step abandoned leaves nothing behind.
 */
static void
test_identity_steps(test_context_t *context)
{
	cm2_machine_restore_params_t params;
	machine_restore_t *restore;
	const cm2_config_t *carried;
	cm2_sha256_digest_t read;
	saved_machine_t saved;
	cm2_config_t config;
	cm2_machine_t *r;
	cm2_error_t error;
	const char *root;
	int pipe_fds[2], status;
	pid_t child;

	if (!default_set_only(context) || !saved_golden(context, &saved))
		return;
	restore_params(context, &params);
	if (!TEST_REQUIRE(context, pipe(pipe_fds) == 0, "pipe: %s",
	    strerror(errno))) {
		saved_free(&saved);
		return;
	}
	child = fork();
	if (child == 0) {
		size_t done = 0;

		(void)close(pipe_fds[0]);
		while (done < saved.file.length) {
			ssize_t wrote = write(pipe_fds[1],
			    saved.file.bytes + done, saved.file.length - done);

			if (wrote <= 0)
				_exit(1);
			done += (size_t)wrote;
		}
		_exit(0);
	}
	(void)close(pipe_fds[1]);
	if (TEST_REQUIRE(context, child > 0, "fork: %s", strerror(errno)) &&
	    TEST_REQUIRE_STATUS(context, machine_restore_begin(pipe_fds[0],
	    FE_ROUTE_NATIVE_API, NULL, &restore, &carried, &error), CM2_OK,
	    &error)) {
		machine_drive_config(&config);
		TEST_CHECK(context, memcmp(carried, &config, sizeof(config)) ==
		    0, "the carried configuration is not the machine's");
		if (TEST_REQUIRE_STATUS(context, machine_restore_finish(restore,
		    &params, &r, &read, &error), CM2_OK, &error)) {
			TEST_CHECK(context, bcmp(&read, &saved.digest,
			    sizeof(read)) == 0, "the pipe's digest differs");
			TEST_CHECK_STATUS(context, machine_saved_differs(
			    saved.m, r, &root, &error), CM2_OK, &error);
			TEST_CHECK(context, root == NULL, "differs in %s",
			    root != NULL ? root : "");
			cm2_machine_destroy(r);
		}
	}
	(void)close(pipe_fds[0]);
	if (child > 0)
		(void)waitpid(child, &status, 0);

	/* The first step alone, then abandoned. */
	{
		int fd = fd_of(context, saved.file.bytes, saved.file.length);

		if (fd >= 0) {
			TEST_CHECK_STATUS(context, machine_restore_begin(fd,
			    FE_ROUTE_NATIVE_API, NULL, &restore, &carried,
			    &error), CM2_OK, &error);
			machine_restore_abandon(restore);
			(void)close(fd);
		}
	}
	saved_free(&saved);
}

/* A save that must fail with status and write nothing. */
static void
save_refused(test_context_t *context, const char *what, cm2_machine_t *m,
    fe_route_t route, cm2_status_t expected, const char *needle)
{
	cm2_error_t error;
	int fd;

	if ((fd = temp_fd(context)) < 0)
		return;
	cm2_error_clear(&error);
	TEST_CHECK_STATUS(context, machine_snapshot_write(m, route, fd, NULL,
	    &error), expected, &error);
	TEST_CHECK(context, strstr(error.message, needle) != NULL, "%s: \"%s\" "
	    "does not name \"%s\"", what, error.message, needle);
	TEST_CHECK(context, lseek(fd, 0, SEEK_END) == 0, "%s: a refused save "
	    "wrote bytes", what);
	(void)close(fd);
}

/*
 * A queued bundle that stops when drained, which no rest point holds:
 * the sequencer drains every bundle that may stop at the end of the slot
 * that issued it. Planted below the sequencer, a LOADA of flag 4, which
 * is reserved and stops the array [BETA p. 5], breaks that bound, and
 * the save's drain reports it as an internal error rather than as a
 * stopped machine.
 */
static void
save_refused_internal(test_context_t *context, cm2_machine_t *m)
{
	cm2_array_issued_t issued;
	cm2_bundle_t reserved;
	cm2_error_t error;

	bzero(&reserved, sizeof(reserved));
	reserved.clocked = 1;
	reserved.section[0].fields.cm_op = ARRAY_OP_LOADA;
	reserved.section[0].fields.instr = instr_put(0, INSTR_LOADA_FLAGR, 4);
	if (!TEST_REQUIRE_STATUS(context, cm2_array_issue(machine_array(m),
	    &reserved, &issued, &error), CM2_OK, &error))
		return;
	if (!TEST_REQUIRE(context, issued.may_stop, "the planted LOADA of "
	    "flag 4 cannot stop"))
		return;
	save_refused(context, "a queued stopping bundle", m,
	    FE_ROUTE_NATIVE_API, CM2_ERR_INTERNAL, "may stop");
}

/*
 * The saves refused before anything is written: the user-mode route,
 * which has no snapshots; a full-system snapshot of a native stream; a
 * stream that has not begun; a run that has ended in a stop; a write
 * error, which is the descriptor's; and a queued bundle that stops when
 * drained (save_refused_internal()).
 */
static void
test_save_refusals(test_context_t *context)
{
	cm2_machine_params_t params;
	cm2_machine_reply_t reply;
	cm2_machine_run_t run;
	cm2_config_t config;
	fe_funnel_t *funnel;
	cm2_machine_t *m;
	cm2_error_t error;
	int fds[2];

	if (!default_set_only(context))
		return;
	machine_drive_config(&config);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    &m, &error), CM2_OK, &error))
		return;
	save_refused(context, "user mode", m, FE_ROUTE_USER_MODE,
	    CM2_ERR_UNSUPPORTED, "user-mode route has no snapshots");
	save_refused(context, "full system", m, FE_ROUTE_FULL_SYSTEM,
	    CM2_ERR_INVALID, "route");
	/* A pipe's read end refuses writes with EBADF, raising no signal. */
	if (TEST_REQUIRE(context, pipe(fds) == 0, "pipe")) {
		TEST_CHECK_STATUS(context, cm2_machine_save(m, fds[0], NULL,
		    &error), CM2_ERR_IO, &error);
		(void)close(fds[0]);
		(void)close(fds[1]);
	}
	cm2_machine_destroy(m);

	if (TEST_REQUIRE_STATUS(context, machine_create_unbegun(&config,
	    &params, &m, &funnel, &error), CM2_OK, &error)) {
		save_refused(context, "not begun", m, FE_ROUTE_NATIVE_API,
		    CM2_ERR_INVALID, "has not begun");
		cm2_machine_destroy(m);
	}

	/* A trace allowance that runs out ends the run in a stop. */
	params.limits.limit[CM2_RESOURCE_TRACE_BYTES] = 2000;
	if (TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    &m, &error), CM2_OK, &error)) {
		for (int i = 0; i < 200; i++) {
			(void)cm2_machine_read(m, 0, MACHINE_DRIVE_CSR, &reply,
			    &error);
			(void)cm2_machine_run(m, 100, &run, &error);
		}
		save_refused(context, "ended", m, FE_ROUTE_NATIVE_API,
		    CM2_ERR_INVALID, "has ended");
		cm2_machine_destroy(m);
	}

	params.limits.limit[CM2_RESOURCE_TRACE_BYTES] = CM2_BUDGET_UNLIMITED;
	if (TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    &m, &error), CM2_OK, &error)) {
		save_refused_internal(context, m);
		cm2_machine_destroy(m);
	}
}

static uint32_t
le32_at(const file_bytes_t *file, size_t at)
{
	if (at + 4 > file->length)
		abort();
	return ((uint32_t)file->bytes[at] | (uint32_t)file->bytes[at + 1] << 8 |
	    (uint32_t)file->bytes[at + 2] << 16 |
	    (uint32_t)file->bytes[at + 3] << 24);
}

/*
 * The offset of section id's first data block's bytes in a snapshot this
 * test wrote; a file without the section stops the test.
 */
static size_t
payload_of(const file_bytes_t *file, uint32_t id)
{
	size_t at = SNAP_HEADER_BYTES;
	uint32_t length;

	for (;;) {
		uint32_t section = le32_at(file, at);

		at += SNAP_ID_BYTES;
		if (section == id)
			return (at + SNAP_LENGTH_BYTES);
		do {
			length = le32_at(file, at);
			at += SNAP_LENGTH_BYTES + length;
		} while (length != 0);
	}
}

static void
put_le(uint8_t *at, uint64_t value, unsigned int length)
{
	for (unsigned int i = 0; i < length; i++)
		at[i] = (uint8_t)(value >> (8 * i));
}

/* An edit of a copy of the golden snapshot, and what its restore says. */
typedef struct refusal {
	const char	*what;
	size_t		 offset;	/* SIZE_MAX: none */
	const uint8_t	*bytes;
	size_t		 length;
	cm2_status_t	 status;
	const char	*needle;
} refusal_t;

static void
restore_refused(test_context_t *context, const file_bytes_t *file,
    const refusal_t *refusal, fe_route_t route,
    const cm2_machine_restore_params_t *params)
{
	cm2_machine_t *m;
	cm2_error_t error;
	cm2_status_t status;
	uint8_t *copy;

	copy = malloc(file->length);
	if (!TEST_REQUIRE(context, copy != NULL, "no memory"))
		return;
	bcopy(file->bytes, copy, file->length);
	if (refusal->offset != SIZE_MAX)
		bcopy(refusal->bytes, copy + refusal->offset, refusal->length);
	cm2_error_clear(&error);
	status = restore_bytes(context, copy, file->length, route, NULL,
	    params, &m, &error);
	TEST_CHECK(context, status == refusal->status && m == NULL &&
	    strstr(error.message, refusal->needle) != NULL, "%s: status %d, "
	    "\"%s\", wanted %d naming \"%s\"", refusal->what, (int)status,
	    error.message, (int)refusal->status, refusal->needle);
	cm2_machine_destroy(m);
	free(copy);
}

/*
 * The header and the identity row, refused before anything is built:
 * the magic, the layout, the route, each rule of the carried text, the
 * hash, a version 0 and a flag byte other than 0 or 1.
 */
static void
test_restore_refusals_identity(test_context_t *context)
{
	static const uint8_t one = 1, two = 2, zero4[4] = { 0 };
	static const uint8_t x = 'x', q = 'Q';
	cm2_machine_restore_params_t params;
	saved_machine_t saved;
	uint8_t filled[CM2_CONFIG_TEXT_MAX], prefixed[CM2_CONFIG_TEXT_MAX];
	uint8_t flipped;
	size_t text_length;

	if (!default_set_only(context) || !saved_golden(context, &saved))
		return;
	restore_params(context, &params);
	text_length = strnlen((const char *)saved.file.bytes + IDENTITY_TEXT,
	    CM2_CONFIG_TEXT_MAX);
	memset(filled, 'x', sizeof(filled));
	bzero(prefixed, sizeof(prefixed));
	bcopy("# a comment\n", prefixed, 12);
	bcopy(saved.file.bytes + IDENTITY_TEXT, prefixed + 12,
	    text_length < CM2_CONFIG_TEXT_MAX - 13 ? text_length : 0);
	flipped = saved.file.bytes[HEADER_LAYOUT] ^ 1;
	{
		const refusal_t refusals[] = {
			{ "magic", 0, &x, 1, CM2_ERR_INVALID,
			    "not a cm2 machine snapshot" },
			{ "layout", HEADER_LAYOUT, &flipped, 1,
			    CM2_ERR_UNSUPPORTED, "take the snapshot again" },
			{ "route", HEADER_ROUTE, &one, 1, CM2_ERR_INVALID,
			    "route byte is 1" },
			{ "a byte after the text's NUL", IDENTITY_TEXT +
			    CM2_CONFIG_TEXT_MAX - 1, &x, 1, CM2_ERR_INVALID,
			    "nonzero byte follows" },
			{ "a text filling its field", IDENTITY_TEXT, filled,
			    sizeof(filled), CM2_ERR_INVALID, "leaving no NUL" },
			{ "a text that does not parse", IDENTITY_TEXT, &q, 1,
			    CM2_ERR_INVALID, "does not parse" },
			{ "a text with a comment", IDENTITY_TEXT, prefixed,
			    sizeof(prefixed), CM2_ERR_INVALID,
			    "not canonical" },
			{ "another hash", IDENTITY_PAYLOAD, &x, 1,
			    CM2_ERR_INVALID, "configuration hash is not" },
			{ "version 0", IDENTITY_COST_MODEL, zero4, 4,
			    CM2_ERR_INVALID, "no cost model" },
			{ "strict 2", IDENTITY_STRICT, &two, 1,
			    CM2_ERR_INVALID, "strict" },
		};

		for (size_t i = 0; i < CM2_NITEMS(refusals); i++)
			restore_refused(context, &saved.file, &refusals[i],
			    FE_ROUTE_NATIVE_API, &params);
	}
	{
		const refusal_t user_mode = { "user mode", SIZE_MAX, NULL, 0,
		    CM2_ERR_UNSUPPORTED, "has no snapshots" };

		restore_refused(context, &saved.file, &user_mode,
		    FE_ROUTE_USER_MODE, &params);
	}
	saved_free(&saved);
}

/*
 * The build and the rows after it: a cost model the build lacks, another
 * EEPROM input, a total above the restoring run's limit, the funnel's
 * rules, the timing row's check against T, the array's runs, the machine
 * row's record and its relation with the array's cycles, a refusal from
 * the sequencer's and from the FEBI's form, a cut file and a byte after
 * the last section.
 */
static void
test_restore_refusals_rows(test_context_t *context)
{
	static const uint8_t big[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	    0xff, 0x0f };
	static const uint8_t one = 1, two = 2, cost99[4] = { 99 };
	static cm2_febi_eeprom_image_t image;
	cm2_machine_restore_params_t params, other;
	saved_machine_t saved;
	size_t funnel, timing, array, machine, sequencer, febi;
	uint8_t unknown_id[4], late_start[8], cycle_2_62[8], filled[64];
	uint64_t next_start;
	file_bytes_t cut, longer;
	cm2_machine_t *m;
	cm2_error_t error;

	if (!default_set_only(context) || !saved_golden(context, &saved))
		return;
	restore_params(context, &params);
	funnel = payload_of(&saved.file, 2);
	timing = payload_of(&saved.file, 3);
	array = payload_of(&saved.file, 4);
	machine = payload_of(&saved.file, 5);
	sequencer = payload_of(&saved.file, 6);
	febi = payload_of(&saved.file, 7);
	/* The record's first entry: an identifier no registry holds. */
	put_le(unknown_id, 1, 2);
	put_le(unknown_id + 2, 0xffff, 2);
	/* The golden record's tenth entry, inference 75 at cycle 2,092. */
	put_le(cycle_2_62, UINT64_C(1) << 62, 8);
	memset(filled, 0xff, sizeof(filled));
	/* A next slot 2^40 ticks past the saved one, far below the bound. */
	next_start = 0;
	for (unsigned int i = 0; i < 8; i++)
		next_start |= (uint64_t)saved.file.bytes[timing + i] << (8 * i);
	put_le(late_start, next_start + (UINT64_C(1) << 40), 8);
	{
		const refusal_t refusals[] = {
			{ "cost model 99", IDENTITY_COST_MODEL, cost99, 4,
			    CM2_ERR_UNSUPPORTED, "99" },
			{ "completion after reply", funnel +
			    FUNNEL_LAST_COMPLETION, big, 8, CM2_ERR_INVALID,
			    "which no rest point has" },
			{ "credit with posting off", funnel + FUNNEL_CREDIT,
			    &one, 1, CM2_ERR_INVALID, "while posting is false" },
			{ "start after the times", funnel + FUNNEL_START, big,
			    8, CM2_ERR_INVALID, "before start_ns" },
			{ "posting 2", funnel + FUNNEL_POSTING, cost99, 1,
			    CM2_ERR_INVALID, "posting" },
			{ "the next slot past T", timing, late_start, 8,
			    CM2_ERR_INVALID, "the first tick at the snapshot's "
			    "time plus the longest slot" },
			{ "a skip past the walk", array, big, 8,
			    CM2_ERR_INVALID, "past the walk" },
			{ "an unknown inference", machine + RECORD, unknown_id,
			    4, CM2_ERR_INVALID, "snapshot root machine" },
			{ "an inference after the array's cycles", machine +
			    RECORD + 2 + 9 * ENTRY + 2, cycle_2_62, 8,
			    CM2_ERR_INVALID, "after the array's cycle count" },
			{ "a sequencer flag of 2", sequencer + SEQ_FIRST_FLAG,
			    &two, 1, CM2_ERR_INVALID,
			    "snapshot root sequencer: " },
			{ "a FEBI form of ones", febi, filled, sizeof(filled),
			    CM2_ERR_INVALID, "snapshot root febi: " },
		};

		for (size_t i = 0; i < CM2_NITEMS(refusals); i++)
			restore_refused(context, &saved.file, &refusals[i],
			    FE_ROUTE_NATIVE_API, &params);
	}

	/* Another EEPROM input, refused when the build is checked. */
	memset(image.bytes, 0x5a, sizeof(image.bytes));
	cm2_sha256(image.bytes, sizeof(image.bytes), context->fastpaths,
	    &image.digest);
	other = params;
	other.febi_eeprom = &image;
	TEST_CHECK_STATUS(context, restore_bytes(context, saved.file.bytes,
	    saved.file.length, FE_ROUTE_NATIVE_API, NULL, &other, &m, &error),
	    CM2_ERR_MISMATCH, &error);
	TEST_CHECK(context, m == NULL && strstr(error.message, "EEPROM") !=
	    NULL, "another EEPROM: %s", error.message);

	/* A limit below the snapshot's microcycles. */
	other = params;
	other.limits.limit[CM2_RESOURCE_MICROCYCLES] = 1;
	TEST_CHECK_STATUS(context, restore_bytes(context, saved.file.bytes,
	    saved.file.length, FE_ROUTE_NATIVE_API, NULL, &other, &m, &error),
	    CM2_ERR_BUDGET, &error);
	TEST_CHECK(context, m == NULL, "a machine above its limit was built");

	/* Cut inside the array's section, and one byte too many. */
	cut.bytes = saved.file.bytes;
	cut.length = array + SNAP_BLOCK_MAX / 2;
	TEST_CHECK_STATUS(context, restore_bytes(context, cut.bytes,
	    cut.length, FE_ROUTE_NATIVE_API, NULL, &params, &m, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK(context, m == NULL, "a cut snapshot was restored");
	longer.bytes = realloc(saved.file.bytes, saved.file.length + 1);
	if (TEST_REQUIRE(context, longer.bytes != NULL, "no memory")) {
		saved.file.bytes = longer.bytes;
		longer.bytes[saved.file.length] = 0;
		longer.length = saved.file.length + 1;
		TEST_CHECK_STATUS(context, restore_bytes(context, longer.bytes,
		    longer.length, FE_ROUTE_NATIVE_API, NULL, &params, &m,
		    &error), CM2_ERR_INVALID, &error);
		TEST_CHECK(context, m == NULL && strstr(error.message,
		    "after the last section") != NULL, "a trailing byte: %s",
		    error.message);
	}
	saved_free(&saved);
}

/*
 * A halted core whose section holds pending error lines that the saved
 * record leaves out, which is what an edit that deletes the record's
 * halted-section-unclocked entry leaves. The restore's halt sample
 * exercises the inference again, so once every row has restored, the
 * machine's record differs from the one the file carries, and the
 * restore is refused. In a strict run the sample stops the run, which
 * the sequencer's row refuses first. No program of the test's own
 * raises error lines, so the live machine plants them after the halt.
 */
static void
test_restore_refusals_halt_sample(test_context_t *context)
{
	static const uint8_t one = 1;
	static const refusal_t refusals[] = {
		{ "a record without the halt sample's entry", SIZE_MAX, NULL, 0,
		    CM2_ERR_INVALID, "leaves out halted-section-unclocked" },
		{ "a halt sample in a strict run", IDENTITY_STRICT, &one, 1,
		    CM2_ERR_INVALID, "halt sample stops the strict run" },
	};
	cm2_machine_restore_params_t params;
	cm2_inference_record_t record;
	saved_machine_t saved;
	cm2_array_item_t item;
	cm2_error_t error;

	if (!default_set_only(context))
		return;
	bzero(&saved, sizeof(saved));
	if (!golden_machine(context, &saved.m))
		return;
	if (!TEST_REQUIRE_STATUS(context, machine_drive_halt(
	    machine_drive_native_write, saved.m, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context,
	    seq_running_mask(machine_seq(saved.m)) == 0,
	    "the halting pulse left a core running")) {
		cm2_machine_destroy(saved.m);
		return;
	}
	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_PIPELINE;
	item.field = CM2_ARRAY_PIPELINE_OUTPUTS;
	for (item.entry = 0; item.entry < CM2_ARRAY_PIPELINE_RDATA_ENTRY;
	    item.entry++) {
		if (!TEST_REQUIRE_STATUS(context,
		    cm2_array_restore(machine_array(saved.m), &item,
		    CM2_ARRAY_OUTPUTS_PACK(0, 1, 0, 0, 0, 0), &error), CM2_OK,
		    &error)) {
			cm2_machine_destroy(saved.m);
			return;
		}
	}
	if (!TEST_REQUIRE_STATUS(context, machine_inferences(saved.m,
	    &record, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context, !cm2_inference_exercised(&record,
	    CM2_INFERENCE_HALTED_SECTION_UNCLOCKED, NULL),
	    "the golden run exercised halted-section-unclocked") ||
	    !save_to_memory(context, saved.m, &saved.file, &saved.digest)) {
		cm2_machine_destroy(saved.m);
		return;
	}
	restore_params(context, &params);
	for (size_t i = 0; i < CM2_NITEMS(refusals); i++)
		restore_refused(context, &saved.file, &refusals[i],
		    FE_ROUTE_NATIVE_API, &params);
	saved_free(&saved);
}

/* The partition of 16,384 processors on two sequencers. */
static const cm2_partition_t partition_16k_2 = { 16384, 2 };

/* Modeled time for the copy loop to copy every word pushed. */
#define COPY_NS			UINT64_C(2000000)

/* The i-th word pushed through the copy loop. */
static uint32_t
copy_word(uint32_t i)
{
	return (0x9e3779b9u * (i + 1));
}

/*
 * A 16,384/2 machine whose two sequencers run the copy loop in one group,
 * R0 0, and have each copied count words from the input FIFO to the
 * output FIFO, which then holds them all. False, with *m NULL, after a
 * failed check.
 */
static bool
copying_pair(test_context_t *context, uint32_t count, cm2_machine_t **m)
{
	cm2_machine_params_t params;
	seq_loops_program_t program;
	cm2_machine_run_t run;
	cm2_config_t config;
	cm2_error_t error;

	machine_drive_partition_config(&config, &partition_16k_2);
	machine_drive_params(&params, context->fastpaths, MICROCYCLES);
	*m = NULL;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    m, &error), CM2_OK, &error))
		return (false);

	machine_script_copy_loop(&program);
	if (!TEST_REQUIRE_STATUS(context, machine_drive_load(*m, &program,
	    &error), CM2_OK, &error))
		goto fail;
	for (uint32_t i = 0; i < count; i++) {
		if (!TEST_REQUIRE_STATUS(context, machine_drive_write(*m,
		    MACHINE_DRIVE_FIFO, copy_word(i), &error), CM2_OK, &error))
			goto fail;
	}
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_run(*m, COPY_NS, &run,
	    &error), CM2_OK, &error))
		goto fail;
	if (!TEST_REQUIRE(context, run == CM2_MACHINE_REACHED, "the copy "
	    "loop stopped"))
		goto fail;

	for (uint32_t x = 0; x < partition_16k_2.sequencers; x++) {
		uint64_t held = machine_inspect_register(context, *m, x,
		    "ofifo-count", 0);

		if (!TEST_REQUIRE(context, held == count, "sequencer %u holds "
		    "%llu output words, expected %u", x,
		    (unsigned long long)held, count))
			goto fail;
	}
	return (true);

fail:
	cm2_machine_destroy(*m);
	*m = NULL;
	return (false);
}

/*
 * Two sequencers in groups of their own whose output FIFOs hold different
 * counts, in a snapshot edited so that R0 joins them, are refused: a
 * group holds only sequencers in step. The live machine parks sequencer
 * 1 and pops sequencer 0's one output word, a state no R0 write that
 * joins them could leave, and the edit sets R0, the first word of the
 * FEBI form, to 0, which puts both in host 0's write group.
 */
static void
test_restore_refusals_unequal_fifos(test_context_t *context)
{
	static const uint8_t joined[4] = { 0 };
	cm2_machine_restore_params_t params;
	cm2_machine_reply_t reply;
	cm2_sha256_digest_t digest;
	file_bytes_t file = { 0 };
	uint64_t held_0, held_1;
	cm2_machine_t *m;
	cm2_error_t error;
	size_t febi;

	if (!default_set_only(context) || !copying_pair(context, 1, &m))
		return;
	if (!TEST_REQUIRE_STATUS(context, machine_drive_park(
	    machine_drive_native_write, m, 0x2, &error), CM2_OK, &error))
		goto out;
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_read(m, 0,
	    MACHINE_DRIVE_FIFO, &reply, &error), CM2_OK, &error))
		goto out;
	TEST_CHECK(context, reply.bus == CM2_MACHINE_BUS_OK &&
	    reply.value == copy_word(0), "the pop gave 0x%08x, bus %u",
	    reply.value, reply.bus);
	held_0 = machine_inspect_register(context, m, 0, "ofifo-count", 0);
	held_1 = machine_inspect_register(context, m, 1, "ofifo-count", 0);
	TEST_CHECK(context, held_0 == 0 && held_1 == 1, "after the pop the "
	    "output FIFOs hold %llu and %llu words, expected 0 and 1",
	    (unsigned long long)held_0, (unsigned long long)held_1);
	if (!save_to_memory(context, m, &file, &digest))
		goto out;

	febi = payload_of(&file, 7);
	if (TEST_REQUIRE(context, le32_at(&file, febi) ==
	    machine_drive_r0_parked(0x2), "the FEBI form does not begin with "
	    "the parking R0")) {
		const refusal_t refusal = { "R0 joining unequal output FIFOs",
		    febi, joined, sizeof(joined), CM2_ERR_INVALID,
		    "R0's route joins sequencers 0x03, which are not in step" };

		restore_params(context, &params);
		restore_refused(context, &file, &refusal, FE_ROUTE_NATIVE_API,
		    &params);
	}
out:
	free(file.bytes);
	cm2_machine_destroy(m);
}

/*
 * Two sequencers in one group, alike but for a pending output word, in a
 * snapshot edited to give sequencer 1 one, are refused: the pending word
 * is part of what a group must agree on. Both output FIFOs are full, so
 * a pending word passes the sequencer's own relations. The edit's place
 * in the sequencer's form is found by encoding the form twice, before
 * and after the change, through tests/support/seq_form.c; it lies in the
 * form's first block, which holds every core's registers.
 */
static void
test_restore_refusals_pending_word(test_context_t *context)
{
	cm2_machine_restore_params_t params;
	seq_form_bytes_t original = { 0 }, edited = { 0 };
	cm2_sha256_digest_t digest;
	file_bytes_t file = { 0 };
	size_t sequencer, block, at;
	seq_form_t *form;
	cm2_machine_t *m;

	if (!default_set_only(context) ||
	    !copying_pair(context, SEQ_FIFO_DEPTH, &m))
		return;
	if (!save_to_memory(context, m, &file, &digest))
		goto out;

	form = seq_form_take(machine_seq(m));
	seq_form_encode(form, &original);
	form->core[1].ofifo_pending_valid = true;
	seq_form_encode(form, &edited);
	seq_form_free(form);

	sequencer = payload_of(&file, 6);
	block = le32_at(&file, sequencer - SNAP_LENGTH_BYTES);
	if (!TEST_REQUIRE(context, sequencer + block <= file.length &&
	    original.length >= block && edited.length == original.length &&
	    bcmp(original.bytes, file.bytes + sequencer, block) == 0,
	    "the snapshot's first sequencer block is not the saved form's"))
		goto out;
	for (at = 0; at < block && original.bytes[at] == edited.bytes[at];
	    at++)
		;
	if (!TEST_REQUIRE(context, at < block, "the pending flag lies past "
	    "the form's first block"))
		goto out;
	{
		const refusal_t refusal = { "a pending word on one member",
		    sequencer + at, edited.bytes + at, 1, CM2_ERR_INVALID,
		    "sequencer 0 and sequencer 1 differ in "
		    "ofifo_pending_valid" };

		restore_params(context, &params);
		restore_refused(context, &file, &refusal, FE_ROUTE_NATIVE_API,
		    &params);
	}
out:
	seq_form_bytes_free(&original);
	seq_form_bytes_free(&edited);
	free(file.bytes);
	cm2_machine_destroy(m);
}

static const test_case_t cases[] = {
	TEST_CASE(test_snapshot_layout),
	TEST_CASE(test_golden_snapshot),
	TEST_CASE(test_totals),
	TEST_CASE(test_identity_configuration),
	TEST_CASE(test_identity_steps),
	TEST_CASE(test_save_refusals),
	TEST_CASE(test_restore_refusals_identity),
	TEST_CASE(test_restore_refusals_rows),
	TEST_CASE(test_restore_refusals_halt_sample),
	TEST_CASE(test_restore_refusals_unequal_fifos),
	TEST_CASE(test_restore_refusals_pending_word),
};

int
main(void)
{
	return (test_main("snapshot", cases, CM2_NITEMS(cases)));
}

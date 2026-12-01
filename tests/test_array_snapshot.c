/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The snapshot's array root (src/array/snapshot.c; design-snapshot.md
 * 5.4, 11.2) on the engine-test machines of src/array/generator.h,
 * which model the router and, in some shapes, SPRINT, and in one case
 * the I/O system with a board and without one:
 *
 *  - the writer's bytes equal an encoding the test makes itself from the
 *    canonical walk by the runs line's rules: skip exactly the zero
 *    elements, values in whole little-endian bytes, every run as long as
 *    it can be up to the run cap, then each declared part's form after a
 *    four-byte length;
 *  - the reader restores those bytes into a fresh machine of the shape to
 *    a canonical state and parts equal to the original's, and a machine
 *    restored in the middle of a framebuffer read transfer continues it
 *    as the original does;
 *  - every refusal of the reader: a run past the walk, one whose count
 *    passes what its skip leaves near 2^64, an empty run, a payload that
 *    ends inside the walk, a value wider than its field, a part's length
 *    above its bound, a part's refusal, and bytes after the last part.
 *
 * The root travels in a one-section container, as in a snapshot.
 */

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/array.h>
#include <cm2/error.h>
#include <cm2/sha256.h>

#include "array/array_impl.h"
#include "array/generator.h"
#include "array/part.h"
#include "array/snapshot.h"
#include "core/schema.h"
#include "io/fb_picture.h"
#include "io/io.h"
#include "io/io_impl.h"
#include "snap/snap.h"
#include "harness.h"

/* The array root's id in the machine's table (design-snapshot.md 5.3). */
#define ARRAY_ROOT_ID	4

/* Random shapes per fast-path set, and the legal bundles each runs. */
#define SHAPES		6
#define STREAM_BUNDLES	200

/* A growing byte buffer, a schema writer's sink. */
typedef struct bytes {
	uint8_t	*data;
	size_t	 length;
	size_t	 size;
	bool	 failed;
} bytes_t;

static void
bytes_sink(void *self, const uint8_t *data, size_t length)
{
	bytes_t *b = self;
	uint8_t *grown;
	size_t size;

	if (b->failed)
		return;
	if (length > b->size - b->length) {
		size = b->size == 0 ? 4096 : b->size;
		while (length > size - b->length)
			size *= 2;
		grown = realloc(b->data, size);
		if (grown == NULL) {
			b->failed = true;
			return;
		}
		b->data = grown;
		b->size = size;
	}
	bcopy(data, b->data + b->length, length);
	b->length += length;
}

static void
put_le(bytes_t *b, uint64_t value, unsigned int length)
{
	uint8_t le[8];

	for (unsigned int i = 0; i < length; i++)
		le[i] = (uint8_t)(value >> (8 * i));
	bytes_sink(b, le, length);
}

/* The test's own encoding of the walk: the runs line's rules. */
typedef struct expected_runs {
	bytes_t		 out;
	uint64_t	 skip;
	uint64_t	 count;
	bytes_t		 values;
	uint64_t	 full_runs;	/* runs of exactly the cap */
} expected_runs_t;

static void
expected_flush(expected_runs_t *e)
{
	put_le(&e->out, e->skip, 8);
	put_le(&e->out, e->count, 8);
	bytes_sink(&e->out, e->values.data, e->values.length);
	if (e->count == ARRAY_SNAP_RUN_MAX)
		e->full_runs++;
	e->skip = 0;
	e->count = 0;
	e->values.length = 0;
}

static bool
expected_visit(void *self, const cm2_array_item_t *item, uint64_t value)
{
	expected_runs_t *e = self;
	unsigned int width = cm2_array_field_info(item->kind,
	    item->field)->width;

	if (value == 0) {
		if (e->count > 0)
			expected_flush(e);
		e->skip++;
		return (true);
	}
	if (e->count == ARRAY_SNAP_RUN_MAX)
		expected_flush(e);
	put_le(&e->values, value, (width + 7) / 8);
	e->count++;
	return (true);
}

/*
 * The root's payload as the test encodes it: the runs, then each
 * declared part's form after its length.
 */
static bool
expected_payload(array_gen_machine_t *m, bytes_t *out, uint64_t *full_runs)
{
	expected_runs_t e;

	bzero(&e, sizeof(e));
	(void)array_canonical_state(m->array, expected_visit, &e, 0);
	if (e.count > 0 || e.skip > 0)
		expected_flush(&e);
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const cm2_array_part_ops_t *ops = m->params.part_ops[p];
		bytes_t form = { 0 };
		cm2_schema_writer_t writer = { bytes_sink, &form };
		const void *self;

		if (m->params.part_state[p] != CM2_ARRAY_PART_MODELED ||
		    ops == NULL || ops->encode == NULL)
			continue;
		self = array_part_settled(m->array, (cm2_array_part_t)p);
		ops->encode(self, &writer);
		put_le(&e.out, form.length, ARRAY_SNAP_PART_LENGTH_BYTES);
		bytes_sink(&e.out, form.data, form.length);
		free(form.data);
	}
	free(e.values.data);
	*out = e.out;
	*full_runs = e.full_runs;
	return (!out->failed);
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

static void
test_layout_digest(cm2_sha256_digest_t *layout)
{
	memset(layout->bytes, 0xa4, sizeof(layout->bytes));
}

/* A container, at offset 0 of the returned descriptor, of one section. */
static int
container_of(test_context_t *context, const uint8_t *payload, size_t length)
{
	cm2_sha256_digest_t layout;
	snap_writer_t *w;
	cm2_error_t error;
	int fd;

	test_layout_digest(&layout);
	if ((fd = temp_fd(context)) < 0)
		return (-1);
	if (!TEST_REQUIRE_STATUS(context, snap_write_begin(fd, 3, &layout,
	    context->fastpaths, &w, &error), CM2_OK, &error)) {
		(void)close(fd);
		return (-1);
	}
	snap_section_begin(w, ARRAY_ROOT_ID);
	cm2_schema_put_bytes(snap_section_sink(w), payload, length);
	snap_section_end(w);
	if (!TEST_REQUIRE_STATUS(context, snap_write_end(w, NULL, &error),
	    CM2_OK, &error) || lseek(fd, 0, SEEK_SET) != 0) {
		(void)close(fd);
		return (-1);
	}
	return (fd);
}

/*
 * Read the one-section container at fd into the array root of m; the
 * status, with the reader freed whatever happened.
 */
static cm2_status_t
read_root(test_context_t *context, int fd, array_gen_machine_t *m,
    cm2_error_t *error)
{
	cm2_sha256_digest_t layout;
	snap_reader_t *r;
	cm2_status_t status;
	uint8_t route;

	test_layout_digest(&layout);
	status = snap_read_begin(fd, &layout, context->fastpaths, &r, &route,
	    error);
	if (status != CM2_OK)
		return (status);
	status = snap_section_open(r, ARRAY_ROOT_ID, error);
	if (status == CM2_OK)
		status = array_snapshot_read(m->array, r, error);
	if (status != CM2_OK) {
		snap_read_free(r);
		return (status);
	}
	return (snap_read_end(r, NULL, error));
}

static void
restore_one(void *self, const cm2_array_item_t *item, uint64_t value)
{
	array_gen_machine_t *m = self;

	(void)cm2_array_restore(m->array, item, value, NULL);
}

/*
 * A machine of shape, with SPRINT where sprint asks and the shape allows,
 * else without.
 */
static bool
create(test_context_t *context, array_gen_machine_t *m,
    const array_gen_shape_t *shape, bool sprint)
{
	cm2_error_t error;

	if (sprint && array_gen_machine_create_sprint(m, shape,
	    CM2_SPRINT_VERSION_1, context->fastpaths, &error) == CM2_OK)
		return (true);
	return (TEST_REQUIRE_STATUS(context, array_gen_machine_create(m, shape,
	    context->fastpaths, &error), CM2_OK, &error));
}

/* Whether every declared part of a and b is in the same state. */
static bool
parts_differ(array_gen_machine_t *a, array_gen_machine_t *b, char *why,
    size_t size)
{
	cm2_schema_difference_t difference;

	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const cm2_array_part_ops_t *ops = a->params.part_ops[p];

		if (a->params.part_state[p] != CM2_ARRAY_PART_MODELED ||
		    ops == NULL || ops->differs == NULL)
			continue;
		if (ops->differs(array_part_settled(a->array,
		    (cm2_array_part_t)p), array_part_settled(b->array,
		    (cm2_array_part_t)p), &difference)) {
			(void)snprintf(why, size, "part %s differs at %s",
			    cm2_array_part_name((cm2_array_part_t)p),
			    difference.path);
			return (true);
		}
	}
	return (false);
}

/*
 * A machine of a random shape, in a random initial state after a run of
 * legal bundles: its root's bytes equal the test's encoding, and a fresh
 * machine of the shape restored from them has its canonical state and
 * parts. Built memory sizes give some shapes more consecutive nonzero
 * check bits than the run cap, so runs of exactly the cap are met.
 */
static void
round_trip(test_context_t *context, uint64_t seed, uint64_t *full_runs,
    int *with_sprint)
{
	array_gen_machine_t from, to;
	array_gen_stream_t stream;
	array_gen_random_t random;
	array_gen_shape_t shape;
	array_gen_rows_t rows;
	cm2_array_issued_t issued;
	cm2_array_view_t view;
	bytes_t written = { 0 }, expected = { 0 };
	cm2_schema_writer_t writer = { bytes_sink, &written };
	char why[CM2_ERROR_MESSAGE_MAX];
	cm2_status_t status;
	cm2_error_t error;
	uint64_t full = 0;
	bool sprint;
	int fd;

	array_gen_seed(&random, seed);
	array_gen_shape(&random, &shape);
	sprint = array_gen_one_in(&random, 2);
	if (!create(context, &from, &shape, sprint))
		return;
	if (!create(context, &to, &shape, sprint)) {
		array_gen_machine_destroy(&from);
		return;
	}
	array_gen_stream_init(&stream, &shape, array_gen_next(&random), true);
	array_gen_initial_state(&stream, restore_one, &from);
	for (int b = 0; b < STREAM_BUNDLES; b++) {
		cm2_bundle_t bundle;

		array_gen_bundle(&stream, &bundle);
		if (cm2_array_issue(from.array, &bundle, &issued, &error) !=
		    CM2_OK || issued.run != CM2_ARRAY_RUNNING)
			break;
	}
	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(from.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		goto out;

	TEST_CHECK_STATUS(context, array_snapshot_write(from.array, &writer,
	    &error), CM2_OK, &error);
	if (!TEST_REQUIRE(context, !written.failed && expected_payload(&from,
	    &expected, &full), "seed 0x%" PRIx64 ": out of memory", seed))
		goto out;
	TEST_CHECK(context, written.length == expected.length &&
	    memcmp(written.data, expected.data, written.length) == 0,
	    "seed 0x%" PRIx64 ": the root's %zu bytes are not the runs "
	    "line's %zu", seed, written.length, expected.length);
	*full_runs += full;
	if (from.params.part_state[CM2_ARRAY_PART_SPRINT] ==
	    CM2_ARRAY_PART_MODELED)
		(*with_sprint)++;

	fd = container_of(context, written.data, written.length);
	if (fd < 0)
		goto out;
	status = read_root(context, fd, &to, &error);
	TEST_CHECK_STATUS(context, status, CM2_OK, &error);
	(void)close(fd);
	if (status != CM2_OK)
		goto out;
	/* The record is the machine root's, not the array's root's. */
	TEST_CHECK_STATUS(context, array_gen_copy_inferences(from.array,
	    to.array, &error), CM2_OK, &error);
	bzero(&rows, sizeof(rows));
	TEST_CHECK(context, !array_gen_differ(&from, &to, true, &rows, why,
	    sizeof(why)), "seed 0x%" PRIx64 ": the restored array differs: "
	    "%s", seed, why);
	TEST_CHECK(context, !parts_differ(&from, &to, why, sizeof(why)),
	    "seed 0x%" PRIx64 ": %s", seed, why);
out:
	free(written.data);
	free(expected.data);
	array_gen_machine_destroy(&from);
	array_gen_machine_destroy(&to);
}

static void
test_round_trip(test_context_t *context)
{
	uint64_t full_runs = 0;
	int with_sprint = 0;

	for (uint64_t s = 0; s < SHAPES; s++)
		round_trip(context, 0x5a9b0000u + s, &full_runs, &with_sprint);
	TEST_CHECK(context, with_sprint > 0, "no shape modeled SPRINT");
	/* One shape of a built memory size, whose check bits pass the cap. */
	{
		array_gen_machine_t m;
		array_gen_shape_t shape = { .processors = 32,
		    .memory_bits = 1u << 20, .sections = 1, .first_chip = 0,
		    .chip_kind = CM2_CHIP_BETA };
		bytes_t expected = { 0 };
		uint64_t full = 0;

		if (create(context, &m, &shape, false)) {
			if (TEST_REQUIRE(context, expected_payload(&m,
			    &expected, &full), "out of memory"))
				full_runs += full;
			free(expected.data);
			array_gen_machine_destroy(&m);
		}
	}
	TEST_CHECK(context, full_runs > 0, "no run reached the cap of %u",
	    ARRAY_SNAP_RUN_MAX);
}

/* The I/O tests' machine: one section of 8,192 processors. */
static const array_gen_shape_t io_shape = {
	.processors = 8192, .memory_bits = 64, .sections = 1,
	.chip_kind = CM2_CHIP_BETA,
};

/* The select of board 1 in backplane 1: bit 2 and number 1. */
#define IO_BOARD_SELECT		0x005u

/* Two machines of io_shape with the I/O configuration config. */
static bool
io_pair(test_context_t *context, const cm2_io_config_t *config,
    array_gen_machine_t *from, array_gen_machine_t *to)
{
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(from,
	    &io_shape, CM2_SPRINT_VERSION_2, config, context->fastpaths,
	    &error), CM2_OK, &error))
		return (false);
	if (!TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(to,
	    &io_shape, CM2_SPRINT_VERSION_2, config, context->fastpaths,
	    &error), CM2_OK, &error)) {
		array_gen_machine_destroy(from);
		return (false);
	}
	return (true);
}

/*
 * Issue one bundle of an I/O command to board 1 of backplane 1, with
 * the chips' operation op; true when the array is still running.
 */
static bool
io_issue(test_context_t *context, array_gen_machine_t *m, uint8_t code,
    uint32_t reg, uint16_t value, array_op_t op)
{
	cm2_bundle_t bundle;
	cm2_array_issued_t issued;
	cm2_error_t error;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = 1;
	cm2_bundle_set_one_group(&bundle);
	bundle.section[0].fields.cm_op = (uint8_t)op;
	bundle.section[0].fields.io_cntl = code;
	bundle.section[0].fields.io_select = IO_BOARD_SELECT;
	bundle.section[0].fields.maddr = reg;
	bundle.section[0].fields.instr = value;
	return (TEST_REQUIRE_STATUS(context, cm2_array_issue(m->array,
	    &bundle, &issued, &error), CM2_OK, &error) &&
	    TEST_REQUIRE(context, issued.run == CM2_ARRAY_RUNNING,
	    "IO-CNTL %u at register 0x%x stopped the array", code, reg));
}

/*
 * The transfer state a snapshot taken mid-transfer holds, over a picture
 * that is not uniform: the picture shown with the overlay, scan line 0's
 * entry at 0x1000 naming the red buffer's last block, and serial writes
 * of overlay plane 2, which shows white, in that block and past the
 * wrap in the first; then serial writes of plane 0 of the red buffer in
 * the same blocks; then a superword read transfer from the last block,
 * whose priming READ-BLOCK fetches the last block and wraps the address,
 * and whose second drives the lines with that block and fetches the
 * first. The board then holds an address past the end and a read pipe
 * of nonzero bytes, and the chips' lines are driven high and low.
 */
static bool
io_mid_transfer(test_context_t *context, array_gen_machine_t *m)
{
	/*
	 * IO-CNTL 2 is WRITE-REG and 3 READ-BLOCK; registers 0x00 SYSCNTL
	 * (0x801a video, display and the overlay shown without zoom), 0x20
	 * AUTOINC, 0x60 SCRATCH, 0x06 LOAD-START-POINTER, 0x01 XFERCNTL
	 * (0x04d0 a serial write of plane 2 of the overlay, 0x0400 of plane
	 * 0 of the red buffer, 0x083f a superword read of its eight planes),
	 * 0x05 START-ADDRESS, 0x04 WIDTH (0 for 65,536), 0x0a SET-XFER-GO
	 * and 0x57 VMEM-PORT.
	 */
	static const struct {
		uint8_t		code;
		uint32_t	reg;
		uint16_t	value;
	} commands[] = {
		{ 2, 0x00, 0x801a }, { 2, 0x20, 0x1000 }, { 2, 0x60, 0xffff },
		{ 2, 0x60, 0x03f0 }, { 2, 0x06, 0x1000 },
		{ 2, 0x01, 0x04d0 }, { 2, 0x05, 0xffff }, { 2, 0x04, 0x0000 },
		{ 2, 0x0a, 0x0000 }, { 2, 0x57, 0xf00f }, { 2, 0x57, 0x6a95 },
		{ 2, 0x57, 0x0ff0 }, { 2, 0x57, 0x9966 },
		{ 2, 0x01, 0x0400 }, { 2, 0x05, 0xffff }, { 2, 0x04, 0x0000 },
		{ 2, 0x0a, 0x0000 }, { 2, 0x57, 0xa5c3 }, { 2, 0x57, 0x3c5a },
		{ 2, 0x57, 0x0ff0 }, { 2, 0x57, 0x9966 },
		{ 2, 0x01, 0x083f }, { 2, 0x0a, 0x0000 },
		{ 3, 0x00, 0x0000 }, { 3, 0x00, 0x0000 },
	};

	for (size_t c = 0; c < CM2_NITEMS(commands); c++) {
		if (!io_issue(context, m, commands[c].code, commands[c].reg,
		    commands[c].value, ARRAY_OP_NOP))
			return (false);
	}
	return (true);
}

/*
 * Write from's array root, read it into to, and give to from's
 * inference record, which is the machine root's, not the array root's.
 * The root's bytes in *written, which the caller frees.
 */
static bool
io_restore(test_context_t *context, array_gen_machine_t *from,
    array_gen_machine_t *to, bytes_t *written)
{
	cm2_schema_writer_t writer = { bytes_sink, written };
	cm2_array_view_t view;
	cm2_status_t status;
	cm2_error_t error;
	int fd;

	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(from->array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, array_snapshot_write(from->array,
	    &writer, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE(context, !written->failed, "out of memory"))
		return (false);
	fd = container_of(context, written->data, written->length);
	if (fd < 0)
		return (false);
	status = read_root(context, fd, to, &error);
	(void)close(fd);
	return (TEST_REQUIRE_STATUS(context, status, CM2_OK, &error) &&
	    TEST_REQUIRE_STATUS(context, array_gen_copy_inferences(
	    from->array, to->array, &error), CM2_OK, &error));
}

/* Whether a and b differ in their array or their parts, with why. */
static bool
machines_differ(array_gen_machine_t *a, array_gen_machine_t *b, char *why,
    size_t size)
{
	array_gen_rows_t rows;

	bzero(&rows, sizeof(rows));
	return (array_gen_differ(a, b, true, &rows, why, size) ||
	    parts_differ(a, b, why, size));
}

/*
 * The I/O part's form travels in the root as every declared part's
 * does: on a machine with a board driven by register writes, the
 * root's bytes equal the test's encoding, with the part's form of
 * 8,520,513 bytes, and a fresh machine with the same board restored from
 * them has the same canonical state and parts; without a board the
 * part's form is two bytes.
 */
static void
test_io_round_trip(test_context_t *context)
{
	static const cm2_io_config_t boards[] = {
		{ true, 1, 1 }, { false, 0, 0 },
	};
	/* AUTOINC 0x400, two scratch words, SYSCNTL and the readback. */
	static const struct {
		uint32_t	reg;
		uint16_t	value;
	} writes[] = {
		{ 0x20, 0x0400 }, { 0x60, 0x1234 }, { 0x60, 0xfedc },
		{ 0x00, 0x8f18 }, { 0x30, 0xbeef },
	};

	for (size_t b = 0; b < CM2_NITEMS(boards); b++) {
		const size_t io_form = boards[b].framebuffer ? 8520513 : 2;
		array_gen_machine_t from, to;
		bytes_t written = { 0 }, expected = { 0 };
		char why[CM2_ERROR_MESSAGE_MAX];
		uint64_t full = 0;

		if (!io_pair(context, &boards[b], &from, &to))
			return;
		for (size_t w = 0; w < CM2_NITEMS(writes); w++) {
			if (!io_issue(context, &from, 2, writes[w].reg,
			    writes[w].value, ARRAY_OP_NOP))
				goto next;
		}
		if (!io_restore(context, &from, &to, &written) ||
		    !TEST_REQUIRE(context, expected_payload(&from, &expected,
		    &full), "out of memory"))
			goto next;
		TEST_CHECK(context, written.length == expected.length &&
		    memcmp(written.data, expected.data, written.length) == 0 &&
		    written.length > io_form + ARRAY_SNAP_PART_LENGTH_BYTES,
		    "board %zu: the root's %zu bytes are not the test's %zu",
		    b, written.length, expected.length);
		TEST_CHECK(context, !machines_differ(&from, &to, why,
		    sizeof(why)), "board %zu: the restored machine differs: "
		    "%s", b, why);
		TEST_CHECK(context, io_form != 2 || io_part_ops.max_bytes(
		    array_part_settled(to.array, CM2_ARRAY_PART_IO)) == 2,
		    "without a board the part's bound is not two bytes");
next:
		free(written.data);
		free(expected.data);
		array_gen_machine_destroy(&from);
		array_gen_machine_destroy(&to);
	}
}

/* m's picture, from its settled I/O part. */
static bool
io_render(test_context_t *context, array_gen_machine_t *m,
    cm2_picture_t *picture)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, io_picture_render(
	    array_part_settled(m->array, CM2_ARRAY_PART_IO), picture, &error),
	    CM2_OK, &error));
}

/* m's picture generation, from its settled I/O part. */
static uint64_t
io_generation(array_gen_machine_t *m)
{
	return (io_picture_generation(array_part_settled(m->array,
	    CM2_ARRAY_PART_IO)));
}

/* Whether two pictures have the same size and bytes. */
static bool
pictures_equal(const cm2_picture_t *a, const cm2_picture_t *b)
{
	return (a->width == b->width && a->height == b->height &&
	    memcmp(a->rgb, b->rgb, (size_t)3 * a->width * a->height) == 0);
}

/* Whether every pixel of a picture has pixel 0's colour. */
static bool
picture_uniform(const cm2_picture_t *picture)
{
	size_t pixels = (size_t)picture->width * picture->height;

	for (size_t i = 1; i < pixels; i++) {
		if (memcmp(picture->rgb + 3 * i, picture->rgb, 3) != 0)
			return (false);
	}
	return (true);
}

/*
 * A snapshot taken in the middle of a read transfer (io_mid_transfer())
 * restores a machine that continues it as the original does: after the
 * restore, and after a READ-BLOCK that drives the fetched block, a
 * LOADA that latches the lines and a READ-BLOCK past the wrap, the two
 * machines agree on the array and the board. The restored machine shows
 * the original's picture, which is not uniform, the restore advances
 * its generation by one, and the pictures still agree at the end.
 */
static void
test_io_mid_transfer(test_context_t *context)
{
	static const cm2_io_config_t board = { true, 1, 1 };
	static const struct {
		uint8_t		code;
		array_op_t	op;
	} continued[] = {
		{ 3, ARRAY_OP_NOP }, { 0, ARRAY_OP_LOADA }, { 3, ARRAY_OP_NOP },
	};
	array_gen_machine_t from, to;
	bytes_t written = { 0 };
	char why[CM2_ERROR_MESSAGE_MAX];
	cm2_picture_t shown = { .rgb = malloc(CM2_PICTURE_MAX_BYTES) };
	cm2_picture_t restored = { .rgb = malloc(CM2_PICTURE_MAX_BYTES) };
	const io_part_t *io;
	const fb_regs_t *regs;
	uint64_t generation;
	bool fetched = false;

	if (!TEST_REQUIRE(context, shown.rgb != NULL && restored.rgb != NULL,
	    "out of memory")) {
		free(shown.rgb);
		free(restored.rgb);
		return;
	}
	if (!io_pair(context, &board, &from, &to)) {
		free(shown.rgb);
		free(restored.rgb);
		return;
	}
	generation = io_generation(&to);
	if (!io_mid_transfer(context, &from) ||
	    !io_restore(context, &from, &to, &written))
		goto out;
	if (io_render(context, &from, &shown) &&
	    io_render(context, &to, &restored))
		TEST_CHECK(context, pictures_equal(&shown, &restored) &&
		    !picture_uniform(&shown), "the restored picture differs, "
		    "or the picture is uniform");
	TEST_CHECK(context, io_generation(&to) == generation + 1, "the "
	    "restore took the generation from %" PRIu64 " to %" PRIu64,
	    generation, io_generation(&to));
	/* The restore observed from, so its part is settled. */
	io = array_part_settled(from.array, CM2_ARRAY_PART_IO);
	regs = &io->board->regs;
	for (size_t i = 0; i < sizeof(regs->fetched); i++)
		fetched |= regs->fetched[i] != 0;
	if (!TEST_REQUIRE(context, regs->past_end && fetched, "the transfer "
	    "is not past the end with a nonzero pipe"))
		goto out;
	TEST_CHECK(context, !machines_differ(&from, &to, why, sizeof(why)),
	    "the restored machine differs: %s", why);
	for (size_t c = 0; c < CM2_NITEMS(continued); c++) {
		if (!io_issue(context, &from, continued[c].code, 0, 0,
		    continued[c].op) || !io_issue(context, &to,
		    continued[c].code, 0, 0, continued[c].op))
			goto out;
		if (!TEST_REQUIRE(context, !machines_differ(&from, &to, why,
		    sizeof(why)), "bundle %zu after the restore: %s", c, why))
			goto out;
	}
	if (io_render(context, &from, &shown) &&
	    io_render(context, &to, &restored))
		TEST_CHECK(context, pictures_equal(&shown, &restored),
		    "the continued pictures differ");
out:
	free(shown.rgb);
	free(restored.rgb);
	free(written.data);
	array_gen_machine_destroy(&from);
	array_gen_machine_destroy(&to);
}

/* The smallest machine, with the router, for the refusals. */
static bool
small_machine(test_context_t *context, array_gen_machine_t *m)
{
	array_gen_shape_t shape = { .processors = 32, .memory_bits = 64,
	    .sections = 1, .first_chip = 0, .chip_kind = CM2_CHIP_BETA };

	return (create(context, m, &shape, false));
}

/*
 * The first walk element whose field's width is not whole bytes, and
 * the position a refusal of its value names.
 */
typedef struct narrow {
	uint64_t	index;
	uint64_t	seen;
	unsigned int	width;
	char		position[96];
	bool		found;
} narrow_t;

static bool
find_narrow(void *self, const cm2_array_item_t *item, uint64_t value)
{
	narrow_t *n = self;
	unsigned int width = cm2_array_field_info(item->kind,
	    item->field)->width;

	(void)value;
	if (width % 8 != 0) {
		n->index = n->seen;
		n->width = width;
		(void)snprintf(n->position, sizeof(n->position), "chip %u row "
		    "%u section %u entry %u: ", (unsigned int)item->chip,
		    (unsigned int)item->row, (unsigned int)item->section,
		    (unsigned int)item->entry);
		n->found = true;
		return (false);
	}
	n->seen++;
	return (true);
}

/* The router's form on a fresh machine, and its bound. */
static void
router_form(array_gen_machine_t *m, bytes_t *form, size_t *bound)
{
	const cm2_array_part_ops_t *ops =
	    m->params.part_ops[CM2_ARRAY_PART_ROUTER];
	cm2_schema_writer_t writer = { bytes_sink, form };
	const void *self = array_part_settled(m->array, CM2_ARRAY_PART_ROUTER);

	ops->encode(self, &writer);
	*bound = ops->max_bytes(self);
}

/*
 * Restore a payload into a fresh small machine and require status, with
 * the message holding needle.
 */
static void
refused(test_context_t *context, const char *what, const bytes_t *payload,
    cm2_status_t expected, const char *needle)
{
	array_gen_machine_t m;
	cm2_error_t error;
	cm2_status_t status;
	int fd;

	if (!TEST_REQUIRE(context, !payload->failed, "%s: out of memory",
	    what) || !small_machine(context, &m))
		return;
	fd = container_of(context, payload->data, payload->length);
	if (fd >= 0) {
		cm2_error_clear(&error);
		status = read_root(context, fd, &m, &error);
		TEST_CHECK(context, status == expected &&
		    strstr(error.message, needle) != NULL, "%s: status %d, "
		    "\"%s\", wanted %d with \"%s\"", what, (int)status,
		    error.message, (int)expected, needle);
		(void)close(fd);
	}
	array_gen_machine_destroy(&m);
}

/*
 * Each refusal of the reader, on payloads made by hand for the smallest
 * machine: its walk's elements, all skipped, then the router's form.
 */
static void
test_refusals(test_context_t *context)
{
	array_gen_machine_t m;
	bytes_t router = { 0 }, p = { 0 };
	narrow_t narrow = { 0 };
	uint64_t total;
	size_t bound;

	if (!small_machine(context, &m))
		return;
	total = array_canonical_count(m.array);
	(void)array_canonical_state(m.array, find_narrow, &narrow, 0);
	router_form(&m, &router, &bound);
	array_gen_machine_destroy(&m);
	if (!TEST_REQUIRE(context, narrow.found && !router.failed, "no field "
	    "of a narrow width, or no router form"))
		goto out;

	/* The accepted payload: every element 0, then the router. */
	put_le(&p, total, 8);
	put_le(&p, 0, 8);
	put_le(&p, router.length, 4);
	bytes_sink(&p, router.data, router.length);
	refused(context, "all zeros", &p, CM2_OK, "");

	p.length = 0;
	put_le(&p, total + 1, 8);
	put_le(&p, 0, 8);
	refused(context, "a skip past the walk", &p, CM2_ERR_INVALID,
	    "past the walk");

	p.length = 0;
	put_le(&p, 1, 8);
	put_le(&p, UINT64_MAX, 8);
	refused(context, "a count near 2^64", &p, CM2_ERR_INVALID,
	    "past the walk");

	p.length = 0;
	put_le(&p, 0, 8);
	put_le(&p, 0, 8);
	refused(context, "an empty run", &p, CM2_ERR_INVALID, "an empty run");

	p.length = 0;
	put_le(&p, total - 1, 8);
	put_le(&p, 0, 8);
	refused(context, "a payload that ends inside the walk", &p,
	    CM2_ERR_INVALID, "ends before");

	p.length = 0;
	put_le(&p, narrow.index, 8);
	put_le(&p, 1, 8);
	put_le(&p, UINT64_MAX, (narrow.width + 7) / 8);
	refused(context, "a value wider than its field", &p, CM2_ERR_INVALID,
	    "is wider than");
	refused(context, "a value wider than its field, placed", &p,
	    CM2_ERR_INVALID, narrow.position);

	p.length = 0;
	put_le(&p, total, 8);
	put_le(&p, 0, 8);
	put_le(&p, bound + 1, 4);
	refused(context, "a part's length above its bound", &p,
	    CM2_ERR_INVALID, "above its bound");

	p.length = 0;
	put_le(&p, total, 8);
	put_le(&p, 0, 8);
	put_le(&p, 1, 4);
	bytes_sink(&p, (const uint8_t *)"\xff", 1);
	/* The router refuses a form of another kind of chip as a mismatch. */
	refused(context, "a part's refusal", &p, CM2_ERR_MISMATCH,
	    "part router: ");

	p.length = 0;
	put_le(&p, total, 8);
	put_le(&p, 0, 8);
	put_le(&p, router.length, 4);
	bytes_sink(&p, router.data, router.length);
	bytes_sink(&p, (const uint8_t *)"\0", 1);
	refused(context, "bytes after the last part", &p, CM2_ERR_INVALID,
	    "after its last");
out:
	free(router.data);
	free(p.data);
}

/*
 * The layout's array lines: the runs line formatted from the run
 * writer's constants, one line per canonical field, the parts line, and
 * a part line for each part of the table that has a layout hook.
 */
static void
test_layout(test_context_t *context)
{
	static const char runs_line[] = "runs skip=8 count=8 "
	    "value=little-endian,whole-bytes skipped=zero "
	    "order=chip,row,section,entry run-max=65536\n";
	const cm2_array_part_ops_t *parts[CM2_ARRAY_PART_COUNT] = { 0 };
	array_gen_machine_t m;
	bytes_t text = { 0 };
	cm2_schema_writer_t writer = { bytes_sink, &text };
	uint32_t fields = 0;
	char *s;

	if (!small_machine(context, &m))
		return;
	parts[CM2_ARRAY_PART_ROUTER] = m.params.part_ops[CM2_ARRAY_PART_ROUTER];
	array_snapshot_layout(&writer, parts);
	bytes_sink(&text, (const uint8_t *)"", 1);
	array_gen_machine_destroy(&m);
	if (!TEST_REQUIRE(context, !text.failed, "out of memory"))
		return;
	s = (char *)text.data;
	TEST_CHECK(context, strncmp(s, runs_line, sizeof(runs_line) - 1) == 0,
	    "the runs line: %.120s", s);
	for (int k = 0; k < CM2_ARRAY_ITEM_KIND_COUNT; k++) {
		for (uint32_t f = 0; f < cm2_array_field_count(
		    (cm2_array_item_kind_t)k); f++)
			fields += cm2_array_field_info(
			    (cm2_array_item_kind_t)k, f)->canonical;
	}
	{
		uint32_t lines = 0;

		for (char *at = s; (at = strstr(at, "\narray ")) != NULL; at++)
			lines++;
		TEST_CHECK(context, lines == fields, "%u array lines for %u "
		    "canonical fields", lines, fields);
	}
	TEST_CHECK(context, strstr(s, "\nparts length=4\npart router\n") !=
	    NULL, "no parts line or router part");
	TEST_CHECK(context, strstr(s, "entry=") != NULL, "no pipeline entry "
	    "range");
	free(text.data);
}

static const test_case_t cases[] = {
	TEST_CASE(test_round_trip),
	TEST_CASE(test_io_round_trip),
	TEST_CASE(test_io_mid_transfer),
	TEST_CASE(test_refusals),
	TEST_CASE(test_layout),
};

int
main(void)
{
	return (test_main("array_snapshot", cases, CM2_NITEMS(cases)));
}

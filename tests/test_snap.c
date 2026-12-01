/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine snapshot's container (src/snap/snap.h; design-snapshot.md
 * 5.2, 11.2): the writer's framing against the bytes the framing line
 * states, a round trip across block boundaries, the snapshot digest, and
 * each refusal of the reader, after which snap_read_free() leaves
 * nothing behind.
 */

#include <sys/types.h>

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

#include <cm2/error.h>
#include <cm2/sha256.h>

#include "core/schema.h"
#include "harness.h"
#include "snap/snap.h"

/* The sections of a test snapshot and their payloads' lengths. */
#define SECTIONS	5
static const size_t payload_lengths[SECTIONS] = {
	0, 1, SNAP_BLOCK_MAX, SNAP_BLOCK_MAX + 1, 3,
};

/* A file's bytes in memory. */
typedef struct file_bytes {
	uint8_t	*bytes;
	size_t	 length;
} file_bytes_t;

/* The byte at offset i of section s's payload. */
static uint8_t
payload_byte(uint32_t s, size_t i)
{
	return ((uint8_t)(s * 31 + i * 7 + (i >> 9)));
}

static void
layout_of(uint8_t seed, cm2_sha256_digest_t *layout)
{
	for (size_t i = 0; i < sizeof(layout->bytes); i++)
		layout->bytes[i] = (uint8_t)(seed + i);
}

/* A temporary file, unlinked, open for reading and writing at offset 0. */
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
	char path[PATH_MAX];
	int fd;

	if (!test_write_temp_file(context, bytes, length, path))
		return (-1);
	fd = open(path, O_RDONLY);
	(void)unlink(path);
	if (fd < 0)
		test_fail(context, __FILE__, __LINE__, "open: %s",
		    strerror(errno));
	return (fd);
}

/* Everything in fd from offset 0; false, with nothing held, on failure. */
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

/*
 * Write the test snapshot, sections 1 to SECTIONS with their payloads
 * given in pieces of piece bytes, and read the file back.
 */
static bool
write_test_snapshot(test_context_t *context, size_t piece,
    file_bytes_t *file, cm2_sha256_digest_t *digest)
{
	cm2_sha256_digest_t layout;
	snap_writer_t *w;
	cm2_error_t error;
	uint8_t *payload;
	bool ok;
	int fd;

	layout_of(0x40, &layout);
	payload = malloc(SNAP_BLOCK_MAX + 1);
	fd = temp_fd(context);
	if (!TEST_REQUIRE(context, payload != NULL && fd >= 0, "no memory "
	    "or no file")) {
		free(payload);
		if (fd >= 0)
			(void)close(fd);
		return (false);
	}
	ok = TEST_REQUIRE_STATUS(context, snap_write_begin(fd, 3, &layout,
	    context->fastpaths, &w, &error), CM2_OK, &error);
	for (uint32_t s = 0; ok && s < SECTIONS; s++) {
		const cm2_schema_writer_t *sink;

		for (size_t i = 0; i < payload_lengths[s]; i++)
			payload[i] = payload_byte(s + 1, i);
		snap_section_begin(w, s + 1);
		sink = snap_section_sink(w);
		for (size_t at = 0; at < payload_lengths[s]; at += piece) {
			size_t left = payload_lengths[s] - at;

			sink->sink(sink->self, payload + at,
			    left < piece ? left : piece);
		}
		snap_section_end(w);
	}
	if (ok)
		ok = TEST_REQUIRE_STATUS(context, snap_write_end(w, digest,
		    &error), CM2_OK, &error);
	if (ok)
		ok = TEST_REQUIRE(context, read_back(fd, file), "the snapshot "
		    "could not be read back");
	(void)close(fd);
	free(payload);
	return (ok);
}

/*
 * The writer's bytes are the framing line's: the magic, the route byte
 * and the layout; then per section its 4-byte id and blocks of a 4-byte
 * length, every data block of 1,048,576 bytes but the last, and the end
 * marker. The digest snap_write_end() returns is the file's SHA-256,
 * however the payload reached the sink.
 */
static void
test_framing(test_context_t *context)
{
	static const size_t pieces[] = { 7, 65536, SNAP_BLOCK_MAX + 1 };
	cm2_sha256_digest_t layout, digest, expected, first;
	file_bytes_t file;

	layout_of(0x40, &layout);
	for (size_t p = 0; p < CM2_NITEMS(pieces); p++) {
		size_t at = SNAP_HEADER_BYTES;
		bool framed;

		if (!write_test_snapshot(context, pieces[p], &file, &digest))
			return;
		framed = file.length > SNAP_HEADER_BYTES &&
		    bcmp(file.bytes, "CM2SNAP\0", 8) == 0 &&
		    file.bytes[8] == 3 &&
		    bcmp(file.bytes + 9, layout.bytes, 32) == 0;
		for (uint32_t s = 0; framed && s < SECTIONS; s++) {
			size_t left = payload_lengths[s];

			framed = at + 4 <= file.length &&
			    file.bytes[at] == s + 1 && file.bytes[at + 1] == 0 &&
			    file.bytes[at + 2] == 0 && file.bytes[at + 3] == 0;
			at += 4;
			for (;;) {
				size_t block = left < SNAP_BLOCK_MAX ? left :
				    SNAP_BLOCK_MAX;
				uint32_t length;

				if (!framed || at + 4 > file.length) {
					framed = false;
					break;
				}
				length = (uint32_t)file.bytes[at] |
				    (uint32_t)file.bytes[at + 1] << 8 |
				    (uint32_t)file.bytes[at + 2] << 16 |
				    (uint32_t)file.bytes[at + 3] << 24;
				at += 4;
				framed = length == block &&
				    at + block <= file.length;
				for (size_t i = 0; framed && i < block; i++)
					framed = file.bytes[at + i] ==
					    payload_byte(s + 1,
					    payload_lengths[s] - left + i);
				at += block;
				left -= block;
				if (length == 0)
					break;
			}
		}
		TEST_CHECK(context, framed && at == file.length, "pieces of "
		    "%zu: the framing differs from the framing line's at byte "
		    "%zu", pieces[p], at);
		cm2_sha256(file.bytes, file.length, context->fastpaths,
		    &expected);
		TEST_CHECK(context, bcmp(&digest, &expected,
		    sizeof(digest)) == 0, "the snapshot digest is not the "
		    "file's SHA-256");
		if (p == 0)
			first = digest;
		else
			TEST_CHECK(context, bcmp(&digest, &first,
			    sizeof(digest)) == 0, "pieces of %zu: another "
			    "file", pieces[p]);
		free(file.bytes);
	}

}

/* The text sink of the layout tests. */
typedef struct text_buffer {
	char	bytes[512];
	size_t	length;
	bool	overflow;
} text_buffer_t;

static void
text_sink(void *self, const uint8_t *bytes, size_t length)
{
	text_buffer_t *text = self;

	if (length >= sizeof(text->bytes) - text->length) {
		text->overflow = true;
		return;
	}
	bcopy(bytes, text->bytes + text->length, length);
	text->length += length;
	text->bytes[text->length] = '\0';
}

/* The framing line, from the constants the writer and reader use. */
static void
test_frame_layout(test_context_t *context)
{
	text_buffer_t text = { .length = 0 };
	cm2_schema_writer_t writer = { text_sink, &text };

	snap_frame_layout(&writer);
	TEST_CHECK(context, !text.overflow && strcmp(text.bytes, "frame "
	    "magic=CM2SNAP route-bytes=1 digest-bytes=32 id-bytes=4 "
	    "length-bytes=4 block-bytes=1048576 blocks=full-then-short\n") ==
	    0, "the framing line is \"%s\"", text.bytes);
}

/*
 * The reader takes back what the writer wrote, through both of its
 * reads: snap_section_read() in pieces that cross block boundaries, and
 * snap_section_read_all(); its digest is the writer's.
 */
static void
test_round_trip(test_context_t *context)
{
	cm2_sha256_digest_t layout, written, read_digest;
	cm2_error_t error;
	file_bytes_t file;
	snap_reader_t *r;
	uint8_t *payload;
	uint8_t route;
	int fd;

	layout_of(0x40, &layout);
	if (!write_test_snapshot(context, 4096, &file, &written))
		return;
	payload = malloc(SNAP_BLOCK_MAX + 1);
	fd = fd_of(context, file.bytes, file.length);
	if (!TEST_REQUIRE(context, payload != NULL && fd >= 0, "no memory or "
	    "no file"))
		goto out;
	if (!TEST_REQUIRE_STATUS(context, snap_read_begin(fd, &layout,
	    context->fastpaths, &r, &route, &error), CM2_OK, &error))
		goto out;
	TEST_CHECK(context, route == 3, "route %u", route);
	for (uint32_t s = 0; s < SECTIONS; s++) {
		size_t length = payload_lengths[s], got = 0;
		bool same = true;

		if (!TEST_REQUIRE_STATUS(context, snap_section_open(r, s + 1,
		    &error), CM2_OK, &error))
			goto refused;
		if (s % 2 == 0) {
			for (size_t at = 0; at < length; at += 65537) {
				size_t part = length - at < 65537 ?
				    length - at : 65537;

				if (!TEST_REQUIRE_STATUS(context,
				    snap_section_read(r, payload + at, part,
				    &error), CM2_OK, &error))
					goto refused;
			}
			got = length;
			if (!TEST_REQUIRE_STATUS(context, snap_section_close(r,
			    &error), CM2_OK, &error))
				goto refused;
		} else if (!TEST_REQUIRE_STATUS(context,
		    snap_section_read_all(r, payload, length, &got, &error),
		    CM2_OK, &error)) {
			goto refused;
		}
		for (size_t i = 0; same && i < length; i++)
			same = payload[i] == payload_byte(s + 1, i);
		TEST_CHECK(context, got == length && same, "section %u read "
		    "back %zu of %zu bytes, or other bytes", s + 1, got,
		    length);
	}
	if (TEST_REQUIRE_STATUS(context, snap_read_end(r, &read_digest,
	    &error), CM2_OK, &error))
		TEST_CHECK(context, bcmp(&read_digest, &written,
		    sizeof(written)) == 0, "the reader's digest differs");
	goto out;
refused:
	snap_read_free(r);
out:
	if (fd >= 0)
		(void)close(fd);
	free(payload);
	free(file.bytes);
}

/* How a refusal test reads a file: which step meets the refusal. */
typedef enum read_plan {
	PLAN_HEADER,		/* snap_read_begin() refuses */
	PLAN_OPEN,		/* opening section 1 refuses */
	PLAN_READ,		/* reading section 1's payload refuses */
	PLAN_READ_ALL,		/* section 1's whole payload, bound 4 */
	PLAN_CLOSE,		/* reading 2 bytes, then closing refuses */
	PLAN_END		/* section 1 read whole; the end refuses */
} read_plan_t;

/*
 * Read bytes by plan and expect the step the plan names to refuse with
 * status and a message that begins with message; each earlier step must
 * pass. The reader is freed after the refusal.
 */
static void
expect_refused(test_context_t *context, const char *name,
    const uint8_t *bytes, size_t length, read_plan_t plan,
    cm2_status_t status, const char *message)
{
	cm2_sha256_digest_t layout;
	cm2_status_t got = CM2_OK;
	snap_reader_t *r = NULL;
	cm2_error_t error;
	uint8_t payload[64];
	size_t read_length;
	uint8_t route;
	int fd;

	layout_of(0x40, &layout);
	fd = fd_of(context, bytes, length);
	if (fd < 0)
		return;
	cm2_error_clear(&error);
	got = snap_read_begin(fd, &layout, context->fastpaths, &r, &route,
	    &error);
	if (plan != PLAN_HEADER && got == CM2_OK)
		got = snap_section_open(r, 1, &error);
	if (got == CM2_OK) {
		switch (plan) {
		case PLAN_HEADER:
		case PLAN_OPEN:
			break;
		case PLAN_READ:
			got = snap_section_read(r, payload, 8, &error);
			break;
		case PLAN_READ_ALL:
			got = snap_section_read_all(r, payload, 4,
			    &read_length, &error);
			break;
		case PLAN_CLOSE:
			got = snap_section_read(r, payload, 2, &error);
			if (got == CM2_OK)
				got = snap_section_close(r, &error);
			break;
		case PLAN_END:
			got = snap_section_read_all(r, payload,
			    sizeof(payload), &read_length, &error);
			if (got == CM2_OK) {
				got = snap_read_end(r, NULL, &error);
				r = NULL;
			}
			break;
		}
	}
	if (TEST_REQUIRE(context, got == status, "%s: status %s, not %s (%s)",
	    name, cm2_status_name(got), cm2_status_name(status),
	    error.message))
		TEST_CHECK(context, strncmp(error.message, message,
		    strlen(message)) == 0, "%s: \"%s\", not \"%s\"", name,
		    error.message, message);
	if (plan == PLAN_HEADER || got != CM2_OK)
		snap_read_free(r);
	TEST_CHECK(context, plan != PLAN_HEADER || got == CM2_OK ||
	    r == NULL, "%s: a refused header left a reader", name);
	(void)close(fd);
}

/* Append a little-endian 32-bit value. */
static size_t
put32(uint8_t *bytes, size_t at, uint32_t value)
{
	for (int i = 0; i < 4; i++)
		bytes[at + (size_t)i] = (uint8_t)(value >> (8 * i));
	return (at + 4);
}

/* A header of route 3 and layout seed, at the start of bytes. */
static size_t
put_header(uint8_t *bytes, uint8_t seed)
{
	cm2_sha256_digest_t layout;

	layout_of(seed, &layout);
	bcopy("CM2SNAP\0", bytes, 8);
	bytes[8] = 3;
	bcopy(layout.bytes, bytes + 9, 32);
	return (SNAP_HEADER_BYTES);
}

/*
 * Each refusal of the reader, with its status: a header cut short, of
 * another magic (each byte), or of another layout, the magic checked
 * first; a section out of order, missing or doubled; a section that ends
 * before its payload; a block longer than 1,048,576 bytes; a short data
 * block followed by another; a payload over its bound, refused before
 * the block is read; payload bytes before the end marker; bytes after
 * the last section.
 */
static void
test_refusals(test_context_t *context)
{
	uint8_t *bytes = calloc(1, SNAP_BLOCK_MAX + 256);
	size_t at;

	if (!TEST_REQUIRE(context, bytes != NULL, "no memory"))
		return;

	at = put_header(bytes, 0x40);
	expect_refused(context, "short header", bytes, at - 1, PLAN_HEADER,
	    CM2_ERR_INVALID, "the snapshot ends inside the header");
	expect_refused(context, "empty file", bytes, 0, PLAN_HEADER,
	    CM2_ERR_INVALID, "not a cm2 machine snapshot");
	for (size_t i = 0; i < 8; i++) {
		at = put_header(bytes, 0x40);
		bytes[i] ^= 0x20;
		expect_refused(context, "magic", bytes, at, PLAN_HEADER,
		    CM2_ERR_INVALID, "not a cm2 machine snapshot");
	}
	at = put_header(bytes, 0x41);
	expect_refused(context, "layout", bytes, at, PLAN_HEADER,
	    CM2_ERR_UNSUPPORTED, "the snapshot has layout 4142");
	bytes[0] = 'X';
	expect_refused(context, "layout and magic", bytes, at, PLAN_HEADER,
	    CM2_ERR_INVALID, "not a cm2 machine snapshot");

	/* Sections. */
	at = put_header(bytes, 0x40);
	at = put32(bytes, at, 2);
	expect_refused(context, "out of order", bytes, at + 4, PLAN_OPEN,
	    CM2_ERR_INVALID, "section 2 where section 1 belongs");
	at = put_header(bytes, 0x40);
	expect_refused(context, "missing", bytes, at, PLAN_OPEN,
	    CM2_ERR_INVALID, "the snapshot ends before section 1");
	at = put_header(bytes, 0x40);
	at = put32(bytes, at, 1);
	at = put32(bytes, at, 0);
	at = put32(bytes, at, 1);
	at = put32(bytes, at, 0);
	expect_refused(context, "doubled", bytes, at, PLAN_END,
	    CM2_ERR_INVALID, "bytes after the last section");

	/* Blocks. */
	at = put_header(bytes, 0x40);
	at = put32(bytes, at, 1);
	at = put32(bytes, at, 4);
	at += 4;
	at = put32(bytes, at, 0);
	expect_refused(context, "ends before payload", bytes, at, PLAN_READ,
	    CM2_ERR_INVALID, "section 1 ends before its payload does");
	expect_refused(context, "cut in a block", bytes, at - 6, PLAN_READ,
	    CM2_ERR_INVALID, "the snapshot ends inside a data block");
	expect_refused(context, "cut in a length", bytes, at - 2, PLAN_READ_ALL,
	    CM2_ERR_INVALID, "the snapshot ends inside a block's length");

	at = put_header(bytes, 0x40);
	at = put32(bytes, at, 1);
	at = put32(bytes, at, SNAP_BLOCK_MAX + 1);
	expect_refused(context, "long block", bytes, at, PLAN_READ,
	    CM2_ERR_INVALID, "section 1: a block of 1048577 bytes");

	at = put_header(bytes, 0x40);
	at = put32(bytes, at, 1);
	at = put32(bytes, at, 4);
	at += 4;
	at = put32(bytes, at, 4);
	at += 4;
	at = put32(bytes, at, 0);
	expect_refused(context, "short then data", bytes, at, PLAN_READ,
	    CM2_ERR_INVALID, "section 1: a data block after a short one");

	/* The bound is checked on the length, before the block's bytes. */
	at = put_header(bytes, 0x40);
	at = put32(bytes, at, 1);
	at = put32(bytes, at, 5);
	expect_refused(context, "over its bound", bytes, at, PLAN_READ_ALL,
	    CM2_ERR_INVALID, "section 1's payload passes its bound of 4");

	at = put_header(bytes, 0x40);
	at = put32(bytes, at, 1);
	at = put32(bytes, at, 4);
	at += 4;
	at = put32(bytes, at, 0);
	expect_refused(context, "payload before end", bytes, at, PLAN_CLOSE,
	    CM2_ERR_INVALID, "section 1 holds payload bytes after its last");
	bytes[at] = 0x55;
	expect_refused(context, "trailing", bytes, at + 1, PLAN_END,
	    CM2_ERR_INVALID, "bytes after the last section");

	free(bytes);
}

/* A write error is CM2_ERR_IO from snap_write_end(), naming the error. */
static void
test_write_error(test_context_t *context)
{
	cm2_sha256_digest_t layout, digest;
	cm2_error_t error;
	snap_writer_t *w;
	int fds[2];

	layout_of(0x40, &layout);
	if (!TEST_REQUIRE(context, pipe(fds) == 0, "pipe: %s",
	    strerror(errno)))
		return;
	(void)close(fds[1]);
	/* A read-only descriptor refuses every write. */
	if (TEST_REQUIRE_STATUS(context, snap_write_begin(fds[0], 1, &layout,
	    context->fastpaths, &w, &error), CM2_OK, &error)) {
		snap_section_begin(w, 1);
		snap_section_end(w);
		TEST_CHECK_STATUS(context, snap_write_end(w, &digest, &error),
		    CM2_ERR_IO, &error);
		TEST_CHECK(context, strncmp(error.message, "writing the "
		    "snapshot: ", 22) == 0, "\"%s\"", error.message);
	}
	(void)close(fds[0]);
}

/* Use a writer out of order, as misuse 0, 1 or 2 names. */
static void
misuse_writer(void *argument)
{
	const int *misuse = argument;
	cm2_sha256_digest_t layout;
	snap_writer_t *w;
	int fd = open("/dev/null", O_WRONLY);

	layout_of(0x40, &layout);
	if (snap_write_begin(fd, 1, &layout, cm2_fastpath_set_default(), &w,
	    NULL) != CM2_OK)
		return;
	switch (*misuse) {
	case 0:
		snap_section_begin(w, 1);
		snap_section_begin(w, 2);
		break;
	case 1:
		(void)snap_section_sink(w);
		break;
	default:
		snap_section_begin(w, 1);
		(void)snap_write_end(w, NULL, NULL);
		break;
	}
}

/* Whether a writer used out of order stops the process. */
static bool
out_of_order_stops(int misuse)
{
	return (test_child_aborts(misuse_writer, &misuse));
}

/*
 * A container call out of order is a bug in its caller and stops the
 * process: a section begun inside another, the sink with no section
 * open, the end with a section open.
 */
static void
test_out_of_order(test_context_t *context)
{
	for (int misuse = 0; misuse < 3; misuse++)
		TEST_CHECK(context, out_of_order_stops(misuse), "misuse %d did "
		    "not stop the process", misuse);
}

static const test_case_t cases[] = {
	TEST_CASE(test_framing),
	TEST_CASE(test_frame_layout),
	TEST_CASE(test_round_trip),
	TEST_CASE(test_refusals),
	TEST_CASE(test_write_error),
	TEST_CASE(test_out_of_order),
};

int
main(void)
{
	return (test_main("snap", cases, CM2_NITEMS(cases)));
}

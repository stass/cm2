/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine snapshot's container (snap/snap.h): the writer, which
 * frames each root's payload into blocks as the row's writer produces
 * it, and the reader, which checks the framing as it reads.
 *
 * The writer holds one data block. A full block is written as it fills
 * and the last, shorter one at the section's end, followed by the end
 * marker, so every data block but a section's last is full by
 * construction. The first write error is kept and every later byte is
 * dropped; snap_write_end() reports it.
 *
 * The reader keeps, for the open section, the bytes left in the current
 * data block and whether a short data block has been seen, which no
 * other data block may follow. Every byte it hands out passes through
 * take(), which hashes it, so the snapshot digest covers exactly the
 * bytes read. It reads the descriptor through a buffer of its own, so
 * the small reads of the array's runs cost no system call each; the
 * descriptor must hold nothing after the snapshot, which
 * snap_read_end() checks.
 */

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/sha256.h>

#include "core/internal.h"
#include "core/schema.h"
#include "snap/snap.h"

/* The reader's buffer of the descriptor's bytes. */
#define READ_BUFFER_BYTES	65536

_Static_assert(SNAP_MAGIC_BYTES + 1 + CM2_SHA256_DIGEST_SIZE ==
    SNAP_HEADER_BYTES, "the header is the magic, the route and the layout");

const uint8_t snap_magic[SNAP_MAGIC_BYTES] = {
	'C', 'M', '2', 'S', 'N', 'A', 'P', '\0'
};

struct snap_writer {
	int			 fd;
	int			 write_errno;	/* the first; 0: none */
	cm2_sha256_context_t	 hash;
	cm2_schema_writer_t	 sink;		/* writes into block */
	bool			 open;		/* a section is open */
	size_t			 buffered;	/* bytes in block */
	uint8_t			 block[SNAP_BLOCK_MAX];
};

struct snap_reader {
	int			 fd;
	cm2_sha256_context_t	 hash;
	bool			 open;		/* a section is open */
	uint32_t		 id;		/* the open section's */
	/* Bytes of the current data block not yet read. */
	uint32_t		 block_left;
	/* A data block shorter than SNAP_BLOCK_MAX ended in this section. */
	bool			 short_seen;
	size_t			 start;		/* first unread in buffer */
	size_t			 end;		/* end of the bytes in buffer */
	uint8_t			 buffer[READ_BUFFER_BYTES];
};

static void	section_sink(void *self, const uint8_t *bytes, size_t length);
static void	write_bytes(snap_writer_t *w, const void *bytes,
		    size_t length);
static void	write_block(snap_writer_t *w, const uint8_t *bytes,
		    uint32_t length);
static void	put_le32(uint8_t *bytes, uint32_t value);
static uint32_t	get_le32(const uint8_t *bytes);
static cm2_status_t take(snap_reader_t *r, void *bytes, size_t length,
		    size_t *got, cm2_error_t *error);
static cm2_status_t take_exactly(snap_reader_t *r, void *bytes,
		    size_t length, const char *what, cm2_error_t *error);
static cm2_status_t next_block(snap_reader_t *r, uint32_t *length,
		    cm2_error_t *error);

cm2_status_t
snap_write_begin(int fd, uint8_t route, const cm2_sha256_digest_t *layout,
    cm2_fastpath_set_t fastpaths, snap_writer_t **w, cm2_error_t *error)
{
	uint8_t header[SNAP_HEADER_BYTES];
	snap_writer_t *writer;

	*w = NULL;
	writer = malloc(sizeof(*writer));
	if (writer == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for the snapshot writer's block"));
	writer->fd = fd;
	writer->write_errno = 0;
	writer->open = false;
	writer->buffered = 0;
	writer->sink.sink = section_sink;
	writer->sink.self = writer;
	cm2_sha256_begin(&writer->hash, fastpaths);

	bcopy(snap_magic, header, SNAP_MAGIC_BYTES);
	header[SNAP_MAGIC_BYTES] = route;
	bcopy(layout->bytes, header + SNAP_MAGIC_BYTES + 1,
	    CM2_SHA256_DIGEST_SIZE);
	write_bytes(writer, header, sizeof(header));
	*w = writer;
	return (CM2_OK);
}

void
snap_section_begin(snap_writer_t *w, uint32_t id)
{
	uint8_t bytes[SNAP_ID_BYTES];

	if (w->open)
		cm2_fatal("snap_section_begin: section %" PRIu32 " begun "
		    "inside another", id);
	put_le32(bytes, id);
	write_bytes(w, bytes, sizeof(bytes));
	w->open = true;
	w->buffered = 0;
}

const cm2_schema_writer_t *
snap_section_sink(snap_writer_t *w)
{
	if (!w->open)
		cm2_fatal("snap_section_sink: no section is open");
	return (&w->sink);
}

void
snap_section_end(snap_writer_t *w)
{
	if (!w->open)
		cm2_fatal("snap_section_end: no section is open");
	if (w->buffered > 0)
		write_block(w, w->block, (uint32_t)w->buffered);
	write_block(w, NULL, 0);
	w->open = false;
	w->buffered = 0;
}

cm2_status_t
snap_write_end(snap_writer_t *w, cm2_sha256_digest_t *digest,
    cm2_error_t *error)
{
	cm2_sha256_digest_t computed;
	int write_errno = w->write_errno;

	if (w->open)
		cm2_fatal("snap_write_end: a section is still open");
	cm2_sha256_end(&w->hash, &computed);
	free(w);
	if (write_errno != 0)
		return (cm2_error_set(error, CM2_ERR_IO, "writing the "
		    "snapshot: %s", strerror(write_errno)));
	if (digest != NULL)
		*digest = computed;
	return (CM2_OK);
}

/*
 * The section's sink: append to the block, writing each block as it
 * fills. A full block is written only when another byte arrives, so the
 * section's last block is written by snap_section_end() whether or not
 * it is full.
 */
static void
section_sink(void *self, const uint8_t *bytes, size_t length)
{
	snap_writer_t *w = self;

	while (length > 0) {
		size_t room, taken;

		if (w->buffered == SNAP_BLOCK_MAX) {
			write_block(w, w->block, SNAP_BLOCK_MAX);
			w->buffered = 0;
		}
		room = SNAP_BLOCK_MAX - w->buffered;
		taken = length < room ? length : room;
		bcopy(bytes, w->block + w->buffered, taken);
		w->buffered += taken;
		bytes += taken;
		length -= taken;
	}
}

/* One block: its length, then its bytes; the end marker has none. */
static void
write_block(snap_writer_t *w, const uint8_t *bytes, uint32_t length)
{
	uint8_t prefix[SNAP_LENGTH_BYTES];

	put_le32(prefix, length);
	write_bytes(w, prefix, sizeof(prefix));
	if (length > 0)
		write_bytes(w, bytes, length);
}

/* Hash and write bytes whole; after the first error, drop them. */
static void
write_bytes(snap_writer_t *w, const void *bytes, size_t length)
{
	const uint8_t *next = bytes;

	cm2_sha256_update(&w->hash, bytes, length);
	while (w->write_errno == 0 && length > 0) {
		ssize_t written = write(w->fd, next, length);

		if (written < 0 && errno == EINTR)
			continue;
		if (written <= 0) {
			w->write_errno = written < 0 ? errno : EIO;
			return;
		}
		next += written;
		length -= (size_t)written;
	}
}

/*
 * Read and check the header into header: the magic first, so that a file
 * of another kind is named as such whatever its length; then the layout,
 * under which the route byte's meaning lies.
 */
static cm2_status_t
read_header(snap_reader_t *reader, const cm2_sha256_digest_t *layout,
    uint8_t header[SNAP_HEADER_BYTES], cm2_error_t *error)
{
	char found[CM2_SHA256_HEX_SIZE], expected[CM2_SHA256_HEX_SIZE];
	cm2_sha256_digest_t digest;
	cm2_status_t status;
	size_t got;

	status = take(reader, header, SNAP_MAGIC_BYTES, &got, error);
	if (status != CM2_OK)
		return (status);
	if (got < SNAP_MAGIC_BYTES ||
	    bcmp(header, snap_magic, SNAP_MAGIC_BYTES) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "not a cm2 machine snapshot"));
	status = take_exactly(reader, header + SNAP_MAGIC_BYTES,
	    SNAP_HEADER_BYTES - SNAP_MAGIC_BYTES, "the header", error);
	if (status != CM2_OK)
		return (status);
	bcopy(header + SNAP_MAGIC_BYTES + 1, digest.bytes,
	    CM2_SHA256_DIGEST_SIZE);
	if (bcmp(digest.bytes, layout->bytes, CM2_SHA256_DIGEST_SIZE) != 0) {
		cm2_sha256_format_hex(&digest, found);
		cm2_sha256_format_hex(layout, expected);
		return (cm2_error_set(error, CM2_ERR_UNSUPPORTED, "the snapshot "
		    "has layout %s; this build reads layout %s; take the "
		    "snapshot again with this build", found, expected));
	}
	return (CM2_OK);
}

cm2_status_t
snap_read_begin(int fd, const cm2_sha256_digest_t *layout,
    cm2_fastpath_set_t fastpaths, snap_reader_t **r, uint8_t *route,
    cm2_error_t *error)
{
	uint8_t header[SNAP_HEADER_BYTES];
	snap_reader_t *reader;
	cm2_status_t status;

	*r = NULL;
	reader = malloc(sizeof(*reader));
	if (reader == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for the snapshot reader"));
	reader->fd = fd;
	reader->open = false;
	reader->id = 0;
	reader->block_left = 0;
	reader->short_seen = false;
	reader->start = 0;
	reader->end = 0;
	cm2_sha256_begin(&reader->hash, fastpaths);

	status = read_header(reader, layout, header, error);
	if (status != CM2_OK) {
		snap_read_free(reader);
		return (status);
	}
	*route = header[SNAP_MAGIC_BYTES];
	*r = reader;
	return (CM2_OK);
}

cm2_status_t
snap_section_open(snap_reader_t *r, uint32_t id, cm2_error_t *error)
{
	uint8_t bytes[SNAP_ID_BYTES];
	cm2_status_t status;
	uint32_t found;
	size_t got;

	if (r->open)
		cm2_fatal("snap_section_open: section %" PRIu32 " opened "
		    "inside section %" PRIu32, id, r->id);
	status = take(r, bytes, sizeof(bytes), &got, error);
	if (status != CM2_OK)
		return (status);
	if (got < sizeof(bytes))
		return (cm2_error_set(error, CM2_ERR_INVALID, "the snapshot "
		    "ends before section %" PRIu32, id));
	found = get_le32(bytes);
	if (found != id)
		return (cm2_error_set(error, CM2_ERR_INVALID, "section %"
		    PRIu32 " where section %" PRIu32 " belongs", found, id));
	r->open = true;
	r->id = id;
	r->block_left = 0;
	r->short_seen = false;
	return (CM2_OK);
}

cm2_status_t
snap_section_read(snap_reader_t *r, void *bytes, size_t length,
    cm2_error_t *error)
{
	uint8_t *next = bytes;
	cm2_status_t status;

	if (!r->open)
		cm2_fatal("snap_section_read: no section is open");
	while (length > 0) {
		size_t part;

		if (r->block_left == 0) {
			uint32_t block;

			status = next_block(r, &block, error);
			if (status != CM2_OK)
				return (status);
			if (block == 0)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "section %" PRIu32 " ends before its "
				    "payload does", r->id));
		}
		part = length < r->block_left ? length : r->block_left;
		status = take_exactly(r, next, part, "a data block", error);
		if (status != CM2_OK)
			return (status);
		r->block_left -= (uint32_t)part;
		next += part;
		length -= part;
	}
	return (CM2_OK);
}

cm2_status_t
snap_section_read_all(snap_reader_t *r, uint8_t *buffer, size_t bound,
    size_t *length, cm2_error_t *error)
{
	cm2_status_t status;
	size_t total = 0;

	if (!r->open)
		cm2_fatal("snap_section_read_all: no section is open");
	*length = 0;
	for (;;) {
		uint32_t block = r->block_left;

		if (block == 0) {
			status = next_block(r, &block, error);
			if (status != CM2_OK)
				return (status);
			if (block == 0)
				break;
		}
		if (block > bound - total)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "section %" PRIu32 "'s payload passes its bound "
			    "of %zu bytes", r->id, bound));
		status = take_exactly(r, buffer + total, block,
		    "a data block", error);
		if (status != CM2_OK)
			return (status);
		r->block_left = 0;
		total += block;
	}
	r->open = false;
	*length = total;
	return (CM2_OK);
}

cm2_status_t
snap_section_close(snap_reader_t *r, cm2_error_t *error)
{
	cm2_status_t status;
	uint32_t block;

	if (!r->open)
		cm2_fatal("snap_section_close: no section is open");
	if (r->block_left > 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "section %"
		    PRIu32 " holds payload bytes after its last", r->id));
	status = next_block(r, &block, error);
	if (status != CM2_OK)
		return (status);
	if (block != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "section %"
		    PRIu32 " holds payload bytes after its last", r->id));
	r->open = false;
	return (CM2_OK);
}

cm2_status_t
snap_read_end(snap_reader_t *r, cm2_sha256_digest_t *digest,
    cm2_error_t *error)
{
	cm2_sha256_digest_t computed;
	cm2_status_t status;
	uint8_t extra;
	size_t got;

	if (r->open)
		cm2_fatal("snap_read_end: section %" PRIu32 " is still open",
		    r->id);
	status = take(r, &extra, 1, &got, error);
	if (status == CM2_OK && got > 0)
		status = cm2_error_set(error, CM2_ERR_INVALID,
		    "bytes after the last section");
	if (status != CM2_OK) {
		snap_read_free(r);
		return (status);
	}
	cm2_sha256_end(&r->hash, &computed);
	free(r);
	if (digest != NULL)
		*digest = computed;
	return (CM2_OK);
}

void
snap_read_free(snap_reader_t *r)
{
	if (r == NULL)
		return;
	free(r);
}

/*
 * The next block's length, which must be a data block's or the end
 * marker's; a data block may not follow a short one in the section.
 */
static cm2_status_t
next_block(snap_reader_t *r, uint32_t *length, cm2_error_t *error)
{
	uint8_t bytes[SNAP_LENGTH_BYTES];
	cm2_status_t status;
	uint32_t block;

	status = take_exactly(r, bytes, sizeof(bytes), "a block's length",
	    error);
	if (status != CM2_OK)
		return (status);
	block = get_le32(bytes);
	if (block > SNAP_BLOCK_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID, "section %"
		    PRIu32 ": a block of %" PRIu32 " bytes, more than %u",
		    r->id, block, SNAP_BLOCK_MAX));
	if (block > 0 && r->short_seen)
		return (cm2_error_set(error, CM2_ERR_INVALID, "section %"
		    PRIu32 ": a data block after a short one", r->id));
	if (block > 0 && block < SNAP_BLOCK_MAX)
		r->short_seen = true;
	r->block_left = block;
	*length = block;
	return (CM2_OK);
}

/* Exactly length bytes, or CM2_ERR_INVALID naming what the file cut. */
static cm2_status_t
take_exactly(snap_reader_t *r, void *bytes, size_t length, const char *what,
    cm2_error_t *error)
{
	cm2_status_t status;
	size_t got;

	status = take(r, bytes, length, &got, error);
	if (status != CM2_OK)
		return (status);
	if (got < length)
		return (cm2_error_set(error, CM2_ERR_INVALID, "the snapshot "
		    "ends inside %s", what));
	return (CM2_OK);
}

/*
 * Up to length bytes, fewer only at the end of the file, each hashed as
 * it is handed out; a read error is CM2_ERR_IO.
 */
static cm2_status_t
take(snap_reader_t *r, void *bytes, size_t length, size_t *got,
    cm2_error_t *error)
{
	uint8_t *next = bytes;

	*got = 0;
	while (length > 0) {
		size_t part;

		if (r->start == r->end) {
			ssize_t read_bytes = read(r->fd, r->buffer,
			    sizeof(r->buffer));

			if (read_bytes < 0 && errno == EINTR)
				continue;
			if (read_bytes < 0)
				return (cm2_error_set(error, CM2_ERR_IO,
				    "reading the snapshot: %s",
				    strerror(errno)));
			if (read_bytes == 0)
				return (CM2_OK);
			r->start = 0;
			r->end = (size_t)read_bytes;
		}
		part = r->end - r->start;
		if (part > length)
			part = length;
		bcopy(r->buffer + r->start, next, part);
		cm2_sha256_update(&r->hash, next, part);
		r->start += part;
		next += part;
		length -= part;
		*got += part;
	}
	return (CM2_OK);
}

static void
put_le32(uint8_t *bytes, uint32_t value)
{
	for (int i = 0; i < 4; i++)
		bytes[i] = (uint8_t)(value >> (8 * i));
}

static uint32_t
get_le32(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
	    (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24);
}

void
snap_frame_layout(const cm2_schema_writer_t *out)
{
	cm2_schema_put_text(out, "frame magic=");
	cm2_schema_put_bytes(out, snap_magic, SNAP_MAGIC_BYTES - 1);
	cm2_schema_put_text(out, " route-bytes=1 digest-bytes=");
	cm2_schema_put_decimal(out, CM2_SHA256_DIGEST_SIZE);
	cm2_schema_put_text(out, " id-bytes=");
	cm2_schema_put_decimal(out, SNAP_ID_BYTES);
	cm2_schema_put_text(out, " length-bytes=");
	cm2_schema_put_decimal(out, SNAP_LENGTH_BYTES);
	cm2_schema_put_text(out, " block-bytes=");
	cm2_schema_put_decimal(out, SNAP_BLOCK_MAX);
	cm2_schema_put_text(out, " blocks=full-then-short\n");
}

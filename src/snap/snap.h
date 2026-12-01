/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine snapshot's container (docs/design-snapshot.md 5.2, 7.2):
 * a 41-byte header, then one section per root of the machine's root
 * table, and nothing after the last.
 *
 * The header is the magic "CM2SNAP" and a NUL byte, the stream's route
 * byte and the layout digest. A section is its root's 4-byte id, then
 * blocks, each a 4-byte length L and L bytes: a data block has L from 1
 * to SNAP_BLOCK_MAX, and every data block but a section's last is full,
 * so a section has one encoding; the end marker, L = 0, ends the
 * section. Integers are little-endian. The snapshot digest is the
 * SHA-256 of every byte, which the writer and the reader compute as the
 * bytes pass.
 *
 * The container knows the route only as a byte, which the machine layer
 * checks, and the roots only by id and payload. Its reader takes the
 * bytes as untrusted input: every length is checked against the format's
 * rules and the caller's bound before anything is read into a buffer.
 * The writer and the reader stop the process through cm2_fatal() when
 * called out of order, such as a section begun inside another; no input
 * reaches those checks.
 */

#ifndef CM2_SNAP_SNAP_H
#define CM2_SNAP_SNAP_H

#include <stddef.h>
#include <stdint.h>

#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/sha256.h>

#include "core/schema.h"

#define SNAP_HEADER_BYTES	41
#define SNAP_MAGIC_BYTES	8
#define SNAP_ID_BYTES		4
#define SNAP_LENGTH_BYTES	4
#define SNAP_BLOCK_MAX		1048576u	/* longest data block */

/* The magic, a NUL byte included. */
extern const uint8_t	snap_magic[SNAP_MAGIC_BYTES];

typedef struct snap_writer snap_writer_t;	/* opaque */
typedef struct snap_reader snap_reader_t;	/* opaque */

/*
 * Write the header, the magic, route and layout, to fd and start the
 * snapshot digest over every byte written. Fails only with
 * CM2_ERR_NOMEM, with *w NULL; write errors are kept for
 * snap_write_end().
 */
cm2_status_t	snap_write_begin(int fd, uint8_t route,
		    const cm2_sha256_digest_t *layout,
		    cm2_fastpath_set_t fastpaths, snap_writer_t **w,
		    cm2_error_t *error);
/* Write root id's section id; no section may be open. */
void		snap_section_begin(snap_writer_t *w, uint32_t id);
/*
 * The sink a row's writer writes its payload to while a section is
 * open. It buffers at most one data block and writes each full one.
 */
const cm2_schema_writer_t *snap_section_sink(snap_writer_t *w);
/* Write the open section's last data block, if any, and its end marker. */
void		snap_section_end(snap_writer_t *w);
/*
 * Report the first write error as CM2_ERR_IO naming it, fill *digest,
 * which may be NULL, with the snapshot digest, and free w, whatever the
 * outcome. No section may be open.
 */
cm2_status_t	snap_write_end(snap_writer_t *w, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);

/*
 * Read the 41-byte header from fd and start the snapshot digest. Refuses
 * a header cut short or another magic with CM2_ERR_INVALID, then a
 * layout digest other than layout with CM2_ERR_UNSUPPORTED naming both;
 * a read error is CM2_ERR_IO. On success sets *route to the header's
 * route byte, for the caller to check. On failure *r is NULL and nothing
 * is left.
 */
cm2_status_t	snap_read_begin(int fd, const cm2_sha256_digest_t *layout,
		    cm2_fastpath_set_t fastpaths, snap_reader_t **r,
		    uint8_t *route, cm2_error_t *error);
/*
 * Read the next section's id and open the section; CM2_ERR_INVALID
 * naming both ids unless it is id, or naming id when the file ends
 * first. No section may be open.
 */
cm2_status_t	snap_section_open(snap_reader_t *r, uint32_t id,
		    cm2_error_t *error);
/*
 * Read exactly length bytes of the open section's payload, across data
 * blocks. CM2_ERR_INVALID if the section or the file ends first, a block
 * is longer than SNAP_BLOCK_MAX, or a data block shorter than
 * SNAP_BLOCK_MAX is followed by another.
 */
cm2_status_t	snap_section_read(snap_reader_t *r, void *bytes,
		    size_t length, cm2_error_t *error);
/*
 * Read the rest of the open section's payload into buffer and its length
 * into *length, then end the section. A payload longer than bound is
 * CM2_ERR_INVALID as soon as a block's length passes the bound, before
 * the block is read.
 */
cm2_status_t	snap_section_read_all(snap_reader_t *r, uint8_t *buffer,
		    size_t bound, size_t *length, cm2_error_t *error);
/*
 * End the open section; CM2_ERR_INVALID if payload bytes come before
 * its end marker.
 */
cm2_status_t	snap_section_close(snap_reader_t *r, cm2_error_t *error);
/*
 * After the last section: CM2_ERR_INVALID if any byte is left in fd,
 * otherwise fill *digest, which may be NULL, with the snapshot digest.
 * Frees r whatever the outcome. No section may be open.
 */
cm2_status_t	snap_read_end(snap_reader_t *r, cm2_sha256_digest_t *digest,
		    cm2_error_t *error);
/* Free r after a refusal, without the end's checks; NULL does nothing. */
void		snap_read_free(snap_reader_t *r);

/*
 * Write the framing line of the layout text, formatted from the
 * constants the reader and the writer use.
 */
void		snap_frame_layout(const cm2_schema_writer_t *out);

#endif /* CM2_SNAP_SNAP_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SHA-256 (FIPS 180-4). cm2 identifies every input by the SHA-256 of its
 * contents: the known-file table, recorded inputs, the FEBI EEPROM's
 * contents and control-store contents.
 *
 * The fast-path set decides whether the host's SHA-256 instructions may be
 * used; every path gives the same digest.
 */

#ifndef CM2_SHA256_H
#define CM2_SHA256_H

#include <stddef.h>
#include <stdint.h>

#include <cm2/cdefs.h>
#include <cm2/fastpath.h>

CM2_BEGIN_DECLS

#define CM2_SHA256_DIGEST_SIZE	32
#define CM2_SHA256_BLOCK_SIZE	64
/* Lowercase hexadecimal digest plus the terminating NUL. */
#define CM2_SHA256_HEX_SIZE	(2 * CM2_SHA256_DIGEST_SIZE + 1)

typedef struct cm2_sha256_digest {
	uint8_t	bytes[CM2_SHA256_DIGEST_SIZE];
} cm2_sha256_digest_t;

/*
 * A hash in progress. The members are private to sha256.c: the fast-path
 * set the hash began under, and the hash state (the chaining value, the
 * count of bits hashed and the partial block).
 */
typedef struct cm2_sha256_context {
	cm2_fastpath_set_t	private_fastpaths;
	uint32_t		private_state[8];
	uint64_t		private_bit_count;
	uint8_t			private_buffer[CM2_SHA256_BLOCK_SIZE];
} cm2_sha256_context_t;

/* Hash one buffer. */
void	cm2_sha256(const void *data, size_t length,
	    cm2_fastpath_set_t fastpaths, cm2_sha256_digest_t *digest);

/*
 * Hash a message given in pieces: cm2_sha256_begin(), cm2_sha256_update()
 * for each piece in order, then cm2_sha256_end(). The digest equals
 * cm2_sha256() of the pieces joined, however the message is split. The
 * fast-path set given to begin serves the whole hash. Begin must come
 * again before the context is used for another message.
 */
void	cm2_sha256_begin(cm2_sha256_context_t *context,
	    cm2_fastpath_set_t fastpaths);
void	cm2_sha256_update(cm2_sha256_context_t *context, const void *data,
	    size_t length);
void	cm2_sha256_end(cm2_sha256_context_t *context,
	    cm2_sha256_digest_t *digest);

/* Lowercase hexadecimal form, as sha256sum(1) and shasum(1) print it. */
void	cm2_sha256_format_hex(const cm2_sha256_digest_t *digest,
	    char hex[CM2_SHA256_HEX_SIZE]);

CM2_END_DECLS

#endif /* CM2_SHA256_H */

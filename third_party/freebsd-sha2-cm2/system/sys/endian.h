/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The parts of FreeBSD's <sys/endian.h> that sha256c.c uses: the byte-order
 * macros and the big-endian encoders and decoders. Neither macOS nor glibc
 * has this header. The functions work byte by byte, so they need no
 * alignment and behave the same on every host.
 */

#ifndef CM2_FREEBSD_SHA2_SYS_ENDIAN_H
#define CM2_FREEBSD_SHA2_SYS_ENDIAN_H

#include <sys/types.h>

#include <stdint.h>

#if defined(__linux__)
#include <endian.h>
#endif

/*
 * sha256c.c tests "BYTE_ORDER == BIG_ENDIAN"; with both undefined that
 * would be true and select the big-endian code on a little-endian host.
 */
#if !defined(BYTE_ORDER) || !defined(BIG_ENDIAN) || !defined(LITTLE_ENDIAN)
#error "byte-order macros are not defined on this host"
#endif

static inline void
be32enc(void *destination, uint32_t value)
{
	uint8_t *bytes = destination;

	bytes[0] = (uint8_t)(value >> 24);
	bytes[1] = (uint8_t)(value >> 16);
	bytes[2] = (uint8_t)(value >> 8);
	bytes[3] = (uint8_t)value;
}

static inline uint32_t
be32dec(const void *source)
{
	const uint8_t *bytes = source;

	return ((uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 |
	    (uint32_t)bytes[2] << 8 | (uint32_t)bytes[3]);
}

static inline void
be64enc(void *destination, uint64_t value)
{
	uint8_t *bytes = destination;

	be32enc(bytes, (uint32_t)(value >> 32));
	be32enc(bytes + 4, (uint32_t)value);
}

#endif /* CM2_FREEBSD_SHA2_SYS_ENDIAN_H */

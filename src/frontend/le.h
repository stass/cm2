/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Little-endian fields of fixed-size binary records: the felink frames and
 * the front-end recordings. Each reader takes a pointer to the field's
 * first byte inside a buffer the caller has already checked to be long
 * enough, and assembles the value byte by byte, so no alignment or host
 * byte order is assumed.
 */

#ifndef CM2_FRONTEND_LE_H
#define CM2_FRONTEND_LE_H

#include <stdint.h>

static inline uint16_t
le16_get(const uint8_t *bytes)
{
	return ((uint16_t)(bytes[0] | (uint16_t)bytes[1] << 8));
}

static inline uint32_t
le32_get(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
	    (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24);
}

static inline uint64_t
le64_get(const uint8_t *bytes)
{
	return ((uint64_t)le32_get(bytes) |
	    (uint64_t)le32_get(bytes + 4) << 32);
}

static inline void
le16_put(uint8_t *bytes, uint16_t value)
{
	bytes[0] = (uint8_t)value;
	bytes[1] = (uint8_t)(value >> 8);
}

static inline void
le32_put(uint8_t *bytes, uint32_t value)
{
	bytes[0] = (uint8_t)value;
	bytes[1] = (uint8_t)(value >> 8);
	bytes[2] = (uint8_t)(value >> 16);
	bytes[3] = (uint8_t)(value >> 24);
}

static inline void
le64_put(uint8_t *bytes, uint64_t value)
{
	le32_put(bytes, (uint32_t)value);
	le32_put(bytes + 4, (uint32_t)(value >> 32));
}

#endif /* CM2_FRONTEND_LE_H */

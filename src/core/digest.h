/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The 64-bit state digest every owner of machine state folds its state
 * into, for engine pairs and tests: FNV-1a over bytes. It tells two
 * states apart, as a comparison needs; it is no identity and nothing
 * persistent holds one. An owner hashes its members one by one, or its
 * saved form, never a struct whole, so no padding byte reaches it.
 */

#ifndef CM2_CORE_DIGEST_H
#define CM2_CORE_DIGEST_H

#include <stddef.h>
#include <stdint.h>

/* The digest of nothing, and the multiplier of each byte's step. */
#define CM2_DIGEST_BASIS	UINT64_C(0xcbf29ce484222325)
#define CM2_DIGEST_PRIME	UINT64_C(0x100000001b3)

/* Fold length bytes at data into digest. */
static inline uint64_t
cm2_digest_bytes(uint64_t digest, const void *data, size_t length)
{
	const uint8_t *byte = data;

	for (size_t i = 0; i < length; i++) {
		digest ^= byte[i];
		digest *= CM2_DIGEST_PRIME;
	}
	return (digest);
}

/* Fold a 64-bit value into digest, its low byte first. */
static inline uint64_t
cm2_digest_word(uint64_t digest, uint64_t word)
{
	for (unsigned int byte = 0; byte < 8; byte++) {
		digest ^= (word >> (8 * byte)) & 0xff;
		digest *= CM2_DIGEST_PRIME;
	}
	return (digest);
}

#endif /* CM2_CORE_DIGEST_H */

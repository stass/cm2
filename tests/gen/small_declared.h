/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The declared owner of tests/gen/small.schema: its struct comes from
 * this header, and the generated assertions hold it to the schema's
 * fields, in their order, sizes and types. The constants are the
 * counter's masks and reset values, which the generated assertions hold
 * within their bounds.
 */

#ifndef CM2_TESTS_GEN_SMALL_DECLARED_H
#define CM2_TESTS_GEN_SMALL_DECLARED_H

#include <stdbool.h>
#include <stdint.h>

#define SMALL_RANGES		UINT16_C(0x0007)
#define SMALL_RANGE_LOW		UINT16_C(0x0001)
#define SMALL_TRIM_MIDDLE	UINT16_C(0x0080)

/* A digest, an array typedef, which a pointer to it keeps whole. */
typedef uint8_t small_digest_t[8];

typedef struct small_flags {
	bool		lit;
	uint8_t		level;
	small_digest_t	digest;
	uint8_t		tag[2];
} small_flags_t;

#endif /* CM2_TESTS_GEN_SMALL_DECLARED_H */

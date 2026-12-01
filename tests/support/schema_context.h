/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The test schema's context: the parameters its hooks read, as a
 * machine's configuration would give them.
 */

#ifndef CM2_TESTS_SUPPORT_SCHEMA_CONTEXT_H
#define CM2_TESTS_SUPPORT_SCHEMA_CONTEXT_H

#include <stdint.h>

typedef struct schema_context {
	uint64_t	tick_limit;	/* sample.tick is below it */
	uint32_t	sections;	/* per_section's in use, 1 to 4 */
	uint32_t	cells;		/* a box's cells in use, 1 to 3 */
	uint8_t		level_limit;	/* sample_inner.level at most */
	uint8_t		cache_limit;	/* sample_scratch.cache at most */
} schema_context_t;

#endif /* CM2_TESTS_SUPPORT_SCHEMA_CONTEXT_H */

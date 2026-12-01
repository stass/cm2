/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * What the test schema, tests/support/state.schema, needs from hand-
 * written code before its types header: the constants its counts,
 * bounds and values name, and the declared owner's struct. The schema's
 * owners exist only to test state-gen's output and core/schema.c.
 */

#ifndef CM2_TESTS_SUPPORT_SCHEMA_SAMPLE_H
#define CM2_TESTS_SUPPORT_SCHEMA_SAMPLE_H

#include <stdint.h>

/* The elements of sample.words, of which sample.used are in use. */
#define SAMPLE_WORDS			5
/* sample.per_section's largest value, and its elements: one a section. */
#define SAMPLE_PER_SECTION_MAX		0x3ff
#define SAMPLE_SECTIONS_MAX		4
/* sample_pair.high after power-up. */
#define SAMPLE_PAIR_HIGH_POWER_UP	0x80
/* What sample_scratch.cache holds after power-up and after a restore. */
#define SAMPLE_CACHE_EMPTY		0xff
/* The words of a sample_cell, and the cells of a sample_box. */
#define SAMPLE_CELL_SLOTS		6
#define SAMPLE_BOX_CELLS		3

/* The declared owner: two bytes, declared here and not by the schema. */
typedef struct sample_pair {
	uint8_t	low;
	uint8_t	high;
} sample_pair_t;

/* A byte string with a C type of its own, ctype= of a bytes:8 field. */
typedef struct sample_digest {
	uint8_t	bytes[8];
} sample_digest_t;

#endif /* CM2_TESTS_SUPPORT_SCHEMA_SAMPLE_H */

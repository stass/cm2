/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The driver of tests/tools/seq-skip-allowlist.sh, compiled against the
 * decoder generated from a crafted field table (tests/data/seq-skip/).
 *
 *     seq-skip-allowlist FIELD
 *
 * It builds a word in the counting form of register 37, counting down,
 * and asks seq_skip_counting_word() about it with FIELD, a field of the
 * crafted table, zero and with each nonzero value up to 3: the first
 * must be accepted, every other refused. Exit status 0 when all hold, 1
 * when one does not, 2 on a usage error or an unknown field.
 *
 * Only seq_skip_counting.c and the decoder are linked, so the driver
 * supplies cm2_fatal(), the one library function they call.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/microcode.h>

#include "core/internal.h"
#include "seq/microword.h"
#include "seq/seq_skip.h"

#define COUNTING_REG	37
#define LARGEST_VALUE	3

void
cm2_fatal(const char *format, ...)
{
	va_list ap;

	va_start(ap, format);
	(void)fputs("seq-skip-allowlist: fatal: ", stderr);
	(void)vfprintf(stderr, format, ap);
	(void)fputc('\n', stderr);
	va_end(ap);
	abort();
}

/* Set field id of raw to value, which must fit. */
static void
set(cm2_microword_t *raw, microword_field_id_t id, uint32_t value)
{
	if (!microword_field_set(raw, id, value))
		cm2_fatal("field %s does not hold %u",
		    microword_fields[id].name, (unsigned int)value);
}

/* Whether the counting word with field set to value is accepted. */
static bool
accepted(microword_field_id_t field, uint32_t value)
{
	cm2_microword_t raw;
	microword_t u;

	bzero(&raw, sizeof(raw));
	set(&raw, MICROWORD_FIELD_SEQ_I, MICROWORD_SEQ_I_CONT);
	set(&raw, MICROWORD_FIELD_BOUND_CHK, MICROWORD_BOUND_CHK_NO_BOUNDS);
	set(&raw, MICROWORD_FIELD_LIT_VERT, MICROWORD_LIT_VERT_NA);
	set(&raw, MICROWORD_FIELD_DP_SOURCE, MICROWORD_DP_SOURCE_ZB);
	set(&raw, MICROWORD_FIELD_DP_ALU, MICROWORD_DP_ALU_SUBR);
	set(&raw, MICROWORD_FIELD_DP_CN, 0);
	set(&raw, MICROWORD_FIELD_DP_B, COUNTING_REG);
	set(&raw, MICROWORD_FIELD_DP_DESTINATION,
	    MICROWORD_DP_DESTINATION_RAMF);
	set(&raw, field, value);
	microword_set_parity(&raw);
	microword_decode(&raw, &u);
	return (seq_skip_counting_word(&u, COUNTING_REG, SEQ_COUNT_DOWN));
}

int
main(int argc, char **argv)
{
	microword_field_id_t field = MICROWORD_FIELD_COUNT;
	uint32_t largest;
	int failures = 0;

	if (argc != 2) {
		(void)fprintf(stderr, "usage: seq-skip-allowlist FIELD\n");
		return (2);
	}
	for (uint32_t f = 0; f < MICROWORD_FIELD_COUNT; f++) {
		if (strcmp(microword_fields[f].name, argv[1]) == 0)
			field = (microword_field_id_t)f;
	}
	if (field == MICROWORD_FIELD_COUNT) {
		(void)fprintf(stderr, "seq-skip-allowlist: no field %s\n",
		    argv[1]);
		return (2);
	}

	if (!accepted(field, 0)) {
		(void)printf("FAIL seq-skip-allowlist: the counting word with "
		    "%s 0 is refused\n", argv[1]);
		failures++;
	}
	largest = microword_fields[field].width >= 2 ? LARGEST_VALUE : 1;
	for (uint32_t value = 1; value <= largest; value++) {
		if (accepted(field, value)) {
			(void)printf("FAIL seq-skip-allowlist: the counting "
			    "word with %s %u is accepted\n", argv[1],
			    (unsigned int)value);
			failures++;
		}
	}
	return (failures == 0 ? 0 : 1);
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The counting word of an idle loop: the one word of a period that may
 * read the register that changes from period to period. Idle skipping
 * advances that register in closed form, which is sound only when the
 * register's value reaches nothing but its own update and the status the
 * next word may test. The word's DP fields must compute c + 1 or c - 1
 * for every value of c and write the result to c alone; every other
 * field must either decode to 0 or be one that steers the core, times
 * the slot or selects a source without taking the 2901's output anywhere
 * (the allowlist); and the generated read sets must show that the
 * word's records read neither the Y bus nor bound_error, the two view
 * members that carry the 2901's output into formation.
 *
 * The allowlist is indexed by the generated field enumeration, and an
 * entry it does not name means "must decode to 0". A field the table
 * gains is therefore refused until a reason admits it: an omission makes
 * a loop stepped, never skipped wrongly. This file needs only the
 * decoder, so a test build compiles it against a table with an added
 * field and checks the refusal.
 */

#include <stdbool.h>
#include <stdint.h>

#include "seq/microword.h"
#include "seq/seq_skip.h"

/* What the counting word may hold in a field. */
typedef enum counting_field_rule {
	FIELD_ZERO,		/* must decode to 0: every field not named */
	FIELD_FREE,		/* steers, times or selects: any value */
	FIELD_COUNTING,		/* the counting form's own, checked by it */
	FIELD_NO_BOUNDS		/* BOUND-CHK: only NO-BOUNDS */
} counting_field_rule_t;

static const counting_field_rule_t
    counting_field_rules[MICROWORD_FIELD_COUNT] = {
	[MICROWORD_FIELD_DP_SOURCE] = FIELD_COUNTING,
	[MICROWORD_FIELD_DP_ALU] = FIELD_COUNTING,
	[MICROWORD_FIELD_DP_DESTINATION] = FIELD_COUNTING,
	[MICROWORD_FIELD_DP_CN] = FIELD_COUNTING,
	[MICROWORD_FIELD_DP_A] = FIELD_COUNTING,
	[MICROWORD_FIELD_DP_B] = FIELD_COUNTING,
	[MICROWORD_FIELD_YBUS_SRC_SEL] = FIELD_FREE,
	[MICROWORD_FIELD_DBUS_SRC_SEL] = FIELD_FREE,
	[MICROWORD_FIELD_LIT] = FIELD_FREE,
	[MICROWORD_FIELD_ALU_SF] = FIELD_FREE,
	[MICROWORD_FIELD_INSTR_5] = FIELD_FREE,
	[MICROWORD_FIELD_INSTR_10] = FIELD_FREE,
	[MICROWORD_FIELD_LIT_20_SF] = FIELD_FREE,
	[MICROWORD_FIELD_LIT_16_SF] = FIELD_FREE,
	[MICROWORD_FIELD_NA_SF] = FIELD_FREE,
	[MICROWORD_FIELD_COUNT_SF] = FIELD_FREE,
	[MICROWORD_FIELD_LIT_VERT] = FIELD_FREE,
	[MICROWORD_FIELD_ODD_PARITY] = FIELD_FREE,
	[MICROWORD_FIELD_INVT_BR] = FIELD_FREE,
	[MICROWORD_FIELD_BR_CNTL] = FIELD_FREE,
	[MICROWORD_FIELD_SEQ_I] = FIELD_FREE,
	[MICROWORD_FIELD_BR_BUS_SRC_SEL] = FIELD_FREE,
	[MICROWORD_FIELD_BOUND_CHK] = FIELD_NO_BOUNDS,
	[MICROWORD_FIELD_WCS_SP_1] = FIELD_FREE,
	[MICROWORD_FIELD_WCS_SP_2] = FIELD_FREE,
	[MICROWORD_FIELD_CLK_CNTL] = FIELD_FREE,
	[MICROWORD_FIELD_REF_CNTL] = FIELD_FREE,
	[MICROWORD_FIELD_SYNC_CNTL] = FIELD_FREE,
	[MICROWORD_FIELD_WCS_SP_3] = FIELD_FREE,
	[MICROWORD_FIELD_WCS_SP_4] = FIELD_FREE,
	[MICROWORD_FIELD_WCS_SP_5] = FIELD_FREE,
	[MICROWORD_FIELD_WCS_SP_6] = FIELD_FREE,
	[MICROWORD_FIELD_WCS_SP_7] = FIELD_FREE,
	[MICROWORD_FIELD_WCS_SP_8] = FIELD_FREE,
	[MICROWORD_FIELD_WCS_SP_9] = FIELD_FREE,
};

static bool	counting_datapath(const microword_t *u, uint32_t c,
		    seq_count_t count);
static bool	field_allowed(const microword_t *u, microword_field_id_t field);

bool
seq_skip_counting_word(const microword_t *u, uint32_t c, seq_count_t count)
{
	microword_reads_t reads;

	if (!counting_datapath(u, c, count))
		return (false);
	for (uint32_t f = 0; f < MICROWORD_FIELD_COUNT; f++) {
		if (!field_allowed(u, (microword_field_id_t)f))
			return (false);
	}
	microword_reads(u, &reads);
	if ((reads.view & (MICROWORD_VIEW_YBUS | MICROWORD_VIEW_BOUND_ERROR)) !=
	    0)
		return (false);
	return (true);
}

/*
 * The DP fields of a counting word. The source selects register c as
 * the S operand and zero as R: ZB with DP-B = c, or ZA with DP-A =
 * DP-B = c. ADD with a carry in of 1 then computes c + 1 and SUBR (S
 * minus R, with the carry in 0 borrowing one) c - 1, for every c. RAMF
 * and RAMA write the result to register DP-B, which is c, and shift
 * nothing; RAMA also puts the A operand on the 2901's output, which the
 * allowlist keeps from leaving the datapath.
 */
static bool
counting_datapath(const microword_t *u, uint32_t c, seq_count_t count)
{
	bool operands, function, destination;

	operands = u->dp_b == c &&
	    (u->dp_source == MICROWORD_DP_SOURCE_ZB ||
	    (u->dp_source == MICROWORD_DP_SOURCE_ZA && u->dp_a == c));
	switch (count) {
	case SEQ_COUNT_UP:
		function = u->dp_alu == MICROWORD_DP_ALU_ADD && u->dp_cn == 1;
		break;
	case SEQ_COUNT_DOWN:
		function = u->dp_alu == MICROWORD_DP_ALU_SUBR && u->dp_cn == 0;
		break;
	case SEQ_COUNT_NONE:
	default:
		function = false;
		break;
	}
	destination = u->dp_destination == MICROWORD_DP_DESTINATION_RAMF ||
	    u->dp_destination == MICROWORD_DP_DESTINATION_RAMA;
	return (operands && function && destination);
}

static bool
field_allowed(const microword_t *u, microword_field_id_t field)
{
	uint32_t value = microword_field_value(u, field);

	switch (counting_field_rules[field]) {
	case FIELD_FREE:
	case FIELD_COUNTING:
		return (true);
	case FIELD_NO_BOUNDS:
		return (value == MICROWORD_BOUND_CHK_NO_BOUNDS);
	case FIELD_ZERO:
	default:
		return (value == 0);
	}
}

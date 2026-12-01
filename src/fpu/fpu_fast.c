/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FPU models' host fast path, fpu-host (docs/design-fpu.md 6.4): one
 * single-precision operation over up to one block's lanes on the host's
 * own arithmetic, for the lanes inside a domain where the host's result
 * equals the reference wrapper's by construction. Both operands are
 * normal (exponent field 1 to 254) and the result's exponent field is 2
 * to 254, so no denormal, exponent-255, underflow or overflow rule of
 * either Weitek part applies, and both parts deliver the correctly
 * rounded result under round to nearest even [WTL3132 p. 43; NS32580
 * p. 22; WT3X64 p. 18]. Every other lane is the caller's to send to the
 * wrapper.
 *
 * Exactness comes from values, never from the host's flag register: a
 * product of two singles, and a sum of two whose exponents differ by at
 * most 28, is exact in double precision, so such a lane is exact when
 * its single result widened equals the double result; a sum whose
 * exponents differ by more is inexact.
 *
 * The host's controls are set to round to nearest even with every
 * flushing mode off for the kernel alone, and the embedding program's
 * controls and flags are restored on every exit (platform/fpenv.h). The
 * file is compiled with -ffp-contract=off, so no multiply and add fuse
 * into one rounding.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "fpu/fpu_impl.h"
#include "platform/fpenv.h"

#define EXPONENT_SHIFT		23
#define EXPONENT_MASK		0xffu
#define SUM_EXACT_SPREAD	28	/* 24 + 28 + 1 bits fit a double */

static float
float_of(uint32_t bits)
{
	float f;

	memcpy(&f, &bits, sizeof(f));
	return (f);
}

static uint32_t
bits_of(float f)
{
	uint32_t bits;

	memcpy(&bits, &f, sizeof(bits));
	return (bits);
}

static uint32_t
exponent_of(uint32_t bits)
{
	return ((bits >> EXPONENT_SHIFT) & EXPONENT_MASK);
}

uint32_t
fpu_fast_lanes(fpu_fast_op_t op, const uint32_t *a, const uint32_t *b,
    uint32_t count, uint32_t *value, bool *inexact)
{
	cm2_fpenv_t saved;
	uint32_t in_domain = 0;

	if (count > FPU_FAST_LANES || !cm2_fpenv_available())
		return (0);
	cm2_fpenv_enter(&saved);
	for (uint32_t j = 0; j < count; j++) {
		uint32_t ea = exponent_of(a[j]), eb = exponent_of(b[j]);
		float fa = float_of(a[j]), fb = float_of(b[j]);
		double exact;
		float result;
		uint32_t er, spread;
		bool double_is_exact;

		switch (op) {
		case FPU_FAST_ADD:
			result = fa + fb;
			exact = (double)fa + (double)fb;
			break;
		case FPU_FAST_SUB:
			result = fa - fb;
			exact = (double)fa - (double)fb;
			break;
		case FPU_FAST_NEG_MUL:
			result = -(fa * fb);
			exact = -((double)fa * (double)fb);
			break;
		case FPU_FAST_MUL:
		default:
			result = fa * fb;
			exact = (double)fa * (double)fb;
			break;
		}
		value[j] = bits_of(result);
		spread = ea > eb ? ea - eb : eb - ea;
		/* Whether `exact`, the double result, is the exact one. */
		double_is_exact = op == FPU_FAST_MUL ||
		    op == FPU_FAST_NEG_MUL || spread <= SUM_EXACT_SPREAD;
		inexact[j] = !double_is_exact || (double)result != exact;

		er = exponent_of(value[j]);
		if (ea >= 1 && ea <= 254 && eb >= 1 && eb <= 254 && er >= 2 &&
		    er <= 254)
			in_domain |= UINT32_C(1) << j;
	}
	cm2_fpenv_leave(&saved);
	return (in_domain);
}

/*
 * An in-domain result is a normal single, never zero: the WTL3132 gives
 * it Zero clear and Condition by its sign, with no range event and no
 * labelled reading, since no deviation of WTL3132 p. 43 applies.
 */
void
w32_fast_outcome(uint32_t value, w32_outcome_t *out)
{
	out->value = value;
	out->zero = false;
	out->condition = (value >> 31) != 0;
	out->overflow = false;
	out->underflow = false;
	out->readings = 0;
}

/*
 * On the WTL3164 an in-domain result, in the register's high half, raises
 * at most INX, a result exception, and its status code is its class by
 * sign and exactness [WTL3164 p. 64]; its FPEX follows when the node
 * enables INX [p. 73]. It has no carry and no compare condition. The
 * entries the lane rests on are w64_readings()'s, as for any lane.
 */
void
w64_fast_outcome(uint32_t value, bool inexact, uint8_t sr2,
    w64_outcome_t *out)
{
	bool negative = (value >> 31) != 0;

	out->value = (uint64_t)value << 32;
	out->exceptions = inexact ? W64_EXC_INX : 0;
	if (inexact)
		out->code = negative ? W64_CODE_INEXACT_NEG :
		    W64_CODE_INEXACT_POS;
	else
		out->code = negative ? W64_CODE_EXACT_NEG : W64_CODE_EXACT_POS;
	out->source_fpex = false;
	out->result_fpex = (out->exceptions & sr2 & W64_SR2_ENABLES) != 0;
	out->carry = false;
	out->condition = false;
}

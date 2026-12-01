/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The WTL3132's reference arithmetic (docs/design-fpu.md 6.3): the one
 * caller of SoftFloat for the WTL3132, one lane at a time.
 *
 * The six arithmetic functions (fsubr, fsub, fadd, fmna, fmns, fmac) run
 * in four steps on bit patterns:
 *
 * 1. Each operand becomes a double. A denormal becomes zero with its sign
 *    [WTL3132 p. 43]. An operand whose exponent field is 255 is not taken
 *    as an infinity or a NaN [WTL3132 p. 43]: the ALU-only functions clear
 *    its fraction, as the data sheet's clamp of NaNs to infinity does
 *    [WTL3132 p. 14], and take it as the finite 1.0 x 2^128, while the
 *    fused functions take it as the finite 1.f x 2^128
 *    (wtl3132-special-operands). Every operand is then exact in double
 *    precision.
 * 2. The operation runs in double precision rounded to odd. A product of
 *    two such doubles is exact, so a fused function rounds once, with no
 *    rounding between the multiply and the add (wtl3132-fused-rounding).
 * 3. The double is rounded to 24 bits, to nearest even [WTL3132 p. 43],
 *    with an unbounded exponent: scaled by a power of two into [1, 2),
 *    converted to single precision, and the exponent put back. Rounding
 *    to odd in 53 bits and then to nearest even in 24 is the correctly
 *    rounded result, since 53 >= 24 + 2 and neither rounding meets a range
 *    limit (Boldo and Melquiond, IEEE Trans. Computers 57(4), 2008,
 *    Theorem 3). Every exact result of these functions is zero or a
 *    multiple of 2^-298 below 2^260, so the odd-rounded double is normal.
 * 4. A rounded magnitude of 2^128 or more is the infinity of the result's
 *    sign and overflows [WTL3132 pp. 27, 43]; a rounded magnitude below
 *    2^-126 is tiny, and becomes zero with the result's sign
 *    (wtl3132-underflow: tininess judged after rounding).
 *
 * The wrapper uses no host floating point: values are bit patterns,
 * exponents are adjusted in integer arithmetic, and the arithmetic is
 * SoftFloat's, whose controls it sets at every call and whose
 * thread-local state it restores on return.
 */

#include <stdbool.h>
#include <stdint.h>

#include "fpu/fpu_arith.h"
#include "fpu/softfloat_cm2.h"

/* Single-precision fields. */
#define F32_SIGN		UINT32_C(0x80000000)
#define F32_MAGNITUDE		UINT32_C(0x7fffffff)
#define F32_FRACTION		UINT32_C(0x007fffff)
#define F32_FRACTION_BITS	23
#define F32_EXPONENT_MAX	255U
#define F32_BIAS		127
#define F32_INFINITY		UINT32_C(0x7f800000)

/* Double-precision fields. */
#define F64_SIGN		UINT64_C(0x8000000000000000)
#define F64_MAGNITUDE		UINT64_C(0x7fffffffffffffff)
#define F64_FRACTION		UINT64_C(0x000fffffffffffff)
#define F64_FRACTION_BITS	52
#define F64_BIAS		1023

/* The bits a single's fraction moves up by to become a double's. */
#define FRACTION_WIDENING	(F64_FRACTION_BITS - F32_FRACTION_BITS)

/* 2^-126, the smallest normal single, as a double's exponent field. */
#define F64_FIELD_OF_2_M126	((uint32_t)(F64_BIAS - 126))

/* fix's range test and its 24-bit two's-complement result [WTL3132 p. 42]. */
#define FIX_RANGE_LIMIT		UINT32_C(0x4a800000)	/* 2^22 */
#define FIX_MAX			INT32_C(0x007fffff)
#define FIX_MIN			(-INT32_C(0x00800000))

/* flut's result for an operand read as zero [WTL3132 p. 40]. */
#define FLUT_OF_ZERO		UINT32_C(0x7fffffff)

static uint32_t
f32_exponent_field(uint32_t bits)
{
	return ((bits >> F32_FRACTION_BITS) & F32_EXPONENT_MAX);
}

static uint32_t
f64_exponent_field(uint64_t bits)
{
	return ((uint32_t)(bits >> F64_FRACTION_BITS) & 0x7ffU);
}

static bool
f64_is_zero(uint64_t bits)
{
	return ((bits & F64_MAGNITUDE) == 0);
}

/* Set every SoftFloat control the next call reads, and clear its flags. */
static void
softfloat_prepare(uint_fast8_t rounding_mode)
{
	softfloat_roundingMode = rounding_mode;
	softfloat_detectTininess = softfloat_tininess_afterRounding;
	softfloat_exceptionFlags = 0;
}

/*
 * Step 1: an operand as an exact double. fused selects the fused
 * functions' reading of an exponent-255 operand (1.f x 2^128) over the
 * ALU-only functions' (1.0 x 2^128). *special is set for such an operand.
 */
static uint64_t
operand_double(uint32_t bits, bool fused, bool *special)
{
	uint64_t sign = (uint64_t)(bits & F32_SIGN) << 32;
	uint32_t field = f32_exponent_field(bits);
	uint64_t fraction = bits & F32_FRACTION;

	if (field == 0)
		return (sign);
	if (field == F32_EXPONENT_MAX) {
		*special = true;
		if (!fused)
			fraction = 0;
	}
	/* A single's field e is the double's field e - 127 + 1023. */
	return (sign | (uint64_t)(field + (uint32_t)(F64_BIAS - F32_BIAS)) <<
	    F64_FRACTION_BITS | fraction << FRACTION_WIDENING);
}

/*
 * Steps 3 and 4: round a double to 24 bits with an unbounded exponent,
 * then take the single range's limits. The double is normal or zero (step
 * 2 gives no denormal). Sets *overflow or *underflow for a rounded
 * magnitude at or above 2^128 or below 2^-126.
 */
static uint32_t
round_to_single(uint64_t value, bool *overflow, bool *underflow)
{
	uint32_t sign = (uint32_t)(value >> 32) & F32_SIGN;
	uint32_t field = f64_exponent_field(value);
	uint64_t in_binade;
	uint32_t rounded, rounded_field;
	int32_t exponent;

	if (f64_is_zero(value))
		return (sign);

	/*
	 * Scale into [1, 2) by giving the double the exponent field of 1.0,
	 * round that to single precision, and add the scaled-out exponent
	 * back to the rounded value's: rounding may carry into 2.0.
	 */
	in_binade = (value & (F64_SIGN | F64_FRACTION)) |
	    (uint64_t)F64_BIAS << F64_FRACTION_BITS;
	softfloat_prepare(softfloat_round_near_even);
	rounded = f64_to_f32((float64_t){ .v = in_binade }).v;
	rounded_field = f32_exponent_field(rounded);
	exponent = (int32_t)field - F64_BIAS + (int32_t)rounded_field;

	if (exponent >= (int32_t)F32_EXPONENT_MAX) {
		*overflow = true;
		return (sign | F32_INFINITY);
	}
	if (exponent <= 0) {
		*underflow = true;
		return (sign);
	}
	return (sign | (uint32_t)exponent << F32_FRACTION_BITS |
	    (rounded & F32_FRACTION));
}

static bool
is_fused(w32_function_t function)
{
	return (function == W32_FMNA || function == W32_FMNS ||
	    function == W32_FMAC);
}

/*
 * The six arithmetic functions. The sum of an addend pair is formed as
 * x + y with the subtrahend's sign inverted, which is exact before the
 * rounding, so the exact-zero rule sees the addends as the sum does.
 */
static void
arithmetic(w32_function_t function, const w32_operands_t *in,
    w32_outcome_t *out)
{
	bool fused = is_fused(function), special = false;
	bool multiply = fused && in->b_is_zero;
	uint64_t a, m = 0, b = 0, x, y, exact;

	a = operand_double(in->a, fused, &special);
	if (fused)
		m = operand_double(in->m, true, &special);
	if (!multiply)
		b = operand_double(in->b, fused, &special);
	if (special)
		out->readings |= W32_READ_SPECIAL_OPERANDS;

	/*
	 * Step 2, as x + y rounded to odd. For a fused function x is the
	 * product, exact in double precision; with ABin the constant 0.0 it
	 * is a multiply, whose result is the product, negated for fmna and
	 * fmns [WTL3132 pp. 13, 43] (wtl3132-zero-sign for the negation).
	 */
	softfloat_prepare(softfloat_round_odd);
	switch (function) {
	case W32_FSUBR:
		x = b;
		y = a ^ F64_SIGN;
		break;
	case W32_FSUB:
		x = a;
		y = b ^ F64_SIGN;
		break;
	case W32_FADD:
		x = a;
		y = b;
		break;
	case W32_FMNA:
		x = f64_mul((float64_t){ .v = a }, (float64_t){ .v = m }).v ^
		    F64_SIGN;
		y = b;
		break;
	case W32_FMNS:
		x = f64_mul((float64_t){ .v = a }, (float64_t){ .v = m }).v ^
		    F64_SIGN;
		y = b ^ F64_SIGN;
		break;
	case W32_FMAC:
	case W32_FABS:		/* the monadic functions never come here */
	case W32_FLOAT:
	case W32_FIX:
	case W32_FLUT:
		x = f64_mul((float64_t){ .v = a }, (float64_t){ .v = m }).v;
		y = b;
		break;
	}
	if (multiply) {
		/*
		 * The sum -p + 0.0 would differ from -p only for p = +0,
		 * which fmna turns into -0; fmns's -p - 0.0 never differs.
		 */
		if (function == W32_FMNA && x == F64_SIGN)
			out->readings |= W32_READ_ZERO_SIGN;
		exact = x;
	} else {
		if (fused && !f64_is_zero(b))
			out->readings |= W32_READ_FUSED_ROUNDING;
		softfloat_prepare(softfloat_round_odd);
		exact = f64_add((float64_t){ .v = x }, (float64_t){ .v = y }).v;
		/*
		 * An exact zero sum is +0. Under IEEE rounding to nearest it
		 * would be -0 only when both addends are -0.
		 */
		if (f64_is_zero(exact)) {
			if (x == F64_SIGN && y == F64_SIGN)
				out->readings |= W32_READ_ZERO_SIGN;
			exact = 0;
		}
	}

	/*
	 * The odd-rounded double lies below 2^-126 exactly when the exact
	 * result does: rounding to odd is monotone and 2^-126 has an even
	 * last bit. The two tininess tests part on such results.
	 */
	if (!f64_is_zero(exact) &&
	    f64_exponent_field(exact) < F64_FIELD_OF_2_M126)
		out->readings |= W32_READ_UNDERFLOW;

	/* Steps 3 and 4, then the flags of step 5. */
	out->value = round_to_single(exact, &out->overflow, &out->underflow);
	out->zero = (out->value & F32_MAGNITUDE) == 0;
	out->condition = out->zero || (out->value & F32_SIGN) != 0;
}

/*
 * fabs clears the sign, flushes a denormal to +0 and gives +infinity for
 * an operand with exponent field 255; it tests for zero only when M1 is
 * 0 [WTL3132 pp. 14, 27, 43].
 */
static void
absolute(const w32_operands_t *in, w32_outcome_t *out)
{
	uint32_t field = f32_exponent_field(in->a);

	if (field == 0)
		out->value = 0;
	else if (field == F32_EXPONENT_MAX)
		out->value = F32_INFINITY;
	else
		out->value = in->a & F32_MAGNITUDE;
	out->zero = !in->m1 && out->value == 0;
	out->condition = out->zero;
}

/*
 * float converts bits 23:0 as a 24-bit two's-complement integer, exactly
 * (wtl3132-float-range: bits 31:24 are ignored). Its range test, which
 * the control writes into Condition under M1, finds bits 31:24 that are
 * not bit 23's sign extension [WTL3132 p. 42].
 */
static void
integer_to_float(const w32_operands_t *in, w32_outcome_t *out)
{
	uint32_t low = in->a & UINT32_C(0x00ffffff);
	uint32_t extension = (low & UINT32_C(0x00800000)) != 0 ?
	    UINT32_C(0xff000000) : 0;
	int32_t integer;

	if ((in->a & UINT32_C(0xff000000)) != extension) {
		out->condition = true;
		out->readings |= W32_READ_FLOAT_RANGE;
	}
	/* The 24-bit value, sign-extended without a signed overflow. */
	integer = extension != 0 ? -(int32_t)(UINT32_C(0x01000000) - low) :
	    (int32_t)low;
	softfloat_prepare(softfloat_round_near_even);
	out->value = i32_to_f32(integer).v;
}

/* The integer fix gives under one rounding mode, before the clamp. */
static int32_t
fix_rounded(uint32_t bits, uint_fast8_t rounding_mode)
{
	softfloat_prepare(rounding_mode);
	return ((int32_t)f32_to_i32((float32_t){ .v = bits }, rounding_mode,
	    false));
}

/* An integer clamped to fix's 24-bit range, sign-extended to 32 bits. */
static uint32_t
fix_clamped(int32_t integer)
{
	if (integer > FIX_MAX)
		integer = FIX_MAX;
	else if (integer < FIX_MIN)
		integer = FIX_MIN;
	return ((uint32_t)integer);
}

/*
 * fix rounds toward -infinity when M1 is 0 and to nearest when M1 is 1,
 * clamps to 0x007FFFFF or 0xFF800000, gives a 24-bit two's-complement
 * result sign-extended to 32 bits, flushes a denormal to 0 and clamps an
 * operand with exponent field 255 by its sign [WTL3132 pp. 37, 42, 43].
 * Its range test finds a magnitude above 2^22 [WTL3132 p. 42]. Ties to
 * nearest go to even (wtl3132-fix), which decides a result where ties
 * away from zero would give another in-range integer.
 */
static void
float_to_integer(const w32_operands_t *in, w32_outcome_t *out)
{
	uint32_t field = f32_exponent_field(in->a);
	bool negative = (in->a & F32_SIGN) != 0;
	int32_t even, away;

	out->condition = (in->a & F32_MAGNITUDE) > FIX_RANGE_LIMIT;
	if (field == 0) {
		out->value = 0;
		return;
	}
	/*
	 * Any operand of 2^24 or more, exponent field 255 included, lies
	 * beyond the 24-bit range, and a 32-bit conversion of it would
	 * overflow, so it is clamped by its sign before converting.
	 */
	if (field >= (uint32_t)(F32_BIAS + 24)) {
		out->value = fix_clamped(negative ? FIX_MIN - 1 : FIX_MAX + 1);
		return;
	}
	if (!in->m1) {
		out->value = fix_clamped(fix_rounded(in->a,
		    softfloat_round_min));
		return;
	}
	even = fix_rounded(in->a, softfloat_round_near_even);
	away = fix_rounded(in->a, softfloat_round_near_maxMag);
	if (fix_clamped(even) != fix_clamped(away))
		out->readings |= W32_READ_FIX;
	out->value = fix_clamped(even);
}

/*
 * flut gives a seed for a reciprocal and changes no flag [WTL3132 pp.
 * 40-41]. No source gives the seed ROM, so a formula stands in for it
 * (wtl3132-flut-table): for an operand of sign s, exponent field e from
 * 1 to 252 and fraction index i (its top seven fraction bits), sign s,
 * exponent field 253 - e and the significand 2 / (1 + (i + 1/2) / 128)
 * rounded to eight significant bits, to nearest even. In units of 2^-7
 * the significand is 65536 / (257 + 2i), between 128.25 and 255.004, so
 * it rounds to 128 to 255 and never carries out of [1, 2); its quotient
 * has an odd divisor, so it is never a tie. A zero or denormal, which
 * the chip reads as zero, gives 0x7FFFFFFF [WTL3132 p. 40]; exponent
 * fields 253 and 254, whose reciprocals lie below the normal range, and
 * 255, which the data sheet gives zero above 0x7F800000, give zero with
 * the operand's sign.
 */
static void
reciprocal_seed(const w32_operands_t *in, w32_outcome_t *out)
{
	uint32_t field = f32_exponent_field(in->a);
	uint32_t sign = in->a & F32_SIGN;
	uint32_t index, divisor, quotient, remainder, significand;

	out->readings |= W32_READ_FLUT_TABLE;
	if (field == 0) {
		out->value = FLUT_OF_ZERO;
		return;
	}
	if (field > 252) {
		out->value = sign;
		return;
	}
	index = (in->a >> (F32_FRACTION_BITS - 7)) & 0x7fU;
	divisor = 257U + 2U * index;
	quotient = 65536U / divisor;
	remainder = 65536U % divisor;
	if (2U * remainder > divisor)
		quotient++;
	significand = quotient - 128U;		/* the seven fraction bits */
	out->value = sign | (253U - field) << F32_FRACTION_BITS |
	    significand << (F32_FRACTION_BITS - 7);
}

static void
compute(w32_function_t function, const w32_operands_t *in,
    w32_outcome_t *out)
{
	switch (function) {
	case W32_FSUBR:
	case W32_FSUB:
	case W32_FADD:
	case W32_FMNA:
	case W32_FMNS:
	case W32_FMAC:
		arithmetic(function, in, out);
		return;
	case W32_FABS:
		absolute(in, out);
		return;
	case W32_FLOAT:
		integer_to_float(in, out);
		return;
	case W32_FIX:
		float_to_integer(in, out);
		return;
	case W32_FLUT:
		reciprocal_seed(in, out);
		return;
	}
}

void
w32_arith(w32_function_t function, const w32_operands_t *in,
    w32_outcome_t *out)
{
	cm2_softfloat_state_t saved = cm2_softfloat_enter();

	out->value = 0;
	out->zero = false;
	out->condition = false;
	out->overflow = false;
	out->underflow = false;
	out->readings = 0;
	compute(function, in, out);
	cm2_softfloat_leave(saved);
}

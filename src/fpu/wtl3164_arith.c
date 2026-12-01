/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The WTL3164's reference arithmetic: the one caller of SoftFloat for
 * the WTL3164, one lane at a time. A bare
 * page number cites Weitek's data sheet for the part [WTL3164].
 *
 * The WTL3164 computes IEEE 754 single and double precision under the
 * node's rounding mode [pp. 157-161]. SoftFloat computes that, with
 * tininess judged after rounding [p. 161], and the wrapper applies the
 * chip's rules around it, for each floating lane in this order:
 *
 * 1. classify the operands before anything changes them; a NaN operand
 *    raises NaN, and a denormal one DNRM where the node's DNRM CONTROL,
 *    SR2 bit 4, is 1 [p. 67];
 * 2. read a denormal operand as zero with its sign, under either setting
 *    of DNRM CONTROL [p. 73] (wtl3164-denormal-operand);
 * 3. compute with SoftFloat, except where the chip's rule decides alone:
 *    a NaN operand or an invalid operation gives the default NaN
 *    [pp. 159, 161], a conversion to integer's NaN or out-of-range
 *    value its clamp (wtl3164-conversions), a compare its code;
 * 4. translate SoftFloat's flags by name (w64_exceptions());
 * 5. treat a tiny result by the node's mode: zero in FAST mode
 *    (wtl3164-underflow), an unrounded number in IEEE mode with UNF
 *    CONTROL 0 (wtl3164-unrounded), SoftFloat's denormal with UNF
 *    CONTROL 1 (wtl3164-unf-control) [pp. 67, 71];
 * 6. derive the status code from the exceptions and the delivered value
 *    [p. 64] (wtl3164-status-classes), and the source and result FPEX
 *    from the enables [pp. 67, 73-75].
 *
 * The integer and logical functions compute in unsigned integer
 * arithmetic, and the wrap functions by their own rules (wrap(),
 * unwrap()). Values are handled as bit patterns throughout, exponents
 * adjusted in integer arithmetic; no host floating point is used, every
 * SoftFloat control is set at every call, and SoftFloat's thread-local
 * state is restored on return.
 */

#include <stdbool.h>
#include <stdint.h>

#include "core/internal.h"
#include "fpu/fpu_arith.h"
#include "fpu/softfloat_cm2.h"

#define REGISTER_SIGN		UINT64_C(0x8000000000000000)
#define REGISTER_LOW_HALF	UINT64_C(0x00000000ffffffff)

/* A 32-bit integer in bits 52:21 of a register [p. 42]. */
#define INTEGER_SHIFT		21

/* A quadruple's sign and exponent, in bits 63:48 of its high word. */
#define F128_EXPONENT_SHIFT	48
#define F128_EXPONENT_MAX	UINT64_C(0x7fff)
#define F128_BIAS		16383

/*
 * A precision's format, for values held as format bits: a single in bits
 * 31:0 of a uint64_t, a double in all 64. The default NaN has sign 0 and
 * exponent and fraction all ones [p. 159].
 */
typedef struct format {
	bool		is_double;
	uint32_t	fraction_bits;
	uint32_t	exponent_max;	/* the all-ones exponent field */
	uint32_t	bias;
	uint64_t	sign;
	uint64_t	nan;
} format_t;

static const format_t single_format = {
	.is_double = false,
	.fraction_bits = 23,
	.exponent_max = 0xffU,
	.bias = 127,
	.sign = UINT64_C(0x80000000),
	.nan = UINT64_C(0x7fffffff),
};

static const format_t double_format = {
	.is_double = true,
	.fraction_bits = 52,
	.exponent_max = 0x7ffU,
	.bias = 1023,
	.sign = UINT64_C(0x8000000000000000),
	.nan = UINT64_C(0x7fffffffffffffff),
};

/* An operand's or result's class. */
typedef enum value_class {
	CLASS_ZERO,
	CLASS_DENORMAL,
	CLASS_NORMAL,
	CLASS_INFINITY,
	CLASS_QUIET_NAN,
	CLASS_SIGNALING_NAN
} value_class_t;

static const format_t *
format_of(bool is_double)
{
	return (is_double ? &double_format : &single_format);
}

/* A register's value as format bits, and back. */
static uint64_t
from_register(uint64_t reg, const format_t *format)
{
	return (format->is_double ? reg : reg >> 32);
}

static uint64_t
to_register(uint64_t bits, const format_t *format)
{
	return (format->is_double ? bits : bits << 32);
}

static uint64_t
fraction_mask(const format_t *format)
{
	return ((UINT64_C(1) << format->fraction_bits) - 1);
}

static uint32_t
exponent_field(uint64_t bits, const format_t *format)
{
	return ((uint32_t)(bits >> format->fraction_bits) &
	    format->exponent_max);
}

static bool
is_negative(uint64_t bits, const format_t *format)
{
	return ((bits & format->sign) != 0);
}

static value_class_t
classify(uint64_t bits, const format_t *format)
{
	uint32_t field = exponent_field(bits, format);
	uint64_t fraction = bits & fraction_mask(format);
	uint64_t quiet_bit = UINT64_C(1) << (format->fraction_bits - 1);

	if (field == 0)
		return (fraction == 0 ? CLASS_ZERO : CLASS_DENORMAL);
	if (field != format->exponent_max)
		return (CLASS_NORMAL);
	if (fraction == 0)
		return (CLASS_INFINITY);
	return ((fraction & quiet_bit) != 0 ? CLASS_QUIET_NAN :
	    CLASS_SIGNALING_NAN);
}

static bool
is_nan_class(value_class_t class)
{
	return (class == CLASS_QUIET_NAN || class == CLASS_SIGNALING_NAN);
}

/* Set every SoftFloat control the next call reads, and clear its flags. */
static void
softfloat_prepare(uint_fast8_t rounding_mode)
{
	softfloat_roundingMode = rounding_mode;
	softfloat_detectTininess = softfloat_tininess_afterRounding;
	softfloat_exceptionFlags = 0;
}

/* SR0's rounding mode as SoftFloat's [p. 67]. */
static uint_fast8_t
rounding_of(uint8_t sr0)
{
	switch ((sr0 & W64_SR0_ROUNDING_MASK) >> W64_SR0_ROUNDING_SHIFT) {
	case W64_ROUND_ZERO:
		return (softfloat_round_minMag);
	case W64_ROUND_UP:
		return (softfloat_round_max);
	case W64_ROUND_DOWN:
		return (softfloat_round_min);
	case W64_ROUND_NEAREST:
	default:
		return (softfloat_round_near_even);
	}
}

static bool
fast_mode(const w64_request_t *request)
{
	return ((request->sr0 & W64_SR0_FAST) != 0);
}

static bool
dnrm_control(const w64_request_t *request)
{
	return ((request->sr2 & W64_SR2_DNRM_CONTROL) != 0);
}

uint8_t
w64_exceptions(uint_fast8_t softfloat_flags, bool nan_operand)
{
	uint8_t exceptions = 0;

	/* With a NaN operand the WTL3164 raises its NaN exception instead. */
	if ((softfloat_flags & softfloat_flag_invalid) != 0 && !nan_operand)
		exceptions |= W64_EXC_INV;
	if ((softfloat_flags & softfloat_flag_infinite) != 0)
		exceptions |= W64_EXC_DVZ;
	if ((softfloat_flags & softfloat_flag_overflow) != 0)
		exceptions |= W64_EXC_OVF;
	if ((softfloat_flags & softfloat_flag_underflow) != 0)
		exceptions |= W64_EXC_UNF;
	if ((softfloat_flags & softfloat_flag_inexact) != 0)
		exceptions |= W64_EXC_INX;
	return (exceptions);
}

/* --- Status codes -------------------------------------------------- */

/*
 * The code of a delivered value's class [p. 64]: 0 or 1 for a zero, even
 * an inexact one, 2 or 3 for an infinity, 15 for a NaN, and 4 or 5 for
 * an exact finite value and 6 or 7 for an inexact one, by sign; a
 * denormal is finite (wtl3164-status-classes).
 */
static uint8_t
value_code(uint64_t bits, const format_t *format, bool inexact)
{
	bool negative = is_negative(bits, format);

	switch (classify(bits, format)) {
	case CLASS_ZERO:
		return (negative ? W64_CODE_NEG_ZERO : W64_CODE_POS_ZERO);
	case CLASS_INFINITY:
		return (negative ? W64_CODE_NEG_INF : W64_CODE_POS_INF);
	case CLASS_QUIET_NAN:
	case CLASS_SIGNALING_NAN:
		return (W64_CODE_NAN);
	case CLASS_DENORMAL:
	case CLASS_NORMAL:
		break;
	}
	if (inexact)
		return (negative ? W64_CODE_INEXACT_NEG : W64_CODE_INEXACT_POS);
	return (negative ? W64_CODE_EXACT_NEG : W64_CODE_EXACT_POS);
}

/*
 * The code of a floating result: the highest that applies of NaN 15,
 * INV 14, DVZ 13, DNRM 12 and OVF 9, then 10 or 11 for an unrounded
 * result, exact or inexact, and otherwise the value's class [p. 64].
 */
static uint8_t
floating_code(uint8_t exceptions, uint64_t bits, const format_t *format,
    bool unrounded)
{
	bool inexact = (exceptions & W64_EXC_INX) != 0;

	if ((exceptions & W64_EXC_NAN) != 0)
		return (W64_CODE_NAN);
	if ((exceptions & W64_EXC_INV) != 0)
		return (W64_CODE_INV);
	if ((exceptions & W64_EXC_DVZ) != 0)
		return (W64_CODE_DVZ);
	if ((exceptions & W64_EXC_DNRM) != 0)
		return (W64_CODE_DNRM);
	if ((exceptions & W64_EXC_OVF) != 0)
		return (W64_CODE_OVF);
	if (unrounded)
		return (inexact ? W64_CODE_UNNORM_INEXACT :
		    W64_CODE_UNNORM_EXACT);
	return (value_code(bits, format, inexact));
}

/* --- Operands ------------------------------------------------------ */

/*
 * What a floating operand of a class raises: NaN for a NaN of either
 * kind (wtl3164-exceptions: p. 161 also lists a NaN operand among the
 * invalid operations), and DNRM for a denormal where DNRM CONTROL is 1,
 * which raises FPEX (wtl3164-dnrm-fpex) [p. 67]. A denormal reads as
 * zero either way (wtl3164-denormal-operand).
 */
static void
note_operand(value_class_t class, const w64_request_t *request,
    w64_outcome_t *out)
{
	if (is_nan_class(class))
		out->exceptions |= W64_EXC_NAN;
	if (class == CLASS_DENORMAL && dnrm_control(request))
		out->exceptions |= W64_EXC_DNRM;
}

/*
 * A denormal operand reads as zero with its sign: the units cannot
 * operate on a denormal [p. 159], and DNRM CONTROL 0 makes it zero
 * [p. 73]; the sign and DNRM CONTROL 1 are wtl3164-denormal-operand.
 */
static uint64_t
as_operand(uint64_t bits, value_class_t class, const format_t *format)
{
	return (class == CLASS_DENORMAL ? bits & format->sign : bits);
}

/* --- Floating-point results ---------------------------------------- */

/* Whether an operation reads a second operand. */
static bool
is_diadic(w64_operation_t op)
{
	return (op == W64_ADD || op == W64_SUB || op == W64_MUL ||
	    op == W64_DIV || op == W64_CMP || op == W64_MUL_SS ||
	    op == W64_MUL_SD);
}

/*
 * The formats of a floating operation's operands and result: the
 * request's precision, except that a conversion's result is the other
 * precision and FFDMUL and FDDMUL multiply a single by a single or a
 * double into a double [pp. 120-121, 130-131].
 */
typedef struct lane_formats {
	const format_t	*a;
	const format_t	*b;
	const format_t	*result;
} lane_formats_t;

static lane_formats_t
formats_of(const w64_request_t *request)
{
	const format_t *precision = format_of(request->double_precision);
	lane_formats_t f = { precision, precision, precision };

	if (request->op == W64_CNVT)
		f.result = format_of(!request->double_precision);
	else if (request->op == W64_MUL_SS)
		f = (lane_formats_t){ &single_format, &single_format,
		    &double_format };
	else if (request->op == W64_MUL_SD)
		f = (lane_formats_t){ &single_format, &double_format,
		    &double_format };
	return (f);
}

/*
 * The add, subtract, multiply, divide or square root it names at one
 * precision, under the controls set.
 */
/*
 * The floating operations in one format. Their callers pass the
 * operations that compute in it alone, and any other is an internal
 * error.
 */
static float32_t
f32_compute(w64_operation_t op, float32_t a, float32_t b)
{
	if (op == W64_ADD)
		return (f32_add(a, b));
	if (op == W64_SUB)
		return (f32_sub(a, b));
	if (op == W64_MUL)
		return (f32_mul(a, b));
	if (op == W64_DIV)
		return (f32_div(a, b));
	if (op == W64_SQRT)
		return (f32_sqrt(a));
	cm2_fatal("wtl3164: operation %d in single precision", (int)op);
}

static float64_t
f64_compute(w64_operation_t op, float64_t a, float64_t b)
{
	if (op == W64_ADD)
		return (f64_add(a, b));
	if (op == W64_SUB)
		return (f64_sub(a, b));
	if (op == W64_MUL || op == W64_MUL_SS || op == W64_MUL_SD)
		return (f64_mul(a, b));
	if (op == W64_DIV)
		return (f64_div(a, b));
	if (op == W64_SQRT)
		return (f64_sqrt(a));
	cm2_fatal("wtl3164: operation %d in double precision", (int)op);
}

/* The wide operations of an unrounded double: no square root is tiny. */
static float128_t
f128_compute(w64_operation_t op, float128_t a, float128_t b)
{
	if (op == W64_ADD)
		return (f128_add(a, b));
	if (op == W64_SUB)
		return (f128_sub(a, b));
	if (op == W64_MUL || op == W64_MUL_SS || op == W64_MUL_SD)
		return (f128_mul(a, b));
	if (op == W64_DIV)
		return (f128_div(a, b));
	cm2_fatal("wtl3164: operation %d in quadruple precision", (int)op);
}

/* An operand of its format widened exactly to a double. */
static float64_t
widened_f64(uint64_t bits, const format_t *format)
{
	if (format->is_double)
		return ((float64_t){ .v = bits });
	return (f32_to_f64((float32_t){ .v = (uint32_t)bits }));
}

/*
 * The operation in SoftFloat, under the controls set: the result's format
 * bits. FFDMUL's and FDDMUL's singles widen exactly to doubles first.
 */
static uint64_t
softfloat_compute(w64_operation_t op, const lane_formats_t *f, uint64_t a,
    uint64_t b)
{
	float32_t a32 = { .v = (uint32_t)a }, b32 = { .v = (uint32_t)b };

	if (op == W64_CNVT)
		return (f->a->is_double ? f64_to_f32((float64_t){ .v = a }).v :
		    f32_to_f64(a32).v);
	if (f->result->is_double)
		return (f64_compute(op, widened_f64(a, f->a),
		    widened_f64(b, f->b)).v);
	return (f32_compute(op, a32, b32).v);
}

/*
 * The unrounded number of a tiny result, in IEEE mode with UNF CONTROL 0
 * [pp. 67, 71, 159-160]: the significand rounded in the node's mode, with
 * the biased exponent modulo 2^8 or 2^11 in its exponent field
 * (wtl3164-unrounded). SoftFloat's tiny result has lost the significand,
 * so the lane is recomputed one format wider, single in double and
 * double in quadruple, from operands widened exactly and rounded to odd;
 * the wide value is scaled into [1, 2) by setting its exponent field,
 * which is exact, and rounded to the target precision. Rounding to odd
 * in a format at least two bits wider and then in any IEEE mode to the
 * target gives the target's correctly rounded result. Every exact tiny
 * result is normal in the wider format: within 2^-300 to 2^-125 for a
 * single result of single operands, 2^-1022 to 2^-125 for DFCNVT's,
 * whose double operand is the wide value itself, and 2^-2200 to 2^-1021
 * for a double result. The field's rule is the sheet's range extended
 * below it for DFCNVT (wtl3164-unrounded). A significand that rounds up
 * to 2 adds one to the exponent. *inexact is set where the wide
 * operation or the last rounding was inexact. Returns false only for a
 * wide value outside the wider format's normal range, which those
 * bounds exclude.
 */
static bool
unrounded_result(w64_operation_t op, const lane_formats_t *f, uint64_t a,
    uint64_t b, uint_fast8_t rounding, uint64_t *value, bool *inexact)
{
	const format_t *target = f->result;
	uint_fast8_t wide_flags, last_flags;
	uint32_t wide_field, carry;
	int32_t biased;
	uint64_t rounded;

	if (!target->is_double) {
		float64_t wide, scaled;

		softfloat_prepare(softfloat_round_odd);
		wide = op == W64_CNVT ? (float64_t){ .v = a } :
		    f64_compute(op, widened_f64(a, f->a), widened_f64(b, f->b));
		wide_flags = softfloat_exceptionFlags;
		wide_field = (uint32_t)(wide.v >> 52) & 0x7ffU;
		if (wide_field == 0 || wide_field == 0x7ffU)
			return (false);
		scaled.v = (wide.v & ~(UINT64_C(0x7ff) << 52)) |
		    (uint64_t)double_format.bias << 52;
		softfloat_prepare(rounding);
		rounded = f64_to_f32(scaled).v;
		last_flags = softfloat_exceptionFlags;
		carry = exponent_field(rounded, target) - target->bias;
		biased = (int32_t)wide_field - (int32_t)double_format.bias +
		    (int32_t)target->bias + (int32_t)carry;
	} else {
		float128_t wa, wb, wide, scaled;

		softfloat_prepare(softfloat_round_odd);
		wa = f64_to_f128(widened_f64(a, f->a));
		wb = f64_to_f128(widened_f64(b, f->b));
		wide = f128_compute(op, wa, wb);
		wide_flags = softfloat_exceptionFlags;
		wide_field = (uint32_t)((wide.v[1] >> F128_EXPONENT_SHIFT) &
		    F128_EXPONENT_MAX);
		if (wide_field == 0 || wide_field == F128_EXPONENT_MAX)
			return (false);
		scaled.v[0] = wide.v[0];
		scaled.v[1] = (wide.v[1] & ~(F128_EXPONENT_MAX <<
		    F128_EXPONENT_SHIFT)) | (uint64_t)F128_BIAS <<
		    F128_EXPONENT_SHIFT;
		softfloat_prepare(rounding);
		rounded = f128_to_f64(scaled).v;
		last_flags = softfloat_exceptionFlags;
		carry = exponent_field(rounded, target) - target->bias;
		biased = (int32_t)wide_field - F128_BIAS +
		    (int32_t)target->bias + (int32_t)carry;
	}
	*value = (rounded & target->sign) |
	    (uint64_t)((uint32_t)biased & target->exponent_max) <<
	    target->fraction_bits | (rounded & fraction_mask(target));
	*inexact = ((wide_flags | last_flags) & softfloat_flag_inexact) != 0;
	return (true);
}

/*
 * A tiny result: nonzero and below the smallest normal magnitude once
 * rounded with an unbounded exponent [p. 161], which SoftFloat reports
 * by raising underflow, for an inexact one, or by returning a nonzero
 * denormal, for an exact one. It raises UNF, and it is [pp. 67, 71]:
 * in FAST mode, zero with the result's sign and INX (wtl3164-underflow);
 * in IEEE mode with UNF CONTROL 1, SoftFloat's denormal
 * (wtl3164-unf-control); with UNF CONTROL 0, the unrounded number.
 * Returns whether the result is an unrounded number.
 */
static bool
deliver_tiny(const w64_request_t *request, const lane_formats_t *f,
    uint64_t a, uint64_t b, uint64_t *value, w64_outcome_t *out)
{
	const format_t *target = f->result;
	uint64_t unrounded;
	bool inexact;

	out->exceptions |= W64_EXC_UNF;
	if (fast_mode(request)) {
		*value &= target->sign;
		out->exceptions |= W64_EXC_INX;
		return (false);
	}
	if ((request->sr2 & W64_SR2_UNF_CONTROL) != 0)
		return (false);
	if (!unrounded_result(request->op, f, a, b,
	    rounding_of(request->sr0), &unrounded, &inexact))
		return (false);
	*value = unrounded;
	out->exceptions &= (uint8_t)~W64_EXC_INX;
	if (inexact)
		out->exceptions |= W64_EXC_INX;
	return (true);
}

/*
 * The floating operations with a floating result: add, subtract,
 * multiply, divide, square root, the precision conversions, FDCNVT
 * widening and DFCNVT narrowing [pp. 130-131], and FFDMUL's and
 * FDDMUL's products. An overflow delivers the infinity or the largest
 * finite value the rounding mode gives [p. 161], SoftFloat's value,
 * whether or not OVF is enabled (wtl3164-trap-results).
 */
static void
floating_result(const w64_request_t *request, w64_outcome_t *out)
{
	w64_operation_t op = request->op;
	lane_formats_t f = formats_of(request);
	const format_t *target = f.result;
	bool diadic = is_diadic(op), unrounded = false, tiny;
	value_class_t class_a, class_b = CLASS_ZERO;
	uint_fast8_t flags;
	uint64_t a, b = 0, value;

	a = from_register(request->a, f.a);
	class_a = classify(a, f.a);
	note_operand(class_a, request, out);
	if (diadic) {
		b = from_register(request->b, f.b);
		class_b = classify(b, f.b);
		note_operand(class_b, request, out);
	}
	if ((out->exceptions & W64_EXC_NAN) != 0) {
		out->value = to_register(target->nan, target);
		out->code = W64_CODE_NAN;
		return;
	}
	a = as_operand(a, class_a, f.a);
	b = as_operand(b, class_b, f.b);

	softfloat_prepare(rounding_of(request->sr0));
	value = softfloat_compute(op, &f, a, b);
	flags = softfloat_exceptionFlags;
	out->exceptions |= w64_exceptions(flags, false);
	if ((out->exceptions & W64_EXC_INV) != 0)
		value = target->nan;

	tiny = (out->exceptions & (W64_EXC_INV | W64_EXC_DVZ)) == 0 &&
	    ((flags & softfloat_flag_underflow) != 0 ||
	    classify(value, target) == CLASS_DENORMAL);
	if (tiny)
		unrounded = deliver_tiny(request, &f, a, b, &value, out);

	out->value = to_register(value, target);
	out->code = floating_code(out->exceptions, value, target, unrounded);
}

/* --- Compares ------------------------------------------------------ */

/*
 * A compare of a with b drives 0 for equal, 4 for greater, 5 for less
 * and 15 for unordered [p. 64], and its condition, the one the request
 * names, holds or not [p. 114]. It reads a denormal as zero and raises
 * no DNRM for it, and an ordered condition with a NaN operand raises
 * NaN where the unordered one raises nothing [pp. 114-115]
 * (wtl3164-compare: p. 161 lists a greater or less compare of unordered
 * operands as invalid, which the compare map does not mark).
 */
static void
compare(const w64_request_t *request, w64_outcome_t *out)
{
	const format_t *format = format_of(request->double_precision);
	w64_condition_t condition = request->condition;
	value_class_t class_a, class_b;
	uint64_t a, b;
	bool equal, less;

	a = from_register(request->a, format);
	b = from_register(request->b, format);
	class_a = classify(a, format);
	class_b = classify(b, format);
	if (is_nan_class(class_a) || is_nan_class(class_b)) {
		if (condition != W64_COND_UNORDERED)
			out->exceptions |= W64_EXC_NAN;
		out->code = W64_CODE_UNORDERED;
		out->condition = condition == W64_COND_UNORDERED;
		return;
	}
	a = as_operand(a, class_a, format);
	b = as_operand(b, class_b, format);

	softfloat_prepare(softfloat_round_near_even);
	if (format->is_double) {
		equal = f64_eq((float64_t){ .v = a }, (float64_t){ .v = b });
		less = f64_lt((float64_t){ .v = a }, (float64_t){ .v = b });
	} else {
		equal = f32_eq((float32_t){ .v = (uint32_t)a },
		    (float32_t){ .v = (uint32_t)b });
		less = f32_lt((float32_t){ .v = (uint32_t)a },
		    (float32_t){ .v = (uint32_t)b });
	}
	if (equal)
		out->code = W64_CODE_EQUAL;
	else
		out->code = less ? W64_CODE_LESS : W64_CODE_GREATER;
	switch (condition) {
	case W64_COND_EQUAL:
		out->condition = equal;
		break;
	case W64_COND_GREATER:
		out->condition = !equal && !less;
		break;
	case W64_COND_LESS:
		out->condition = less;
		break;
	case W64_COND_UNORDERED:
		out->condition = false;
		break;
	}
}

/* --- Integers ------------------------------------------------------ */

/* The 32-bit integer in bits 52:21 of a register, and back [p. 42]. */
static uint32_t
integer_of(uint64_t reg)
{
	return ((uint32_t)(reg >> INTEGER_SHIFT));
}

static uint64_t
integer_register(uint32_t integer)
{
	return ((uint64_t)integer << INTEGER_SHIFT);
}

/* A 32-bit two's-complement word's value, without an implementation-
 * defined conversion. */
static int64_t
signed_of(uint32_t bits)
{
	if (bits < UINT32_C(0x80000000))
		return ((int64_t)bits);
	return ((int64_t)bits - INT64_C(0x100000000));
}

static bool
outside_int32(int64_t value)
{
	return (value < INT32_MIN || value > INT32_MAX);
}

/*
 * An integer result's code: 8 for IOVF, and otherwise its value's class,
 * 0 for zero and 4 or 5 by sign [p. 64] (wtl3164-status-classes).
 */
static uint8_t
integer_code(uint32_t integer, bool iovf)
{
	if (iovf)
		return (W64_CODE_IOVF);
	if (integer == 0)
		return (W64_CODE_POS_ZERO);
	return ((integer & UINT32_C(0x80000000)) != 0 ? W64_CODE_EXACT_NEG :
	    W64_CODE_EXACT_POS);
}

/*
 * The sum p + q + carry_in of two 32-bit words, where p is x or its
 * complement x' [p. 81]: its low 32 bits, the carry out of bit 31, and
 * whether the signed sum leaves the 32-bit range (wtl3164-integer-results).
 */
typedef struct integer_sum {
	uint32_t	value;
	bool		carry;
	bool		iovf;
} integer_sum_t;

static integer_sum_t
integer_sum(uint32_t p, uint32_t q, uint32_t carry_in)
{
	uint64_t unsigned_sum = (uint64_t)p + q + carry_in;
	int64_t signed_sum = signed_of(p) + signed_of(q) + carry_in;

	return ((integer_sum_t){ .value = (uint32_t)unsigned_sum,
	    .carry = (unsigned_sum >> 32) != 0,
	    .iovf = outside_int32(signed_sum) });
}

/*
 * The integer functions in 32-bit two's complement [pp. 123-128, 137]:
 * with x' the complement of x, FADDI forms x + y, x' + y + 1,
 * x + y + carry and x' + y + carry, FNEGI x' + 1, FADDIC x + carry and
 * FNEGIB x' + carry, each with the carry out of bit 31 [p. 81]; FABSI
 * gives |x|, and FMULIL and FMULIM the low and high words of the signed
 * product. IOVF marks a signed result outside the 32-bit range, for
 * FMULIL a product that does not fit 32 bits, and never FMULIM
 * (wtl3164-integer-results).
 */
static void
integer_result(const w64_request_t *request, w64_outcome_t *out)
{
	uint32_t x = integer_of(request->a), y = integer_of(request->b);
	uint32_t carry = request->carry ? 1 : 0;
	integer_sum_t sum = { 0, false, false };
	int64_t product;

	if (request->op == W64_ADDI) {
		sum = integer_sum(x, y, 0);
	} else if (request->op == W64_SUBRI) {
		sum = integer_sum(~x, y, 1);
	} else if (request->op == W64_ADDI_CARRY) {
		sum = integer_sum(x, y, carry);
	} else if (request->op == W64_SUBRI_CARRY) {
		sum = integer_sum(~x, y, carry);
	} else if (request->op == W64_NEGI) {
		sum = integer_sum(~x, 0, 1);
	} else if (request->op == W64_ADDIC) {
		sum = integer_sum(x, 0, carry);
	} else if (request->op == W64_NEGIB) {
		sum = integer_sum(~x, 0, carry);
	} else if (request->op == W64_ABSI) {
		sum.value = signed_of(x) < 0 ? ~x + 1 : x;
		sum.iovf = x == UINT32_C(0x80000000);
	} else {
		/* FMULIL and FMULIM: a word of the 64-bit product. */
		product = signed_of(x) * signed_of(y);
		sum.value = request->op == W64_MULIL ?
		    (uint32_t)(uint64_t)product :
		    (uint32_t)((uint64_t)product >> 32);
		sum.iovf = request->op == W64_MULIL && outside_int32(product);
	}
	out->value = integer_register(sum.value);
	out->carry = sum.carry;
	if (sum.iovf)
		out->exceptions |= W64_EXC_IOVF;
	out->code = integer_code(sum.value, sum.iovf);
}

/*
 * FIX rounds toward zero and FIXR by the node's rounding mode [pp. 130,
 * 132], and the rounded value is judged against the signed 32-bit range
 * [p. 161]: so 2^31 - 0.5 fixes to 2^31 - 1 with INX. A NaN raises NaN
 * alone [p. 132] and drives code 15 [p. 64], and gives 0x7FFFFFFF; a
 * rounded value outside the range gives the largest integer of the
 * operand's sign, integer overflow alone and status code 8; both values
 * are wtl3164-conversions, recorded where they decide the result. A
 * denormal operand reads as zero, with DNRM and code 12 under DNRM
 * CONTROL 1. Otherwise the code classes the integer as value_code()
 * classes a floating value (wtl3164-status-classes): 0 for zero, even an
 * inexact one, and 4 to 7 by sign and INX, raised where the conversion
 * was inexact. SoftFloat's conversion raises invalid exactly when the
 * rounded value leaves the range.
 */
static void
to_integer(const w64_request_t *request, w64_outcome_t *out)
{
	const format_t *format = format_of(request->double_precision);
	uint_fast8_t rounding = request->op == W64_FIX ?
	    softfloat_round_minMag : rounding_of(request->sr0);
	value_class_t class;
	uint_fast8_t flags = 0;
	uint64_t a;
	int32_t integer = 0;
	bool clamp, inexact;

	a = from_register(request->a, format);
	class = classify(a, format);
	note_operand(class, request, out);
	if (is_nan_class(class)) {
		out->value = integer_register((uint32_t)INT32_MAX);
		out->code = W64_CODE_NAN;
		return;
	}
	a = as_operand(a, class, format);

	softfloat_prepare(rounding);
	if (format->is_double)
		integer = (int32_t)f64_to_i32((float64_t){ .v = a }, rounding,
		    true);
	else
		integer = (int32_t)f32_to_i32((float32_t){ .v = (uint32_t)a },
		    rounding, true);
	flags = softfloat_exceptionFlags;
	clamp = (flags & softfloat_flag_invalid) != 0;
	if (clamp) {
		integer = is_negative(a, format) ? INT32_MIN : INT32_MAX;
		out->exceptions |= W64_EXC_IOVF;
		out->value = integer_register((uint32_t)integer);
		out->code = W64_CODE_IOVF;
		return;
	}
	out->value = integer_register((uint32_t)integer);
	inexact = (flags & softfloat_flag_inexact) != 0;
	if (inexact)
		out->exceptions |= W64_EXC_INX;
	if ((out->exceptions & W64_EXC_DNRM) != 0)
		out->code = W64_CODE_DNRM;
	else if (integer == 0)
		out->code = W64_CODE_POS_ZERO;
	else if (integer < 0)
		out->code = inexact ? W64_CODE_INEXACT_NEG : W64_CODE_EXACT_NEG;
	else
		out->code = inexact ? W64_CODE_INEXACT_POS : W64_CODE_EXACT_POS;
}

/*
 * FLOAT and DFLOAT: the integer in bits 52:21 in the precision. FLOAT
 * truncates toward zero whatever the rounding mode, which the sheet
 * marks as not IEEE, raising INX for a result it cuts short; DFLOAT is
 * exact [pp. 130, 133].
 */
static void
from_integer(const w64_request_t *request, w64_outcome_t *out)
{
	const format_t *format = format_of(request->double_precision);
	int32_t integer = (int32_t)signed_of(integer_of(request->a));
	uint64_t value;

	if (format->is_double) {
		softfloat_prepare(rounding_of(request->sr0));
		value = i32_to_f64(integer).v;
	} else {
		softfloat_prepare(softfloat_round_minMag);
		value = i32_to_f32(integer).v;
	}
	out->exceptions |= w64_exceptions(softfloat_exceptionFlags, false);
	out->value = to_register(value, format);
	out->code = floating_code(out->exceptions, value, format, false);
}

/* --- Passes, logical functions and wraps --------------------------- */

/*
 * FPASS and DFPASS copy their operand and FABS and DFABS clear its sign,
 * a NaN passing FPASS unchanged and leaving FABS with sign 0 [p. 159];
 * a single result in register format, its low half zero [p. 137]. They
 * are floating operations: a NaN operand raises NaN, a denormal one reads
 * as zero with its sign and raises DNRM under DNRM CONTROL 1, and the
 * code is the highest of NaN 15 and DNRM 12 that applies, or else the
 * delivered value's class [pp. 64, 137-138].
 */
static void
pass(const w64_request_t *request, w64_outcome_t *out)
{
	const format_t *format = format_of(request->double_precision);
	uint64_t a = from_register(request->a, format);
	value_class_t class = classify(a, format);
	uint64_t value;

	note_operand(class, request, out);
	value = as_operand(a, class, format);
	if (request->op == W64_ABS)
		value &= ~format->sign;
	out->value = to_register(value, format);
	out->code = floating_code(out->exceptions, value, format, false);
}

/*
 * The 64-bit order of minimum and maximum: a sign-magnitude value, which
 * orders doubles, singles in the high half and unsigned integers alike,
 * -0 below +0 (wtl3164-logical).
 */
static uint64_t
sign_magnitude_key(uint64_t value)
{
	return ((value & REGISTER_SIGN) != 0 ? ~value : value | REGISTER_SIGN);
}

/*
 * The logical functions on all 64 bits [pp. 126-130, 136, 155]: no
 * exception, no sticky flag, no status register and, by the model, no
 * status code (wtl3164-logical). Minimum and maximum give the first
 * operand on a tie; the shifts move one place, SLL and SLR shifting a 0
 * in, SCL rotating and SAR keeping bit 63 [p. 130].
 */
static void
logical_result(const w64_request_t *request, w64_outcome_t *out)
{
	uint64_t x = request->a, y = request->b;

	if (request->op == W64_AND)
		out->value = x & y;
	else if (request->op == W64_OR)
		out->value = x | y;
	else if (request->op == W64_XOR)
		out->value = x ^ y;
	else if (request->op == W64_CLR)
		out->value = 0;
	else if (request->op == W64_NEG)
		out->value = x ^ REGISTER_SIGN;
	else if (request->op == W64_NOT)
		out->value = ~x;
	else if (request->op == W64_MIN)
		out->value = sign_magnitude_key(y) < sign_magnitude_key(x) ?
		    y : x;
	else if (request->op == W64_MAX)
		out->value = sign_magnitude_key(y) > sign_magnitude_key(x) ?
		    y : x;
	else if (request->op == W64_SLL)
		out->value = x << 1;
	else if (request->op == W64_SCL)
		out->value = x << 1 | x >> 63;
	else if (request->op == W64_SLR)
		out->value = x >> 1;
	else if (request->op == W64_SAR)
		out->value = x >> 1 | (x & REGISTER_SIGN);
	else
		out->value = x;		/* MOV */
}

/*
 * FDW and DFDW wrap a denormal operand [pp. 155, 159-160]: its fraction
 * shifted left k places until the hidden bit is 1, the fraction without
 * that bit and an exponent field of 1 - k in two's complement; Weitek's
 * predecessor wraps 0x00000001 to 0x75000000 [WTL1164 p. 41]. Another
 * operand passes unchanged, and the code is the result's class
 * (wtl3164-wrap).
 */
static void
wrap(const w64_request_t *request, w64_outcome_t *out)
{
	const format_t *format = format_of(request->double_precision);
	uint64_t bits = from_register(request->a, format);
	uint64_t fraction = bits & fraction_mask(format);
	uint64_t hidden = UINT64_C(1) << format->fraction_bits;
	uint32_t shift = 0, exponent;

	if (classify(bits, format) == CLASS_DENORMAL) {
		while ((fraction << shift & hidden) == 0)
			shift++;
		exponent = (1 - shift) & format->exponent_max;
		bits = (bits & format->sign) |
		    (uint64_t)exponent << format->fraction_bits |
		    ((fraction << shift) & fraction_mask(format));
	}
	out->value = to_register(bits, format);
	out->code = value_code(bits, format, false);
}

/*
 * FUDE, FUDI, DFUDE and DFUDI turn an unrounded number into a denormal
 * [pp. 155, 159-160]: the operand's exponent field E reads as E - 2^8 or
 * E - 2^11 for E >= 1 and as 0 for E = 0, as the arithmetic writes an
 * unrounded result (wtl3164-unrounded), and the value (-1)^s x 1.f x
 * 2^(e - bias) is rounded to the format to nearest even whatever the
 * node's mode, FUDI and DFUDI as if a nonzero bit lay below the fraction
 * [WTL1164 p. 42] (wtl3164-wrap). The value is exact one format wider,
 * whose exponent range holds it; no sticky flag and no FPEX [p. 135],
 * and the code is the result's class.
 */
static void
unwrap(const w64_request_t *request, w64_outcome_t *out)
{
	const format_t *format = format_of(request->double_precision);
	uint64_t bits = from_register(request->a, format);
	uint64_t sign = is_negative(bits, format) ? 1 : 0;
	uint64_t fraction = bits & fraction_mask(format);
	uint64_t sticky = request->op == W64_UNWRAP_INEXACT ? 1 : 0;
	uint32_t field = exponent_field(bits, format);
	int32_t exponent = field >= 1 ? (int32_t)field -
	    (int32_t)(format->exponent_max + 1) : 0;
	uint64_t value;

	softfloat_prepare(softfloat_round_near_even);
	if (!format->is_double) {
		uint32_t wide_field = (uint32_t)(exponent -
		    (int32_t)single_format.bias + (int32_t)double_format.bias);
		float64_t wide = { .v = sign << 63 |
		    (uint64_t)wide_field << 52 | fraction << 29 | sticky };

		value = f64_to_f32(wide).v;
	} else {
		uint64_t wide_field = (uint64_t)(uint32_t)(exponent -
		    (int32_t)double_format.bias + F128_BIAS);
		float128_t wide;

		wide.v[1] = sign << 63 | wide_field << F128_EXPONENT_SHIFT |
		    fraction >> 4;
		wide.v[0] = (fraction & 0xf) << 60 | sticky;
		value = f128_to_f64(wide).v;
	}
	out->value = to_register(value, format);
	out->code = value_code(value, format,
	    (softfloat_exceptionFlags & softfloat_flag_inexact) != 0);
}

/* --- The wrapper --------------------------------------------------- */

/*
 * The operations by what computes them, and what w64_readings() asks of
 * them: the one classification of w64_operation_t, an exhaustive switch,
 * which compute() dispatches on.
 */
typedef enum op_class {
	OP_ARITHMETIC,		/* add, subtract, multiply, divide: the
				   operations whose status maps mark the INX
				   enable [pp. 110, 112, 118, 122] */
	OP_ROOT_OR_CONVERSION,	/* square root, precision conversion */
	OP_COMPARE,
	OP_TO_INTEGER,		/* FIX, FIXR */
	OP_FROM_INTEGER,	/* FLOAT */
	OP_PASS,		/* FPASS, FABS and their doubles */
	OP_INTEGER,		/* the integer functions */
	OP_LOGICAL,
	OP_WRAP,
	OP_UNWRAP
} op_class_t;

static op_class_t
op_class_of(w64_operation_t op)
{
	switch (op) {
	case W64_ADD:
	case W64_SUB:
	case W64_MUL:
	case W64_DIV:
	case W64_MUL_SS:
	case W64_MUL_SD:
		return (OP_ARITHMETIC);
	case W64_SQRT:
	case W64_CNVT:
		return (OP_ROOT_OR_CONVERSION);
	case W64_CMP:
		return (OP_COMPARE);
	case W64_FIX:
	case W64_FIXR:
		return (OP_TO_INTEGER);
	case W64_FLOAT:
		return (OP_FROM_INTEGER);
	case W64_ABS:
	case W64_PASS:
		return (OP_PASS);
	case W64_ADDI:
	case W64_SUBRI:
	case W64_ADDI_CARRY:
	case W64_SUBRI_CARRY:
	case W64_MULIL:
	case W64_MULIM:
	case W64_ABSI:
	case W64_NEGI:
	case W64_ADDIC:
	case W64_NEGIB:
		return (OP_INTEGER);
	case W64_AND:
	case W64_OR:
	case W64_XOR:
	case W64_MOV:
	case W64_CLR:
	case W64_NEG:
	case W64_NOT:
	case W64_MIN:
	case W64_MAX:
	case W64_SLL:
	case W64_SCL:
	case W64_SLR:
	case W64_SAR:
		return (OP_LOGICAL);
	case W64_WRAP:
		return (OP_WRAP);
	case W64_UNWRAP:
	case W64_UNWRAP_INEXACT:
		return (OP_UNWRAP);
	}
	return (OP_LOGICAL);
}

static void
compute(const w64_request_t *request, w64_outcome_t *out)
{
	switch (op_class_of(request->op)) {
	case OP_ARITHMETIC:
	case OP_ROOT_OR_CONVERSION:
		floating_result(request, out);
		return;
	case OP_COMPARE:
		compare(request, out);
		return;
	case OP_TO_INTEGER:
		to_integer(request, out);
		return;
	case OP_FROM_INTEGER:
		from_integer(request, out);
		return;
	case OP_PASS:
		pass(request, out);
		return;
	case OP_INTEGER:
		integer_result(request, out);
		return;
	case OP_LOGICAL:
		logical_result(request, out);
		return;
	case OP_WRAP:
		wrap(request, out);
		return;
	case OP_UNWRAP:
		unwrap(request, out);
		return;
	}
}

/*
 * The lane's FPEX [pp. 67, 73]: its source exceptions raise it where the
 * node enables them, and DNRM, which only DNRM CONTROL 1 raises, always
 * (wtl3164-dnrm-fpex); its result exceptions where enabled, and UNF,
 * which has no enable, in IEEE mode alone (wtl3164-underflow).
 */
static void
note_fpex(const w64_request_t *request, w64_outcome_t *out)
{
	uint8_t source = out->exceptions & W64_EXC_SOURCE;
	uint8_t result = out->exceptions & (uint8_t)~W64_EXC_SOURCE;
	uint8_t enabled = request->sr2 & W64_SR2_ENABLES;

	out->source_fpex = (source & enabled) != 0 ||
	    (source & W64_EXC_DNRM) != 0;
	out->result_fpex = (result & enabled) != 0 ||
	    ((result & W64_EXC_UNF) != 0 && !fast_mode(request));
}

void
w64_arith(const w64_request_t *request, w64_outcome_t *out)
{
	cm2_softfloat_state_t saved = cm2_softfloat_enter();

	out->value = 0;
	out->exceptions = 0;
	out->code = 0;
	out->source_fpex = false;
	out->result_fpex = false;
	out->carry = false;
	out->condition = false;
	compute(request, out);
	note_fpex(request, out);
	cm2_softfloat_leave(saved);
}

/* --- Readings ------------------------------------------------------ */

/*
 * Whether a floating operand is denormal, for the operations that read
 * one as zero (note_operand()): the floating results, the conversions to
 * integer and the passes. A compare's denormal is its own reading
 * (compare_readings()).
 */
static bool
denormal_operand(const w64_request_t *request, op_class_t class)
{
	lane_formats_t f;

	switch (class) {
	case OP_ARITHMETIC:
	case OP_ROOT_OR_CONVERSION:
	case OP_TO_INTEGER:
	case OP_PASS:
		break;
	case OP_COMPARE:
	case OP_FROM_INTEGER:
	case OP_INTEGER:
	case OP_LOGICAL:
	case OP_WRAP:
	case OP_UNWRAP:
		return (false);
	}
	f = formats_of(request);
	if (classify(from_register(request->a, f.a), f.a) == CLASS_DENORMAL)
		return (true);
	return (is_diadic(request->op) &&
	    classify(from_register(request->b, f.b), f.b) == CLASS_DENORMAL);
}

/*
 * A compare's readings: a NaN operand, which the unordered code 15 alone
 * shows, rests on wtl3164-exceptions under every condition, and with
 * greater or less on wtl3164-compare too; a denormal operand rests on
 * wtl3164-compare.
 */
static uint32_t
compare_readings(const w64_request_t *request, const w64_outcome_t *out)
{
	const format_t *format = format_of(request->double_precision);
	uint32_t readings = 0;

	if (classify(from_register(request->a, format), format) ==
	    CLASS_DENORMAL ||
	    classify(from_register(request->b, format), format) ==
	    CLASS_DENORMAL)
		readings |= W64_READ_COMPARE;
	if (out->code == W64_CODE_UNORDERED) {
		readings |= W64_READ_EXCEPTIONS;
		if (request->condition == W64_COND_GREATER ||
		    request->condition == W64_COND_LESS)
			readings |= W64_READ_COMPARE;
	}
	return (readings);
}

uint32_t
w64_readings(const w64_request_t *request, const w64_outcome_t *out)
{
	op_class_t class = op_class_of(request->op);
	uint8_t exceptions = out->exceptions;
	bool tiny = (exceptions & W64_EXC_UNF) != 0;
	bool zero_code = out->code == W64_CODE_POS_ZERO ||
	    out->code == W64_CODE_NEG_ZERO;
	/* A compare's code 0 is equal, not a zero. */
	bool inexact_zero = class != OP_COMPARE && zero_code &&
	    (exceptions & W64_EXC_INX) != 0;
	uint32_t readings = 0;

	if ((exceptions & W64_EXC_NAN) != 0)
		readings |= W64_READ_EXCEPTIONS;
	if (denormal_operand(request, class))
		readings |= W64_READ_DENORMAL_OPERAND;
	if ((exceptions & W64_EXC_DNRM) != 0)
		readings |= W64_READ_DNRM_FPEX;
	if (tiny) {
		if (fast_mode(request))
			readings |= W64_READ_UNDERFLOW;
		else if ((request->sr2 & W64_SR2_UNF_CONTROL) != 0)
			readings |= W64_READ_UNF_CONTROL;
		else
			readings |= W64_READ_UNROUNDED;
	}
	if (class == OP_UNWRAP)
		readings |= W64_READ_UNROUNDED;
	if ((exceptions & W64_EXC_OVF) != 0 &&
	    (request->sr2 & W64_SR2_OVF_ENABLE) != 0)
		readings |= W64_READ_TRAP_RESULTS;
	if (class == OP_INTEGER || class == OP_TO_INTEGER || inexact_zero)
		readings |= W64_READ_STATUS_CLASSES;
	if (class == OP_TO_INTEGER &&
	    (exceptions & (W64_EXC_IOVF | W64_EXC_NAN)) != 0)
		readings |= W64_READ_CONVERSIONS;
	if (class == OP_COMPARE)
		readings |= compare_readings(request, out);
	if (class == OP_ARITHMETIC &&
	    (request->sr2 & W64_SR2_INX_ENABLE) != 0)
		readings |= W64_READ_INX_ENABLE;
	return (readings);
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FPU models' reference arithmetic (docs/design-fpu.md 6.3, 11.1,
 * 11.3): the WTL3132 and WTL3164 wrappers, one lane at a time, against
 * the Weitek data sheet's rules, the values the design works out for each
 * labelled reading, and IEEE arithmetic.
 *
 * The IEEE oracle is TestFloat's slowfloat, a bit-by-bit reference that
 * shares no code with SoftFloat, which the wrappers call. The random
 * differential tests compare every lane with it: where the design says a
 * model computes IEEE arithmetic, bit for bit; everywhere else the lane
 * must fall in a class a cited Weitek rule explains, and the result must
 * be that rule's, worked out here from slowfloat. A lane in no class
 * fails the test.
 *
 * Values are written as bit patterns: single-precision patterns are
 * 32-bit, WTL3164 register values 64-bit, a single in the high half.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <cm2/fastpath.h>

#include "fpu/fpu_arith.h"
#include "fpu/softfloat_cm2.h"

#include "harness.h"

/*
 * TestFloat's slow reference (third_party/testfloat/source/slowfloat.c),
 * linked from its own build. Its controls are ordinary globals with
 * SoftFloat's encodings.
 */
extern uint_fast8_t slowfloat_roundingMode;
extern uint_fast8_t slowfloat_detectTininess;
extern uint_fast8_t slowfloat_exceptionFlags;

float32_t	slow_f32_add(float32_t, float32_t);
float32_t	slow_f32_sub(float32_t, float32_t);
float32_t	slow_f32_mul(float32_t, float32_t);
float32_t	slow_f32_mulAdd(float32_t, float32_t, float32_t);
float32_t	slow_f32_div(float32_t, float32_t);
float32_t	slow_f32_sqrt(float32_t);
bool		slow_f32_eq(float32_t, float32_t);
bool		slow_f32_lt(float32_t, float32_t);
float64_t	slow_f32_to_f64(float32_t);
void		slow_f32_to_f128M(float32_t, float128_t *);
float64_t	slow_f64_add(float64_t, float64_t);
float64_t	slow_f64_sub(float64_t, float64_t);
float64_t	slow_f64_mul(float64_t, float64_t);
float64_t	slow_f64_div(float64_t, float64_t);
float64_t	slow_f64_sqrt(float64_t);
bool		slow_f64_eq(float64_t, float64_t);
bool		slow_f64_lt(float64_t, float64_t);
float32_t	slow_f64_to_f32(float64_t);
void		slow_f64_to_f128M(float64_t, float128_t *);
float32_t	slow_i32_to_f32(int32_t);
float64_t	slow_i32_to_f64(int32_t);
void		slow_f128M_add(const float128_t *, const float128_t *,
		    float128_t *);
void		slow_f128M_sub(const float128_t *, const float128_t *,
		    float128_t *);
void		slow_f128M_mul(const float128_t *, const float128_t *,
		    float128_t *);
void		slow_f128M_div(const float128_t *, const float128_t *,
		    float128_t *);
float32_t	slow_f128M_to_f32(const float128_t *);
float64_t	slow_f128M_to_f64(const float128_t *);

/* Single-precision patterns. */
#define F32_ONE		UINT32_C(0x3f800000)
#define F32_TWO		UINT32_C(0x40000000)
#define F32_HALF	UINT32_C(0x3f000000)
#define F32_MINUS_ONE	UINT32_C(0xbf800000)
#define F32_PLUS_ZERO	UINT32_C(0x00000000)
#define F32_MINUS_ZERO	UINT32_C(0x80000000)
#define F32_INFINITY	UINT32_C(0x7f800000)
#define F32_MAX		UINT32_C(0x7f7fffff)
#define F32_MIN_NORMAL	UINT32_C(0x00800000)
#define F32_NAN		UINT32_C(0x7fffffff)	/* the default NaN */

/* Double-precision patterns. */
#define F64_ONE		UINT64_C(0x3ff0000000000000)
#define F64_NAN		UINT64_C(0x7fffffffffffffff)
#define F64_MAX		UINT64_C(0x7fefffffffffffff)
#define F64_INFINITY	UINT64_C(0x7ff0000000000000)

/*
 * A single in a WTL3164 register, the high half with the low half zero,
 * and the integer a register holds in bits 52:21. Macros, so the case
 * tables can use them.
 */
#define REG32(bits)		((uint64_t)(uint32_t)(bits) << 32)
#define REG_INT(integer)	((uint64_t)(uint32_t)(int32_t)(integer) << 21)
#define REGISTER_SIGN_BIT	UINT64_C(0x8000000000000000)

/* An overflow's exceptions: OVF and INX [WTL3164 p. 161]. */
#define OVERFLOW_FLAGS		(W64_EXC_OVF | W64_EXC_INX)

/* A deterministic generator: xorshift64*. */
typedef struct rng {
	uint64_t	state;
} rng_t;

static uint64_t
rng_next(rng_t *rng)
{
	rng->state ^= rng->state >> 12;
	rng->state ^= rng->state << 25;
	rng->state ^= rng->state >> 27;
	return (rng->state * UINT64_C(0x2545f4914f6cdd1d));
}

static uint32_t
rng_below(rng_t *rng, uint32_t bound)
{
	return ((uint32_t)(rng_next(rng) % bound));
}

/* The big random loops depend on no fast path, so they run once. */
static bool
default_set(const test_context_t *context)
{
	return (cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()));
}

/* --- WTL3132 fixtures ---------------------------------------------- */

static w32_outcome_t
w32(w32_function_t function, uint32_t a, uint32_t m, uint32_t b,
    bool b_is_zero, bool m1)
{
	w32_operands_t in = { .a = a, .m = m, .b = b, .b_is_zero = b_is_zero,
	    .m1 = m1 };
	w32_outcome_t out;

	w32_arith(function, &in, &out);
	return (out);
}

/* A diadic ALU function. */
static w32_outcome_t
w32_alu(w32_function_t function, uint32_t a, uint32_t b)
{
	return (w32(function, a, 0, b, false, false));
}

/* A fused function with ABin the constant 0.0: a multiply. */
static w32_outcome_t
w32_product(w32_function_t function, uint32_t a, uint32_t m)
{
	return (w32(function, a, m, 0, true, false));
}

static w32_outcome_t
w32_monadic(w32_function_t function, uint32_t a, bool m1)
{
	return (w32(function, a, 0, 0, true, m1));
}

static void
expect_w32_value(test_context_t *context, const char *what,
    w32_outcome_t out, uint32_t value)
{
	TEST_CHECK(context, out.value == value, "%s: 0x%08x, expected 0x%08x",
	    what, out.value, value);
}

/* --- WTL3164 fixtures ---------------------------------------------- */

/* SR0 for IEEE or FAST mode under a rounding mode. */
static uint8_t
sr0_of(bool fast, uint32_t rounding)
{
	return ((uint8_t)((fast ? W64_SR0_FAST : 0) |
	    rounding << W64_SR0_ROUNDING_SHIFT));
}

/*
 * One WTL3164 lane: the wrapper's outcome and the readings w64_readings()
 * finds in the lane's request and outcome, as the model records them.
 */
typedef struct w64_lane {
	w64_outcome_t	outcome;
	uint32_t	readings;	/* W64_READ_ bits */
} w64_lane_t;

static w64_lane_t
w64_run(const w64_request_t *request)
{
	w64_lane_t lane;

	w64_arith(request, &lane.outcome);
	lane.readings = w64_readings(request, &lane.outcome);
	return (lane);
}

static w64_lane_t
w64_lane(w64_operation_t op, bool is_double, uint64_t a, uint64_t b,
    uint8_t sr0, uint8_t sr2)
{
	w64_request_t request = { .op = op, .double_precision = is_double,
	    .a = a, .b = b, .sr0 = sr0, .sr2 = sr2 };

	return (w64_run(&request));
}

static w64_outcome_t
w64(w64_operation_t op, bool is_double, uint64_t a, uint64_t b, uint8_t sr0,
    uint8_t sr2)
{
	return (w64_lane(op, is_double, a, b, sr0, sr2).outcome);
}

/* An expected WTL3164 outcome: the value, the exceptions and the code. */
typedef struct w64_expect {
	uint64_t	value;
	uint8_t		exceptions;
	uint8_t		code;
} w64_expect_t;

static bool
expect_w64(test_context_t *context, const char *what, w64_outcome_t out,
    w64_expect_t expected)
{
	return (TEST_REQUIRE(context, out.value == expected.value &&
	    out.exceptions == expected.exceptions &&
	    out.code == expected.code, "%s: value 0x%016llx exceptions 0x%02x "
	    "code %u, expected 0x%016llx 0x%02x %u", what,
	    (unsigned long long)out.value, out.exceptions, out.code,
	    (unsigned long long)expected.value, expected.exceptions,
	    expected.code));
}

static const char *const rounding_names[4] = {
	"to nearest", "toward zero", "toward +inf", "toward -inf",
};

/* ------------------------------------------------------------------- */
/* WTL3132: the data sheet's deviations [WTL3132 pp. 14, 40, 43]        */
/* ------------------------------------------------------------------- */

/*
 * A denormal operand is flushed to zero with its sign, with no flag, in
 * every function that takes one, fabs and fix included [WTL3132 p. 43].
 */
static void
test_w32_denormal_operands(test_context_t *context)
{
	w32_outcome_t out;

	out = w32_alu(W32_FADD, UINT32_C(0x00000001), F32_ONE);
	expect_w32_value(context, "fadd(denormal, 1.0)", out, F32_ONE);
	TEST_CHECK(context, !out.underflow && !out.overflow &&
	    out.readings == 0, "fadd(denormal, 1.0) raised an event");

	out = w32_alu(W32_FSUB, F32_ONE, UINT32_C(0x807fffff));
	expect_w32_value(context, "fsub(1.0, -denormal)", out, F32_ONE);

	/* fmac multiplies by the flushed zero: +0 x 1.0 is +0. */
	out = w32_product(W32_FMAC, UINT32_C(0x00400000), F32_ONE);
	expect_w32_value(context, "fmac(denormal, 1.0)", out, F32_PLUS_ZERO);
	TEST_CHECK(context, out.zero && !out.underflow, "fmac of a flushed "
	    "operand: zero %d underflow %d", out.zero, out.underflow);

	/* The flushed operand keeps its sign: -0 x 1.0 is -0. */
	out = w32_product(W32_FMAC, UINT32_C(0x80400000), F32_ONE);
	expect_w32_value(context, "fmac(-denormal, 1.0)", out, F32_MINUS_ZERO);

	out = w32_monadic(W32_FABS, UINT32_C(0x80000001), false);
	expect_w32_value(context, "fabs(-denormal)", out, F32_PLUS_ZERO);

	out = w32_monadic(W32_FIX, UINT32_C(0x007fffff), true);
	expect_w32_value(context, "fix(denormal)", out, 0);
	TEST_CHECK(context, !out.condition, "fix(denormal) out of range");
}

/*
 * An operand with exponent field 255 is not taken as a NaN or an
 * infinity [WTL3132 p. 43]: the ALU-only functions clear its fraction,
 * as the clamp of NaNs to infinity does [WTL3132 p. 14], and take
 * 2^128; the fused functions take 1.f x 2^128
 * (wtl3132-special-operands). No function but flut returns a NaN, and a
 * result with exponent field 255 has a zero fraction.
 */
static void
test_w32_exponent_255_operands(test_context_t *context)
{
	static const w32_function_t functions[] = {
		W32_FSUBR, W32_FSUB, W32_FADD, W32_FMNA, W32_FMNS, W32_FMAC,
		W32_FABS, W32_FIX,
	};
	w32_outcome_t out;
	rng_t rng = { UINT64_C(0x5eed3132) };

	/* 2^128 - 1.5 x 2^127 = 2^126. */
	out = w32_alu(W32_FADD, UINT32_C(0x7fc00001), UINT32_C(0xff400000));
	expect_w32_value(context, "fadd(0x7FC00001, 0xFF400000)", out,
	    UINT32_C(0x7e800000));
	TEST_CHECK(context, (out.readings & W32_READ_SPECIAL_OPERANDS) != 0,
	    "fadd of an exponent-255 operand did not note the reading");

	/* The ALU clears the fraction: 2^128 - 2^127 = 2^127. */
	out = w32_alu(W32_FSUB, UINT32_C(0x7f800001), UINT32_C(0x7f000000));
	expect_w32_value(context, "fsub(0x7F800001, 2^127)", out,
	    UINT32_C(0x7f000000));

	/* The multiplier keeps it: 1.f x 2^128 x 0.5 = 1.f x 2^127. */
	out = w32_product(W32_FMAC, UINT32_C(0x7f800001), F32_HALF);
	expect_w32_value(context, "fmac(0x7F800001, 0.5)", out,
	    UINT32_C(0x7f000001));
	TEST_CHECK(context, (out.readings & W32_READ_SPECIAL_OPERANDS) != 0,
	    "fmac of an exponent-255 operand did not note the reading");

	/* No NaN result, whatever the operands. */
	for (uint32_t i = 0; i < 4000; i++) {
		w32_function_t function = functions[rng_below(&rng,
		    CM2_NITEMS(functions))];
		uint32_t a = (uint32_t)rng_next(&rng) | UINT32_C(0x7f800000);
		uint32_t m = (uint32_t)rng_next(&rng);
		uint32_t b = (uint32_t)rng_next(&rng);

		if ((i & 1) != 0)
			m |= UINT32_C(0x7f800000);
		out = w32(function, a, m, b, (i & 2) != 0, (i & 4) != 0);
		if (function == W32_FIX)
			continue;
		if (!TEST_REQUIRE(context, (out.value & 0x7f800000) !=
		    0x7f800000 || (out.value & 0x007fffff) == 0,
		    "function %d of 0x%08x, 0x%08x, 0x%08x gave the NaN "
		    "0x%08x", (int)function, a, m, b, out.value))
			return;
	}
}

/*
 * A result too large for the format is the infinity of its sign and
 * sets Status [WTL3132 pp. 27, 43, Fig. 32]; rounding is to nearest even
 * first, so the largest finite value plus half its unit rounds up.
 */
static void
test_w32_overflow(test_context_t *context)
{
	w32_outcome_t out;

	out = w32_product(W32_FMAC, UINT32_C(0x7f000000), F32_TWO);
	expect_w32_value(context, "2^127 x 2", out, F32_INFINITY);
	TEST_CHECK(context, out.overflow, "2^127 x 2 did not overflow");

	out = w32_product(W32_FMNA, UINT32_C(0x7f000000), F32_TWO);
	expect_w32_value(context, "-(2^127 x 2)", out, UINT32_C(0xff800000));
	TEST_CHECK(context, out.overflow && out.condition, "-(2^127 x 2): "
	    "overflow %d condition %d", out.overflow, out.condition);

	/* max + 2^103 is the midpoint below 2^128: it rounds to even, up. */
	out = w32_alu(W32_FADD, F32_MAX, UINT32_C(0x73000000));
	expect_w32_value(context, "max + half its unit", out, F32_INFINITY);
	TEST_CHECK(context, out.overflow, "max + half a unit: no overflow");

	/* max + 2^102 rounds back to max. */
	out = w32_alu(W32_FADD, F32_MAX, UINT32_C(0x72800000));
	expect_w32_value(context, "max + a quarter unit", out, F32_MAX);
	TEST_CHECK(context, !out.overflow, "max + a quarter unit overflowed");
}

/*
 * A result smaller than 2^-126 in magnitude after rounding becomes zero
 * with the result's sign and sets Zero [WTL3132 p. 43]
 * (wtl3132-underflow); a result that rounds to 2^-126 from below is
 * delivered, and the reading is noted for every nonzero exact result
 * below 2^-126.
 */
static void
test_w32_tiny_results(test_context_t *context)
{
	w32_outcome_t out;

	out = w32_alu(W32_FSUB, UINT32_C(0x00800001), F32_MIN_NORMAL);
	expect_w32_value(context, "2^-149 result", out, F32_PLUS_ZERO);
	TEST_CHECK(context, out.underflow && out.zero && out.condition &&
	    (out.readings & W32_READ_UNDERFLOW) != 0, "2^-149: underflow %d "
	    "zero %d condition %d readings 0x%x", out.underflow, out.zero,
	    out.condition, out.readings);

	out = w32_alu(W32_FSUB, UINT32_C(0x80800001), UINT32_C(0x80800000));
	expect_w32_value(context, "-2^-149 result", out, F32_MINUS_ZERO);

	/* 2^-125 - 2^-126 is exactly 2^-126: not tiny, no reading. */
	out = w32_alu(W32_FSUB, UINT32_C(0x01000000), F32_MIN_NORMAL);
	expect_w32_value(context, "2^-126 result", out, F32_MIN_NORMAL);
	TEST_CHECK(context, !out.underflow && out.readings == 0, "2^-126: "
	    "underflow %d readings 0x%x", out.underflow, out.readings);

	/*
	 * The design's pin: 0x20000001 x 0x1FFFFFFE is 2^-126 - 2^-172,
	 * which rounds to 2^-126, so it is delivered and Zero stays clear,
	 * where tininess judged before rounding would give +0.
	 */
	out = w32_product(W32_FMAC, UINT32_C(0x20000001), UINT32_C(0x1ffffffe));
	expect_w32_value(context, "fmac(0x20000001, 0x1FFFFFFE)", out,
	    F32_MIN_NORMAL);
	TEST_CHECK(context, !out.underflow && !out.zero &&
	    (out.readings & W32_READ_UNDERFLOW) != 0, "the underflow pin: "
	    "underflow %d zero %d readings 0x%x", out.underflow, out.zero,
	    out.readings);
}

/* Rounding is to nearest, ties to even [WTL3132 p. 43]. */
static void
test_w32_round_to_nearest_even(test_context_t *context)
{
	expect_w32_value(context, "1 + 2^-24", w32_alu(W32_FADD, F32_ONE,
	    UINT32_C(0x33800000)), F32_ONE);
	expect_w32_value(context, "(1 + 2^-23) + 2^-24", w32_alu(W32_FADD,
	    UINT32_C(0x3f800001), UINT32_C(0x33800000)),
	    UINT32_C(0x3f800002));
	expect_w32_value(context, "1 + 2^-24(1 + 2^-23)", w32_alu(W32_FADD,
	    F32_ONE, UINT32_C(0x33800001)), UINT32_C(0x3f800001));
	expect_w32_value(context, "1 - 2^-25", w32_alu(W32_FSUB, F32_ONE,
	    UINT32_C(0x33000000)), F32_ONE);
}

/*
 * The fused functions round once (wtl3132-fused-rounding). The cases are
 * built so that a first rounding to nearest in double precision lands on
 * a single-precision midpoint: with b = 2^E(1 + (2k + 1)2^-23), whose
 * last bit is odd, a = 2^(E-24)(1 + r 2^-23) and m = 1 - r 2^-23, the
 * exact a x m + b is b + 2^(E-24) - r^2 2^(E-70), just below the midpoint
 * above b by less than half a double unit. Rounded once it is b; rounded
 * to nearest in double first, it becomes the midpoint, which then rounds
 * to even, b + 1 unit. The test shows the wrapper gives b and the
 * control gives b + 1 unit, so it can see the difference. The data
 * sheet's only claim is the bound of 3 units in the last place [WTL3132
 * p. 43], which every case meets.
 */
static uint32_t
double_rounded_fmac(uint32_t a, uint32_t m, uint32_t b)
{
	float64_t product, sum;
	float32_t result;

	softfloat_roundingMode = softfloat_round_near_even;
	product = f64_mul(f32_to_f64((float32_t){ .v = a }),
	    f32_to_f64((float32_t){ .v = m }));
	sum = f64_add(product, f32_to_f64((float32_t){ .v = b }));
	result = f64_to_f32(sum);
	return (result.v);
}

static void
test_w32_fused_rounding(test_context_t *context)
{
	rng_t rng = { UINT64_C(0xf05ed) };
	uint32_t seen_difference = 0;

	for (uint32_t i = 0; i < 2000; i++) {
		uint32_t field = 40 + rng_below(&rng, 160);	/* E + 127 */
		uint32_t k = rng_below(&rng, 1U << 22);
		uint32_t r = 1 + rng_below(&rng, 360);
		uint32_t sign = (i & 1) != 0 ? UINT32_C(0x80000000) : 0;
		uint32_t b = sign | field << 23 | (2 * k + 1);
		uint32_t a = sign | (field - 24) << 23 | r;
		uint32_t m = UINT32_C(0x3f800000) - 2 * r;	/* 1 - r 2^-23 */
		w32_outcome_t out = w32(W32_FMAC, a, m, b, false, false);
		uint32_t control = double_rounded_fmac(a, m, b);
		float32_t exact;

		slowfloat_roundingMode = softfloat_round_near_even;
		exact = slow_f32_mulAdd((float32_t){ .v = a },
		    (float32_t){ .v = m }, (float32_t){ .v = b });
		if (!TEST_REQUIRE(context, out.value == b &&
		    exact.v == b && (out.readings &
		    W32_READ_FUSED_ROUNDING) != 0, "fmac(0x%08x, 0x%08x, "
		    "0x%08x): 0x%08x, slowfloat 0x%08x, expected 0x%08x",
		    a, m, b, out.value, exact.v, b))
			return;
		if (control != b)
			seen_difference++;
	}
	TEST_CHECK(context, seen_difference == 2000, "the round-to-nearest "
	    "control rounded %u of 2000 constructed cases wrongly",
	    seen_difference);
}

/*
 * The bound of 3 units in the last place [WTL3132 p. 43] on random
 * normal fused cases whose result is normal: the wrapper's single
 * rounding is the correctly rounded result, 0 units off.
 */
static void
test_w32_fused_bound(test_context_t *context)
{
	rng_t rng = { UINT64_C(0xb0d3) };
	uint32_t checked = 0;

	for (uint32_t i = 0; i < 20000 && checked < 10000; i++) {
		uint32_t a = (uint32_t)rng_next(&rng) & UINT32_C(0x9fffffff);
		uint32_t m = ((uint32_t)rng_next(&rng) & UINT32_C(0x9fffffff)) |
		    UINT32_C(0x20000000);
		uint32_t b = ((uint32_t)rng_next(&rng) & UINT32_C(0x9fffffff)) |
		    UINT32_C(0x20000000);
		w32_outcome_t out;
		float32_t exact;
		uint32_t field, distance;

		if (((a >> 23) & 0xff) == 0)
			continue;
		out = w32(W32_FMAC, a, m, b, false, false);
		slowfloat_roundingMode = softfloat_round_near_even;
		exact = slow_f32_mulAdd((float32_t){ .v = a },
		    (float32_t){ .v = m }, (float32_t){ .v = b });
		field = (exact.v >> 23) & 0xff;
		if (field == 0 || field == 0xff)
			continue;
		distance = out.value > exact.v ? out.value - exact.v :
		    exact.v - out.value;
		checked++;
		if (!TEST_REQUIRE(context, distance == 0 && ((out.value ^
		    exact.v) & UINT32_C(0x80000000)) == 0, "fmac(0x%08x, "
		    "0x%08x, 0x%08x): 0x%08x, correctly rounded 0x%08x", a, m,
		    b, out.value, exact.v))
			return;
	}
	TEST_CHECK(context, checked >= 5000, "only %u fused cases checked",
	    checked);
}

/*
 * With ABin = 0.0, fmac is the IEEE product, zero's sign included
 * [WTL3132 pp. 13, 43]; fmna and fmns give the negated product, which
 * for fmna differs from the sum -p + 0.0 when p is +0
 * (wtl3132-zero-sign).
 */
static void
test_w32_multiply_zero_sign(test_context_t *context)
{
	w32_outcome_t out;

	out = w32_product(W32_FMAC, F32_ONE, F32_MINUS_ZERO);
	expect_w32_value(context, "fmac(1, -0) with ABin 0.0", out,
	    F32_MINUS_ZERO);
	TEST_CHECK(context, out.readings == 0, "fmac's product noted 0x%x",
	    out.readings);

	out = w32_product(W32_FMAC, F32_TWO, UINT32_C(0x40400000));
	expect_w32_value(context, "fmac(2, 3) with ABin 0.0", out,
	    UINT32_C(0x40c00000));

	out = w32_product(W32_FMNA, F32_ONE, F32_PLUS_ZERO);
	expect_w32_value(context, "fmna(1, +0) with ABin 0.0", out,
	    F32_MINUS_ZERO);
	TEST_CHECK(context, (out.readings & W32_READ_ZERO_SIGN) != 0,
	    "fmna's -(+0) did not note wtl3132-zero-sign");

	out = w32_product(W32_FMNA, F32_ONE, F32_MINUS_ZERO);
	expect_w32_value(context, "fmna(1, -0) with ABin 0.0", out,
	    F32_PLUS_ZERO);
	TEST_CHECK(context, out.readings == 0, "fmna's -(-0) noted 0x%x",
	    out.readings);

	out = w32_product(W32_FMNS, F32_ONE, F32_PLUS_ZERO);
	expect_w32_value(context, "fmns(1, +0) with ABin 0.0", out,
	    F32_MINUS_ZERO);
	TEST_CHECK(context, out.readings == 0, "fmns's -(+0) - 0.0 noted 0x%x",
	    out.readings);
}

/*
 * An exact zero sum is +0 (wtl3132-zero-sign); IEEE's rounding to
 * nearest gives -0 only for -0 + -0, the one case noted.
 */
static void
test_w32_exact_zero_sum(test_context_t *context)
{
	w32_outcome_t out;

	out = w32_alu(W32_FADD, F32_ONE, F32_MINUS_ONE);
	expect_w32_value(context, "1 + -1", out, F32_PLUS_ZERO);
	TEST_CHECK(context, out.readings == 0 && out.zero, "1 + -1: zero %d "
	    "readings 0x%x", out.zero, out.readings);

	out = w32_alu(W32_FADD, F32_MINUS_ZERO, F32_MINUS_ZERO);
	expect_w32_value(context, "-0 + -0", out, F32_PLUS_ZERO);
	TEST_CHECK(context, (out.readings & W32_READ_ZERO_SIGN) != 0,
	    "-0 + -0 did not note wtl3132-zero-sign");

	out = w32_alu(W32_FSUB, F32_MINUS_ZERO, F32_PLUS_ZERO);
	expect_w32_value(context, "-0 - +0", out, F32_PLUS_ZERO);
	TEST_CHECK(context, (out.readings & W32_READ_ZERO_SIGN) != 0,
	    "-0 - +0 did not note wtl3132-zero-sign");

	/* Two negative denormals flush to -0 each. */
	out = w32_alu(W32_FADD, UINT32_C(0x80000001), UINT32_C(0x80000001));
	expect_w32_value(context, "-denormal + -denormal", out, F32_PLUS_ZERO);
	TEST_CHECK(context, (out.readings & W32_READ_ZERO_SIGN) != 0,
	    "flushed -0 + -0 did not note wtl3132-zero-sign");

	/* A fused cancellation with a nonzero addend. */
	out = w32(W32_FMAC, F32_TWO, F32_MINUS_ONE, F32_TWO, false, false);
	expect_w32_value(context, "2 x -1 + 2", out, F32_PLUS_ZERO);
	TEST_CHECK(context, out.readings == W32_READ_FUSED_ROUNDING,
	    "2 x -1 + 2 noted 0x%x", out.readings);
}

/*
 * fix rounds toward -infinity with M1 = 0 [WTL3132 pp. 37, 43] and to
 * nearest with M1 = 1, ties to even (wtl3132-fix); it clamps to
 * 0x007FFFFF or 0xFF800000 by sign, an operand with exponent field 255
 * included, and its range test finds a magnitude above 2^22 [WTL3132
 * p. 42].
 */
static void
test_w32_fix(test_context_t *context)
{
	w32_outcome_t out;

	expect_w32_value(context, "fix(-1.5), M1 0",
	    w32_monadic(W32_FIX, UINT32_C(0xbfc00000), false),
	    UINT32_C(0xfffffffe));
	expect_w32_value(context, "fix(1.5), M1 0",
	    w32_monadic(W32_FIX, UINT32_C(0x3fc00000), false), 1);
	expect_w32_value(context, "fix(-0.25), M1 0",
	    w32_monadic(W32_FIX, UINT32_C(0xbe800000), false),
	    UINT32_C(0xffffffff));

	out = w32_monadic(W32_FIX, UINT32_C(0x40200000), true);	/* 2.5 */
	expect_w32_value(context, "fix(2.5), M1 1", out, 2);
	TEST_CHECK(context, (out.readings & W32_READ_FIX) != 0,
	    "fix(2.5) did not note wtl3132-fix");
	out = w32_monadic(W32_FIX, UINT32_C(0x40600000), true);	/* 3.5 */
	expect_w32_value(context, "fix(3.5), M1 1", out, 4);
	TEST_CHECK(context, out.readings == 0, "fix(3.5) noted 0x%x: both tie "
	    "rules give 4", out.readings);
	out = w32_monadic(W32_FIX, UINT32_C(0x3fa00000), true);	/* 1.25 */
	expect_w32_value(context, "fix(1.25), M1 1", out, 1);
	TEST_CHECK(context, out.readings == 0, "fix(1.25) noted 0x%x",
	    out.readings);

	expect_w32_value(context, "fix(2^23)", w32_monadic(W32_FIX,
	    UINT32_C(0x4b000000), false), UINT32_C(0x007fffff));
	expect_w32_value(context, "fix(-2^23)", w32_monadic(W32_FIX,
	    UINT32_C(0xcb000000), false), UINT32_C(0xff800000));
	expect_w32_value(context, "fix(-2^23 - 2)", w32_monadic(W32_FIX,
	    UINT32_C(0xcb000001), false), UINT32_C(0xff800000));
	expect_w32_value(context, "fix(2^23 - 0.5), M1 1", w32_monadic(W32_FIX,
	    UINT32_C(0x4affffff), true), UINT32_C(0x007fffff));
	expect_w32_value(context, "fix(1e9)", w32_monadic(W32_FIX,
	    UINT32_C(0x4e6e6b28), true), UINT32_C(0x007fffff));
	expect_w32_value(context, "fix(0x7F800000)", w32_monadic(W32_FIX,
	    F32_INFINITY, false), UINT32_C(0x007fffff));
	expect_w32_value(context, "fix(0xFFC00000)", w32_monadic(W32_FIX,
	    UINT32_C(0xffc00000), false), UINT32_C(0xff800000));

	TEST_CHECK(context, !w32_monadic(W32_FIX, UINT32_C(0x4a800000),
	    true).condition, "fix(2^22) is out of range");
	TEST_CHECK(context, w32_monadic(W32_FIX, UINT32_C(0x4a800001),
	    true).condition, "fix(2^22 + 0.5) is in range");
	TEST_CHECK(context, w32_monadic(W32_FIX, UINT32_C(0xca800001),
	    false).condition, "fix(-2^22 - 0.5) is in range");
	TEST_CHECK(context, w32_monadic(W32_FIX, UINT32_C(0xff800000),
	    false).condition, "fix(-infinity) is in range");
}

/*
 * float converts a 24-bit two's-complement integer exactly [WTL3132 p.
 * 42]; it reads bits 23:0 (wtl3132-float-range), and its range test
 * finds bits 31:24 that are not bit 23's sign extension.
 */
static void
test_w32_float(test_context_t *context)
{
	w32_outcome_t out;

	out = w32_monadic(W32_FLOAT, 5, true);
	expect_w32_value(context, "float(5)", out, UINT32_C(0x40a00000));
	TEST_CHECK(context, !out.condition && out.readings == 0, "float(5): "
	    "condition %d readings 0x%x", out.condition, out.readings);

	out = w32_monadic(W32_FLOAT, UINT32_C(0xffffffff), true);
	expect_w32_value(context, "float(-1)", out, F32_MINUS_ONE);
	TEST_CHECK(context, out.readings == 0, "float(-1) noted 0x%x",
	    out.readings);

	out = w32_monadic(W32_FLOAT, UINT32_C(0x00ffffff), true);
	expect_w32_value(context, "float(0x00FFFFFF)", out, F32_MINUS_ONE);
	TEST_CHECK(context, out.condition && (out.readings &
	    W32_READ_FLOAT_RANGE) != 0, "float(0x00FFFFFF): condition %d "
	    "readings 0x%x", out.condition, out.readings);

	out = w32_monadic(W32_FLOAT, UINT32_C(0x12000003), true);
	expect_w32_value(context, "float(0x12000003)", out,
	    UINT32_C(0x40400000));
	TEST_CHECK(context, out.condition && (out.readings &
	    W32_READ_FLOAT_RANGE) != 0, "float(0x12000003): condition %d "
	    "readings 0x%x", out.condition, out.readings);

	expect_w32_value(context, "float(2^23 - 1)", w32_monadic(W32_FLOAT,
	    UINT32_C(0x007fffff), false), UINT32_C(0x4afffffe));
	expect_w32_value(context, "float(-2^23)", w32_monadic(W32_FLOAT,
	    UINT32_C(0xff800000), false), UINT32_C(0xcb000000));
}

/*
 * fabs clears the sign, flushes a denormal to +0, gives +infinity for an
 * operand with exponent field 255 and tests for zero only when M1 is 0
 * [WTL3132 pp. 14, 27, 43].
 */
static void
test_w32_fabs(test_context_t *context)
{
	w32_outcome_t out;

	expect_w32_value(context, "fabs(-2)", w32_monadic(W32_FABS,
	    UINT32_C(0xc0000000), false), F32_TWO);
	expect_w32_value(context, "fabs(-infinity)", w32_monadic(W32_FABS,
	    UINT32_C(0xff800000), false), F32_INFINITY);
	expect_w32_value(context, "fabs(0x7FC00000)", w32_monadic(W32_FABS,
	    UINT32_C(0x7fc00000), false), F32_INFINITY);

	out = w32_monadic(W32_FABS, UINT32_C(0x80000001), false);
	TEST_CHECK(context, out.value == 0 && out.zero && out.condition,
	    "fabs(-denormal), M1 0: 0x%08x zero %d condition %d", out.value,
	    out.zero, out.condition);
	out = w32_monadic(W32_FABS, UINT32_C(0x80000001), true);
	TEST_CHECK(context, out.value == 0 && !out.zero && !out.condition,
	    "fabs(-denormal), M1 1: 0x%08x zero %d condition %d", out.value,
	    out.zero, out.condition);
}

/*
 * flut gives 0x7FFFFFFF for a zero operand and zero for an operand above
 * 0x7F800000 [WTL3132 p. 40]; the rest is wtl3132-flut-table's formula,
 * a seed within half an eighth-bit unit of 2 / (1 + (i + 1/2) / 128).
 */
static void
test_w32_flut(test_context_t *context)
{
	w32_outcome_t out;

	out = w32_monadic(W32_FLUT, F32_PLUS_ZERO, false);
	expect_w32_value(context, "flut(+0)", out, F32_NAN);
	TEST_CHECK(context, (out.readings & W32_READ_FLUT_TABLE) != 0 &&
	    !out.zero && !out.condition, "flut(+0): readings 0x%x",
	    out.readings);
	expect_w32_value(context, "flut(-denormal)", w32_monadic(W32_FLUT,
	    UINT32_C(0x80000005), false), F32_NAN);
	expect_w32_value(context, "flut(0x7F800001)", w32_monadic(W32_FLUT,
	    UINT32_C(0x7f800001), false), F32_PLUS_ZERO);
	expect_w32_value(context, "flut(-infinity)", w32_monadic(W32_FLUT,
	    UINT32_C(0xff800000), false), F32_MINUS_ZERO);
	expect_w32_value(context, "flut(2^126)", w32_monadic(W32_FLUT,
	    UINT32_C(0x7e800000), false), F32_PLUS_ZERO);

	/* 1.0: i = 0, seed 255/128 x 2^-1. */
	expect_w32_value(context, "flut(1)", w32_monadic(W32_FLUT, F32_ONE,
	    false), UINT32_C(0x3f7f0000));
	expect_w32_value(context, "flut(-1)", w32_monadic(W32_FLUT,
	    F32_MINUS_ONE, false), UINT32_C(0xbf7f0000));
	expect_w32_value(context, "flut(2)", w32_monadic(W32_FLUT, F32_TWO,
	    false), UINT32_C(0x3eff0000));

	for (uint32_t i = 0; i < 128; i++) {
		uint32_t operand = F32_ONE | i << 16 | UINT32_C(0x8000);
		uint32_t seed = w32_monadic(W32_FLUT, operand, false).value;
		uint32_t q = 128 + ((seed >> 16) & 0x7f);
		uint32_t d = 257 + 2 * i;
		uint32_t product = q * d;
		uint32_t error = product > 65536 ? product - 65536 :
		    65536 - product;

		/* |q - 65536/d| <= 1/2, in units of 1/d. */
		if (!TEST_REQUIRE(context, 2 * error <= d && (seed >> 23) ==
		    126 && (seed & 0xffff) == 0, "flut(0x%08x) = 0x%08x", operand,
		    seed))
			return;
	}
}

/* ------------------------------------------------------------------- */
/* WTL3164: the data sheet's rules and the labelled readings' pins      */
/* ------------------------------------------------------------------- */

/* A lane's FPEX outputs and readings, beside its value. */
typedef struct w64_fpex_expect {
	bool		source_fpex;
	bool		result_fpex;
	uint32_t	readings;	/* the W64_READ_ bits, exactly */
} w64_fpex_expect_t;

static void
expect_w64_fpex(test_context_t *context, const char *what, w64_lane_t lane,
    w64_fpex_expect_t expected)
{
	const w64_outcome_t *out = &lane.outcome;

	TEST_CHECK(context, out->source_fpex == expected.source_fpex &&
	    out->result_fpex == expected.result_fpex &&
	    lane.readings == expected.readings,
	    "%s: source FPEX %d result FPEX %d readings 0x%x, expected %d %d "
	    "and 0x%x", what, out->source_fpex, out->result_fpex,
	    lane.readings, expected.source_fpex, expected.result_fpex,
	    expected.readings);
}

/* SR2's two controls [WTL3164 p. 67]. */
#define UNF_CONTROL	W64_SR2_UNF_CONTROL
#define DNRM_CONTROL	W64_SR2_DNRM_CONTROL

/*
 * A tiny result [WTL3164 pp. 67, 71, 161]: tininess is judged after
 * rounding, and the result is zero with its sign and INX in FAST mode
 * (wtl3164-underflow), SoftFloat's denormal in IEEE mode with UNF
 * CONTROL 1 (wtl3164-unf-control), and the unrounded number with UNF
 * CONTROL 0 (wtl3164-unrounded): the significand rounded in the node's
 * mode, the biased exponent modulo 2^8 or 2^11. UNF raises FPEX in IEEE
 * mode alone [p. 73]. DFMUL of 0x2000000000000001 by 0x1FFFFFFFFFFFFFFE
 * is 2^-1022 - 2^-1126 exactly, which rounds up to the smallest normal
 * and down to the significand of all ones with biased exponent 0;
 * FMUL of 0x20000001 by 0x1FFFFFFE is 2^-126 - 2^-172.
 */
static void
test_w64_underflow(test_context_t *context)
{
	static const struct {
		bool		is_double;
		uint64_t	a, b;
		uint64_t	smallest_normal, low;
	} cases[] = {
		{ true, UINT64_C(0x2000000000000001),
		    UINT64_C(0x1ffffffffffffffe), UINT64_C(0x0010000000000000),
		    UINT64_C(0x000fffffffffffff) },
		{ false, UINT64_C(0x2000000100000000),
		    UINT64_C(0x1ffffffe00000000), REG32(F32_MIN_NORMAL),
		    REG32(UINT32_C(0x007fffff)) },
	};
	char what[96];

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		for (uint32_t r = 0; r < 4; r++) {
			bool up = r == W64_ROUND_NEAREST || r == W64_ROUND_UP;

			for (uint32_t mode = 0; mode < 4; mode++) {
				bool fast = (mode & 1) != 0;
				bool control = (mode & 2) != 0;
				w64_lane_t lane = w64_lane(W64_MUL,
				    cases[i].is_double, cases[i].a, cases[i].b,
				    sr0_of(fast, r), control ? UNF_CONTROL : 0);
				w64_expect_t expected;
				w64_fpex_expect_t fpex = { false, !fast, 0 };

				if (up) {
					expected = (w64_expect_t){
					    cases[i].smallest_normal,
					    W64_EXC_INX, 6 };
					fpex.result_fpex = false;
				} else if (fast) {
					expected = (w64_expect_t){ 0,
					    W64_EXC_UNF | W64_EXC_INX, 0 };
					fpex.readings = W64_READ_UNDERFLOW |
					    W64_READ_STATUS_CLASSES;
				} else if (control) {
					expected = (w64_expect_t){
					    cases[i].low,
					    W64_EXC_UNF | W64_EXC_INX, 6 };
					fpex.readings = W64_READ_UNF_CONTROL;
				} else {
					expected = (w64_expect_t){
					    cases[i].low,
					    W64_EXC_UNF | W64_EXC_INX, 11 };
					fpex.readings = W64_READ_UNROUNDED;
				}
				(void)snprintf(what, sizeof(what), "%s pin %s, "
				    "%s, UNF CONTROL %d", cases[i].is_double ?
				    "DFMUL" : "FMUL", rounding_names[r], fast ?
				    "FAST" : "IEEE", control);
				if (expect_w64(context, what, lane.outcome,
				    expected))
					expect_w64_fpex(context, what, lane,
					    fpex);
			}
		}
	}
}

/*
 * The tiny results of IEEE mode by rounding mode, under UNF CONTROL 1,
 * SoftFloat's denormal or zero, and UNF CONTROL 0, the unrounded number
 * with code 10 when exact and 11 when not [WTL3164 pp. 64, 67, 71]. The
 * unrounded number's exponent field wraps: 2^-1075 x (1 + 2^-51 +
 * 2^-104) has biased exponent -52, field 0x7CC, and 2^-200 as a single
 * -73, field 0xB7. DFCNVT of 2^-1000 lies below the unrounded numbers'
 * range [p. 160]: its biased exponent -873 gives field 0x97 by the same
 * rule (wtl3164-unrounded), a value worked by hand here rather than by
 * the differential's oracle, which shares the model's scaling. A
 * significand that rounds up to 2 carries into the
 * exponent: (2 - 2^-40) x 2^-140 narrowed to nearest is 2^-139, field
 * 0xF4.
 */
static void
test_w64_unf_control(test_context_t *context)
{
	static const struct {
		const char	*what;
		w64_operation_t	op;
		bool		is_double;
		uint64_t	a, b;
		w64_expect_t	rounded[4];	/* UNF CONTROL 1, by mode */
		w64_expect_t	unrounded[4];	/* UNF CONTROL 0 */
	} cases[] = {
		{ "DFMUL 0x0010000000000001 x 0x3CA0000000000001", W64_MUL,
		    true, UINT64_C(0x0010000000000001),
		    UINT64_C(0x3ca0000000000001), {
		    { 1, W64_EXC_UNF | W64_EXC_INX, 6 },
		    { 0, W64_EXC_UNF | W64_EXC_INX, 0 },
		    { 1, W64_EXC_UNF | W64_EXC_INX, 6 },
		    { 0, W64_EXC_UNF | W64_EXC_INX, 0 } }, {
		    { UINT64_C(0x7cc0000000000002), W64_EXC_UNF | W64_EXC_INX,
		    11 },
		    { UINT64_C(0x7cc0000000000002), W64_EXC_UNF | W64_EXC_INX,
		    11 },
		    { UINT64_C(0x7cc0000000000003), W64_EXC_UNF | W64_EXC_INX,
		    11 },
		    { UINT64_C(0x7cc0000000000002), W64_EXC_UNF | W64_EXC_INX,
		    11 } } },
		{ "FMUL 2^-100 squared", W64_MUL, false,
		    REG32(UINT32_C(0x0d800000)), REG32(UINT32_C(0x0d800000)), {
		    { 0, W64_EXC_UNF | W64_EXC_INX, 0 },
		    { 0, W64_EXC_UNF | W64_EXC_INX, 0 },
		    { REG32(1), W64_EXC_UNF | W64_EXC_INX, 6 },
		    { 0, W64_EXC_UNF | W64_EXC_INX, 0 } }, {
		    { REG32(UINT32_C(0x5b800000)), W64_EXC_UNF, 10 },
		    { REG32(UINT32_C(0x5b800000)), W64_EXC_UNF, 10 },
		    { REG32(UINT32_C(0x5b800000)), W64_EXC_UNF, 10 },
		    { REG32(UINT32_C(0x5b800000)), W64_EXC_UNF, 10 } } },
		{ "DFCNVT 2^-200", W64_CNVT, true,
		    UINT64_C(0x3370000000000000), 0, {
		    { 0, W64_EXC_UNF | W64_EXC_INX, 0 },
		    { 0, W64_EXC_UNF | W64_EXC_INX, 0 },
		    { REG32(1), W64_EXC_UNF | W64_EXC_INX, 6 },
		    { 0, W64_EXC_UNF | W64_EXC_INX, 0 } }, {
		    { REG32(UINT32_C(0x5b800000)), W64_EXC_UNF, 10 },
		    { REG32(UINT32_C(0x5b800000)), W64_EXC_UNF, 10 },
		    { REG32(UINT32_C(0x5b800000)), W64_EXC_UNF, 10 },
		    { REG32(UINT32_C(0x5b800000)), W64_EXC_UNF, 10 } } },
		{ "DFCNVT 2^-1000", W64_CNVT, true,
		    UINT64_C(0x0170000000000000), 0, {
		    { 0, W64_EXC_UNF | W64_EXC_INX, 0 },
		    { 0, W64_EXC_UNF | W64_EXC_INX, 0 },
		    { REG32(1), W64_EXC_UNF | W64_EXC_INX, 6 },
		    { 0, W64_EXC_UNF | W64_EXC_INX, 0 } }, {
		    { REG32(UINT32_C(0x4b800000)), W64_EXC_UNF, 10 },
		    { REG32(UINT32_C(0x4b800000)), W64_EXC_UNF, 10 },
		    { REG32(UINT32_C(0x4b800000)), W64_EXC_UNF, 10 },
		    { REG32(UINT32_C(0x4b800000)), W64_EXC_UNF, 10 } } },
		{ "DFCNVT (2 - 2^-40) x 2^-140", W64_CNVT, true,
		    UINT64_C(0x373ffffffffff000), 0, {
		    { REG32(UINT32_C(0x00000400)), W64_EXC_UNF | W64_EXC_INX,
		    6 },
		    { REG32(UINT32_C(0x000003ff)), W64_EXC_UNF | W64_EXC_INX,
		    6 },
		    { REG32(UINT32_C(0x00000400)), W64_EXC_UNF | W64_EXC_INX,
		    6 },
		    { REG32(UINT32_C(0x000003ff)), W64_EXC_UNF | W64_EXC_INX,
		    6 } }, {
		    { REG32(UINT32_C(0x7a000000)), W64_EXC_UNF | W64_EXC_INX,
		    11 },
		    { REG32(UINT32_C(0x79ffffff)), W64_EXC_UNF | W64_EXC_INX,
		    11 },
		    { REG32(UINT32_C(0x7a000000)), W64_EXC_UNF | W64_EXC_INX,
		    11 },
		    { REG32(UINT32_C(0x79ffffff)), W64_EXC_UNF | W64_EXC_INX,
		    11 } } },
	};
	char what[128];

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		for (uint32_t r = 0; r < 4; r++) {
			w64_lane_t rounded = w64_lane(cases[i].op,
			    cases[i].is_double, cases[i].a, cases[i].b,
			    sr0_of(false, r), UNF_CONTROL);
			w64_lane_t unrounded = w64_lane(cases[i].op,
			    cases[i].is_double, cases[i].a, cases[i].b,
			    sr0_of(false, r), 0);

			(void)snprintf(what, sizeof(what), "%s, %s, UNF "
			    "CONTROL 1", cases[i].what, rounding_names[r]);
			/* A zero delivered inexact: wtl3164-status-classes. */
			if (expect_w64(context, what, rounded.outcome,
			    cases[i].rounded[r]))
				expect_w64_fpex(context, what, rounded,
				    (w64_fpex_expect_t){ false, true,
				    W64_READ_UNF_CONTROL |
				    (cases[i].rounded[r].code <=
				    W64_CODE_NEG_ZERO ?
				    W64_READ_STATUS_CLASSES : 0) });
			(void)snprintf(what, sizeof(what), "%s, %s, UNF "
			    "CONTROL 0", cases[i].what, rounding_names[r]);
			if (expect_w64(context, what, unrounded.outcome,
			    cases[i].unrounded[r]))
				expect_w64_fpex(context, what, unrounded,
				    (w64_fpex_expect_t){ false, true,
				    W64_READ_UNROUNDED });
		}
	}
}

/*
 * An overflow delivers the infinity or the largest finite value of the
 * rounding mode [WTL3164 p. 161], whether or not OVF is enabled: the
 * enable raises FPEX and nothing else (wtl3164-trap-results, recorded
 * where the enable is set) [pp. 67, 73].
 */
static void
test_w64_overflow(test_context_t *context)
{
	static const struct {
		const char	*what;
		w64_operation_t	op;
		bool		is_double;
		uint64_t	a, b;
		w64_expect_t	expected[4];	/* by rounding mode */
	} cases[] = {
		{ "DFMUL 0x7FE0000000000000 squared", W64_MUL, true,
		    UINT64_C(0x7fe0000000000000),
		    UINT64_C(0x7fe0000000000000), {
		    { F64_INFINITY, OVERFLOW_FLAGS, 9 },
		    { F64_MAX, OVERFLOW_FLAGS, 9 },
		    { F64_INFINITY, OVERFLOW_FLAGS, 9 },
		    { F64_MAX, OVERFLOW_FLAGS, 9 } } },
		{ "DFMUL -max x max", W64_MUL, true,
		    UINT64_C(0xffefffffffffffff), F64_MAX, {
		    { F64_INFINITY | REGISTER_SIGN_BIT, OVERFLOW_FLAGS, 9 },
		    { F64_MAX | REGISTER_SIGN_BIT, OVERFLOW_FLAGS, 9 },
		    { F64_MAX | REGISTER_SIGN_BIT, OVERFLOW_FLAGS, 9 },
		    { F64_INFINITY | REGISTER_SIGN_BIT, OVERFLOW_FLAGS, 9 } } },
		{ "DFADD max + 2^894", W64_ADD, true, F64_MAX,
		    UINT64_C(0x77d0000000000000), {
		    { F64_MAX, W64_EXC_INX, 6 },
		    { F64_MAX, W64_EXC_INX, 6 },
		    { F64_INFINITY, OVERFLOW_FLAGS, 9 },
		    { F64_MAX, W64_EXC_INX, 6 } } },
		{ "FADD max + 2^68", W64_ADD, false, REG32(F32_MAX),
		    REG32(UINT32_C(0x21800000)), {
		    { REG32(F32_MAX), W64_EXC_INX, 6 },
		    { REG32(F32_MAX), W64_EXC_INX, 6 },
		    { REG32(F32_INFINITY), OVERFLOW_FLAGS, 9 },
		    { REG32(F32_MAX), W64_EXC_INX, 6 } } },
		{ "FMUL 0x7F000000 squared", W64_MUL, false,
		    REG32(UINT32_C(0x7f000000)), REG32(UINT32_C(0x7f000000)), {
		    { REG32(F32_INFINITY), OVERFLOW_FLAGS, 9 },
		    { REG32(F32_MAX), OVERFLOW_FLAGS, 9 },
		    { REG32(F32_INFINITY), OVERFLOW_FLAGS, 9 },
		    { REG32(F32_MAX), OVERFLOW_FLAGS, 9 } } },
		{ "DFCNVT 2^200", W64_CNVT, true,
		    UINT64_C(0x4c70000000000000), 0, {
		    { REG32(F32_INFINITY), OVERFLOW_FLAGS, 9 },
		    { REG32(F32_MAX), OVERFLOW_FLAGS, 9 },
		    { REG32(F32_INFINITY), OVERFLOW_FLAGS, 9 },
		    { REG32(F32_MAX), OVERFLOW_FLAGS, 9 } } },
	};
	char what[128];

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		for (uint32_t r = 0; r < 4; r++) {
			const w64_expect_t *expected = &cases[i].expected[r];
			bool overflow = (expected->exceptions &
			    W64_EXC_OVF) != 0;

			for (uint32_t enabled = 0; enabled < 2; enabled++) {
				w64_lane_t lane = w64_lane(cases[i].op,
				    cases[i].is_double, cases[i].a, cases[i].b,
				    sr0_of(false, r), enabled != 0 ?
				    W64_EXC_OVF : 0);
				const w64_outcome_t *out = &lane.outcome;
				bool trapped = overflow && enabled != 0;

				(void)snprintf(what, sizeof(what), "%s, %s, "
				    "OVF %s", cases[i].what, rounding_names[r],
				    enabled != 0 ? "enabled" : "disabled");
				if (!expect_w64(context, what, *out, *expected))
					continue;
				TEST_CHECK(context, ((lane.readings &
				    W64_READ_TRAP_RESULTS) != 0) == trapped &&
				    !out->source_fpex &&
				    out->result_fpex == trapped,
				    "%s: readings 0x%x source FPEX %d result "
				    "FPEX %d", what, lane.readings,
				    out->source_fpex, out->result_fpex);
			}
		}
	}
}

/*
 * Each enabled exception from one operation, run with SR2 holding that
 * enable alone and with SR2 clear: the delivered outcome is the same, and
 * FPEX rises in the first run only, on the source side for NaN, INV and
 * DVZ and on the result side for OVF, INX and IOVF [WTL3164 pp. 64, 67,
 * 73-75]. Single precision, IEEE mode, round to nearest.
 */
static void
test_w64_exceptions(test_context_t *context)
{
	static const struct {
		const char	*what;
		w64_operation_t	op;
		uint32_t	a, b;
		uint8_t		enable;
		w64_expect_t	expected;
		uint32_t	off_readings, on_readings;
	} cases[] = {
		{ "FADD 0x7FC00000 + 1.0", W64_ADD, UINT32_C(0x7fc00000),
		    F32_ONE, W64_EXC_NAN, { REG32(F32_NAN), W64_EXC_NAN, 15 },
		    W64_READ_EXCEPTIONS, W64_READ_EXCEPTIONS },
		{ "FADD +inf + -inf", W64_ADD, F32_INFINITY,
		    UINT32_C(0xff800000), W64_EXC_INV,
		    { REG32(F32_NAN), W64_EXC_INV, 14 }, 0, 0 },
		{ "FDIV 1.0 / +0", W64_DIV, F32_ONE, F32_PLUS_ZERO,
		    W64_EXC_DVZ, { REG32(F32_INFINITY), W64_EXC_DVZ, 13 }, 0,
		    0 },
		{ "FMUL 0x7F000000 squared", W64_MUL, UINT32_C(0x7f000000),
		    UINT32_C(0x7f000000), W64_EXC_OVF,
		    { REG32(F32_INFINITY), W64_EXC_OVF | W64_EXC_INX, 9 }, 0,
		    W64_READ_TRAP_RESULTS },
		{ "FADD 1.0 + 2^-30", W64_ADD, F32_ONE, UINT32_C(0x30800000),
		    W64_EXC_INX, { REG32(F32_ONE), W64_EXC_INX, 6 }, 0,
		    W64_READ_INX_ENABLE },
		{ "FIX 2^32", W64_FIX, UINT32_C(0x4f800000), 0, W64_EXC_IOVF,
		    { REG_INT(INT32_MAX), W64_EXC_IOVF, 8 },
		    W64_READ_STATUS_CLASSES | W64_READ_CONVERSIONS,
		    W64_READ_STATUS_CLASSES | W64_READ_CONVERSIONS },
	};
	char what[96];

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		bool source = (cases[i].enable & W64_EXC_SOURCE) != 0;
		w64_lane_t off = w64_lane(cases[i].op, false, REG32(cases[i].a),
		    REG32(cases[i].b), sr0_of(false, 0), 0);
		w64_lane_t on = w64_lane(cases[i].op, false, REG32(cases[i].a),
		    REG32(cases[i].b), sr0_of(false, 0), cases[i].enable);

		(void)snprintf(what, sizeof(what), "%s, SR2 clear",
		    cases[i].what);
		if (expect_w64(context, what, off.outcome, cases[i].expected))
			expect_w64_fpex(context, what, off,
			    (w64_fpex_expect_t){ false, false,
			    cases[i].off_readings });
		(void)snprintf(what, sizeof(what), "%s, its enable alone",
		    cases[i].what);
		if (expect_w64(context, what, on.outcome, cases[i].expected))
			expect_w64_fpex(context, what, on,
			    (w64_fpex_expect_t){ source, !source,
			    cases[i].on_readings });
	}
}

/*
 * The operand rules and the controls [WTL3164 pp. 67, 71, 73, 159, 161]:
 * a denormal operand reads as zero with its sign under either setting of
 * DNRM CONTROL (wtl3164-denormal-operand), and DNRM CONTROL 1 raises DNRM,
 * code 12 and FPEX for it (wtl3164-dnrm-fpex); a NaN operand gives the
 * default NaN and NaN, and a conversion to integer of a NaN its clamp
 * (wtl3164-exceptions, wtl3164-conversions); a tiny result is zero in
 * FAST mode whatever UNF CONTROL holds, raising FPEX only where INX is
 * enabled.
 */
static void
test_w64_controls(test_context_t *context)
{
	static const struct {
		const char		*what;
		w64_operation_t		op;
		bool			is_double;
		uint64_t		a, b;
		bool			fast;
		uint8_t			sr2;
		w64_expect_t		expected;
		w64_fpex_expect_t	fpex;
	} cases[] = {
		{ "FADD 0x00000001 + 1.0", W64_ADD, false, REG32(1),
		    REG32(F32_ONE), false, 0, { REG32(F32_ONE), 0, 4 },
		    { false, false, W64_READ_DENORMAL_OPERAND } },
		{ "FADD 0x00000001 + 1.0, DNRM CONTROL 1", W64_ADD, false,
		    REG32(1), REG32(F32_ONE), false, DNRM_CONTROL,
		    { REG32(F32_ONE), W64_EXC_DNRM, 12 },
		    { true, false, W64_READ_DENORMAL_OPERAND |
		    W64_READ_DNRM_FPEX } },
		{ "FMUL 0x80000003 x 1.0", W64_MUL, false,
		    REG32(UINT32_C(0x80000003)), REG32(F32_ONE), false, 0,
		    { REG32(F32_MINUS_ZERO), 0, 1 },
		    { false, false, W64_READ_DENORMAL_OPERAND } },
		{ "FAST DFMUL 0x8000000000000001 x 1.0", W64_MUL, true,
		    UINT64_C(0x8000000000000001), F64_ONE, true, 0,
		    { UINT64_C(0x8000000000000000), 0, 1 },
		    { false, false, W64_READ_DENORMAL_OPERAND } },
		{ "FDIV 0x00000001 / +0, DNRM CONTROL 1", W64_DIV, false,
		    REG32(1), 0, false, DNRM_CONTROL,
		    { REG32(F32_NAN), W64_EXC_INV | W64_EXC_DNRM, 14 },
		    { true, false, W64_READ_DENORMAL_OPERAND |
		    W64_READ_DNRM_FPEX } },
		{ "FDIV 1.0 / 0x00000001", W64_DIV, false, REG32(F32_ONE),
		    REG32(1), false, 0,
		    { REG32(F32_INFINITY), W64_EXC_DVZ, 13 },
		    { false, false, W64_READ_DENORMAL_OPERAND } },
		{ "FADD 0x7FC00000 + 0x00000001, DNRM CONTROL 1", W64_ADD,
		    false, REG32(UINT32_C(0x7fc00000)), REG32(1), false,
		    DNRM_CONTROL,
		    { REG32(F32_NAN), W64_EXC_NAN | W64_EXC_DNRM, 15 },
		    { true, false, W64_READ_EXCEPTIONS |
		    W64_READ_DENORMAL_OPERAND | W64_READ_DNRM_FPEX } },
		{ "FADD signalling 0x7FA00000 + 1.0", W64_ADD, false,
		    REG32(UINT32_C(0x7fa00000)), REG32(F32_ONE), false, 0,
		    { REG32(F32_NAN), W64_EXC_NAN, 15 },
		    { false, false, W64_READ_EXCEPTIONS } },
		{ "FIX 0x7FC00000", W64_FIX, false,
		    REG32(UINT32_C(0x7fc00000)), 0, false, 0,
		    { REG_INT(INT32_MAX), W64_EXC_NAN, 15 },
		    { false, false, W64_READ_EXCEPTIONS |
		    W64_READ_CONVERSIONS | W64_READ_STATUS_CLASSES } },
		{ "FIX 0xFFA00000", W64_FIX, false,
		    REG32(UINT32_C(0xffa00000)), 0, false, 0,
		    { REG_INT(INT32_MAX), W64_EXC_NAN, 15 },
		    { false, false, W64_READ_EXCEPTIONS |
		    W64_READ_CONVERSIONS | W64_READ_STATUS_CLASSES } },
		{ "FIX 0x00000001, DNRM CONTROL 1", W64_FIX, false, REG32(1), 0,
		    false, DNRM_CONTROL, { 0, W64_EXC_DNRM, 12 },
		    { true, false, W64_READ_DENORMAL_OPERAND |
		    W64_READ_DNRM_FPEX | W64_READ_STATUS_CLASSES } },
		{ "FAST FMUL 0x00000001 x +inf", W64_MUL, false, REG32(1),
		    REG32(F32_INFINITY), true, 0,
		    { REG32(F32_NAN), W64_EXC_INV, 14 },
		    { false, false, W64_READ_DENORMAL_OPERAND } },
		{ "FAST FMUL -2^-126 x 2^-3", W64_MUL, false,
		    REG32(UINT32_C(0x80800000)), REG32(UINT32_C(0x3e000000)),
		    true, 0,
		    { REG32(F32_MINUS_ZERO), W64_EXC_UNF | W64_EXC_INX, 1 },
		    { false, false, W64_READ_UNDERFLOW |
		    W64_READ_STATUS_CLASSES } },
		{ "FAST FMUL -2^-126 x 2^-3, UNF CONTROL 1", W64_MUL, false,
		    REG32(UINT32_C(0x80800000)), REG32(UINT32_C(0x3e000000)),
		    true, UNF_CONTROL,
		    { REG32(F32_MINUS_ZERO), W64_EXC_UNF | W64_EXC_INX, 1 },
		    { false, false, W64_READ_UNDERFLOW |
		    W64_READ_STATUS_CLASSES } },
		{ "FAST FMUL -2^-126 x 2^-3, INX enabled", W64_MUL, false,
		    REG32(UINT32_C(0x80800000)), REG32(UINT32_C(0x3e000000)),
		    true, W64_EXC_INX,
		    { REG32(F32_MINUS_ZERO), W64_EXC_UNF | W64_EXC_INX, 1 },
		    { false, true, W64_READ_UNDERFLOW |
		    W64_READ_STATUS_CLASSES | W64_READ_INX_ENABLE } },
		{ "FMUL -2^-126 x 2^-3", W64_MUL, false,
		    REG32(UINT32_C(0x80800000)), REG32(UINT32_C(0x3e000000)),
		    false, 0, { REG32(UINT32_C(0xff000000)), W64_EXC_UNF, 10 },
		    { false, true, W64_READ_UNROUNDED } },
		{ "FMUL -2^-126 x 2^-3, UNF CONTROL 1", W64_MUL, false,
		    REG32(UINT32_C(0x80800000)), REG32(UINT32_C(0x3e000000)),
		    false, UNF_CONTROL,
		    { REG32(UINT32_C(0x80100000)), W64_EXC_UNF, 5 },
		    { false, true, W64_READ_UNF_CONTROL } },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		w64_lane_t lane = w64_lane(cases[i].op, cases[i].is_double,
		    cases[i].a, cases[i].b, sr0_of(cases[i].fast, 0),
		    cases[i].sr2);

		if (expect_w64(context, cases[i].what, lane.outcome,
		    cases[i].expected))
			expect_w64_fpex(context, cases[i].what, lane,
			    cases[i].fpex);
	}
}

/*
 * A status code for one result of each class [WTL3164 p. 64]; the codes
 * the exceptions decide come first, and a denormal result is a finite
 * value (wtl3164-status-classes).
 */
static void
test_w64_status_codes(test_context_t *context)
{
	static const struct {
		const char	*what;
		w64_operation_t	op;
		uint64_t	a, b;
		uint8_t		sr2;
		uint8_t		code;
	} cases[] = {
		{ "1 - 1", W64_SUB, REG32(F32_ONE), REG32(F32_ONE), 0, 0 },
		{ "-0 + -0", W64_ADD, REG32(F32_MINUS_ZERO),
		    REG32(F32_MINUS_ZERO), 0, 1 },
		{ "inf + 1", W64_ADD, REG32(F32_INFINITY), REG32(F32_ONE), 0,
		    2 },
		{ "-inf x 1", W64_MUL, REG32(UINT32_C(0xff800000)),
		    REG32(F32_ONE), 0, 3 },
		{ "1 + 1", W64_ADD, REG32(F32_ONE), REG32(F32_ONE), 0, 4 },
		{ "-1 - 1", W64_SUB, REG32(F32_MINUS_ONE), REG32(F32_ONE), 0,
		    5 },
		{ "1 / 3", W64_DIV, REG32(F32_ONE), REG32(UINT32_C(0x40400000)),
		    0, 6 },
		{ "-1 / 3", W64_DIV, REG32(F32_MINUS_ONE),
		    REG32(UINT32_C(0x40400000)), 0, 7 },
		{ "FIX 2^31", W64_FIX, REG32(UINT32_C(0x4f000000)), 0, 0, 8 },
		{ "max x 2", W64_MUL, REG32(F32_MAX), REG32(F32_TWO), 0, 9 },
		{ "2^-126 x 2^-3", W64_MUL, REG32(F32_MIN_NORMAL),
		    REG32(UINT32_C(0x3e000000)), 0, 10 },
		{ "2^-126 / 3", W64_DIV, REG32(F32_MIN_NORMAL),
		    REG32(UINT32_C(0x40400000)), 0, 11 },
		{ "2^-126 x 2^-3, UNF CONTROL 1", W64_MUL,
		    REG32(F32_MIN_NORMAL), REG32(UINT32_C(0x3e000000)),
		    UNF_CONTROL, 4 },
		{ "2^-126 / 3, UNF CONTROL 1", W64_DIV, REG32(F32_MIN_NORMAL),
		    REG32(UINT32_C(0x40400000)), UNF_CONTROL, 6 },
		{ "denormal x 1, DNRM CONTROL 1", W64_MUL, REG32(5),
		    REG32(F32_ONE), DNRM_CONTROL, 12 },
		{ "denormal x 1", W64_MUL, REG32(5), REG32(F32_ONE), 0, 0 },
		{ "1 / 0", W64_DIV, REG32(F32_ONE), 0, 0, 13 },
		{ "0 / 0", W64_DIV, 0, 0, 0, 14 },
		{ "NaN x 1", W64_MUL, REG32(UINT32_C(0x7fc00000)),
		    REG32(F32_ONE), 0, 15 },
		{ "DFADD 1 + 1", W64_ADD, F64_ONE, F64_ONE, 0, 4 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		bool is_double = cases[i].a == F64_ONE;
		w64_outcome_t out = w64(cases[i].op, is_double, cases[i].a,
		    cases[i].b, sr0_of(false, 0), cases[i].sr2);

		TEST_CHECK(context, out.code == cases[i].code, "%s: code %u, "
		    "expected %u", cases[i].what, out.code, cases[i].code);
	}
}

/* One compare lane under a condition. */
static w64_lane_t
w64_compare(bool is_double, uint64_t a, uint64_t b,
    w64_condition_t condition, uint8_t sr0, uint8_t sr2)
{
	w64_request_t request = { .op = W64_CMP, .double_precision = is_double,
	    .a = a, .b = b, .sr0 = sr0, .sr2 = sr2, .condition = condition };

	return (w64_run(&request));
}

/* Whether a compare's code satisfies a condition [WTL3164 p. 114]. */
static bool
condition_holds(uint8_t code, w64_condition_t condition)
{
	switch (condition) {
	case W64_COND_EQUAL:
		return (code == W64_CODE_EQUAL);
	case W64_COND_GREATER:
		return (code == W64_CODE_GREATER);
	case W64_COND_LESS:
		return (code == W64_CODE_LESS);
	case W64_COND_UNORDERED:
		break;
	}
	return (code == W64_CODE_UNORDERED);
}

/*
 * FCMP and DFCMP compare the first operand with the second and drive
 * code 0 for equal, 4 for greater, 5 for less and 15 for unordered
 * [WTL3164 p. 64], and the condition AAIN and ABIN choose holds or not
 * [p. 114]. A denormal reads as zero and raises no DNRM even under DNRM
 * CONTROL 1; a NaN operand raises NaN under the ordered conditions and
 * nothing under the unordered one [pp. 114-115] (wtl3164-compare).
 */
static void
test_w64_compare(test_context_t *context)
{
	static const struct {
		const char	*what;
		bool		is_double;
		uint64_t	a, b;
		uint8_t		code;
		bool		denormal;	/* an operand is denormal */
	} cases[] = {
		{ "1 vs 1", false, REG32(F32_ONE), REG32(F32_ONE), 0, false },
		{ "2 vs 1", false, REG32(F32_TWO), REG32(F32_ONE), 4, false },
		{ "1 vs 2", false, REG32(F32_ONE), REG32(F32_TWO), 5, false },
		{ "+0 vs -0", false, 0, REG32(F32_MINUS_ZERO), 0, false },
		{ "NaN vs 1", false, REG32(UINT32_C(0x7fa00000)),
		    REG32(F32_ONE), 15, false },
		{ "denormal vs 0", false, REG32(1), 0, 0, true },
		{ "-denormal vs denormal", false, REG32(UINT32_C(0x80000005)),
		    REG32(7), 0, true },
		{ "denormal vs 2^-126", false, REG32(1), REG32(F32_MIN_NORMAL),
		    5, true },
		{ "-inf vs max", false, REG32(UINT32_C(0xff800000)),
		    REG32(F32_MAX), 5, false },
		{ "inf vs inf", false, REG32(F32_INFINITY), REG32(F32_INFINITY),
		    0, false },
		{ "D: 1 vs 2", true, F64_ONE, UINT64_C(0x4000000000000000), 5,
		    false },
		{ "D: NaN vs NaN", true, F64_NAN, F64_NAN, 15, false },
	};
	static const uint8_t controls[] = {
		0, DNRM_CONTROL | W64_EXC_NAN,
	};
	char what[96];

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		for (uint32_t c = 0; c < 4; c++) {
			w64_condition_t condition = (w64_condition_t)c;
			bool unordered = cases[i].code == W64_CODE_UNORDERED;
			bool nan = unordered && condition != W64_COND_UNORDERED;
			bool ordering = condition == W64_COND_GREATER ||
			    condition == W64_COND_LESS;
			/*
			 * A NaN operand rests on wtl3164-exceptions, and under
			 * greater or less on wtl3164-compare too; a denormal
			 * on wtl3164-compare.
			 */
			uint32_t readings = (unordered ? W64_READ_EXCEPTIONS :
			    0) | ((unordered && ordering) || cases[i].denormal ?
			    W64_READ_COMPARE : 0);

			for (size_t k = 0; k < CM2_NITEMS(controls); k++) {
				w64_lane_t lane = w64_compare(
				    cases[i].is_double, cases[i].a, cases[i].b,
				    condition, sr0_of(false, 0), controls[k]);
				const w64_outcome_t *out = &lane.outcome;

				(void)snprintf(what, sizeof(what), "%s, "
				    "condition %u, SR2 0x%02x", cases[i].what,
				    c, controls[k]);
				if (!expect_w64(context, what, *out,
				    (w64_expect_t){ 0, nan ? W64_EXC_NAN : 0,
				    cases[i].code }))
					continue;
				TEST_CHECK(context, out->condition ==
				    condition_holds(cases[i].code, condition),
				    "%s: condition %d", what, out->condition);
				expect_w64_fpex(context, what, lane,
				    (w64_fpex_expect_t){ nan && controls[k] !=
				    0, false, readings });
			}
		}
	}
}

/*
 * The edge of the 32-bit range: the operand is rounded first and the
 * rounded value judged [WTL3164 p. 161], so a fraction beyond the largest
 * integer of either sign converts with INX when rounding brings it back
 * in range and clamps with IOVF when rounding carries it out
 * (wtl3164-conversions).
 */
static void
test_w64_conversion_edges(test_context_t *context)
{
	static const struct {
		const char	*what;
		w64_operation_t	 op;
		bool		 is_double;
		uint32_t	 rounding;
		uint64_t	 a;
		int32_t		 integer;
		uint8_t		 exceptions;
		uint8_t		 code;
	} cases[] = {
		{ "DFIX 2^31 - 0.5", W64_FIX, true, W64_ROUND_NEAREST,
		    UINT64_C(0x41dfffffffe00000), INT32_MAX, W64_EXC_INX, 6 },
		{ "DFIX 2^31 - 0.25", W64_FIX, true, W64_ROUND_UP,
		    UINT64_C(0x41dffffffff00000), INT32_MAX, W64_EXC_INX, 6 },
		{ "DFIX -2^31 - 0.5", W64_FIX, true, W64_ROUND_DOWN,
		    UINT64_C(0xc1e0000000100000), INT32_MIN, W64_EXC_INX, 7 },
		{ "DFIX 2^31", W64_FIX, true, W64_ROUND_ZERO,
		    UINT64_C(0x41e0000000000000), INT32_MAX, W64_EXC_IOVF, 8 },
		{ "DFIXR 2^31 - 0.5 to nearest even", W64_FIXR, true,
		    W64_ROUND_NEAREST, UINT64_C(0x41dfffffffe00000), INT32_MAX,
		    W64_EXC_IOVF, 8 },
		{ "DFIXR 2^31 - 0.75 to nearest", W64_FIXR, true,
		    W64_ROUND_NEAREST, UINT64_C(0x41dfffffffd00000), INT32_MAX,
		    W64_EXC_INX, 6 },
		{ "DFIXR 2^31 - 0.75 up", W64_FIXR, true, W64_ROUND_UP,
		    UINT64_C(0x41dfffffffd00000), INT32_MAX, W64_EXC_IOVF, 8 },
		{ "DFIXR 2^31 - 0.75 down", W64_FIXR, true, W64_ROUND_DOWN,
		    UINT64_C(0x41dfffffffd00000), INT32_MAX, W64_EXC_INX, 6 },
		{ "DFIXR -2^31 - 0.5 to nearest even", W64_FIXR, true,
		    W64_ROUND_NEAREST, UINT64_C(0xc1e0000000100000), INT32_MIN,
		    W64_EXC_INX, 7 },
		{ "DFIXR -2^31 - 0.5 up", W64_FIXR, true, W64_ROUND_UP,
		    UINT64_C(0xc1e0000000100000), INT32_MIN, W64_EXC_INX, 7 },
		{ "DFIXR -2^31 - 0.5 toward zero", W64_FIXR, true,
		    W64_ROUND_ZERO, UINT64_C(0xc1e0000000100000), INT32_MIN,
		    W64_EXC_INX, 7 },
		{ "DFIXR -2^31 - 0.5 down", W64_FIXR, true, W64_ROUND_DOWN,
		    UINT64_C(0xc1e0000000100000), INT32_MIN, W64_EXC_IOVF, 8 },
		{ "DFIXR -2^31 - 0.25 to nearest", W64_FIXR, true,
		    W64_ROUND_NEAREST, UINT64_C(0xc1e0000000080000), INT32_MIN,
		    W64_EXC_INX, 7 },
		{ "FIX 2^31 - 128", W64_FIX, false, W64_ROUND_NEAREST,
		    REG32(UINT32_C(0x4effffff)), 2147483520, 0, 4 },
		{ "FIX 2^31", W64_FIX, false, W64_ROUND_NEAREST,
		    REG32(UINT32_C(0x4f000000)), INT32_MAX, W64_EXC_IOVF, 8 },
		{ "FIX -2^31", W64_FIX, false, W64_ROUND_NEAREST,
		    REG32(UINT32_C(0xcf000000)), INT32_MIN, 0, 5 },
		{ "FIX -2^31 - 256", W64_FIX, false, W64_ROUND_NEAREST,
		    REG32(UINT32_C(0xcf000001)), INT32_MIN, W64_EXC_IOVF, 8 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		w64_outcome_t out = w64(cases[i].op, cases[i].is_double,
		    cases[i].a, 0, sr0_of(false, cases[i].rounding), 0);

		expect_w64(context, cases[i].what, out,
		    (w64_expect_t){ REG_INT(cases[i].integer),
		    cases[i].exceptions, cases[i].code });
	}
}

/*
 * Conversions: FIX rounds toward zero and FIXR by the node's mode
 * [WTL3164 pp. 130, 132], the rounded value judged against the 32-bit
 * range; an out-of-range result clamps by the operand's sign with IOVF
 * and code 8 (wtl3164-conversions, noted for the clamp alone), while a
 * NaN of either sign gives 0x7FFFFFFF with NaN alone and code 15
 * [pp. 64, 132];
 * the integer sits in bits 52:21 [p. 42]; FLOAT truncates the integer
 * toward zero in any mode and DFLOAT is exact [pp. 130, 133]; FDCNVT
 * widens and DFCNVT narrows [pp. 130-131].
 */
static void
test_w64_conversions(test_context_t *context)
{
	w64_outcome_t out;
	w64_lane_t lane;

	lane = w64_lane(W64_FIX, false, REG32(UINT32_C(0xbfc00000)), 0,
	    sr0_of(false, W64_ROUND_DOWN), 0);
	expect_w64(context, "FIX -1.5", lane.outcome,
	    (w64_expect_t){ REG_INT(-1), W64_EXC_INX, 7 });
	TEST_CHECK(context, (lane.readings & W64_READ_CONVERSIONS) == 0,
	    "FIX -1.5: noted the clamp's reading");
	out = w64(W64_FIXR, false, REG32(UINT32_C(0xbfc00000)), 0,
	    sr0_of(false, W64_ROUND_DOWN), 0);
	expect_w64(context, "FIXR -1.5 toward -inf", out,
	    (w64_expect_t){ REG_INT(-2), W64_EXC_INX, 7 });
	out = w64(W64_FIXR, true, UINT64_C(0x4004000000000000), 0,
	    sr0_of(false, W64_ROUND_NEAREST), 0);
	expect_w64(context, "DFIXR 2.5 to nearest", out,
	    (w64_expect_t){ REG_INT(2), W64_EXC_INX, 6 });
	lane = w64_lane(W64_FIX, true, UINT64_C(0x4000000000000000), 0,
	    sr0_of(false, 0), 0);
	expect_w64(context, "DFIX 2", lane.outcome,
	    (w64_expect_t){ REG_INT(2), 0, 4 });
	TEST_CHECK(context, lane.readings == W64_READ_STATUS_CLASSES,
	    "DFIX 2 noted 0x%x", lane.readings);
	expect_w64(context, "DFIX -2^31", w64(W64_FIX, true,
	    UINT64_C(0xc1e0000000000000), 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ REG_INT(INT32_MIN), 0, 5 });
	lane = w64_lane(W64_FIX, true, UINT64_C(0xc1e0000000200000), 0,
	    sr0_of(false, 0), 0);
	expect_w64(context, "DFIX -2^31 - 1", lane.outcome,
	    (w64_expect_t){ REG_INT(INT32_MIN), W64_EXC_IOVF, 8 });
	TEST_CHECK(context, (lane.readings & W64_READ_CONVERSIONS) != 0,
	    "DFIX -2^31 - 1: the clamp was not noted");
	expect_w64(context, "FIX -inf", w64(W64_FIX, false,
	    REG32(UINT32_C(0xff800000)), 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ REG_INT(INT32_MIN), W64_EXC_IOVF, 8 });
	test_w64_conversion_edges(context);

	expect_w64(context, "FLOAT -3", w64(W64_FLOAT, false, REG_INT(-3), 0,
	    sr0_of(false, 0), 0),
	    (w64_expect_t){ REG32(UINT32_C(0xc0400000)), 0, 5 });
	expect_w64(context, "FLOAT 2^24 + 1 toward zero", w64(W64_FLOAT, false,
	    REG_INT(0x1000001), 0, sr0_of(false, W64_ROUND_ZERO), 0),
	    (w64_expect_t){ REG32(UINT32_C(0x4b800000)), W64_EXC_INX, 6 });
	expect_w64(context, "FLOAT 2^24 + 3 to nearest, truncated",
	    w64(W64_FLOAT, false, REG_INT(0x1000003), 0,
	    sr0_of(false, W64_ROUND_NEAREST), 0),
	    (w64_expect_t){ REG32(UINT32_C(0x4b800001)), W64_EXC_INX, 6 });
	expect_w64(context, "DFLOAT INT32_MIN", w64(W64_FLOAT, true,
	    REG_INT(INT32_MIN), 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ UINT64_C(0xc1e0000000000000), 0, 5 });

	expect_w64(context, "FDCNVT 1.5", w64(W64_CNVT, false,
	    REG32(UINT32_C(0x3fc00000)), 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ UINT64_C(0x3ff8000000000000), 0, 4 });
	expect_w64(context, "DFCNVT 1/3", w64(W64_CNVT, true,
	    UINT64_C(0x3fd5555555555555), 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ REG32(UINT32_C(0x3eaaaaab)), W64_EXC_INX, 6 });
	expect_w64(context, "FDCNVT NaN", w64(W64_CNVT, false,
	    REG32(UINT32_C(0x7fc00000)), 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ F64_NAN, W64_EXC_NAN, 15 });
}

/*
 * FFDMUL multiplies two singles and FDDMUL a single by a double into a
 * double [WTL3164 pp. 120-121], exactly where the product fits: the
 * square of the largest single is exact in double precision. A denormal
 * single reads as zero.
 */
static void
test_w64_mixed_products(test_context_t *context)
{
	expect_w64(context, "FFDMUL 1.5 x 1.5", w64(W64_MUL_SS, false,
	    REG32(UINT32_C(0x3fc00000)), REG32(UINT32_C(0x3fc00000)),
	    sr0_of(false, 0), 0),
	    (w64_expect_t){ UINT64_C(0x4002000000000000), 0, 4 });
	expect_w64(context, "FFDMUL max x max", w64(W64_MUL_SS, false,
	    REG32(F32_MAX), REG32(F32_MAX), sr0_of(false, 0), 0),
	    (w64_expect_t){ UINT64_C(0x4fefffffc0000020), 0, 4 });
	expect_w64(context, "FFDMUL 0x00000001 x 1.0", w64(W64_MUL_SS, false,
	    REG32(1), REG32(F32_ONE), sr0_of(false, 0), 0),
	    (w64_expect_t){ 0, 0, 0 });
	expect_w64(context, "FDDMUL 2.0 x 1.5", w64(W64_MUL_SD, true,
	    REG32(F32_TWO), UINT64_C(0x3ff8000000000000), sr0_of(false, 0), 0),
	    (w64_expect_t){ UINT64_C(0x4008000000000000), 0, 4 });
	expect_w64(context, "FDDMUL 3.0 x (1 + 2^-52)", w64(W64_MUL_SD, true,
	    REG32(UINT32_C(0x40400000)), UINT64_C(0x3ff0000000000001),
	    sr0_of(false, W64_ROUND_ZERO), 0),
	    (w64_expect_t){ UINT64_C(0x4008000000000001), W64_EXC_INX, 6 });
}

/*
 * FPASS and DFPASS copy their operand and FABS and DFABS clear its sign
 * bit, a NaN passing unchanged but for FABS's sign [WTL3164 p. 159], a
 * single with the low half of its register zero [p. 137]; a NaN operand
 * raises NaN, a denormal reads as zero and raises DNRM under DNRM
 * CONTROL 1, and the code is NaN's 15, DNRM's 12 or the delivered
 * value's class [pp. 64, 137-138]. An arithmetic NaN is the default NaN
 * [p. 159].
 */
static void
test_w64_passes(test_context_t *context)
{
	w64_lane_t lane;

	expect_w64(context, "DFSQRT -1", w64(W64_SQRT, true,
	    UINT64_C(0xbff0000000000000), 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ F64_NAN, W64_EXC_INV, 14 });

	lane = w64_lane(W64_ABS, false, REG32(UINT32_C(0xffc00001)), 0,
	    sr0_of(false, 0), 0xff);
	if (expect_w64(context, "FABS -NaN", lane.outcome,
	    (w64_expect_t){ REG32(UINT32_C(0x7fc00001)), W64_EXC_NAN, 15 }))
		expect_w64_fpex(context, "FABS -NaN", lane,
		    (w64_fpex_expect_t){ true, false, W64_READ_EXCEPTIONS });
	expect_w64(context, "FPASS sNaN", w64(W64_PASS, false,
	    REG32(UINT32_C(0x7f800001)), 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ REG32(UINT32_C(0x7f800001)), W64_EXC_NAN, 15 });
	expect_w64(context, "FPASS 1.0 with a low half", w64(W64_PASS, false,
	    REG32(F32_ONE) | 0x1234, 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ REG32(F32_ONE), 0, 4 });
	expect_w64(context, "FABS -1.0", w64(W64_ABS, false,
	    REG32(F32_MINUS_ONE), 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ REG32(F32_ONE), 0, 4 });
	expect_w64(context, "DFPASS -inf", w64(W64_PASS, true,
	    UINT64_C(0xfff0000000000000), 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ UINT64_C(0xfff0000000000000), 0, 3 });
	lane = w64_lane(W64_ABS, true, UINT64_C(0x8000000000000007), 0,
	    sr0_of(true, 0), DNRM_CONTROL);
	if (expect_w64(context, "DFABS -denormal", lane.outcome,
	    (w64_expect_t){ 0, W64_EXC_DNRM, 12 }))
		expect_w64_fpex(context, "DFABS -denormal", lane,
		    (w64_fpex_expect_t){ true, false,
		    W64_READ_DENORMAL_OPERAND | W64_READ_DNRM_FPEX });
	expect_w64(context, "FPASS -denormal, DNRM CONTROL 0", w64(W64_PASS,
	    false, REG32(UINT32_C(0x80000001)), 0, sr0_of(false, 0), 0),
	    (w64_expect_t){ REG32(UINT32_C(0x80000000)), 0, 1 });
}

/*
 * The logical functions on all 64 bits [WTL3164 pp. 126-130, 136, 155]:
 * no exception, no FPEX and, by the model, no status code
 * (wtl3164-logical). Minimum and maximum order sign-magnitude values,
 * -0 below +0; the shifts move one place, SLL and SLR shifting a 0 in,
 * SCL rotating and SAR keeping bit 63 [p. 130].
 */
static void
test_w64_logical(test_context_t *context)
{
	static const struct {
		const char	*what;
		w64_operation_t	op;
		uint64_t	a, b, value;
	} cases[] = {
		{ "AND", W64_AND, UINT64_C(0xff00ff00ff00ff00),
		    UINT64_C(0x0ff00ff00ff00ff0),
		    UINT64_C(0x0f000f000f000f00) },
		{ "OR", W64_OR, UINT64_C(0xff00ff00ff00ff00),
		    UINT64_C(0x0ff00ff00ff00ff0),
		    UINT64_C(0xfff0fff0fff0fff0) },
		{ "XOR", W64_XOR, UINT64_C(0xff00ff00ff00ff00),
		    UINT64_C(0x0ff00ff00ff00ff0),
		    UINT64_C(0xf0f0f0f0f0f0f0f0) },
		{ "MOV", W64_MOV, UINT64_C(0x123456789abcdef0), 0,
		    UINT64_C(0x123456789abcdef0) },
		{ "CLR", W64_CLR, UINT64_C(0x123456789abcdef0), 0, 0 },
		{ "NEG 1.0", W64_NEG, REG32(F32_ONE), 0, REG32(F32_MINUS_ONE) },
		{ "NEG NaN", W64_NEG, UINT64_C(0x7ff0000000000001), 0,
		    UINT64_C(0xfff0000000000001) },
		{ "NOT 0", W64_NOT, 0, 0, UINT64_MAX },
		{ "MIN 1 -1", W64_MIN, F64_ONE, UINT64_C(0xbff0000000000000),
		    UINT64_C(0xbff0000000000000) },
		{ "MAX 1 -1", W64_MAX, F64_ONE, UINT64_C(0xbff0000000000000),
		    F64_ONE },
		{ "MIN +0 -0", W64_MIN, 0, REGISTER_SIGN_BIT,
		    REGISTER_SIGN_BIT },
		{ "MAX -0 +0", W64_MAX, REGISTER_SIGN_BIT, 0, 0 },
		{ "MIN -1 -2", W64_MIN, UINT64_C(0xbff0000000000000),
		    UINT64_C(0xc000000000000000),
		    UINT64_C(0xc000000000000000) },
		{ "MAX -1 -2", W64_MAX, UINT64_C(0xbff0000000000000),
		    UINT64_C(0xc000000000000000),
		    UINT64_C(0xbff0000000000000) },
		{ "SLL", W64_SLL, UINT64_C(0x8000000000000001), 0, 2 },
		{ "SCL", W64_SCL, UINT64_C(0x8000000000000001), 0, 3 },
		{ "SLR", W64_SLR, UINT64_C(0x8000000000000001), 0,
		    UINT64_C(0x4000000000000000) },
		{ "SAR", W64_SAR, UINT64_C(0x8000000000000001), 0,
		    UINT64_C(0xc000000000000000) },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		w64_lane_t lane = w64_lane(cases[i].op, true, cases[i].a,
		    cases[i].b, sr0_of(false, 0), 0xff);
		const w64_outcome_t *out = &lane.outcome;

		if (expect_w64(context, cases[i].what, *out,
		    (w64_expect_t){ cases[i].value, 0, 0 }))
			TEST_CHECK(context, !out->source_fpex &&
			    !out->result_fpex && !out->carry &&
			    lane.readings == 0, "%s: FPEX %d %d carry %d "
			    "readings 0x%x", cases[i].what, out->source_fpex,
			    out->result_fpex, out->carry, lane.readings);
	}
}

/* One integer lane with the carry in. */
static w64_outcome_t
w64_integer(w64_operation_t op, int32_t x, int32_t y, bool carry,
    uint8_t sr2)
{
	w64_request_t request = { .op = op, .a = REG_INT(x), .b = REG_INT(y),
	    .sr0 = sr0_of(false, 0), .sr2 = sr2, .carry = carry };
	w64_outcome_t out;

	w64_arith(&request, &out);
	return (out);
}

/*
 * The integer functions in 32-bit two's complement [WTL3164 pp. 81,
 * 123-128, 137]: with x' the complement of x, FADDI's forms x + y,
 * x' + y + 1, x + y + carry and x' + y + carry, FNEGI x' + 1, FADDIC
 * x + carry and FNEGIB x' + carry, each with the carry out of bit 31;
 * FABSI |x|; FMULIL and FMULIM the low and high words of the signed
 * product. IOVF marks a signed result outside the 32-bit range, and an
 * enabled IOVF raises FPEX; the code classes the integer
 * (wtl3164-integer-results, wtl3164-status-classes).
 */
static void
test_w64_integer(test_context_t *context)
{
	static const struct {
		const char	*what;
		w64_operation_t	op;
		int32_t		x, y;
		bool		carry_in;
		int32_t		value;
		bool		carry, iovf;
		uint8_t		code;
	} cases[] = {
		{ "1 + 2", W64_ADDI, 1, 2, true, 3, false, false, 4 },
		{ "max + 1", W64_ADDI, INT32_MAX, 1, false, INT32_MIN, false,
		    true, 8 },
		{ "-1 + 1", W64_ADDI, -1, 1, false, 0, true, false, 0 },
		{ "-1 + 0", W64_SUBRI, 1, 0, false, -1, false, false, 5 },
		{ "-1 + 3", W64_SUBRI, 1, 3, false, 2, true, false, 4 },
		{ "-min", W64_SUBRI, INT32_MIN, 0, false, INT32_MIN, false,
		    true, 8 },
		{ "1 + 2 + 0", W64_ADDI_CARRY, 1, 2, false, 3, false, false,
		    4 },
		{ "1 + 2 + 1", W64_ADDI_CARRY, 1, 2, true, 4, false, false, 4 },
		{ "1' + 3 + 0", W64_SUBRI_CARRY, 1, 3, false, 1, true, false,
		    4 },
		{ "1' + 3 + 1", W64_SUBRI_CARRY, 1, 3, true, 2, true, false,
		    4 },
		{ "-5", W64_NEGI, 5, 0, false, -5, false, false, 5 },
		{ "-0", W64_NEGI, 0, 0, false, 0, true, false, 0 },
		{ "-1 + carry", W64_ADDIC, -1, 0, true, 0, true, false, 0 },
		{ "5' + 0", W64_NEGIB, 5, 0, false, -6, false, false, 5 },
		{ "5' + 1", W64_NEGIB, 5, 0, true, -5, false, false, 5 },
		{ "|-7|", W64_ABSI, -7, 0, false, 7, false, false, 4 },
		{ "|min|", W64_ABSI, INT32_MIN, 0, false, INT32_MIN, false,
		    true, 8 },
		{ "low 2^16 x 2^16", W64_MULIL, 0x10000, 0x10000, false, 0,
		    false, true, 8 },
		{ "high 2^16 x 2^16", W64_MULIM, 0x10000, 0x10000, false, 1,
		    false, false, 4 },
		{ "low -3 x 5", W64_MULIL, -3, 5, false, -15, false, false, 5 },
		{ "high -3 x 5", W64_MULIM, -3, 5, false, -1, false, false, 5 },
	};
	char what[64];

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		for (uint32_t enabled = 0; enabled < 2; enabled++) {
			w64_outcome_t out = w64_integer(cases[i].op,
			    cases[i].x, cases[i].y, cases[i].carry_in,
			    enabled != 0 ? W64_EXC_IOVF : 0);

			(void)snprintf(what, sizeof(what), "%s, IOVF %s",
			    cases[i].what, enabled != 0 ? "enabled" :
			    "disabled");
			if (!expect_w64(context, what, out, (w64_expect_t){
			    REG_INT(cases[i].value), cases[i].iovf ?
			    W64_EXC_IOVF : 0, cases[i].code }))
				continue;
			TEST_CHECK(context, out.carry == cases[i].carry &&
			    !out.source_fpex && out.result_fpex ==
			    (cases[i].iovf && enabled != 0), "%s: carry %d "
			    "result FPEX %d", what, out.carry,
			    out.result_fpex);
		}
	}
}

/*
 * FDW and DFDW wrap a denormal [WTL3164 pp. 155, 159-160]: the fraction
 * normalized and the exponent field 1 - k for k places, as Weitek's
 * predecessor wraps 0x00000001 to 0x75000000 [WTL1164 p. 41]; another
 * operand passes. FUDE, FUDI, DFUDE and DFUDI turn an unrounded number
 * back into a denormal, rounded to nearest, FUDI and DFUDI as if a bit
 * lay below the fraction [WTL1164 p. 42] (wtl3164-wrap): the unrounded
 * 2^-129 that FMUL 2^-126 x 2^-3 delivers unwraps to the denormal
 * 0x00100000, and the DFMUL product 2^-1075 x (1 + 2^-51) to 2^-1074.
 * None raises an exception or FPEX [p. 135].
 */
static void
test_w64_wraps(test_context_t *context)
{
	static const struct {
		const char	*what;
		w64_operation_t	op;
		bool		is_double;
		uint64_t	a;
		w64_expect_t	expected;
	} cases[] = {
		{ "FDW 0x00000001", W64_WRAP, false, REG32(1),
		    { REG32(UINT32_C(0x75000000)), 0, 4 } },
		{ "FDW -0x00000003", W64_WRAP, false,
		    REG32(UINT32_C(0x80000003)),
		    { REG32(UINT32_C(0xf5c00000)), 0, 5 } },
		{ "FDW 1.0", W64_WRAP, false, REG32(F32_ONE),
		    { REG32(F32_ONE), 0, 4 } },
		{ "DFDW 0x0000000000000001", W64_WRAP, true, 1,
		    { UINT64_C(0x7cd0000000000000), 0, 4 } },
		{ "FUDE 0x75000000", W64_UNWRAP, false,
		    REG32(UINT32_C(0x75000000)), { REG32(1), 0, 4 } },
		{ "FUDI 0x75000000", W64_UNWRAP_INEXACT, false,
		    REG32(UINT32_C(0x75000000)), { REG32(1), 0, 6 } },
		{ "FUDE 0x7F000000", W64_UNWRAP, false,
		    REG32(UINT32_C(0x7f000000)),
		    { REG32(UINT32_C(0x00100000)), 0, 4 } },
		{ "DFUDE 0x7CC0000000000002", W64_UNWRAP, true,
		    UINT64_C(0x7cc0000000000002), { 1, 0, 6 } },
		{ "DFUDE 0x7CD0000000000000", W64_UNWRAP, true,
		    UINT64_C(0x7cd0000000000000), { 1, 0, 4 } },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		w64_lane_t lane = w64_lane(cases[i].op, cases[i].is_double,
		    cases[i].a, 0, sr0_of(false, W64_ROUND_ZERO), 0xff);

		/* An unwrap's unrounded operand: wtl3164-unrounded. */
		if (expect_w64(context, cases[i].what, lane.outcome,
		    cases[i].expected))
			expect_w64_fpex(context, cases[i].what, lane,
			    (w64_fpex_expect_t){ false, false,
			    cases[i].op == W64_WRAP ? 0 :
			    W64_READ_UNROUNDED });
	}
}

/*
 * The readings name only the operations their rules cover. With SR2
 * 0x02, INX enabled, FSQRT of 2.0, DFCNVT of 1 + 2^-30 to single, FLOAT
 * of 2^24 + 1 and FIX of 1.5 are inexact but record no wtl3164-inx-enable,
 * whose status maps are the add, multiply, divide and chained ones
 * [WTL3164 pp. 110, 112, 118, 122]; FIX's result is classed
 * (wtl3164-status-classes). DFLOAT of the integer 1, whose register
 * pattern reads as a denormal double, and AND and MIN of denormal
 * doubles read no denormal operand (wtl3164-denormal-operand); a
 * compare's denormal is wtl3164-compare's (test_w64_compare()).
 */
static void
test_w64_reading_scope(test_context_t *context)
{
	static const struct {
		const char	*what;
		w64_operation_t	op;
		bool		is_double;
		uint64_t	a, b;
		uint32_t	readings;
	} cases[] = {
		{ "FSQRT 2.0", W64_SQRT, false, REG32(F32_TWO), 0, 0 },
		{ "DFCNVT 1 + 2^-30", W64_CNVT, true,
		    UINT64_C(0x3ff0000004000000), 0, 0 },
		{ "FLOAT 2^24 + 1", W64_FLOAT, false, REG_INT(0x1000001), 0,
		    0 },
		{ "FIX 1.5", W64_FIX, false, REG32(UINT32_C(0x3fc00000)), 0,
		    W64_READ_STATUS_CLASSES },
		{ "DFLOAT 1", W64_FLOAT, true, REG_INT(1), 0, 0 },
		{ "AND of denormals", W64_AND, true, 1, 3, 0 },
		{ "MIN of denormals", W64_MIN, true, 1, 3, 0 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		w64_lane_t lane = w64_lane(cases[i].op, cases[i].is_double,
		    cases[i].a, cases[i].b, sr0_of(false, 0), W64_EXC_INX);

		TEST_CHECK(context, lane.readings == cases[i].readings,
		    "%s: readings 0x%x, expected 0x%x", cases[i].what,
		    lane.readings, cases[i].readings);
	}
}

/*
 * w64_exceptions() names each SoftFloat flag: inexact to INX, underflow
 * to UNF, overflow to OVF, infinite to DVZ, invalid to INV unless an
 * operand is a NaN.
 */
static void
test_w64_flag_translation(test_context_t *context)
{
	static const struct {
		uint_fast8_t	flag;
		uint8_t		exception;
	} flags[] = {
		{ softfloat_flag_inexact, W64_EXC_INX },
		{ softfloat_flag_underflow, W64_EXC_UNF },
		{ softfloat_flag_overflow, W64_EXC_OVF },
		{ softfloat_flag_infinite, W64_EXC_DVZ },
		{ softfloat_flag_invalid, W64_EXC_INV },
	};
	uint_fast8_t all = 0;

	for (size_t i = 0; i < CM2_NITEMS(flags); i++) {
		TEST_CHECK(context, w64_exceptions(flags[i].flag, false) ==
		    flags[i].exception, "flag 0x%x gave 0x%02x, expected "
		    "0x%02x", (unsigned)flags[i].flag,
		    w64_exceptions(flags[i].flag, false), flags[i].exception);
		all |= flags[i].flag;
	}
	TEST_CHECK(context, w64_exceptions(all, false) == (W64_EXC_INX |
	    W64_EXC_UNF | W64_EXC_OVF | W64_EXC_DVZ | W64_EXC_INV),
	    "every flag gave 0x%02x", w64_exceptions(all, false));
	TEST_CHECK(context, w64_exceptions(all, true) == (W64_EXC_INX |
	    W64_EXC_UNF | W64_EXC_OVF | W64_EXC_DVZ), "every flag with a NaN "
	    "operand gave 0x%02x", w64_exceptions(all, true));
	TEST_CHECK(context, w64_exceptions(0, true) == 0, "no flag gave 0x%02x",
	    w64_exceptions(0, true));
}

/*
 * Invariant I8: each wrapper sets every SoftFloat control it reads, so a
 * result does not depend on what the caller or the other wrapper left,
 * and leaves SoftFloat's thread-local state as it found it.
 */
static void
test_softfloat_state(test_context_t *context)
{
	static const uint_fast8_t modes[] = {
		softfloat_round_near_even, softfloat_round_minMag,
		softfloat_round_max, softfloat_round_odd,
	};
	w32_outcome_t w32_reference = w32(W32_FMAC, UINT32_C(0x3f812345),
	    UINT32_C(0x3f876543), UINT32_C(0x33800001), false, false);
	w64_outcome_t w64_reference = w64(W64_DIV, false, REG32(F32_ONE),
	    REG32(UINT32_C(0x40400000)), sr0_of(false, W64_ROUND_UP), 0x02);

	for (size_t i = 0; i < CM2_NITEMS(modes); i++) {
		w32_outcome_t out32;
		w64_outcome_t out64;

		softfloat_roundingMode = modes[i];
		softfloat_detectTininess = (uint_fast8_t)(i & 1);
		softfloat_exceptionFlags = (uint_fast8_t)(0x1f - i);

		/* The other wrapper first, under its own controls. */
		(void)w64(W64_MUL, true, UINT64_C(0x0010000000000001),
		    UINT64_C(0x3ca0000000000001), sr0_of(false,
		    W64_ROUND_DOWN), W64_EXC_UNF);
		out32 = w32(W32_FMAC, UINT32_C(0x3f812345),
		    UINT32_C(0x3f876543), UINT32_C(0x33800001), false, false);
		(void)w32_monadic(W32_FIX, UINT32_C(0x40200000), true);
		out64 = w64(W64_DIV, false, REG32(F32_ONE),
		    REG32(UINT32_C(0x40400000)), sr0_of(false, W64_ROUND_UP),
		    0x02);

		TEST_CHECK(context, out32.value == w32_reference.value &&
		    out32.readings == w32_reference.readings, "fmac under "
		    "caller mode %u gave 0x%08x, alone 0x%08x",
		    (unsigned)modes[i], out32.value, w32_reference.value);
		TEST_CHECK(context, out64.value == w64_reference.value &&
		    out64.exceptions == w64_reference.exceptions &&
		    out64.code == w64_reference.code, "FDIV under caller mode "
		    "%u gave 0x%016llx, alone 0x%016llx", (unsigned)modes[i],
		    (unsigned long long)out64.value,
		    (unsigned long long)w64_reference.value);
		TEST_CHECK(context, softfloat_roundingMode == modes[i] &&
		    softfloat_detectTininess == (uint_fast8_t)(i & 1) &&
		    softfloat_exceptionFlags == (uint_fast8_t)(0x1f - i),
		    "the wrappers left SoftFloat's state %u %u 0x%x, set %u "
		    "%u 0x%x", (unsigned)softfloat_roundingMode,
		    (unsigned)softfloat_detectTininess,
		    (unsigned)softfloat_exceptionFlags, (unsigned)modes[i],
		    (unsigned)(i & 1), (unsigned)(0x1f - i));
	}
	softfloat_roundingMode = softfloat_round_near_even;
	softfloat_detectTininess = softfloat_tininess_afterRounding;
	softfloat_exceptionFlags = 0;
}

/* ------------------------------------------------------------------- */
/* Random differential runs against slowfloat                           */
/* ------------------------------------------------------------------- */

/*
 * An operand of a chosen class at a precision, as format bits: normal
 * with a random exponent, normal near either end of the range, denormal,
 * zero, infinity, quiet or signalling NaN, or an integer-valued normal.
 */
static uint64_t
random_operand(rng_t *rng, bool is_double)
{
	uint32_t fraction_bits = is_double ? 52 : 23;
	uint32_t exponent_max = is_double ? 0x7ff : 0xff;
	uint64_t fraction = rng_next(rng) &
	    ((UINT64_C(1) << fraction_bits) - 1);
	uint64_t sign = (rng_next(rng) & 1) << (fraction_bits +
	    (is_double ? 11 : 8));
	uint32_t field;

	switch (rng_below(rng, 12)) {
	case 0:
		field = 0;		/* denormal or zero */
		if ((rng_next(rng) & 3) == 0)
			fraction = 0;
		break;
	case 1:
		field = exponent_max;	/* infinity or NaN */
		if ((rng_next(rng) & 3) == 0)
			fraction = 0;
		break;
	case 2:
		field = 1 + rng_below(rng, 4);		/* near underflow */
		break;
	case 3:
		field = exponent_max - 1 - rng_below(rng, 4);	/* overflow */
		break;
	case 4:
		/* Mid-range: products and quotients reach either end. */
		field = (exponent_max + 1) / 2 + rng_below(rng, 64) - 32;
		fraction &= ~((UINT64_C(1) << (fraction_bits / 2)) - 1);
		break;
	case 5:
		/* Mid-range, with a short significand, often exact. */
		field = (exponent_max + 1) / 2 - 2 + rng_below(rng, 40);
		fraction &= ~((UINT64_C(1) << (fraction_bits - 4)) - 1);
		break;
	default:
		field = 1 + rng_below(rng, exponent_max - 1);
		break;
	}
	return (sign | (uint64_t)field << fraction_bits | fraction);
}

/* The counts of each class a differential run meets. */
typedef struct tally {
	const char	*name[16];
	uint32_t	count[16];
	uint32_t	classes;
	uint32_t	unexplained;
} tally_t;

static void
tally_add(tally_t *tally, const char *name)
{
	for (uint32_t i = 0; i < tally->classes; i++) {
		if (tally->name[i] == name) {
			tally->count[i]++;
			return;
		}
	}
	if (tally->classes < CM2_NITEMS(tally->name)) {
		tally->name[tally->classes] = name;
		tally->count[tally->classes++] = 1;
	}
}

static void
tally_print(const char *suite, const tally_t *tally)
{
	printf("    %s:", suite);
	for (uint32_t i = 0; i < tally->classes; i++)
		printf(" %s %u;", tally->name[i], tally->count[i]);
	printf(" unexplained %u\n", tally->unexplained);
}

/*
 * The classes, each with the rule that explains it. A lane in the IEEE
 * class matches slowfloat bit for bit; every other class is a cited
 * Weitek rule whose result the test computes from slowfloat, or, for a
 * conversion to integer, from the operand's fields alone.
 */
static const char CLASS_IEEE[] = "IEEE";
static const char CLASS_NAN_OPERAND[] =
    "NaN operand: the default NaN [WTL3164 pp. 159, 161]";
static const char CLASS_INVALID[] =
    "invalid: the default NaN [WTL3164 p. 161]";
static const char CLASS_OPERAND_ZERO[] =
    "denormal operand read as zero (wtl3164-denormal-operand)";
static const char CLASS_RESULT_FLUSH[] =
    "FAST tiny result to zero (wtl3164-underflow)";
static const char CLASS_UNF_CONTROL[] =
    "UNF CONTROL 1 tiny result, the denormal (wtl3164-unf-control)";
static const char CLASS_UNROUNDED[] =
    "UNF CONTROL 0 tiny result, unrounded (wtl3164-unrounded)";
static const char CLASS_CLAMP[] =
    "conversion clamp by sign (wtl3164-conversions)";
static const char CLASS_NAN_FIX[] =
    "NaN converted to integer, 0x7FFFFFFF (wtl3164-conversions)";
static const char CLASS_EXACT_INTEGER[] =
    "conversion in range, rounded exactly (wtl3164-conversions)";
static const char CLASS_FLOAT_TRUNCATES[] =
    "FLOAT truncates toward zero [WTL3164 pp. 130, 133]";

/* slowfloat's flags as WTL3164 exceptions, named independently. */
static uint8_t
oracle_exceptions(uint_fast8_t flags)
{
	uint8_t exceptions = 0;

	if (flags & softfloat_flag_inexact)
		exceptions |= W64_EXC_INX;
	if (flags & softfloat_flag_underflow)
		exceptions |= W64_EXC_UNF;
	if (flags & softfloat_flag_overflow)
		exceptions |= W64_EXC_OVF;
	if (flags & softfloat_flag_infinite)
		exceptions |= W64_EXC_DVZ;
	if (flags & softfloat_flag_invalid)
		exceptions |= W64_EXC_INV;
	return (exceptions);
}

static void
slow_prepare(uint_fast8_t rounding)
{
	slowfloat_roundingMode = rounding;
	slowfloat_detectTininess = softfloat_tininess_afterRounding;
	slowfloat_exceptionFlags = 0;
}

static uint_fast8_t
softfloat_mode(uint32_t rounding)
{
	static const uint_fast8_t modes[4] = {
		softfloat_round_near_even, softfloat_round_minMag,
		softfloat_round_max, softfloat_round_min,
	};

	return (modes[rounding & 3]);
}

/*
 * A floating WTL3164 operation (ADD, SUB, MUL, DIV, SQRT or CNVT) in
 * slowfloat, on format bits.
 */
static uint64_t
slow_compute(w64_operation_t op, bool is_double, uint64_t a, uint64_t b)
{
	if (is_double) {
		float64_t x = { .v = a }, y = { .v = b };

		if (op == W64_ADD)
			return (slow_f64_add(x, y).v);
		if (op == W64_SUB)
			return (slow_f64_sub(x, y).v);
		if (op == W64_MUL)
			return (slow_f64_mul(x, y).v);
		if (op == W64_DIV)
			return (slow_f64_div(x, y).v);
		if (op == W64_SQRT)
			return (slow_f64_sqrt(x).v);
		return (slow_f64_to_f32(x).v);
	}
	{
		float32_t x = { .v = (uint32_t)a }, y = { .v = (uint32_t)b };

		if (op == W64_ADD)
			return (slow_f32_add(x, y).v);
		if (op == W64_SUB)
			return (slow_f32_sub(x, y).v);
		if (op == W64_MUL)
			return (slow_f32_mul(x, y).v);
		if (op == W64_DIV)
			return (slow_f32_div(x, y).v);
		if (op == W64_SQRT)
			return (slow_f32_sqrt(x).v);
		return (slow_f32_to_f64(x).v);
	}
}

/*
 * The unrounded number of a tiny result by an independent route: the
 * exact result in slowfloat's quadruple precision rounded to odd, for
 * either precision; its exponent e moved to 0, which puts the value in
 * [1, 2); rounded to the target in the node's mode, which may carry the
 * exponent field from the bias to the bias + 1; and the field moved back
 * by e modulo 2^8 or 2^11 [WTL3164 p. 160]. ADD, SUB, MUL, DIV and
 * DFCNVT alone have tiny results. *inexact takes either rounding's
 * inexact flag.
 */
static uint64_t
slow_unrounded_result(w64_operation_t op, bool is_double, uint64_t a,
    uint64_t b, uint32_t rounding, bool *inexact)
{
	bool single_target = op == W64_CNVT ? is_double : !is_double;
	uint32_t fraction_bits = single_target ? 23 : 52;
	uint64_t field_mask = single_target ? 0xff : 0x7ff;
	float128_t x, y, z;
	int64_t exponent;
	uint_fast8_t flags;
	uint64_t scaled, field;

	slow_prepare(softfloat_round_odd);
	if (is_double) {
		slow_f64_to_f128M((float64_t){ .v = a }, &x);
		slow_f64_to_f128M((float64_t){ .v = b }, &y);
	} else {
		slow_f32_to_f128M((float32_t){ .v = (uint32_t)a }, &x);
		slow_f32_to_f128M((float32_t){ .v = (uint32_t)b }, &y);
	}
	slow_prepare(softfloat_round_odd);
	if (op == W64_ADD)
		slow_f128M_add(&x, &y, &z);
	else if (op == W64_SUB)
		slow_f128M_sub(&x, &y, &z);
	else if (op == W64_MUL)
		slow_f128M_mul(&x, &y, &z);
	else if (op == W64_DIV)
		slow_f128M_div(&x, &y, &z);
	else
		z = x;
	flags = slowfloat_exceptionFlags;
	exponent = (int64_t)((z.v[1] >> 48) & 0x7fffU) - 16383;
	z.v[1] = (z.v[1] & ~(UINT64_C(0x7fff) << 48)) | UINT64_C(16383) << 48;
	slow_prepare(softfloat_mode(rounding));
	scaled = single_target ? slow_f128M_to_f32(&z).v :
	    slow_f128M_to_f64(&z).v;
	*inexact = ((flags | slowfloat_exceptionFlags) &
	    softfloat_flag_inexact) != 0;
	field = (((scaled >> fraction_bits) & field_mask) +
	    (uint64_t)exponent) & field_mask;
	return ((scaled & ~(field_mask << fraction_bits)) |
	    field << fraction_bits);
}

static bool
is_nan_bits(uint64_t bits, bool is_double)
{
	if (is_double)
		return ((bits & UINT64_C(0x7fffffffffffffff)) >
		    UINT64_C(0x7ff0000000000000));
	return ((bits & UINT64_C(0x7fffffff)) > UINT64_C(0x7f800000));
}

static bool
is_denormal_bits(uint64_t bits, bool is_double)
{
	if (is_double)
		return ((bits & UINT64_C(0x7ff0000000000000)) == 0 &&
		    (bits & UINT64_C(0x000fffffffffffff)) != 0);
	return ((bits & UINT64_C(0x7f800000)) == 0 &&
	    (bits & UINT64_C(0x007fffff)) != 0);
}

/* Format bits as a register value. */
static uint64_t
lane_register(uint64_t bits, bool is_double)
{
	return (is_double ? bits : bits << 32);
}

/* An operand as the units read it: a denormal as zero with its sign. */
static uint64_t
operand_as_read(uint64_t bits, bool is_double)
{
	if (!is_denormal_bits(bits, is_double))
		return (bits);
	return (bits & (is_double ? REGISTER_SIGN_BIT : UINT64_C(0x80000000)));
}

/*
 * One floating-point lane of ADD, SUB, MUL, DIV, SQRT or CNVT: the class
 * that explains it, or NULL when the wrapper's lane matches none. A
 * denormal operand reads as zero and raises DNRM under DNRM CONTROL 1; a
 * tiny result is zero with UNF and INX in FAST mode, slowfloat's
 * denormal with UNF under UNF CONTROL 1, and the unrounded number, code
 * 10 or 11, under UNF CONTROL 0 [WTL3164 pp. 64, 67, 71, 73, 159-161].
 */
static const char *
check_floating_lane(w64_operation_t op, bool is_double, uint64_t a,
    uint64_t b, uint32_t rounding, bool fast, uint8_t sr2,
    const w64_outcome_t *out)
{
	bool diadic = op != W64_SQRT && op != W64_CNVT;
	bool target_double = op == W64_CNVT ? !is_double : is_double;
	uint64_t nan = target_double ? F64_NAN : F32_NAN;
	uint64_t sign_bit = target_double ? REGISTER_SIGN_BIT :
	    UINT64_C(0x80000000);
	bool denormal = is_denormal_bits(a, is_double) ||
	    (diadic && is_denormal_bits(b, is_double));
	uint8_t dnrm = denormal && (sr2 & W64_SR2_DNRM_CONTROL) != 0 ?
	    W64_EXC_DNRM : 0;
	const char *class = denormal ? CLASS_OPERAND_ZERO : CLASS_IEEE;
	uint8_t exceptions, code = 0;
	uint_fast8_t flags;
	uint64_t x, y, expected;
	bool tiny, inexact, unrounded = false;

	if (is_nan_bits(a, is_double) || (diadic && is_nan_bits(b, is_double)))
		return (out->value == lane_register(nan, target_double) &&
		    out->exceptions == (W64_EXC_NAN | dnrm) &&
		    out->code == W64_CODE_NAN ? CLASS_NAN_OPERAND : NULL);
	x = operand_as_read(a, is_double);
	y = operand_as_read(b, is_double);

	slow_prepare(softfloat_mode(rounding));
	expected = slow_compute(op, is_double, x, y);
	flags = slowfloat_exceptionFlags;
	exceptions = oracle_exceptions(flags) | dnrm;
	if ((flags & softfloat_flag_invalid) != 0)
		return (out->value == lane_register(nan, target_double) &&
		    out->exceptions == exceptions ? CLASS_INVALID : NULL);

	tiny = (flags & softfloat_flag_underflow) != 0 ||
	    is_denormal_bits(expected, target_double);
	if (tiny && fast) {
		expected &= sign_bit;
		exceptions |= W64_EXC_UNF | W64_EXC_INX;
		class = CLASS_RESULT_FLUSH;
	} else if (tiny && (sr2 & W64_SR2_UNF_CONTROL) != 0) {
		exceptions |= W64_EXC_UNF;
		class = CLASS_UNF_CONTROL;
	} else if (tiny) {
		expected = slow_unrounded_result(op, is_double, x, y,
		    rounding, &inexact);
		exceptions = (uint8_t)(dnrm | W64_EXC_UNF |
		    (inexact ? W64_EXC_INX : 0));
		code = inexact ? W64_CODE_UNNORM_INEXACT :
		    W64_CODE_UNNORM_EXACT;
		unrounded = true;
		class = CLASS_UNROUNDED;
	}
	if (out->value != lane_register(expected, target_double) ||
	    out->exceptions != exceptions || (unrounded && out->code != code))
		return (NULL);
	return (class);
}

/*
 * An operand rounded to an integer by exact arithmetic on its fields,
 * independent of slowfloat: `w64_rounding` is a W64_ROUND_* mode, or
 * W64_ROUND_ZERO for FIX. Returns false for an infinity, a NaN or a
 * magnitude of 2^62 or more, all far outside the 32-bit range; otherwise
 * stores the rounded value and whether rounding discarded anything.
 */
static bool
exact_integer(uint64_t bits, bool is_double, uint32_t w64_rounding,
    int64_t *value, bool *inexact)
{
	uint32_t fraction_bits = is_double ? 52 : 23;
	uint32_t exponent_max = is_double ? 0x7ff : 0xff;
	/* The significand's lowest bit is worth 2^(field - bias). */
	int32_t bias = is_double ? 1075 : 150;
	uint32_t field = (uint32_t)(bits >> fraction_bits) & exponent_max;
	uint64_t significand = bits & ((UINT64_C(1) << fraction_bits) - 1);
	bool negative = ((bits >> (fraction_bits + (is_double ? 11 : 8))) &
	    1) != 0;
	uint64_t whole, rest, half, magnitude;
	int32_t scale;
	bool up;

	if (field == exponent_max)
		return (false);
	if (field != 0)
		significand |= UINT64_C(1) << fraction_bits;
	scale = (int32_t)(field != 0 ? field : 1) - bias;
	if (significand == 0) {
		*value = 0;
		*inexact = false;
		return (true);
	}
	if (scale >= 0) {
		/*
		 * The significand is below 2^(fraction_bits + 1): up to this
		 * scale the product stays below 2^62, and past it a normal
		 * significand puts the value at 2^62 or more.
		 */
		if (scale > 62 - (int32_t)fraction_bits - 1)
			return (false);
		*value = (int64_t)(significand << scale) * (negative ? -1 : 1);
		*inexact = false;
		return (true);
	}
	if (-scale >= 64) {
		whole = 0;
		rest = significand;
		half = UINT64_MAX;	/* rest is below any half here */
	} else {
		whole = significand >> -scale;
		rest = significand & ((UINT64_C(1) << -scale) - 1);
		half = UINT64_C(1) << (-scale - 1);
	}
	switch (w64_rounding) {
	case W64_ROUND_NEAREST:
		up = rest > half || (rest == half && (whole & 1) != 0);
		break;
	case W64_ROUND_UP:
		up = rest != 0 && !negative;
		break;
	case W64_ROUND_DOWN:
		up = rest != 0 && negative;
		break;
	default:		/* W64_ROUND_ZERO */
		up = false;
		break;
	}
	magnitude = whole + (up ? 1 : 0);
	*value = negative ? -(int64_t)magnitude : (int64_t)magnitude;
	*inexact = rest != 0;
	return (true);
}

/*
 * A FIX or FIXR lane against exact_integer: a NaN gives 0x7FFFFFFF with
 * NaN alone and code 15 [WTL3164 pp. 64, 132]; the operand is rounded
 * first, and a rounded value outside the signed 32-bit range clamps by
 * the operand's sign with IOVF alone and code 8 (wtl3164-conversions); a
 * denormal reads as zero, with DNRM and code 12 under DNRM CONTROL 1;
 * otherwise the code is 0 for zero, and 4 or 5 by the result's sign when
 * exact and 6 or 7 when not (wtl3164-status-classes).
 */
static const char *
check_integer_lane(w64_operation_t op, bool is_double, uint64_t a,
    uint32_t rounding, uint8_t sr2, const w64_outcome_t *out)
{
	uint32_t mode = op == W64_FIX ? W64_ROUND_ZERO : rounding & 3;
	bool negative = is_double ? (a >> 63) != 0 : (a >> 31) != 0;
	bool dnrm = is_denormal_bits(a, is_double) &&
	    (sr2 & W64_SR2_DNRM_CONTROL) != 0;
	uint8_t exceptions = dnrm ? W64_EXC_DNRM : 0;
	uint64_t x = operand_as_read(a, is_double);
	int64_t rounded;
	bool inexact;
	uint8_t code;

	if (is_nan_bits(a, is_double))
		return (out->value == REG_INT(INT32_MAX) && out->exceptions ==
		    W64_EXC_NAN && out->code == W64_CODE_NAN ? CLASS_NAN_FIX :
		    NULL);
	if (!exact_integer(x, is_double, mode, &rounded, &inexact) ||
	    rounded < INT32_MIN || rounded > INT32_MAX) {
		int32_t clamped = negative ? INT32_MIN : INT32_MAX;

		return (out->value == REG_INT(clamped) && out->exceptions ==
		    (exceptions | W64_EXC_IOVF) && out->code == W64_CODE_IOVF ?
		    CLASS_CLAMP : NULL);
	}
	if (inexact)
		exceptions |= W64_EXC_INX;
	if (dnrm)
		code = W64_CODE_DNRM;
	else if (rounded == 0)
		code = W64_CODE_POS_ZERO;
	else if (rounded < 0)
		code = inexact ? W64_CODE_INEXACT_NEG : W64_CODE_EXACT_NEG;
	else
		code = inexact ? W64_CODE_INEXACT_POS : W64_CODE_EXACT_POS;
	return (out->value == REG_INT((int32_t)rounded) &&
	    out->exceptions == exceptions && out->code == code ?
	    CLASS_EXACT_INTEGER : NULL);
}

/*
 * An operand at the edge of the 32-bit range, where the conversion's range
 * test decides: a double within two units of +-2^31 in steps of a quarter,
 * so that every rounding direction meets both sides of the edge, or a
 * single within three units in the last place of +-2^31.
 */
static uint64_t
integer_edge_operand(rng_t *rng, bool is_double)
{
	uint64_t negative = rng_next(rng) & 1;
	uint64_t quarters, fraction;
	uint32_t top;

	if (!is_double)
		return ((negative << 31) | (UINT32_C(0x4f000000) - 3 +
		    rng_below(rng, 7)));

	/* The value in quarters, between 2^33 - 8 and 2^33 + 7. */
	quarters = (UINT64_C(1) << 33) - 8 + rng_below(rng, 16);
	top = (quarters >> 33) != 0 ? 33 : 32;
	fraction = (quarters << (52 - top)) & ((UINT64_C(1) << 52) - 1);
	return ((negative << 63) | ((uint64_t)(1023 + top - 2) << 52) |
	    fraction);
}

/*
 * A compare lane: a denormal reads as zero with no DNRM, and a NaN
 * operand gives code 15, NaN under an ordered condition and the
 * unordered condition holding [WTL3164 pp. 64, 114-115]
 * (wtl3164-compare).
 */
static const char *
check_compare_lane(bool is_double, uint64_t a, uint64_t b,
    w64_condition_t condition, const w64_outcome_t *out)
{
	uint64_t x = operand_as_read(a, is_double);
	uint64_t y = operand_as_read(b, is_double);
	bool denormal = x != a || y != b;
	uint8_t code;
	bool equal, less;

	if (is_nan_bits(a, is_double) || is_nan_bits(b, is_double))
		return (out->code == W64_CODE_UNORDERED && out->exceptions ==
		    (condition != W64_COND_UNORDERED ? W64_EXC_NAN : 0) &&
		    out->condition == (condition == W64_COND_UNORDERED) ?
		    CLASS_NAN_OPERAND : NULL);
	slow_prepare(softfloat_round_near_even);
	if (is_double) {
		equal = slow_f64_eq((float64_t){ .v = x },
		    (float64_t){ .v = y });
		less = slow_f64_lt((float64_t){ .v = x },
		    (float64_t){ .v = y });
	} else {
		equal = slow_f32_eq((float32_t){ .v = (uint32_t)x },
		    (float32_t){ .v = (uint32_t)y });
		less = slow_f32_lt((float32_t){ .v = (uint32_t)x },
		    (float32_t){ .v = (uint32_t)y });
	}
	code = equal ? W64_CODE_EQUAL : less ? W64_CODE_LESS :
	    W64_CODE_GREATER;
	if (out->code != code || out->exceptions != 0 ||
	    out->condition != condition_holds(code, condition))
		return (NULL);
	return (denormal ? CLASS_OPERAND_ZERO : CLASS_IEEE);
}

/*
 * Whether a lane's FPEX outputs follow its exceptions [WTL3164 pp. 67,
 * 73]: the source side where an enabled source exception or DNRM was
 * raised (wtl3164-dnrm-fpex), the result side where an enabled result
 * exception was, or UNF in IEEE mode (wtl3164-underflow).
 */
static bool
fpex_follows(const w64_outcome_t *out, bool fast, uint8_t sr2)
{
	uint8_t enabled = sr2 & W64_SR2_ENABLES;
	uint8_t source = out->exceptions & W64_EXC_SOURCE;
	uint8_t result = out->exceptions & (uint8_t)~W64_EXC_SOURCE;
	bool source_fpex = (source & enabled) != 0 ||
	    (source & W64_EXC_DNRM) != 0;
	bool result_fpex = (result & enabled) != 0 ||
	    ((result & W64_EXC_UNF) != 0 && !fast);

	return (out->source_fpex == source_fpex &&
	    out->result_fpex == result_fpex);
}

/*
 * The WTL3164 differential run: every operation with a floating-point or
 * integer result and the compare under every condition, in both
 * precisions, every rounding mode, FAST on and off and random SR2.
 */
static void
test_w64_differential(test_context_t *context)
{
	static const w64_operation_t ops[] = {
		W64_ADD, W64_SUB, W64_MUL, W64_DIV, W64_SQRT, W64_CNVT,
		W64_FIX, W64_FIXR, W64_FLOAT, W64_CMP,
	};
	rng_t rng = { UINT64_C(0xd1ff3164) };
	tally_t tally = { .classes = 0 };
	uint32_t lanes = default_set(context) ? 400000 : 20000;

	for (uint32_t i = 0; i < lanes; i++) {
		w64_operation_t op = ops[rng_below(&rng, CM2_NITEMS(ops))];
		bool is_double = (rng_next(&rng) & 1) != 0;
		uint32_t rounding = rng_below(&rng, 4);
		bool fast = (rng_next(&rng) & 1) != 0;
		uint8_t sr2 = (uint8_t)rng_next(&rng);
		uint64_t a = random_operand(&rng, is_double);
		uint64_t b = random_operand(&rng, is_double);
		const char *class = NULL;
		w64_outcome_t out;

		if (op == W64_FLOAT) {
			int32_t integer = (int32_t)(uint32_t)rng_next(&rng);

			if ((rng_next(&rng) & 1) != 0)
				integer >>= rng_below(&rng, 31);
			out = w64(op, is_double, REG_INT(integer), 0,
			    sr0_of(fast, rounding), sr2);
			/* DFLOAT is exact; FLOAT truncates in any mode. */
			slow_prepare(softfloat_mode(is_double ? rounding :
			    W64_ROUND_ZERO));
			a = is_double ? slow_i32_to_f64(integer).v :
			    slow_i32_to_f32(integer).v;
			if (out.value == lane_register(a, is_double) &&
			    out.exceptions == oracle_exceptions(
			    slowfloat_exceptionFlags))
				class = is_double || rounding ==
				    W64_ROUND_ZERO || (slowfloat_exceptionFlags &
				    softfloat_flag_inexact) == 0 ? CLASS_IEEE :
				    CLASS_FLOAT_TRUNCATES;
		} else if (op == W64_CMP) {
			w64_condition_t condition =
			    (w64_condition_t)rng_below(&rng, 4);

			out = w64_compare(is_double,
			    lane_register(a, is_double),
			    lane_register(b, is_double), condition,
			    sr0_of(fast, rounding), sr2).outcome;
			class = check_compare_lane(is_double, a, b, condition,
			    &out);
		} else {
			if ((op == W64_FIX || op == W64_FIXR) &&
			    rng_below(&rng, 4) == 0)
				a = integer_edge_operand(&rng, is_double);
			out = w64(op, is_double, lane_register(a, is_double),
			    lane_register(b, is_double), sr0_of(fast, rounding),
			    sr2);
			if (op == W64_FIX || op == W64_FIXR)
				class = check_integer_lane(op, is_double, a,
				    rounding, sr2, &out);
			else
				class = check_floating_lane(op, is_double, a,
				    b, rounding, fast, sr2, &out);
		}
		if (class != NULL && fpex_follows(&out, fast, sr2)) {
			tally_add(&tally, class);
			continue;
		}
		tally.unexplained++;
		if (tally.unexplained <= 5)
			TEST_CHECK(context, false, "unexplained WTL3164 lane: "
			    "op %d %s a 0x%016llx b 0x%016llx rounding %u "
			    "FAST %d SR2 0x%02x: value 0x%016llx exceptions "
			    "0x%02x code %u FPEX %d %d", (int)op, is_double ?
			    "double" : "single", (unsigned long long)a,
			    (unsigned long long)b, rounding, fast, sr2,
			    (unsigned long long)out.value, out.exceptions,
			    out.code, out.source_fpex, out.result_fpex);
	}
	tally_print("WTL3164 against slowfloat", &tally);
	TEST_CHECK(context, tally.unexplained == 0, "%u unexplained lanes",
	    tally.unexplained);
}

/* The six WTL3132 arithmetic functions in slowfloat, rounded to nearest. */
static uint32_t
slow_w32(w32_function_t function, uint32_t a, uint32_t m, uint32_t b,
    bool b_is_zero)
{
	float32_t x = { .v = a }, y = { .v = m }, z = { .v = b };
	float32_t minus_x = { .v = a ^ UINT32_C(0x80000000) };
	float32_t minus_z = { .v = b ^ UINT32_C(0x80000000) };

	slow_prepare(softfloat_round_near_even);
	switch (function) {
	case W32_FSUBR:
		return (slow_f32_sub(z, x).v);
	case W32_FSUB:
		return (slow_f32_sub(x, z).v);
	case W32_FADD:
		return (slow_f32_add(x, z).v);
	case W32_FMNA:
		if (b_is_zero)
			return (slow_f32_mul(x, y).v ^ UINT32_C(0x80000000));
		return (slow_f32_mulAdd(minus_x, y, z).v);
	case W32_FMNS:
		if (b_is_zero)
			return (slow_f32_mul(x, y).v ^ UINT32_C(0x80000000));
		return (slow_f32_mulAdd(minus_x, y, minus_z).v);
	case W32_FMAC:
		if (b_is_zero)
			return (slow_f32_mul(x, y).v);
		return (slow_f32_mulAdd(x, y, z).v);
	case W32_FABS:
	case W32_FLOAT:
	case W32_FIX:
	case W32_FLUT:
		break;
	}
	return (0);
}

/*
 * The WTL3132 differential run: the six arithmetic functions on random
 * operands of every class. With every operand normal and slowfloat's
 * result normal, the wrapper is IEEE single precision rounded to nearest
 * [WTL3132 p. 43; CMIS p. 9] and matches bit for bit, but for the sign
 * of an exact zero; every other lane falls in a class a data-sheet rule
 * explains, checked against the rule.
 */
static void
test_w32_differential(test_context_t *context)
{
	static const w32_function_t functions[] = {
		W32_FSUBR, W32_FSUB, W32_FADD, W32_FMNA, W32_FMNS, W32_FMAC,
	};
	static const char flush_class[] =
	    "denormal operand flushed [WTL3132 p. 43]";
	static const char special_class[] =
	    "exponent-255 operand finite [WTL3132 pp. 14, 43]";
	static const char tiny_class[] =
	    "tiny result to zero [WTL3132 p. 43]";
	static const char overflow_class[] =
	    "overflow to infinity [WTL3132 pp. 27, 43]";
	static const char zero_class[] =
	    "exact zero sum +0 (wtl3132-zero-sign)";
	rng_t rng = { UINT64_C(0xd1ff3132) };
	tally_t tally = { .classes = 0 };
	uint32_t lanes = default_set(context) ? 400000 : 20000;

	for (uint32_t i = 0; i < lanes; i++) {
		w32_function_t function = functions[rng_below(&rng,
		    CM2_NITEMS(functions))];
		bool b_is_zero = (rng_next(&rng) & 3) == 0;
		uint32_t a = (uint32_t)random_operand(&rng, false);
		uint32_t m = (uint32_t)random_operand(&rng, false);
		uint32_t b = b_is_zero ? 0 : (uint32_t)random_operand(&rng,
		    false);
		w32_outcome_t out = w32(function, a, m, b, b_is_zero, false);
		bool fused = function == W32_FMNA || function == W32_FMNS ||
		    function == W32_FMAC;
		uint32_t operands[3] = { a, fused ? m : 0, b };
		uint32_t expected, field;
		const char *class = NULL;
		bool special = false;

		for (uint32_t k = 0; k < 3; k++) {
			if (((operands[k] >> 23) & 0xff) == 0xff)
				special = true;
			if (is_denormal_bits(operands[k], false))
				operands[k] &= UINT32_C(0x80000000);
		}
		if (special) {
			/*
			 * The data sheet takes the operand as finite: no NaN
			 * can come out, and an infinity only by overflow.
			 */
			if (((out.value & 0x7fffffff) <= 0x7f800000) &&
			    ((out.value & 0x7fffffff) != 0x7f800000 ||
			    out.overflow))
				class = special_class;
			goto done;
		}
		expected = slow_w32(function, operands[0], operands[1],
		    operands[2], b_is_zero);
		field = (expected >> 23) & 0xff;
		if (field == 0xff && out.overflow && out.value == expected)
			class = overflow_class;
		else if (is_denormal_bits(expected, false) ||
		    (field == 0 && (slowfloat_exceptionFlags &
		    softfloat_flag_underflow) != 0))
			class = (out.value == (expected &
			    UINT32_C(0x80000000)) && out.underflow) ? tiny_class :
			    NULL;
		else if ((expected & 0x7fffffff) == 0 && out.value == 0 &&
		    expected == UINT32_C(0x80000000))
			class = zero_class;
		else if (out.value == expected && !out.overflow &&
		    !out.underflow)
			class = operands[0] != a || operands[1] != (fused ? m :
			    0) || operands[2] != b ? flush_class : CLASS_IEEE;
done:
		if (class != NULL) {
			tally_add(&tally, class);
			continue;
		}
		tally.unexplained++;
		if (tally.unexplained <= 5)
			TEST_CHECK(context, false, "unexplained WTL3132 lane: "
			    "function %d a 0x%08x m 0x%08x b 0x%08x zero %d: "
			    "0x%08x", (int)function, a, m, b, b_is_zero,
			    out.value);
	}
	tally_print("WTL3132 against slowfloat", &tally);
	TEST_CHECK(context, tally.unexplained == 0, "%u unexplained lanes",
	    tally.unexplained);
}

static const test_case_t cases[] = {
	TEST_CASE(test_w32_denormal_operands),
	TEST_CASE(test_w32_exponent_255_operands),
	TEST_CASE(test_w32_overflow),
	TEST_CASE(test_w32_tiny_results),
	TEST_CASE(test_w32_round_to_nearest_even),
	TEST_CASE(test_w32_fused_rounding),
	TEST_CASE(test_w32_fused_bound),
	TEST_CASE(test_w32_multiply_zero_sign),
	TEST_CASE(test_w32_exact_zero_sum),
	TEST_CASE(test_w32_fix),
	TEST_CASE(test_w32_float),
	TEST_CASE(test_w32_fabs),
	TEST_CASE(test_w32_flut),
	TEST_CASE(test_w64_underflow),
	TEST_CASE(test_w64_unf_control),
	TEST_CASE(test_w64_overflow),
	TEST_CASE(test_w64_exceptions),
	TEST_CASE(test_w64_controls),
	TEST_CASE(test_w64_status_codes),
	TEST_CASE(test_w64_compare),
	TEST_CASE(test_w64_conversions),
	TEST_CASE(test_w64_mixed_products),
	TEST_CASE(test_w64_passes),
	TEST_CASE(test_w64_logical),
	TEST_CASE(test_w64_integer),
	TEST_CASE(test_w64_wraps),
	TEST_CASE(test_w64_reading_scope),
	TEST_CASE(test_w64_flag_translation),
	TEST_CASE(test_softfloat_state),
	TEST_CASE(test_w64_differential),
	TEST_CASE(test_w32_differential),
};

int
main(void)
{
	return (test_main("fpu_arith", cases, CM2_NITEMS(cases)));
}

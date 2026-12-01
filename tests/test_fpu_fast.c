/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FPU models' host fast path, fpu-host (docs/design-fpu.md 6.4):
 * fpu_fast_lanes() against the reference wrappers at the edges of its
 * domain, and its treatment of the host's floating-point environment
 * (invariant I8).
 *
 * The fast path is defined as equal to the wrappers on the lanes it
 * claims. For every claimed lane the outcome the model builds from the
 * kernel's value (w32_fast_outcome(), w64_fast_outcome()) must equal the
 * wrapper's outcome field for field: value, flags, status code and FPEX,
 * and on the WTL3132 its readings; a WTL3164 lane's readings are
 * w64_readings() of its request and outcome on either path. A lane is
 * claimed exactly when both operands are normal and the correctly
 * rounded result's exponent field is 2 to 254, so the operands here are
 * drawn where that boundary falls: results with exponent fields 0 to 3
 * and 252 to 255, cancelling sums, sums whose exponents differ around
 * the 28 the kernel's exactness test turns on, and operands with
 * exponent fields 0, 1, 254 and 255.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if defined(__x86_64__)
#include <xmmintrin.h>
#endif

#include "fpu/fpu_arith.h"
#include "fpu/fpu_impl.h"
#include "platform/fpenv.h"

#include "harness.h"

#define F32_EXPONENT_SHIFT	23
#define F32_EXPONENT_MASK	0xffu
#define F32_FRACTION_MASK	UINT32_C(0x007fffff)
#define F32_SIGN		UINT32_C(0x80000000)

/* The lanes of each random test, per operation. */
#define RANDOM_BLOCKS		400

/* The operations the fast path computes, as a list. */
static const fpu_fast_op_t fast_ops[] = {
	FPU_FAST_ADD, FPU_FAST_SUB, FPU_FAST_MUL, FPU_FAST_NEG_MUL
};

/* The WTL3164 trap enables each WTL3164 comparison runs under. */
static const uint8_t trap_enables[] = { 0, W64_EXC_INX, 0xff };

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

static uint32_t
exponent_of(uint32_t bits)
{
	return ((bits >> F32_EXPONENT_SHIFT) & F32_EXPONENT_MASK);
}

static uint32_t
single(uint32_t sign, uint32_t exponent, uint32_t fraction)
{
	return ((sign != 0 ? F32_SIGN : 0) | exponent << F32_EXPONENT_SHIFT |
	    (fraction & F32_FRACTION_MASK));
}

/* A fraction that is often an edge (0, all ones, one bit) and else random. */
static uint32_t
random_fraction(rng_t *rng)
{
	switch (rng_below(rng, 6)) {
	case 0:
		return (0);
	case 1:
		return (F32_FRACTION_MASK);
	case 2:
		return (UINT32_C(1) << rng_below(rng, F32_EXPONENT_SHIFT));
	default:
		return ((uint32_t)rng_next(rng) & F32_FRACTION_MASK);
	}
}

/* An exponent field clamped to 0 to 255. */
static uint32_t
clamped_field(int64_t field)
{
	if (field < 0)
		return (0);
	if (field > (int64_t)F32_EXPONENT_MASK)
		return (F32_EXPONENT_MASK);
	return ((uint32_t)field);
}

/* An exponent field at one of the domain's edges, or one beyond. */
static int64_t
edge_field(rng_t *rng)
{
	static const int64_t edges[] = { 0, 1, 2, 3, 252, 253, 254, 255 };

	return (edges[rng_below(rng, (uint32_t)CM2_NITEMS(edges))]);
}

/*
 * One random operand pair for an operation, drawn where the domain's
 * boundary falls. For a product the fields are chosen so the result's
 * field lands at or next to an edge; for a sum one shape of five: a
 * result at an edge, a cancellation, a spread of exponents around 28,
 * operands at the operand edges, or anything.
 */
static void
edge_pair(rng_t *rng, fpu_fast_op_t op, uint32_t *a, uint32_t *b)
{
	uint32_t sa = rng_below(rng, 2), sb = rng_below(rng, 2);
	uint32_t fa = random_fraction(rng), fb = random_fraction(rng);
	int64_t ea, eb;

	if (op == FPU_FAST_MUL || op == FPU_FAST_NEG_MUL) {
		/* The product's field is ea + eb - 127, or one more. */
		ea = 1 + rng_below(rng, 254);
		eb = edge_field(rng) + 127 - ea - rng_below(rng, 2);
		*a = single(sa, (uint32_t)ea, fa);
		*b = single(sb, clamped_field(eb), fb);
		return;
	}
	switch (rng_below(rng, 5)) {
	case 0:
		/* Both near an edge, so the sum lands at or beside it. */
		ea = edge_field(rng);
		eb = ea - rng_below(rng, 3);
		break;
	case 1:
		/* A cancellation: b within a few units of -a. */
		ea = 1 + rng_below(rng, 254);
		*a = single(sa, (uint32_t)ea, fa);
		*b = (*a + rng_below(rng, 5) - 2) ^
		    (op == FPU_FAST_ADD ? F32_SIGN : 0);
		if (exponent_of(*b) != (uint32_t)ea)
			*b = *a ^ (op == FPU_FAST_ADD ? F32_SIGN : 0);
		return;
	case 2:
		/* A spread of exponents around the exactness bound. */
		ea = 30 + rng_below(rng, 200);
		eb = ea - 26 - rng_below(rng, 6);
		break;
	case 3:
		/* Operands at the operand edges. */
		ea = edge_field(rng);
		eb = edge_field(rng);
		break;
	default:
		ea = rng_below(rng, 256);
		eb = rng_below(rng, 256);
		break;
	}
	*a = single(sa, clamped_field(ea), fa);
	*b = single(sb, clamped_field(eb), fb);
}

/* The WTL3132 function and operands an operation stands for. */
static w32_function_t
w32_lane(fpu_fast_op_t op, uint32_t a, uint32_t b, w32_operands_t *in)
{
	memset(in, 0, sizeof(*in));
	in->a = a;
	switch (op) {
	case FPU_FAST_ADD:
		in->b = b;
		return (W32_FADD);
	case FPU_FAST_SUB:
		in->b = b;
		return (W32_FSUB);
	case FPU_FAST_NEG_MUL:
		in->m = b;
		in->b_is_zero = true;
		return (W32_FMNA);
	case FPU_FAST_MUL:
		break;
	}
	in->m = b;
	in->b_is_zero = true;
	return (W32_FMAC);
}

/* The WTL3164 operation an operation stands for, or false for none. */
static bool
w64_operation_of(fpu_fast_op_t op, w64_operation_t *operation)
{
	switch (op) {
	case FPU_FAST_ADD:
		*operation = W64_ADD;
		return (true);
	case FPU_FAST_SUB:
		*operation = W64_SUB;
		return (true);
	case FPU_FAST_MUL:
		*operation = W64_MUL;
		return (true);
	case FPU_FAST_NEG_MUL:
		break;
	}
	return (false);
}

static bool
w32_same(const w32_outcome_t *x, const w32_outcome_t *y)
{
	return (x->value == y->value && x->zero == y->zero &&
	    x->condition == y->condition && x->overflow == y->overflow &&
	    x->underflow == y->underflow && x->readings == y->readings);
}

static bool
w64_same(const w64_outcome_t *x, const w64_outcome_t *y)
{
	return (x->value == y->value && x->exceptions == y->exceptions &&
	    x->code == y->code && x->source_fpex == y->source_fpex &&
	    x->result_fpex == y->result_fpex && x->carry == y->carry &&
	    x->condition == y->condition);
}

/* Lanes claimed by the result's exponent field, for the coverage check. */
typedef struct coverage {
	uint32_t	claimed[F32_EXPONENT_MASK + 1];
	uint32_t	refused[F32_EXPONENT_MASK + 1];
} coverage_t;

/*
 * One block through the fast path, each lane checked against both
 * wrappers: claimed exactly when the reference says it is in the domain,
 * and, when claimed, the same outcome field for field.
 */
static void
check_block(test_context_t *context, fpu_fast_op_t op, const uint32_t *a,
    const uint32_t *b, uint32_t count, coverage_t *coverage)
{
	uint32_t value[FPU_FAST_LANES];
	bool inexact[FPU_FAST_LANES];
	uint32_t in_domain = fpu_fast_lanes(op, a, b, count, value, inexact);
	w64_operation_t operation;
	bool has_w64 = w64_operation_of(op, &operation);

	for (uint32_t j = 0; j < count; j++) {
		w32_operands_t in;
		w32_outcome_t reference, fast;
		w32_function_t function = w32_lane(op, a[j], b[j], &in);
		uint32_t ea = exponent_of(a[j]), eb = exponent_of(b[j]);
		uint32_t er;
		bool claimed = (in_domain >> j & 1) != 0, expected;

		w32_arith(function, &in, &reference);
		er = exponent_of(reference.value);
		expected = ea >= 1 && ea <= 254 && eb >= 1 && eb <= 254 &&
		    er >= 2 && er <= 254;
		if (!TEST_REQUIRE(context, claimed == expected,
		    "op %d lane %08x %08x -> %08x: claimed %d, domain %d",
		    (int)op, a[j], b[j], reference.value, claimed, expected))
			continue;
		if (claimed)
			coverage->claimed[er]++;
		else
			coverage->refused[er]++;
		if (!claimed)
			continue;
		w32_fast_outcome(value[j], &fast);
		TEST_CHECK(context, w32_same(&fast, &reference),
		    "op %d lane %08x %08x: WTL3132 fast %08x z%d c%d r%x, "
		    "reference %08x z%d c%d o%d u%d r%x", (int)op, a[j], b[j],
		    fast.value, fast.zero, fast.condition, fast.readings,
		    reference.value, reference.zero, reference.condition,
		    reference.overflow, reference.underflow,
		    reference.readings);
		if (!has_w64)
			continue;
		for (size_t t = 0; t < CM2_NITEMS(trap_enables); t++) {
			for (uint8_t fast_mode = 0; fast_mode < 2; fast_mode++) {
				w64_request_t request = {
					.op = operation,
					.double_precision = false,
					.a = (uint64_t)a[j] << 32,
					.b = (uint64_t)b[j] << 32,
					.sr0 = fast_mode,
					.sr2 = trap_enables[t]
				};
				w64_outcome_t w64_reference, w64_fast;

				w64_arith(&request, &w64_reference);
				w64_fast_outcome(value[j], inexact[j],
				    request.sr2, &w64_fast);
				TEST_CHECK(context,
				    w64_same(&w64_fast, &w64_reference),
				    "op %d lane %08x %08x sr0 %x sr2 %02x: "
				    "WTL3164 fast %016llx e%02x c%u f%d, "
				    "reference %016llx e%02x c%u f%d",
				    (int)op, a[j], b[j], request.sr0,
				    request.sr2,
				    (unsigned long long)w64_fast.value,
				    w64_fast.exceptions, w64_fast.code,
				    w64_fast.result_fpex,
				    (unsigned long long)w64_reference.value,
				    w64_reference.exceptions,
				    w64_reference.code,
				    w64_reference.result_fpex);
			}
		}
	}
}

/*
 * Random blocks at the domain's edges, every lane against both wrappers.
 * The coverage check makes the test meaningful: lanes with result fields
 * 2 and 254 are claimed, and lanes with 1 and 255 are seen and refused.
 */
static void
test_fast_domain_edges(test_context_t *context)
{
	if (!cm2_fpenv_available()) {
		printf("    skipped: the host has no floating-point "
		    "environment the fast path can set\n");
		return;
	}
	for (size_t o = 0; o < CM2_NITEMS(fast_ops); o++) {
		rng_t rng = { UINT64_C(0x9e3779b97f4a7c15) + o };
		coverage_t coverage;

		memset(&coverage, 0, sizeof(coverage));
		for (uint32_t block = 0; block < RANDOM_BLOCKS; block++) {
			uint32_t a[FPU_FAST_LANES], b[FPU_FAST_LANES];

			for (uint32_t j = 0; j < FPU_FAST_LANES; j++)
				edge_pair(&rng, fast_ops[o], &a[j], &b[j]);
			check_block(context, fast_ops[o], a, b,
			    FPU_FAST_LANES, &coverage);
		}
		TEST_CHECK(context, coverage.claimed[2] > 0 &&
		    coverage.claimed[254] > 0 && coverage.refused[1] > 0 &&
		    coverage.refused[255] > 0,
		    "op %d: claimed at fields 2 and 254: %u %u; refused at "
		    "1 and 255: %u %u", (int)fast_ops[o], coverage.claimed[2],
		    coverage.claimed[254], coverage.refused[1],
		    coverage.refused[255]);
	}
}

/*
 * Hand-picked lanes on each side of every edge, so the boundary is
 * pinned even where random draws are thin.
 */
static void
test_fast_named_edges(test_context_t *context)
{
	static const struct {
		fpu_fast_op_t	op;
		uint32_t	a, b;
	} lanes[] = {
		/* Products with result fields 1, 2, 254 and 255. */
		{ FPU_FAST_MUL, 0x00800000, 0x3f800000 },	/* field 1 */
		{ FPU_FAST_MUL, 0x01000000, 0x3f800000 },	/* field 2 */
		{ FPU_FAST_MUL, 0x00800000, 0x40000000 },	/* field 2 */
		{ FPU_FAST_MUL, 0x00ffffff, 0x3fffffff },	/* 1 to 2 */
		{ FPU_FAST_MUL, 0x7f000000, 0x3f800000 },	/* field 254 */
		{ FPU_FAST_MUL, 0x7f7fffff, 0x3f800000 },	/* largest */
		{ FPU_FAST_MUL, 0x7f7fffff, 0x3f800001 },	/* overflows */
		{ FPU_FAST_MUL, 0x7f000000, 0x40000000 },	/* field 255 */
		{ FPU_FAST_NEG_MUL, 0x01000000, 0x3f800000 },
		{ FPU_FAST_NEG_MUL, 0x7f000000, 0x3f800000 },
		{ FPU_FAST_NEG_MUL, 0x00800000, 0x3f000000 },	/* field 0 */
		/* Sums with result fields 1, 2, 254 and 255. */
		{ FPU_FAST_ADD, 0x00800000, 0x00800000 },	/* field 2 */
		{ FPU_FAST_SUB, 0x01000000, 0x00800000 },	/* field 1 */
		{ FPU_FAST_SUB, 0x01000001, 0x00800000 },	/* field 1 */
		{ FPU_FAST_ADD, 0x7f000000, 0x7e800000 },	/* field 254 */
		{ FPU_FAST_ADD, 0x7f7fffff, 0x73000000 },	/* rounds up */
		{ FPU_FAST_ADD, 0x7f7fffff, 0x72ffffff },	/* stays */
		{ FPU_FAST_ADD, 0x7f000000, 0x7f000000 },	/* field 255 */
		/* Cancellations, large and small. */
		{ FPU_FAST_ADD, 0x7e400001, 0xfe400000 },	/* exact */
		{ FPU_FAST_SUB, 0x7e400001, 0x7e400000 },
		{ FPU_FAST_SUB, 0x01400001, 0x01400000 },	/* tiny */
		{ FPU_FAST_SUB, 0x3f800000, 0x3f800000 },	/* zero */
		/* Spreads of 28 and 29, exact and not. */
		{ FPU_FAST_ADD, 0x4f800000, 0x41800000 },	/* 28, exact */
		{ FPU_FAST_ADD, 0x4f800000, 0x41000000 },	/* 29 */
		{ FPU_FAST_ADD, 0x4f800000, 0x41c00000 },	/* 28, rounds */
		/* Operands at the operand edges. */
		{ FPU_FAST_ADD, 0x00000000, 0x3f800000 },	/* zero */
		{ FPU_FAST_ADD, 0x00000001, 0x3f800000 },	/* denormal */
		{ FPU_FAST_ADD, 0x7f800000, 0x3f800000 },	/* infinity */
		{ FPU_FAST_ADD, 0x7fc00000, 0x3f800000 },	/* NaN */
		{ FPU_FAST_MUL, 0x3f800000, 0x007fffff },	/* denormal */
		{ FPU_FAST_MUL, 0x3f800000, 0x7f800001 },	/* NaN */
	};
	coverage_t coverage;

	if (!cm2_fpenv_available()) {
		printf("    skipped: the host has no floating-point "
		    "environment the fast path can set\n");
		return;
	}
	memset(&coverage, 0, sizeof(coverage));
	for (size_t i = 0; i < CM2_NITEMS(lanes); i++) {
		uint32_t a[FPU_FAST_LANES], b[FPU_FAST_LANES];

		/*
		 * The lane in every position of a block whose other lanes
		 * are in the domain (1 + 1), so a lane's claim cannot leak
		 * into its neighbours'.
		 */
		for (uint32_t j = 0; j < FPU_FAST_LANES; j++) {
			a[j] = 0x3f800000;
			b[j] = 0x3f800000;
		}
		a[i % FPU_FAST_LANES] = lanes[i].a;
		b[i % FPU_FAST_LANES] = lanes[i].b;
		check_block(context, lanes[i].op, a, b, FPU_FAST_LANES,
		    &coverage);
		/* And alone, in a block of one. */
		check_block(context, lanes[i].op, &lanes[i].a, &lanes[i].b, 1,
		    &coverage);
	}
}

/* The block sizes the kernel takes: none, part of a block, too many. */
static void
test_fast_counts(test_context_t *context)
{
	uint32_t a[FPU_FAST_LANES + 1], b[FPU_FAST_LANES + 1];
	uint32_t value[FPU_FAST_LANES + 1];
	bool inexact[FPU_FAST_LANES + 1];
	uint32_t expected;

	for (uint32_t j = 0; j <= FPU_FAST_LANES; j++) {
		a[j] = 0x3f800000;
		b[j] = 0x40000000;
	}
	expected = cm2_fpenv_available() ? 0x7f : 0;
	TEST_CHECK(context, fpu_fast_lanes(FPU_FAST_ADD, a, b, 0, value,
	    inexact) == 0, "an empty block claims lanes");
	TEST_CHECK(context, fpu_fast_lanes(FPU_FAST_ADD, a, b, 7, value,
	    inexact) == expected, "seven lanes are not claimed as seven");
	TEST_CHECK(context, fpu_fast_lanes(FPU_FAST_ADD, a, b,
	    FPU_FAST_LANES + 1, value, inexact) == 0,
	    "more than a block's lanes are claimed");
}

/*
 * The host environment, read and written whole: AArch64's FPCR and FPSR,
 * or x86-64's MXCSR. The test sets a distinctive one directly, since the
 * platform layer offers only the defined control word.
 */
typedef struct host_env {
	uint64_t	control;
	uint64_t	status;
} host_env_t;

#if defined(__aarch64__)

/* Round toward zero (RMode 3), FZ and DN; IOC, OFC and IXC raised. */
#define DISTINCT_CONTROL	(UINT64_C(3) << 22 | UINT64_C(1) << 24 | \
				 UINT64_C(1) << 25)
#define DISTINCT_STATUS		UINT64_C(0x15)

static void
read_env(host_env_t *env)
{
	__asm__ volatile("mrs %0, fpcr" : "=r"(env->control) : : "memory");
	__asm__ volatile("mrs %0, fpsr" : "=r"(env->status) : : "memory");
}

static void
write_env(const host_env_t *env)
{
	__asm__ volatile("msr fpcr, %0" : : "r"(env->control) : "memory");
	__asm__ volatile("msr fpsr, %0" : : "r"(env->status) : "memory");
}

#elif defined(__x86_64__)

/* Every exception masked, round toward zero, FTZ, DAZ; IE, OE, PE set. */
#define DISTINCT_CONTROL	(0x1f80u | 0x6000u | 0x8000u | 0x40u | \
				 0x01u | 0x08u | 0x20u)
#define DISTINCT_STATUS		0

static void
read_env(host_env_t *env)
{
	env->control = _mm_getcsr();
	env->status = 0;
}

static void
write_env(const host_env_t *env)
{
	_mm_setcsr((unsigned int)env->control);
}

#endif

#if defined(__aarch64__) || defined(__x86_64__)

/*
 * Invariant I8: under round toward zero with flushing on and flags
 * raised, the kernel still rounds to nearest even, and the program finds
 * its controls and flags as it left them, whether the block's lanes are
 * all in the domain, none are, or some are.
 */
static void
test_fast_host_environment(test_context_t *context)
{
	static const struct {
		const char	*name;
		uint32_t	outside_every;	/* 0: none outside */
	} blocks[] = {
		{ "inside", 0 },
		{ "outside", 1 },
		{ "mixed", 3 },
	};
	const host_env_t distinct = { DISTINCT_CONTROL, DISTINCT_STATUS };
	host_env_t saved;

	read_env(&saved);
	for (size_t i = 0; i < CM2_NITEMS(blocks); i++) {
		uint32_t a[FPU_FAST_LANES], b[FPU_FAST_LANES];
		uint32_t value[FPU_FAST_LANES], in_domain;
		bool inexact[FPU_FAST_LANES];
		host_env_t after;

		for (uint32_t j = 0; j < FPU_FAST_LANES; j++) {
			bool outside = blocks[i].outside_every != 0 &&
			    j % blocks[i].outside_every == 0;

			/* 1 + (1 + 2^-23 j / 3): inexact, rounding up. */
			a[j] = 0x3f800000;
			b[j] = 0x3f800000 + 3 * j + 2;
			if (outside)
				b[j] = 0x00000001 + j;	/* denormal */
		}
		write_env(&distinct);
		in_domain = fpu_fast_lanes(FPU_FAST_ADD, a, b, FPU_FAST_LANES,
		    value, inexact);
		read_env(&after);
		write_env(&saved);

		TEST_CHECK(context, after.control == distinct.control &&
		    after.status == distinct.status,
		    "%s: the environment came back as %llx %llx, not %llx "
		    "%llx", blocks[i].name,
		    (unsigned long long)after.control,
		    (unsigned long long)after.status,
		    (unsigned long long)distinct.control,
		    (unsigned long long)distinct.status);
		for (uint32_t j = 0; j < FPU_FAST_LANES; j++) {
			w32_operands_t in = { .a = a[j], .b = b[j] };
			w32_outcome_t reference;
			bool outside = blocks[i].outside_every != 0 &&
			    j % blocks[i].outside_every == 0;

			TEST_CHECK(context, ((in_domain >> j & 1) != 0) ==
			    !outside, "%s lane %u: claimed %u", blocks[i].name,
			    j, in_domain >> j & 1);
			if (outside)
				continue;
			w32_arith(W32_FADD, &in, &reference);
			TEST_CHECK(context, value[j] == reference.value,
			    "%s lane %u: %08x, rounded to nearest %08x",
			    blocks[i].name, j, value[j], reference.value);
		}
	}
}

#else

static void
test_fast_host_environment(test_context_t *context CM2_UNUSED)
{
	printf("    skipped: no host environment test for this "
	    "architecture\n");
}

#endif

static const test_case_t cases[] = {
	TEST_CASE(test_fast_domain_edges),
	TEST_CASE(test_fast_named_edges),
	TEST_CASE(test_fast_counts),
	TEST_CASE(test_fast_host_environment),
};

int
main(void)
{
	return (test_main("fpu_fast", cases, CM2_NITEMS(cases)));
}

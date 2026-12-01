/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Checks the double rounding docs/design-fpu.md 6.3 relies on:
 * an operation on single-precision operands, computed in double
 * precision under SoftFloat's round-to-odd mode and then rounded to
 * single precision to nearest even, equals the correctly rounded single
 * result. The host's own single-precision add, multiply and fused
 * multiply-add, under the default floating-point controls, give the
 * correctly rounded result to compare with. Only results that are
 * normal are compared: the WTL3132 flushes the others, and the claim is
 * about the significand, not the exponent range.
 *
 * Each case is also computed with the double-precision step rounded to
 * nearest even instead of to odd, as a control. For add and multiply
 * that control is exact too, since a double's 53 bits are at least
 * 2 x 24 + 2; only the fused multiply-add can tell the two intermediate
 * roundings apart. The random operands rarely land where they differ,
 * so a constructed set puts the exact multiply-add result within half a
 * double ulp of a single-precision midpoint without lying on it (see
 * run_midpoints()).
 *
 * The program exits with status 1 when rounding to odd differs from the
 * host anywhere, and also when the check could not have failed: an
 * operation with no compared case, an add or multiply whose
 * round-to-nearest control differs, or a constructed set that is empty
 * or in which rounding to nearest does not differ in exactly the cases
 * built to make it differ. It names such a control failure on standard
 * error, so a passing run's output is the counts alone.
 *
 * It is a measurement for docs/host-measurements.md 9, not part of the
 * build. Build SoftFloat with `make build/default/libsoftfloat.a`, then,
 * from the tree's root, with OUT a scratch directory outside the tree:
 *
 *	cc -std=c17 -O2 -Wall -Wextra -ffp-contract=off -I src \
 *	    -o "$OUT/odd-rounding" research/sprint-fpu/odd-rounding.c \
 *	    build/default/libsoftfloat.a && "$OUT/odd-rounding"
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fpu/softfloat_cm2.h"

#define TRIALS		20000000
#define OPERATIONS	3		/* add, multiply, multiply-add */

/* xorshift64, so every run sees the same operands. */
static uint64_t random_state = 0x9e3779b97f4a7c15ull;

static uint64_t
next_random(void)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 7;
	random_state ^= random_state << 17;
	return (random_state);
}

/* A normal single of random sign and fraction, exponent field lo to hi. */
static uint32_t
random_normal(uint32_t lo, uint32_t hi)
{
	uint64_t x = next_random();

	return (((uint32_t)x & 0x807fffffu) |
	    ((lo + (uint32_t)(x >> 32) % (hi - lo + 1)) << 23));
}

static float
as_float(uint32_t bits)
{
	float f;

	memcpy(&f, &bits, sizeof(f));
	return (f);
}

static uint32_t
as_bits(float f)
{
	uint32_t bits;

	memcpy(&bits, &f, sizeof(bits));
	return (bits);
}

static int
is_normal_result(uint32_t bits)
{
	uint32_t e = (bits >> 23) & 0xffu;

	return (e != 0 && e != 0xffu);
}

/* The double-precision intermediate, rounded to nearest even in single. */
static uint32_t
narrow(float64_t wide)
{
	softfloat_roundingMode = softfloat_round_near_even;
	return (f64_to_f32(wide).v);
}

/*
 * One operation computed in double precision under mode, the
 * intermediate rounding, then rounded to single. The product of two
 * singles is exact in double precision, so only the add of a
 * multiply-add rounds.
 */
static uint32_t
wide_op(int op, uint32_t a, uint32_t b, uint32_t c, uint_fast8_t mode)
{
	float32_t fa = { a }, fb = { b }, fc = { c };
	float64_t wide;

	softfloat_roundingMode = mode;
	switch (op) {
	case 0:
		wide = f64_add(f32_to_f64(fa), f32_to_f64(fb));
		break;
	case 1:
		wide = f64_mul(f32_to_f64(fa), f32_to_f64(fb));
		break;
	default:
		wide = f64_mul(f32_to_f64(fa), f32_to_f64(fb));
		wide = f64_add(wide, f32_to_f64(fc));
		break;
	}
	return (narrow(wide));
}

/* The correctly rounded single result, from the host. */
static uint32_t
host_op(int op, uint32_t a, uint32_t b, uint32_t c)
{
	switch (op) {
	case 0:
		return (as_bits(as_float(a) + as_float(b)));
	case 1:
		return (as_bits(as_float(a) * as_float(b)));
	default:
		return (as_bits(fmaf(as_float(a), as_float(b), as_float(c))));
	}
}

/*
 * Runs the random cases and returns the number of failed expectations:
 * an operation whose odd-rounded result differs from the host's, an
 * operation with no compared case, and an add or multiply whose control
 * differs, since rounding those to nearest in double precision is exact
 * too.
 */
static uint64_t
run_random(void)
{
	static const char *const names[OPERATIONS] = {
		"add", "mul", "mul-add"
	};
	uint64_t compared[OPERATIONS] = { 0 };
	uint64_t odd_differ[OPERATIONS] = { 0 };
	uint64_t near_differ[OPERATIONS] = { 0 };
	uint64_t failures = 0;

	for (long t = 0; t < TRIALS; t++) {
		/*
		 * Half the trials use operands within 2^30 of each other, so
		 * that sums cancel and land near ties; half use the full
		 * normal range.
		 */
		uint32_t lo = (t & 1) ? 1 : 112, hi = (t & 1) ? 254 : 142;
		uint32_t a = random_normal(lo, hi), b = random_normal(lo, hi);
		uint32_t c = random_normal(lo, hi);

		for (int op = 0; op < OPERATIONS; op++) {
			uint32_t host = host_op(op, a, b, c);

			if (!is_normal_result(host))
				continue;
			compared[op]++;
			odd_differ[op] += wide_op(op, a, b, c,
			    softfloat_round_odd) != host;
			near_differ[op] += wide_op(op, a, b, c,
			    softfloat_round_near_even) != host;
		}
	}
	for (int op = 0; op < OPERATIONS; op++)
		printf("random %-7s compared %llu, differ: odd %llu, "
		    "nearest %llu\n", names[op],
		    (unsigned long long)compared[op],
		    (unsigned long long)odd_differ[op],
		    (unsigned long long)near_differ[op]);
	for (int op = 0; op < OPERATIONS; op++) {
		if (compared[op] == 0) {
			fprintf(stderr, "odd-rounding: no random %s case was "
			    "compared\n", names[op]);
			failures++;
		}
		failures += odd_differ[op] != 0;
	}
	if (near_differ[0] != 0 || near_differ[1] != 0) {
		fprintf(stderr, "odd-rounding: the round-to-nearest control "
		    "differs for add or multiply\n");
		failures++;
	}
	return (failures);
}

/*
 * The constructed multiply-add cases. With M a 24-bit significand, c is
 * M x 2^(k-23), and a and b, with 24-bit significands A and B, give
 * a x b = A x B x 2^(k-71). For A x B = 2^47 + T with 0 < |T| < 2^18,
 * the exact a x b + c is the midpoint between M and M + 1 in units of
 * 2^(k-23), plus T x 2^(k-71), less than half a double ulp of c from the
 * midpoint. Rounding that to nearest in double precision lands on the
 * midpoint, and then nearest even picks the even neighbor, which is the
 * wrong one when M is even and T > 0, or M is odd and T < 0. Rounding to
 * odd keeps the result off the midpoint. Each pair (A, B) is tried with
 * an even and an odd M and a random sign and scale. Below, sa, sb and m
 * hold A, B and M.
 *
 * Returns the number of failed expectations: rounding to odd differing
 * from the host, SoftFloat's f32_mulAdd differing from the host, and a
 * set that cannot test the round-to-odd step, because it has no case
 * built to differ or because rounding to nearest does not differ in
 * exactly those cases.
 */
static uint64_t
run_midpoints(void)
{
	const uint64_t half_ulp_bound = 1ULL << 18;
	const uint64_t target = 1ULL << 47;
	uint64_t cases = 0, odd_differ = 0, near_differ = 0;
	uint64_t designed = 0, designed_near = 0, oracle_differ = 0;
	uint64_t failures = 0;

	for (uint64_t sa = 1ULL << 23; sa < 1ULL << 24; sa++) {
		uint64_t up = (target + sa - 1) / sa, down = target / sa;
		uint64_t pairs[2][2] = { { up, 1 }, { down, 0 } };

		for (int p = 0; p < 2; p++) {
			uint64_t sb = pairs[p][0], above = pairs[p][1];
			uint64_t product = sa * sb;
			uint64_t distance = above ? product - target :
			    target - product;

			if (sb < 1ULL << 23 || sb >= 1ULL << 24 || distance == 0 ||
			    distance >= half_ulp_bound)
				continue;
			for (uint64_t parity = 0; parity < 2; parity++) {
				uint64_t x = next_random();
				uint32_t sign = (uint32_t)(x & 1) << 31;
				int k = (int)((x >> 1) % 201) - 100;
				uint32_t m = (uint32_t)((((x >> 9) &
				    0x7fffffu) | 0x800000u) & ~1u) | parity;
				uint32_t a = sign | (uint32_t)(127 + k - 12) <<
				    23 | (uint32_t)(sa - (1ULL << 23));
				uint32_t b = (uint32_t)(127 - 13) << 23 |
				    (uint32_t)(sb - (1ULL << 23));
				uint32_t c = sign | (uint32_t)(127 + k) << 23 |
				    (m - 0x800000u);
				uint32_t host = host_op(2, a, b, c);
				uint32_t near = wide_op(2, a, b, c,
				    softfloat_round_near_even);
				float32_t fa = { a }, fb = { b }, fc = { c };

				cases++;
				odd_differ += wide_op(2, a, b, c,
				    softfloat_round_odd) != host;
				near_differ += near != host;
				if (parity != above) {
					designed++;
					designed_near += near != host;
				}
				softfloat_roundingMode =
				    softfloat_round_near_even;
				oracle_differ += f32_mulAdd(fa, fb, fc).v != host;
			}
		}
	}
	printf("midpoint mul-add cases %llu, differ: odd %llu, nearest %llu; "
	    "where nearest should fail %llu, it does %llu; SoftFloat "
	    "f32_mulAdd differs from the host %llu\n",
	    (unsigned long long)cases, (unsigned long long)odd_differ,
	    (unsigned long long)near_differ, (unsigned long long)designed,
	    (unsigned long long)designed_near,
	    (unsigned long long)oracle_differ);
	if (designed == 0 || designed_near != designed ||
	    near_differ != designed) {
		fprintf(stderr, "odd-rounding: the round-to-nearest control "
		    "does not differ in exactly the midpoint cases built to "
		    "make it differ\n");
		failures++;
	}
	return (failures + (odd_differ != 0) + (oracle_differ != 0));
}

/*
 * Fails when rounding to odd ever differs, when the two oracles do, or
 * when a control shows that the check could not have failed.
 */
int
main(void)
{
	uint64_t failures = run_random();

	failures += run_midpoints();
	return (failures != 0);
}

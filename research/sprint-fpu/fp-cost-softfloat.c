/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The SoftFloat half of fp-cost.c: one single-precision operation per
 * node, called as an FPU wrapper calls it, with the rounding mode set
 * and the flags cleared and read around every operation. SoftFloat's
 * float32_t and <arm_neon.h>'s float32_t are different types with one
 * name, so this half cannot share a translation unit with the NEON
 * kernels. See fp-cost.c for how to build and run both.
 */

#include <stdint.h>

#include "fpu/softfloat_cm2.h"

#include "fp-cost.h"

void
softfloat_add_nodes(void)
{
	for (int n = 0; n < COST_NODES; n++) {
		float32_t a = { cost_a[n] }, b = { cost_b[n] };

		softfloat_roundingMode = softfloat_round_near_even;
		softfloat_exceptionFlags = 0;
		cost_r[n] = f32_add(a, b).v;
		cost_flags[n] = softfloat_exceptionFlags;
	}
}

void
softfloat_mul_nodes(void)
{
	for (int n = 0; n < COST_NODES; n++) {
		float32_t a = { cost_a[n] }, b = { cost_b[n] };

		softfloat_roundingMode = softfloat_round_near_even;
		softfloat_exceptionFlags = 0;
		cost_r[n] = f32_mul(a, b).v;
		cost_flags[n] = softfloat_exceptionFlags;
	}
}

void
softfloat_mul_add_nodes(void)
{
	for (int n = 0; n < COST_NODES; n++) {
		float32_t a = { cost_a[n] }, b = { cost_b[n] };
		float32_t c = { cost_c[n] };

		softfloat_roundingMode = softfloat_round_near_even;
		softfloat_exceptionFlags = 0;
		cost_r[n] = f32_mulAdd(a, b, c).v;
		cost_flags[n] = softfloat_exceptionFlags;
	}
}

/*
 * The shape of the WTL3132 reference path of design-fpu.md 6.3:
 * the operands widened to double precision, the operation rounded to
 * odd, then rounded to single precision, with no range handling.
 */
void
softfloat_odd_add_nodes(void)
{
	for (int n = 0; n < COST_NODES; n++) {
		float32_t a = { cost_a[n] }, b = { cost_b[n] };
		float64_t wide;

		softfloat_exceptionFlags = 0;
		softfloat_roundingMode = softfloat_round_odd;
		wide = f64_add(f32_to_f64(a), f32_to_f64(b));
		softfloat_roundingMode = softfloat_round_near_even;
		cost_r[n] = f64_to_f32(wide).v;
		cost_flags[n] = softfloat_exceptionFlags;
	}
}

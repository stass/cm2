/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * How the primary host's floating-point controls (AArch64 FPCR) treat
 * the single-precision cases docs/design-fpu.md 6.4 must place
 * inside or outside the host fast path: a product whose exact value
 * lies just below the smallest normal number 2^-126 and rounds up to
 * it, which tells whether the host judges tininess before or after
 * rounding; a denormal input; the sign of a flushed result; and a sum
 * whose exact value is tiny. Each case runs under five settings of FZ
 * (flush to zero) and of FEAT_AFP's AH (alternate handling) and FIZ
 * (flush input denormals): none of them (the default), FZ, FZ with AH,
 * FZ with AH and FIZ, and AH alone. The probe reads FPCR back after each
 * write and prints it, so a bit the host does not implement shows as
 * clear.
 *
 * It is a measurement for docs/host-measurements.md 9, not part of the
 * build. Compile and run it by hand on an AArch64 host, from the tree's
 * root:
 *
 *	cc -std=c17 -O2 -Wall -Wextra -o "$TMPDIR/fpcr-tininess" \
 *	    research/sprint-fpu/fpcr-tininess.c && "$TMPDIR/fpcr-tininess"
 *
 * The operations go through inline assembly, so the compiler can
 * neither fold them nor move them across the control writes.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if !defined(__aarch64__)
#error "fpcr-tininess.c reads and writes AArch64 FPCR and FPSR"
#endif

#define FPCR_FIZ	(1ULL << 0)	/* FEAT_AFP: flush input denormals */
#define FPCR_AH		(1ULL << 1)	/* FEAT_AFP: alternate handling */
#define FPCR_FZ		(1ULL << 24)	/* flush to zero */
#define FPCR_TESTED	(FPCR_FIZ | FPCR_AH | FPCR_FZ)

#define FPSR_UFC	(1ULL << 3)	/* underflow */
#define FPSR_IXC	(1ULL << 4)	/* inexact */
#define FPSR_IDC	(1ULL << 7)	/* input denormal */

static uint64_t
fpcr_get(void)
{
	uint64_t value;

	__asm__ volatile("mrs %0, fpcr" : "=r"(value));
	return (value);
}

static void
fpcr_set(uint64_t value)
{
	__asm__ volatile("msr fpcr, %0" : : "r"(value));
}

static uint64_t
fpsr_take(void)
{
	uint64_t value;

	__asm__ volatile("mrs %0, fpsr\n\tmsr fpsr, xzr" : "=r"(value));
	return (value);
}

static uint32_t
bits_of(float value)
{
	uint32_t bits;

	memcpy(&bits, &value, sizeof(bits));
	return (bits);
}

static float
float_of(uint32_t bits)
{
	float value;

	memcpy(&value, &bits, sizeof(value));
	return (value);
}

static float
host_mul(float a, float b)
{
	float r;

	__asm__ volatile("fmul %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b));
	return (r);
}

static float
host_add(float a, float b)
{
	float r;

	__asm__ volatile("fadd %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b));
	return (r);
}

/* One result and the flags it raised. */
typedef struct outcome {
	uint32_t	bits;
	uint64_t	fpsr;
} outcome_t;

static void
run_controls(const char *name, uint64_t controls)
{
	/* a * b = (2^25 - 1) * 2^-151 = 2^-126 * (1 - 2^-25), exactly. */
	const float a = 18631.0f * 0x1p-77f;
	const float b = 1801.0f * 0x1p-74f;
	const float denormal = float_of(0x00400000);	/* 2^-127 */
	/* 1.5 * 2^-126 - 1.25 * 2^-126 = 2^-128 exactly. */
	const float c = 1.5f * 0x1p-126f;
	const float d = -1.25f * 0x1p-126f;
	uint64_t saved = fpcr_get(), applied;
	outcome_t near_min, scaled, negative, tiny_sum;

	fpcr_set((saved & ~FPCR_TESTED) | controls);
	applied = fpcr_get();
	fpsr_take();
	near_min.bits = bits_of(host_mul(a, b));
	near_min.fpsr = fpsr_take();
	scaled.bits = bits_of(host_mul(denormal, 4.0f));
	scaled.fpsr = fpsr_take();
	negative.bits = bits_of(host_mul(-a, b));
	negative.fpsr = fpsr_take();
	tiny_sum.bits = bits_of(host_add(c, d));
	tiny_sum.fpsr = fpsr_take();
	fpcr_set(saved);

	printf("%-10s FPCR=0x%llx a*b=0x%08x UFC=%d IXC=%d | "
	    "2^-127*4=0x%08x IDC=%d | -a*b=0x%08x | "
	    "tiny sum=0x%08x UFC=%d IXC=%d\n", name,
	    (unsigned long long)applied,
	    near_min.bits, (near_min.fpsr & FPSR_UFC) != 0,
	    (near_min.fpsr & FPSR_IXC) != 0, scaled.bits,
	    (scaled.fpsr & FPSR_IDC) != 0, negative.bits, tiny_sum.bits,
	    (tiny_sum.fpsr & FPSR_UFC) != 0, (tiny_sum.fpsr & FPSR_IXC) != 0);
}

int
main(void)
{
	printf("FPCR at start 0x%llx\n", (unsigned long long)fpcr_get());
	run_controls("default", 0);
	run_controls("FZ", FPCR_FZ);
	run_controls("FZ+AH", FPCR_FZ | FPCR_AH);
	run_controls("FZ+AH+FIZ", FPCR_FZ | FPCR_AH | FPCR_FIZ);
	run_controls("AH", FPCR_AH);
	return (0);
}

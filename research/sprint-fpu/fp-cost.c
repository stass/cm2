/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The per-node costs docs/design-sprint-fpu.md 12 and docs/design-fpu.md
 * 12 build their cost models on, measured on one thread of the primary
 * host for COST_NODES nodes (2,048, a 65,536-processor machine, unless
 * the build overrides it):
 *
 * - one single-precision operation per node through Berkeley SoftFloat
 *   3e as an FPU wrapper calls it (fp-cost-softfloat.c), and through
 *   the shape of the WTL3132 reference path, rounded to odd in double
 *   precision and then to single;
 * - the same operation on the host's scalar unit with the flags register
 *   cleared and read around every operation, and on 4-lane NEON with
 *   the flags read once per vector or not at all;
 * - the host fast path's shape: NEON with each lane's operands and
 *   result classified, the lanes outside the domain counted, and the
 *   condition flag derived from the value;
 * - a transposer's column read on the reference path (32 shifts per
 *   node), a whole transposer's 32 x 32 bit transpose with nodes in NEON
 *   lanes (the column cache's fill), and one row written in every node
 *   by a uniform pointer, each in two layouts of the transposers: row-plane
 *   major, rows[r][n] for every node n of the machine, and block-major,
 *   rows[b][r][j] for node 32b + j, each 1,024-processor block's
 *   transposer one contiguous 4 KiB.
 *
 * It is a measurement for docs/host-measurements.md 9, not part of the
 * build. Build SoftFloat with `make build/default/libsoftfloat.a`, then,
 * from the tree's root, with OUT a scratch directory outside the tree:
 *
 *	cc -std=c17 -O2 -Wall -Wextra -I src -I research/sprint-fpu \
 *	    -o "$OUT/fp-cost" research/sprint-fpu/fp-cost.c \
 *	    research/sprint-fpu/fp-cost-softfloat.c \
 *	    build/default/libsoftfloat.a && "$OUT/fp-cost"
 *
 * and again with -DCOST_NODES=256 for an 8,192-processor machine. Each
 * kernel runs REPS times per trial; the best of five trials is reported.
 */

#if !defined(__aarch64__)
#error "fp-cost.c times NEON kernels and needs an AArch64 host"
#endif

#include <arm_neon.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fp-cost.h"

#define REPS	4000

uint32_t	cost_a[COST_NODES], cost_b[COST_NODES], cost_c[COST_NODES];
uint32_t	cost_r[COST_NODES];
uint8_t		cost_flags[COST_NODES];

/* A transposer of every node, row-plane major: rows[r][n] is node n's row r. */
static uint32_t	rows[32][COST_NODES];
static uint32_t	cols[32][COST_NODES];
static uint32_t	row_source[COST_NODES];

/* The same transposer, block-major: rows_block[b][r][j] is node 32b + j's. */
#define COST_BLOCKS	(COST_NODES / 32)
static uint32_t	rows_block[COST_BLOCKS][32][32];
static uint32_t	cols_block[COST_BLOCKS][32][32];
static uint32_t	misses;

static uint64_t
now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
	return ((uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec);
}

/* xorshift32, so every run sees the same operands. */
static uint32_t random_state = 0x12345678u;

static uint32_t
next_random(void)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 17;
	random_state ^= random_state << 5;
	return (random_state);
}

/* An operand of random sign and fraction, exponent field 100 to 155. */
static uint32_t
random_operand(void)
{
	uint32_t x = next_random();

	return ((x & 0x807fffffu) | ((100u + (x >> 23) % 56u) << 23));
}

static void
host_scalar_add_flags(void)
{
	for (int n = 0; n < COST_NODES; n++) {
		float a, b, r;
		uint64_t fpsr;

		memcpy(&a, &cost_a[n], sizeof(a));
		memcpy(&b, &cost_b[n], sizeof(b));
		__asm__ volatile("msr fpsr, xzr\n\t"
		    "fadd %s0, %s2, %s3\n\t"
		    "mrs %1, fpsr" : "=&w"(r), "=r"(fpsr) : "w"(a), "w"(b));
		memcpy(&cost_r[n], &r, sizeof(r));
		cost_flags[n] = (uint8_t)fpsr;
	}
}

static void
neon_add_flags_per_vector(void)
{
	for (int n = 0; n < COST_NODES; n += 4) {
		float32x4_t a = vreinterpretq_f32_u32(vld1q_u32(&cost_a[n]));
		float32x4_t b = vreinterpretq_f32_u32(vld1q_u32(&cost_b[n]));
		float32x4_t r;
		uint64_t fpsr;

		__asm__ volatile("msr fpsr, xzr\n\t"
		    "fadd %0.4s, %2.4s, %3.4s\n\t"
		    "mrs %1, fpsr" : "=&w"(r), "=r"(fpsr) : "w"(a), "w"(b));
		vst1q_u32(&cost_r[n], vreinterpretq_u32_f32(r));
		cost_flags[n] = (uint8_t)fpsr;
	}
}

static void
neon_add_plain(void)
{
	for (int n = 0; n < COST_NODES; n += 4) {
		float32x4_t a = vreinterpretq_f32_u32(vld1q_u32(&cost_a[n]));
		float32x4_t b = vreinterpretq_f32_u32(vld1q_u32(&cost_b[n]));

		vst1q_u32(&cost_r[n],
		    vreinterpretq_u32_f32(vaddq_f32(a, b)));
	}
}

/* The exponent field of each lane. */
static uint32x4_t
exponent_field(uint32x4_t bits)
{
	return (vandq_u32(vshrq_n_u32(bits, 23), vdupq_n_u32(0xff)));
}

/*
 * The fast path's shape: a lane is in the domain when both operands have
 * an exponent field of 1 to 254 and the result one of 2 to 254. The
 * result is stored for every lane, the lanes outside are counted for the
 * reference, and the condition flag (result <= 0) is the sign bit.
 */
static void
neon_add_domain(void)
{
	const uint32x4_t one = vdupq_n_u32(1), two = vdupq_n_u32(2);
	uint32x4_t outside = vdupq_n_u32(0);

	for (int n = 0; n < COST_NODES; n += 4) {
		uint32x4_t ua = vld1q_u32(&cost_a[n]);
		uint32x4_t ub = vld1q_u32(&cost_b[n]);
		uint32x4_t ur = vreinterpretq_u32_f32(vaddq_f32(
		    vreinterpretq_f32_u32(ua), vreinterpretq_f32_u32(ub)));
		uint32x4_t in = vandq_u32(
		    vcltq_u32(vsubq_u32(exponent_field(ua), one),
		    vdupq_n_u32(254)),
		    vcltq_u32(vsubq_u32(exponent_field(ub), one),
		    vdupq_n_u32(254)));
		uint16x4_t condition;

		in = vandq_u32(in, vcltq_u32(vsubq_u32(exponent_field(ur),
		    two), vdupq_n_u32(253)));
		vst1q_u32(&cost_r[n], ur);
		condition = vmovn_u32(vshrq_n_u32(ur, 31));
		cost_flags[n] = (uint8_t)vget_lane_u16(condition, 0);
		cost_flags[n + 1] = (uint8_t)vget_lane_u16(condition, 1);
		cost_flags[n + 2] = (uint8_t)vget_lane_u16(condition, 2);
		cost_flags[n + 3] = (uint8_t)vget_lane_u16(condition, 3);
		outside = vaddq_u32(outside, vshrq_n_u32(vmvnq_u32(in), 31));
	}
	misses += vaddvq_u32(outside);
}

/* Column p of every node's transposer, bit r from row r: the reference. */
static void
column_reference(int p)
{
	for (int n = 0; n < COST_NODES; n++) {
		uint32_t word = 0;

		for (int r = 0; r < 32; r++)
			word |= ((rows[r][n] >> p) & 1u) << r;
		cost_r[n] = word;
	}
}

static void
column_reference_p7(void)
{
	column_reference(7);
}

/*
 * One stage of the 32 x 32 bit transpose, each NEON lane one node's
 * matrix: swap the j x j blocks off the diagonal of every 2j x 2j block.
 */
#define TRANSPOSE_STAGE(v, j, mask) do {				\
	const uint32x4_t m_ = vdupq_n_u32(mask);			\
	for (int k_ = 0; k_ < 32; k_ = (k_ + (j) + 1) & ~(j)) {		\
		uint32x4_t t_ = vandq_u32(veorq_u32(			\
		    vshrq_n_u32((v)[k_], (j)), (v)[k_ + (j)]), m_);	\
		(v)[k_] = veorq_u32((v)[k_], vshlq_n_u32(t_, (j)));	\
		(v)[k_ + (j)] = veorq_u32((v)[k_ + (j)], t_);		\
	}								\
} while (0)

/* Every column of every node: bit r of cols[c][n] is bit c of rows[r][n]. */
static void
transpose_all(void)
{
	for (int n = 0; n < COST_NODES; n += 4) {
		uint32x4_t v[32];

		for (int r = 0; r < 32; r++)
			v[r] = vld1q_u32(&rows[r][n]);
		TRANSPOSE_STAGE(v, 16, 0x0000ffffu);
		TRANSPOSE_STAGE(v, 8, 0x00ff00ffu);
		TRANSPOSE_STAGE(v, 4, 0x0f0f0f0fu);
		TRANSPOSE_STAGE(v, 2, 0x33333333u);
		TRANSPOSE_STAGE(v, 1, 0x55555555u);
		for (int c = 0; c < 32; c++)
			vst1q_u32(&cols[c][n], v[c]);
	}
}

/* Row 9 written in every node from one plane: a uniform-pointer MB write. */
static void
row_copy(void)
{
	memcpy(rows[9], row_source, sizeof(row_source));
}

/* Column p of every node, block-major: the reference. */
static void
column_block_reference(int p)
{
	for (int b = 0; b < COST_BLOCKS; b++) {
		for (int j = 0; j < 32; j++) {
			uint32_t word = 0;

			for (int r = 0; r < 32; r++)
				word |= ((rows_block[b][r][j] >> p) & 1u) << r;
			cost_r[32 * b + j] = word;
		}
	}
}

static void
column_block_reference_p7(void)
{
	column_block_reference(7);
}

/* Every column of every node, block-major. */
static void
transpose_block_all(void)
{
	for (int b = 0; b < COST_BLOCKS; b++) {
		for (int j = 0; j < 32; j += 4) {
			uint32x4_t v[32];

			for (int r = 0; r < 32; r++)
				v[r] = vld1q_u32(&rows_block[b][r][j]);
			TRANSPOSE_STAGE(v, 16, 0x0000ffffu);
			TRANSPOSE_STAGE(v, 8, 0x00ff00ffu);
			TRANSPOSE_STAGE(v, 4, 0x0f0f0f0fu);
			TRANSPOSE_STAGE(v, 2, 0x33333333u);
			TRANSPOSE_STAGE(v, 1, 0x55555555u);
			for (int c = 0; c < 32; c++)
				vst1q_u32(&cols_block[b][c][j], v[c]);
		}
	}
}

/* Row 9 written in every node, block-major: one 128-byte copy per block. */
static void
row_copy_block(void)
{
	for (int b = 0; b < COST_BLOCKS; b++)
		memcpy(rows_block[b][9], &row_source[32 * b],
		    sizeof(rows_block[b][9]));
}

static void
measure(const char *name, void (*kernel)(void))
{
	uint64_t best = UINT64_MAX;

	for (int trial = 0; trial < 5; trial++) {
		uint64_t start = now_ns(), elapsed;

		for (int rep = 0; rep < REPS; rep++) {
			kernel();
			__asm__ volatile("" : : : "memory");
		}
		elapsed = now_ns() - start;
		if (elapsed < best)
			best = elapsed;
	}
	printf("%-30s %8.3f ns per node, %9.3f us per call\n", name,
	    (double)best / ((double)REPS * COST_NODES),
	    (double)best / (double)REPS / 1000.0);
}

/* The transposes must agree with the references before they are timed. */
static void
check_transpose(void)
{
	transpose_all();
	transpose_block_all();
	for (int c = 0; c < 32; c++) {
		column_reference(c);
		if (memcmp(cost_r, cols[c], sizeof(cost_r)) != 0) {
			fprintf(stderr, "transpose differs at column %d\n", c);
			exit(1);
		}
		column_block_reference(c);
		if (memcmp(cost_r, cols[c], sizeof(cost_r)) != 0) {
			fprintf(stderr, "block reference differs at "
			    "column %d\n", c);
			exit(1);
		}
		for (int n = 0; n < COST_NODES; n++) {
			if (cols_block[n / 32][c][n % 32] != cols[c][n]) {
				fprintf(stderr, "block transpose differs at "
				    "column %d\n", c);
				exit(1);
			}
		}
	}
}

int
main(void)
{
	uint32_t checksum = 0;

	for (int n = 0; n < COST_NODES; n++) {
		cost_a[n] = random_operand();
		cost_b[n] = random_operand();
		cost_c[n] = random_operand();
		row_source[n] = next_random();
		for (int r = 0; r < 32; r++) {
			rows[r][n] = next_random();
			rows_block[n / 32][r][n % 32] = rows[r][n];
		}
	}
	check_transpose();
	printf("nodes %d\n", COST_NODES);
	measure("softfloat f32_add", softfloat_add_nodes);
	measure("softfloat f32_mul", softfloat_mul_nodes);
	measure("softfloat f32_mulAdd", softfloat_mul_add_nodes);
	measure("softfloat odd f64 add to f32", softfloat_odd_add_nodes);
	measure("host scalar fadd + fpsr", host_scalar_add_flags);
	measure("neon fadd x4 + fpsr/vector", neon_add_flags_per_vector);
	measure("neon fadd x4, no flags", neon_add_plain);
	measure("neon fadd x4, domain + flag", neon_add_domain);
	measure("column read, reference", column_reference_p7);
	measure("transpose, all 32 columns", transpose_all);
	measure("row copy, uniform pointer", row_copy);
	measure("block: column read, reference", column_block_reference_p7);
	measure("block: transpose, all columns", transpose_block_all);
	measure("block: row copy, uniform", row_copy_block);
	for (int n = 0; n < COST_NODES; n++)
		checksum ^= cost_r[n] ^ cost_flags[n] ^ cols[n % 32][n] ^
		    cols_block[n / 32][n % 32][n % 32];
	printf("lanes outside the domain %u\n", misses);
	printf("checksum 0x%08x\n", checksum);
	return (0);
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Scratch probe for the packed engine's profile, outside the build and
 * make check (docs/host-measurements.md section 21): one thread's read,
 * write and copy bandwidth over buffers of 16 KiB to 256 MiB, to set
 * the engine's traffic against what one core moves. arm64 only, for
 * its NEON read loop. From the tree's root, with OUT the program's path:
 *
 *	cc -std=c17 -O2 -o OUT research/arrayprof/bw.c
 *	OUT
 *
 * It takes no input. For each size it allocates two buffers and runs
 * five trials of about 2 GiB of each operation: read, eight 128-bit XOR
 * accumulators over the source, a cache line per step; write, a store
 * loop over the destination; copy, memcpy from source to destination,
 * counted as its bytes read plus its bytes written. Each pass is kept
 * apart from the next by touch(), and each read pass feeds the volatile
 * sink, so the compiler can neither drop a pass nor hoist one out of its
 * repetition loop. It prints the best trial of each in GB/s (10^9 bytes
 * a second).
 */

#include <arm_neon.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t
now_ns(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
	return ((uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec);
}

static volatile uint64_t sink;

/*
 * A compiler barrier on the memory p points into: the compiler must assume
 * the empty asm reads and writes it, so the stores of a pass before it are
 * made and the loads of a pass after it are not moved above it.
 */
static inline void
touch(void *p)
{
	__asm__ volatile("" : : "r"(p) : "memory");
}

/* Eight 128-bit accumulators, 128 bytes (one cache line) per step. */
static uint64_t
read_pass(const uint64_t *p, size_t words)
{
	uint64x2_t acc[8];

	for (int k = 0; k < 8; k++)
		acc[k] = vdupq_n_u64(0);
	for (size_t i = 0; i < words; i += 16) {
		for (int k = 0; k < 8; k++)
			acc[k] = veorq_u64(acc[k], vld1q_u64(p + i + 2 * k));
	}
	for (int k = 1; k < 8; k++)
		acc[0] = veorq_u64(acc[0], acc[k]);
	return (vgetq_lane_u64(acc[0], 0) ^ vgetq_lane_u64(acc[0], 1));
}

static void
write_pass(uint64_t *p, size_t words, uint64_t v)
{
	for (size_t i = 0; i < words; i++)
		p[i] = v;
}

int
main(void)
{
	static const size_t sizes[] = { 16384, 65536, 262144, 1048576,
	    4194304, 16777216, 268435456 };

	printf("%10s %10s %10s %10s\n", "bytes", "read", "write", "copy");
	for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
		size_t bytes = sizes[s], words = bytes / 8;
		uint64_t *src = aligned_alloc(128, bytes);
		uint64_t *dst = aligned_alloc(128, bytes);
		size_t reps = ((size_t)2 << 30) / bytes;
		double best[3] = { 0, 0, 0 };

		if (src == NULL || dst == NULL)
			return (1);
		memset(src, 1, bytes);
		memset(dst, 2, bytes);
		for (int trial = 0; trial < 5; trial++) {
			uint64_t t0, t1;
			double gbs;

			t0 = now_ns();
			for (size_t r = 0; r < reps; r++) {
				touch(src);
				sink ^= read_pass(src, words);
			}
			t1 = now_ns();
			gbs = (double)bytes * reps / (double)(t1 - t0);
			if (gbs > best[0])
				best[0] = gbs;

			t0 = now_ns();
			for (size_t r = 0; r < reps; r++) {
				write_pass(dst, words, r);
				touch(dst);
			}
			t1 = now_ns();
			sink = dst[words / 2];
			gbs = (double)bytes * reps / (double)(t1 - t0);
			if (gbs > best[1])
				best[1] = gbs;

			t0 = now_ns();
			for (size_t r = 0; r < reps; r++) {
				memcpy(dst, src, bytes);
				src[r % words] ^= 1;
				touch(dst);
			}
			t1 = now_ns();
			sink = dst[words / 3];
			/* A copy reads and writes each byte: count both. */
			gbs = 2.0 * (double)bytes * reps / (double)(t1 - t0);
			if (gbs > best[2])
				best[2] = gbs;
		}
		printf("%10zu %10.1f %10.1f %10.1f\n", bytes, best[0], best[1],
		    best[2]);
		free(src);
		free(dst);
	}
	return (0);
}

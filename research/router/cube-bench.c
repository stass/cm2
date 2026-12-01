/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Scratch microbenchmark for the router's cost model, outside the build
 * and make check:
 *
 *	cc -std=c17 -O2 -g -o cube-bench cube-bench.c && ./cube-bench
 *
 * It times, at 4,096 chips: resolving the cube wires from per-chip 12-bit
 * drive words, a chip at a time and a dimension at a time, and checks that
 * the two agree; computing the per-chip masks of valid far ends; a rough
 * stand-in for the router's per-chip work in one ROUTE (the heart's
 * decision chain and shifts, not the injector, combiner or ejector); and
 * a stand-in for the wire output the sending chips read in one latching
 * bundle (the effective view and the twelve wire bits of every even chip).
 * Inputs are pseudo-random with a fixed seed. Output: one line per
 * workload, in microseconds per call, of wall time and of the thread's
 * CPU time; on a loaded host the two differ by the time the thread
 * waited for a core.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHIPS	4096
#define DIMS	12
#define ROWS	7

static uint16_t	value[CHIPS], driven[CHIPS];
static uint16_t	in_value[CHIPS], in_driven[CHIPS], in_conflict[CHIPS];
static uint8_t	section_of[CHIPS], group_of_section[4], clocked_section[4];

static double
now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (ts.tv_sec + ts.tv_nsec * 1e-9);
}

static double
cpu_now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
	return (ts.tv_sec + ts.tv_nsec * 1e-9);
}

/* Prints one workload's line: wall and CPU microseconds per call. */
static void
report(const char *what, double wall0, double cpu0, int calls)
{
	double wall = (now() - wall0) / calls * 1e6;
	double cpu = (cpu_now() - cpu0) / calls * 1e6;

	printf("%s: %.2f us wall, %.2f us cpu per call\n", what, wall, cpu);
}

/* The wire of chip c on dimension d joins c and c ^ (1 << d). */
static void
resolve(uint32_t chips)
{
	for (uint32_t c = 0; c < chips; c++) {
		uint32_t own_d = driven[c], own_v = value[c];
		uint32_t far_d = 0, far_v = 0;

		for (uint32_t d = 0; d < DIMS; d++) {
			uint32_t f = c ^ (1U << d);

			if (f < chips && clocked_section[section_of[f]] &&
			    group_of_section[section_of[f]] ==
			    group_of_section[section_of[c]]) {
				far_d |= driven[f] & (1U << d);
				far_v |= value[f] & (1U << d);
			}
		}
		in_driven[c] = (uint16_t)(own_d | far_d);
		in_conflict[c] = (uint16_t)(own_d & far_d);
		in_value[c] = (uint16_t)((own_v & own_d) | (far_v & far_d));
	}
}

/*
 * The same resolution a dimension at a time: for a fixed d, chip c's far
 * chip c ^ (1 << d) runs over contiguous blocks, so the loop vectorizes.
 * valid[c] holds, in bit d, whether chip c's far chip on d exists, is
 * clocked and lies in c's group; it changes only with the clocked mask
 * and the groups, so it is computed once per such change.
 */
static uint16_t	valid[CHIPS], far_d[CHIPS], far_v[CHIPS];

static void
compute_valid(uint32_t chips)
{
	for (uint32_t c = 0; c < chips; c++) {
		uint16_t v = 0;

		for (uint32_t d = 0; d < DIMS; d++) {
			uint32_t f = c ^ (1U << d);

			if (f < chips && clocked_section[section_of[f]] &&
			    group_of_section[section_of[f]] ==
			    group_of_section[section_of[c]])
				v |= (uint16_t)(1U << d);
		}
		valid[c] = v;
	}
}

static void
resolve_by_dimension(uint32_t chips)
{
	memset(far_d, 0, chips * sizeof(far_d[0]));
	memset(far_v, 0, chips * sizeof(far_v[0]));
	for (uint32_t d = 0; d < DIMS; d++) {
		uint32_t bit = 1U << d;

		if (bit >= chips)
			break;
		for (uint32_t c = 0; c < chips; c++) {
			far_d[c] |= (uint16_t)(driven[c ^ bit] & bit);
			far_v[c] |= (uint16_t)(value[c ^ bit] & bit);
		}
	}
	for (uint32_t c = 0; c < chips; c++) {
		uint32_t fd = far_d[c] & valid[c];

		in_driven[c] = (uint16_t)(driven[c] | fd);
		in_conflict[c] = (uint16_t)(driven[c] & fd);
		in_value[c] = (uint16_t)((value[c] & driven[c]) |
		    (far_v[c] & fd));
	}
}

/*
 * A rough stand-in for one router ROUTE per chip: for each of the 12
 * heart columns, shift the column's store and hold slices, run the
 * seven-row decision chain, and move one bit per row; then the
 * snarfifier's AND per row. The data are bit slices of 7 rows.
 */
static uint8_t	store[CHIPS][DIMS], hold[CHIPS][DIMS], dimreg[CHIPS][DIMS];
static uint8_t	msgp[CHIPS], snarf[CHIPS], desp[CHIPS], badw[CHIPS];
static uint16_t	dimension[CHIPS][DIMS];

static void
route(uint32_t chips, uint32_t cycle)
{
	for (uint32_t c = 0; c < chips; c++) {
		uint8_t carry = msgp[c];

		for (uint32_t d = 0; d < DIMS; d++) {
			uint8_t s = store[c][d], h = hold[c][d];
			uint32_t grant = !((badw[c] >> d) & 1), full = 1;
			uint16_t reg = 0;

			if (cycle == 2 * d + 1 || cycle == 61) {
				for (uint32_t r = 0; r < ROWS; r++) {
					uint32_t a = (s >> r) & 1;
					uint32_t m = (h >> r) & 1;
					uint32_t dp = (desp[c] >> r) & 1;
					uint32_t v = grant & ((a & m) | (dp & full));

					grant &= !v;
					full = full & m & !v;
					reg |= (uint16_t)((!v) << (2 * r));
					reg |= (uint16_t)(full << (2 * r + 1));
				}
				dimension[c][d] = reg;
			}
			store[c][d] = (uint8_t)((s << 1) | (carry & 1));
			hold[c][d] = s;
			carry = h >> 6;
			dimreg[c][d] ^= (uint8_t)reg;
		}
		snarf[c] &= (uint8_t)~(carry * 0x7f);
		msgp[c] = (uint8_t)(msgp[c] ^ snarf[c]);
	}
}

/*
 * A stand-in for the wire output in one latching bundle: every sending
 * chip, the even ones, builds its effective view (the five deferred
 * bytes, with the pending field's copies applied) and computes its twelve
 * wire bits from the S and H slices under the modes its last cycle gives:
 * per column, the OR over the valved rows of the column's output (S under
 * hold, H otherwise), complemented under release.
 */
static uint8_t	cell_s[CHIPS][DIMS], cell_h[CHIPS][DIMS], valve[CHIPS][DIMS];
static uint8_t	last_cycle[CHIPS], deferred[CHIPS][5], rbp[CHIPS], exit0[CHIPS];
static uint16_t	wire_out[CHIPS];

static void
wire_outputs(uint32_t chips, uint32_t pending)
{
	for (uint32_t c = 0; c < chips; c += 2) {
		uint8_t eff[5];
		uint32_t lc = last_cycle[c], w = 0;

		memcpy(eff, deferred[c], sizeof(eff));
		if (pending & 3)
			eff[0] = rbp[c];
		if (pending & 1)
			eff[1] = exit0[c];
		for (uint32_t d = 0; d < DIMS; d++) {
			uint32_t hold = lc >= 2 * d + 2 && lc <= 2 * d + 12;
			uint32_t release = lc == 2 * d + 13;
			uint32_t out = hold ? cell_s[c][d] : cell_h[c][d];

			if (release)
				out = ~out;
			w |= (uint32_t)((out & valve[c][d]) != 0) << d;
		}
		wire_out[c] = (uint16_t)(w ^ ((eff[0] ^ eff[1]) & 1));
	}
}

int
main(void)
{
	uint64_t sum = 0;
	int reps = 20000;

	srand(1);
	for (int c = 0; c < CHIPS; c++) {
		driven[c] = (uint16_t)((c & 1) ? 0 : 0xfff);
		value[c] = (uint16_t)(rand() & 0xfff);
		section_of[c] = (uint8_t)(c / 1024);
		msgp[c] = (uint8_t)(rand() & 0x7f);
		desp[c] = (uint8_t)(rand() & 0x7f);
		for (int d = 0; d < DIMS; d++) {
			store[c][d] = (uint8_t)(rand() & 0x7f);
			hold[c][d] = (uint8_t)(rand() & 0x7f);
		}
	}
	for (int c = 0; c < CHIPS; c++) {
		last_cycle[c] = (uint8_t)(rand() % 38);
		rbp[c] = (uint8_t)(rand() & 0xff);
		exit0[c] = (uint8_t)(rand() & 0x7f);
		for (int k = 0; k < 5; k++)
			deferred[c][k] = (uint8_t)(rand() & 0xff);
		for (int d = 0; d < DIMS; d++) {
			cell_s[c][d] = (uint8_t)(rand() & 0x7f);
			cell_h[c][d] = (uint8_t)(rand() & 0x7f);
			valve[c][d] = (uint8_t)(1U << (rand() % 8) & 0x7f);
		}
	}
	memset(group_of_section, 0, sizeof(group_of_section));
	memset(clocked_section, 1, sizeof(clocked_section));

	double t0 = now(), c0 = cpu_now();
	for (int r = 0; r < reps; r++) {
		value[r & (CHIPS - 1)] ^= 1;
		resolve(CHIPS);
		sum += in_value[r & (CHIPS - 1)];
	}
	report("per-chip cube resolve, 4096 chips", t0, c0, reps);

	uint16_t ref_v[CHIPS], ref_d[CHIPS], ref_c[CHIPS];

	memcpy(ref_v, in_value, sizeof(ref_v));
	memcpy(ref_d, in_driven, sizeof(ref_d));
	memcpy(ref_c, in_conflict, sizeof(ref_c));
	compute_valid(CHIPS);
	value[(reps - 1) & (CHIPS - 1)] ^= 0;
	resolve_by_dimension(CHIPS);
	printf("by-dimension result %s the per-chip result\n",
	    memcmp(ref_v, in_value, sizeof(ref_v)) == 0 &&
	    memcmp(ref_d, in_driven, sizeof(ref_d)) == 0 &&
	    memcmp(ref_c, in_conflict, sizeof(ref_c)) == 0 ?
	    "equals" : "DIFFERS FROM");
	t0 = now(), c0 = cpu_now();
	for (int r = 0; r < reps; r++) {
		value[r & (CHIPS - 1)] ^= 1;
		resolve_by_dimension(CHIPS);
		sum += in_value[r & (CHIPS - 1)];
	}
	report("by-dimension cube resolve, 4096 chips", t0, c0, reps);
	t0 = now(), c0 = cpu_now();
	for (int r = 0; r < 1000; r++)
		compute_valid(CHIPS);
	report("valid masks, 4096 chips", t0, c0, 1000);

	t0 = now(), c0 = cpu_now();
	for (int r = 0; r < reps / 4; r++) {
		route(CHIPS, (uint32_t)(r % 63));
		sum += msgp[r & (CHIPS - 1)];
	}
	report("router stand-in per ROUTE, 4096 chips", t0, c0, reps / 4);

	t0 = now(), c0 = cpu_now();
	for (int r = 0; r < reps; r++) {
		cell_s[r & (CHIPS - 1)][r % DIMS] ^= 1;
		wire_outputs(CHIPS, (uint32_t)(r & 3));
		sum += wire_out[(r * 2) & (CHIPS - 1)];
	}
	report("wire outputs of 2048 sending chips, one latching bundle", t0,
	    c0, reps);
	printf("checksum %llu\n", (unsigned long long)sum);
	return (0);
}

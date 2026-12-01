/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The packed engine's word operations. A packed word holds 64 processors,
 * processor p of the machine at bit p mod 64 of word p / 64, so it holds
 * four chips: chip 4w + k in bits 16k to 16k + 15 of word w, its processor
 * i at bit 16k + i. The engine keeps every per-chip element in the same
 * layout, chip 4w + k's value zero-extended in that 16-bit lane, so a
 * per-chip element combines with a plane word by word.
 *
 * Every shift below is by a constant less than 64.
 */

#ifndef CM2_ARRAY_PACKED_KERNELS_H
#define CM2_ARRAY_PACKED_KERNELS_H

#include <stdint.h>

/* Chips per packed word, and the value 1 in each chip's lane. */
#define PACKED_WORD_CHIPS	4
#define PACKED_LANE_ONES	UINT64_C(0x0001000100010001)

/* A 16-bit value in every chip's lane of a word. */
static inline uint64_t
packed_replicate(uint16_t value)
{
	return ((uint64_t)value * PACKED_LANE_ONES);
}

/* Chip lane k of a word, and the word with lane k replaced. */
static inline uint16_t
packed_lane(uint64_t word, unsigned int lane)
{
	return ((uint16_t)(word >> (16 * lane)));
}

static inline uint64_t
packed_with_lane(uint64_t word, unsigned int lane, uint16_t value)
{
	uint64_t mask = UINT64_C(0xffff) << (16 * lane);

	return ((word & ~mask) | ((uint64_t)value << (16 * lane)));
}

/*
 * 1 in each lane that is not zero, 0 in each lane that is. Adding 0x7FFF
 * to a lane's low 15 bits carries into its bit 15 exactly when they are
 * not all zero, and never out of the lane; ORing the lane itself covers
 * its bit 15.
 */
static inline uint64_t
packed_lanes_nonzero_bit(uint64_t word)
{
	const uint64_t low15 = UINT64_C(0x7fff7fff7fff7fff);
	uint64_t top = (((word & low15) + low15) | word) & ~low15;

	return (top >> 15);
}

/* 0xFFFF in each lane that is not zero, 0 in each lane that is. */
static inline uint64_t
packed_lanes_nonzero(uint64_t word)
{
	return (packed_lanes_nonzero_bit(word) * UINT64_C(0xffff));
}

/*
 * Bit 0 of each of a word's four lanes, gathered to bits 0 to 3: lane k's
 * bit, at bit 16k of the word, moves to bit k. The multiplier's terms
 * 2^48, 2^33, 2^18 and 2^3 carry lane 0, 1, 2 and 3's bit to bits 48 to
 * 51 of the product; every other product of a lane bit and a term lands
 * on a bit of its own (16k + e for the sixteen pairs are distinct), so
 * no two terms meet and nothing carries into bits 48 to 51.
 */
static inline uint64_t
packed_lane_bits(uint64_t word)
{
	const uint64_t gather = UINT64_C(0x0001000200040008);

	return (((word & PACKED_LANE_ONES) * gather) >> 48 & 0xf);
}

/*
 * A truth table expanded to one constant word per input combination:
 * planes[n] is all ones when bit n of the table is set.
 */
typedef struct packed_table {
	uint64_t	planes[8];
} packed_table_t;

static inline packed_table_t
packed_table_expand(uint8_t table)
{
	packed_table_t expanded;

	for (unsigned int n = 0; n < 8; n++)
		expanded.planes[n] = 0 - (uint64_t)((table >> n) & 1U);
	return (expanded);
}

/* Bitwise select: x where mask is 1, y where it is 0. */
static inline uint64_t
packed_select(uint64_t mask, uint64_t x, uint64_t y)
{
	return ((mask & x) | (~mask & y));
}

/*
 * Each processor's output of the table for its inputs: bit n of the table
 * is the output for n = 4A + 2B + F. Seven selects pick the table bit by
 * A, then B, then F.
 */
static inline uint64_t
packed_table_apply(const packed_table_t *table, uint64_t a, uint64_t b,
    uint64_t f)
{
	const uint64_t *t = table->planes;
	uint64_t a1, a0;

	a1 = packed_select(b, packed_select(f, t[7], t[6]),
	    packed_select(f, t[5], t[4]));
	a0 = packed_select(b, packed_select(f, t[3], t[2]),
	    packed_select(f, t[1], t[0]));
	return (packed_select(a, a1, a0));
}

/*
 * Exchange bit i with bit i + delta wherever mask has bit i set. The mask
 * of a flipper stage holds, in each chip's lane, the low position of each
 * exchanger the stage's control bits enable, and i + delta stays within
 * the lane, so no bit crosses between chips.
 */
static inline uint64_t
packed_delta_swap(uint64_t word, uint64_t mask, unsigned int delta)
{
	uint64_t t = ((word >> delta) ^ word) & mask;

	return (word ^ t ^ (t << delta));
}

/* The flipper's four stages, in order, with each stage's masks. */
static inline uint64_t
packed_flip(uint64_t word, const uint64_t masks[4])
{
	word = packed_delta_swap(word, masks[0], 1);
	word = packed_delta_swap(word, masks[1], 2);
	word = packed_delta_swap(word, masks[2], 4);
	word = packed_delta_swap(word, masks[3], 8);
	return (word);
}

#endif /* CM2_ARRAY_PACKED_KERNELS_H */

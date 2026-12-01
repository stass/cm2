/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The flipper: the permutation network a chip applies to its 16 sums
 * before a STORE drives them, and to the C or A latch in RUG-R-A and
 * RUG-R-C [BETA pp. 9, 18-20].
 *
 * It is four stages of eight exchangers. Control bit b, bit b of
 * flip0 | flip1 << 16, controls exchanger b mod 8 of stage b / 8; stage s
 * exchanges positions i and i + 2^s, its exchangers taking the positions
 * i whose bit s is clear in increasing order. A set bit exchanges the two
 * values, a clear one passes them. The stages apply in order 0 to 3 to the
 * vector whose position p starts as processor p's value, and position p of
 * the result drives memory pin p [BETA pp. 19-20, Tables I and III]. Under
 * this reading every row of BETA's Table III and every named setting of
 * the 1991 table gives its listed permutation (research survey 19,
 * finding 6); test_array_tables.c checks all of them.
 */

#include <stdint.h>

#include "array/array_tables.h"

/* BETA Table I, which the 1991 control-bit table equals. */
const flip_exchanger_t flip_exchangers[32] = {
	{ 0, 0, 1 }, { 0, 2, 3 }, { 0, 4, 5 }, { 0, 6, 7 },
	{ 0, 8, 9 }, { 0, 10, 11 }, { 0, 12, 13 }, { 0, 14, 15 },
	{ 1, 0, 2 }, { 1, 1, 3 }, { 1, 4, 6 }, { 1, 5, 7 },
	{ 1, 8, 10 }, { 1, 9, 11 }, { 1, 12, 14 }, { 1, 13, 15 },
	{ 2, 0, 4 }, { 2, 1, 5 }, { 2, 2, 6 }, { 2, 3, 7 },
	{ 2, 8, 12 }, { 2, 9, 13 }, { 2, 10, 14 }, { 2, 11, 15 },
	{ 3, 0, 8 }, { 3, 1, 9 }, { 3, 2, 10 }, { 3, 3, 11 },
	{ 3, 4, 12 }, { 3, 5, 13 }, { 3, 6, 14 }, { 3, 7, 15 },
};

uint16_t
flip_apply(uint16_t flip0, uint16_t flip1, uint16_t values)
{
	uint32_t control = (uint32_t)flip0 | (uint32_t)flip1 << 16;
	unsigned int position[16];
	uint16_t result;

	for (unsigned int p = 0; p < 16; p++)
		position[p] = (values >> p) & 1;

	/* The table lists the exchangers stage by stage, so in order. */
	for (unsigned int bit = 0; bit < 32; bit++) {
		const flip_exchanger_t *exchanger = &flip_exchangers[bit];
		unsigned int saved;

		if ((control >> bit & 1) == 0)
			continue;
		saved = position[exchanger->low];
		position[exchanger->low] = position[exchanger->high];
		position[exchanger->high] = saved;
	}

	result = 0;
	for (unsigned int p = 0; p < 16; p++)
		result = (uint16_t)(result | position[p] << p);
	return (result);
}

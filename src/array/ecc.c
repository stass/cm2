/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The memory check-bit code [BETA pp. 21-22].
 *
 * Each chip keeps six check bits K with its 16 data bits D. In ECC mode
 * K = E(D): bit k of E(D) is the parity of D AND m_k, inverted for k = 0
 * to 3, with the six row masks below (bit i of a mask is memory pin i).
 * Rows 0-3 are inverted as BETA's table marks them, not rows 0-2 as its
 * note says: the 1991 check-bit generator inverts four bits [ARC61 tape 2,
 * cm-optional defs/beta/f6101/ecc.lisp], and with four rows the 1991
 * software's own test words correct as it expects (research survey 19,
 * finding 7). Every data bit enters exactly three checks, so the column
 * E(1 << i) XOR E(0) of each data bit has weight 3, and the 16 columns
 * are distinct.
 *
 * In parity mode K = P(D): check pin 0 carries the even parity of the 16
 * data pins and check pins 1-5 copy data pins 1-5 [BETA p. 21].
 *
 * A chip that reads D and K computes the syndrome s = K XOR G(D) in the
 * cycle's mode. In ECC mode a zero syndrome is clean, a data column means
 * that data bit was wrong and is corrected (code 3), a single bit means a
 * check bit was wrong (code 3, data unchanged), and every other syndrome
 * is uncorrectable (code 4), the word delivered as read [BETA pp. 21-22;
 * 1991 syndrome table, ecc.lisp]. BETA guarantees detection only of the
 * 31 even syndromes; the 10 odd ones that match no column are treated as
 * the 1991 table treats them (inference uncorrectable-syndrome). In
 * parity mode only check bit 0 is compared, with the parity of D, and a
 * mismatch raises code 2 [BETA p. 21; ecc.lisp].
 */

#include <stdbool.h>
#include <stdint.h>

#include "array/array_tables.h"

const uint16_t ecc_row_masks[6] = {
	0xb607, 0x6d38, 0xdbc0, 0x07b6, 0x386d, 0xc0db,
};

/* The rows whose parity is inverted: 0 to 3. */
#define ECC_INVERTED_ROWS	0x0f

_Static_assert(ECC_INVERTED_ROWS == ECC_ZERO_CHECK,
    "E(0) is the set of inverted rows");

/*
 * Every 6-bit syndrome, classified. The data columns are, for bits 0 to
 * 15: 0x31 0x29 0x19 0x32 0x2a 0x1a 0x34 0x2c 0x0e 0x0d 0x0b 0x16 0x15
 * 0x13 0x26 0x25. test_array_tables.c derives the table again from the row
 * masks.
 */
const ecc_syndrome_t ecc_syndromes[64] = {
	[0x00] = { ECC_CLEAN, 0 },
	[0x01] = { ECC_CHECK_BIT, 0 },
	[0x02] = { ECC_CHECK_BIT, 1 },
	[0x03] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x04] = { ECC_CHECK_BIT, 2 },
	[0x05] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x06] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x07] = { ECC_UNCORRECTABLE_ODD, 0 },
	[0x08] = { ECC_CHECK_BIT, 3 },
	[0x09] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x0a] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x0b] = { ECC_DATA_BIT, 10 },
	[0x0c] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x0d] = { ECC_DATA_BIT, 9 },
	[0x0e] = { ECC_DATA_BIT, 8 },
	[0x0f] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x10] = { ECC_CHECK_BIT, 4 },
	[0x11] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x12] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x13] = { ECC_DATA_BIT, 13 },
	[0x14] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x15] = { ECC_DATA_BIT, 12 },
	[0x16] = { ECC_DATA_BIT, 11 },
	[0x17] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x18] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x19] = { ECC_DATA_BIT, 2 },
	[0x1a] = { ECC_DATA_BIT, 5 },
	[0x1b] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x1c] = { ECC_UNCORRECTABLE_ODD, 0 },
	[0x1d] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x1e] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x1f] = { ECC_UNCORRECTABLE_ODD, 0 },
	[0x20] = { ECC_CHECK_BIT, 5 },
	[0x21] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x22] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x23] = { ECC_UNCORRECTABLE_ODD, 0 },
	[0x24] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x25] = { ECC_DATA_BIT, 15 },
	[0x26] = { ECC_DATA_BIT, 14 },
	[0x27] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x28] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x29] = { ECC_DATA_BIT, 1 },
	[0x2a] = { ECC_DATA_BIT, 4 },
	[0x2b] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x2c] = { ECC_DATA_BIT, 7 },
	[0x2d] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x2e] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x2f] = { ECC_UNCORRECTABLE_ODD, 0 },
	[0x30] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x31] = { ECC_DATA_BIT, 0 },
	[0x32] = { ECC_DATA_BIT, 3 },
	[0x33] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x34] = { ECC_DATA_BIT, 6 },
	[0x35] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x36] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x37] = { ECC_UNCORRECTABLE_ODD, 0 },
	[0x38] = { ECC_UNCORRECTABLE_ODD, 0 },
	[0x39] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x3a] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x3b] = { ECC_UNCORRECTABLE_ODD, 0 },
	[0x3c] = { ECC_UNCORRECTABLE_EVEN, 0 },
	[0x3d] = { ECC_UNCORRECTABLE_ODD, 0 },
	[0x3e] = { ECC_UNCORRECTABLE_ODD, 0 },
	[0x3f] = { ECC_UNCORRECTABLE_EVEN, 0 },
};

_Static_assert(CM2_NITEMS(ecc_syndromes) == ECC_CHECK_MASK + 1,
    "the syndrome table covers every 6-bit syndrome");

static unsigned int	parity16(uint16_t value);

uint8_t
ecc_check_bits(uint16_t data)
{
	uint8_t check = 0;

	for (unsigned int row = 0; row < 6; row++) {
		unsigned int bit = parity16(data & ecc_row_masks[row]);

		check |= (uint8_t)(bit << row);
	}
	return ((uint8_t)(check ^ ECC_INVERTED_ROWS));
}

uint8_t
ecc_parity_check_bits(uint16_t data)
{
	return ((uint8_t)((data & 0x3e) | parity16(data)));
}

uint8_t
ecc_mode_check_bits(uint16_t data, bool parity_mode)
{
	if (parity_mode)
		return (ecc_parity_check_bits(data));
	return (ecc_check_bits(data));
}

ecc_read_t
ecc_check_read(uint16_t data, uint8_t check, bool parity_mode)
{
	ecc_read_t result = { .data = data };
	const ecc_syndrome_t *syndrome;

	result.syndrome = (uint8_t)((check ^ ecc_mode_check_bits(data,
	    parity_mode)) & ECC_CHECK_MASK);

	if (parity_mode) {
		if ((result.syndrome & 0x01) != 0)
			result.errors =
			    ARRAY_ERROR_BIT(ARRAY_ERROR_MEMORY_PARITY);
		return (result);
	}

	syndrome = &ecc_syndromes[result.syndrome];
	switch (syndrome->class) {
	case ECC_CLEAN:
		break;
	case ECC_DATA_BIT:
		result.data = (uint16_t)(data ^ (1U << syndrome->bit));
		result.corrected = true;
		result.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_CORRECTED);
		break;
	case ECC_CHECK_BIT:
		result.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_CORRECTED);
		break;
	case ECC_UNCORRECTABLE_EVEN:
		result.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_UNCORRECTABLE);
		break;
	case ECC_UNCORRECTABLE_ODD:
		result.errors = ARRAY_ERROR_BIT(ARRAY_ERROR_UNCORRECTABLE);
		result.odd_uncorrectable = true;
		break;
	}
	return (result);
}

/* The parity of a 16-bit value: 1 when it has an odd number of ones. */
static unsigned int
parity16(uint16_t value)
{
	unsigned int folded = value;

	folded ^= folded >> 8;
	folded ^= folded >> 4;
	folded ^= folded >> 2;
	folded ^= folded >> 1;
	return (folded & 1);
}

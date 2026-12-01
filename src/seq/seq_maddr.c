/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * MADDR's twenty lines, the bounds checkers and the row comparison
 * behind NEW PAGE.
 *
 * MADDR holds lines, not an address: the three MADDR PALs register the
 * ALU's output rearranged by register 2's memory-size code, and the board
 * drives those lines bit for bit to the processor boards, which wire
 * rows to lines 8-15, 17 and 19 and columns to lines 0-7, 16 and 18
 * [manual 5.3; SEQSCH sheets 29, 35]. The bounds checkers compare the
 * output before the rearrangement [manual 5.6; SEQSCH sheet 30].
 */

#include <stdbool.h>
#include <stdint.h>

#include "core/internal.h"
#include "seq/seq_units.h"

#define MADDR_BITS		UINT32_C(0xfffff)
/* The row lines: 8-15, 17 and 19 [manual 5.3]. */
#define MADDR_ROW_LINES		UINT32_C(0xaff00)
/* Bits 19:4 of the ALU output, which the bounds checkers compare. */
#define BOUND_SHIFT		4
#define BOUND_BITS		UINT32_C(0xffff)

/* The bound registers' order, as LD-MADDR codes 1, 2, 4 and 5 load them. */
#define BOUND_USER_LOW		0
#define BOUND_USER_HIGH		1
#define BOUND_SCRATCH_LOW	2
#define BOUND_SCRATCH_HIGH	3

static uint32_t	bit_of(uint32_t p, uint32_t bit);

/*
 * The lines for each code, from p, the 2901 output's bits 19:0:
 *
 *	line	code 0	code 1	code 2
 *	19	p19	p19	p19
 *	18	p18	p9	p9
 *	17	p17	p17	p18
 *	16	p16	p8	p8
 *	15:8	p15:8	p16:9	p17:10
 *	7:0	p7:0	p7:0	p7:0
 *
 * TMC's MADDR test accepts p18 or p9 on line 18 under code 1, by
 * inference two versions of the sequencer; the model drives p9, under
 * which the sequencer and SPRINT agree on every pin of a 1,048,576-bit
 * memory (reading seq-maddr-line-18) [manual 5.3; research survey 23,
 * finding 8].
 */
uint32_t
seq_maddr_lines(uint32_t p, uint32_t code)
{
	uint32_t low = p & UINT32_C(0xff);
	uint32_t lines;

	switch (code) {
	case 0:
		return (p & MADDR_BITS);
	case 1:
		lines = low | (((p >> 9) & UINT32_C(0xff)) << 8);
		lines |= bit_of(p, 8) << 16;
		lines |= bit_of(p, 17) << 17;
		lines |= bit_of(p, 9) << 18;
		lines |= bit_of(p, 19) << 19;
		return (lines);
	case 2:
		lines = low | (((p >> 10) & UINT32_C(0xff)) << 8);
		lines |= bit_of(p, 8) << 16;
		lines |= bit_of(p, 18) << 17;
		lines |= bit_of(p, 9) << 18;
		lines |= bit_of(p, 19) << 19;
		return (lines);
	default:
		cm2_fatal("memory-size code %u has no MADDR lines",
		    (unsigned int)code);
	}
}

/*
 * The three errors as the drawing forms them, each from its own
 * comparisons of v, the output's bits 19:4, with ul, uh, sl and sh, the
 * bound registers BOUND_USER_LOW, BOUND_USER_HIGH, BOUND_SCRATCH_LOW and
 * BOUND_SCRATCH_HIGH: below when v < ul, above when v > sh, and between
 * when uh < v < sl, the OR gate of the user checker's upper comparison
 * and the scratch checker's lower one [SEQSCH sheet 30; companion 2.8].
 * Every bound is inclusive, so a bound admits its whole 16-address block
 * [ARC611 rev-4-uwdefs-ram, LD MADDR; manual 5.6; research survey 38];
 * the March 1987 single-window design made the upper bound exclusive
 * [DEF5 p. 7]. On windows in order this is rev-4-uwdefs' rule, an
 * address legal in either window; with windows out of order, as while a
 * program reloads them, an address inside one window can latch an error
 * and one address can latch two.
 */
seq_bounds_t
seq_bounds_check(uint32_t output, const uint16_t bound[4])
{
	seq_bounds_t result = { .latch = 0, .error = false };
	uint32_t v = (output >> BOUND_SHIFT) & BOUND_BITS;

	if (v < bound[BOUND_USER_LOW])
		result.latch |= SEQ_UCSR1_BELOW;
	if (v > bound[BOUND_SCRATCH_HIGH])
		result.latch |= SEQ_UCSR1_ABOVE;
	if (bound[BOUND_USER_HIGH] < v && v < bound[BOUND_SCRATCH_LOW])
		result.latch |= SEQ_UCSR1_BETWEEN;
	result.error = result.latch != 0;
	return (result);
}

/*
 * The new-page PALs compare the address bits the code places on row
 * lines with the lines that hold them, so on the lines the comparison is
 * between the row lines of the old and the new value; it also counts a
 * change above the installed memory's size, since the PALs see the code
 * and not the size (reading seq-new-page-rows) [manual 5.4; SEQSCH
 * sheet 29].
 */
bool
seq_maddr_rows_differ(uint32_t old_lines, uint32_t new_lines)
{
	return (((old_lines ^ new_lines) & MADDR_ROW_LINES) != 0);
}

/* Bit bit of p, as 0 or 1. */
static uint32_t
bit_of(uint32_t p, uint32_t bit)
{
	return ((p >> bit) & 1u);
}

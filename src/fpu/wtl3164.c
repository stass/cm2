/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The WTL3164 model's control: the code word and its decoder, the
 * transfers, the pipeline's timing, the status registers, the code
 * register and the status lines. The only place the WTL3164's bit
 * positions and its instruction listing are written; its arithmetic is
 * wtl3164_arith.c's. A bare page number cites Weitek's data sheet for the
 * part [WTL3164].
 *
 * A dynamic word issues one instruction in its own word w: the code word
 * the two latches form, decoded through w64_functions[], or for EXCR the
 * code register's word. Any other word issues nothing and lets the work in
 * flight run. Everything the instruction computes is computed in the
 * receive of w, where its readings are recorded:
 *
 *   loads      X, Y, a register half or integer, a status register,
 *              RESET's clear and the issue's source exceptions, landing
 *              at the end of w (the load list)
 *   operands   a register as it stands before w's writes land or, in a
 *              node with SR1's bypass bit set and a write landing at the
 *              end of w, as the end of w leaves it; X, Y, the latches and
 *              the carry as the end of w leaves them (w64_end_of_word())
 *   results    the result stage of clock w + 2, with a C value for the
 *              ALU and a D value for the multiplier; a divide or square
 *              root in a long stage of clock w + L
 *   stores     the drive stage of clock w + 1, on the bus in w + 2
 *   code reg   the issued word, written into the next control state
 *
 * The writes due at the end of a word land in one order, the long stage,
 * then the result stage, its D value before its C value, then the word's
 * loads in list order: w64_commit() for a word the part acts in, settling
 * for one it does not, both taking the stages' order from
 * fpu_stages_due(). stage_writes() and load_writes() define each write
 * once, its place and its effect; commit applies them, and every read of
 * the end of a word and every question of what the word writes derives
 * from the same lists, so a read and the commit agree by construction. A
 * word that would stop does so before it writes anything.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>
#include <cm2/inference.h>

#include "core/internal.h"
#include "fpu/fpu.h"
#include "fpu/fpu_arith.h"
#include "fpu/fpu_impl.h"

/* --- The code word -------------------------------------------------------- */

/*
 * The latches: the static field holds FUNC in bits 8:4 and the selects
 * ABIN 3, AAIN 2, MAIN 1 and MBIN 0; the dynamic field AADDR in 23:19,
 * EFADDR 18:14, CDADDR 13:9, BADDR 8:4 and XCNT 3:0 [ARC61 tape 2,
 * cm-optional defs/beta/f6101/wtl3164-spec.sbin4, the field lists; NS32580
 * pp. 20-21; research survey 44, finding 14].
 */
#define STATIC_FUNC_SHIFT	4
#define STATIC_ABIN		0x8
#define STATIC_AAIN		0x4
#define STATIC_MAIN		0x2
#define STATIC_MBIN		0x1
#define STATIC_MASK		0x1ff
#define DYNAMIC_AADDR_SHIFT	19
#define DYNAMIC_EFADDR_SHIFT	14
#define DYNAMIC_CDADDR_SHIFT	9
#define DYNAMIC_BADDR_SHIFT	4
#define DYNAMIC_XCNT_MASK	0xf
#define ADDRESS_MASK		31

/*
 * The code word C41..C0 [pp. 7, 105-106]: FUNC in C41..C37, the selects
 * AAIN C36, ABIN C35, MAIN C34 and MBIN C33, the register addresses AADD
 * C32..C28, BADD C27..C23, CADD C22..C18 and DADD C17..C13, EFADD
 * C12..C8, the transfer code XCNT C7..C4, and C3..C0, the WTL3364's port
 * fields, which reach the WTL3164 only through the code register.
 */
#define CW_FUNC_SHIFT		37
#define CW_AAIN			(UINT64_C(1) << 36)
#define CW_ABIN			(UINT64_C(1) << 35)
#define CW_MAIN			(UINT64_C(1) << 34)
#define CW_MBIN			(UINT64_C(1) << 33)
#define CW_AADD_SHIFT		28
#define CW_BADD_SHIFT		23
#define CW_CADD_SHIFT		18
#define CW_DADD_SHIFT		13
#define CW_EFADD_SHIFT		8
#define CW_XCNT_SHIFT		4
#define CW_FUNC			(UINT64_C(31) << CW_FUNC_SHIFT)
#define CW_BADD			(UINT64_C(31) << CW_BADD_SHIFT)
#define CW_EFADD		(UINT64_C(31) << CW_EFADD_SHIFT)
#define CW_XCNT			(UINT64_C(15) << CW_XCNT_SHIFT)
#define CW_PORTS		UINT64_C(0xf)

/*
 * The boards drive the code word from the latches bit by bit; CDADDR
 * drives both CADD and DADD, and C3..C0 are 0, the WTL3164 having no pins
 * for them [pp. 6, 105].
 */
uint64_t
w64_code_word(uint32_t static_field, uint32_t dynamic_field)
{
	uint64_t cdaddr = (dynamic_field >> DYNAMIC_CDADDR_SHIFT) &
	    ADDRESS_MASK;
	uint64_t word;

	word = (uint64_t)((static_field >> STATIC_FUNC_SHIFT) & 31) <<
	    CW_FUNC_SHIFT;
	if ((static_field & STATIC_ABIN) != 0)
		word |= CW_ABIN;
	if ((static_field & STATIC_AAIN) != 0)
		word |= CW_AAIN;
	if ((static_field & STATIC_MAIN) != 0)
		word |= CW_MAIN;
	if ((static_field & STATIC_MBIN) != 0)
		word |= CW_MBIN;
	word |= (uint64_t)((dynamic_field >> DYNAMIC_AADDR_SHIFT) &
	    ADDRESS_MASK) << CW_AADD_SHIFT;
	word |= (uint64_t)((dynamic_field >> DYNAMIC_EFADDR_SHIFT) &
	    ADDRESS_MASK) << CW_EFADD_SHIFT;
	word |= cdaddr << CW_CADD_SHIFT | cdaddr << CW_DADD_SHIFT;
	word |= (uint64_t)((dynamic_field >> DYNAMIC_BADDR_SHIFT) &
	    ADDRESS_MASK) << CW_BADD_SHIFT;
	word |= (uint64_t)(dynamic_field & DYNAMIC_XCNT_MASK) << CW_XCNT_SHIFT;
	return (word);
}

/*
 * The code register's six bytes, CR0 to CR5, in bus bits 24 to 31: the
 * code word bit each bus bit holds, -1 for none [p. 94].
 */
#define CR_BYTES		6
static const int8_t cr_bits[CR_BYTES][8] = {
	{ 8, 9, 10, 11, 12, 13, 14, 15 },
	{ 16, 17, 28, 29, 30, 31, 32, 18 },
	{ 19, 20, 21, 22, 37, 5, 6, 7 },
	{ 4, 1, 2, 3, 38, 39, 40, 41 },
	{ 23, 24, 25, 26, 27, 0, 35, 36 },
	{ 33, 34, -1, -1, -1, -1, -1, -1 },
};

/* Code register byte n of a code word. */
static uint8_t
cr_byte(uint64_t word, uint32_t n)
{
	uint8_t byte = 0;

	for (uint32_t i = 0; i < 8; i++) {
		int bit = cr_bits[n][i];

		if (bit >= 0 && (word >> bit & 1) != 0)
			byte |= (uint8_t)(1u << i);
	}
	return (byte);
}

/* The bits of code register byte n that hold a code word bit. */
static uint8_t
cr_byte_mask(uint32_t n)
{
	uint8_t mask = 0;

	for (uint32_t i = 0; i < 8; i++) {
		if (cr_bits[n][i] >= 0)
			mask |= (uint8_t)(1u << i);
	}
	return (mask);
}

/* A code word with byte n replaced, the byte's unmapped bits ignored. */
static uint64_t
cr_with_byte(uint64_t word, uint32_t n, uint8_t byte)
{
	for (uint32_t i = 0; i < 8; i++) {
		int bit = cr_bits[n][i];

		if (bit < 0)
			continue;
		word &= ~(UINT64_C(1) << bit);
		if ((byte >> i & 1) != 0)
			word |= UINT64_C(1) << bit;
	}
	return (word);
}

/* --- The instruction listing ---------------------------------------------- */

/* FUNC 31, whose BADD selects a MONADIC group [p. 154]. */
#define FUNC_MONADIC		31

/*
 * The selects a row fixes: an OR of the constants below, each fixing one
 * select at 0 or 1. A select the row does not name is free to choose an
 * operand, and FREE fixes none. A spec holds the fixed selects in its
 * high nibble and their values in its low one.
 */
#define FIXES_AAIN		0x10
#define FIXES_ABIN		0x20
#define FIXES_MAIN		0x40
#define FIXES_MBIN		0x80
#define FREE			0x00
#define AAIN0			FIXES_AAIN
#define AAIN1			(FIXES_AAIN | 0x01)
#define ABIN0			FIXES_ABIN
#define ABIN1			(FIXES_ABIN | 0x02)
#define MAIN0			FIXES_MAIN
#define MAIN1			(FIXES_MAIN | 0x04)
#define MBIN0			FIXES_MBIN
#define MBIN1			(FIXES_MBIN | 0x08)

/* The code word bits of a nibble of selects: AAIN, ABIN, MAIN, MBIN. */
#define SELECT_BITS(nibble)						\
	(((nibble) & 1 ? CW_AAIN : UINT64_C(0)) |			\
	((nibble) & 2 ? CW_ABIN : UINT64_C(0)) |			\
	((nibble) & 4 ? CW_MAIN : UINT64_C(0)) |			\
	((nibble) & 8 ? CW_MBIN : UINT64_C(0)))
#define SELECTS_MASK(spec)	SELECT_BITS((spec) >> 4)
#define SELECTS_VALUE(spec)	SELECT_BITS((spec) & 0xf)

/* An encoding of FUNC func; every row fixes C3..C0 at 0. */
#define DYADIC(func, selects)						\
	.mask = CW_FUNC | CW_PORTS | SELECTS_MASK(selects),		\
	.value = (uint64_t)(func) << CW_FUNC_SHIFT | SELECTS_VALUE(selects)

/* An encoding of MONADIC group `group`. */
#define MONADIC(group, selects)						\
	.mask = CW_FUNC | CW_BADD | CW_PORTS | SELECTS_MASK(selects),	\
	.value = (uint64_t)FUNC_MONADIC << CW_FUNC_SHIFT |		\
	    (uint64_t)(group) << CW_BADD_SHIFT | SELECTS_VALUE(selects)

/*
 * A status or code register transfer, which also requires EFADD and XCNT
 * to be zero [pp. 93, 148, 150].
 */
#define TRANSFER(group, selects)					\
	.mask = CW_FUNC | CW_BADD | CW_EFADD | CW_XCNT | CW_PORTS |	\
	    SELECTS_MASK(selects),					\
	.value = (uint64_t)FUNC_MONADIC << CW_FUNC_SHIFT |		\
	    (uint64_t)(group) << CW_BADD_SHIFT | SELECTS_VALUE(selects)

/* What a row's stage writes, by its unit and its status column. */
#define WRITES_D	(FPU_WRITE_DREG | FPU_WRITE_FLAGS | FPU_WRITE_CODE | \
			    FPU_WRITE_TAKEN)
#define WRITES_C	(FPU_WRITE_REG | FPU_WRITE_FLAGS | FPU_WRITE_CODE | \
			    FPU_WRITE_TAKEN)
#define WRITES_CARRY	(WRITES_D | FPU_WRITE_CARRY)
#define WRITES_COMPARE	(FPU_WRITE_FPCN | FPU_WRITE_FLAGS | FPU_WRITE_CODE | \
			    FPU_WRITE_TAKEN)
#define WRITES_BOTH	(WRITES_C | FPU_WRITE_DREG)
#define WRITES_WRAP	(FPU_WRITE_REG | FPU_WRITE_CODE)

/*
 * What a row does. A row with a result names its operands and its
 * writes with .a, .b and .writes; a long operation reads the MAIN operand
 * and names .b; a concurrent row's product is MAIN x MBIN and .a and .b
 * name its sum's operands; a chained row sets .v_first where its add
 * takes V first.
 */
#define RESULT(name, o, p)						\
	.mnemonic = (name), .kind = W64_KIND_RESULT, .op = (o),		\
	.precision = (p), .remembered = true
#define LONG_OP(name, o, p)						\
	.mnemonic = (name), .kind = W64_KIND_LONG, .op = (o),		\
	.precision = (p), .a = W64_SEL_MAIN, .writes = WRITES_D,	\
	.remembered = true
#define CONCURRENT(name, sum, p)					\
	.mnemonic = (name), .kind = W64_KIND_CONCURRENT, .op = (sum),	\
	.product = W64_MUL, .precision = (p), .writes = WRITES_BOTH,	\
	.remembered = true
#define CHAINED(name, sum, prod, p)					\
	.mnemonic = (name), .kind = W64_KIND_CHAINED, .op = (sum),	\
	.product = (prod), .precision = (p), .writes = WRITES_BOTH,	\
	.remembered = true
#define CONTROL(name, k, r)						\
	.mnemonic = (name), .kind = (k), .remembered = (r)

/*
 * The chained forms of one FUNC: (AAIN, ABIN) (0, 0) uses T0, (1, 0) T1
 * and (0, 1) no latch; (1, 1) is reserved [p. 153]. `fixed` adds the
 * selects the FUNC fixes beside them.
 */
#define CHAIN_ROWS(func, fixed, ...)					\
	{ DYADIC(func, AAIN0 | ABIN0 | (fixed)), __VA_ARGS__ },		\
	{ DYADIC(func, AAIN1 | ABIN0 | (fixed)), __VA_ARGS__ },		\
	{ DYADIC(func, AAIN0 | ABIN1 | (fixed)), __VA_ARGS__ }

/*
 * The listing [pp. 152-155], one row per encoding. x and y of the
 * integer, logical and minimum functions are the MAIN and MBIN operands
 * [p. 153]; the multiplier groups of MONADIC take the MAIN operand and the
 * ALU groups the AAIN operand [pp. 131, 137]. The sheet names FADDIC and
 * MOV's dyadic and MONADIC forms alike, its assembler choosing by the
 * operands [p. 136]; the MONADIC rows carry "-monadic".
 */
const w64_function_t w64_functions[] = {
	{ DYADIC(0, FREE), CONCURRENT("fmul-fadd", W64_ADD, W64_SINGLE),
	    .a = W64_SEL_AAIN, .b = W64_SEL_ABIN },
	{ DYADIC(1, FREE), CONCURRENT("fmul-fsubr", W64_SUB, W64_SINGLE),
	    .a = W64_SEL_ABIN, .b = W64_SEL_AAIN },
	{ DYADIC(2, FREE), CONCURRENT("fmul-fsub", W64_SUB, W64_SINGLE),
	    .a = W64_SEL_AAIN, .b = W64_SEL_ABIN },
	{ DYADIC(3, AAIN0 | ABIN0), RESULT("fmul", W64_MUL, W64_SINGLE),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = WRITES_D },
	{ DYADIC(4, MAIN0 | MBIN0), RESULT("fadd", W64_ADD, W64_SINGLE),
	    .a = W64_SEL_AAIN, .b = W64_SEL_ABIN, .writes = WRITES_C },
	{ DYADIC(4, MAIN0 | MBIN1), RESULT("fsubr", W64_SUB, W64_SINGLE),
	    .a = W64_SEL_ABIN, .b = W64_SEL_AAIN, .writes = WRITES_C },
	{ DYADIC(4, MAIN1 | MBIN0), RESULT("fsub", W64_SUB, W64_SINGLE),
	    .a = W64_SEL_AAIN, .b = W64_SEL_ABIN, .writes = WRITES_C },
	{ DYADIC(5, FREE), RESULT("fcmp", W64_CMP, W64_SINGLE),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = WRITES_COMPARE },
	{ DYADIC(7, AAIN0 | ABIN0), LONG_OP("fdiv", W64_DIV, W64_SINGLE),
	    .b = W64_SEL_MBIN },
	{ DYADIC(8, FREE), CONCURRENT("dfmul-dfadd", W64_ADD, W64_DOUBLE),
	    .a = W64_SEL_AAIN, .b = W64_SEL_ABIN },
	{ DYADIC(9, FREE), CONCURRENT("dfmul-dfsubr", W64_SUB, W64_DOUBLE),
	    .a = W64_SEL_ABIN, .b = W64_SEL_AAIN },
	{ DYADIC(10, FREE), CONCURRENT("dfmul-dfsub", W64_SUB, W64_DOUBLE),
	    .a = W64_SEL_AAIN, .b = W64_SEL_ABIN },
	{ DYADIC(11, AAIN0 | ABIN0), RESULT("dfmul", W64_MUL, W64_DOUBLE),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = WRITES_D },
	{ DYADIC(12, MAIN0 | MBIN0), RESULT("dfadd", W64_ADD, W64_DOUBLE),
	    .a = W64_SEL_AAIN, .b = W64_SEL_ABIN, .writes = WRITES_C },
	{ DYADIC(12, MAIN0 | MBIN1), RESULT("dfsubr", W64_SUB, W64_DOUBLE),
	    .a = W64_SEL_ABIN, .b = W64_SEL_AAIN, .writes = WRITES_C },
	{ DYADIC(12, MAIN1 | MBIN0), RESULT("dfsub", W64_SUB, W64_DOUBLE),
	    .a = W64_SEL_AAIN, .b = W64_SEL_ABIN, .writes = WRITES_C },
	{ DYADIC(13, FREE), RESULT("dfcmp", W64_CMP, W64_DOUBLE),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = WRITES_COMPARE },
	{ DYADIC(15, AAIN0 | ABIN0), LONG_OP("dfdiv", W64_DIV, W64_DOUBLE),
	    .b = W64_SEL_MBIN },
	CHAIN_ROWS(16, FREE,
	    CHAINED("fmul-fadd-chained", W64_ADD, W64_MUL, W64_SINGLE)),
	CHAIN_ROWS(17, FREE,
	    CHAINED("fmul-fsubr-chained", W64_SUB, W64_MUL, W64_SINGLE),
	    .v_first = true),
	CHAIN_ROWS(18, FREE,
	    CHAINED("fmul-fsub-chained", W64_SUB, W64_MUL, W64_SINGLE)),
	CHAIN_ROWS(19, MBIN1,
	    CHAINED("ffdmul-dfadd-chained", W64_ADD, W64_MUL_SS,
	    W64_DOUBLE)),
	CHAIN_ROWS(20, FREE,
	    CHAINED("dfmul-dfadd-chained", W64_ADD, W64_MUL, W64_DOUBLE)),
	CHAIN_ROWS(21, FREE,
	    CHAINED("dfmul-dfsubr-chained", W64_SUB, W64_MUL, W64_DOUBLE),
	    .v_first = true),
	CHAIN_ROWS(22, FREE,
	    CHAINED("dfmul-dfsub-chained", W64_SUB, W64_MUL, W64_DOUBLE)),
	CHAIN_ROWS(23, MBIN1,
	    CHAINED("fddmul-dfadd-chained", W64_ADD, W64_MUL_SD,
	    W64_DOUBLE)),
	{ DYADIC(24, AAIN0 | ABIN0), RESULT("faddi", W64_ADDI, W64_INTEGER),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = WRITES_CARRY },
	{ DYADIC(24, AAIN0 | ABIN1),
	    RESULT("fsubir", W64_SUBRI, W64_INTEGER),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = WRITES_CARRY },
	{ DYADIC(24, AAIN1 | ABIN0),
	    RESULT("faddic", W64_ADDI_CARRY, W64_INTEGER),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = WRITES_CARRY },
	{ DYADIC(24, AAIN1 | ABIN1),
	    RESULT("fsubirc", W64_SUBRI_CARRY, W64_INTEGER),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = WRITES_CARRY },
	{ DYADIC(25, AAIN0 | ABIN0), RESULT("and", W64_AND, W64_INTEGER),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = FPU_WRITE_DREG },
	{ DYADIC(25, AAIN0 | ABIN1), RESULT("or", W64_OR, W64_INTEGER),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = FPU_WRITE_DREG },
	{ DYADIC(25, AAIN1 | ABIN0), RESULT("xor", W64_XOR, W64_INTEGER),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = FPU_WRITE_DREG },
	{ DYADIC(25, AAIN1 | ABIN1 | MAIN0),
	    RESULT("mov", W64_MOV, W64_INTEGER),
	    .a = W64_SEL_MBIN, .writes = FPU_WRITE_DREG },
	{ DYADIC(26, AAIN0 | ABIN0),
	    RESULT("fmulil", W64_MULIL, W64_INTEGER),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = WRITES_D },
	{ DYADIC(27, AAIN0 | ABIN0),
	    RESULT("fmulim", W64_MULIM, W64_INTEGER),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = WRITES_D },
	{ DYADIC(29, AAIN0 | ABIN0), RESULT("min", W64_MIN, W64_INTEGER),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = FPU_WRITE_DREG },
	{ DYADIC(29, AAIN0 | ABIN1), RESULT("max", W64_MAX, W64_INTEGER),
	    .a = W64_SEL_MAIN, .b = W64_SEL_MBIN, .writes = FPU_WRITE_DREG },

	/* Group 0: NOP, RESET and EXCR, each with one select pattern. */
	{ MONADIC(0, AAIN0 | ABIN0 | MAIN0 | MBIN0),
	    CONTROL("nop", W64_KIND_NOP, true) },
	{ MONADIC(0, AAIN0 | ABIN0 | MAIN0 | MBIN1),
	    CONTROL("reset", W64_KIND_RESET, true) },
	{ MONADIC(0, AAIN0 | ABIN1 | MAIN0 | MBIN0),
	    CONTROL("excr", W64_KIND_EXCR, false) },
	/* Group 1: byte n = 4 MBIN + 2 AAIN + MAIN of the code register. */
	{ TRANSFER(1, ABIN0 | MBIN0),
	    CONTROL("store-cr", W64_KIND_CODE_STORE, false) },
	{ TRANSFER(1, AAIN0 | ABIN0 | MBIN1),
	    CONTROL("store-cr", W64_KIND_CODE_STORE, false) },
	{ TRANSFER(1, ABIN1 | MBIN0),
	    CONTROL("load-cr", W64_KIND_CODE_LOAD, false) },
	{ TRANSFER(1, AAIN0 | ABIN1 | MBIN1),
	    CONTROL("load-cr", W64_KIND_CODE_LOAD, false) },
	/* Groups 2 and 3: SRn, n = 8 ABIN + 4 MBIN + 2 AAIN + MAIN. */
	{ TRANSFER(2, ABIN0),
	    CONTROL("status-store", W64_KIND_STATUS_STORE, false) },
	{ TRANSFER(2, ABIN1 | MBIN0),
	    CONTROL("status-store", W64_KIND_STATUS_STORE, false) },
	{ TRANSFER(3, ABIN0),
	    CONTROL("status-load", W64_KIND_STATUS_LOAD, false) },
	{ TRANSFER(3, ABIN1 | MBIN0),
	    CONTROL("status-load", W64_KIND_STATUS_LOAD, false) },
	/* Groups 4 to 7, in the multiplier or the divide unit. */
	{ MONADIC(4, AAIN0 | ABIN0 | MBIN0),
	    LONG_OP("dfsqrt", W64_SQRT, W64_DOUBLE) },
	{ MONADIC(4, AAIN0 | ABIN1 | MBIN0),
	    LONG_OP("fsqrt", W64_SQRT, W64_SINGLE) },
	{ MONADIC(5, AAIN0 | ABIN0 | MBIN0),
	    RESULT("fabsi", W64_ABSI, W64_INTEGER),
	    .a = W64_SEL_MAIN, .writes = WRITES_D },
	{ MONADIC(5, AAIN0 | ABIN0 | MBIN1),
	    RESULT("fnegi", W64_NEGI, W64_INTEGER),
	    .a = W64_SEL_MAIN, .writes = WRITES_CARRY },
	{ MONADIC(5, AAIN0 | ABIN1 | MBIN0),
	    RESULT("faddic-monadic", W64_ADDIC, W64_INTEGER),
	    .a = W64_SEL_MAIN, .writes = WRITES_CARRY },
	{ MONADIC(5, AAIN0 | ABIN1 | MBIN1),
	    RESULT("fnegib", W64_NEGIB, W64_INTEGER),
	    .a = W64_SEL_MAIN, .writes = WRITES_CARRY },
	{ MONADIC(6, AAIN0 | ABIN0 | MBIN0),
	    RESULT("dfpass", W64_PASS, W64_DOUBLE),
	    .a = W64_SEL_MAIN, .writes = WRITES_D },
	{ MONADIC(6, AAIN0 | ABIN0 | MBIN1),
	    RESULT("dfabs", W64_ABS, W64_DOUBLE),
	    .a = W64_SEL_MAIN, .writes = WRITES_D },
	{ MONADIC(6, AAIN0 | ABIN1 | MBIN0),
	    RESULT("fpass", W64_PASS, W64_SINGLE),
	    .a = W64_SEL_MAIN, .writes = WRITES_D },
	{ MONADIC(6, AAIN0 | ABIN1 | MBIN1),
	    RESULT("fabs", W64_ABS, W64_SINGLE),
	    .a = W64_SEL_MAIN, .writes = WRITES_D },
	{ MONADIC(7, AAIN0 | ABIN0 | MAIN0 | MBIN0),
	    RESULT("clr", W64_CLR, W64_INTEGER),
	    .writes = FPU_WRITE_DREG },
	{ MONADIC(7, AAIN0 | ABIN0 | MBIN1),
	    RESULT("neg", W64_NEG, W64_INTEGER),
	    .a = W64_SEL_MAIN, .writes = FPU_WRITE_DREG },
	{ MONADIC(7, AAIN0 | ABIN1 | MBIN0),
	    RESULT("not", W64_NOT, W64_INTEGER),
	    .a = W64_SEL_MAIN, .writes = FPU_WRITE_DREG },
	{ MONADIC(7, AAIN0 | ABIN1 | MBIN1),
	    RESULT("mov-monadic", W64_MOV, W64_INTEGER),
	    .a = W64_SEL_MAIN, .writes = FPU_WRITE_DREG },
	/* Groups 8 to 15, in the ALU. */
	{ MONADIC(8, ABIN0 | MAIN0 | MBIN0),
	    RESULT("dfixr", W64_FIXR, W64_DOUBLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_C },
	{ MONADIC(8, ABIN0 | MAIN0 | MBIN1),
	    RESULT("dfix", W64_FIX, W64_DOUBLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_C },
	{ MONADIC(8, ABIN1 | MAIN0 | MBIN0),
	    RESULT("fixr", W64_FIXR, W64_SINGLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_C },
	{ MONADIC(8, ABIN1 | MAIN0 | MBIN1),
	    RESULT("fix", W64_FIX, W64_SINGLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_C },
	{ MONADIC(9, ABIN1 | MAIN0 | MBIN0),
	    RESULT("dfloat", W64_FLOAT, W64_DOUBLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_C },
	{ MONADIC(9, ABIN1 | MAIN0 | MBIN1),
	    RESULT("float", W64_FLOAT, W64_INTEGER),
	    .a = W64_SEL_AAIN, .writes = WRITES_C },
	{ MONADIC(10, ABIN0 | MAIN0 | MBIN0),
	    RESULT("dfcnvt", W64_CNVT, W64_DOUBLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_C },
	{ MONADIC(10, ABIN1 | MAIN0 | MBIN0),
	    RESULT("fdcnvt", W64_CNVT, W64_SINGLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_C },
	{ MONADIC(12, ABIN0 | MAIN0 | MBIN0),
	    RESULT("sll", W64_SLL, W64_INTEGER),
	    .a = W64_SEL_AAIN, .writes = FPU_WRITE_REG },
	{ MONADIC(12, ABIN0 | MAIN0 | MBIN1),
	    RESULT("scl", W64_SCL, W64_INTEGER),
	    .a = W64_SEL_AAIN, .writes = FPU_WRITE_REG },
	{ MONADIC(12, ABIN1 | MAIN0 | MBIN0),
	    RESULT("slr", W64_SLR, W64_INTEGER),
	    .a = W64_SEL_AAIN, .writes = FPU_WRITE_REG },
	{ MONADIC(12, ABIN1 | MAIN0 | MBIN1),
	    RESULT("sar", W64_SAR, W64_INTEGER),
	    .a = W64_SEL_AAIN, .writes = FPU_WRITE_REG },
	{ MONADIC(14, ABIN0 | MAIN0 | MBIN0),
	    RESULT("dfude", W64_UNWRAP, W64_DOUBLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_WRAP },
	{ MONADIC(14, ABIN0 | MAIN0 | MBIN1),
	    RESULT("dfudi", W64_UNWRAP_INEXACT, W64_DOUBLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_WRAP },
	{ MONADIC(14, ABIN1 | MAIN0 | MBIN0),
	    RESULT("fude", W64_UNWRAP, W64_SINGLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_WRAP },
	{ MONADIC(14, ABIN1 | MAIN0 | MBIN1),
	    RESULT("fudi", W64_UNWRAP_INEXACT, W64_SINGLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_WRAP },
	{ MONADIC(15, ABIN0 | MAIN0 | MBIN0),
	    RESULT("dfdw", W64_WRAP, W64_DOUBLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_WRAP },
	{ MONADIC(15, ABIN1 | MAIN0 | MBIN0),
	    RESULT("fdw", W64_WRAP, W64_SINGLE),
	    .a = W64_SEL_AAIN, .writes = WRITES_WRAP },
};

const size_t w64_function_count = CM2_NITEMS(w64_functions);

/*
 * The first row a word matches, or NULL for a reserved encoding. No two
 * rows match one word, so the first match is the only one; the scan runs
 * once per issued word.
 */
const w64_function_t *
w64_decode(uint64_t word)
{
	for (size_t i = 0; i < w64_function_count; i++) {
		if ((word & w64_functions[i].mask) == w64_functions[i].value)
			return (&w64_functions[i]);
	}
	return (NULL);
}

/* Whether a row's request is double precision. */
static bool
row_double(const w64_function_t *row)
{
	return (row->precision == W64_DOUBLE);
}

/* Whether a row's operands read both halves of their registers. */
static bool
row_whole(const w64_function_t *row)
{
	return (row->precision != W64_SINGLE);
}

/* An issued code word's fields. */
typedef struct instr {
	uint64_t	word;
	bool		aain, abin, main_sel, mbin;
	uint32_t	aadd, badd, cadd, dadd, efadd, xcnt;
} instr_t;

static instr_t
instr_of(uint64_t word)
{
	instr_t in;

	in.word = word;
	in.aain = (word & CW_AAIN) != 0;
	in.abin = (word & CW_ABIN) != 0;
	in.main_sel = (word & CW_MAIN) != 0;
	in.mbin = (word & CW_MBIN) != 0;
	in.aadd = (uint32_t)(word >> CW_AADD_SHIFT) & ADDRESS_MASK;
	in.badd = (uint32_t)(word >> CW_BADD_SHIFT) & ADDRESS_MASK;
	in.cadd = (uint32_t)(word >> CW_CADD_SHIFT) & ADDRESS_MASK;
	in.dadd = (uint32_t)(word >> CW_DADD_SHIFT) & ADDRESS_MASK;
	in.efadd = (uint32_t)(word >> CW_EFADD_SHIFT) & ADDRESS_MASK;
	in.xcnt = (uint32_t)(word >> CW_XCNT_SHIFT) & DYNAMIC_XCNT_MASK;
	return (in);
}

/* The status register a status transfer names [p. 154]. */
static uint32_t
status_index(const instr_t *in)
{
	return ((in->abin ? 8u : 0u) | (in->mbin ? 4u : 0u) |
	    (in->aain ? 2u : 0u) | (in->main_sel ? 1u : 0u));
}

/* The code register byte a code register transfer names [p. 154]. */
static uint32_t
code_index(const instr_t *in)
{
	return ((in->mbin ? 4u : 0u) | (in->aain ? 2u : 0u) |
	    (in->main_sel ? 1u : 0u));
}

/* XCNT [pp. 15-17]: what a word transfers. */
typedef enum xfer_kind {
	XFER_NONE, XFER_STORE, XFER_Y, XFER_X_REG, XFER_REG, XFER_X
} xfer_kind_t;

typedef struct xfer {
	xfer_kind_t	kind;
	fpu_load_part_t	part;		/* FPU_PART_LOW, _HIGH, _INTEGER */
} xfer_t;

static xfer_t
decode_xfer(uint32_t xcnt)
{
	static const fpu_load_part_t parts[4] = {
		FPU_PART_WORD, FPU_PART_LOW, FPU_PART_HIGH, FPU_PART_INTEGER
	};
	static const xfer_kind_t kinds[4] = {
		XFER_STORE, XFER_X_REG, XFER_REG, XFER_X
	};
	xfer_t x;

	if (xcnt == 0) {
		x.kind = XFER_NONE;
		x.part = FPU_PART_WORD;
	} else if ((xcnt & 3) == 0) {
		x.kind = XFER_Y;
		x.part = parts[xcnt >> 2];
	} else {
		x.kind = kinds[xcnt >> 2];
		x.part = parts[xcnt & 3];
	}
	return (x);
}

/*
 * Decode cannot see the latched static, so it marks every dynamic word
 * that can decode to a status load (BADDR 3) or a code register load
 * (BADDR 1): EFADDR and XCNT zero, as those rows require.
 */
fpu_may_stop_t
w64_may_stop(const fpu_fields_t *fp)
{
	uint64_t word;
	uint32_t group;

	if (!fp->dynamic)
		return (FPU_MAY_STOP_NONE);
	word = w64_code_word(0, fp->instr);
	if ((word & (CW_EFADD | CW_XCNT)) != 0)
		return (FPU_MAY_STOP_NONE);
	group = (uint32_t)(word >> CW_BADD_SHIFT) & ADDRESS_MASK;
	if (group == 3)
		return (FPU_MAY_STOP_STATUS_LOAD);
	if (group == 1)
		return (FPU_MAY_STOP_CODE_LOAD);
	return (FPU_MAY_STOP_NONE);
}

/* --- Node state ----------------------------------------------------------- */

/* The status registers [pp. 66-69]. */
#define SR_COUNT		12
#define SR_CONTROL		0	/* FAST mode, rounding, timing */
#define SR_IO			1	/* I/O mode, FPEX delay, bypass */
#define SR_ENABLES		2	/* the enables and controls */
#define SR_FLAGS		3	/* the sticky flags */
#define SR_UNIT			11	/* divide status, carry, FPCN, DSR,
					   FPEX TAKEN */
#define SR_BYTE_SHIFT		24	/* a status register's bus bits */

/* SR1's and SR11's fields [pp. 67, 81]. */
#define SR1_IO_MODE_MASK	0x1f
#define SR1_BYPASS		0x40
#define SR11_CARRY		0x10
#define SR11_FPCN		0x20
#define SR11_DSR		0x40	/* DSR-in-progress */
#define SR11_TAKEN		0x80

/*
 * The modeled timing: SR0 bits 7:3 clear, SR1 bits 7 and 5 clear and I/O
 * mode 8; the power-up I/O mode 0 transfers as mode 8 (wtl3164-io-mode).
 */
#define SR0_TIMING_MASK		0xf8
#define SR1_TIMING_MASK		0xa0
#define IO_MODE_MODELED		8
#define IO_MODE_POWER_UP	0

#define INTEGER_SHIFT		21	/* bits 52:21 [p. 42] */
#define LOW_HALF_MASK		UINT64_C(0x00000000ffffffff)

/*
 * The lines' byte: the status code in bits 3:0 and FPEX in bit 4. A
 * result stage's code byte adds its carry in bit 5 and its compare
 * condition in bit 6. The source load's value holds the source
 * exceptions in bits 7:0 and FPEX in bit 8.
 */
#define CODE_MASK		0x0f
#define CODE_FPEX		0x10
#define CODE_CARRY		0x20
#define CODE_CONDITION		0x40
#define SOURCE_FPEX		0x100

/* X, Y, T0 and T1 in w64_xyt. */
enum { XYT_X, XYT_Y, XYT_T0, XYT_T1, XYT_COUNT };

/* A stage's temp: the latch a chained form writes, T0 or T1, or none. */
#define LATCH_NONE		0
#define LATCH_T0		1
#define LATCH_T1		2

#define W64_REGISTERS		32

static uint64_t *
reg_of(const fpu_range_t *range, uint32_t n, uint32_t r)
{
	return (&range->nodes.w64_reg[fpu_at(n, W64_REGISTERS, r)]);
}

static uint64_t *
xyt_of(const fpu_range_t *range, uint32_t n, uint32_t i)
{
	return (&range->nodes.w64_xyt[fpu_at(n, XYT_COUNT, i)]);
}

static uint8_t *
sr_of(const fpu_range_t *range, uint32_t n, uint32_t i)
{
	return (&range->nodes.w64_sr[fpu_at(n, SR_COUNT, i)]);
}

/* A 32-bit bus word written into one part of a 64-bit value. */
static uint64_t
with_part(uint64_t old, fpu_load_part_t part, uint32_t word)
{
	switch (part) {
	case FPU_PART_LOW:
		return ((old & ~LOW_HALF_MASK) | word);
	case FPU_PART_HIGH:
		return ((old & LOW_HALF_MASK) | (uint64_t)word << 32);
	case FPU_PART_INTEGER:
		return ((uint64_t)word << INTEGER_SHIFT);
	case FPU_PART_WORD:
		break;
	}
	return (word);
}

/* One part of a 64-bit value as a 32-bit bus word. */
static uint32_t
part_of(uint64_t value, fpu_load_part_t part)
{
	switch (part) {
	case FPU_PART_HIGH:
		return ((uint32_t)(value >> 32));
	case FPU_PART_INTEGER:
		return ((uint32_t)(value >> INTEGER_SHIFT));
	case FPU_PART_LOW:
	case FPU_PART_WORD:
		break;
	}
	return ((uint32_t)value);
}

/* The written classes a part of a register, X or Y fills. */
static void
set_part_written(fpu_control_t *control, uint32_t first_class,
    fpu_load_part_t part)
{
	if (part != FPU_PART_HIGH)
		fpu_set_written(control, first_class + FPU_CLASS_LOW_HALF);
	if (part != FPU_PART_LOW)
		fpu_set_written(control, first_class + FPU_CLASS_HIGH_HALF);
}

/* Both halves of register r, which a result fills. */
static void
set_reg_written(fpu_control_t *control, uint32_t r)
{
	set_part_written(control, FPU_CLASS_W64_REG + 2 * r, FPU_PART_WORD);
}

/* --- The writes at the end of a word -------------------------------------- */

/* One value of a node's state that a write can change. */
typedef enum place_kind {
	PLACE_REG,			/* register index */
	PLACE_XYT,			/* X, Y, T0 or T1 */
	PLACE_SR			/* status register index */
} place_kind_t;

typedef struct place {
	place_kind_t	kind;
	uint32_t	index;
} place_t;

static uint64_t
place_get(const fpu_range_t *range, uint32_t n, place_t place)
{
	switch (place.kind) {
	case PLACE_REG:
		return (*reg_of(range, n, place.index));
	case PLACE_XYT:
		return (*xyt_of(range, n, place.index));
	case PLACE_SR:
		break;
	}
	return (*sr_of(range, n, place.index));
}

static void
place_set(const fpu_range_t *range, uint32_t n, place_t place, uint64_t v)
{
	switch (place.kind) {
	case PLACE_REG:
		*reg_of(range, n, place.index) = v;
		return;
	case PLACE_XYT:
		*xyt_of(range, n, place.index) = v;
		return;
	case PLACE_SR:
		break;
	}
	*sr_of(range, n, place.index) = (uint8_t)v;
}

static bool
same_place(place_t a, place_t b)
{
	return (a.kind == b.kind && a.index == b.index);
}

/* One kind of stage's per-node slots. A long stage has no C value. */
typedef struct stage_slots {
	uint32_t	count;
	uint64_t	*c;
	uint64_t	*d;
	uint8_t		*exc;
	uint8_t		*code;
} stage_slots_t;

static stage_slots_t
slots_of(const fpu_range_t *range, fpu_stage_kind_t kind)
{
	stage_slots_t s;

	if (kind == FPU_STAGE_LONG) {
		s = (stage_slots_t){ FPU_LONG_STAGES, NULL,
		    range->nodes.w64_longop, range->nodes.w64_longop_exc,
		    range->nodes.w64_longop_code };
		return (s);
	}
	s = (stage_slots_t){ FPU_RESULT_STAGES, range->nodes.w64_result_c,
	    range->nodes.w64_result_d, range->nodes.w64_result_exc,
	    range->nodes.w64_result_code };
	return (s);
}

/*
 * The stages of a control state due at the end of clock t, in the order
 * they land: the long stage, then the result stage, as fpu_stages_due()
 * orders the kinds. The result stage wins over the long stage where both
 * write, as the ALU's write wins over the multiplier's [p. 45].
 */
static uint32_t
stages_due(const fpu_control_t *control, uint64_t t,
    fpu_due_t due[FPU_DUE_MAX])
{
	return (fpu_stages_due(control, t, t, due));
}

/* How one write changes the value v of its place. */
typedef enum write_op {
	WRITE_SET,			/* v becomes the value */
	WRITE_OR,			/* the value is ORed into v */
	WRITE_FIELD,			/* v's bits in mask take the value's */
	WRITE_PART			/* v's part takes the bus word */
} write_op_t;

/* One write at the end of a word: its place and what it does there. */
typedef struct write {
	place_t		place;
	write_op_t	op;
	uint64_t	value;
	uint64_t	mask;		/* WRITE_FIELD's */
	fpu_load_part_t	part;		/* WRITE_PART's */
} write_t;

/* The writes one stage or load makes: at most RESET's twelve. */
#define WRITES_MAX		SR_COUNT

static uint64_t
write_result(const write_t *w, uint64_t v)
{
	switch (w->op) {
	case WRITE_SET:
		return (w->value);
	case WRITE_OR:
		return (v | w->value);
	case WRITE_FIELD:
		return ((v & ~w->mask) | (w->value & w->mask));
	case WRITE_PART:
		break;
	}
	return (with_part(v, w->part, (uint32_t)w->value));
}

/*
 * The writes a landing stage makes in node n, in the order they apply:
 * its D value before its C value [p. 45], its result exceptions ORed
 * into SR3, SR11's carry and condition taken, and FPEX ORed into FPEX
 * TAKEN [p. 81]. The places come from the stage alone, the values from
 * node n's slots.
 */
static uint32_t
stage_writes(const fpu_range_t *range, const fpu_due_t *due, uint32_t n,
    write_t out[WRITES_MAX])
{
	const fpu_result_t *stage = due->stage;
	stage_slots_t s = slots_of(range, due->kind);
	size_t at = fpu_at(n, s.count, due->position);
	uint16_t w = stage->writes;
	uint8_t code = s.code[at];
	uint32_t count = 0;

	if ((w & FPU_WRITE_DREG) != 0)
		out[count++] = (write_t){ .place = { PLACE_REG, stage->dreg },
		    .op = WRITE_SET, .value = s.d[at] };
	if ((w & FPU_WRITE_REG) != 0 && s.c != NULL)
		out[count++] = (write_t){ .place = { PLACE_REG, stage->reg },
		    .op = WRITE_SET, .value = s.c[at] };
	if ((w & FPU_WRITE_TEMP) != 0)
		out[count++] = (write_t){ .place = { PLACE_XYT,
		    XYT_T0 + stage->temp - LATCH_T0 }, .op = WRITE_SET,
		    .value = s.d[at] };
	if ((w & FPU_WRITE_FLAGS) != 0)
		out[count++] = (write_t){ .place = { PLACE_SR, SR_FLAGS },
		    .op = WRITE_OR, .value = s.exc[at] };
	if ((w & FPU_WRITE_CARRY) != 0)
		out[count++] = (write_t){ .place = { PLACE_SR, SR_UNIT },
		    .op = WRITE_FIELD, .mask = SR11_CARRY,
		    .value = (code & CODE_CARRY) != 0 ? SR11_CARRY : 0 };
	if ((w & FPU_WRITE_FPCN) != 0)
		out[count++] = (write_t){ .place = { PLACE_SR, SR_UNIT },
		    .op = WRITE_FIELD, .mask = SR11_FPCN,
		    .value = (code & CODE_CONDITION) != 0 ? SR11_FPCN : 0 };
	if ((w & FPU_WRITE_TAKEN) != 0)
		out[count++] = (write_t){ .place = { PLACE_SR, SR_UNIT },
		    .op = WRITE_OR,
		    .value = (code & CODE_FPEX) != 0 ? SR11_TAKEN : 0 };
	return (count);
}

/*
 * The writes load k makes in node n: a register, X or Y takes its part
 * of the bus word, a status register its loaded byte, RESET zeroes them
 * all [p. 140], and the source load ORs the issue's source exceptions
 * into SR3 and, with FPEX, sets FPEX TAKEN [pp. 75, 81]. The places come
 * from the load alone, the values from node n's word.
 */
static uint32_t
load_writes(const fpu_range_t *range, uint32_t k, uint32_t n,
    write_t out[WRITES_MAX])
{
	const fpu_load_t *load = &range->loads->load[k];
	uint32_t word = *fpu_load_value(range, k, n);

	switch (load->target) {
	case FPU_LOAD_REG:
		out[0] = (write_t){ .place = { PLACE_REG, load->index & 31u },
		    .op = WRITE_PART, .value = word, .part = load->part };
		return (1);
	case FPU_LOAD_X:
	case FPU_LOAD_Y:
		out[0] = (write_t){ .place = { PLACE_XYT,
		    load->target == FPU_LOAD_X ? XYT_X : XYT_Y },
		    .op = WRITE_PART, .value = word, .part = load->part };
		return (1);
	case FPU_LOAD_SR:
		if (load->index >= SR_COUNT)
			return (0);
		out[0] = (write_t){ .place = { PLACE_SR, load->index },
		    .op = WRITE_SET, .value = word & 0xff };
		return (1);
	case FPU_LOAD_SR_CLEAR:
		for (uint32_t i = 0; i < SR_COUNT; i++)
			out[i] = (write_t){ .place = { PLACE_SR, i },
			    .op = WRITE_SET, .value = 0 };
		return (SR_COUNT);
	case FPU_LOAD_SOURCE:
		out[0] = (write_t){ .place = { PLACE_SR, SR_FLAGS },
		    .op = WRITE_OR, .value = word & 0xff };
		out[1] = (write_t){ .place = { PLACE_SR, SR_UNIT },
		    .op = WRITE_OR,
		    .value = (word & SOURCE_FPEX) != 0 ? SR11_TAKEN : 0 };
		return (2);
	case FPU_LOAD_STATUS:
		/* fpu_add_load() refuses it on a WTL3164. */
		break;
	}
	return (0);
}

/* Node n's state after the writes, applied in order. */
static void
apply_writes(const fpu_range_t *range, uint32_t n, const write_t *writes,
    uint32_t count)
{
	for (uint32_t i = 0; i < count; i++)
		place_set(range, n, writes[i].place, write_result(&writes[i],
		    place_get(range, n, writes[i].place)));
}

/* The value the writes that name a place leave in it, from v. */
static uint64_t
writes_leave(const write_t *writes, uint32_t count, place_t place,
    uint64_t v)
{
	for (uint32_t i = 0; i < count; i++) {
		if (same_place(writes[i].place, place))
			v = write_result(&writes[i], v);
	}
	return (v);
}

/* Whether one of the writes names the place. */
static bool
writes_name(const write_t *writes, uint32_t count, place_t place)
{
	for (uint32_t i = 0; i < count; i++) {
		if (same_place(writes[i].place, place))
			return (true);
	}
	return (false);
}

/*
 * The FPEX a load writes, where it writes one: the source load's, and a
 * status load of SR11's, FPEX TAKEN as loaded [p. 81].
 */
static bool
load_writes_fpex(const fpu_load_t *load, uint32_t word, bool *fpex)
{
	if (load->target == FPU_LOAD_SOURCE) {
		*fpex = (word & SOURCE_FPEX) != 0;
		return (true);
	}
	if (load->target == FPU_LOAD_SR && load->index == SR_UNIT) {
		*fpex = (word & SR11_TAKEN) != 0;
		return (true);
	}
	return (false);
}

/*
 * A node's FPEX bit after an FPEX event: ORed in where the event shares
 * the clock fpex_clock names (joins), replaced otherwise.
 */
static uint8_t
fpex_after(uint8_t lines, bool joins, bool fpex)
{
	bool held = joins && (lines & CODE_FPEX) != 0;

	return ((uint8_t)((lines & CODE_MASK) | (held || fpex ? CODE_FPEX :
	    0)));
}

/*
 * A stage lands at the end of its clock: node n takes the writes
 * stage_writes() gives, and a stage that drives a code puts it and its
 * FPEX on the lines [pp. 64, 74-75].
 */
void
w64_apply(const fpu_range_t *range, fpu_control_t *control,
    const fpu_result_t *stage, fpu_stage_kind_t kind, uint32_t position)
{
	stage_slots_t s = slots_of(range, kind);
	fpu_due_t due = { stage->clock, kind, position, stage };
	write_t writes[WRITES_MAX];
	bool code = (stage->writes & FPU_WRITE_CODE) != 0;
	bool joins = control->fpex_clock == stage->clock;

	for (uint32_t n = range->first; n < range->first + range->count; n++) {
		uint32_t count = stage_writes(range, &due, n, writes);

		apply_writes(range, n, writes, count);
		if (code) {
			uint8_t byte = s.code[fpu_at(n, s.count, position)];
			uint8_t lines = range->nodes.w64_lines[n];

			range->nodes.w64_lines[n] = fpex_after(
			    (uint8_t)((lines & CODE_FPEX) | (byte & CODE_MASK)),
			    joins, (byte & CODE_FPEX) != 0);
		}
	}
	if ((stage->writes & FPU_WRITE_DREG) != 0)
		set_reg_written(control, stage->dreg);
	if ((stage->writes & FPU_WRITE_REG) != 0)
		set_reg_written(control, stage->reg);
	if ((stage->writes & FPU_WRITE_TEMP) != 0)
		fpu_set_written(control, stage->temp == LATCH_T0 ?
		    FPU_CLASS_W64_T0 : FPU_CLASS_W64_T1);
	if (code) {
		fpu_set_written(control, FPU_CLASS_W64_CODE);
		control->code_clock = stage->clock;
		control->fpex_clock = stage->clock;
	}
}

/*
 * Commit word c: the stages due at the end of c land and leave the next
 * control state, then the word's loads apply in list order, each FPEX a
 * load writes being an event of clock c. The control state is the one
 * being installed.
 */
void
w64_commit(fpu_range_t *range, uint64_t c)
{
	fpu_control_t *control = range->control;
	const fpu_loads_t *loads = range->loads;
	fpu_due_t due[FPU_DUE_MAX];
	uint32_t ndue = stages_due(control, c, due);
	write_t writes[WRITES_MAX];

	for (uint32_t i = 0; i < ndue; i++) {
		fpu_result_t *stage = due[i].kind == FPU_STAGE_LONG ?
		    &control->longop[due[i].position] :
		    &control->result[due[i].position];

		w64_apply(range, control, stage, due[i].kind, due[i].position);
		bzero(stage, sizeof(*stage));
	}
	for (uint32_t k = 0; k < loads->nloads; k++) {
		const fpu_load_t *load = &loads->load[k];
		bool joins = control->fpex_clock == c;
		bool fpex, writes_fpex = false;

		for (uint32_t n = range->first; n < range->first + range->count;
		    n++) {
			uint32_t word = *fpu_load_value(range, k, n);
			uint32_t count = load_writes(range, k, n, writes);

			apply_writes(range, n, writes, count);
			writes_fpex = load_writes_fpex(load, word, &fpex);
			if (writes_fpex)
				range->nodes.w64_lines[n] = fpex_after(
				    range->nodes.w64_lines[n], joins, fpex);
		}
		if (writes_fpex)
			control->fpex_clock = c;
	}
}

/*
 * The writes that land at the end of an issuing word: the stages due
 * then, found once per issue since they are control state, and the
 * word's loads as the issue has added them so far.
 */
typedef struct word_end {
	const fpu_range_t	*range;
	fpu_due_t		 due[FPU_DUE_MAX];
	uint32_t		 ndue;
} word_end_t;

static void
word_end_init(word_end_t *end, const fpu_range_t *range, uint64_t c)
{
	end->range = range;
	end->ndue = stages_due(range->control, c, end->due);
}

static uint32_t
word_end_loads(const word_end_t *end)
{
	return (end->range->loads != NULL ? end->range->loads->nloads : 0);
}

/*
 * Node n's place as the end of the word leaves it: the current state,
 * then the writes of the stages due, then the word's loads, as commit
 * applies them.
 */
static uint64_t
w64_end_of_word(const word_end_t *end, uint32_t n, place_t place)
{
	const fpu_range_t *range = end->range;
	uint64_t v = place_get(range, n, place);
	write_t writes[WRITES_MAX];

	for (uint32_t i = 0; i < end->ndue; i++) {
		uint32_t count = stage_writes(range, &end->due[i], n, writes);

		v = writes_leave(writes, count, place, v);
	}
	for (uint32_t k = 0; k < word_end_loads(end); k++) {
		uint32_t count = load_writes(range, k, n, writes);

		v = writes_leave(writes, count, place, v);
	}
	return (v);
}

/*
 * Whether a stage due at the end of the word writes the place. A write's
 * place does not depend on the node, so the range's first node stands
 * for all.
 */
static bool
stage_writes_at(const word_end_t *end, place_t place)
{
	const fpu_range_t *range = end->range;
	write_t writes[WRITES_MAX];

	for (uint32_t i = 0; i < end->ndue; i++) {
		uint32_t count = stage_writes(range, &end->due[i],
		    range->first, writes);

		if (writes_name(writes, count, place))
			return (true);
	}
	return (false);
}

/* Whether a stage or a load writes the place at the end of the word. */
static bool
written_at(const word_end_t *end, place_t place)
{
	const fpu_range_t *range = end->range;
	write_t writes[WRITES_MAX];

	if (stage_writes_at(end, place))
		return (true);
	for (uint32_t k = 0; k < word_end_loads(end); k++) {
		uint32_t count = load_writes(range, k, range->first, writes);

		if (writes_name(writes, count, place))
			return (true);
	}
	return (false);
}

/* --- One issue ------------------------------------------------------------ */

/* The entry of each W64_READ_ bit, in bit order. */
static const cm2_inference_t reading_inferences[] = {
	CM2_INFERENCE_WTL3164_UNDERFLOW,
	CM2_INFERENCE_WTL3164_EXCEPTIONS,
	CM2_INFERENCE_WTL3164_DENORMAL_OPERAND,
	CM2_INFERENCE_WTL3164_TRAP_RESULTS,
	CM2_INFERENCE_WTL3164_CONVERSIONS,
	CM2_INFERENCE_WTL3164_COMPARE,
	CM2_INFERENCE_WTL3164_DNRM_FPEX,
	CM2_INFERENCE_WTL3164_STATUS_CLASSES,
	CM2_INFERENCE_WTL3164_UNF_CONTROL,
	CM2_INFERENCE_WTL3164_UNROUNDED,
	CM2_INFERENCE_WTL3164_INX_ENABLE,
};
#define READINGS	CM2_NITEMS(reading_inferences)

/* What the issue rests on, gathered while it runs and recorded at its end. */
typedef struct issue_facts {
	uint32_t	readings;		/* W64_READ_ bits */
	uint32_t	reading_node[READINGS];
	bool		unwritten;		/* fpu-power-up-zero */
	uint32_t	unwritten_node;
	bool		bypass;			/* wtl3164-bypass */
} issue_facts_t;

/* Everything one issue reads and decides, the same in every node. */
typedef struct issue {
	fpu_range_t		*range;
	uint64_t		 c;
	const w64_function_t	*row;		/* NULL: a reserved encoding */
	instr_t			 in;		/* the code word it executes */
	xfer_t			 xfer;
	bool			 excr;		/* issued from the code
						   register */
	bool			 bus_loads;	/* a load takes the float bus */
	word_end_t		 end;		/* what lands at the end of c */
	issue_facts_t		 facts;
} issue_t;

/* The issue's kind; a reserved encoding issues as a NOP does. */
static w64_kind_t
kind_of(const issue_t *is)
{
	return (is->row != NULL ? (w64_kind_t)is->row->kind : W64_KIND_NOP);
}

static void
note_readings(issue_facts_t *facts, uint32_t readings, uint32_t n)
{
	for (uint32_t i = 0; i < READINGS; i++) {
		uint32_t bit = UINT32_C(1) << i;

		if ((readings & bit) == 0 || (facts->readings & bit) != 0)
			continue;
		facts->readings |= bit;
		facts->reading_node[i] = n;
	}
}

static void
note_unwritten(issue_facts_t *facts, uint32_t n)
{
	if (facts->unwritten)
		return;
	facts->unwritten = true;
	facts->unwritten_node = n;
}

/*
 * Whether reading these halves of a class pair reads an unwritten one,
 * in written as given.
 */
static bool
halves_unwritten(const fpu_control_t *written, uint32_t first_class,
    bool low, bool high)
{
	return ((low && !fpu_class_written(written, first_class +
	    FPU_CLASS_LOW_HALF)) || (high && !fpu_class_written(written,
	    first_class + FPU_CLASS_HIGH_HALF)));
}

/*
 * Node n's register r as an operand or a store reads it in the issuing
 * word: as it stands, or with SR1's bypass bit set in the node and a
 * write landing at the end of the word, as the end of the word leaves it
 * [pp. 47-50] (wtl3164-bypass). An operand reads bits 63:32, and with
 * whole the low half too.
 */
static uint64_t
read_reg(issue_t *is, uint32_t n, uint32_t r, bool whole)
{
	const fpu_range_t *range = is->range;
	place_t place = { PLACE_REG, r };
	uint32_t first_class = FPU_CLASS_W64_REG + 2 * r;
	bool bypassed = false;

	if (written_at(&is->end, place)) {
		is->facts.bypass = true;
		if (!fpu_class_written(range->control, FPU_CLASS_W64_SR +
		    SR_IO))
			note_unwritten(&is->facts, n);
		bypassed = (*sr_of(range, n, SR_IO) & SR1_BYPASS) != 0;
	}
	if (bypassed) {
		/*
		 * A landing stage fills the whole register, and the word's
		 * load has set its halves' bits in the next state.
		 */
		if (halves_unwritten(range->next, first_class, whole, true) &&
		    !stage_writes_at(&is->end, place))
			note_unwritten(&is->facts, n);
		return (w64_end_of_word(&is->end, n, place));
	}
	if (halves_unwritten(range->control, first_class, whole, true))
		note_unwritten(&is->facts, n);
	return (*reg_of(range, n, r));
}

/* Node n's X or Y, which is always bypassed [p. 47]. */
static uint64_t
read_input(issue_t *is, uint32_t n, uint32_t which, bool whole)
{
	uint32_t first_class = which == XYT_X ? FPU_CLASS_W64_X :
	    FPU_CLASS_W64_Y;

	if (halves_unwritten(is->range->next, first_class, whole, true))
		note_unwritten(&is->facts, n);
	return (w64_end_of_word(&is->end, n, (place_t){ PLACE_XYT,
	    which }));
}

/*
 * Node n's operand by its select: AAIN and MAIN choose R[AADD] or X,
 * ABIN and MBIN R[BADD] or Y [p. 152].
 */
static uint64_t
read_operand(issue_t *is, uint32_t n, uint8_t select, bool whole)
{
	const instr_t *in = &is->in;

	switch ((w64_select_t)select) {
	case W64_SEL_MAIN:
		return (in->main_sel ? read_reg(is, n, in->aadd, whole) :
		    read_input(is, n, XYT_X, whole));
	case W64_SEL_AAIN:
		return (in->aain ? read_reg(is, n, in->aadd, whole) :
		    read_input(is, n, XYT_X, whole));
	case W64_SEL_MBIN:
		return (in->mbin ? read_reg(is, n, in->badd, whole) :
		    read_input(is, n, XYT_Y, whole));
	case W64_SEL_ABIN:
		return (in->abin ? read_reg(is, n, in->badd, whole) :
		    read_input(is, n, XYT_Y, whole));
	case W64_SEL_NONE:
		break;
	}
	return (0);
}

/* The entry an issue of a function records whatever its operands. */
static cm2_inference_t
issue_entry(w64_operation_t op)
{
	switch (op) {
	case W64_ADDI:
	case W64_SUBRI:
	case W64_ADDI_CARRY:
	case W64_SUBRI_CARRY:
	case W64_MULIL:
	case W64_MULIM:
	case W64_ABSI:
	case W64_NEGI:
	case W64_ADDIC:
	case W64_NEGIB:
		return (CM2_INFERENCE_WTL3164_INTEGER_RESULTS);
	case W64_AND:
	case W64_OR:
	case W64_XOR:
	case W64_MOV:
	case W64_CLR:
	case W64_NEG:
	case W64_NOT:
	case W64_MIN:
	case W64_MAX:
	case W64_SLL:
	case W64_SCL:
	case W64_SLR:
	case W64_SAR:
		return (CM2_INFERENCE_WTL3164_LOGICAL);
	case W64_WRAP:
	case W64_UNWRAP:
	case W64_UNWRAP_INEXACT:
		return (CM2_INFERENCE_WTL3164_WRAP);
	case W64_ADD:
	case W64_SUB:
	case W64_MUL:
	case W64_DIV:
	case W64_SQRT:
	case W64_CMP:
	case W64_FIX:
	case W64_FIXR:
	case W64_FLOAT:
	case W64_CNVT:
	case W64_MUL_SS:
	case W64_MUL_SD:
	case W64_ABS:
	case W64_PASS:
		break;
	}
	return (CM2_INFERENCE_COUNT);
}

/*
 * The logical functions, which change no status register [p. 81] and
 * round nothing (wtl3164-logical), so they read neither SR0 nor SR2.
 */
static bool
is_logical(w64_operation_t op)
{
	return (issue_entry(op) == CM2_INFERENCE_WTL3164_LOGICAL);
}

/* The integer functions that add the carry. */
static bool
reads_carry(w64_operation_t op)
{
	return (op == W64_ADDI_CARRY || op == W64_SUBRI_CARRY ||
	    op == W64_ADDIC || op == W64_NEGIB);
}

/*
 * The request of one lane: the operation under node n's SR0 and SR2 as
 * earlier words left them, a mode change taking effect in the next word
 * [p. 66]; a carry form's carry as the end of the word leaves SR11 bit
 * 4, so it takes a carry written at w - 2 [p. 82]; a compare's condition,
 * 2 AAIN + ABIN [p. 114].
 */
static void
fill_request(issue_t *is, uint32_t n, w64_operation_t op, bool dbl,
    uint64_t a, uint64_t b, w64_request_t *request)
{
	const fpu_range_t *range = is->range;
	const fpu_control_t *control = range->control;

	if (!is_logical(op) && (!fpu_class_written(control,
	    FPU_CLASS_W64_SR + SR_CONTROL) || !fpu_class_written(control,
	    FPU_CLASS_W64_SR + SR_ENABLES)))
		note_unwritten(&is->facts, n);
	request->op = op;
	request->double_precision = dbl;
	request->a = a;
	request->b = b;
	request->sr0 = *sr_of(range, n, SR_CONTROL);
	request->sr2 = *sr_of(range, n, SR_ENABLES);
	request->condition = (w64_condition_t)((is->in.aain ? 2 : 0) |
	    (is->in.abin ? 1 : 0));
	request->carry = false;
	if (reads_carry(op)) {
		if (!fpu_class_written(control, FPU_CLASS_W64_SR + SR_UNIT))
			note_unwritten(&is->facts, n);
		request->carry = (w64_end_of_word(&is->end, n,
		    (place_t){ PLACE_SR, SR_UNIT }) & SR11_CARRY) != 0;
	}
}

/* The fast path's operation for a request, or false for none. */
static bool
fast_op_of(w64_operation_t op, fpu_fast_op_t *fast)
{
	if (op == W64_ADD)
		*fast = FPU_FAST_ADD;
	else if (op == W64_SUB)
		*fast = FPU_FAST_SUB;
	else if (op == W64_MUL)
		*fast = FPU_FAST_MUL;
	else
		return (false);
	return (true);
}

/*
 * The arithmetic of up to FPU_BLOCK_NODES lanes, all one operation, the
 * first in node `first`: with fpu-host on, single-precision lanes of
 * nodes rounding to nearest that fall inside the domain on the host's
 * arithmetic, every other lane through the wrapper (w64_fast_outcome()
 * for the in-domain lanes). Whichever path computed a lane, the issue
 * notes the readings w64_readings() finds in its request and outcome.
 */
static void
compute_lanes(issue_t *is, uint32_t first, const w64_request_t *requests,
    uint32_t lanes, w64_outcome_t *outcomes)
{
	const fpu_range_t *range = is->range;
	uint32_t a[FPU_BLOCK_NODES], b[FPU_BLOCK_NODES], value[FPU_BLOCK_NODES];
	bool inexact[FPU_BLOCK_NODES];
	uint32_t in_domain = 0, candidates = 0;
	fpu_fast_op_t op;

	if (lanes > 0 && range->config->host_fast &&
	    !requests[0].double_precision &&
	    fast_op_of(requests[0].op, &op)) {
		for (uint32_t j = 0; j < lanes; j++) {
			a[j] = (uint32_t)(requests[j].a >> 32);
			b[j] = (uint32_t)(requests[j].b >> 32);
			if ((requests[j].sr0 & W64_SR0_ROUNDING_MASK) ==
			    W64_ROUND_NEAREST << W64_SR0_ROUNDING_SHIFT)
				candidates |= UINT32_C(1) << j;
		}
		if (candidates != 0)
			in_domain = fpu_fast_lanes(op, a, b, lanes, value,
			    inexact) & candidates;
	}
	for (uint32_t j = 0; j < lanes; j++) {
		if ((in_domain >> j & 1) != 0)
			w64_fast_outcome(value[j], inexact[j], requests[j].sr2,
			    &outcomes[j]);
		else
			w64_arith(&requests[j], &outcomes[j]);
		note_readings(&is->facts, w64_readings(&requests[j],
		    &outcomes[j]), first + j);
	}
}

/*
 * A stage's code byte: the status code, the FPEX its result exceptions
 * raise, the carry and the compare's condition.
 */
static uint8_t
stage_code(const w64_outcome_t *out)
{
	return ((uint8_t)((out->code & CODE_MASK) |
	    (out->result_fpex ? CODE_FPEX : 0) | (out->carry ? CODE_CARRY : 0) |
	    (out->condition ? CODE_CONDITION : 0)));
}

/* The source load's value: the source exceptions and their FPEX. */
static uint32_t
source_value(const w64_outcome_t *out)
{
	return ((uint32_t)(out->exceptions & W64_EXC_SOURCE) |
	    (out->source_fpex ? SOURCE_FPEX : 0));
}

static uint8_t
result_exceptions(const w64_outcome_t *out)
{
	return ((uint8_t)(out->exceptions & ~W64_EXC_SOURCE));
}

/* Fill a stage of the next control state. */
static void
schedule(fpu_result_t *stage, uint64_t clock, uint16_t writes, uint32_t reg,
    uint32_t dreg, uint32_t temp)
{
	stage->clock = clock;
	stage->writes = writes;
	stage->reg = (writes & FPU_WRITE_REG) != 0 ? (uint8_t)reg : 0;
	stage->dreg = (writes & FPU_WRITE_DREG) != 0 ? (uint8_t)dreg : 0;
	stage->temp = (writes & FPU_WRITE_TEMP) != 0 ? (uint8_t)temp : 0;
}

/*
 * The issue's source load, for an instruction that drives a code: its
 * source exceptions join SR3, and their FPEX is raised, at the end of
 * the issue word [pp. 74-75]. Every node takes a value, so FPEX is
 * written in every node, 0 or 1. The values start at zero, so a read of
 * the end of the word before the lanes fill them sees no source
 * exception.
 */
static uint32_t
add_source_load(issue_t *is)
{
	fpu_range_t *range = is->range;
	uint32_t k = fpu_add_load(range, FPU_LOAD_SOURCE, FPU_PART_WORD, 0);

	for (uint32_t n = range->first; n < range->first + range->count; n++)
		*fpu_load_value(range, k, n) = 0;
	return (k);
}

/*
 * Whether the result stage of the next control state that lands at the
 * end of clock and a long stage landing then both drive a code, with
 * codes that differ in some node: the lines keep the result stage's,
 * applied last (wtl3164-same-clock-code).
 */
static void
note_same_clock_code(const issue_t *is, uint64_t clock)
{
	const fpu_range_t *range = is->range;
	const fpu_control_t *next = range->next;
	uint32_t position = fpu_result_position(clock);
	const fpu_result_t *result = &next->result[position];

	if (!fpu_result_full(result) || result->clock != clock ||
	    (result->writes & FPU_WRITE_CODE) == 0)
		return;
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		const fpu_result_t *stage = &next->longop[p];

		if (!fpu_result_full(stage) || stage->clock != clock ||
		    (stage->writes & FPU_WRITE_CODE) == 0)
			continue;
		for (uint32_t n = range->first; n < range->first + range->count;
		    n++) {
			uint8_t long_code = range->nodes.w64_longop_code[
			    fpu_at(n, FPU_LONG_STAGES, p)];
			uint8_t code = range->nodes.w64_result_code[fpu_at(n,
			    FPU_RESULT_STAGES, position)];

			if (((long_code ^ code) & CODE_MASK) != 0) {
				fpu_record(range,
				    CM2_INFERENCE_WTL3164_SAME_CLOCK_CODE, n);
				return;
			}
		}
	}
}

/*
 * One unit's result, or a compare's code and condition, landing at the
 * end of w + 2 in the result stage of that clock [pp. 50-53]: the ALU's
 * value as the stage's C value, written to R[CADD], the multiplier's as
 * its D value, written to R[DADD] [pp. 42-43].
 */
static void
issue_result(issue_t *is)
{
	fpu_range_t *range = is->range;
	const w64_function_t *row = is->row;
	uint64_t clock = is->c + FPU_W64_RESULT_LATENCY;
	uint32_t position = fpu_result_position(clock);
	stage_slots_t s = slots_of(range, FPU_STAGE_RESULT);
	bool code = (row->writes & FPU_WRITE_CODE) != 0;
	w64_request_t requests[FPU_BLOCK_NODES];
	w64_outcome_t outcomes[FPU_BLOCK_NODES];
	cm2_inference_t entry = issue_entry((w64_operation_t)row->op);
	bool dbl = row_double(row);
	bool whole = row_whole(row);
	uint32_t source = 0;

	if (!fpu_stage_free(range, "result", position,
	    fpu_result_full(&range->control->result[position]), is->c))
		return;
	if (code)
		source = add_source_load(is);
	for (uint32_t done = 0; done < range->count; done += FPU_BLOCK_NODES) {
		uint32_t lanes = range->count - done;

		if (lanes > FPU_BLOCK_NODES)
			lanes = FPU_BLOCK_NODES;
		for (uint32_t j = 0; j < lanes; j++) {
			uint32_t n = range->first + done + j;
			uint64_t a = read_operand(is, n, row->a, whole);
			uint64_t b = read_operand(is, n, row->b, whole);

			fill_request(is, n, (w64_operation_t)row->op, dbl, a, b,
			    &requests[j]);
		}
		compute_lanes(is, range->first + done, requests, lanes,
		    outcomes);
		for (uint32_t j = 0; j < lanes; j++) {
			uint32_t n = range->first + done + j;
			size_t at = fpu_at(n, s.count, position);
			const w64_outcome_t *out = &outcomes[j];

			s.c[at] = (row->writes & FPU_WRITE_REG) != 0 ?
			    out->value : 0;
			s.d[at] = (row->writes & FPU_WRITE_DREG) != 0 ?
			    out->value : 0;
			s.exc[at] = result_exceptions(out);
			s.code[at] = stage_code(out);
			if (code)
				*fpu_load_value(range, source, n) =
				    source_value(out);
		}
	}
	schedule(&range->next->result[position], clock, row->writes,
	    is->in.cadd, is->in.dadd, 0);
	note_same_clock_code(is, clock);
	if (entry != CM2_INFERENCE_COUNT)
		fpu_record(range, entry, CM2_ARRAY_NO_CHIP);
}

/* A long operation's latency L (wtl3164-divide-timing). */
static uint32_t
long_latency(w64_operation_t op, bool dbl)
{
	if (op == W64_SQRT)
		return (dbl ? FPU_W64_SQRT_DOUBLE_LATENCY :
		    FPU_W64_SQRT_SINGLE_LATENCY);
	return (dbl ? FPU_W64_DIV_DOUBLE_LATENCY : FPU_W64_DIV_SINGLE_LATENCY);
}

/* The first long stage the current control state leaves empty, or -1. */
static int
free_long_stage(const fpu_control_t *control)
{
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		if (!fpu_result_full(&control->longop[p]))
			return ((int)p);
	}
	return (-1);
}

/*
 * Whether a long operation in flight lands at the end of `from` or later.
 * One landing at c + 2 or later has not reached the multiplier's second
 * stage, whose unload starts at c or later, and a long issue at c is then
 * ignored [p. 60].
 */
static bool
long_lands_from(const fpu_control_t *control, uint64_t from)
{
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		if (fpu_result_full(&control->longop[p]) &&
		    control->longop[p].clock >= from)
			return (true);
	}
	return (false);
}

/*
 * A divide or square root, read through the multiplier's selects in its
 * issue word and landing in R[DADD] at the end of w + L [pp. 58-60]. In
 * order:
 * 1. an issue while a long operation lands at w + 2 or later is ignored
 *    [pp. 60, 100]: it writes nothing, raises nothing and drives no code;
 *    its transfer happens and the code register takes its word
 *    (wtl3164-divide-overlap);
 * 2. an accepted issue finds every long operation in flight landing by
 *    w + 1, so at most one long stage full, and takes an empty one,
 *    whose slots no stage of the state before the bundle owns;
 * 3. compute into the taken stage's slots and schedule it; its source
 *    exceptions go to the issue's source load, raising FPEX at the end
 *    of the issue word (wtl3164-long-source-fpex).
 */
static void
issue_long(issue_t *is)
{
	fpu_range_t *range = is->range;
	const w64_function_t *row = is->row;
	bool dbl = row_double(row);
	bool whole = row_whole(row);
	uint64_t clock = is->c + long_latency((w64_operation_t)row->op, dbl);
	stage_slots_t s = slots_of(range, FPU_STAGE_LONG);
	w64_request_t requests[FPU_BLOCK_NODES];
	w64_outcome_t outcomes[FPU_BLOCK_NODES];
	bool raised = false;
	uint32_t source;
	int taken;

	if (long_lands_from(range->control, is->c + 2)) {
		fpu_record(range, CM2_INFERENCE_WTL3164_DIVIDE_OVERLAP,
		    CM2_ARRAY_NO_CHIP);
		return;
	}
	if (long_lands_from(range->control, is->c))
		fpu_record(range, CM2_INFERENCE_WTL3164_DIVIDE_OVERLAP,
		    CM2_ARRAY_NO_CHIP);
	taken = free_long_stage(range->control);
	if (taken < 0) {
		fpu_fail(range, "fpu: no long stage is free at clock %llu",
		    (unsigned long long)is->c);
		return;
	}
	source = add_source_load(is);
	for (uint32_t done = 0; done < range->count; done += FPU_BLOCK_NODES) {
		uint32_t lanes = range->count - done;

		if (lanes > FPU_BLOCK_NODES)
			lanes = FPU_BLOCK_NODES;
		for (uint32_t j = 0; j < lanes; j++) {
			uint32_t n = range->first + done + j;
			uint64_t a = read_operand(is, n, row->a, whole);
			uint64_t b = read_operand(is, n, row->b, whole);

			fill_request(is, n, (w64_operation_t)row->op, dbl, a, b,
			    &requests[j]);
		}
		compute_lanes(is, range->first + done, requests, lanes,
		    outcomes);
		for (uint32_t j = 0; j < lanes; j++) {
			uint32_t n = range->first + done + j;
			size_t at = fpu_at(n, s.count, (uint32_t)taken);
			const w64_outcome_t *out = &outcomes[j];

			s.d[at] = out->value;
			s.exc[at] = result_exceptions(out);
			s.code[at] = (uint8_t)(stage_code(out) &
			    (CODE_MASK | CODE_FPEX));
			*fpu_load_value(range, source, n) = source_value(out);
			raised |= (out->exceptions & W64_EXC_SOURCE) != 0;
		}
	}
	schedule(&range->next->longop[taken], clock, row->writes, 0,
	    is->in.dadd, 0);
	if (raised)
		fpu_record(range, CM2_INFERENCE_WTL3164_LONG_SOURCE_FPEX,
		    CM2_ARRAY_NO_CHIP);
	fpu_record(range, CM2_INFERENCE_WTL3164_DIVIDE_TIMING,
	    CM2_ARRAY_NO_CHIP);
}

/*
 * The latch a chained form's product goes to and its add reads: T0 for
 * (AAIN, ABIN) (0, 0), T1 for (1, 0) and none for (0, 1) [p. 153]. No row
 * matches (1, 1).
 */
static uint32_t
chain_latch(const instr_t *in)
{
	if (in->abin)
		return (LATCH_NONE);
	return (in->aain ? LATCH_T1 : LATCH_T0);
}

/*
 * V, a chained add's second operand: R[BADD] for (AAIN, ABIN) (0, 1),
 * and otherwise the latch as the end of the issue word leaves it, the
 * product of a chained multiply into it two or more words earlier
 * [pp. 61-63].
 */
static uint64_t
read_chain_v(issue_t *is, uint32_t n, uint32_t latch)
{
	const fpu_range_t *range = is->range;
	uint32_t latch_class;
	place_t place;

	if (latch == LATCH_NONE)
		return (read_reg(is, n, is->in.badd, row_double(is->row)));
	latch_class = latch == LATCH_T0 ? FPU_CLASS_W64_T0 : FPU_CLASS_W64_T1;
	place = (place_t){ PLACE_XYT, XYT_T0 + latch - LATCH_T0 };
	if (!fpu_class_written(range->control, latch_class) &&
	    !stage_writes_at(&is->end, place))
		note_unwritten(&is->facts, n);
	return (w64_end_of_word(&is->end, n, place));
}

/*
 * The multiplier's operation: the listed product, but a chained form
 * with MBIN 0 passes as FPASS or DFPASS does (wtl3164-chained); FFDMUL's
 * and FDDMUL's rows fix MBIN at 1, so only W64_MUL passes.
 */
static w64_operation_t
product_operation(const issue_t *is)
{
	if (is->row->kind == W64_KIND_CHAINED && !is->in.mbin)
		return (W64_PASS);
	return ((w64_operation_t)is->row->product);
}

/*
 * Node n's multiplier operands. A concurrent form's are the MAIN and
 * MBIN operands [p. 152]; a chained form's are X (MAIN 0) or Y (MAIN 1)
 * and R[BADD], none with MBIN 0 [p. 153], both doubles in the double
 * forms but FFDMUL, which multiplies two singles, and FDDMUL, a single X
 * or Y by a double R[BADD] [pp. 120-121].
 */
static void
product_operands(issue_t *is, uint32_t n, uint64_t *x, uint64_t *y)
{
	const w64_function_t *row = is->row;
	const instr_t *in = &is->in;
	bool dbl = row_double(row);

	if (row->kind == W64_KIND_CONCURRENT) {
		*x = read_operand(is, n, W64_SEL_MAIN, dbl);
		*y = read_operand(is, n, W64_SEL_MBIN, dbl);
		return;
	}
	*x = read_input(is, n, in->main_sel ? XYT_Y : XYT_X,
	    dbl && row->product == W64_MUL);
	*y = in->mbin ? read_reg(is, n, in->badd,
	    dbl && row->product != W64_MUL_SS) : 0;
}

/*
 * Node n's ALU operands, in order. A concurrent form's are the row's
 * operands [p. 152]; a chained form's are R[AADD] and V, the latch's
 * product or R[BADD] (read_chain_v()), V first where the row says
 * [pp. 61-63, 153].
 */
static void
sum_operands(issue_t *is, uint32_t n, uint32_t latch, uint64_t *first,
    uint64_t *second)
{
	const w64_function_t *row = is->row;
	bool dbl = row_double(row);
	uint64_t r, v;

	if (row->kind == W64_KIND_CONCURRENT) {
		*first = read_operand(is, n, row->a, dbl);
		*second = read_operand(is, n, row->b, dbl);
		return;
	}
	r = read_reg(is, n, is->in.aadd, dbl);
	v = read_chain_v(is, n, latch);
	*first = row->v_first ? v : r;
	*second = row->v_first ? r : v;
}

/*
 * The two units in one word, a concurrent or a chained form: for each
 * block of nodes, read the multiplier's operands and compute the
 * product, read the ALU's and compute the sum, then combine the two into
 * the stage. Both land at the end of w + 2, the register keeping the sum
 * where CADD and DADD are one [p. 45], and the lines the ALU's code; the
 * two operations' exceptions are ORed.
 * - A concurrent form [pp. 116-118, 152]: the product into R[DADD], the
 *   sum into R[CADD].
 * - A chained form [pp. 61-63, 119-121, 153]: the product into R[DADD]
 *   and the latch chain_latch() names, the sum into R[CADD].
 */
static void
issue_both_units(issue_t *is)
{
	fpu_range_t *range = is->range;
	const w64_function_t *row = is->row;
	const instr_t *in = &is->in;
	bool chained = row->kind == W64_KIND_CHAINED;
	uint64_t clock = is->c + FPU_W64_RESULT_LATENCY;
	uint32_t position = fpu_result_position(clock);
	stage_slots_t s = slots_of(range, FPU_STAGE_RESULT);
	uint32_t latch = chained ? chain_latch(in) : LATCH_NONE;
	uint16_t writes = (uint16_t)(row->writes |
	    (latch != LATCH_NONE ? FPU_WRITE_TEMP : 0));
	bool dbl = row_double(row);
	w64_operation_t product = product_operation(is);
	w64_request_t product_requests[FPU_BLOCK_NODES];
	w64_request_t sum_requests[FPU_BLOCK_NODES];
	w64_outcome_t products[FPU_BLOCK_NODES], sums[FPU_BLOCK_NODES];
	bool codes_differ = false;
	uint32_t source;

	if (!fpu_stage_free(range, "result", position,
	    fpu_result_full(&range->control->result[position]), is->c))
		return;
	source = add_source_load(is);
	for (uint32_t done = 0; done < range->count; done += FPU_BLOCK_NODES) {
		uint32_t first = range->first + done;
		uint32_t lanes = range->count - done;

		if (lanes > FPU_BLOCK_NODES)
			lanes = FPU_BLOCK_NODES;
		for (uint32_t j = 0; j < lanes; j++) {
			uint64_t x, y;

			product_operands(is, first + j, &x, &y);
			fill_request(is, first + j, product, dbl, x, y,
			    &product_requests[j]);
		}
		compute_lanes(is, first, product_requests, lanes, products);
		for (uint32_t j = 0; j < lanes; j++) {
			uint64_t a, b;

			sum_operands(is, first + j, latch, &a, &b);
			fill_request(is, first + j, (w64_operation_t)row->op,
			    dbl, a, b, &sum_requests[j]);
		}
		compute_lanes(is, first, sum_requests, lanes, sums);
		for (uint32_t j = 0; j < lanes; j++) {
			uint32_t n = first + j;
			size_t at = fpu_at(n, s.count, position);
			w64_outcome_t both = sums[j];

			both.exceptions |= products[j].exceptions;
			both.source_fpex |= products[j].source_fpex;
			both.result_fpex |= products[j].result_fpex;
			codes_differ |= products[j].code != sums[j].code;
			s.c[at] = sums[j].value;
			s.d[at] = products[j].value;
			s.exc[at] = result_exceptions(&both);
			s.code[at] = stage_code(&both);
			*fpu_load_value(range, source, n) = source_value(&both);
		}
	}
	schedule(&range->next->result[position], clock, writes, in->cadd,
	    in->dadd, latch);
	if (codes_differ)
		fpu_record(range, CM2_INFERENCE_WTL3164_SAME_CLOCK_CODE,
		    CM2_ARRAY_NO_CHIP);
	note_same_clock_code(is, clock);
	if (chained)
		fpu_record(range, CM2_INFERENCE_WTL3164_CHAINED,
		    CM2_ARRAY_NO_CHIP);
}

/* Whether any node's bus word sets a bit below a transfer's byte. */
static bool
low_bus_bits(const fpu_range_t *range, const uint32_t *bus)
{
	for (uint32_t j = 0; j < range->count; j++) {
		if ((bus[j] & ((UINT32_C(1) << SR_BYTE_SHIFT) - 1)) != 0)
			return (true);
	}
	return (false);
}

/*
 * The word's transfer loads from the float bus, landing at its end: X, Y
 * or R[EFADD] by XCNT [pp. 15-19]. A load of one half leaves a landing
 * result's other half (wtl3164-load-supersedes).
 */
static void
issue_transfer_loads(issue_t *is, const uint32_t *bus)
{
	fpu_range_t *range = is->range;
	fpu_control_t *next = range->next;
	const xfer_t *x = &is->xfer;
	bool to_x = x->kind == XFER_X || x->kind == XFER_X_REG;
	bool to_reg = x->kind == XFER_REG || x->kind == XFER_X_REG;
	uint32_t k;

	if (to_x || x->kind == XFER_Y) {
		k = fpu_add_load(range, to_x ? FPU_LOAD_X : FPU_LOAD_Y,
		    x->part, 0);
		for (uint32_t j = 0; j < range->count; j++)
			*fpu_load_value(range, k, range->first + j) = bus[j];
		set_part_written(next, to_x ? FPU_CLASS_W64_X :
		    FPU_CLASS_W64_Y, x->part);
		is->bus_loads = true;
	}
	if (to_reg) {
		k = fpu_add_load(range, FPU_LOAD_REG, x->part, is->in.efadd);
		for (uint32_t j = 0; j < range->count; j++)
			*fpu_load_value(range, k, range->first + j) = bus[j];
		set_part_written(next, FPU_CLASS_W64_REG + 2 * is->in.efadd,
		    x->part);
		is->bus_loads = true;
		if (x->part != FPU_PART_INTEGER && stage_writes_at(&is->end,
		    (place_t){ PLACE_REG, is->in.efadd }))
			fpu_record(range,
			    CM2_INFERENCE_WTL3164_LOAD_SUPERSEDES,
			    CM2_ARRAY_NO_CHIP);
	}
}

/*
 * Whether a load the word makes writes a mode register, SR0, SR1 or
 * SR2: a status load of one of them, or RESET [p. 140].
 */
static bool
loads_write_modes(const word_end_t *end)
{
	const fpu_range_t *range = end->range;
	write_t writes[WRITES_MAX];

	for (uint32_t k = 0; k < word_end_loads(end); k++) {
		uint32_t count = load_writes(range, k, range->first, writes);

		for (uint32_t sr = SR_CONTROL; sr <= SR_ENABLES; sr++) {
			if (writes_name(writes, count,
			    (place_t){ PLACE_SR, sr }))
				return (true);
		}
	}
	return (false);
}

/* Whether a result or long stage lands after the end of word c. */
static bool
stage_due_after(const fpu_control_t *control, uint64_t c)
{
	for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++) {
		if (fpu_result_full(&control->result[p]) &&
		    control->result[p].clock > c)
			return (true);
	}
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		if (fpu_result_full(&control->longop[p]) &&
		    control->longop[p].clock > c)
			return (true);
	}
	return (false);
}

/*
 * STATUS-LOAD of SRn from bus bits 31:24 at the end of its word
 * [pp. 69-70], bits 23:0 ignored (wtl3164-transfer-bits); the loaded
 * value supersedes whatever a landing result writes there
 * (wtl3164-load-supersedes).
 */
static void
issue_status_load(issue_t *is, const uint32_t *bus)
{
	fpu_range_t *range = is->range;
	uint32_t sr = status_index(&is->in);
	uint32_t k = fpu_add_load(range, FPU_LOAD_SR, FPU_PART_WORD, sr);

	for (uint32_t j = 0; j < range->count; j++)
		*fpu_load_value(range, k, range->first + j) =
		    bus[j] >> SR_BYTE_SHIFT;
	fpu_set_written(range->next, FPU_CLASS_W64_SR + sr);
	is->bus_loads = true;
	if (low_bus_bits(range, bus))
		fpu_record(range, CM2_INFERENCE_WTL3164_TRANSFER_BITS,
		    CM2_ARRAY_NO_CHIP);
	if (is->end.ndue > 0)
		fpu_record(range, CM2_INFERENCE_WTL3164_LOAD_SUPERSEDES,
		    CM2_ARRAY_NO_CHIP);
}

/* RESET zeroes SR0 to SR11 at the end of its word [p. 140]. */
static void
issue_reset(issue_t *is)
{
	fpu_range_t *range = is->range;
	uint32_t k = fpu_add_load(range, FPU_LOAD_SR_CLEAR, FPU_PART_WORD, 0);

	for (uint32_t j = 0; j < range->count; j++)
		*fpu_load_value(range, k, range->first + j) = 0;
	for (uint32_t i = 0; i < SR_COUNT; i++)
		fpu_set_written(range->next, FPU_CLASS_W64_SR + i);
	if (is->end.ndue > 0)
		fpu_record(range, CM2_INFERENCE_WTL3164_LOAD_SUPERSEDES,
		    CM2_ARRAY_NO_CHIP);
}

/*
 * A code register load of byte n from bus bits 31:24 [pp. 93-94], the
 * same in every node of the section (raise_stops()), replacing that byte
 * of the section's code word; bits 23:0 are ignored
 * (wtl3164-transfer-bits).
 */
static void
issue_code_load(issue_t *is, const uint32_t *bus)
{
	fpu_range_t *range = is->range;
	uint32_t n = code_index(&is->in);
	uint8_t byte = (uint8_t)(bus[0] >> SR_BYTE_SHIFT);

	range->next->code_reg = cr_with_byte(range->next->code_reg, n, byte);
	fpu_set_written(range->next, FPU_CLASS_W64_CR + n);
	is->bus_loads = true;
	if (low_bus_bits(range, bus))
		fpu_record(range, CM2_INFERENCE_WTL3164_TRANSFER_BITS,
		    CM2_ARRAY_NO_CHIP);
}

/*
 * SR11 as a STATUS-STORE at c reads it: as the end of the word leaves
 * it, but for DSR-in-progress, 1 while a long operation lands at c + 2
 * or later, so has not started its unload [p. 58], whatever a load
 * wrote [p. 81]. The chip sets the bit in the operation's third cycle
 * [p. 81]. The earliest store of SR11 after a long issue at w is at
 * w + 2, where both read 1: its static needs a word of its own, and no
 * long operation issues under that static [pp. 152, 154].
 */
static uint8_t
stored_unit_status(const issue_t *is, uint32_t n)
{
	const fpu_range_t *range = is->range;
	uint8_t sr11 = (uint8_t)w64_end_of_word(&is->end, n,
	    (place_t){ PLACE_SR, SR_UNIT });

	sr11 &= (uint8_t)~SR11_DSR;
	if (long_lands_from(range->control, is->c + 2))
		sr11 |= SR11_DSR;
	return (sr11);
}

/*
 * A store's word in the drive stage of clock w + 1 [pp. 18, 20]: a part
 * of R[EFADD] by XCNT; STATUS-STORE's register as the end of its word
 * leaves it [pp. 82-83], SR11's DSR-in-progress computed
 * (stored_unit_status()), in bits 31:24 with bits 23:0 zero
 * (wtl3164-status-store); or a code register byte in bits 31:24, the
 * rest zero [p. 93].
 */
static void
issue_store(issue_t *is)
{
	fpu_range_t *range = is->range;
	uint64_t clock = is->c + FPU_W64_DRIVE_LATENCY;
	uint32_t position = fpu_drive_position(clock);
	w64_kind_t kind = kind_of(is);
	uint32_t sr = status_index(&is->in), cr = code_index(&is->in);
	fpu_drive_t *drive;

	if (!fpu_stage_free(range, "drive", position,
	    range->control->drive[position].valid, is->c))
		return;
	for (uint32_t n = range->first; n < range->first + range->count; n++) {
		uint32_t word;

		if (kind == W64_KIND_STATUS_STORE) {
			if (!fpu_class_written(range->control,
			    FPU_CLASS_W64_SR + sr))
				note_unwritten(&is->facts, n);
			if (sr == SR_UNIT)
				word = stored_unit_status(is, n);
			else
				word = (uint32_t)(w64_end_of_word(&is->end, n,
				    (place_t){ PLACE_SR, sr }) & 0xff);
			word <<= SR_BYTE_SHIFT;
		} else if (kind == W64_KIND_CODE_STORE) {
			if (!fpu_class_written(range->control,
			    FPU_CLASS_W64_CR + cr))
				note_unwritten(&is->facts, n);
			word = (uint32_t)cr_byte(range->control->code_reg,
			    cr) << SR_BYTE_SHIFT;
		} else {
			word = part_of(read_reg(is, n, is->in.efadd,
			    is->xfer.part != FPU_PART_HIGH), is->xfer.part);
		}
		range->nodes.w64_drive[fpu_at(n, FPU_DRIVE_STAGES, position)] =
		    word;
	}
	drive = &range->next->drive[position];
	drive->valid = true;
	drive->clock = clock;
}

/*
 * Whether a result landing at the end of the issue word raised FPEX in
 * some node: a STATUS-STORE of SR11 then reads the FPEX TAKEN the model
 * sets with FPEX, a word before the chip sets it (wtl3164-fpex-taken).
 */
static bool
taken_lands(const issue_t *is)
{
	const fpu_range_t *range = is->range;
	const word_end_t *end = &is->end;

	for (uint32_t i = 0; i < end->ndue; i++) {
		stage_slots_t s = slots_of(range, end->due[i].kind);

		if ((end->due[i].stage->writes & FPU_WRITE_TAKEN) == 0)
			continue;
		for (uint32_t n = range->first; n < range->first + range->count;
		    n++) {
			if ((s.code[fpu_at(n, s.count, end->due[i].position)] &
			    CODE_FPEX) != 0)
				return (true);
		}
	}
	return (false);
}

/*
 * Whether a row's issue occupies the multiplier: a result written into D
 * is the multiplier's, one written into C the ALU's, and a compare is a
 * multiplier instruction [p. 152]; a chained row writes both. A divide or
 * square root occupies the divide unit alone [p. 58], though it lands in
 * D, and a transfer, NOP or reserved encoding writes no result.
 */
static bool
occupies_multiplier(const w64_function_t *row)
{
	return (row->kind != W64_KIND_LONG &&
	    (row->writes & (FPU_WRITE_DREG | FPU_WRITE_FPCN)) != 0);
}

/*
 * The divide unit unloads through the multiplier in the first word from
 * issue + L - 2 whose issue does not occupy the multiplier, and its
 * result is written two words after the unload starts [pp. 58-59]. So an
 * issue that occupies the multiplier moves the long operation due at
 * c + 2, whose unload word c would start, to c + 3, in the next control
 * state; the stage keeps its slots. A word that issues nothing leaves the
 * multiplier free, so only a receive moves a long stage. The move comes
 * before the issue's own result is scheduled, so a result landing at
 * c + 2 never meets the moved stage there.
 */
static void
delay_unload(issue_t *is)
{
	fpu_control_t *next = is->range->next;

	if (is->row == NULL || !occupies_multiplier(is->row))
		return;
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		fpu_result_t *stage = &next->longop[p];

		if (fpu_result_full(stage) && stage->clock == is->c + 2)
			stage->clock = is->c + 3;
	}
}

/*
 * The code register takes every issued word but a status or code
 * register transfer and EXCR, which keeps the word it issues [pp. 87,
 * 140]. It is one word per section, so every node takes it, even one
 * whose FPEX TAKEN would make the chip keep an older word
 * (wtl3164-code-register).
 */
static void
write_code_register(issue_t *is)
{
	fpu_range_t *range = is->range;

	if (is->excr || (is->row != NULL && !is->row->remembered))
		return;
	range->next->code_reg = is->in.word;
	for (uint32_t i = 0; i < CR_BYTES; i++)
		fpu_set_written(range->next, FPU_CLASS_W64_CR + i);
	for (uint32_t n = range->first; n < range->first + range->count; n++) {
		if ((*sr_of(range, n, SR_UNIT) & SR11_TAKEN) != 0) {
			fpu_record(range, CM2_INFERENCE_WTL3164_CODE_REGISTER,
			    n);
			break;
		}
	}
}

/*
 * EXCR issues the code register's word in place of its own, its
 * operation and its transfer alike [pp. 87, 140]. A word that is not
 * remembered, or that no row matches, issues as a reserved encoding
 * (wtl3164-code-register), so EXCR never issues itself or a status or
 * code register load. Returns the word to execute and sets the issue's
 * row.
 */
static uint64_t
execute_code_register(issue_t *is)
{
	const fpu_range_t *range = is->range;
	uint64_t word = range->control->code_reg;

	for (uint32_t i = 0; i < CR_BYTES; i++) {
		if (!fpu_class_written(range->control, FPU_CLASS_W64_CR + i))
			note_unwritten(&is->facts, range->first);
	}
	is->excr = true;
	is->row = w64_decode(word);
	if (is->row == NULL || !is->row->remembered) {
		is->row = NULL;
		fpu_record(range, CM2_INFERENCE_WTL3164_CODE_REGISTER,
		    CM2_ARRAY_NO_CHIP);
	}
	return (word);
}

/*
 * The stops an issue may raise, before it writes anything: a status load
 * of SR0 or SR1 that would give some node another timing, and a code
 * register load whose byte differs between nodes. Each names the part's
 * action and the even chip of the first node concerned.
 */
static bool
raise_stops(issue_t *is, const uint32_t *bus)
{
	fpu_range_t *range = is->range;
	w64_kind_t kind = kind_of(is);
	uint32_t sr = status_index(&is->in);

	if (kind == W64_KIND_STATUS_LOAD && (sr == SR_CONTROL || sr == SR_IO)) {
		for (uint32_t j = 0; j < range->count; j++) {
			uint8_t byte = (uint8_t)(bus[j] >> SR_BYTE_SHIFT);
			bool modeled = sr == SR_CONTROL ?
			    (byte & SR0_TIMING_MASK) == 0 :
			    (byte & SR1_TIMING_MASK) == 0 &&
			    (byte & SR1_IO_MODE_MASK) == IO_MODE_MODELED;

			if (!modeled) {
				array_raise(range->step, range->action,
				    ARRAY_STOP_PART_UNMODELED,
				    fpu_chip(range->first + j));
				return (false);
			}
		}
	}
	if (kind == W64_KIND_CODE_LOAD) {
		uint8_t mask = cr_byte_mask(code_index(&is->in));

		for (uint32_t j = 1; j < range->count; j++) {
			if (((bus[j] ^ bus[0]) >> SR_BYTE_SHIFT & mask) != 0) {
				array_raise(range->step, range->action,
				    ARRAY_STOP_PART_UNMODELED,
				    fpu_chip(range->first + j));
				return (false);
			}
		}
	}
	return (true);
}

/* Whether the word moves a word across the float bus. */
static bool
transfers(const issue_t *is)
{
	w64_kind_t kind = kind_of(is);

	return (is->xfer.kind != XFER_NONE || kind == W64_KIND_STATUS_LOAD ||
	    kind == W64_KIND_STATUS_STORE || kind == W64_KIND_CODE_LOAD ||
	    kind == W64_KIND_CODE_STORE);
}

/* The records the issue rests on, the same in every node but where named. */
static void
record_issue(issue_t *is, fpu_bus_t source)
{
	fpu_range_t *range = is->range;
	w64_kind_t kind = kind_of(is);
	uint32_t sr = status_index(&is->in);

	for (uint32_t i = 0; i < READINGS; i++) {
		if ((is->facts.readings & (UINT32_C(1) << i)) != 0)
			fpu_record(range, reading_inferences[i],
			    is->facts.reading_node[i]);
	}
	if (is->facts.unwritten)
		fpu_record(range, CM2_INFERENCE_FPU_POWER_UP_ZERO,
		    is->facts.unwritten_node);
	if (is->facts.bypass)
		fpu_record(range, CM2_INFERENCE_WTL3164_BYPASS,
		    CM2_ARRAY_NO_CHIP);
	if (is->bus_loads && source == FPU_BUS_UNDRIVEN)
		fpu_record(range, CM2_INFERENCE_FLOAT_BUS_UNDRIVEN_ONES,
		    CM2_ARRAY_NO_CHIP);
	if (is->bus_loads && source == FPU_BUS_CONFLICT)
		fpu_record(range, CM2_INFERENCE_FLOAT_BUS_CONFLICT,
		    CM2_ARRAY_NO_CHIP);
	if (transfers(is)) {
		for (uint32_t n = range->first;
		    n < range->first + range->count; n++) {
			if ((*sr_of(range, n, SR_IO) & SR1_IO_MODE_MASK) ==
			    IO_MODE_POWER_UP) {
				fpu_record(range, CM2_INFERENCE_WTL3164_IO_MODE,
				    n);
				break;
			}
		}
	}
	if (is->row == NULL)
		fpu_record(range, CM2_INFERENCE_WTL3164_UNDEFINED_OP,
		    CM2_ARRAY_NO_CHIP);
	if (kind == W64_KIND_STATUS_STORE) {
		fpu_record(range, CM2_INFERENCE_WTL3164_STATUS_STORE,
		    CM2_ARRAY_NO_CHIP);
		if (sr >= 4)
			fpu_record(range,
			    CM2_INFERENCE_WTL3164_STATUS_REGISTERS,
			    CM2_ARRAY_NO_CHIP);
		if (sr == SR_UNIT && taken_lands(is))
			fpu_record(range, CM2_INFERENCE_WTL3164_FPEX_TAKEN,
			    CM2_ARRAY_NO_CHIP);
	}
}

/*
 * The receive at c: a dynamic word issues the code word the latches form,
 * as the word leaves them, or for EXCR the code register's.
 */
void
w64_word(fpu_range_t *range, const fpu_fields_t *fp, uint64_t c,
    const uint32_t *bus, fpu_bus_t source)
{
	issue_t is;
	uint64_t word;

	if (!fp->dynamic)
		return;
	bzero(&is, sizeof(is));
	is.range = range;
	is.c = c;
	word_end_init(&is.end, range, c);
	word = w64_code_word(range->next->static_latch,
	    range->next->dynamic_latch);
	is.row = w64_decode(word);
	if (is.row != NULL && is.row->kind == W64_KIND_EXCR)
		word = execute_code_register(&is);
	is.in = instr_of(word);
	is.xfer = decode_xfer(is.in.xcnt);
	if (!raise_stops(&is, bus))
		return;
	if (!fpu_class_written(range->next, FPU_CLASS_STATIC_LATCH))
		note_unwritten(&is.facts, range->first);

	issue_transfer_loads(&is, bus);
	delay_unload(&is);
	switch (kind_of(&is)) {
	case W64_KIND_RESULT:
		issue_result(&is);
		break;
	case W64_KIND_LONG:
		issue_long(&is);
		break;
	case W64_KIND_CONCURRENT:
	case W64_KIND_CHAINED:
		issue_both_units(&is);
		break;
	case W64_KIND_RESET:
		issue_reset(&is);
		break;
	case W64_KIND_STATUS_LOAD:
		issue_status_load(&is, bus);
		break;
	case W64_KIND_CODE_LOAD:
		issue_code_load(&is, bus);
		break;
	case W64_KIND_NOP:
	case W64_KIND_EXCR:
	case W64_KIND_STATUS_STORE:
	case W64_KIND_CODE_STORE:
		break;
	}
	if (is.xfer.kind == XFER_STORE || kind_of(&is) ==
	    W64_KIND_STATUS_STORE || kind_of(&is) == W64_KIND_CODE_STORE)
		issue_store(&is);
	/*
	 * New modes take effect in the next word [p. 66]; an operation still
	 * in flight completes under the modes it issued with.
	 */
	if (loads_write_modes(&is.end) && stage_due_after(range->control,
	    is.c))
		fpu_record(range, CM2_INFERENCE_WTL3164_MODE_CHANGE,
		    CM2_ARRAY_NO_CHIP);
	write_code_register(&is);
	record_issue(&is, source);
}

/* --- Outputs, restore, traces --------------------------------------------- */

/*
 * The lines as they stand at the end of cycle c - 1: S3 to S0 from the
 * latest code on lines 4 to 1, and FPEX on line 0 where the latest FPEX
 * event took place at the end of c - 1 and raised it in the node
 * [pp. 64-65, 74-75] (wtl3164-status-lines).
 */
uint32_t
w64_status_lines(const fpu_range_t *range, uint64_t c, uint8_t *lines)
{
	const fpu_control_t *control = range->control;
	bool written = fpu_class_written(control, FPU_CLASS_W64_CODE);
	bool fresh_code = written && c >= 1 && control->code_clock == c - 1;
	bool fresh_fpex = c >= 1 && control->fpex_clock == c - 1;
	uint32_t facts = 0;

	for (uint32_t j = 0; j < range->count; j++) {
		uint8_t byte = range->nodes.w64_lines[range->first + j];
		bool fpex = fresh_fpex && (byte & CODE_FPEX) != 0;

		lines[j] = (uint8_t)((fpex ? 1 : 0) | (byte & CODE_MASK) << 1);
	}
	if (!written)
		facts |= FPU_LINES_UNWRITTEN;
	else if (!fresh_code)
		facts |= FPU_LINES_HELD;
	return (facts);
}

/* One kind of stage's slots, from the node arrays. */
static stage_slots_t
node_slots(const fpu_nodes_t *nodes, fpu_stage_kind_t kind)
{
	fpu_range_t range;

	bzero(&range, sizeof(range));
	range.nodes = *nodes;
	return (slots_of(&range, kind));
}

/* Whether node n's slots of one kind of empty stage are all zero. */
static bool
empty_slots_zero(const fpu_result_t *stages, stage_slots_t s, uint32_t n)
{
	for (uint32_t p = 0; p < s.count; p++) {
		size_t at = fpu_at(n, s.count, p);

		if (!fpu_result_full(&stages[p]) && ((s.c != NULL &&
		    s.c[at] != 0) || s.d[at] != 0 || s.exc[at] != 0 ||
		    s.code[at] != 0))
			return (false);
	}
	return (true);
}

/*
 * Whether a 64-bit value holds 0 in each half whose class, first_class
 * plus the half, its section has not written.
 */
static bool
halves_zero_unwritten(const fpu_control_t *control, uint32_t first_class,
    uint64_t value)
{
	return ((fpu_class_written(control, first_class + FPU_CLASS_LOW_HALF) ||
	    (value & LOW_HALF_MASK) == 0) &&
	    (fpu_class_written(control, first_class + FPU_CLASS_HIGH_HALF) ||
	    (value & ~LOW_HALF_MASK) == 0));
}

/*
 * The bits results and source loads accumulate in status register i
 * without loading it: the exceptions in SR3, and the carry, the
 * condition and FPEX TAKEN in SR11 [pp. 75, 81].
 */
static uint8_t
sr_accumulated_bits(uint32_t i)
{
	if (i == SR_FLAGS)
		return (0xff);
	if (i == SR_UNIT)
		return (SR11_CARRY | SR11_FPCN | SR11_TAKEN);
	return (0);
}

/*
 * Whether node n's registers, X, Y, temporaries, status registers and
 * status code hold 0 in every class its section has not written, as
 * power-up leaves them, apart from the bits that accumulate in an
 * unloaded status register (sr_accumulated_bits()). FPEX is no class of
 * its own: a source load writes it without a code.
 */
static bool
unwritten_zero(const fpu_control_t *control, const fpu_nodes_t *nodes,
    uint32_t n)
{
	static const struct {
		uint32_t	xyt;
		uint32_t	class;
		bool		halves;
	} xyt_classes[] = {
		{ XYT_X, FPU_CLASS_W64_X, true },
		{ XYT_Y, FPU_CLASS_W64_Y, true },
		{ XYT_T0, FPU_CLASS_W64_T0, false },
		{ XYT_T1, FPU_CLASS_W64_T1, false },
	};

	for (uint32_t r = 0; r < W64_REGISTERS; r++) {
		if (!halves_zero_unwritten(control, FPU_CLASS_W64_REG + 2 * r,
		    nodes->w64_reg[fpu_at(n, W64_REGISTERS, r)]))
			return (false);
	}
	for (size_t i = 0; i < CM2_NITEMS(xyt_classes); i++) {
		uint64_t value = nodes->w64_xyt[fpu_at(n, XYT_COUNT,
		    xyt_classes[i].xyt)];

		if (xyt_classes[i].halves ?
		    !halves_zero_unwritten(control, xyt_classes[i].class,
		    value) : !fpu_class_written(control,
		    xyt_classes[i].class) && value != 0)
			return (false);
	}
	for (uint32_t i = 0; i < SR_COUNT; i++) {
		if (!fpu_class_written(control, FPU_CLASS_W64_SR + i) &&
		    (nodes->w64_sr[fpu_at(n, SR_COUNT, i)] &
		    ~sr_accumulated_bits(i)) != 0)
			return (false);
	}
	return (fpu_class_written(control, FPU_CLASS_W64_CODE) ||
	    (nodes->w64_lines[n] & CODE_MASK) == 0);
}

/*
 * The WTL3164's own relations: its written bits; the WTL3132's pending
 * instruction, mode and mode clock zero; code_clock zero until the
 * status code is written and below N after; fpex_clock below N once
 * nonzero, and at N = 0 no node's FPEX raised; a code register of 42
 * bits, 0 in every byte its section has not written; temporaries T0 and
 * T1 only; every node at the modeled timing, and the slots of empty
 * stages zero. The lines and the stage codes stay within their fields'
 * widths, which the parse checks.
 */
cm2_status_t
w64_check_state(const fpu_control_t *control, const fpu_nodes_t *nodes,
    uint32_t first, uint32_t count, uint64_t n, cm2_error_t *error)
{
	fpu_pending_t zero = { 0 };
	bool code_written = fpu_class_written(control, FPU_CLASS_W64_CODE);
	stage_slots_t result_slots = node_slots(nodes, FPU_STAGE_RESULT);
	stage_slots_t long_slots = node_slots(nodes, FPU_STAGE_LONG);

	if ((control->written[1] >> (FPU_CLASS_W64_END - 64)) != 0 ||
	    fpu_class_written(control, FPU_CLASS_MODE))
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: written "
		    "bits beyond the WTL3164's classes"));
	if (bcmp(&control->pending, &zero, sizeof(zero)) != 0 ||
	    control->mode != 0 || control->mode_clock != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: a WTL3164 "
		    "with a pending instruction, a mode or a mode clock"));
	if (!code_written ? control->code_clock != 0 :
	    control->code_clock >= n)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: the status "
		    "code's clock %llu does not fit the state",
		    (unsigned long long)control->code_clock));
	if (control->fpex_clock != 0 && control->fpex_clock >= n)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: the last "
		    "FPEX event's clock %llu does not fit the state",
		    (unsigned long long)control->fpex_clock));
	for (uint32_t b = 0; b < CR_BYTES; b++) {
		if (!fpu_class_written(control, FPU_CLASS_W64_CR + b) &&
		    cr_byte(control->code_reg, b) != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: "
			    "code register byte %u holds a value its section "
			    "has not written", b));
	}
	for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++) {
		const fpu_result_t *stage = &control->result[p];

		if ((stage->writes & FPU_WRITE_TEMP) != 0 &&
		    (stage->temp < 1 || stage->temp > 2))
			return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: "
			    "result stage %u writes temporary %u", p,
			    stage->temp));
	}

	for (uint32_t node = first; node < first + count; node++) {
		uint8_t sr0 = nodes->w64_sr[fpu_at(node, SR_COUNT, SR_CONTROL)];
		uint8_t sr1 = nodes->w64_sr[fpu_at(node, SR_COUNT, SR_IO)];
		uint8_t io_mode = sr1 & SR1_IO_MODE_MASK;

		if (!unwritten_zero(control, nodes, node))
			return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: node "
			    "%u holds a value in a class its section has not "
			    "written", node));
		if (n == 0 && (nodes->w64_lines[node] & CODE_FPEX) != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "fpu: node %u raises FPEX before any word",
			    node));
		if ((sr0 & SR0_TIMING_MASK) != 0 ||
		    (sr1 & SR1_TIMING_MASK) != 0 ||
		    (io_mode != IO_MODE_MODELED && io_mode != IO_MODE_POWER_UP))
			return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: node "
			    "%u holds SR0 0x%02x and SR1 0x%02x, a timing the "
			    "model does not run", node, sr0, sr1));
		if (!empty_slots_zero(control->result, result_slots, node) ||
		    !empty_slots_zero(control->longop, long_slots, node))
			return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: node "
			    "%u holds a value in an empty stage", node));
		for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++) {
			if (!control->drive[p].valid &&
			    nodes->w64_drive[fpu_at(node, FPU_DRIVE_STAGES,
			    p)] != 0)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "fpu: node %u holds a word in empty drive "
				    "stage %u", node, p));
		}
	}
	return (CM2_OK);
}

static const char *const xcnt_names[16] = {
	"none", "store-low", "store-high", "store-int",
	"y-low", "x-reg-low", "x-reg-high", "x-reg-int",
	"y-high", "reg-low", "reg-high", "reg-int",
	"y-int", "x-low", "x-high", "x-int",
};

/*
 * A static word names its function by the listing's mnemonic, which for
 * FUNC 31 the dynamic word's BADD chooses, and its selects; a dynamic
 * word its fields.
 */
size_t
w64_describe(const fpu_fields_t *fp, char *buf, size_t size)
{
	uint32_t instr = fp->instr;
	uint32_t func = (instr >> STATIC_FUNC_SHIFT) & 31;
	char static_part[64] = "", dynamic_part[96] = "";
	const w64_function_t *row;
	const char *name = "monadic";
	int length;

	if (fp->ld_stat) {
		if (func != FUNC_MONADIC) {
			row = w64_decode(w64_code_word(instr & STATIC_MASK, 0));
			name = row != NULL ? row->mnemonic : "reserved";
		}
		(void)snprintf(static_part, sizeof(static_part),
		    "wtl3164 static %s%s%s%s%s", name,
		    (instr & STATIC_ABIN) != 0 ? " abin" : "",
		    (instr & STATIC_AAIN) != 0 ? " aain" : "",
		    (instr & STATIC_MAIN) != 0 ? " main" : "",
		    (instr & STATIC_MBIN) != 0 ? " mbin" : "");
	}
	if (fp->dynamic)
		(void)snprintf(dynamic_part, sizeof(dynamic_part),
		    "wtl3164 dynamic aaddr %u efaddr %u cdaddr %u baddr %u "
		    "xcnt %s", (instr >> DYNAMIC_AADDR_SHIFT) & ADDRESS_MASK,
		    (instr >> DYNAMIC_EFADDR_SHIFT) & ADDRESS_MASK,
		    (instr >> DYNAMIC_CDADDR_SHIFT) & ADDRESS_MASK,
		    (instr >> DYNAMIC_BADDR_SHIFT) & ADDRESS_MASK,
		    xcnt_names[instr & DYNAMIC_XCNT_MASK]);
	length = snprintf(buf, size, "%s%s%s", static_part,
	    fp->ld_stat && fp->dynamic ? "; " : "", dynamic_part);
	return (length < 0 ? 0 : (size_t)length);
}

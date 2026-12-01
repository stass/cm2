/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FPU models' reference arithmetic (docs/design-fpu.md 6.3): one
 * wrapper per FPU type, wtl3132_arith.c and wtl3164_arith.c, the only
 * callers of SoftFloat. Each computes one lane's result from its operand
 * bits and its node's controls, applies every Weitek deviation and
 * labelled rule, and reports the labelled readings the lane's result
 * rests on, which the model's control code records (invariant I9). A
 * wrapper is a pure function of its arguments: it sets every SoftFloat
 * control it reads at every call, saves SoftFloat's thread-local state
 * on entry and restores it on exit, and uses no host floating point
 * (invariant I8). Only src/fpu includes this header, and its tests.
 */

#ifndef CM2_FPU_FPU_ARITH_H
#define CM2_FPU_FPU_ARITH_H

#include <stdbool.h>
#include <stdint.h>

/* --- The WTL3132 --------------------------------------------------- */

/* The functions with a result (design-fpu.md 6.1, 6.3). */
typedef enum w32_function {
	W32_FSUBR,		/* ABin - A */
	W32_FSUB,		/* A - ABin */
	W32_FADD,		/* A + ABin */
	W32_FMNA,		/* -(A x MBin) + ABin */
	W32_FMNS,		/* -(A x MBin) - ABin */
	W32_FMAC,		/* (A x MBin) + ABin */
	W32_FABS,
	W32_FLOAT,
	W32_FIX,
	W32_FLUT
} w32_function_t;

/* The labelled readings a WTL3132 lane rests on (design-fpu.md 16.2). */
#define W32_READ_SPECIAL_OPERANDS	0x01	/* wtl3132-special-operands */
#define W32_READ_FUSED_ROUNDING		0x02	/* wtl3132-fused-rounding */
#define W32_READ_UNDERFLOW		0x04	/* wtl3132-underflow */
#define W32_READ_ZERO_SIGN		0x08	/* wtl3132-zero-sign */
#define W32_READ_FLOAT_RANGE		0x10	/* wtl3132-float-range */
#define W32_READ_FIX			0x20	/* wtl3132-fix */
#define W32_READ_FLUT_TABLE		0x40	/* wtl3132-flut-table */

/*
 * One lane's operands: bit patterns as the instruction captured them,
 * bypasses applied. m is read by the fused functions only, b by every
 * diadic one; the monadic functions read a alone.
 */
typedef struct w32_operands {
	uint32_t	a;		/* the A bus */
	uint32_t	m;		/* the multiplier's MBin operand */
	uint32_t	b;		/* the ALU's ABin operand */
	bool		b_is_zero;	/* ABin selects the constant 0.0 */
	bool		m1;		/* mode bit M1 */
} w32_operands_t;

/*
 * One lane's outcome. zero and condition are the values the function
 * gives the Zero and Condition flags where the control writes them:
 * for the six arithmetic functions a zero result and a result at most
 * zero; for fabs both only when M1 is 0 and the result is zero; for fix
 * and float, condition is the data sheet's range test (an operand above
 * 2^22 in magnitude, or bits 31:24 that are not bit 23's sign
 * extension), which the control writes only under M1. overflow and
 * underflow are the six functions' range events of step 4.
 */
typedef struct w32_outcome {
	uint32_t	value;
	bool		zero;
	bool		condition;
	bool		overflow;
	bool		underflow;
	uint32_t	readings;	/* W32_READ_ bits */
} w32_outcome_t;

/* The WTL3132 wrapper: one lane of one function. */
void		w32_arith(w32_function_t function, const w32_operands_t *in,
		    w32_outcome_t *out);

/* --- The WTL3164 --------------------------------------------------- */

/*
 * The operations of one lane: what one unit computes for one
 * instruction. Operands and results are in register format [WTL3164
 * p. 42]: a single-precision value in bits 63:32 with bits 31:0 zero, a
 * double in all 64 bits, a 32-bit integer in bits 52:21 with the other
 * bits zero. x is the operand a and y the operand b.
 */
typedef enum w64_operation {
	/* Floating, in the request's precision [pp. 109-122, 130-134]. */
	W64_ADD,		/* a + b */
	W64_SUB,		/* a - b */
	W64_MUL,		/* a x b */
	W64_DIV,		/* a / b */
	W64_SQRT,		/* sqrt(a) */
	W64_CMP,		/* a against b: a status code and the
				   condition the request names, no value */
	W64_FIX,		/* a to an integer, toward zero */
	W64_FIXR,		/* a to an integer, by the rounding mode */
	W64_FLOAT,		/* the integer a to the precision */
	W64_CNVT,		/* a, of the precision, to the other one */
	W64_MUL_SS,		/* single a x single b into a double [p. 120] */
	W64_MUL_SD,		/* single a x double b into a double [p. 120] */
	/* The passes, in the request's precision [pp. 137-138]. */
	W64_ABS,		/* bit 63 cleared */
	W64_PASS,		/* a copied */
	/* Integer, 32-bit two's complement [pp. 123-128, 137]. */
	W64_ADDI,		/* x + y */
	W64_SUBRI,		/* -x + y, x' + y + 1 */
	W64_ADDI_CARRY,		/* x + y + carry */
	W64_SUBRI_CARRY,	/* -x + y - 1 + carry, x' + y + carry */
	W64_MULIL,		/* the low word of x x y */
	W64_MULIM,		/* the high word of x x y */
	W64_ABSI,		/* |x| */
	W64_NEGI,		/* -x, x' + 1 */
	W64_ADDIC,		/* x + carry */
	W64_NEGIB,		/* -x - 1 + carry, x' + carry */
	/* Logical, on all 64 bits [pp. 126-130, 136, 155]. */
	W64_AND,		/* x and y */
	W64_OR,			/* x or y */
	W64_XOR,		/* x xor y */
	W64_MOV,		/* x copied */
	W64_CLR,		/* 0 */
	W64_NEG,		/* bit 63 inverted */
	W64_NOT,		/* every bit of x inverted */
	W64_MIN,		/* the smaller of x and y (wtl3164-logical) */
	W64_MAX,		/* the larger of x and y */
	W64_SLL,		/* x shifted left one place, 0 in */
	W64_SCL,		/* x rotated left one place */
	W64_SLR,		/* x shifted right one place, 0 in */
	W64_SAR,		/* x shifted right one place, bit 63 kept */
	/* Wrapped, unrounded and denormal numbers [pp. 155, 159-160]. */
	W64_WRAP,		/* FDW, DFDW: a denormal a wrapped */
	W64_UNWRAP,		/* FUDE, DFUDE: an unrounded a, exact */
	W64_UNWRAP_INEXACT	/* FUDI, DFUDI: an unrounded a, inexact */
} w64_operation_t;

/* A compare's condition, (AAIN, ABIN) as 2 AAIN + ABIN [p. 114]. */
typedef enum w64_condition {
	W64_COND_EQUAL,
	W64_COND_GREATER,
	W64_COND_LESS,
	W64_COND_UNORDERED
} w64_condition_t;

/*
 * The exceptions, in the bit order of SR3 [WTL3164 pp. 66-68]. NaN, INV,
 * DVZ and DNRM are source exceptions and the rest result exceptions
 * [pp. 52, 57].
 */
#define W64_EXC_IOVF		0x01	/* integer overflow */
#define W64_EXC_INX		0x02	/* inexact */
#define W64_EXC_UNF		0x04	/* underflow */
#define W64_EXC_OVF		0x08	/* overflow */
#define W64_EXC_DNRM		0x10	/* denormal operand */
#define W64_EXC_DVZ		0x20	/* division by zero */
#define W64_EXC_INV		0x40	/* invalid */
#define W64_EXC_NAN		0x80	/* NaN operand */
#define W64_EXC_SOURCE		(W64_EXC_NAN | W64_EXC_INV | W64_EXC_DVZ | \
				    W64_EXC_DNRM)

/*
 * SR2: six enables, in the bit of the exception each enables, and two
 * controls, UNF CONTROL in bit 2 and DNRM CONTROL in bit 4 [p. 67].
 */
#define W64_SR2_ENABLES		(W64_EXC_NAN | W64_EXC_INV | W64_EXC_DVZ | \
				    W64_EXC_OVF | W64_EXC_INX | W64_EXC_IOVF)
#define W64_SR2_OVF_ENABLE	W64_EXC_OVF
#define W64_SR2_INX_ENABLE	W64_EXC_INX
#define W64_SR2_UNF_CONTROL	0x04	/* 1: an underflow result rounded */
#define W64_SR2_DNRM_CONTROL	0x10	/* 1: a denormal input raises DNRM;
					   0: it reads as zero */

/* SR0's arithmetic controls [WTL3164 p. 67]. */
#define W64_SR0_FAST		0x01	/* bit 0: FAST mode */
#define W64_SR0_ROUNDING_SHIFT	1	/* bits 2:1: the rounding mode */
#define W64_SR0_ROUNDING_MASK	0x06

/* The rounding modes of SR0 bits 2:1. */
#define W64_ROUND_NEAREST	0
#define W64_ROUND_ZERO		1
#define W64_ROUND_UP		2	/* toward positive infinity */
#define W64_ROUND_DOWN		3	/* toward negative infinity */

/* The status codes on S3 to S0 [WTL3164 p. 64]. */
#define W64_CODE_POS_ZERO	0
#define W64_CODE_NEG_ZERO	1
#define W64_CODE_POS_INF	2
#define W64_CODE_NEG_INF	3
#define W64_CODE_EXACT_POS	4
#define W64_CODE_EXACT_NEG	5
#define W64_CODE_INEXACT_POS	6
#define W64_CODE_INEXACT_NEG	7
#define W64_CODE_IOVF		8
#define W64_CODE_OVF		9
#define W64_CODE_UNNORM_EXACT	10
#define W64_CODE_UNNORM_INEXACT	11
#define W64_CODE_DNRM		12
#define W64_CODE_DVZ		13
#define W64_CODE_INV		14
#define W64_CODE_NAN		15

/* A compare's outcomes, as status codes [WTL3164 p. 64]. */
#define W64_CODE_EQUAL		W64_CODE_POS_ZERO
#define W64_CODE_GREATER	W64_CODE_EXACT_POS
#define W64_CODE_LESS		W64_CODE_EXACT_NEG
#define W64_CODE_UNORDERED	W64_CODE_NAN

/*
 * The labelled readings a WTL3164 lane rests on:
 * the entries whose recording condition reads a lane's operands, its
 * node's controls or its outcome.
 */
#define W64_READ_UNDERFLOW		0x001	/* wtl3164-underflow */
#define W64_READ_EXCEPTIONS		0x002	/* wtl3164-exceptions */
#define W64_READ_DENORMAL_OPERAND	0x004	/* wtl3164-denormal-operand */
#define W64_READ_TRAP_RESULTS		0x008	/* wtl3164-trap-results */
#define W64_READ_CONVERSIONS		0x010	/* wtl3164-conversions */
#define W64_READ_COMPARE		0x020	/* wtl3164-compare */
#define W64_READ_DNRM_FPEX		0x040	/* wtl3164-dnrm-fpex */
#define W64_READ_STATUS_CLASSES		0x080	/* wtl3164-status-classes */
#define W64_READ_UNF_CONTROL		0x100	/* wtl3164-unf-control */
#define W64_READ_UNROUNDED		0x200	/* wtl3164-unrounded */
#define W64_READ_INX_ENABLE		0x400	/* wtl3164-inx-enable */

/* One lane's operation, with its node's controls. */
typedef struct w64_request {
	w64_operation_t	op;
	bool		double_precision; /* the operand's precision; for
					   W64_FLOAT the result's */
	uint64_t	a;
	uint64_t	b;		/* the second operand, where one */
	uint8_t		sr0;		/* FAST mode and the rounding mode */
	uint8_t		sr2;		/* the enables and controls */
	bool		carry;		/* SR11 bit 4, for the carry forms */
	w64_condition_t	condition;	/* a compare's */
} w64_request_t;

/*
 * One lane's outcome. An operation raises source or result exceptions,
 * never both [p. 64]: the source exceptions join SR3 and raise their
 * FPEX at the end of the issue word, the result exceptions with the
 * result [pp. 74-75].
 */
typedef struct w64_outcome {
	uint64_t	value;		/* register format; 0 for W64_CMP */
	uint8_t		exceptions;	/* W64_EXC_ bits, SR3's order */
	uint8_t		code;		/* the status code, 0 to 15 */
	bool		source_fpex;	/* its source exceptions raise FPEX */
	bool		result_fpex;	/* its result exceptions raise FPEX */
	bool		carry;		/* the carry out, for the functions
					   that write SR11 bit 4 */
	bool		condition;	/* a compare's condition holds */
} w64_outcome_t;

/* The WTL3164 wrapper: one lane of one operation. */
void		w64_arith(const w64_request_t *request, w64_outcome_t *out);

/*
 * The W64_READ_ bits a lane rests on, from its request and its outcome
 * alone, whichever path computed the outcome:
 * - wtl3164-exceptions: NaN raised, or a compare's unordered code;
 * - wtl3164-denormal-operand: a denormal operand of a floating result,
 *   a conversion to integer or a pass;
 * - wtl3164-dnrm-fpex: DNRM raised;
 * - a tiny result, UNF raised: wtl3164-underflow in FAST mode,
 *   wtl3164-unf-control in IEEE mode with UNF CONTROL 1 and
 *   wtl3164-unrounded with UNF CONTROL 0, which an unwrap rests on too;
 * - wtl3164-trap-results: OVF raised with OVF enabled;
 * - wtl3164-status-classes: an integer function, a conversion to
 *   integer, or a zero delivered inexact;
 * - wtl3164-conversions: a conversion to integer raising IOVF or NaN;
 * - wtl3164-compare: a compare of a denormal, or of a NaN by greater or
 *   less;
 * - wtl3164-inx-enable: INX enabled for a floating add, subtract,
 *   multiply or divide, the operations whose status maps mark the
 *   enable.
 */
uint32_t	w64_readings(const w64_request_t *request,
		    const w64_outcome_t *out);

/*
 * SoftFloat's exception flags as the WTL3164's exceptions, by name: the
 * one place both sets are named. SoftFloat has no NaN, denormal or
 * integer-overflow flag, and its inexact flag is bit 0, where the WTL3164
 * keeps integer overflow. Invalid gives INV unless an operand is a NaN,
 * for which the WTL3164 raises its own NaN exception instead.
 */
uint8_t		w64_exceptions(uint_fast8_t softfloat_flags,
		    bool nan_operand);

#endif /* CM2_FPU_FPU_ARITH_H */

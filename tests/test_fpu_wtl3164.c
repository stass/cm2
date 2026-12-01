/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The WTL3164 model through SPRINT and the array, under each fast-path
 * set:
 *
 * - every XCNT code: loads landing at the end of their word, X and Y
 *   read through the word's own loads, stores on the bus two words on;
 * - the operand selects of each function, and bypass per node by SR1
 *   (wtl3164-bypass);
 * - the latencies: two words for a result, the divide unit's for a
 *   divide or square root; a second long issue ignored or accepted at
 *   both sides of its boundary (wtl3164-divide-overlap), and a third
 *   ignored beside two in flight; the unload's delay by multiplier
 *   instructions; TMC's delay pipes and tangent divides; a divide and
 *   an add landing in one register on one clock; a stream that holds
 *   every stage at its window's limit, with two long operations in
 *   flight;
 * - concurrent multiply-adds, the sum winning the shared register and
 *   the lines; chained multiply-adds: the latch read at issue, the sum
 *   landing at w + 2, MAIN choosing X or Y, MBIN 0 passing, (0, 1) using
 *   no latch;
 * - the status registers: cold boot's loads and their stores, a select
 *   of 12 to 15, the timing stop, RESET and the code register, EXCR
 *   included;
 * - status codes on the lines and FPEX for one cycle, which SPRINT's
 *   capture turns into FLOAT-EXCEPTION; compares; source FPEX at the end
 *   of the issue word; UNF CONTROL and DNRM CONTROL;
 * - the readings of power-up state, I/O mode 0 and SR4 to SR11, and a
 *   mode change taking effect in the next word; FDCNVT and DFCNVT;
 * - FLOAT-EXCEPTION's outputs: the error output and the late global by
 *   the enables, none without SIGNAL-FLOAT-EXCEPTION, nodes that differ,
 *   a capture beside an MB load, and the part error mark it keeps;
 * - FLOAT's truncation, the passes' flags and a NaN's conversion to
 *   integer;
 * - the integer, logical and wrap functions, and the reserved encodings,
 *   which make their transfer alone;
 * - the listing's table against the data sheet and an oracle written
 *   apart from it, fpu_may_stop() marking every load (I1), the code word
 *   the latches form and the code register's byte map;
 * - random operations over 64 nodes, each with its own rounding mode,
 *   FAST mode and trap enables, against the reference wrapper,
 *   w64_arith(): each node's result, SR3 and lines, and the readings
 *   the lanes rest on;
 * - decode: a NOP that carries FPU work acts and is not settle-only, and
 *   a status load's word declares its stop.
 * Each expectation comes from the data sheet, TMC's sources or a
 * labelled reading, each cited where it is used, not from the model.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "array/array_impl.h"
#include "fpu/fpu_arith.h"
#include "fpu/fpu_impl.h"
#include "sprint/sprint_impl.h"
#include "support/fpu_steps.h"
#include "support/fpu_words.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define NODES		2

/* Register-format values: a single in bits 63:32. */
#define SINGLE(bits)	((uint64_t)(bits) << 32)
/* A 32-bit integer as a register holds it, in bits 52:21 [WTL3164 p. 42]. */
#define INTEGER(v)	((uint64_t)(uint32_t)(v) << 21)
#define ONE		UINT32_C(0x3f800000)
#define TWO		UINT32_C(0x40000000)
#define THREE		UINT32_C(0x40400000)
#define SIX		UINT32_C(0x40c00000)
#define SEVEN		UINT32_C(0x40e00000)
#define BIG		UINT32_C(0x7f000000)	/* 2^127 */
#define QUIET_NAN	UINT32_C(0x7fc00000)

#define SR1_NO_BYPASS	0x08
#define SR11_FPCN	0x20	/* a compare's condition [WTL3164 p. 81] */

#define WE_BOTH		1	/* the write enable that writes both halves */

static bool
open_nodes(test_context_t *context, sprint_rig_t *rig, uint32_t nodes)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_open_fpu(rig,
	    nodes * 32, 64, 1, CM2_SPRINT_VERSION_2, CM2_FPU_WTL3164,
	    context->fastpaths, &error), CM2_OK, &error));
}

static bool
sop_at(test_context_t *context, sprint_rig_t *rig, uint32_t instr,
    uint32_t row, uint8_t we_cntl)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_word(rig,
	    SPRINT_RIG_SOP, instr, row, we_cntl, &error), CM2_OK, &error));
}

static bool
write_register(test_context_t *context, sprint_rig_t *rig, uint32_t reg,
    uint32_t value)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_write_register(rig,
	    reg, value, &error), CM2_OK, &error));
}

/* Every node's bypass from its own word at a memory row. */
static bool
bypass_per_node(test_context_t *context, sprint_rig_t *rig, uint32_t nodes,
    const uint32_t *words)
{
	for (uint32_t n = 0; n < nodes; n++) {
		if (!TEST_REQUIRE(context, sprint_rig_store(rig, n, 3, words[n],
		    0, 0), "store node %u", n))
			return (false);
	}
	return (sop_at(context, rig,
	    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_BYPASS), 3, 0));
}

static wtl3164_node_t
w64_of(test_context_t *context, sprint_rig_t *rig, uint32_t n)
{
	sprint_node_t node;

	if (!TEST_REQUIRE(context, sprint_rig_node(rig, n, &node),
	    "node %u is unreadable", n))
		bzero(&node, sizeof(node));
	return (node.wtl3164[0]);
}

/*
 * STATUS-LOAD of SRn from bus bits 31:24 of the bypass SPRINT drives:
 * the MONADIC static naming n, then the dynamic whose BADDR is
 * STATUS-LOAD's group [wtl3164-spec.sbin4; wtl3164-init-uc.lisp].
 */
static bool
status_load_bus(test_context_t *context, sprint_rig_t *rig, uint32_t n)
{
	const fpu_step_t steps[] = {
		STEP_STATIC(w64_status_static(n)),
		STEP_DYNAMIC_READ(w64_dynamic(0, 0, 0, W64_G_STATUS_LOAD,
		    W64_X_NONE)),
	};

	return (RUN_STEPS(context, rig, steps));
}

static bool
open_rig(test_context_t *context, sprint_rig_t *rig)
{
	if (!open_nodes(context, rig, NODES))
		return (false);
	if (w64_cold_boot(context, rig))
		return (true);
	sprint_rig_close(rig);
	return (false);
}

/* A transfer by XCNT of register r beside a NOP, the bus the bypass. */
static bool
xfer(test_context_t *context, sprint_rig_t *rig, uint32_t xcnt, uint32_t r)
{
	const fpu_step_t steps[] = {
		STEP_STATIC(W64_MONADIC_NOP),
		STEP_DYNAMIC_READ(w64_dynamic(0, r, 0, W64_G_NOP, xcnt)),
	};

	return (RUN_STEPS(context, rig, steps));
}

/* Register r's value from two loads, high half then low. */
static bool
load_reg(test_context_t *context, sprint_rig_t *rig, uint32_t r,
    uint64_t value)
{
	const fpu_step_t steps[] = {
		STEP_LOAD_BYPASS((uint32_t)(value >> 32)),
		STEP_STATIC(W64_MONADIC_NOP),
		STEP_DYNAMIC_READ(w64_dynamic(0, r, 0, W64_G_NOP,
		    W64_X_REG_HIGH)),
		STEP_LOAD_BYPASS((uint32_t)value),
		STEP_STATIC(W64_MONADIC_NOP),
		STEP_DYNAMIC_READ(w64_dynamic(0, r, 0, W64_G_NOP,
		    W64_X_REG_LOW)),
	};

	return (RUN_STEPS(context, rig, steps));
}

/* One instruction: its static, then its dynamic. */
static bool
issue(test_context_t *context, sprint_rig_t *rig, uint32_t static_field,
    uint32_t dynamic_field)
{
	const fpu_step_t steps[] = {
		STEP_STATIC(static_field),
		STEP_DYNAMIC(dynamic_field),
	};

	return (RUN_STEPS(context, rig, steps));
}

/* Node n's captured line j at capture p: bit p of slice j. */
static uint32_t
captured(test_context_t *context, sprint_rig_t *rig, uint32_t n,
    uint32_t j, uint32_t p)
{
	return ((node_of(context, rig, n).slices[j] >> p) & 1);
}

/* Node n's captured code at capture p: lines 1 to 4. */
static uint32_t
captured_code(test_context_t *context, sprint_rig_t *rig, uint32_t n,
    uint32_t p)
{
	uint32_t code = 0;

	for (uint32_t j = 0; j < 4; j++)
		code |= captured(context, rig, n, j + 1, p) << j;
	return (code);
}

#define CAPTURE_NEXT	SPRINT_RIG_SOP_FIELDS(.sb_write = 1,		\
			    .sb_pc = SPRINT_RIG_PC_ADD)

/*
 * XCNT [wtl3164-spec.sbin4; NS32580 p. 21]: each load lands at the end
 * of its word, a half replacing that half and an integer the register's
 * bits 52:21 with the rest cleared [WTL3164 p. 42], which settles
 * wtl3164-integer-position, so it is never recorded; each store's word
 * is on the bus two words after its dynamic, where SPRINT's FB write
 * latches it, and nothing drives the bus the word before.
 */
static void
test_xcnt(test_context_t *context)
{
	static const uint64_t old = UINT64_C(0xaaaaaaaabbbbbbbb);
	static const uint32_t word = UINT32_C(0x12345678);
	static const uint64_t stored = UINT64_C(0x0123456789abcdef);
	sprint_rig_t rig;

	for (uint32_t xcnt = 4; xcnt <= 15; xcnt++) {
		uint64_t integer = (uint64_t)word << 21;
		uint64_t reg = old, x = old, y = old;
		wtl3164_node_t fpu;
		bool to_y = (xcnt & 3) == 0;
		uint32_t part = to_y ? xcnt >> 2 : xcnt & 3;
		uint64_t value;

		if (!open_rig(context, &rig))
			return;
		/* X and Y from XCNT 13/14 and 4/8, R7 by 9/10. */
		if (!load_reg(context, &rig, 7, old) ||
		    !load_bypass(context, &rig, (uint32_t)(old >> 32)) ||
		    !xfer(context, &rig, W64_X_X_HIGH, 0) ||
		    !xfer(context, &rig, W64_X_Y_HIGH, 0) ||
		    !load_bypass(context, &rig, (uint32_t)old) ||
		    !xfer(context, &rig, W64_X_X_LOW, 0) ||
		    !xfer(context, &rig, W64_X_Y_LOW, 0) ||
		    !load_bypass(context, &rig, word) ||
		    !xfer(context, &rig, xcnt, 7))
			goto next;
		value = part == 1 ? (old & ~UINT64_C(0xffffffff)) | word :
		    part == 2 ? (old & UINT64_C(0xffffffff)) |
		    (uint64_t)word << 32 : integer;
		if (to_y)
			y = value;
		else if (xcnt >= 13)
			x = value;
		else if (xcnt >= 9)
			reg = value;
		else {
			x = value;
			reg = value;
		}
		fpu = w64_of(context, &rig, 1);
		TEST_CHECK(context, fpu.reg[7] == reg && fpu.xyt[0] == x &&
		    fpu.xyt[1] == y, "XCNT %u: R7 0x%016llx X 0x%016llx Y "
		    "0x%016llx", xcnt, (unsigned long long)fpu.reg[7],
		    (unsigned long long)fpu.xyt[0],
		    (unsigned long long)fpu.xyt[1]);
		TEST_CHECK(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_INTEGER_POSITION),
		    "XCNT %u: the integer-position record", xcnt);
		check_no_stop(context, &rig);
next:
		sprint_rig_close(&rig);
	}

	for (uint32_t xcnt = 1; xcnt <= 3; xcnt++) {
		uint32_t expected = xcnt == 1 ? (uint32_t)stored :
		    xcnt == 2 ? (uint32_t)(stored >> 32) :
		    (uint32_t)(stored >> 21);

		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 9, stored) &&
		    load_bypass(context, &rig, 0) &&
		    issue(context, &rig, W64_MONADIC_NOP, w64_dynamic(0, 9, 0,
		    W64_G_NOP, xcnt)) && sop(context, &rig, FB_WRITE_BYPASS)) {
			TEST_CHECK(context, node_of(context, &rig, 0).bypass ==
			    0xffffffff && sprint_rig_recorded(&rig,
			    CM2_INFERENCE_FLOAT_BUS_UNDRIVEN_ONES), "XCNT %u: "
			    "the word after the store latched 0x%08x", xcnt,
			    node_of(context, &rig, 0).bypass);
			if (sop(context, &rig, FB_WRITE_BYPASS))
				TEST_CHECK(context, node_of(context, &rig,
				    1).bypass == expected, "XCNT %u stored "
				    "0x%08x, expected 0x%08x", xcnt,
				    node_of(context, &rig, 1).bypass, expected);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * The selects [WT3X64 p. 13; wtl3164-spec.sbin4]: FMUL multiplies the
 * MAIN operand, R[AADDR] or X, by the MBIN operand, R[BADDR] or Y; X
 * loaded in the instruction's own word is read as loaded [CMIS
 * pp. 9-10]. FADD-SUB's MAIN and MBIN choose AAIN + ABIN, AAIN - ABIN
 * or ABIN - AAIN, and both set name nothing: a NOP, recorded
 * (wtl3164-undefined-op). Results land at the end of w + 2.
 */
static void
test_selects_and_timing(test_context_t *context)
{
	static const struct {
		const char	*what;
		bool		 main_sel, mbin;
		uint64_t	 expected;	/* R1 = 1.0, R2 = 3.0 */
	} addsubs[] = {
		{ "add", false, false, SINGLE(UINT32_C(0x40800000)) },
		{ "subtract", true, false, SINGLE(UINT32_C(0xc0000000)) },
		{ "reverse subtract", false, true, SINGLE(TWO) },
		{ "undefined", true, true, 0 },
	};
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	/* X loaded in the FMUL's own word: X x R2 = 2.0 x 3.0. */
	if (load_reg(context, &rig, 2, SINGLE(THREE)) &&
	    load_bypass(context, &rig, TWO) &&
	    fstatic(context, &rig, w64_static(W64_F_FMUL, false, false, false,
	    true)) && fdynamic_read(context, &rig, w64_dynamic(0, 0, 4, 2,
	    W64_X_X_HIGH)) && idle(context, &rig, 1)) {
		TEST_CHECK(context, w64_of(context, &rig, 0).reg[4] == 0,
		    "an FMUL landed before the end of w + 2");
		if (idle(context, &rig, 1))
			TEST_CHECK(context, w64_of(context, &rig, 0).reg[4] ==
			    SINGLE(SIX), "X x R2 gave 0x%016llx",
			    (unsigned long long)w64_of(context, &rig, 0).reg[4]);
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);

	for (size_t i = 0; i < CM2_NITEMS(addsubs); i++) {
		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, SINGLE(ONE)) &&
		    load_reg(context, &rig, 2, SINGLE(THREE)) &&
		    issue(context, &rig, w64_static(W64_F_FADDSUB, true, true,
		    addsubs[i].main_sel, addsubs[i].mbin), w64_dynamic(1, 0, 5,
		    2, W64_X_NONE)) && idle(context, &rig, 2)) {
			TEST_CHECK(context, w64_of(context, &rig, 1).reg[5] ==
			    addsubs[i].expected, "FADD-SUB %s gave 0x%016llx",
			    addsubs[i].what,
			    (unsigned long long)w64_of(context, &rig, 1).reg[5]);
			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_UNDEFINED_OP) ==
			    (addsubs[i].main_sel && addsubs[i].mbin),
			    "FADD-SUB %s: the undefined-op record",
			    addsubs[i].what);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * Bypass per node (wtl3164-bypass): an operand read in the word a load
 * writes its register gives the loaded value in a node whose SR1 bypass
 * bit is set and the old value in one whose bit is clear; so does a
 * store of a register a result writes at the end of the store's word.
 */
static void
test_bypass(test_context_t *context)
{
	const uint32_t sr1[NODES] = {
		(uint32_t)COLD_SR1 << 24, (uint32_t)SR1_NO_BYPASS << 24
	};
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (!bypass_per_node(context, &rig, NODES, sr1) ||
	    !status_load_bus(context, &rig, 1) ||
	    !load_reg(context, &rig, 5, SINGLE(ONE)) ||
	    !load_reg(context, &rig, 6, SINGLE(ONE)))
		goto out;
	/* w: R5 loads 2.0 while R5 + R6 issues. */
	if (load_bypass(context, &rig, TWO) &&
	    fstatic(context, &rig, w64_static(W64_F_FADDSUB, true, true, false,
	    false)) && fdynamic_read(context, &rig, w64_dynamic(5, 5, 8, 6,
	    W64_X_REG_HIGH)) && idle(context, &rig, 2))
		TEST_CHECK(context, w64_of(context, &rig, 0).reg[8] ==
		    SINGLE(THREE) && w64_of(context, &rig, 1).reg[8] ==
		    SINGLE(TWO) && sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_BYPASS), "R5 + R6 with bypass "
		    "0x%016llx, without 0x%016llx",
		    (unsigned long long)w64_of(context, &rig, 0).reg[8],
		    (unsigned long long)w64_of(context, &rig, 1).reg[8]);

	/*
	 * w: R8 x R6 into R8 lands at the end of w + 2; a store of R8's
	 * high half issued in w + 2 gives the product with bypass.
	 */
	if (issue(context, &rig, w64_static(W64_F_FMUL, false, false, true,
	    true), w64_dynamic(8, 0, 8, 6, W64_X_NONE)) &&
	    issue(context, &rig, W64_MONADIC_NOP, w64_dynamic(0, 8, 0,
	    W64_G_NOP, W64_X_STORE_HIGH)) && idle(context, &rig, 1) &&
	    sop(context, &rig, FB_WRITE_BYPASS))
		TEST_CHECK(context, node_of(context, &rig, 0).bypass == THREE &&
		    node_of(context, &rig, 1).bypass == TWO, "the store in the "
		    "word the product lands: with bypass 0x%08x, without "
		    "0x%08x", node_of(context, &rig, 0).bypass,
		    node_of(context, &rig, 1).bypass);
	check_no_stop(context, &rig);
out:
	sprint_rig_close(&rig);
}

/*
 * The divide unit [WTL3164 pp. 58-60]: with the divide clock at twice CLK
 * (wtl3164-divide-timing), a single divide lands at the end of w + 10, a
 * single square root at w + 16, a double divide at w + 17 and a double
 * square root at w + 30, L being the latency to the first instruction
 * that can take the result through the bypass [p. 60]. A second long
 * operation issued before the first has reached the multiplier's second
 * stage is ignored, and one issued once it has is accepted [pp. 60, 100]
 * (wtl3164-divide-overlap): after a single divide at w, a second at
 * w + 1, w + 7 (issue + L - 3) or w + 8 (issue + L - 2) writes nothing,
 * and one at w + 9 (issue + L - 1) lands too, at w + 19. Either way the
 * first lands.
 */
static void
test_divide_unit(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 static_field, baddr, latency;
		uint64_t	 expected;	/* R1 = 9.0, R2 = 3.0 as given */
	} longs[] = {
		{ "fdiv", W64_STATIC(W64_F_FDIV, false, false, true, true), 2,
		    10, SINGLE(THREE) },
		{ "fsqrt", W64_STATIC(W64_F_MONADIC, true, false, true, false),
		    W64_G_MUL0, 16, SINGLE(THREE) },
		{ "dfdiv", W64_STATIC(W64_F_DFDIV, false, false, true, true), 2,
		    17, UINT64_C(0x4008000000000000) },
		{ "dfsqrt", W64_STATIC(W64_F_MONADIC, false, false, true,
		    false), W64_G_MUL0, 30, UINT64_C(0x4008000000000000) },
	};
	static const struct {
		uint32_t	apart;		/* the second at w + apart */
		bool		accepted;
	} seconds[] = {
		{ 1, false }, { 7, false }, { 8, false }, { 9, true },
	};
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(longs); i++) {
		bool dbl = i >= 2;

		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, dbl ?
		    UINT64_C(0x4022000000000000) : SINGLE(0x41100000)) &&
		    load_reg(context, &rig, 2, dbl ?
		    UINT64_C(0x4008000000000000) : SINGLE(THREE)) &&
		    issue(context, &rig, longs[i].static_field, w64_dynamic(1,
		    0, 3, longs[i].baddr, W64_X_NONE)) &&
		    idle(context, &rig, longs[i].latency - 1)) {
			TEST_CHECK(context, w64_of(context, &rig, 0).reg[3] ==
			    0, "%s landed before w + %u", longs[i].what,
			    longs[i].latency);
			if (idle(context, &rig, 1))
				TEST_CHECK(context, w64_of(context, &rig,
				    0).reg[3] == longs[i].expected, "%s gave "
				    "0x%016llx", longs[i].what,
				    (unsigned long long)w64_of(context, &rig,
				    0).reg[3]);
		}
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_DIVIDE_TIMING), "%s did not record "
		    "wtl3164-divide-timing", longs[i].what);
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}

	/* Two single divides, 6 / 3 into R3 and then into R4. */
	for (size_t i = 0; i < CM2_NITEMS(seconds); i++) {
		uint32_t k = seconds[i].apart;
		uint32_t fdiv = w64_static(W64_F_FDIV, false, false, true,
		    true);
		uint64_t r4 = seconds[i].accepted ? SINGLE(TWO) : 0;
		wtl3164_node_t fpu;

		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, SINGLE(SIX)) &&
		    load_reg(context, &rig, 2, SINGLE(THREE)) &&
		    issue(context, &rig, fdiv, w64_dynamic(1, 0, 3, 2,
		    W64_X_NONE)) && idle(context, &rig, k - 1) &&
		    fdynamic(context, &rig, w64_dynamic(1, 0, 4, 2,
		    W64_X_NONE)) && idle(context, &rig, 10)) {
			fpu = w64_of(context, &rig, 0);
			TEST_CHECK(context, fpu.reg[3] == SINGLE(TWO) &&
			    fpu.reg[4] == r4, "divides %u words apart: R3 "
			    "0x%016llx, R4 0x%016llx", k,
			    (unsigned long long)fpu.reg[3],
			    (unsigned long long)fpu.reg[4]);
			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_DIVIDE_OVERLAP), "divides "
			    "%u words apart did not record "
			    "wtl3164-divide-overlap", k);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * Two long operations in flight and a third issue [WTL3164 p. 60]: a
 * divide into R3 at w lands at the end of w + 10; one into R4 at w + 9,
 * issue + L - 1, is accepted; one into R5 at w + 10 is ignored, since
 * R4's, due at w + 19, has not reached the multiplier's second stage,
 * while R3's lands in that word. No long operation is lost but the
 * ignored one (wtl3164-divide-overlap).
 */
static void
test_three_long_operations(test_context_t *context)
{
	uint32_t fdiv = w64_static(W64_F_FDIV, false, false, true, true);
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (load_reg(context, &rig, 1, SINGLE(SIX)) &&
	    load_reg(context, &rig, 2, SINGLE(THREE)) &&
	    issue(context, &rig, fdiv, w64_dynamic(1, 0, 3, 2, W64_X_NONE)) &&
	    idle(context, &rig, 8) &&
	    fdynamic(context, &rig, w64_dynamic(1, 0, 4, 2, W64_X_NONE)) &&
	    fdynamic(context, &rig, w64_dynamic(1, 0, 5, 2, W64_X_NONE)) &&
	    idle(context, &rig, 10)) {
		wtl3164_node_t fpu = w64_of(context, &rig, 1);

		TEST_CHECK(context, fpu.reg[3] == SINGLE(TWO) &&
		    fpu.reg[4] == SINGLE(TWO) && fpu.reg[5] == 0, "three "
		    "divides: R3 0x%016llx, R4 0x%016llx, R5 0x%016llx",
		    (unsigned long long)fpu.reg[3],
		    (unsigned long long)fpu.reg[4],
		    (unsigned long long)fpu.reg[5]);
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_DIVIDE_OVERLAP), "the ignored "
		    "divide did not record wtl3164-divide-overlap");
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * The divide unit unloads through the multiplier in the first word from
 * issue + L - 2 whose instruction does not use the multiplier, and the
 * result is written in the second half of the second word after the
 * unload starts [WTL3164 pp. 58-59]. A single divide 6 / 3 into R3 at w,
 * then instructions from w + 8, issue + L - 2: an FMUL there, a
 * multiplier instruction, delays the landing by one word, two FMULs by
 * two, an FCMP, a multiplier instruction too [p. 152], by one; an FADD,
 * the ALU's, does not delay it, nor does an FDIV, which occupies the
 * divide unit and is ignored.
 */
static void
test_divide_unload(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 static_field;
		uint32_t	 count;		/* words of it from w + 8 */
		uint32_t	 delay;		/* words R3's landing moves */
	} cases[] = {
		{ "fmul", W64_STATIC(W64_F_FMUL, false, false, true, true), 1,
		    1 },
		{ "two fmuls", W64_STATIC(W64_F_FMUL, false, false, true,
		    true), 2, 2 },
		{ "fcmp", W64_STATIC(W64_F_FCMP, false, false, true, true), 1,
		    1 },
		{ "fadd", W64_STATIC(W64_F_FADDSUB, true, true, false, false),
		    1, 0 },
		{ "fdiv", W64_STATIC(W64_F_FDIV, false, false, true, true), 1,
		    0 },
	};
	uint32_t fdiv = w64_static(W64_F_FDIV, false, false, true, true);
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		/*
		 * The idle words from the case's last, w + 7 + count, to
		 * w + 9 + delay, the word before the delayed landing.
		 */
		uint32_t before = 2 + cases[i].delay - cases[i].count;
		const fpu_step_t steps[] = {
			STEP_STATIC(fdiv),
			STEP_DYNAMIC(w64_dynamic(1, 0, 3, 2, W64_X_NONE)),
			STEP_IDLE(6),
			STEP_STATIC(cases[i].static_field),
			STEP_DYNAMIC_TIMES(w64_dynamic(1, 0, 6, 2, W64_X_NONE),
			    cases[i].count),
		};

		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, SINGLE(SIX)) &&
		    load_reg(context, &rig, 2, SINGLE(THREE)) &&
		    RUN_STEPS(context, &rig, steps) &&
		    idle(context, &rig, before)) {
			TEST_CHECK(context, w64_of(context, &rig, 1).reg[3] ==
			    0, "%s: the divide landed before w + %u",
			    cases[i].what, 10 + cases[i].delay);
			if (idle(context, &rig, 1))
				TEST_CHECK(context, w64_of(context, &rig,
				    1).reg[3] == SINGLE(TWO), "%s: the divide "
				    "did not land at w + %u: R3 0x%016llx",
				    cases[i].what, 10 + cases[i].delay,
				    (unsigned long long)w64_of(context, &rig,
				    1).reg[3]);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * TMC's delay pipes, counted word by word in the 6.1.04 image (research
 * survey 62.1, finding 4; mi-w64-pipes.lisp): each issues the next long
 * operation of a stream at t + L - 1, except the double divide's, whose
 * delay of 14 is followed by the next pair's static, its first dynamic, a
 * NOP that loads an operand half [CMIS p. 32], and the divide's static,
 * so that its next divide comes at t + L + 1; every pipe captures the
 * status at t + L + 1. Three operations of each stream into R3, R4 and
 * R5, on R1 = 9.0 and R2 = 3.0: every one is accepted and gives 3.0, and
 * every capture takes its operation's code, 4 for an exact positive
 * result [WTL3164 p. 64], with FPEX clear.
 */
static void
test_divide_pipes(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 static_field, baddr, latency;
		bool		 dbl;
		bool		 pair;		/* the double divide's pipe */
	} pipes[] = {
		{ "fdiv", W64_STATIC(W64_F_FDIV, false, false, true, true), 2,
		    10, false, false },
		{ "fsqrt", W64_STATIC(W64_F_MONADIC, true, false, true, false),
		    W64_G_MUL0, 16, false, false },
		{ "dfdiv by a constant", W64_STATIC(W64_F_DFDIV, false, false,
		    true, true), 2, 17, true, false },
		{ "dfdiv", W64_STATIC(W64_F_DFDIV, false, false, true, true), 2,
		    17, true, true },
		{ "dfsqrt", W64_STATIC(W64_F_MONADIC, false, false, true,
		    false), W64_G_MUL0, 30, true, false },
	};
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(pipes); i++) {
		uint32_t l = pipes[i].latency;
		uint32_t s = pipes[i].static_field, g = pipes[i].baddr;
		uint64_t three = pipes[i].dbl ? UINT64_C(0x4008000000000000) :
		    SINGLE(THREE);
		/*
		 * Operations at t, t + L - 1 and t + 2L - 2; each capture
		 * at its operation's t + L + 1.
		 */
		const fpu_step_t single[] = {
			STEP_STATIC(s),
			STEP_DYNAMIC(w64_dynamic(1, 0, 3, g, W64_X_NONE)),
			STEP_IDLE(l - 2),
			STEP_DYNAMIC(w64_dynamic(1, 0, 4, g, W64_X_NONE)),
			STEP_IDLE(1),
			STEP_SOP(CAPTURE_NEXT),
			STEP_IDLE(l - 4),
			STEP_DYNAMIC(w64_dynamic(1, 0, 5, g, W64_X_NONE)),
			STEP_IDLE(1),
			STEP_SOP(CAPTURE_NEXT),
			STEP_IDLE(l - 2),
			STEP_SOP(CAPTURE_NEXT),
		};
		/*
		 * Operations at t, t + L + 1 and t + 2L + 2, each after the
		 * delay, static A, its NOP dynamic, which loads R9's high
		 * half, and static B; each capture is the next divide's
		 * word, and the last at its t + L + 1.
		 */
		const fpu_step_t pair[] = {
			STEP_STATIC(s),
			STEP_DYNAMIC(w64_dynamic(1, 0, 3, g, W64_X_NONE)),
			STEP_IDLE(l - 3),
			STEP_STATIC(W64_MONADIC_NOP),
			STEP_DYNAMIC_READ(w64_dynamic(0, 9, 0, W64_G_NOP,
			    W64_X_REG_HIGH)),
			STEP_STATIC(s),
			STEP_DYNAMIC_BESIDE(SPRINT_RIG_SOP, CAPTURE_NEXT,
			    w64_dynamic(1, 0, 4, g, W64_X_NONE)),
			STEP_IDLE(l - 3),
			STEP_STATIC(W64_MONADIC_NOP),
			STEP_DYNAMIC_READ(w64_dynamic(0, 9, 0, W64_G_NOP,
			    W64_X_REG_HIGH)),
			STEP_STATIC(s),
			STEP_DYNAMIC_BESIDE(SPRINT_RIG_SOP, CAPTURE_NEXT,
			    w64_dynamic(1, 0, 5, g, W64_X_NONE)),
			STEP_IDLE(l),
			STEP_SOP(CAPTURE_NEXT),
		};
		bool ran;

		if (!open_rig(context, &rig))
			return;
		ran = load_reg(context, &rig, 1, pipes[i].dbl ?
		    UINT64_C(0x4022000000000000) : SINGLE(0x41100000)) &&
		    load_reg(context, &rig, 2, three);
		if (ran && pipes[i].pair)
			ran = RUN_STEPS(context, &rig, pair);
		else if (ran)
			ran = RUN_STEPS(context, &rig, single);
		if (ran) {
			wtl3164_node_t fpu = w64_of(context, &rig, 1);

			TEST_CHECK(context, fpu.reg[3] == three &&
			    fpu.reg[4] == three && fpu.reg[5] == three,
			    "%s: R3 0x%016llx, R4 0x%016llx, R5 0x%016llx",
			    pipes[i].what, (unsigned long long)fpu.reg[3],
			    (unsigned long long)fpu.reg[4],
			    (unsigned long long)fpu.reg[5]);
			for (uint32_t p = 0; p < 3; p++)
				TEST_CHECK(context, captured_code(context,
				    &rig, 1, p) == W64_CODE_EXACT_POS &&
				    captured(context, &rig, 1, 0, p) == 0,
				    "%s: capture %u took code %u, FPEX %u",
				    pipes[i].what, p, captured_code(context,
				    &rig, 1, p), captured(context, &rig, 1, 0,
				    p));
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * Paris's tangent issues four divides, each in a CMIS-FPU-DYN step, nine
 * words apart in single precision and sixteen in double, issue + L - 1,
 * and one word more where the IMP executor's loop-closing word falls
 * between two of them (research survey 62.1, finding 8; trig-imps.lisp).
 * Every divide is accepted [WTL3164 p. 60], and every quotient, read L or
 * more words after its divide, is the operation's: 6 / 3 into R3 to R6.
 */
static void
test_tangent_divides(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 static_field, latency;
		uint64_t	 six, three, two;
	} tangents[] = {
		{ "single", W64_STATIC(W64_F_FDIV, false, false, true, true),
		    10, SINGLE(SIX), SINGLE(THREE), SINGLE(TWO) },
		{ "double", W64_STATIC(W64_F_DFDIV, false, false, true, true),
		    17, UINT64_C(0x4018000000000000),
		    UINT64_C(0x4008000000000000),
		    UINT64_C(0x4000000000000000) },
	};
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(tangents); i++) {
		uint32_t gap = tangents[i].latency - 1;
		uint32_t fdiv = tangents[i].static_field;
		/* The third gap meets the executor's loop-closing word. */
		const fpu_step_t steps[] = {
			STEP_STATIC(fdiv),
			STEP_DYNAMIC(w64_dynamic(1, 0, 3, 2, W64_X_NONE)),
			STEP_IDLE(gap - 1),
			STEP_DYNAMIC(w64_dynamic(1, 0, 4, 2, W64_X_NONE)),
			STEP_IDLE(gap - 1),
			STEP_DYNAMIC(w64_dynamic(1, 0, 5, 2, W64_X_NONE)),
			STEP_IDLE(gap),
			STEP_DYNAMIC(w64_dynamic(1, 0, 6, 2, W64_X_NONE)),
			STEP_IDLE(tangents[i].latency),
		};

		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, tangents[i].six) &&
		    load_reg(context, &rig, 2, tangents[i].three) &&
		    RUN_STEPS(context, &rig, steps)) {
			wtl3164_node_t fpu = w64_of(context, &rig, 0);

			for (uint32_t r = 3; r <= 6; r++)
				TEST_CHECK(context, fpu.reg[r] ==
				    tangents[i].two, "%s tangent: R%u "
				    "0x%016llx", tangents[i].what, r,
				    (unsigned long long)fpu.reg[r]);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/* Whether a section's control holds a full result stage due at t. */
static bool
result_due(const fpu_control_t *fpu, uint64_t t)
{
	const fpu_result_t *stage = &fpu->result[t % FPU_RESULT_STAGES];

	return (stage->writes != 0 && stage->clock == t);
}

static bool
drive_due(const fpu_control_t *fpu, uint64_t t)
{
	const fpu_drive_t *drive = &fpu->drive[t % FPU_DRIVE_STAGES];

	return (drive->valid && drive->clock == t);
}

static bool
long_due(const fpu_control_t *fpu, uint64_t t)
{
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		if (fpu->longop[p].writes != 0 && fpu->longop[p].clock == t)
			return (true);
	}
	return (false);
}

/*
 * Words that keep every stage at its window's limit: under FADD's
 * static, each dynamic word issues R1 + R2 into R5, due two words on,
 * and stores R6's high half, a delayed-data store on the bus two words
 * on, where SPRINT's FB write latches it [WTL3164 pp. 18, 20]. From the
 * third such word on the result stages hold N and N + 1 and the drive
 * stages N - 1 and N, N being the clocked bundles. Then a single divide
 * into R8 (L = 10) and, at issue + L - 1, which the divide unit accepts
 * [WTL3164 p. 60], one into R9 leave two long operations in flight, due
 * at N and N + 9. No receive finds its stage taken, and every value
 * lands: 6 + 3 in R5, 6 / 3 in R8 and R9, R6's high half on the bus.
 */
static void
test_stages_at_limits(test_context_t *context)
{
	const fpu_step_t prepare[] = {
		STEP_STATIC(w64_static(W64_F_FADDSUB, true, true, false,
		    false)),
	};
	const fpu_step_t divides[] = {
		STEP_STATIC(w64_static(W64_F_FDIV, false, false, true, true)),
		STEP_DYNAMIC(w64_dynamic(1, 0, 8, 2, W64_X_NONE)),
		STEP_IDLE(8),
		STEP_DYNAMIC(w64_dynamic(1, 0, 9, 2, W64_X_NONE)),
	};
	uint32_t filling = w64_dynamic(1, 6, 5, 2, W64_X_STORE_HIGH);
	sprint_control_t control;
	sprint_rig_t rig;
	uint64_t n;

	if (!open_rig(context, &rig))
		return;
	if (!load_reg(context, &rig, 1, SINGLE(SIX)))
		goto out;
	if (!load_reg(context, &rig, 2, SINGLE(THREE)))
		goto out;
	if (!load_reg(context, &rig, 6, SINGLE(SEVEN)))
		goto out;
	if (!RUN_STEPS(context, &rig, prepare))
		goto out;

	for (uint32_t word = 0; word < 8; word++) {
		if (!fword(context, &rig, SPRINT_RIG_SOP, FB_WRITE_BYPASS,
		    false, true, filling))
			goto out;
		if (word < 2)
			continue;
		n = sprint_rig_clocked(&rig, 0);
		if (!TEST_REQUIRE(context, n != UINT64_MAX, "no clock count"))
			goto out;
		if (!TEST_REQUIRE(context, sprint_rig_control(&rig, 0,
		    &control), "the section is unreadable"))
			goto out;
		TEST_CHECK(context, result_due(&control.fpu, n) &&
		    result_due(&control.fpu, n + 1) &&
		    drive_due(&control.fpu, n - 1) &&
		    drive_due(&control.fpu, n), "word %u: the stages are not "
		    "at their limits at N = %llu", word, (unsigned long long)n);
	}

	if (!RUN_STEPS(context, &rig, divides))
		goto out;
	n = sprint_rig_clocked(&rig, 0);
	if (!TEST_REQUIRE(context, n != UINT64_MAX, "no clock count"))
		goto out;
	if (!TEST_REQUIRE(context, sprint_rig_control(&rig, 0, &control),
	    "the section is unreadable"))
		goto out;
	TEST_CHECK(context, long_due(&control.fpu, n) &&
	    long_due(&control.fpu, n + 9), "two divides are not due at N and "
	    "N + 9, N = %llu", (unsigned long long)n);

	if (idle(context, &rig, 10)) {
		wtl3164_node_t fpu = w64_of(context, &rig, 1);

		TEST_CHECK(context,
		    fpu.reg[5] == SINGLE(UINT32_C(0x41100000)) &&
		    fpu.reg[8] == SINGLE(TWO) && fpu.reg[9] == SINGLE(TWO) &&
		    node_of(context, &rig, 1).bypass == SEVEN, "R5 0x%016llx, "
		    "R8 0x%016llx, R9 0x%016llx, the stored word 0x%08x",
		    (unsigned long long)fpu.reg[5],
		    (unsigned long long)fpu.reg[8],
		    (unsigned long long)fpu.reg[9],
		    node_of(context, &rig, 1).bypass);
	}
	check_no_stop(context, &rig);
out:
	sprint_rig_close(&rig);
}

/*
 * The concurrent multiply-adds [WTL3164 pp. 116-118, 152]: in one word
 * the multiplier forms MAIN x MBIN and the ALU AAIN + ABIN, -AAIN + ABIN
 * or AAIN - ABIN, single for FUNC 0 to 2 and double for 8 to 10. With
 * MAIN and MBIN choosing X and Y, and AAIN and ABIN R1 = 1.0 and
 * R2 = 3.0, the sum is 4.0, 2.0 or -2.0. Both land at the end of w + 2
 * in CDADDR, R3, where the ALU's write wins [p. 45], so R3 holds the sum
 * and never the product; X = Y = 1 + 2^-12 in single, 1 + 2^-27 in
 * double, makes the product inexact, so SR3 takes its INX, ORed with the
 * exact sum's flags, and the lines the sum's code
 * (wtl3164-same-clock-code, recorded since the codes differ). Then
 * FMUL-FADD whose product overflows, X = Y = 2^127, and whose sum is
 * +inf + 3.0 shows the sum's code 2, recording the entry, and one whose
 * codes agree, 1.0 x 1.0 beside 1.0 + 3.0, records nothing.
 */
static void
test_concurrent(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 xy, r1;
		uint8_t		 code;
		bool		 differ;
	} codes[] = {
		{ "an overflowing product beside an infinite sum",
		    UINT32_C(0x7f000000), UINT32_C(0x7f800000),
		    W64_CODE_POS_INF, true },
		{ "agreeing codes", ONE, ONE, W64_CODE_EXACT_POS, false },
	};
	static const struct {
		const char	*what;
		uint32_t	 func;
		bool		 dbl;
		uint64_t	 sum;
		uint8_t		 code;
	} forms[] = {
		{ "fmul-fadd", 0, false, SINGLE(UINT32_C(0x40800000)),
		    W64_CODE_EXACT_POS },
		{ "fmul-fsubr", 1, false, SINGLE(TWO), W64_CODE_EXACT_POS },
		{ "fmul-fsub", 2, false, SINGLE(UINT32_C(0xc0000000)),
		    W64_CODE_EXACT_NEG },
		{ "dfmul-dfadd", 8, true, UINT64_C(0x4010000000000000),
		    W64_CODE_EXACT_POS },
		{ "dfmul-dfsubr", 9, true, UINT64_C(0x4000000000000000),
		    W64_CODE_EXACT_POS },
		{ "dfmul-dfsub", 10, true, UINT64_C(0xc000000000000000),
		    W64_CODE_EXACT_NEG },
	};
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(forms); i++) {
		bool dbl = forms[i].dbl;
		uint32_t xy_high = dbl ? UINT32_C(0x3ff00000) :
		    UINT32_C(0x3f800800);
		uint32_t xy_low = dbl ? UINT32_C(0x02000000) : 0;
		wtl3164_node_t fpu;

		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, dbl ?
		    UINT64_C(0x3ff0000000000000) : SINGLE(ONE)) &&
		    load_reg(context, &rig, 2, dbl ?
		    UINT64_C(0x4008000000000000) : SINGLE(THREE)) &&
		    load_bypass(context, &rig, xy_high) &&
		    xfer(context, &rig, W64_X_X_HIGH, 0) &&
		    xfer(context, &rig, W64_X_Y_HIGH, 0) &&
		    load_bypass(context, &rig, xy_low) &&
		    xfer(context, &rig, W64_X_X_LOW, 0) &&
		    xfer(context, &rig, W64_X_Y_LOW, 0) &&
		    w64_status_load(context, &rig, 3, 0)) {
			sprint_rig_renew(&rig);
			if (issue(context, &rig, w64_static(forms[i].func, true,
			    true, false, false), w64_dynamic(1, 0, 3, 2,
			    W64_X_NONE)) && idle(context, &rig, 1)) {
				TEST_CHECK(context, w64_of(context, &rig,
				    0).reg[3] == 0, "%s landed before w + 2",
				    forms[i].what);
				if (idle(context, &rig, 1)) {
					fpu = w64_of(context, &rig, 0);
					TEST_CHECK(context, fpu.reg[3] ==
					    forms[i].sum && fpu.sr[3] ==
					    W64_EXC_INX && (fpu.lines & 0x0f) ==
					    forms[i].code, "%s: R3 0x%016llx, "
					    "SR3 0x%02x, lines 0x%02x",
					    forms[i].what,
					    (unsigned long long)fpu.reg[3],
					    fpu.sr[3], fpu.lines);
				}
			}
			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_SAME_CLOCK_CODE) &&
			    !sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_UNDEFINED_OP), "%s: "
			    "same-clock-code %d, undefined-op %d",
			    forms[i].what, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_SAME_CLOCK_CODE),
			    sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_UNDEFINED_OP));
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}

	for (size_t i = 0; i < CM2_NITEMS(codes); i++) {
		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, SINGLE(codes[i].r1)) &&
		    load_reg(context, &rig, 2, SINGLE(THREE)) &&
		    load_bypass(context, &rig, codes[i].xy) &&
		    xfer(context, &rig, W64_X_X_HIGH, 0) &&
		    xfer(context, &rig, W64_X_Y_HIGH, 0)) {
			sprint_rig_renew(&rig);
			if (issue(context, &rig, w64_static(0, true, true,
			    false, false), w64_dynamic(1, 0, 3, 2,
			    W64_X_NONE)) && idle(context, &rig, 2))
				TEST_CHECK(context, (w64_of(context, &rig,
				    0).lines & 0x0f) == codes[i].code &&
				    sprint_rig_recorded(&rig,
				    CM2_INFERENCE_WTL3164_SAME_CLOCK_CODE) ==
				    codes[i].differ, "%s: lines 0x%02x, "
				    "same-clock-code %d", codes[i].what,
				    w64_of(context, &rig, 0).lines,
				    sprint_rig_recorded(&rig,
				    CM2_INFERENCE_WTL3164_SAME_CLOCK_CODE));
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * A chained add reads R[AADD] in its issue word w, as every operand does
 * [WTL3164 pp. 47-50, 153]: a result landing in it at the end of w
 * counts in a node whose SR1 bypass bit is set (wtl3164-bypass) and not
 * in one whose bit is clear, and a result landing at the end of w + 1
 * counts in neither. The form (AAIN, ABIN) = (0, 1) adds R[BADD] and uses
 * no latch. A divide R6 / R7 = 2.0 into R1, issued at d, lands at the end
 * of d + 10; R1 = 5.0 and R2 = 3.0 before, so the sum is 2.0 + 3.0 where
 * the divide counts and 5.0 + 3.0 where it does not.
 */
static void
test_chained(test_context_t *context)
{
	static const struct {
		const char	*what;
		bool		 divide;
		uint32_t	 idle;		/* words from the static to w */
		uint64_t	 with, without;	/* R4 by the node's bypass */
	} runs[] = {
		{ "alone", false, 8, SINGLE(UINT32_C(0x41000000)),
		    SINGLE(UINT32_C(0x41000000)) },
		{ "with a divide landing at w", true, 8,
		    SINGLE(UINT32_C(0x40a00000)),
		    SINGLE(UINT32_C(0x41000000)) },
		{ "with a divide landing at w + 1", true, 7,
		    SINGLE(UINT32_C(0x41000000)),
		    SINGLE(UINT32_C(0x41000000)) },
	};
	const uint32_t sr1[NODES] = {
		(uint32_t)COLD_SR1 << 24, (uint32_t)SR1_NO_BYPASS << 24
	};
	uint32_t chained = w64_static(W64_F_CHAIN_ADD, true, false, false,
	    true);
	uint32_t fdiv = w64_static(W64_F_FDIV, false, false, true, true);
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(runs); i++) {
		bool ok;

		if (!open_rig(context, &rig))
			return;
		ok = bypass_per_node(context, &rig, NODES, sr1) &&
		    status_load_bus(context, &rig, 1) &&
		    load_reg(context, &rig, 1, SINGLE(UINT32_C(0x40a00000))) &&
		    load_reg(context, &rig, 2, SINGLE(THREE)) &&
		    load_reg(context, &rig, 6, SINGLE(SIX)) &&
		    load_reg(context, &rig, 7, SINGLE(THREE));
		/* The divide's dynamic at d, or two idle words. */
		ok = ok && (runs[i].divide ? issue(context, &rig, fdiv,
		    w64_dynamic(6, 0, 1, 7, W64_X_NONE)) : idle(context, &rig,
		    2));
		ok = ok && fstatic(context, &rig, chained) &&
		    idle(context, &rig, runs[i].idle) &&
		    fdynamic(context, &rig, w64_dynamic(1, 0, 4, 2,
		    W64_X_NONE));
		if (ok && idle(context, &rig, 1))
			TEST_CHECK(context, w64_of(context, &rig, 0).reg[4] ==
			    0, "%s: the sum landed before w + 2",
			    runs[i].what);
		if (ok && idle(context, &rig, 1)) {
			uint64_t with = w64_of(context, &rig, 0).reg[4];
			uint64_t without = w64_of(context, &rig, 1).reg[4];

			TEST_CHECK(context, with == runs[i].with &&
			    without == runs[i].without, "%s: the sum with "
			    "bypass 0x%016llx, without 0x%016llx, expected "
			    "0x%016llx and 0x%016llx", runs[i].what,
			    (unsigned long long)with,
			    (unsigned long long)without,
			    (unsigned long long)runs[i].with,
			    (unsigned long long)runs[i].without);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * A divide and an add landing in one register at the end of one clock:
 * the long stage lands first and the result stage after it, so the ALU's
 * write wins as it does over the multiplier's [WTL3164 p. 45], and the
 * lines keep the ALU's code (wtl3164-same-clock-code). The divide
 * R6 / R7 = 2.0 into R4, issued at d, lands at the end of d + 10; the
 * add R1 + R2 = -2.0 into R4 lands at the end of its word + 2. An add
 * landing a clock before the divide is overwritten by it.
 */
static void
test_same_clock_landing(test_context_t *context)
{
	static const struct {
		const char	*what;
		bool		 divide, add;
		uint32_t	 gap;		/* idle words after d */
		uint64_t	 r4;
		bool		 add_code;	/* the lines keep the add's */
	} runs[] = {
		{ "the divide alone", true, false, 10, SINGLE(TWO), false },
		{ "the add alone", false, true, 0, SINGLE(UINT32_C(0xc0000000)),
		    true },
		{ "the add landing with the divide", true, true, 6,
		    SINGLE(UINT32_C(0xc0000000)), true },
		{ "the add landing a clock earlier", true, true, 5, SINGLE(TWO),
		    false },
	};
	uint32_t fdiv = w64_static(W64_F_FDIV, false, false, true, true);
	uint32_t fadd = w64_static(W64_F_FADDSUB, true, true, false, false);
	uint8_t code[2] = { 0, 0 };	/* the divide's and the add's alone */
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(runs); i++) {
		bool ok;

		if (!open_rig(context, &rig))
			return;
		sprint_rig_renew(&rig);
		ok = load_reg(context, &rig, 1, SINGLE(ONE)) &&
		    load_reg(context, &rig, 2, SINGLE(UINT32_C(0xc0400000))) &&
		    load_reg(context, &rig, 6, SINGLE(SIX)) &&
		    load_reg(context, &rig, 7, SINGLE(THREE));
		ok = ok && (!runs[i].divide || issue(context, &rig, fdiv,
		    w64_dynamic(6, 0, 4, 7, W64_X_NONE)));
		ok = ok && idle(context, &rig, runs[i].gap);
		/* The add's static and dynamic, then words to d + 10. */
		ok = ok && (!runs[i].add || (issue(context, &rig, fadd,
		    w64_dynamic(1, 0, 4, 2, W64_X_NONE)) && idle(context, &rig,
		    runs[i].divide ? 10 - runs[i].gap - 2 : 2)));
		if (ok) {
			wtl3164_node_t fpu = w64_of(context, &rig, 0);
			uint8_t lines = fpu.lines & 0x0f;

			if (runs[i].divide != runs[i].add)
				code[runs[i].add] = lines;
			TEST_CHECK(context, fpu.reg[4] == runs[i].r4 &&
			    lines == code[runs[i].add_code], "%s: R4 "
			    "0x%016llx, code %u, expected 0x%016llx and %u",
			    runs[i].what,
			    (unsigned long long)fpu.reg[4], lines,
			    (unsigned long long)runs[i].r4,
			    code[runs[i].add_code]);
			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_SAME_CLOCK_CODE) ==
			    (runs[i].divide && runs[i].add && runs[i].gap == 6),
			    "%s: the same-clock-code record", runs[i].what);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
	TEST_CHECK(context, code[0] != code[1], "the divide and the add "
	    "drive one code, %u", code[0]);
}

/*
 * Status registers [wtl3164-spec.sbin4; wtl3164-init-uc.lisp; manual
 * 6.3]: STATUS-STORE drives SRn in bits 31:24 with 0 below
 * (wtl3164-status-store), as cold boot reads them back. A select of 12
 * to 15, ABIN and MBIN both 1, is no encoding of the listing [WTL3164
 * pp. 148, 150]: the word is reserved, so it stores nothing, leaving the
 * bus undriven, and loads nothing (wtl3164-undefined-op), as is a status
 * store in a word whose XCNT transfers [p. 93]. A status load that would
 * leave another timing stops before it changes anything.
 */
static void
test_status_registers(test_context_t *context)
{
	static const struct {
		uint32_t	select;
		uint32_t	expected;
	} stores[] = {
		{ 1, (uint32_t)COLD_SR1 << 24 },
		{ 0, (uint32_t)COLD_SR0 << 24 },
		{ 2, (uint32_t)COLD_SR2 << 24 },
		{ 12, UINT32_MAX },
	};
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	for (size_t i = 0; i < CM2_NITEMS(stores); i++) {
		if (!load_bypass(context, &rig, 0xdeadbeef) ||
		    !issue(context, &rig, w64_status_static(stores[i].select),
		    w64_dynamic(0, 0, 0, W64_G_STATUS_STORE, W64_X_NONE)) ||
		    !idle(context, &rig, 1) ||
		    !sop(context, &rig, FB_WRITE_BYPASS))
			break;
		TEST_CHECK(context, node_of(context, &rig, 1).bypass ==
		    stores[i].expected, "a store of SR%u gave 0x%08x, expected "
		    "0x%08x", stores[i].select, node_of(context, &rig, 1).bypass,
		    stores[i].expected);
	}
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3164_STATUS_STORE) && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3164_UNDEFINED_OP) && !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3164_STATUS_SELECT), "the stores did not record "
	    "wtl3164-status-store and -undefined-op alone");
	/* SR3 by a load, which a select of 13 leaves alone. */
	if (w64_status_load(context, &rig, 3, 0x5a) &&
	    w64_status_load(context, &rig, 13, 0xff))
		TEST_CHECK(context, w64_of(context, &rig, 0).sr[3] == 0x5a,
		    "SR3 0x%02x", w64_of(context, &rig, 0).sr[3]);
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);

	/* SR0 with bit 3 set selects another timing: a stop. */
	if (!open_rig(context, &rig))
		return;
	if (w64_status_load(context, &rig, 0, 0x09)) {
		TEST_CHECK(context, strcmp(sprint_rig_stop(&rig),
		    "part-unmodeled") == 0 && strcmp(sprint_rig_stop_action(
		    &rig), "sprint-sop+wtl3164-status-load") == 0,
		    "a timing load: %s at %s", sprint_rig_stop(&rig),
		    sprint_rig_stop_action(&rig));
		TEST_CHECK(context, w64_of(context, &rig, 0).sr[0] == COLD_SR0,
		    "the stopped load changed SR0 to 0x%02x",
		    w64_of(context, &rig, 0).sr[0]);
	}
	sprint_rig_close(&rig);

	/* SR1 with I/O mode 0: a stop too. */
	if (!open_rig(context, &rig))
		return;
	if (w64_status_load(context, &rig, 1, 0x40))
		TEST_CHECK(context, strcmp(sprint_rig_stop(&rig),
		    "part-unmodeled") == 0, "an I/O-mode load: %s",
		    sprint_rig_stop(&rig));
	sprint_rig_close(&rig);

	/* A status store beside a store transfer: reserved, no stop. */
	if (!open_rig(context, &rig))
		return;
	sprint_rig_renew(&rig);
	if (issue(context, &rig, w64_status_static(1), w64_dynamic(0, 0, 0,
	    W64_G_STATUS_STORE, W64_X_STORE_LOW)) && idle(context, &rig, 2)) {
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_UNDEFINED_OP) &&
		    !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_STATUS_STORE), "a status store "
		    "beside a store transfer: undefined-op %d status-store %d",
		    sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_UNDEFINED_OP),
		    sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_STATUS_STORE));
		check_no_stop(context, &rig);
	}
	sprint_rig_close(&rig);
}

/*
 * Readings of the status registers and of power-up state (design-fpu.md
 * 6.2, 16.2):
 * - fpu-power-up-zero: an operation on registers no load has written,
 *   and none once both are loaded;
 * - wtl3164-io-mode: a transfer in a node whose I/O mode is still the
 *   power-up 0, and none after cold boot's SR1 load;
 * - wtl3164-status-registers: SR5 holds what is loaded and a
 *   STATUS-STORE of it records the reading.
 * A mode change takes effect in the next word [WTL3164 p. 66], which
 * labels nothing: DFCNVT of X = 1 + 2^-24 + 2^-30 in the word after a
 * status load of SR0, or two words after, rounds by the loaded mode, to
 * 1.0 toward zero and to 1 + 2^-23 to nearest. The word's static is
 * still the load's MONADIC one naming SR0, every select clear, so group
 * 10 is DFCNVT of X [p. 154].
 */
static void
test_status_readings(test_context_t *context)
{
	uint32_t fadd = w64_static(W64_F_FADDSUB, true, true, false, false);
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (issue(context, &rig, fadd, w64_dynamic(1, 0, 3, 2, W64_X_NONE)) &&
	    idle(context, &rig, 2))
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_FPU_POWER_UP_ZERO), "an add of unwritten "
		    "registers did not record fpu-power-up-zero");
	if (load_reg(context, &rig, 1, SINGLE(ONE)) &&
	    load_reg(context, &rig, 2, SINGLE(TWO))) {
		sprint_rig_renew(&rig);
		if (issue(context, &rig, fadd, w64_dynamic(1, 0, 3, 2,
		    W64_X_NONE)) && idle(context, &rig, 2))
			TEST_CHECK(context, !sprint_rig_recorded(&rig,
			    CM2_INFERENCE_FPU_POWER_UP_ZERO) &&
			    w64_of(context, &rig, 0).reg[3] == SINGLE(THREE),
			    "an add of loaded registers: R3 0x%016llx, "
			    "power-up record %d",
			    (unsigned long long)w64_of(context, &rig, 0).reg[3],
			    sprint_rig_recorded(&rig,
			    CM2_INFERENCE_FPU_POWER_UP_ZERO));
	}
	TEST_CHECK(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3164_IO_MODE), "a transfer after cold boot "
	    "recorded wtl3164-io-mode");

	/* SR5 holds what is loaded; its store records the reading. */
	sprint_rig_renew(&rig);
	if (w64_status_load(context, &rig, 5, 0x77) &&
	    load_bypass(context, &rig, 0xdeadbeef) &&
	    issue(context, &rig, w64_status_static(5), w64_dynamic(0, 0, 0,
	    W64_G_STATUS_STORE, W64_X_NONE)) && idle(context, &rig, 1) &&
	    sop(context, &rig, FB_WRITE_BYPASS))
		TEST_CHECK(context, node_of(context, &rig, 1).bypass ==
		    UINT32_C(0x77000000) && sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_STATUS_REGISTERS), "a store of SR5 "
		    "gave 0x%08x, status-registers %d",
		    node_of(context, &rig, 1).bypass, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_STATUS_REGISTERS));

	/* DFCNVT the word after SR0's load, then two words after. */
	for (uint32_t i = 0; i < 4; i++) {
		static const uint8_t modes[2] = {
			COLD_SR0 | W64_ROUND_ZERO << W64_SR0_ROUNDING_SHIFT,
			COLD_SR0
		};
		static const uint32_t expected[2] = {
			ONE, UINT32_C(0x3f800001)
		};
		uint32_t gap = i / 2;
		uint64_t r3;

		sprint_rig_renew(&rig);
		if (!load_bypass(context, &rig, UINT32_C(0x3ff00000)) ||
		    !xfer(context, &rig, W64_X_X_HIGH, 0) ||
		    !load_bypass(context, &rig, UINT32_C(0x10400000)) ||
		    !xfer(context, &rig, W64_X_X_LOW, 0) ||
		    !w64_status_load(context, &rig, 0, modes[i % 2]) ||
		    !idle(context, &rig, gap) ||
		    !fdynamic(context, &rig, w64_dynamic(0, 0, 3, W64_G_ALU2,
		    W64_X_NONE)) || !idle(context, &rig, 2))
			break;
		r3 = w64_of(context, &rig, 0).reg[3];
		TEST_CHECK(context, r3 == SINGLE(expected[i % 2]) &&
		    !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_STATUS_REGISTERS), "DFCNVT %u words "
		    "after SR0 0x%02x: R3 0x%016llx, status-registers %d",
		    gap + 1, modes[i % 2], (unsigned long long)r3,
		    sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_STATUS_REGISTERS));
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);

	/* Before cold boot's loads, SR1's I/O mode is 0. */
	if (!open_nodes(context, &rig, NODES))
		return;
	if (load_reg(context, &rig, 1, SINGLE(ONE)))
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_IO_MODE) &&
		    w64_of(context, &rig, 0).reg[1] == SINGLE(ONE), "a load "
		    "in I/O mode 0: R1 0x%016llx, io-mode record %d",
		    (unsigned long long)w64_of(context, &rig, 0).reg[1],
		    sprint_rig_recorded(&rig, CM2_INFERENCE_WTL3164_IO_MODE));
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * FDCNVT widens a single to a double and DFCNVT narrows a double to a
 * single [WTL3164 pp. 130-131, 155]: group 10 with ABIN 1 and 0, AAIN
 * naming R[AADD]. 1.5 either way. The data sheet settles
 * wtl3164-precision-conversions, which is never recorded.
 */
static void
test_precision_conversions(test_context_t *context)
{
	static const struct {
		const char	*what;
		bool		 abin;
		uint64_t	 operand, expected;
	} conversions[] = {
		{ "fdcnvt", true, SINGLE(UINT32_C(0x3fc00000)),
		    UINT64_C(0x3ff8000000000000) },
		{ "dfcnvt", false, UINT64_C(0x3ff8000000000000),
		    SINGLE(UINT32_C(0x3fc00000)) },
	};

	for (size_t i = 0; i < CM2_NITEMS(conversions); i++) {
		sprint_rig_t rig;

		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, conversions[i].operand) &&
		    issue(context, &rig, w64_static(W64_F_MONADIC,
		    conversions[i].abin, true, false, false),
		    w64_dynamic(1, 0, 3, W64_G_ALU2, W64_X_NONE)) &&
		    idle(context, &rig, 2))
			TEST_CHECK(context, w64_of(context, &rig, 0).reg[3] ==
			    conversions[i].expected && !sprint_rig_recorded(
			    &rig, CM2_INFERENCE_WTL3164_PRECISION_CONVERSIONS),
			    "%s of 0x%016llx gave 0x%016llx, record %d",
			    conversions[i].what,
			    (unsigned long long)conversions[i].operand,
			    (unsigned long long)w64_of(context, &rig, 0).reg[3],
			    sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_PRECISION_CONVERSIONS));
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * FLOAT converts an integer to a single and truncates toward zero,
 * whatever the rounding mode, a deviation the sheet marks as not IEEE,
 * and sets INX for a result it cuts short; DFLOAT is exact [WTL3164
 * pp. 130, 133]: group 9 with MBIN 1 and 0, AAIN naming R[AADD], the
 * integer in bits 52:21. 2^24 + 3 is no single: truncated it is
 * 2^24 + 2, and rounded to nearest, or up, 2^24 + 4.
 */
static void
test_float_truncates(test_context_t *context)
{
	static const struct {
		const char	*what;
		bool		 dbl;
		int32_t		 integer;
		uint8_t		 sr0;
		uint64_t	 expected;
	} floats[] = {
		{ "float to nearest", false, 16777219, COLD_SR0,
		    SINGLE(UINT32_C(0x4b800001)) },
		{ "float up", false, 16777219, COLD_SR0 |
		    W64_ROUND_UP << W64_SR0_ROUNDING_SHIFT,
		    SINGLE(UINT32_C(0x4b800001)) },
		{ "float of a negative, down", false, -16777219, COLD_SR0 |
		    W64_ROUND_DOWN << W64_SR0_ROUNDING_SHIFT,
		    SINGLE(UINT32_C(0xcb800001)) },
		{ "dfloat", true, 16777219, COLD_SR0,
		    UINT64_C(0x4170000030000000) },
	};

	for (size_t i = 0; i < CM2_NITEMS(floats); i++) {
		uint64_t operand = (uint64_t)(uint32_t)floats[i].integer << 21;
		uint8_t inx = floats[i].dbl ? 0 : W64_EXC_INX;
		wtl3164_node_t fpu;
		sprint_rig_t rig;

		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, operand) &&
		    w64_status_load(context, &rig, 0, floats[i].sr0) &&
		    issue(context, &rig, w64_static(W64_F_MONADIC, true,
		    true, false, !floats[i].dbl), w64_dynamic(1, 0, 3,
		    W64_G_ALU1, W64_X_NONE)) && idle(context, &rig, 2)) {
			fpu = w64_of(context, &rig, 0);
			TEST_CHECK(context, fpu.reg[3] == floats[i].expected &&
			    (fpu.sr[3] & W64_EXC_INX) == inx, "%s of %d: R3 "
			    "0x%016llx, SR3 0x%02x; expected 0x%016llx, INX "
			    "%d", floats[i].what, floats[i].integer,
			    (unsigned long long)fpu.reg[3], fpu.sr[3],
			    (unsigned long long)floats[i].expected, inx != 0);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * The passes and absolute values are floating operations: they raise NaN
 * for a NaN operand, DNRM for a denormal one under DNRM CONTROL 1 and
 * read a denormal as zero, and drive the delivered value's code
 * [WTL3164 pp. 64, 137-138]; a NaN passes FPASS unchanged and leaves
 * FABS with sign 0 [p. 159]. A conversion of a NaN to integer raises NaN
 * alone [p. 132] and drives code 15 [p. 64]; it gives 0x7FFFFFFF
 * (wtl3164-conversions). Group 6 with (ABIN, MBIN) (1, 0) FPASS, (1, 1)
 * FABS and (0, 0) DFPASS, MAIN naming R1; group 8 FIX with AAIN naming
 * R1. SR2 is 0x00 or 0x10, DNRM CONTROL clear or set, with no enable.
 */
static void
test_pass_flags(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 static_field, baddr;
		uint8_t		 sr2;
		uint64_t	 operand, expected;
		uint8_t		 sr3, code;
	} passes[] = {
		{ "fpass of a signalling NaN", W64_STATIC(W64_F_MONADIC, true,
		    false, true, false), W64_G_MUL2, 0x00,
		    SINGLE(UINT32_C(0x7fa00000)), SINGLE(UINT32_C(0x7fa00000)),
		    W64_EXC_NAN, W64_CODE_NAN },
		{ "fabs of a negative NaN", W64_STATIC(W64_F_MONADIC, true,
		    false, true, true), W64_G_MUL2, 0x00,
		    SINGLE(UINT32_C(0xffa00000)), SINGLE(UINT32_C(0x7fa00000)),
		    W64_EXC_NAN, W64_CODE_NAN },
		{ "fpass of a denormal, DNRM CONTROL 0",
		    W64_STATIC(W64_F_MONADIC, true, false, true, false),
		    W64_G_MUL2, 0x00, SINGLE(UINT32_C(0x80000001)),
		    SINGLE(UINT32_C(0x80000000)), 0, W64_CODE_NEG_ZERO },
		{ "fpass of a denormal, DNRM CONTROL 1",
		    W64_STATIC(W64_F_MONADIC, true, false, true, false),
		    W64_G_MUL2, 0x10, SINGLE(UINT32_C(0x80000001)),
		    SINGLE(UINT32_C(0x80000000)), W64_EXC_DNRM, W64_CODE_DNRM },
		{ "dfpass of a denormal, DNRM CONTROL 1",
		    W64_STATIC(W64_F_MONADIC, false, false, true, false),
		    W64_G_MUL2, 0x10, UINT64_C(0x0000000000000001), 0,
		    W64_EXC_DNRM, W64_CODE_DNRM },
		{ "fix of a negative NaN", W64_STATIC(W64_F_MONADIC, true,
		    true, false, true), W64_G_ALU0, 0x00,
		    SINGLE(UINT32_C(0xffc00000)), INTEGER(0x7fffffff),
		    W64_EXC_NAN, W64_CODE_NAN },
		{ "dfix of a NaN", W64_STATIC(W64_F_MONADIC, false, true,
		    false, true), W64_G_ALU0, 0x00,
		    UINT64_C(0x7ff8000000000000), INTEGER(0x7fffffff),
		    W64_EXC_NAN, W64_CODE_NAN },
	};

	for (size_t i = 0; i < CM2_NITEMS(passes); i++) {
		wtl3164_node_t fpu;
		sprint_rig_t rig;

		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, passes[i].operand) &&
		    w64_status_load(context, &rig, 2, passes[i].sr2) &&
		    w64_status_load(context, &rig, 3, 0) &&
		    issue(context, &rig, passes[i].static_field,
		    w64_dynamic(1, 0, 3, passes[i].baddr, W64_X_NONE)) &&
		    idle(context, &rig, 2)) {
			fpu = w64_of(context, &rig, 0);
			TEST_CHECK(context, fpu.reg[3] == passes[i].expected &&
			    fpu.sr[3] == passes[i].sr3 && (fpu.lines & 0x0f) ==
			    passes[i].code, "%s: R3 0x%016llx, SR3 0x%02x, "
			    "lines 0x%02x; expected 0x%016llx, 0x%02x, code %u",
			    passes[i].what, (unsigned long long)fpu.reg[3],
			    fpu.sr[3], fpu.lines,
			    (unsigned long long)passes[i].expected,
			    passes[i].sr3, passes[i].code);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * The INX enable lets INX raise FPEX [WTL3164 p. 73], and the add,
 * multiply, divide and chained status maps also mark it among the bits
 * that change their results [pp. 110, 112, 118, 122]: the model changes
 * no result by it and records wtl3164-inx-enable for a floating add,
 * subtract, multiply or divide in a node that enables INX. FADD of 1.0
 * and 2^-25 with SR0 0x01 and SR2 0x02 lies in fpu-host's domain, and
 * gives 1.0 with INX, code 6 and FPEX on either path of fpu-host, which
 * the harness toggles; under cold boot's SR2, INX disabled, it records
 * nothing. A strict machine stops at the FADD's word on the entry.
 */
static void
test_inx_enable(test_context_t *context)
{
	static const struct {
		uint8_t	sr2;
		bool	enabled;
	} enables[] = {
		{ 0x02, true }, { COLD_SR2, false },
	};
	uint32_t fadd = w64_static(W64_F_FADDSUB, true, true, false, false);
	uint32_t r1_plus_r2 = w64_dynamic(1, 0, 3, 2, W64_X_NONE);
	sprint_rig_t rig, strict;
	cm2_error_t error;

	for (size_t i = 0; i < CM2_NITEMS(enables); i++) {
		bool enabled = enables[i].enabled;
		wtl3164_node_t fpu;

		if (!open_rig(context, &rig))
			return;
		if (!w64_status_load(context, &rig, 0, 0x01) ||
		    !w64_status_load(context, &rig, 2, enables[i].sr2) ||
		    !w64_status_load(context, &rig, 3, 0) ||
		    !load_reg(context, &rig, 1, SINGLE(ONE)) ||
		    !load_reg(context, &rig, 2, SINGLE(UINT32_C(0x33000000))))
			goto next;
		sprint_rig_renew(&rig);
		if (!issue(context, &rig, fadd, r1_plus_r2) ||
		    !idle(context, &rig, 2))
			goto next;
		fpu = w64_of(context, &rig, 0);
		TEST_CHECK(context, fpu.reg[3] == SINGLE(ONE) &&
		    fpu.sr[3] == W64_EXC_INX && fpu.lines ==
		    (W64_CODE_INEXACT_POS | (enabled ? 0x10 : 0)) &&
		    sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_INX_ENABLE) == enabled,
		    "1.0 + 2^-25 under SR2 0x%02x: R3 0x%016llx, SR3 0x%02x, "
		    "lines 0x%02x, wtl3164-inx-enable recorded %d",
		    enables[i].sr2, (unsigned long long)fpu.reg[3], fpu.sr[3],
		    fpu.lines, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_INX_ENABLE));
		check_no_stop(context, &rig);
next:
		sprint_rig_close(&rig);
	}

	/* The same FADD's word on a strict copy of the machine. */
	if (!open_rig(context, &rig))
		return;
	if (!w64_status_load(context, &rig, 0, 0x01) ||
	    !w64_status_load(context, &rig, 2, 0x02) ||
	    !load_reg(context, &rig, 1, SINGLE(ONE)) ||
	    !load_reg(context, &rig, 2, SINGLE(UINT32_C(0x33000000))) ||
	    !fstatic(context, &rig, fadd)) {
		sprint_rig_close(&rig);
		return;
	}
	if (!TEST_REQUIRE_STATUS(context, sprint_rig_copy_strict(&rig,
	    &strict, &error), CM2_OK, &error)) {
		sprint_rig_close(&rig);
		return;
	}
	sprint_rig_close(&rig);
	(void)sprint_rig_fpu_word(&strict, SPRINT_RIG_NOP, 0, false, true,
	    r1_plus_r2, &error);
	TEST_CHECK(context, strcmp(sprint_rig_stop(&strict),
	    "strict-inference") == 0 && sprint_rig_stop_inference(&strict) ==
	    CM2_INFERENCE_WTL3164_INX_ENABLE, "a strict FADD with INX "
	    "enabled stopped by %s (inference %d)", sprint_rig_stop(&strict),
	    (int)sprint_rig_stop_inference(&strict));
	sprint_rig_close(&strict);
}

/*
 * A mode change takes effect in the next word [WTL3164 p. 66], and an
 * operation in flight completes under the modes it issued with
 * (wtl3164-mode-change): a word whose loads write SR0, SR1 or SR2 while
 * a stage is due after it records the entry. A divide issued at w lands
 * at w + 10 [p. 60]. Of a load of SR3 and one of SR0 at w + 4, while it
 * is in flight, one of SR0 at w + 10, the landing word, and one of SR2
 * at w + 12, after it, only the load of SR0 at w + 4 records the entry,
 * and every divide gives R3 = 3.0. RESET, which zeroes SR0 to SR11
 * [p. 140], at w + 2 records it too.
 */
static void
test_mode_change(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 sr;
		uint32_t	 before;	/* the load's dynamic at w + 4 +
						   before */
		uint8_t		 byte;
		bool		 recorded;
	} loads[] = {
		{ "SR3 in flight", 3, 0, 0x00, false },
		{ "SR0 in flight", 0, 0, COLD_SR0, true },
		{ "SR0 in the landing word", 0, 6, COLD_SR0, false },
		{ "SR2 after the landing", 2, 8, COLD_SR2, false },
	};
	uint32_t fdiv = w64_static(W64_F_FDIV, false, false, true, true);
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(loads); i++) {
		if (!open_rig(context, &rig))
			return;
		if (!load_reg(context, &rig, 1, SINGLE(0x41100000)) ||
		    !load_reg(context, &rig, 2, SINGLE(THREE)))
			goto next;
		sprint_rig_renew(&rig);
		/* The load's bypass words at w + 1 and w + 2, its static at
		   w + 3 and its dynamic at w + 4, after the idle words. */
		if (!issue(context, &rig, fdiv, w64_dynamic(1, 0, 3, 2,
		    W64_X_NONE)) || !idle(context, &rig, loads[i].before) ||
		    !w64_status_load(context, &rig, loads[i].sr,
		    loads[i].byte) || !idle(context, &rig, 10))
			goto next;
		TEST_CHECK(context, w64_of(context, &rig, 0).reg[3] ==
		    SINGLE(THREE) && sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_MODE_CHANGE) == loads[i].recorded,
		    "a load of %s: R3 0x%016llx, wtl3164-mode-change "
		    "recorded %d", loads[i].what,
		    (unsigned long long)w64_of(context, &rig, 0).reg[3],
		    sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3164_MODE_CHANGE));
		check_no_stop(context, &rig);
next:
		sprint_rig_close(&rig);
	}

	if (!open_rig(context, &rig))
		return;
	if (load_reg(context, &rig, 1, SINGLE(0x41100000)) &&
	    load_reg(context, &rig, 2, SINGLE(THREE))) {
		sprint_rig_renew(&rig);
		if (issue(context, &rig, fdiv, w64_dynamic(1, 0, 3, 2,
		    W64_X_NONE)) && issue(context, &rig, W64_STATIC(
		    W64_F_MONADIC, false, false, false, true), w64_dynamic(0,
		    0, 0, W64_G_NOP, W64_X_NONE)) && idle(context, &rig, 10))
			TEST_CHECK(context, w64_of(context, &rig, 0).reg[3] ==
			    SINGLE(THREE) && sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_MODE_CHANGE), "RESET in "
			    "flight: R3 0x%016llx, wtl3164-mode-change "
			    "recorded %d",
			    (unsigned long long)w64_of(context, &rig, 0).reg[3],
			    sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_MODE_CHANGE));
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * DSR-in-progress, SR11 bit 6, is set from the third cycle of a divide
 * or square root and cleared in the cycle before its result is written
 * [WTL3164 p. 81]; a STATUS-STORE of SR11 at s reads it 1 while a long
 * operation lands at s + 2 or later, so has not started its unload
 * [p. 58]. A divide issued at w lands at w + 10 [p. 60]: a store at
 * w + 2, the first after it, since the store's static needs a word of
 * its own and no long operation issues under it [pp. 152, 154], and one
 * at w + 8 read 1, and one at w + 9 reads 0. A
 * status load of SR11 with bit 6 set leaves a store reading 0 with
 * nothing in flight: the bit ignores the load [p. 81].
 */
static void
test_dsr_in_progress(test_context_t *context)
{
	static const struct {
		uint32_t	after;		/* the store at w + after */
		bool		in_progress;
	} stores[] = {
		{ 2, true }, { 8, true }, { 9, false },
	};
	uint32_t fdiv = w64_static(W64_F_FDIV, false, false, true, true);
	uint32_t store_sr11 = w64_dynamic(0, 0, 0, W64_G_STATUS_STORE,
	    W64_X_NONE);
	sprint_rig_t rig;
	uint32_t bit;

	for (size_t i = 0; i < CM2_NITEMS(stores); i++) {
		if (!open_rig(context, &rig))
			return;
		if (!load_reg(context, &rig, 1, SINGLE(0x41100000)) ||
		    !load_reg(context, &rig, 2, SINGLE(THREE)))
			goto next;
		sprint_rig_renew(&rig);
		/* The store's static at w + after - 1, its word on the bus
		   two words after its dynamic. */
		if (!issue(context, &rig, fdiv, w64_dynamic(1, 0, 3, 2,
		    W64_X_NONE)) || !idle(context, &rig, stores[i].after - 2) ||
		    !issue(context, &rig, w64_status_static(11), store_sr11) ||
		    !idle(context, &rig, 1) ||
		    !sop(context, &rig, FB_WRITE_BYPASS))
			goto next;
		bit = node_of(context, &rig, 0).bypass >> 24 & 0x40;
		TEST_CHECK(context, (bit != 0) == stores[i].in_progress,
		    "a store of SR11 at w + %u: DSR-in-progress %u",
		    stores[i].after, bit != 0);
		check_no_stop(context, &rig);
next:
		sprint_rig_close(&rig);
	}

	if (!open_rig(context, &rig))
		return;
	if (w64_status_load(context, &rig, 11, 0x40) &&
	    issue(context, &rig, w64_status_static(11), store_sr11) &&
	    idle(context, &rig, 1) && sop(context, &rig, FB_WRITE_BYPASS))
		TEST_CHECK(context, (node_of(context, &rig, 0).bypass >> 24 &
		    0x40) == 0, "a store of SR11 after a load of 0x40 read "
		    "0x%08x", node_of(context, &rig, 0).bypass);
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * Status codes and FPEX (WT3X64 p. 18; NS32580 p. 22): an unchained
 * result's code is on S3 to S0 from the end of w + 2, so captures in
 * w + 3 and w + 4 take it and one in w + 2 does not; an exception SR2
 * enables raises FPEX in the first of those cycles only
 * (wtl3164-status-lines). SR3 gathers the exceptions. A capture of FPEX
 * under SIGNAL-FLOAT-EXCEPTION sets FLOAT-EXCEPTION. Compares of the
 * MAIN and MBIN operands drive 0, 4, 5 or 15, write the condition
 * (AAIN, ABIN) chooses, here greater, into SR11's FPCN bit and write no
 * register [WTL3164 pp. 64, 81, 114]; the greater condition with a NaN
 * operand records wtl3164-compare.
 */
static void
test_status_codes(test_context_t *context)
{
	static const struct {
		uint32_t	b;
		uint32_t	code;
	} compares[] = {
		{ TWO, W64_CODE_EQUAL }, { ONE, W64_CODE_GREATER },
		{ THREE, W64_CODE_LESS }, { QUIET_NAN, W64_CODE_UNORDERED },
	};
	wtl3164_node_t fpu;
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	/* 2^127 x 2^127 overflows, which SR2 enables. */
	if (!write_register(context, &rig, 4, 0x40) ||
	    !load_reg(context, &rig, 1, SINGLE(BIG)) ||
	    !issue(context, &rig, w64_static(W64_F_FMUL, false, false, true,
	    true), w64_dynamic(1, 0, 3, 1, W64_X_NONE)) ||
	    !idle(context, &rig, 1) ||
	    !sop(context, &rig, CAPTURE_NEXT) ||
	    !sop(context, &rig, CAPTURE_NEXT) ||
	    !sop(context, &rig, CAPTURE_NEXT))
		goto out;
	/* Captures 0, 1 and 2 ran in w + 2, w + 3 and w + 4. */
	TEST_CHECK(context, captured(context, &rig, 0, 0, 0) == 0 &&
	    captured(context, &rig, 0, 0, 1) == 1 &&
	    captured(context, &rig, 0, 0, 2) == 0, "FPEX in w + 2 to w + 4: "
	    "%u %u %u", captured(context, &rig, 0, 0, 0),
	    captured(context, &rig, 0, 0, 1), captured(context, &rig, 0, 0, 2));
	TEST_CHECK(context, captured_code(context, &rig, 0, 1) ==
	    W64_CODE_OVF && captured_code(context, &rig, 0, 2) == W64_CODE_OVF,
	    "the overflow's code in w + 3 and w + 4: %u %u",
	    captured_code(context, &rig, 0, 1),
	    captured_code(context, &rig, 0, 2));
	/* An overflow raises OVF and INX, enabled or not [p. 161]. */
	TEST_CHECK(context, w64_of(context, &rig, 0).sr[3] ==
	    (W64_EXC_OVF | W64_EXC_INX), "SR3 0x%02x after an overflow",
	    w64_of(context, &rig, 0).sr[3]);
	TEST_CHECK(context, (node_of(context, &rig, 1).status &
	    SPRINT_STATUS_FLOAT_EXCEPTION) != 0, "a captured FPEX left "
	    "status 0x%05x", node_of(context, &rig, 1).status);
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3164_STATUS_LINES), "the captures did not record "
	    "wtl3164-status-lines");

	for (size_t i = 0; i < CM2_NITEMS(compares); i++) {
		if (!write_register(context, &rig, 6, 0) ||
		    !load_reg(context, &rig, 1, SINGLE(TWO)) ||
		    !load_reg(context, &rig, 2, SINGLE(compares[i].b)) ||
		    !issue(context, &rig, w64_static(W64_F_FCMP, true, false,
		    true, true), w64_dynamic(1, 0, 9, 2, W64_X_NONE)) ||
		    !idle(context, &rig, 2) || !sop(context, &rig, CAPTURE_NEXT))
			break;
		fpu = w64_of(context, &rig, 1);
		TEST_CHECK(context, captured_code(context, &rig, 1, 0) ==
		    compares[i].code && fpu.reg[9] == 0 &&
		    ((fpu.sr[11] & SR11_FPCN) != 0) ==
		    (compares[i].code == W64_CODE_GREATER), "2.0 against "
		    "0x%08x: code %u, R9 0x%016llx, SR11 0x%02x", compares[i].b,
		    captured_code(context, &rig, 1, 0),
		    (unsigned long long)fpu.reg[9], fpu.sr[11]);
	}
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3164_COMPARE), "compares did not record "
	    "wtl3164-compare");
	check_no_stop(context, &rig);
out:
	sprint_rig_close(&rig);
}

/*
 * FLOAT-EXCEPTION and SPRINT's outputs [VAS87 p. 10; design-sprint-fpu.md
 * 6.7, 6.11]: a capture of FPEX under SIGNAL-FLOAT-EXCEPTION sets
 * FLOAT-EXCEPTION, which raises the error output under ERROR-EN and
 * ERR-ON-FE and the global output, late, under GLOBAL-EN; without
 * SIGNAL-FLOAT-EXCEPTION the capture sets nothing. Each node follows its
 * own configuration. A capture SOP that loads the bypass from memory too
 * keeps both, and with sprint-narrow-marks the capture keeps the part
 * error mark while some node arms FE. FPEX comes from 2^127 x 2^127,
 * which cold boot's SR2 enables, issued at w; the capture runs in w + 3.
 */
#define CONFIG_FE_ERROR	(SPRINT_CONFIG_ERROR_ENABLE |			\
			    SPRINT_CONFIG_ERR_ON_FE | SPRINT_CONFIG_SIGNAL_FE)
#define CONFIG_FE_GLOBAL (SPRINT_CONFIG_GLOBAL_ENABLE |		\
			    SPRINT_CONFIG_SIGNAL_FE)
#define CONFIG_ALL_BUT_SIGNAL ((CONFIG_FE_ERROR | CONFIG_FE_GLOBAL) &	\
			    ~SPRINT_CONFIG_SIGNAL_FE)

/* Each node's configuration, from its word at memory row 30. */
static bool
configure_nodes(test_context_t *context, sprint_rig_t *rig,
    const uint32_t config[NODES])
{
	cm2_error_t error;

	for (uint32_t n = 0; n < NODES; n++) {
		if (!TEST_REQUIRE(context, sprint_rig_store(rig, n, 30,
		    config[n], 0, 0), "store node %u", n))
			return (false);
	}
	return (TEST_REQUIRE_STATUS(context, sprint_rig_word(rig,
	    SPRINT_RIG_RUG, sprint_rig_rug(false, 1, true), 30, 0, &error),
	    CM2_OK, &error) && TEST_REQUIRE_STATUS(context,
	    sprint_rig_word(rig, SPRINT_RIG_RUG, sprint_rig_rug(false, 4,
	    false), 0, 0, &error), CM2_OK, &error));
}

/* The overflow whose FPEX is on line 0 in w + 3, up to w + 2. */
static bool
overflow_to_w2(test_context_t *context, sprint_rig_t *rig)
{
	return (load_reg(context, rig, 1, SINGLE(BIG)) &&
	    issue(context, rig, w64_static(W64_F_FMUL, false, false, true,
	    true), w64_dynamic(1, 0, 3, 1, W64_X_NONE)) &&
	    idle(context, rig, 2));
}

static void
test_float_exception_outputs(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 config[NODES];
		bool		 load;		/* the capture loads the bypass */
		bool		 fe[NODES];	/* FLOAT-EXCEPTION after */
		bool		 error, global;
	} cases[] = {
		{ "ERROR-EN, ERR-ON-FE, SIGNAL-FE",
		    { CONFIG_FE_ERROR, CONFIG_FE_ERROR }, false,
		    { true, true }, true, false },
		{ "GLOBAL-EN, SIGNAL-FE",
		    { CONFIG_FE_GLOBAL, CONFIG_FE_GLOBAL }, false,
		    { true, true }, false, true },
		{ "every enable but SIGNAL-FE",
		    { CONFIG_ALL_BUT_SIGNAL, CONFIG_ALL_BUT_SIGNAL }, false,
		    { false, false }, false, false },
		{ "node 0 signals and errs, node 1 nothing",
		    { CONFIG_FE_ERROR, 0 }, false, { true, false }, true,
		    false },
		{ "beside an MB load",
		    { CONFIG_FE_ERROR, CONFIG_FE_ERROR }, true,
		    { true, true }, true, false },
	};
	bool narrow = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SPRINT_NARROW_MARKS);

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		uint16_t capture_sop = cases[i].load ?
		    SPRINT_RIG_SOP_FIELDS(.sb_write = 1,
		    .mb_device = SPRINT_RIG_BYPASS) : CAPTURE_STATUS;
		cm2_array_issued_t issued;
		cm2_bundle_t capture;
		cm2_error_t error;
		uint16_t error_out, early, late;
		sprint_rig_t rig;

		if (!open_rig(context, &rig))
			return;
		if (!configure_nodes(context, &rig, cases[i].config) ||
		    !TEST_REQUIRE(context, sprint_rig_store(&rig, 0, 9, 0x99,
		    0, 0) && sprint_rig_store(&rig, 1, 9, 0x99, 0, 0),
		    "store") || !overflow_to_w2(context, &rig))
			goto next;
		capture = sprint_rig_bundle(&rig, SPRINT_RIG_SOP, capture_sop,
		    9, 0);
		if (!TEST_REQUIRE_STATUS(context, sprint_rig_run_marked(&rig,
		    &capture, &issued, &error), CM2_OK, &error))
			goto next;
		/* Some node arms FE in every case with ERROR-EN set. */
		TEST_CHECK(context, issued.may_raise_error == (!narrow ||
		    cases[i].error), "%s: the capture is %smarked",
		    cases[i].what, issued.may_raise_error ? "" : "not ");
		if (!idle(context, &rig, 1))
			goto next;
		early = sprint_rig_sample(&rig, CM2_ARRAY_OUTPUT_GLOBAL, 0);
		if (!idle(context, &rig, 1))
			goto next;
		error_out = sprint_rig_sample(&rig, CM2_ARRAY_OUTPUT_ERROR, 0);
		late = sprint_rig_sample(&rig, CM2_ARRAY_OUTPUT_GLOBAL, 0);
		for (uint32_t n = 0; n < NODES; n++) {
			sprint_node_t node = node_of(context, &rig, n);

			TEST_CHECK(context, ((node.status &
			    SPRINT_STATUS_FLOAT_EXCEPTION) != 0) ==
			    cases[i].fe[n] && (!cases[i].load ||
			    node.bypass == 0x99), "%s: node %u status 0x%05x, "
			    "bypass 0x%08x", cases[i].what, n, node.status,
			    node.bypass);
		}
		TEST_CHECK(context, (error_out != 0) == cases[i].error &&
		    early == 0 && (late != 0) == cases[i].global, "%s: error "
		    "0x%x, global 0x%x at M - 2 and 0x%x at M - 3",
		    cases[i].what, error_out, early, late);
		check_no_stop(context, &rig);
next:
		sprint_rig_close(&rig);
	}
}

/*
 * NEG names no precision: it inverts bit 63 of the whole register
 * [WTL3164 pp. 136, 155], and as a logical function it raises nothing
 * and drives no status code, so the lines keep the code before it
 * (wtl3164-logical). The register's halves pass whatever they hold: a
 * single NaN or infinity in the high half and a double alike.
 */
static void
test_fneg_whole_register(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint64_t	 operand, result;
	} cases[] = {
		{ "a single infinity", SINGLE(UINT32_C(0x7f800000)),
		    SINGLE(UINT32_C(0xff800000)) },
		{ "a single NaN", SINGLE(QUIET_NAN),
		    SINGLE(UINT32_C(0xffc00000)) },
		{ "the double -1.0", UINT64_C(0xbff0000000000000),
		    UINT64_C(0x3ff0000000000000) },
	};
	uint32_t neg = w64_static(W64_F_MONADIC, false, false, true, true);
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		wtl3164_node_t fpu;
		uint8_t lines;

		if (!open_rig(context, &rig))
			return;
		if (!load_reg(context, &rig, 1, cases[i].operand))
			goto next;
		lines = w64_of(context, &rig, 0).lines;
		sprint_rig_renew(&rig);
		if (issue(context, &rig, neg, w64_dynamic(1, 0, 3, W64_G_MUL3,
		    W64_X_NONE)) && idle(context, &rig, 2)) {
			fpu = w64_of(context, &rig, 0);
			TEST_CHECK(context, fpu.reg[3] == cases[i].result &&
			    fpu.lines == lines && fpu.sr[3] == 0, "NEG of %s: "
			    "0x%016llx lines 0x%02x SR3 0x%02x", cases[i].what,
			    (unsigned long long)fpu.reg[3], fpu.lines,
			    fpu.sr[3]);
			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_LOGICAL) &&
			    !sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_EXCEPTIONS), "NEG of %s: "
			    "logical %d, exceptions %d", cases[i].what,
			    (int)sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_LOGICAL),
			    (int)sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_EXCEPTIONS));
		}
		check_no_stop(context, &rig);
next:
		sprint_rig_close(&rig);
	}
}

/*
 * Reserved words [WTL3164 pp. 152-155]: a code word that matches no
 * encoding of the listing does its transfer alone and records
 * wtl3164-undefined-op, never a stop. TMC's 0x1FF static under group 0,
 * group 5 with AAIN 1 and ABIN 0, the unlisted group 11, the unlisted
 * FUNC 6, FMUL with AAIN 1 and the dyadic MOV with MAIN 1; each word's
 * XCNT loads R4 from the bus, and nothing lands in CDADDR's R5.
 */
static void
test_undefined_codes(test_context_t *context)
{
	static const struct {
		uint32_t	static_field, baddr;
	} reserved[] = {
		{ 0x1ff, W64_G_NOP },
		{ W64_STATIC(W64_F_MONADIC, false, true, false, false),
		    W64_G_MUL1 },
		{ W64_STATIC(W64_F_MONADIC, false, true, false, false),
		    W64_G_RESERVED_11 },
		{ W64_STATIC(6, false, false, true, true), 2 },
		{ W64_STATIC(W64_F_FMUL, false, true, true, true), 2 },
		{ W64_STATIC(W64_F_ILOG, true, true, true, false), 2 },
	};
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(reserved); i++) {
		uint32_t static_field = reserved[i].static_field;
		wtl3164_node_t fpu;

		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, SINGLE(BIG | 0x80000000u)) &&
		    load_reg(context, &rig, 2, SINGLE(TWO)) &&
		    load_bypass(context, &rig, SEVEN) &&
		    fstatic(context, &rig, static_field) &&
		    fdynamic_read(context, &rig, w64_dynamic(1, 4, 5,
		    reserved[i].baddr, W64_X_REG_HIGH)) &&
		    idle(context, &rig, 3)) {
			fpu = w64_of(context, &rig, 0);
			TEST_CHECK(context, fpu.reg[4] == SINGLE(SEVEN) &&
			    fpu.reg[5] == 0, "static 0x%03x group %u: R4 "
			    "0x%016llx, R5 0x%016llx", static_field,
			    reserved[i].baddr, (unsigned long long)fpu.reg[4],
			    (unsigned long long)fpu.reg[5]);
			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_UNDEFINED_OP), "static "
			    "0x%03x group %u did not record "
			    "wtl3164-undefined-op", static_field,
			    reserved[i].baddr);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/* --- The data sheet's readings ---------------------------------------- */

#define DOUBLE_ONE	UINT64_C(0x3ff0000000000000)
#define DOUBLE_THREE	UINT64_C(0x4008000000000000)
#define DOUBLE_SIX	UINT64_C(0x4018000000000000)
#define DOUBLE_NINE	UINT64_C(0x4022000000000000)

/* The status register byte a STATUS-STORE of SRn issued now drives. */
static bool
status_store(test_context_t *context, sprint_rig_t *rig, uint32_t n,
    uint8_t *byte)
{
	if (!load_bypass(context, rig, 0xdeadbeef) ||
	    !issue(context, rig, w64_status_static(n), w64_dynamic(0, 0, 0,
	    W64_G_STATUS_STORE, W64_X_NONE)) || !idle(context, rig, 1) ||
	    !sop(context, rig, FB_WRITE_BYPASS))
		return (false);
	*byte = (uint8_t)(node_of(context, rig, 0).bypass >> 24);
	return (true);
}

/*
 * One instruction on R1 and R2 into R3, its result read `latency` words
 * after its dynamic: the case of a table, and what R3 holds then. Each
 * case expects the inference given, or none with CM2_INFERENCE_COUNT.
 */
typedef struct r3_case {
	const char	*what;
	uint32_t	 static_field, baddr, latency;
	uint64_t	 r1, r2, expected;
} r3_case_t;

static void
run_r3_cases(test_context_t *context, const r3_case_t *cases, size_t count,
    cm2_inference_t inference)
{
	sprint_rig_t rig;

	for (size_t i = 0; i < count; i++) {
		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, cases[i].r1) &&
		    load_reg(context, &rig, 2, cases[i].r2) &&
		    load_bypass(context, &rig, ONE) &&
		    xfer(context, &rig, W64_X_X_HIGH, 0) &&
		    issue(context, &rig, cases[i].static_field, w64_dynamic(1,
		    0, 3, cases[i].baddr, W64_X_NONE)) &&
		    idle(context, &rig, cases[i].latency)) {
			uint64_t r3 = w64_of(context, &rig, 0).reg[3];

			TEST_CHECK(context, r3 == cases[i].expected, "%s: R3 "
			    "0x%016llx, expected 0x%016llx", cases[i].what,
			    (unsigned long long)r3,
			    (unsigned long long)cases[i].expected);
			TEST_CHECK(context, inference == CM2_INFERENCE_COUNT ||
			    sprint_rig_recorded(&rig, inference), "%s: no %s "
			    "record", cases[i].what, inference ==
			    CM2_INFERENCE_COUNT ? "" :
			    cm2_inference_info(inference)->name);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * The MONADIC multiplier groups 4 to 7 take the MAIN operand, AAIN being
 * fixed at 0, and the ALU groups 8 to 15 the AAIN operand, MAIN being
 * fixed at 0 [WTL3164 pp. 131, 137, 154-155]; the divide unit reads its
 * operand through the multiplier's selects [p. 58]. TMC's square roots
 * set AAIN 0 and MAIN 1 [ARC61 tape 2, cm-optional
 * paris/hardware/fp/wtl3164/f6101/sqrts.lisp; research survey 57,
 * finding 21]. A row's fixed selects must match, so FIX with MAIN set and
 * FSQRT with AAIN set are reserved: each writes nothing
 * (wtl3164-undefined-op). R1 = 9.0 or 7.0 and X = 1.0, so a select that
 * took X would give sqrt(1.0) or 1.0.
 */
static void
test_monadic_operands(test_context_t *context)
{
	static const r3_case_t taken[] = {
		{ "FSQRT of R1 (MAIN 1)", W64_STATIC(W64_F_MONADIC, true, false,
		    true, false), W64_G_MUL0, 16, SINGLE(0x41100000), 0,
		    SINGLE(THREE) },
		{ "DFSQRT of R1 (MAIN 1)", W64_STATIC(W64_F_MONADIC, false,
		    false, true, false), W64_G_MUL0, 30, DOUBLE_NINE, 0,
		    DOUBLE_THREE },
		{ "FPASS of R1 (MAIN 1)", W64_STATIC(W64_F_MONADIC, true, false,
		    true, false), W64_G_MUL2, 2, SINGLE(SEVEN), 0,
		    SINGLE(SEVEN) },
		{ "FIX of R1 (AAIN 1)", W64_STATIC(W64_F_MONADIC, true, true,
		    false, true), W64_G_ALU0, 2, SINGLE(SEVEN), 0, INTEGER(7) },
	};
	static const r3_case_t reserved[] = {
		{ "FIX with MAIN 1", W64_STATIC(W64_F_MONADIC, true, true, true,
		    true), W64_G_ALU0, 2, SINGLE(SEVEN), 0, 0 },
		{ "FSQRT with AAIN 1", W64_STATIC(W64_F_MONADIC, true, true,
		    true, false), W64_G_MUL0, 16, SINGLE(0x41100000), 0, 0 },
	};

	run_r3_cases(context, taken, CM2_NITEMS(taken), CM2_INFERENCE_COUNT);
	run_r3_cases(context, reserved, CM2_NITEMS(reserved),
	    CM2_INFERENCE_WTL3164_UNDEFINED_OP);
}

/*
 * The functions the listing gives that run in the multiplier or the ALU
 * [WTL3164 pp. 123-139, 153-155]: integer add, its reverse subtract and
 * carry forms and the integer MONADIC functions, which set the carry
 * [pp. 81-82] and raise IOVF on signed 32-bit overflow
 * (wtl3164-integer-results); the integer product's two words, FMULIL
 * raising IOVF when the product leaves 32 bits; the 64-bit logical
 * functions, minimum and maximum, which drive no code (wtl3164-logical);
 * the one-bit shifts [p. 130]; and the wrap and unwrap conversions, whose
 * values Weitek's predecessor tabulates [WTL1164 pp. 41-42]
 * (wtl3164-wrap). x is the MAIN operand and y the MBIN one [p. 153].
 */
static void
test_integer_logical_wrap(test_context_t *context)
{
	static const r3_case_t integers[] = {
		{ "FADDI 0x7fffffff + 1", W64_STATIC(W64_F_FADDI, false, false,
		    true, true), 2, 2, INTEGER(0x7fffffff), INTEGER(1),
		    INTEGER(0x80000000u) },
		{ "FSUBIR -3 + 10", W64_STATIC(W64_F_FADDI, true, false, true,
		    true), 2, 2, INTEGER(3), INTEGER(10), INTEGER(7) },
		{ "FMULIL 65536 x 65536", W64_STATIC(W64_F_FMULIL, false, false,
		    true, true), 2, 2, INTEGER(65536), INTEGER(65536),
		    INTEGER(0) },
		{ "FMULIM 65536 x 65536", W64_STATIC(W64_F_FMULIM, false, false,
		    true, true), 2, 2, INTEGER(65536), INTEGER(65536),
		    INTEGER(1) },
		{ "FABSI -5", W64_STATIC(W64_F_MONADIC, false, false, true,
		    false), W64_G_MUL1, 2, INTEGER(-5), 0, INTEGER(5) },
		{ "FNEGI 5", W64_STATIC(W64_F_MONADIC, false, false, true,
		    true), W64_G_MUL1, 2, INTEGER(5), 0, INTEGER(-5) },
	};
	static const r3_case_t logicals[] = {
		{ "AND", W64_STATIC(W64_F_ILOG, false, false, true, true), 2, 2,
		    UINT64_C(0xff00ff00ff00ff00), UINT64_C(0x0ff00ff00ff00ff0),
		    UINT64_C(0x0f000f000f000f00) },
		{ "XOR", W64_STATIC(W64_F_ILOG, false, true, true, true), 2, 2,
		    UINT64_C(0xff00ff00ff00ff00), UINT64_C(0x0ff00ff00ff00ff0),
		    UINT64_C(0xf0f0f0f0f0f0f0f0) },
		{ "MIN 1.0, -2.0", W64_STATIC(W64_F_MINMAX, false, false, true,
		    true), 2, 2, SINGLE(ONE), SINGLE(0xc0000000),
		    SINGLE(0xc0000000) },
		{ "MAX 1.0, -2.0", W64_STATIC(W64_F_MINMAX, true, false, true,
		    true), 2, 2, SINGLE(ONE), SINGLE(0xc0000000), SINGLE(ONE) },
		{ "SLL 1", W64_STATIC(W64_F_MONADIC, false, true, false, false),
		    W64_G_ALU3, 2, 1, 0, 2 },
		{ "SAR of bit 63", W64_STATIC(W64_F_MONADIC, true, true, false,
		    true), W64_G_ALU3, 2, UINT64_C(0x8000000000000000), 0,
		    UINT64_C(0xc000000000000000) },
	};
	static const r3_case_t wraps[] = {
		{ "FDW 0x00000001", W64_STATIC(W64_F_MONADIC, true, true, false,
		    false), W64_G_ALU5, 2, SINGLE(1), 0, SINGLE(0x75000000) },
		{ "FDW 0x007fffff", W64_STATIC(W64_F_MONADIC, true, true, false,
		    false), W64_G_ALU5, 2, SINGLE(0x007fffff), 0,
		    SINGLE(0x007ffffe) },
		{ "FUDE 0x7fffffff", W64_STATIC(W64_F_MONADIC, true, true,
		    false, false), W64_G_ALU4, 2, SINGLE(0x7fffffff), 0,
		    SINGLE(0x00400000) },
		{ "FUDE 0x007fffff", W64_STATIC(W64_F_MONADIC, true, true,
		    false, false), W64_G_ALU4, 2, SINGLE(0x007fffff), 0,
		    SINGLE(0x00800000) },
	};
	uint32_t faddi = w64_static(W64_F_FADDI, false, false, true, true);
	uint32_t faddc = w64_static(W64_F_FADDI, false, true, true, true);
	sprint_rig_t rig;

	run_r3_cases(context, integers, CM2_NITEMS(integers),
	    CM2_INFERENCE_WTL3164_INTEGER_RESULTS);
	run_r3_cases(context, logicals, CM2_NITEMS(logicals),
	    CM2_INFERENCE_WTL3164_LOGICAL);
	run_r3_cases(context, wraps, CM2_NITEMS(wraps),
	    CM2_INFERENCE_WTL3164_WRAP);

	/*
	 * A 64-bit add [pp. 81-82]: FADDI of the low words, 0xffffffff + 1,
	 * gives 0 with code 0 and carry 1; the carry form issued two words
	 * later adds it into the high words, 0 + 0 + carry.
	 */
	if (!open_rig(context, &rig))
		return;
	if (load_reg(context, &rig, 1, INTEGER(0xffffffffu)) &&
	    load_reg(context, &rig, 2, INTEGER(1)) &&
	    load_reg(context, &rig, 4, INTEGER(0)) &&
	    issue(context, &rig, faddi, w64_dynamic(1, 0, 3, 2, W64_X_NONE)) &&
	    issue(context, &rig, faddc, w64_dynamic(4, 0, 5, 4, W64_X_NONE)) &&
	    idle(context, &rig, 2)) {
		wtl3164_node_t fpu = w64_of(context, &rig, 0);

		TEST_CHECK(context, fpu.reg[3] == 0 &&
		    fpu.reg[5] == INTEGER(1) && (fpu.sr[11] & 0x10) == 0 &&
		    (fpu.lines & 0x0f) == 4,
		    "the 64-bit add: low 0x%016llx, high 0x%016llx, SR11 "
		    "0x%02x, lines 0x%02x", (unsigned long long)fpu.reg[3],
		    (unsigned long long)fpu.reg[5], fpu.sr[11], fpu.lines);
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/* Load code register byte n from bus bits 31:24 [WTL3164 p. 150]. */
static bool
code_load(test_context_t *context, sprint_rig_t *rig, uint32_t n,
    uint8_t byte)
{
	return (load_bypass(context, rig, (uint32_t)byte << 24) &&
	    fstatic(context, rig, w64_static(W64_F_MONADIC, true,
	    (n & 2) != 0, (n & 1) != 0, (n & 4) != 0)) &&
	    fdynamic_read(context, rig, w64_dynamic(0, 0, 0, W64_G_CODE_REG,
	    W64_X_NONE)));
}

/* The byte a store of code register byte n drives in bits 31:24. */
static bool
code_store(test_context_t *context, sprint_rig_t *rig, uint32_t n,
    uint8_t *byte)
{
	if (!load_bypass(context, rig, 0xdeadbeef) ||
	    !issue(context, rig, w64_static(W64_F_MONADIC, false,
	    (n & 2) != 0, (n & 1) != 0, (n & 4) != 0), w64_dynamic(0, 0, 0,
	    W64_G_CODE_REG, W64_X_NONE)) || !idle(context, rig, 1) ||
	    !sop(context, rig, FB_WRITE_BYPASS))
		return (false);
	*byte = (uint8_t)(node_of(context, rig, 0).bypass >> 24);
	return (true);
}

/*
 * The code register and group 0 [WTL3164 pp. 87, 93-94, 102, 140,
 * 150, 154]: RESET zeroes SR0 to SR11; code register loads of an FMUL's
 * six bytes followed by EXCR issue the multiply (p. 102, example 8);
 * code register stores after an FMUL drive its bytes by the byte map
 * (p. 94). FMUL R1 x R2 into R3 has FUNC 3 (C37, C38), MAIN and MBIN
 * (C34, C33), AADD 1 (C28), BADD 2 (C24) and CADD = DADD = 3 (C18,
 * C19; C13, C14), so its bytes CR0 to CR5 are 0x60, 0x84, 0x11, 0x10,
 * 0x02 and 0x03. With CR3 loaded 0x12, which adds C1, one of the
 * WTL3364's port bits, the word EXCR issues matches no row [pp. 6, 105]:
 * it writes nothing and records wtl3164-code-register.
 */
static void
test_code_register(test_context_t *context)
{
	static const uint8_t fmul_bytes[6] = {
		0x60, 0x84, 0x11, 0x10, 0x02, 0x03
	};
	uint32_t fmul = w64_static(W64_F_FMUL, false, false, true, true);
	sprint_rig_t rig;

	/* RESET. */
	if (!open_rig(context, &rig))
		return;
	if (w64_status_load(context, &rig, 3, 0x5a) &&
	    issue(context, &rig, w64_static(W64_F_MONADIC, false, false,
	    false, true), w64_dynamic(0, 0, 0, W64_G_NOP, W64_X_NONE))) {
		wtl3164_node_t fpu = w64_of(context, &rig, 1);
		uint32_t nonzero = 0;

		for (uint32_t i = 0; i < 12; i++)
			nonzero |= fpu.sr[i];
		TEST_CHECK(context, nonzero == 0, "RESET left SR0 0x%02x SR1 "
		    "0x%02x SR2 0x%02x SR3 0x%02x", fpu.sr[0], fpu.sr[1],
		    fpu.sr[2], fpu.sr[3]);
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);

	/* Code register loads of an FMUL, then EXCR; then with C1 set. */
	for (uint32_t ports = 0; ports < 2; ports++) {
		bool ok;

		if (!open_rig(context, &rig))
			return;
		ok = load_reg(context, &rig, 1, SINGLE(TWO)) &&
		    load_reg(context, &rig, 2, SINGLE(THREE));
		for (uint32_t n = 0; n < 6 && ok; n++) {
			uint8_t byte = n == 3 && ports != 0 ?
			    (uint8_t)(fmul_bytes[n] | 0x02) : fmul_bytes[n];

			ok = code_load(context, &rig, n, byte);
		}
		sprint_rig_renew(&rig);
		if (ok && issue(context, &rig, w64_static(W64_F_MONADIC, true,
		    false, false, false), w64_dynamic(0, 0, 0, W64_G_NOP,
		    W64_X_NONE)) && idle(context, &rig, 2)) {
			uint64_t r3 = w64_of(context, &rig, 0).reg[3];
			uint64_t expected = ports != 0 ? 0 : SINGLE(SIX);
			bool recorded = sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3164_CODE_REGISTER);

			TEST_CHECK(context, r3 == expected &&
			    recorded == (ports != 0), "EXCR of the loaded "
			    "FMUL, C1 %u: R3 0x%016llx, code-register %d",
			    ports, (unsigned long long)r3, recorded);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}

	/* An FMUL, then a store of each code register byte. */
	if (!open_rig(context, &rig))
		return;
	if (load_reg(context, &rig, 1, SINGLE(TWO)) &&
	    load_reg(context, &rig, 2, SINGLE(THREE)) &&
	    issue(context, &rig, fmul, w64_dynamic(1, 0, 3, 2, W64_X_NONE))) {
		for (uint32_t n = 0; n < 6; n++) {
			uint32_t driven;

			if (!load_bypass(context, &rig, 0xdeadbeef) ||
			    !issue(context, &rig, w64_static(W64_F_MONADIC,
			    false, (n & 2) != 0, (n & 1) != 0, (n & 4) != 0),
			    w64_dynamic(0, 0, 0, W64_G_CODE_REG, W64_X_NONE)) ||
			    !idle(context, &rig, 1) ||
			    !sop(context, &rig, FB_WRITE_BYPASS))
				break;
			driven = node_of(context, &rig, 1).bypass;
			TEST_CHECK(context, driven ==
			    (uint32_t)fmul_bytes[n] << 24, "a store of CR%u "
			    "drove 0x%08x, expected 0x%08x", n, driven,
			    (uint32_t)fmul_bytes[n] << 24);
		}
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * Compares [WTL3164 pp. 64, 81, 83, 113-114, 152]: a compare takes the
 * MAIN and MBIN operands, and AAIN and ABIN choose the condition FPCN
 * and SR11 bit 5 take, equal (0, 0), greater (0, 1), less (1, 0) and
 * unordered (1, 1), which a STATUS-STORE of SR11 issued two words later
 * reads. Its code is 0, 4, 5 or 15. TMC's constant compares compare X
 * with Y [ARC61 tape 2, cm-optional
 * paris/hardware/fp/wtl3164/f6101/compares.lisp]. R1 = 2.0 against
 * R2 = 1.0, greater; X and Y hold 0.
 */
static void
test_compare_operands(test_context_t *context)
{
	static const struct {
		const char	*what;
		bool		 aain, abin;
		uint8_t		 sr11;
	} conditions[] = {
		{ "equal", false, false, 0x00 },
		{ "greater", false, true, 0x20 },
		{ "less", true, false, 0x00 },
		{ "unordered", true, true, 0x00 },
	};
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(conditions); i++) {
		uint8_t sr11;

		if (!open_rig(context, &rig))
			return;
		if (w64_status_load(context, &rig, 11, 0) &&
		    load_reg(context, &rig, 1, SINGLE(TWO)) &&
		    load_reg(context, &rig, 2, SINGLE(ONE)) &&
		    issue(context, &rig, w64_static(W64_F_FCMP,
		    conditions[i].abin, conditions[i].aain, true, true),
		    w64_dynamic(1, 0, 9, 2, W64_X_NONE)) &&
		    status_store(context, &rig, 11, &sr11)) {
			TEST_CHECK(context, sr11 == conditions[i].sr11 &&
			    (w64_of(context, &rig, 0).lines & 0x0f) ==
			    W64_CODE_GREATER && w64_of(context, &rig,
			    0).reg[9] == 0, "2.0 %s 1.0: SR11 0x%02x, code %u",
			    conditions[i].what, sr11,
			    w64_of(context, &rig, 0).lines & 0x0f);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}

	/* The constant form: X = 1.0 against Y = 2.0, selects 0: less. */
	if (!open_rig(context, &rig))
		return;
	if (load_reg(context, &rig, 1, SINGLE(TWO)) &&
	    load_reg(context, &rig, 2, SINGLE(TWO)) &&
	    load_bypass(context, &rig, ONE) &&
	    xfer(context, &rig, W64_X_X_HIGH, 0) &&
	    load_bypass(context, &rig, TWO) &&
	    xfer(context, &rig, W64_X_Y_HIGH, 0) &&
	    issue(context, &rig, w64_static(W64_F_FCMP, false, false, false,
	    false), w64_dynamic(1, 0, 9, 2, W64_X_NONE)) &&
	    idle(context, &rig, 2))
		TEST_CHECK(context, (w64_of(context, &rig, 0).lines & 0x0f) ==
		    W64_CODE_LESS, "X 1.0 against Y 2.0: code %u",
		    w64_of(context, &rig, 0).lines & 0x0f);
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * Chained multiply-adds [WTL3164 pp. 61-63, 119-121, 153]: the add takes
 * the latch as it stands at issue, the product a chained multiply into it
 * two or more words earlier left, and both the product, into the latch
 * and R[DADD], and the sum, into R[CADD], land at w + 2; with CDADDR
 * shared the register keeps the sum [p. 45]. MAIN 0 takes X and 1 Y;
 * MBIN 1 multiplies by R[BADD] and 0 passes the operand
 * (wtl3164-chained); (AAIN, ABIN) (0, 0) uses T0, (1, 0) T1 and (0, 1)
 * no latch, adding R[BADD]. FFDMUL multiplies two singles into a double
 * before a double add. X = 2.0, Y = 5.0, R1 = 1.0, R2 = 3.0.
 */
static void
test_chained_latch(test_context_t *context)
{
	static const struct {
		const char	*what;
		bool		 aain, abin, main_sel, mbin;
		uint64_t	 latch;		/* the latch after w + 2 */
		uint32_t	 xyt;		/* which: 2 T0, 3 T1 */
		uint64_t	 r4;		/* the first sum */
		uint64_t	 r5;		/* the second sum */
	} forms[] = {
		{ "X x R2 into T0", false, false, false, true, SINGLE(SIX), 2,
		    SINGLE(ONE), SINGLE(SEVEN) },
		{ "Y x R2 into T1", true, false, true, true,
		    SINGLE(0x41700000), 3, SINGLE(ONE), SINGLE(0x41800000) },
		{ "X passed into T0", false, false, false, false, SINGLE(TWO),
		    2, SINGLE(ONE), SINGLE(THREE) },
		{ "no latch, R1 + R2", false, true, false, true, 0, 2,
		    SINGLE(0x40800000), SINGLE(0x40800000) },
	};
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(forms); i++) {
		uint32_t chained = w64_static(W64_F_CHAIN_ADD, forms[i].abin,
		    forms[i].aain, forms[i].main_sel, forms[i].mbin);

		if (!open_rig(context, &rig))
			return;
		if (load_reg(context, &rig, 1, SINGLE(ONE)) &&
		    load_reg(context, &rig, 2, SINGLE(THREE)) &&
		    load_bypass(context, &rig, TWO) &&
		    xfer(context, &rig, W64_X_X_HIGH, 0) &&
		    load_bypass(context, &rig, UINT32_C(0x40a00000)) &&
		    xfer(context, &rig, W64_X_Y_HIGH, 0) &&
		    fstatic(context, &rig, chained) &&
		    fdynamic(context, &rig, w64_dynamic(1, 0, 4, 2,
		    W64_X_NONE)) && idle(context, &rig, 1) &&
		    fdynamic(context, &rig, w64_dynamic(1, 0, 5, 2,
		    W64_X_NONE))) {
			wtl3164_node_t fpu = w64_of(context, &rig, 0);

			TEST_CHECK(context, fpu.xyt[forms[i].xyt] ==
			    forms[i].latch && fpu.reg[4] == forms[i].r4,
			    "%s: after w + 2 the latch 0x%016llx, R4 "
			    "0x%016llx", forms[i].what,
			    (unsigned long long)fpu.xyt[forms[i].xyt],
			    (unsigned long long)fpu.reg[4]);
			if (idle(context, &rig, 2))
				TEST_CHECK(context, w64_of(context, &rig,
				    0).reg[5] == forms[i].r5, "%s: the second "
				    "sum 0x%016llx, expected 0x%016llx",
				    forms[i].what, (unsigned long long)w64_of(
				    context, &rig, 0).reg[5],
				    (unsigned long long)forms[i].r5);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}

	/* FFDMUL: X 2.0 x R2 3.0 into T0 as a double; R1 (double 1.0) + T0. */
	if (!open_rig(context, &rig))
		return;
	if (load_reg(context, &rig, 1, DOUBLE_ONE) &&
	    load_reg(context, &rig, 2, SINGLE(THREE)) &&
	    load_bypass(context, &rig, TWO) &&
	    xfer(context, &rig, W64_X_X_HIGH, 0) &&
	    issue(context, &rig, w64_static(W64_F_FFDMUL_CHAIN, false, false,
	    false, true), w64_dynamic(1, 0, 4, 2, W64_X_NONE)) &&
	    idle(context, &rig, 2)) {
		wtl3164_node_t fpu = w64_of(context, &rig, 0);

		TEST_CHECK(context, fpu.xyt[2] == DOUBLE_SIX &&
		    fpu.reg[4] == DOUBLE_ONE, "FFDMUL: T0 0x%016llx, R4 "
		    "0x%016llx", (unsigned long long)fpu.xyt[2],
		    (unsigned long long)fpu.reg[4]);
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * FPEX [WTL3164 pp. 71-72, 74-75, 81]: an enabled source exception
 * raises FPEX at the end of its issue word, two words before a result
 * exception would, and sets FPEX TAKEN, SR11 bit 7. Cold boot enables
 * DVZ, so 1.0 / +0 issued at w puts FPEX on line 0 for the capture in
 * w + 1 and not in w + 2, and the capture after its result, in w + 11,
 * takes code 13 with FPEX clear, as TMC's divide pipes expect [ARC61 tape
 * 2, cm-optional cmis/uc/f6101/mi-w64-pipes.lisp]. A status load that
 * sets FPEX TAKEN raises FPEX [p. 81].
 */
static void
test_source_fpex(test_context_t *context)
{
	uint32_t fdiv = w64_static(W64_F_FDIV, false, false, true, true);
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (load_reg(context, &rig, 1, SINGLE(ONE)) &&
	    load_reg(context, &rig, 2, 0) &&
	    issue(context, &rig, fdiv, w64_dynamic(1, 0, 3, 2, W64_X_NONE)) &&
	    sop(context, &rig, CAPTURE_NEXT) &&
	    sop(context, &rig, CAPTURE_NEXT) && idle(context, &rig, 8) &&
	    sop(context, &rig, CAPTURE_NEXT)) {
		wtl3164_node_t fpu = w64_of(context, &rig, 0);

		TEST_CHECK(context, captured(context, &rig, 0, 0, 0) == 1 &&
		    captured(context, &rig, 0, 0, 1) == 0 &&
		    captured(context, &rig, 0, 0, 2) == 0, "FPEX in w + 1, "
		    "w + 2 and w + 11: %u %u %u", captured(context, &rig, 0, 0,
		    0), captured(context, &rig, 0, 0, 1), captured(context,
		    &rig, 0, 0, 2));
		TEST_CHECK(context, captured_code(context, &rig, 0, 2) ==
		    W64_CODE_DVZ && (fpu.sr[3] & W64_EXC_DVZ) != 0 &&
		    (fpu.sr[11] & 0x80) != 0, "the divide by zero: code %u, "
		    "SR3 0x%02x, SR11 0x%02x", captured_code(context, &rig, 0,
		    2), fpu.sr[3], fpu.sr[11]);
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);

	if (!open_rig(context, &rig))
		return;
	if (w64_status_load(context, &rig, 11, 0x80) &&
	    sop(context, &rig, CAPTURE_NEXT) &&
	    sop(context, &rig, CAPTURE_NEXT))
		TEST_CHECK(context, captured(context, &rig, 0, 0, 0) == 1 &&
		    captured(context, &rig, 0, 0, 1) == 0, "FPEX after a load "
		    "of FPEX TAKEN: %u %u", captured(context, &rig, 0, 0, 0),
		    captured(context, &rig, 0, 0, 1));
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * SR2 bits 2 and 4 are UNF CONTROL and DNRM CONTROL, not enables
 * [WTL3164 pp. 67, 71, 73]. With DNRM CONTROL 0, cold boot's setting, a
 * denormal operand reads as zero and raises nothing: 1.0 times the
 * smallest denormal gives +0 with code 0 and leaves SR3, and a compare of
 * it with +0 is equal [p. 114]. With DNRM CONTROL 1 the denormal raises
 * DNRM, code 12, and FPEX at the end of the issue word
 * (wtl3164-dnrm-fpex). FMUL of 0x1F400000 by 0x1F000000, 1.5 x 2^-130,
 * gives in IEEE mode with UNF CONTROL 0 the unrounded 0x7EC00000, code 10
 * (wtl3164-unrounded), with UNF CONTROL 1 the denormal 0x000C0000, code
 * 4 (wtl3164-unf-control), and in FAST mode +0, code 0; UNF raises FPEX
 * in IEEE mode alone [p. 73].
 */
static void
test_denormal_and_underflow_controls(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint8_t		 sr0, sr2;
		uint32_t	 a, b;
		uint32_t	 result;
		uint8_t		 code, sr3;
		bool		 fpex_w1, fpex_w3;	/* at w + 1, w + 3 */
	} cases[] = {
		{ "1.0 x 2^-149, DNRM CONTROL 0", 0x01, 0x28, ONE, 1, 0,
		    W64_CODE_POS_ZERO, 0, false, false },
		{ "-2^-149 x 1.0, DNRM CONTROL 1", 0x01, 0x10, 0x80000001u, ONE,
		    0x80000000u, W64_CODE_DNRM, W64_EXC_DNRM, true, false },
		{ "1.5 x 2^-130, IEEE, UNF CONTROL 0", 0x00, 0x00, 0x1f400000,
		    0x1f000000, 0x7ec00000, W64_CODE_UNNORM_EXACT, W64_EXC_UNF,
		    false, true },
		{ "1.5 x 2^-130, IEEE, UNF CONTROL 1", 0x00, 0x04, 0x1f400000,
		    0x1f000000, 0x000c0000, W64_CODE_EXACT_POS, W64_EXC_UNF,
		    false, true },
		{ "1.5 x 2^-130, FAST, UNF CONTROL 1", 0x01, 0x04, 0x1f400000,
		    0x1f000000, 0, W64_CODE_POS_ZERO,
		    W64_EXC_UNF | W64_EXC_INX, false, false },
	};
	uint32_t fmul = w64_static(W64_F_FMUL, false, false, true, true);
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		if (!open_rig(context, &rig))
			return;
		if (w64_status_load(context, &rig, 0, cases[i].sr0) &&
		    w64_status_load(context, &rig, 2, cases[i].sr2) &&
		    load_reg(context, &rig, 1, SINGLE(cases[i].a)) &&
		    load_reg(context, &rig, 2, SINGLE(cases[i].b)) &&
		    issue(context, &rig, fmul, w64_dynamic(1, 0, 3, 2,
		    W64_X_NONE)) && sop(context, &rig, CAPTURE_NEXT) &&
		    idle(context, &rig, 1) &&
		    sop(context, &rig, CAPTURE_NEXT)) {
			wtl3164_node_t fpu = w64_of(context, &rig, 0);

			TEST_CHECK(context,
			    fpu.reg[3] == SINGLE(cases[i].result) &&
			    captured_code(context, &rig, 0, 1) ==
			    cases[i].code && fpu.sr[3] == cases[i].sr3, "%s: "
			    "0x%016llx, code %u, SR3 0x%02x", cases[i].what,
			    (unsigned long long)fpu.reg[3],
			    captured_code(context, &rig, 0, 1), fpu.sr[3]);
			TEST_CHECK(context, captured(context, &rig, 0, 0, 0) ==
			    (cases[i].fpex_w1 ? 1u : 0u) && captured(context,
			    &rig, 0, 0, 1) == (cases[i].fpex_w3 ? 1u : 0u),
			    "%s: FPEX in w + 1 %u, in w + 3 %u", cases[i].what,
			    captured(context, &rig, 0, 0, 0),
			    captured(context, &rig, 0, 0, 1));
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}

	/* A compare of the smallest denormal with +0, DNRM CONTROL 0. */
	if (!open_rig(context, &rig))
		return;
	if (load_reg(context, &rig, 1, SINGLE(1)) &&
	    load_reg(context, &rig, 2, 0) &&
	    issue(context, &rig, w64_static(W64_F_FCMP, false, false, true,
	    true), w64_dynamic(1, 0, 9, 2, W64_X_NONE)) &&
	    idle(context, &rig, 2))
		TEST_CHECK(context, (w64_of(context, &rig, 0).lines & 0x0f) ==
		    W64_CODE_EQUAL && w64_of(context, &rig, 0).sr[3] == 0,
		    "2^-149 against +0: code %u, SR3 0x%02x",
		    w64_of(context, &rig, 0).lines & 0x0f,
		    w64_of(context, &rig, 0).sr[3]);
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * The double mod-pi reduction loads Y's low half with BADDR 0 under
 * DFLOAT's static 0x1FC, which makes the word group 0 with AAIN and ABIN
 * set [WTL3164 p. 154; research survey 62.3; mod-pi-imps.lisp, the
 * reduction's constant load]. No row matches it, so it makes its
 * transfer and nothing else (wtl3164-undefined-op): Y takes the bus word
 * and the code register's word, the last load of R3's low half, does not
 * issue as EXCR would make it [p. 87], so R3 keeps 7.0.
 */
static void
test_mod_pi_word(test_context_t *context)
{
	static const uint32_t word = UINT32_C(0x12345678);
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (load_reg(context, &rig, 3, SINGLE(SEVEN)) &&
	    load_bypass(context, &rig, word)) {
		sprint_rig_renew(&rig);
		if (fstatic(context, &rig, W64_STATIC(W64_F_MONADIC, true, true,
		    false, false)) && fdynamic_read(context, &rig,
		    w64_dynamic(0, 0, 0, W64_G_NOP, W64_X_Y_LOW)) &&
		    idle(context, &rig, 2)) {
			wtl3164_node_t fpu = w64_of(context, &rig, 0);

			TEST_CHECK(context, (uint32_t)fpu.xyt[1] == word &&
			    fpu.reg[3] == SINGLE(SEVEN) && sprint_rig_recorded(
			    &rig, CM2_INFERENCE_WTL3164_UNDEFINED_OP),
			    "the mod-pi word: Y 0x%016llx, R3 0x%016llx, "
			    "undefined-op %d", (unsigned long long)fpu.xyt[1],
			    (unsigned long long)fpu.reg[3], sprint_rig_recorded(
			    &rig, CM2_INFERENCE_WTL3164_UNDEFINED_OP));
		}
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/* --- The listing's table and the code word ----------------------------- */

/* The code word's fields [WTL3164 pp. 7, 105-106], stated once more. */
#define WORD_FUNC	(UINT64_C(31) << 37)
#define WORD_BADD	(UINT64_C(31) << 23)
#define WORD_PORTS	UINT64_C(0xf)

/*
 * The decoder's table [WTL3164 pp. 152-155]: each row fixes FUNC and
 * C3..C0, and for FUNC 31 the group in BADD; its value lies within its
 * mask; no two rows match one code word, so the decoder's first match is
 * the only one; and each row's value decodes to that row.
 */
static void
test_listing_table(test_context_t *context)
{
	for (size_t i = 0; i < w64_function_count; i++) {
		const w64_function_t *row = &w64_functions[i];
		uint64_t required = WORD_FUNC | WORD_PORTS;

		if ((row->value & WORD_FUNC) >> 37 == W64_F_MONADIC)
			required |= WORD_BADD;
		TEST_CHECK(context, (row->mask & required) == required &&
		    (row->value & ~row->mask) == 0 &&
		    (row->value & WORD_PORTS) == 0 && row->mnemonic != NULL,
		    "row %zu (%s): mask 0x%011llx value 0x%011llx", i,
		    row->mnemonic != NULL ? row->mnemonic : "?",
		    (unsigned long long)row->mask,
		    (unsigned long long)row->value);
		TEST_CHECK(context, w64_decode(row->value) == row, "row %zu "
		    "(%s): its value decodes to another row", i,
		    row->mnemonic);
		for (size_t j = i + 1; j < w64_function_count; j++) {
			const w64_function_t *other = &w64_functions[j];

			TEST_CHECK(context, ((row->value ^ other->value) &
			    row->mask & other->mask) != 0, "rows %zu (%s) and "
			    "%zu (%s) match one code word", i, row->mnemonic,
			    j, other->mnemonic);
		}
	}
	/* A word no row matches: FUNC 6 is not in the listing. */
	TEST_CHECK(context, w64_decode(UINT64_C(6) << 37) == NULL,
	    "FUNC 6 decoded");
}

/*
 * The listing [WTL3164 pp. 152-155] written out apart from the model's
 * table, as an oracle for it: FUNC, for FUNC 31 the MONADIC group, the
 * selects in the static field's order ABIN, AAIN, MAIN, MBIN, each '0',
 * '1' or '-' for free, and the name the model gives the function.
 */
typedef struct listed {
	uint32_t	func;
	uint32_t	group;
	const char	*selects;
	const char	*name;
} listed_t;

static const listed_t listing[] = {
	{ 0, 0, "----", "fmul-fadd" },
	{ 1, 0, "----", "fmul-fsubr" },
	{ 2, 0, "----", "fmul-fsub" },
	{ 3, 0, "00--", "fmul" },
	{ 4, 0, "--00", "fadd" },
	{ 4, 0, "--01", "fsubr" },
	{ 4, 0, "--10", "fsub" },
	{ 5, 0, "----", "fcmp" },
	{ 7, 0, "00--", "fdiv" },
	{ 8, 0, "----", "dfmul-dfadd" },
	{ 9, 0, "----", "dfmul-dfsubr" },
	{ 10, 0, "----", "dfmul-dfsub" },
	{ 11, 0, "00--", "dfmul" },
	{ 12, 0, "--00", "dfadd" },
	{ 12, 0, "--01", "dfsubr" },
	{ 12, 0, "--10", "dfsub" },
	{ 13, 0, "----", "dfcmp" },
	{ 15, 0, "00--", "dfdiv" },
	{ 16, 0, "00--", "fmul-fadd-chained" },
	{ 16, 0, "01--", "fmul-fadd-chained" },
	{ 16, 0, "10--", "fmul-fadd-chained" },
	{ 17, 0, "00--", "fmul-fsubr-chained" },
	{ 17, 0, "01--", "fmul-fsubr-chained" },
	{ 17, 0, "10--", "fmul-fsubr-chained" },
	{ 18, 0, "00--", "fmul-fsub-chained" },
	{ 18, 0, "01--", "fmul-fsub-chained" },
	{ 18, 0, "10--", "fmul-fsub-chained" },
	{ 19, 0, "00-1", "ffdmul-dfadd-chained" },
	{ 19, 0, "01-1", "ffdmul-dfadd-chained" },
	{ 19, 0, "10-1", "ffdmul-dfadd-chained" },
	{ 20, 0, "00--", "dfmul-dfadd-chained" },
	{ 20, 0, "01--", "dfmul-dfadd-chained" },
	{ 20, 0, "10--", "dfmul-dfadd-chained" },
	{ 21, 0, "00--", "dfmul-dfsubr-chained" },
	{ 21, 0, "01--", "dfmul-dfsubr-chained" },
	{ 21, 0, "10--", "dfmul-dfsubr-chained" },
	{ 22, 0, "00--", "dfmul-dfsub-chained" },
	{ 22, 0, "01--", "dfmul-dfsub-chained" },
	{ 22, 0, "10--", "dfmul-dfsub-chained" },
	{ 23, 0, "00-1", "fddmul-dfadd-chained" },
	{ 23, 0, "01-1", "fddmul-dfadd-chained" },
	{ 23, 0, "10-1", "fddmul-dfadd-chained" },
	{ 24, 0, "00--", "faddi" },
	{ 24, 0, "10--", "fsubir" },
	{ 24, 0, "01--", "faddic" },
	{ 24, 0, "11--", "fsubirc" },
	{ 25, 0, "00--", "and" },
	{ 25, 0, "10--", "or" },
	{ 25, 0, "01--", "xor" },
	{ 25, 0, "110-", "mov" },
	{ 26, 0, "00--", "fmulil" },
	{ 27, 0, "00--", "fmulim" },
	{ 29, 0, "00--", "min" },
	{ 29, 0, "10--", "max" },
	{ 31, 0, "0000", "nop" },
	{ 31, 0, "0001", "reset" },
	{ 31, 0, "1000", "excr" },
	{ 31, 1, "0--0", "store-cr" },
	{ 31, 1, "00-1", "store-cr" },
	{ 31, 1, "1--0", "load-cr" },
	{ 31, 1, "10-1", "load-cr" },
	{ 31, 2, "0---", "status-store" },
	{ 31, 2, "1--0", "status-store" },
	{ 31, 3, "0---", "status-load" },
	{ 31, 3, "1--0", "status-load" },
	{ 31, 4, "00-0", "dfsqrt" },
	{ 31, 4, "10-0", "fsqrt" },
	{ 31, 5, "00-0", "fabsi" },
	{ 31, 5, "00-1", "fnegi" },
	{ 31, 5, "10-0", "faddic-monadic" },
	{ 31, 5, "10-1", "fnegib" },
	{ 31, 6, "00-0", "dfpass" },
	{ 31, 6, "00-1", "dfabs" },
	{ 31, 6, "10-0", "fpass" },
	{ 31, 6, "10-1", "fabs" },
	{ 31, 7, "0000", "clr" },
	{ 31, 7, "00-1", "neg" },
	{ 31, 7, "10-0", "not" },
	{ 31, 7, "10-1", "mov-monadic" },
	{ 31, 8, "0-00", "dfixr" },
	{ 31, 8, "0-01", "dfix" },
	{ 31, 8, "1-00", "fixr" },
	{ 31, 8, "1-01", "fix" },
	{ 31, 9, "1-00", "dfloat" },
	{ 31, 9, "1-01", "float" },
	{ 31, 10, "0-00", "dfcnvt" },
	{ 31, 10, "1-00", "fdcnvt" },
	{ 31, 12, "0-00", "sll" },
	{ 31, 12, "0-01", "scl" },
	{ 31, 12, "1-00", "slr" },
	{ 31, 12, "1-01", "sar" },
	{ 31, 14, "0-00", "dfude" },
	{ 31, 14, "0-01", "dfudi" },
	{ 31, 14, "1-00", "fude" },
	{ 31, 14, "1-01", "fudi" },
	{ 31, 15, "0-00", "dfdw" },
	{ 31, 15, "1-00", "fdw" },
};

/* Whether a pattern admits a static field's selects, ABIN in bit 3. */
static bool
selects_admitted(const char *pattern, uint32_t selects)
{
	for (uint32_t i = 0; i < 4; i++) {
		uint32_t bit = selects >> (3 - i) & 1;

		if (pattern[i] != '-' && (uint32_t)(pattern[i] - '0') != bit)
			return (false);
	}
	return (true);
}

/* The oracle's name for FUNC, MONADIC group and selects, or NULL. */
static const char *
listed_name(uint32_t func, uint32_t group, uint32_t selects)
{
	for (size_t i = 0; i < CM2_NITEMS(listing); i++) {
		if (listing[i].func == func && (func != W64_F_MONADIC ||
		    listing[i].group == group) &&
		    selects_admitted(listing[i].selects, selects))
			return (listing[i].name);
	}
	return (NULL);
}

/* A way of forming a code word beside its FUNC, BADD and selects. */
typedef struct word_variant {
	uint32_t	efaddr;
	uint32_t	xcnt;
	uint64_t	ports;		/* C3..C0 */
} word_variant_t;

/*
 * The oracle's name for a word, or NULL for a reserved one: C3..C0
 * nonzero make any word reserved [pp. 6, 105], and EFADD or XCNT nonzero
 * a status or code register transfer [pp. 93, 148, 150].
 */
static const char *
oracle_name(uint32_t func, uint32_t badd, uint32_t selects,
    const word_variant_t *variant)
{
	bool transfer = func == W64_F_MONADIC && badd >= W64_G_CODE_REG &&
	    badd <= W64_G_STATUS_LOAD;

	if (variant->ports != 0 || (transfer && (variant->efaddr != 0 ||
	    variant->xcnt != 0)))
		return (NULL);
	return (listed_name(func, badd, selects));
}

/* Whether a decoded row is the function the oracle names, or both none. */
static bool
same_function(const w64_function_t *row, const char *name)
{
	if (row == NULL || name == NULL)
		return (row == NULL && name == NULL);
	return (strcmp(row->mnemonic, name) == 0);
}

/*
 * Every static field, so every FUNC and select pattern, with every BADD
 * decodes as the oracle says: to its listed function, or as reserved
 * where nothing is listed [WTL3164 p. 102]. Each word is formed plain,
 * with EFADD or XCNT set, which only a transfer minds, and with a port
 * bit set.
 */
static void
test_listing_oracle(test_context_t *context)
{
	static const word_variant_t variants[] = {
		{ 0, 0, 0 },
		{ 9, 0, 0 },
		{ 0, W64_X_Y_LOW, 0 },
		{ 0, 0, 0x2 },
	};
	uint32_t wrong = 0;

	for (uint32_t stat = 0; stat < 512; stat++) {
		uint32_t func = stat >> 4, selects = stat & 15;

		for (uint32_t badd = 0; badd < 32; badd++) {
			for (size_t i = 0; i < CM2_NITEMS(variants); i++) {
				const word_variant_t *v = &variants[i];
				uint64_t word = w64_code_word(stat,
				    w64_dynamic(5, v->efaddr, 6, badd,
				    v->xcnt)) | v->ports;
				const w64_function_t *row = w64_decode(word);
				const char *name = oracle_name(func, badd,
				    selects, v);

				if (same_function(row, name) || wrong++ >= 8)
					continue;
				TEST_CHECK(context, false, "FUNC %u BADD %u "
				    "selects 0x%x variant %zu: %s, expected %s",
				    func, badd, selects, i, row != NULL ?
				    row->mnemonic : "reserved", name != NULL ?
				    name : "reserved");
			}
		}
	}
	TEST_CHECK(context, wrong == 0, "%u words decoded against the oracle",
	    wrong);
}

/*
 * The mark fpu_may_stop() owes a word decoding to a row: the load's
 * kind for a status or code register load, and none required otherwise.
 */
static bool
owed_mark(const w64_function_t *row, fpu_may_stop_t *mark)
{
	if (row != NULL && row->kind == W64_KIND_STATUS_LOAD) {
		*mark = FPU_MAY_STOP_STATUS_LOAD;
		return (true);
	}
	if (row != NULL && row->kind == W64_KIND_CODE_LOAD) {
		*mark = FPU_MAY_STOP_CODE_LOAD;
		return (true);
	}
	return (false);
}

/*
 * A status or code register load's row, split by the latch each code
 * word bit comes from: the static latch drives C41..C33 and the dynamic
 * latch C32..C4, disjoint bits whose OR is the code word, so a word is
 * the row exactly when each latch's part matches the row's bits in it.
 * `statics` counts the statics whose part matches, and `example` is one
 * of them.
 */
typedef struct load_row {
	const w64_function_t	*row;
	fpu_may_stop_t		 owed;
	uint64_t		 dynamic_mask;
	uint64_t		 dynamic_value;
	uint32_t		 statics;
	uint32_t		 example;
} load_row_t;

#define LOAD_ROWS_MAX	8

/*
 * The listing's load rows, each with the statics that reach it; false
 * when the code word is not the disjoint OR of the latches' parts, which
 * the split rests on.
 */
static bool
split_load_rows(test_context_t *context, load_row_t *rows, uint32_t *count)
{
	uint64_t static_bits = w64_code_word(0x1ff, 0);
	uint64_t dynamic_bits = w64_code_word(0, 0xffffff);

	if (!TEST_REQUIRE(context, (static_bits & dynamic_bits) == 0 &&
	    w64_code_word(0x1ff, 0xffffff) == (static_bits | dynamic_bits),
	    "the latches' code word bits overlap"))
		return (false);
	*count = 0;
	for (size_t i = 0; i < w64_function_count; i++) {
		const w64_function_t *row = &w64_functions[i];
		fpu_may_stop_t owed;
		load_row_t *load;

		if (!owed_mark(row, &owed))
			continue;
		if (!TEST_REQUIRE(context, *count < LOAD_ROWS_MAX, "more than "
		    "%d load rows", LOAD_ROWS_MAX))
			return (false);
		load = &rows[*count];
		load->row = row;
		load->owed = owed;
		load->dynamic_mask = row->mask & dynamic_bits;
		load->dynamic_value = row->value & dynamic_bits;
		load->statics = 0;
		/* A row that fixes C3..C0, which no latch drives, needs 0. */
		if ((row->value & ~(static_bits | dynamic_bits)) != 0)
			continue;
		for (uint32_t stat = 0; stat < 512; stat++) {
			uint64_t part = w64_code_word(stat, 0);

			if ((part & row->mask & static_bits) !=
			    (row->value & static_bits))
				continue;
			if (load->statics++ == 0)
				load->example = stat;
		}
		(*count)++;
	}
	return (true);
}

/*
 * Decode cannot see the static latch, so fpu_may_stop() marks each
 * dynamic word that can decode to a status or code register load, with
 * that load's kind: every one of the 2^24 dynamic words, under every
 * static, that decodes to such a load is marked. Each load row splits
 * into the statics that reach it and the dynamic words that match its
 * dynamic part; a word matching a reachable row is decoded under one of
 * its statics, which must give that row, and must carry the row's mark.
 * The answer does not depend on the fast-path set, so the default set
 * alone walks the words.
 */
static void
test_may_stop(test_context_t *context)
{
	load_row_t rows[LOAD_ROWS_MAX];
	uint64_t loads = 0, missed = 0, misdecoded = 0;
	uint32_t count;

	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()))
		return;
	if (!split_load_rows(context, rows, &count))
		return;
	for (uint32_t dynamic = 0; dynamic < (UINT32_C(1) << 24); dynamic++) {
		uint64_t part = w64_code_word(0, dynamic);
		fpu_fields_t fp = { .dynamic = true, .instr = dynamic };

		for (uint32_t i = 0; i < count; i++) {
			const load_row_t *load = &rows[i];

			if (load->statics == 0 || (part & load->dynamic_mask) !=
			    load->dynamic_value)
				continue;
			loads += load->statics;
			if (w64_decode(w64_code_word(load->example, dynamic)) !=
			    load->row)
				misdecoded++;
			if (w64_may_stop(&fp) != load->owed)
				missed += load->statics;
		}
	}
	TEST_CHECK(context, count > 0 && loads > 0 && missed == 0 &&
	    misdecoded == 0, "%llu of %llu loads unmarked, %llu decoded to "
	    "another row, over %u load rows", (unsigned long long)missed,
	    (unsigned long long)loads, (unsigned long long)misdecoded, count);
}

/*
 * The boards drive each code word bit from one latch bit [WTL3164 pp. 6,
 * 105; NS32580 pp. 20-21]: the static field's FUNC 8:4 to C41..C37, ABIN
 * 3 to C35, AAIN 2 to C36, MAIN 1 to C34 and MBIN 0 to C33; the dynamic
 * field's AADDR 23:19 to C32..C28, EFADDR 18:14 to C12..C8, CDADDR 13:9
 * to both C22..C18 and C17..C13, BADDR 8:4 to C27..C23 and XCNT 3:0 to
 * C7..C4. Each latch bit alone gives its code word bits alone.
 */
static void
test_code_word(test_context_t *context)
{
	static const uint32_t static_to_word[9] = {
		33, 34, 36, 35, 37, 38, 39, 40, 41,
	};

	for (uint32_t bit = 0; bit < 9; bit++) {
		uint64_t word = w64_code_word(UINT32_C(1) << bit, 0);
		uint64_t expected = UINT64_C(1) << static_to_word[bit];

		TEST_CHECK(context, word == expected, "static bit %u: "
		    "0x%011llx, expected 0x%011llx", bit,
		    (unsigned long long)word, (unsigned long long)expected);
	}
	for (uint32_t bit = 0; bit < 24; bit++) {
		uint64_t word = w64_code_word(0, UINT32_C(1) << bit);
		uint64_t expected;

		if (bit >= 19)
			expected = UINT64_C(1) << (bit - 19 + 28);
		else if (bit >= 14)
			expected = UINT64_C(1) << (bit - 14 + 8);
		else if (bit >= 9)
			expected = UINT64_C(1) << (bit - 9 + 18) |
			    UINT64_C(1) << (bit - 9 + 13);
		else if (bit >= 4)
			expected = UINT64_C(1) << (bit - 4 + 23);
		else
			expected = UINT64_C(1) << (bit + 4);
		TEST_CHECK(context, word == expected, "dynamic bit %u: "
		    "0x%011llx, expected 0x%011llx", bit,
		    (unsigned long long)word, (unsigned long long)expected);
	}
}

/*
 * The code register's byte map [WTL3164 p. 94] holds each of the 42
 * code word bits once: with byte n loaded all ones and the others zero,
 * a store of byte n gives the bits it maps, all eight for CR0 to CR4 and
 * two for CR5, and every other byte gives none, so no bit belongs to two
 * bytes, and 5 x 8 + 2 bits are 42 distinct ones.
 */
static void
test_code_register_map(test_context_t *context)
{
	sprint_rig_t rig;

	for (uint32_t n = 0; n < 6; n++) {
		bool ok;

		if (!open_rig(context, &rig))
			return;
		ok = true;
		for (uint32_t k = 0; k < 6 && ok; k++)
			ok = code_load(context, &rig, k, k == n ? 0xff : 0);
		for (uint32_t k = 0; k < 6 && ok; k++) {
			uint8_t expected = k != n ? 0 : n == 5 ? 0x03 : 0xff;
			uint8_t byte;

			ok = code_store(context, &rig, k, &byte);
			if (ok)
				TEST_CHECK(context, byte == expected, "CR%u "
				    "loaded with ones: a store of CR%u gave "
				    "0x%02x, expected 0x%02x", n, k, byte,
				    expected);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/* --- Random operations against the reference wrapper ------------------ */

#define RANDOM_NODES	64
#define RANDOM_OPS	84	/* each of the 42 instructions twice */
#define RESTORE_EVERY	8	/* operations between save-restore checks */

typedef struct rng {
	uint64_t	state;
} rng_t;

static uint64_t
next_u64(rng_t *rng)
{
	rng->state ^= rng->state << 13;
	rng->state ^= rng->state >> 7;
	rng->state ^= rng->state << 17;
	return (rng->state);
}

/*
 * A register value: a single in the high half or a double, mostly near
 * 1, with the edges of each format (zeros, denormals, the largest and
 * smallest exponents, infinities, NaNs) and raw 64-bit words mixed in.
 */
static uint64_t
random_value(rng_t *rng)
{
	static const uint32_t single_edges[] = { 0, 1, 2, 126, 127, 128, 253,
	    254, 255 };
	static const uint32_t double_edges[] = { 0, 1, 2, 1022, 1023, 1024,
	    2045, 2046, 2047 };
	uint64_t bits = next_u64(rng);
	uint64_t choice = next_u64(rng) % 8;
	uint64_t exponent;

	switch (choice) {
	case 0:
		return (bits);
	case 1:
	case 2:
		exponent = 120 + next_u64(rng) % 16;
		return (SINGLE((bits & 0x807fffff) | exponent << 23));
	case 3:
		exponent = single_edges[next_u64(rng) %
		    CM2_NITEMS(single_edges)];
		return (SINGLE((bits & 0x807fffff) | exponent << 23));
	case 4:
		exponent = 1015 + next_u64(rng) % 16;
		return ((bits & UINT64_C(0x800fffffffffffff)) | exponent << 52);
	case 5:
		exponent = double_edges[next_u64(rng) %
		    CM2_NITEMS(double_edges)];
		return ((bits & UINT64_C(0x800fffffffffffff)) | exponent << 52);
	default:
		/* A 32-bit integer in bits 52:21, for FLOAT. */
		return ((bits & UINT64_C(0xffffffff)) << 21);
	}
}

/*
 * One random instruction: its static, its BADDR (R2 for a dyadic one,
 * the group for a MONADIC one), its wrapper operation and its latency;
 * whether its stage drives a status code, and a compare's condition
 * [WTL3164 pp. 152-155]. Every select names a register: R[AADD] = R1 and
 * R[BADD] = R2, and the result goes to CDADDR = R3.
 */
typedef struct random_op {
	const char	*name;
	uint32_t	 static_field, baddr, latency;
	w64_operation_t	 operation;
	bool		 dbl, dyadic, swap, codes;
	w64_condition_t	 condition;
} random_op_t;

/* FUNC f with MAIN and MBIN naming registers, AAIN and ABIN chosen. */
#define MAIN_MBIN(n, f, abin, aain, o, d, l, c)				\
	{ (n), W64_STATIC((f), (abin), (aain), true, true), 2, (l),	\
	    (o), (d), true, false, (c), W64_COND_EQUAL }
/* An adder FUNC with AAIN and ABIN naming registers. */
#define ADDER(n, f, m, b, o, d, swap)					\
	{ (n), W64_STATIC((f), true, true, (m), (b)), 2, 2, (o), (d),	\
	    true, (swap), true, W64_COND_EQUAL }
#define COMPARE(n, f, abin, aain, d, cond)				\
	{ (n), W64_STATIC((f), (abin), (aain), true, true), 2, 2,	\
	    W64_CMP, (d), true, false, true, (cond) }
/* A MONADIC group's encoding; its operand select names R1. */
#define MONADIC(n, g, abin, aain, m, mb, o, d, l, c)			\
	{ (n), W64_STATIC(W64_F_MONADIC, (abin), (aain), (m), (mb)),	\
	    (g), (l), (o), (d), false, false, (c), W64_COND_EQUAL }

static const random_op_t random_ops[] = {
	MAIN_MBIN("fmul", W64_F_FMUL, false, false, W64_MUL, false, 2, true),
	MAIN_MBIN("dfmul", W64_F_DFMUL, false, false, W64_MUL, true, 2,
	    true),
	ADDER("fadd", W64_F_FADDSUB, false, false, W64_ADD, false, false),
	ADDER("fsub", W64_F_FADDSUB, true, false, W64_SUB, false, false),
	ADDER("fsubr", W64_F_FADDSUB, false, true, W64_SUB, false, true),
	ADDER("dfadd", W64_F_DFADDSUB, false, false, W64_ADD, true, false),
	ADDER("dfsub", W64_F_DFADDSUB, true, false, W64_SUB, true, false),
	COMPARE("fcmp eq", W64_F_FCMP, false, false, false, W64_COND_EQUAL),
	COMPARE("fcmp gt", W64_F_FCMP, true, false, false, W64_COND_GREATER),
	COMPARE("dfcmp lt", W64_F_DFCMP, false, true, true, W64_COND_LESS),
	COMPARE("dfcmp un", W64_F_DFCMP, true, true, true,
	    W64_COND_UNORDERED),
	MAIN_MBIN("fdiv", W64_F_FDIV, false, false, W64_DIV, false, 10, true),
	MAIN_MBIN("dfdiv", W64_F_DFDIV, false, false, W64_DIV, true, 17,
	    true),
	MAIN_MBIN("faddi", W64_F_FADDI, false, false, W64_ADDI, false, 2,
	    true),
	MAIN_MBIN("fsubir", W64_F_FADDI, true, false, W64_SUBRI, false, 2,
	    true),
	MAIN_MBIN("and", W64_F_ILOG, false, false, W64_AND, false, 2, false),
	MAIN_MBIN("or", W64_F_ILOG, true, false, W64_OR, false, 2, false),
	MAIN_MBIN("xor", W64_F_ILOG, false, true, W64_XOR, false, 2, false),
	MAIN_MBIN("fmulil", W64_F_FMULIL, false, false, W64_MULIL, false, 2,
	    true),
	MAIN_MBIN("fmulim", W64_F_FMULIM, false, false, W64_MULIM, false, 2,
	    true),
	MAIN_MBIN("min", W64_F_MINMAX, false, false, W64_MIN, false, 2,
	    false),
	MAIN_MBIN("max", W64_F_MINMAX, true, false, W64_MAX, false, 2, false),
	MONADIC("fsqrt", W64_G_MUL0, true, false, true, false, W64_SQRT, false,
	    16, true),
	MONADIC("dfsqrt", W64_G_MUL0, false, false, true, false, W64_SQRT,
	    true, 30, true),
	MONADIC("fabsi", W64_G_MUL1, false, false, true, false, W64_ABSI,
	    false, 2, true),
	MONADIC("fnegi", W64_G_MUL1, false, false, true, true, W64_NEGI,
	    false, 2, true),
	MONADIC("fpass", W64_G_MUL2, true, false, true, false, W64_PASS, false,
	    2, true),
	MONADIC("dfabs", W64_G_MUL2, false, false, true, true, W64_ABS, true,
	    2, true),
	MONADIC("fabs", W64_G_MUL2, true, false, true, true, W64_ABS, false,
	    2, true),
	/*
	 * The moves that name no precision, with the reference asked for a
	 * single: the wrapper must ignore the precision, as the model
	 * passes a double.
	 */
	MONADIC("neg", W64_G_MUL3, false, false, true, true, W64_NEG, false,
	    2, false),
	MONADIC("not", W64_G_MUL3, true, false, true, false, W64_NOT, false,
	    2, false),
	MONADIC("mov", W64_G_MUL3, true, false, true, true, W64_MOV, false,
	    2, false),
	MONADIC("fix", W64_G_ALU0, true, true, false, true, W64_FIX, false,
	    2, true),
	MONADIC("fixr", W64_G_ALU0, true, true, false, false, W64_FIXR, false,
	    2, true),
	MONADIC("dfix", W64_G_ALU0, false, true, false, true, W64_FIX, true,
	    2, true),
	MONADIC("float", W64_G_ALU1, true, true, false, true, W64_FLOAT, false,
	    2, true),
	MONADIC("dfloat", W64_G_ALU1, true, true, false, false, W64_FLOAT,
	    true, 2, true),
	MONADIC("fdcnvt", W64_G_ALU2, true, true, false, false, W64_CNVT,
	    false, 2, true),
	MONADIC("dfcnvt", W64_G_ALU2, false, true, false, false, W64_CNVT,
	    true, 2, true),
	MONADIC("sar", W64_G_ALU3, true, true, false, true, W64_SAR, false,
	    2, false),
	MONADIC("fude", W64_G_ALU4, true, true, false, false, W64_UNWRAP,
	    false, 2, true),
	MONADIC("dfdw", W64_G_ALU5, false, true, false, false, W64_WRAP, true,
	    2, true),
};

/* Load register r in every node from its own value, high then low. */
static bool
load_per_node(test_context_t *context, sprint_rig_t *rig, uint32_t r,
    const uint64_t *values)
{
	uint32_t words[RANDOM_NODES];

	for (uint32_t n = 0; n < RANDOM_NODES; n++)
		words[n] = (uint32_t)(values[n] >> 32);
	if (!bypass_per_node(context, rig, RANDOM_NODES, words) ||
	    !xfer(context, rig, W64_X_REG_HIGH, r))
		return (false);
	for (uint32_t n = 0; n < RANDOM_NODES; n++)
		words[n] = (uint32_t)values[n];
	return (bypass_per_node(context, rig, RANDOM_NODES, words) &&
	    xfer(context, rig, W64_X_REG_LOW, r));
}

/* The lane readings and the inferences that record them. */
static const struct {
	uint32_t	reading;
	cm2_inference_t	inference;
} lane_readings[] = {
	{ W64_READ_UNDERFLOW, CM2_INFERENCE_WTL3164_UNDERFLOW },
	{ W64_READ_EXCEPTIONS, CM2_INFERENCE_WTL3164_EXCEPTIONS },
	{ W64_READ_DENORMAL_OPERAND, CM2_INFERENCE_WTL3164_DENORMAL_OPERAND },
	{ W64_READ_TRAP_RESULTS, CM2_INFERENCE_WTL3164_TRAP_RESULTS },
	{ W64_READ_CONVERSIONS, CM2_INFERENCE_WTL3164_CONVERSIONS },
	{ W64_READ_COMPARE, CM2_INFERENCE_WTL3164_COMPARE },
	{ W64_READ_DNRM_FPEX, CM2_INFERENCE_WTL3164_DNRM_FPEX },
	{ W64_READ_STATUS_CLASSES, CM2_INFERENCE_WTL3164_STATUS_CLASSES },
	{ W64_READ_UNF_CONTROL, CM2_INFERENCE_WTL3164_UNF_CONTROL },
	{ W64_READ_UNROUNDED, CM2_INFERENCE_WTL3164_UNROUNDED },
	{ W64_READ_INX_ENABLE, CM2_INFERENCE_WTL3164_INX_ENABLE },
};

static void
test_random_operations(test_context_t *context)
{
	uint64_t a[RANDOM_NODES], b[RANDOM_NODES];
	uint32_t sr0[RANDOM_NODES], sr2[RANDOM_NODES];
	uint8_t prior_lines[RANDOM_NODES];
	rng_t rng = { UINT64_C(0x2545f4914f6cdd1d) };
	uint32_t mismatches = 0;
	cm2_error_t error;
	sprint_rig_t rig;

	if (!open_nodes(context, &rig, RANDOM_NODES))
		return;
	/* Each node's rounding mode, FAST mode and trap enables. */
	for (uint32_t n = 0; n < RANDOM_NODES; n++) {
		sr0[n] = (uint32_t)(next_u64(&rng) & 0x07) << 24;
		sr2[n] = (uint32_t)(next_u64(&rng) & 0xff) << 24;
	}
	if (!w64_status_load(context, &rig, 1, COLD_SR1) ||
	    !bypass_per_node(context, &rig, RANDOM_NODES, sr0) ||
	    !status_load_bus(context, &rig, 0) ||
	    !bypass_per_node(context, &rig, RANDOM_NODES, sr2) ||
	    !status_load_bus(context, &rig, 2))
		goto out;

	for (uint32_t i = 0; i < RANDOM_OPS; i++) {
		const random_op_t *op = &random_ops[i % CM2_NITEMS(random_ops)];
		uint32_t readings = 0;

		for (uint32_t n = 0; n < RANDOM_NODES; n++) {
			a[n] = random_value(&rng);
			b[n] = random_value(&rng);
		}
		/*
		 * SR3 cleared before each operation, so it holds that
		 * operation's exceptions alone; before the first it holds
		 * power-up's 0 unloaded, so the first operation's exceptions
		 * accumulate in an SR3 never written.
		 */
		if (!load_per_node(context, &rig, 1, a) ||
		    !load_per_node(context, &rig, 2, b) ||
		    (i > 0 && !w64_status_load(context, &rig, 3, 0)))
			break;
		/* An instruction without a status code leaves the lines. */
		for (uint32_t n = 0; n < RANDOM_NODES; n++)
			prior_lines[n] = w64_of(context, &rig, n).lines;
		/* The operation's records alone, from here on. */
		sprint_rig_renew(&rig);
		if (!issue(context, &rig, op->static_field, w64_dynamic(1, 0,
		    3, op->baddr, W64_X_NONE)) ||
		    !idle(context, &rig, op->latency))
			break;
		for (uint32_t n = 0; n < RANDOM_NODES; n++) {
			wtl3164_node_t fpu = w64_of(context, &rig, n);
			w64_request_t request;
			w64_outcome_t out;
			uint8_t lines;
			uint64_t value;

			bzero(&request, sizeof(request));
			request.op = op->operation;
			request.double_precision = op->dbl;
			request.a = op->swap ? b[n] : a[n];
			request.b = op->dyadic ? (op->swap ? a[n] : b[n]) : 0;
			request.sr0 = (uint8_t)(sr0[n] >> 24);
			request.sr2 = (uint8_t)(sr2[n] >> 24);
			request.condition = op->condition;
			w64_arith(&request, &out);
			readings |= w64_readings(&request, &out);
			lines = op->codes ? (uint8_t)(out.code |
			    (out.result_fpex ? 0x10 : 0)) : prior_lines[n];
			value = op->operation == W64_CMP ? 0 : out.value;
			if ((fpu.reg[3] != value || fpu.sr[3] != out.exceptions ||
			    fpu.lines != lines) && mismatches++ < 4)
				test_fail(context, __FILE__, __LINE__, "%s of "
				    "0x%016llx and 0x%016llx in node %u (SR0 "
				    "0x%02x SR2 0x%02x): 0x%016llx SR3 0x%02x "
				    "lines 0x%02x, the reference 0x%016llx "
				    "0x%02x 0x%02x", op->name,
				    (unsigned long long)a[n],
				    (unsigned long long)b[n], n, request.sr0,
				    request.sr2,
				    (unsigned long long)fpu.reg[3], fpu.sr[3],
				    fpu.lines, (unsigned long long)value,
				    out.exceptions, lines);
		}
		/* Each lane reading is recorded iff some lane rests on it. */
		for (size_t r = 0; r < CM2_NITEMS(lane_readings); r++) {
			bool expected = (readings &
			    lane_readings[r].reading) != 0;

			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    lane_readings[r].inference) == expected,
			    "%s: %s recorded %d, a lane rests on it %d",
			    op->name, cm2_inference_info(
			    lane_readings[r].inference)->name,
			    !expected, expected);
		}
		/* Every state the stream reaches saves and restores. */
		if (i % RESTORE_EVERY == 0 &&
		    !TEST_REQUIRE_STATUS(context, sprint_rig_restorable(&rig,
		    &error), CM2_OK, &error))
			break;
		/* A compare leaves R3; clear it for the next. */
		if (!load_reg(context, &rig, 3, 0))
			break;
	}
	TEST_CHECK(context, mismatches == 0, "%u lanes differed from the "
	    "reference", mismatches);
	check_no_stop(context, &rig);
out:
	sprint_rig_close(&rig);
}

/*
 * A result ORs its exceptions into SR3 whether or not SR3 was ever
 * loaded [WT3X64 p. 24], so a machine whose SR3 holds accumulated
 * exceptions on top of power-up's 0 must save and restore. Cold boot's
 * status loads leave SR3 alone; 1.0 + 2^-30 in single precision is
 * inexact and sets INX there.
 */
static void
test_accumulated_sr3_restorable(test_context_t *context)
{
	const random_op_t *fadd = &random_ops[2];
	sprint_control_t control;
	cm2_error_t error;
	sprint_rig_t rig;

	if (!open_nodes(context, &rig, NODES))
		return;
	if (!w64_status_load(context, &rig, 1, COLD_SR1) ||
	    !w64_status_load(context, &rig, 0, COLD_SR0) ||
	    !w64_status_load(context, &rig, 2, 0) ||
	    !load_reg(context, &rig, 1, (uint64_t)0x3f800000 << 32) ||
	    !load_reg(context, &rig, 2, (uint64_t)0x30800000 << 32) ||
	    !issue(context, &rig, fadd->static_field, w64_dynamic(1, 0, 3,
	    fadd->baddr, W64_X_NONE)) || !idle(context, &rig, fadd->latency))
		goto out;
	TEST_CHECK(context, (w64_of(context, &rig, 0).sr[3] &
	    W64_EXC_INX) != 0, "the inexact sum left SR3 0x%02x",
	    w64_of(context, &rig, 0).sr[3]);
	if (TEST_REQUIRE(context, sprint_rig_control(&rig, 0, &control),
	    "no control"))
		TEST_CHECK(context, (control.fpu.written[1] >>
		    (FPU_CLASS_W64_SR + 3 - 64) & 1) == 0, "SR3 counts as written");
	TEST_CHECK_STATUS(context, sprint_rig_restorable(&rig, &error),
	    CM2_OK, &error);
	check_no_stop(context, &rig);
out:
	sprint_rig_close(&rig);
}

/*
 * Decode (design-sprint-fpu.md 6.1, design-fpu.md 6.2): a NOP whose
 * word carries a dynamic FPU field acts as "fpu", is not settle-only and
 * consumes SPRINT's field; one whose BADDR is STATUS-LOAD's declares
 * part-unmodeled, which it raises only for a timing load.
 */
static void
test_decode(test_context_t *context)
{
	cm2_cycle_fields_t fields;
	array_cycle_t cycle;
	array_stop_t stop;
	sprint_rig_t rig;
	const array_part_cycle_t *slot;

	if (!open_nodes(context, &rig, NODES))
		return;
	bzero(&fields, sizeof(fields));
	fields.sprint_op = SPRINT_RIG_NOP;
	fields.fp_dynamic = true;
	fields.fp_instr = w64_dynamic(1, 2, 3, W64_G_NOP, W64_X_REG_LOW);
	bzero(&cycle, sizeof(cycle));
	bzero(&stop, sizeof(stop));
	array_decode(&rig.machine.params, &fields, &cycle, &stop);
	slot = &cycle.parts.slot[CM2_ARRAY_PART_SPRINT];
	TEST_CHECK(context, slot->acts && !slot->action.settle_only &&
	    slot->action.name != NULL && strcmp(slot->action.name, "fpu") ==
	    0 && (cycle.field_parts & (1U << CM2_ARRAY_PART_SPRINT)) != 0 &&
	    (slot->action.stops & (1U << ARRAY_STOP_PART_UNMODELED)) == 0,
	    "a NOP with FPU work: acts %d, settle-only %d, name %s, field "
	    "parts 0x%02x, stops 0x%x", (int)slot->acts,
	    (int)slot->action.settle_only, slot->action.name != NULL ?
	    slot->action.name : "none", cycle.field_parts,
	    slot->action.stops);

	fields.fp_instr = w64_dynamic(0, 0, 0, W64_G_STATUS_LOAD, W64_X_NONE);
	bzero(&cycle, sizeof(cycle));
	array_decode(&rig.machine.params, &fields, &cycle, &stop);
	slot = &cycle.parts.slot[CM2_ARRAY_PART_SPRINT];
	TEST_CHECK(context, slot->acts &&
	    (slot->action.stops & (1U << ARRAY_STOP_PART_UNMODELED)) != 0 &&
	    slot->action.name != NULL && strcmp(slot->action.name,
	    "fpu+wtl3164-status-load") == 0, "a status load's word: name %s, "
	    "stops 0x%x", slot->action.name != NULL ? slot->action.name :
	    "none", slot->action.stops);

	/* Every SPRINT operation beside such a word names its FPU work. */
	{
		const struct {
			uint32_t	 op, instr;
			const char	*name;
		} words[] = {
			{ SPRINT_RIG_SOP, FB_WRITE_BYPASS,
			    "sprint-sop+wtl3164-status-load" },
			{ SPRINT_RIG_LBL, 0x1234, "sprint-lbl+wtl3164-status-load" },
			{ SPRINT_RIG_LBH, 0x1234, "sprint-lbh+wtl3164-status-load" },
			{ SPRINT_RIG_RUG, sprint_rig_rug(true, 5, false),
			    "sprint-rug-read+wtl3164-status-load" },
			{ SPRINT_RIG_RUG, sprint_rig_rug(false, 5, false),
			    "sprint-rug-write+wtl3164-status-load" },
			{ SPRINT_RIG_RUG, sprint_rig_rug(false, 4, false),
			    "sprint-rug-write register 4+wtl3164-status-load" },
		};

		for (size_t i = 0; i < CM2_NITEMS(words); i++) {
			fields.sprint_op = (uint8_t)words[i].op;
			fields.instr = (uint16_t)words[i].instr;
			bzero(&cycle, sizeof(cycle));
			array_decode(&rig.machine.params, &fields, &cycle, &stop);
			slot = &cycle.parts.slot[CM2_ARRAY_PART_SPRINT];
			TEST_CHECK(context, slot->acts &&
			    slot->action.name != NULL &&
			    strcmp(slot->action.name, words[i].name) == 0 &&
			    (slot->action.stops &
			    (1U << ARRAY_STOP_PART_UNMODELED)) != 0,
			    "word %zu: name %s, expected %s", i,
			    slot->action.name != NULL ? slot->action.name :
			    "none", words[i].name);
		}
	}
	sprint_rig_close(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_xcnt),
	TEST_CASE(test_selects_and_timing),
	TEST_CASE(test_bypass),
	TEST_CASE(test_divide_unit),
	TEST_CASE(test_three_long_operations),
	TEST_CASE(test_divide_unload),
	TEST_CASE(test_divide_pipes),
	TEST_CASE(test_tangent_divides),
	TEST_CASE(test_stages_at_limits),
	TEST_CASE(test_concurrent),
	TEST_CASE(test_chained),
	TEST_CASE(test_same_clock_landing),
	TEST_CASE(test_status_registers),
	TEST_CASE(test_status_readings),
	TEST_CASE(test_precision_conversions),
	TEST_CASE(test_float_truncates),
	TEST_CASE(test_pass_flags),
	TEST_CASE(test_inx_enable),
	TEST_CASE(test_mode_change),
	TEST_CASE(test_dsr_in_progress),
	TEST_CASE(test_status_codes),
	TEST_CASE(test_float_exception_outputs),
	TEST_CASE(test_fneg_whole_register),
	TEST_CASE(test_undefined_codes),
	TEST_CASE(test_monadic_operands),
	TEST_CASE(test_integer_logical_wrap),
	TEST_CASE(test_code_register),
	TEST_CASE(test_compare_operands),
	TEST_CASE(test_chained_latch),
	TEST_CASE(test_source_fpex),
	TEST_CASE(test_denormal_and_underflow_controls),
	TEST_CASE(test_listing_table),
	TEST_CASE(test_listing_oracle),
	TEST_CASE(test_mod_pi_word),
	TEST_CASE(test_may_stop),
	TEST_CASE(test_code_word),
	TEST_CASE(test_code_register_map),
	TEST_CASE(test_random_operations),
	TEST_CASE(test_accumulated_sr3_restorable),
	TEST_CASE(test_decode),
};

int
main(void)
{
	return (test_main("fpu_wtl3164", cases, CM2_NITEMS(cases)));
}

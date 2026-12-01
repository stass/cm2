/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The WTL3132 model through SPRINT and the array (docs/design-fpu.md
 * 6.1, 6.5; design-sprint-fpu.md 6.6, 6.9), under each fast-path set:
 *
 * - the data path a 1991 routine uses: an fload of the word SPRINT's FB
 *   read drives, arithmetic whose result lands in its fourth cycle, and
 *   an fstore whose word SPRINT's FB write latches;
 * - the board's STALL rule (wtl3132-stall): the instruction formed in
 *   word w executes iff word w + 1 is dynamic;
 * - a register loaded in the deciding word read by the instruction that
 *   word forms; temporaries written in the fourth cycle and read in a
 *   later second cycle, or the old value in the cycle of the write
 *   (wtl3132-same-cycle);
 * - Zero and Condition under Encn, captured four words after their
 *   instruction's dynamic word on lines 1 and 2 (wtl3132-status-wiring);
 * - the mode register by fmode; Status from an overflow under M5, its
 *   FPEX polarity by M8 and sticky while M8 is clear; fclsr and fstsr,
 *   and fclsr beside a Status update in its first cycle;
 * - a stream that holds every stage at its window's limit: result stages
 *   at N and N + 1, a drive stage at N - 1 and the pending instruction
 *   formed at N - 1;
 * - the float bus's readings: an undriven bus loads all ones, a doubly
 *   driven one SPRINT's word;
 * - floadrc's own word on the C bus, a C-bus operand otherwise
 *   (wtl3132-c-bus), and a reserved function, which writes nothing but
 *   transfers;
 * - the bypasses, each with its mode bit set and clear: input (M3) and
 *   output (M4), which the production mode sets, and internal (M0,
 *   M11); input over internal bypass under M3 and M0, recorded only by
 *   a decided instruction (wtl3132-bypass-precedence); the C write a
 *   floadrc pre-empts, and a flut's, which it does not;
 * - fix, float and fabs's flags under M1 (wtl3132-monadic-flags);
 *   Status from underflows under M5 and M2, with their readings;
 *   fpu-power-up-zero for unwritten state, and none once it is written;
 * - a strict machine's stop in a deciding word, which leaves the state
 *   of the bundle before;
 * - random arithmetic over 64 nodes against the reference wrapper,
 *   w32_arith(), which the fast-path sets with fpu-host off take for
 *   every lane: each node's result and flags, and the readings the
 *   lanes rest on;
 * - decode: a NOP that carries FPU work acts, is not settle-only, and
 *   consumes SPRINT's field.
 * Each expectation comes from the data sheet or the design's rule, not
 * from the model.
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
#include "sprint/sprint_impl.h"
#include "support/fpu_steps.h"
#include "support/fpu_words.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define NODES		2
#define WE_BOTH		1	/* the write enable that writes both halves */

/* Single-precision constants. */
#define ONE		UINT32_C(0x3f800000)
#define TWO		UINT32_C(0x40000000)
#define THREE		UINT32_C(0x40400000)
#define MINUS_ONE	UINT32_C(0xbf800000)
#define BIG		UINT32_C(0x7f000000)	/* 2^127 */

/* The mode register's bits [WTL3132 pp. 37-38]. */
#define M0_BYPASS_A	0x0001
#define M1_FIX_NEAREST	0x0002
#define M2_UNDERFLOW	0x0004
#define M3_INPUT	0x0008
#define M4_OUTPUT	0x0010
#define M5_FPEX		0x0020
#define M7_RESERVED	0x0080
#define M8_ACTIVE_HIGH	0x0100
#define M10_RESERVED	0x0400
#define M11_BYPASS_B	0x0800
/* The reserved bits a mode keeps set, so that it records no reading. */
#define M_RESERVED	(M7_RESERVED | M10_RESERVED)

/* The flags in a node's flags: Zero, Condition, Status. */
#define FLAG_ZERO	0x1
#define FLAG_CONDITION	0x2
#define FLAG_STATUS	0x4

static bool
open_nodes(test_context_t *context, sprint_rig_t *rig, uint32_t nodes)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_open_fpu(rig,
	    nodes * 32, 64, 1, CM2_SPRINT_VERSION_2, CM2_FPU_WTL3132,
	    context->fastpaths, &error), CM2_OK, &error));
}

static bool
open_rig(test_context_t *context, sprint_rig_t *rig)
{
	return (open_nodes(context, rig, NODES));
}

/* An SOP at a memory row under a write enable. */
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

static wtl3132_node_t
w32_of(test_context_t *context, sprint_rig_t *rig, uint32_t n)
{
	sprint_node_t node;

	if (!TEST_REQUIRE(context, sprint_rig_node(rig, n, &node),
	    "node %u is unreadable", n))
		bzero(&node, sizeof(node));
	return (node.wtl3132[0]);
}

/*
 * fload: load register r from the word SPRINT's FB read drives in the
 * forming word, decided by a dynamic word after it [WTL3132 p. 22;
 * wtl3132-stall]. Leaves the static at W32_IO_STATIC.
 */
static bool
fload(test_context_t *context, sprint_rig_t *rig, uint32_t r)
{
	const fpu_step_t steps[] = {
		STEP_STATIC(W32_IO_STATIC),
		STEP_DYNAMIC_READ(W32_DYN(.cadd = r, .io = W32_IO_FLOAD,
		    .dst = W32_DST_NONE, .abin = W32_ABIN_ZERO)),
		STEP_DYNAMIC(W32_NOP_DYN),
	};

	return (RUN_STEPS(context, rig, steps));
}

/*
 * One instruction: its static, its dynamic word and the dynamic word
 * that decides it, then `after` idle words.
 */
static bool
run_instr(test_context_t *context, sprint_rig_t *rig, uint32_t static_field,
    uint32_t dynamic_field, uint32_t after)
{
	const fpu_step_t steps[] = {
		STEP_STATIC(static_field),
		STEP_DYNAMIC(dynamic_field),
		STEP_DYNAMIC(W32_NOP_DYN),
	};

	if (!RUN_STEPS(context, rig, steps))
		return (false);
	return (idle(context, rig, after));
}

/*
 * The data path: an fload, an fadd of the register with itself whose
 * result lands at the end of word w + 3, w its dynamic word, and an
 * fstore whose word is on the bus in word w + 2, where SPRINT's FB write
 * latches it [WTL3132 pp. 16, 22; wtl3132-stall].
 */
static void
test_load_add_store(test_context_t *context)
{
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (!load_bypass(context, &rig, ONE) ||
	    !fstatic(context, &rig, W32_IO_STATIC) ||
	    !fword(context, &rig, SPRINT_RIG_SOP, FB_READ_BYPASS, false, true,
	    W32_DYN(.cadd = 5, .io = W32_IO_FLOAD, .dst = W32_DST_NONE,
	    .abin = W32_ABIN_ZERO)))
		goto out;
	TEST_CHECK(context, w32_of(context, &rig, 1).reg[5] == 0,
	    "an fload landed before the word that decides it");
	if (!fdynamic(context, &rig, W32_NOP_DYN))
		goto out;
	TEST_CHECK(context, w32_of(context, &rig, 1).reg[5] == ONE,
	    "the fload left R5 0x%08x", w32_of(context, &rig, 1).reg[5]);

	/* w: the fadd's dynamic word; w + 1 decides it. */
	if (!fstatic(context, &rig, w32_static(W32_F_FADD, true)) ||
	    !fdynamic(context, &rig, W32_DYN(.aadd = 5, .badd = 5, .cadd = 6,
	    .abin = W32_ABIN_B, .dst = W32_DST_NONE)) ||
	    !fdynamic(context, &rig, W32_NOP_DYN) || !idle(context, &rig, 1))
		goto out;
	TEST_CHECK(context, w32_of(context, &rig, 0).reg[6] == 0,
	    "the fadd landed before its fourth cycle");
	if (!idle(context, &rig, 1))
		goto out;
	TEST_CHECK(context, w32_of(context, &rig, 0).reg[6] == TWO,
	    "1.0 + 1.0 left R6 0x%08x", w32_of(context, &rig, 0).reg[6]);

	if (!load_bypass(context, &rig, 0) ||
	    !fstatic(context, &rig, W32_IO_STATIC) ||
	    !fdynamic(context, &rig, W32_DYN(.cadd = 6, .io = W32_IO_FSTORE,
	    .dst = W32_DST_NONE, .abin = W32_ABIN_ZERO)) ||
	    !fdynamic(context, &rig, W32_NOP_DYN) ||
	    !sop(context, &rig, FB_WRITE_BYPASS))
		goto out;
	TEST_CHECK(context, node_of(context, &rig, 1).bypass == TWO,
	    "the fstore left the bypass 0x%08x",
	    node_of(context, &rig, 1).bypass);
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3132_STALL), "the dynamic words did not record "
	    "wtl3132-stall");
	TEST_CHECK(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_FLOAT_BUS_UNDRIVEN_ONES), "a latch from a driven "
	    "bus recorded float-bus-undriven-ones");
	check_no_stop(context, &rig);
out:
	sprint_rig_close(&rig);
}

/*
 * The board's STALL rule (wtl3132-stall): an instruction whose next word
 * is a static word or a word with no FPU field is cancelled, and one
 * followed by a dynamic word executes.
 */
static void
test_stall(test_context_t *context)
{
	static const struct {
		const char	*what;
		bool		 ld_stat, dynamic;
		uint32_t	 expected;
	} nexts[] = {
		{ "a static word", true, false, 0 },
		{ "a word without FPU fields", false, false, 0 },
		{ "a dynamic word", false, true, TWO },
	};
	uint32_t add = W32_DYN(.aadd = 5, .badd = 5, .cadd = 6,
	    .abin = W32_ABIN_B, .dst = W32_DST_NONE);
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(nexts); i++) {
		if (!open_rig(context, &rig))
			return;
		if (w32_load_register(context, &rig, 5, ONE) &&
		    fstatic(context, &rig, w32_static(W32_F_FADD, true)) &&
		    fdynamic(context, &rig, add) &&
		    fword(context, &rig, SPRINT_RIG_NOP, 0, nexts[i].ld_stat,
		    nexts[i].dynamic, nexts[i].dynamic ? W32_NOP_DYN :
		    w32_static(W32_F_FADD, true)) &&
		    idle(context, &rig, 4))
			TEST_CHECK(context, w32_of(context, &rig, 0).reg[6] ==
			    nexts[i].expected, "an fadd followed by %s left R6 "
			    "0x%08x, expected 0x%08x", nexts[i].what,
			    w32_of(context, &rig, 0).reg[6], nexts[i].expected);
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * The deciding word's load lands at its end, and the instruction that
 * word forms reads the loaded register in its first cycle (design-fpu.md
 * 6.1): an fload decided by the fadd's own dynamic word gives the fadd
 * the loaded value.
 */
static void
test_load_then_use(test_context_t *context)
{
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (load_bypass(context, &rig, ONE) &&
	    fstatic(context, &rig, w32_static(W32_F_FADD, true)) &&
	    fword(context, &rig, SPRINT_RIG_SOP, FB_READ_BYPASS, false, true,
	    W32_DYN(.cadd = 5, .io = W32_IO_FLOAD, .dst = W32_DST_NONE,
	    .abin = W32_ABIN_ZERO, .aadd = 9)) &&
	    fdynamic(context, &rig, W32_DYN(.aadd = 5, .badd = 5, .cadd = 6,
	    .abin = W32_ABIN_B, .dst = W32_DST_NONE)) &&
	    fdynamic(context, &rig, W32_NOP_DYN) && idle(context, &rig, 3))
		TEST_CHECK(context, w32_of(context, &rig, 0).reg[6] == TWO,
		    "an fadd formed in the fload's deciding word left R6 "
		    "0x%08x", w32_of(context, &rig, 0).reg[6]);
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * Temporaries [WTL3132 pp. 16-18]: Adst loads a temporary in the
 * fourth cycle and the next cycle may read it through ABin; read in the
 * cycle of its write it gives the old value (wtl3132-same-cycle).
 */
static void
test_temporaries(test_context_t *context)
{
	uint32_t to_t1 = W32_DYN(.aadd = 5, .badd = 5, .abin = W32_ABIN_B,
	    .dst = W32_DST_T1);
	uint32_t from_t1 = W32_DYN(.aadd = 5, .cadd = 7, .abin = W32_ABIN_T1,
	    .dst = W32_DST_NONE);
	sprint_rig_t rig;
	wtl3132_node_t fpu;

	/*
	 * w: R5 + R5 into T1 alone (Cwen- high), landing at the end of
	 * w + 3. w + 3 forms R5 + T1, whose second cycle, w + 4, reads 2.0.
	 */
	if (!open_rig(context, &rig))
		return;
	if (w32_load_register(context, &rig, 5, ONE) &&
	    fstatic(context, &rig, w32_static(W32_F_FADD, false)) &&
	    fdynamic(context, &rig, to_t1) &&
	    fdynamic(context, &rig, W32_NOP_DYN) &&
	    fdynamic(context, &rig, W32_NOP_DYN) &&
	    fdynamic(context, &rig, W32_NOP_DYN) && idle(context, &rig, 1) &&
	    fstatic(context, &rig, w32_static(W32_F_FADD, true)) &&
	    fdynamic(context, &rig, from_t1) &&
	    fdynamic(context, &rig, W32_NOP_DYN) && idle(context, &rig, 3)) {
		fpu = w32_of(context, &rig, 1);
		TEST_CHECK(context, fpu.treg[0] == TWO && fpu.reg[7] == THREE,
		    "T1 0x%08x, R5 + T1 0x%08x", fpu.treg[0], fpu.reg[7]);
	}
	TEST_CHECK(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3132_SAME_CYCLE), "a read after the write "
	    "recorded wtl3132-same-cycle");
	sprint_rig_close(&rig);

	/*
	 * The same with the reader formed at w + 2, writing T2: its second
	 * cycle is w + 3, the cycle of the write, and reads T1's old value, 0.
	 */
	if (!open_rig(context, &rig))
		return;
	if (w32_load_register(context, &rig, 5, ONE) &&
	    fstatic(context, &rig, w32_static(W32_F_FADD, false)) &&
	    fdynamic(context, &rig, to_t1) &&
	    fdynamic(context, &rig, W32_NOP_DYN) &&
	    fdynamic(context, &rig, W32_DYN(.aadd = 5, .abin = W32_ABIN_T1,
	    .dst = W32_DST_T2)) &&
	    fdynamic(context, &rig, W32_NOP_DYN) && idle(context, &rig, 3)) {
		fpu = w32_of(context, &rig, 1);
		TEST_CHECK(context, fpu.treg[0] == TWO && fpu.treg[1] == ONE,
		    "T1 0x%08x, R5 + old T1 into T2 0x%08x", fpu.treg[0],
		    fpu.treg[1]);
	}
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3132_SAME_CYCLE), "a read in the cycle of the "
	    "write did not record wtl3132-same-cycle");
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * Zero and Condition under Encn [WTL3132 p. 28, Fig. 33]: 1.0 - 2.0 sets
 * Condition and clears Zero, and 1.0 - 1.0 sets Zero. A capture takes the
 * flags in word w + 4, w the instruction's dynamic word, and not in
 * w + 3 [WTL3132 p. 28, Fig. 34a; design-sprint-fpu.md 6.6]; the board
 * gives Zero to line 1 and FPCN to line 2, which a read of those slices
 * records (wtl3132-status-wiring). With M8 clear FPEX is active low, so
 * a clear Status puts 1 on line 0 [WTL3132 p. 28].
 */
static void
test_flags_and_capture(test_context_t *context)
{
	static const struct {
		uint32_t	b;
		uint8_t		flags;
	} cases[] = {
		{ TWO, FLAG_CONDITION },
		{ ONE, FLAG_ZERO | FLAG_CONDITION },
	};
	sprint_rig_t rig;

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		sprint_node_t node;

		if (!open_rig(context, &rig))
			return;
		if (!w32_load_register(context, &rig, 5, ONE) ||
		    !w32_load_register(context, &rig, 6, cases[i].b) ||
		    !fstatic(context, &rig, w32_static(W32_F_FSUB, true)) ||
		    !fdynamic(context, &rig, W32_DYN(.aadd = 5, .badd = 6,
		    .cadd = 7, .abin = W32_ABIN_B, .dst = W32_DST_NONE,
		    .encn = true)) ||
		    !fdynamic(context, &rig, W32_NOP_DYN) ||
		    !idle(context, &rig, 1) ||
		    !sop(context, &rig, SPRINT_RIG_SOP_FIELDS(.sb_write = 1,
		    .sb_pc = SPRINT_RIG_PC_ADD)) ||
		    !sop(context, &rig, CAPTURE_STATUS))
			goto next;
		node = node_of(context, &rig, 0);
		TEST_CHECK(context, node.wtl3132[0].flags == cases[i].flags,
		    "case %zu: flags 0x%x, expected 0x%x", i,
		    node.wtl3132[0].flags, cases[i].flags);
		/* Capture 0, in w + 3, took the flags before; capture 1 these. */
		TEST_CHECK(context, (node.slices[0] & 3) == 3 &&
		    (node.slices[1] & 3) == ((cases[i].flags & FLAG_ZERO) ? 2 :
		    0) && (node.slices[2] & 3) ==
		    ((cases[i].flags & FLAG_CONDITION) ? 2 : 0) &&
		    (node.slices[3] & 3) == 0 && (node.slices[4] & 3) == 0,
		    "case %zu: slices 0-4 bits 1:0 %u %u %u %u %u", i,
		    node.slices[0] & 3, node.slices[1] & 3, node.slices[2] & 3,
		    node.slices[3] & 3, node.slices[4] & 3);
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3132_ENCN), "Encn did not record "
		    "wtl3132-encn");
		TEST_CHECK(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3132_STATUS_WIRING), "a capture alone "
		    "recorded wtl3132-status-wiring");
		/* Read slice 1, the zero flag's, by an MB read at pointer 1. */
		if (write_register(context, &rig, 6, 1) &&
		    sop_at(context, &rig, SPRINT_RIG_SOP_FIELDS(.mb_read = 1,
		    .mb_device = SPRINT_RIG_STATUS), 3, WE_BOTH))
			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3132_STATUS_WIRING), "a read of "
			    "the zero flag's slice did not record "
			    "wtl3132-status-wiring");
		check_no_stop(context, &rig);
next:
		sprint_rig_close(&rig);
	}
}

/*
 * A capture under SIGNAL-FLOAT-EXCEPTION sets FLOAT-EXCEPTION from line
 * 0 (design-sprint-fpu.md 6.7), so the flag rests on the board's wiring
 * of line 0, uninverted FPEX (wtl3132-status-wiring), whether it sets or
 * not. At power-up Status is clear under M8 clear, so line 0 reads 1 and
 * the capture sets the flag; the record comes from the capture word
 * itself, with no read of a slice.
 */
static void
test_fe_capture_wiring(test_context_t *context)
{
	sprint_rig_t rig;
	sprint_node_t node;

	if (!open_rig(context, &rig))
		return;
	if (!write_register(context, &rig, 4, SPRINT_CONFIG_SIGNAL_FE))
		goto out;
	TEST_CHECK(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3132_STATUS_WIRING), "the configuration's write "
	    "recorded wtl3132-status-wiring");
	if (!sop(context, &rig, CAPTURE_STATUS))
		goto out;
	node = node_of(context, &rig, 0);
	TEST_CHECK(context, (node.status & SPRINT_STATUS_FLOAT_EXCEPTION) != 0,
	    "the capture left status 0x%05x without FLOAT-EXCEPTION",
	    node.status);
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3132_STATUS_WIRING), "FLOAT-EXCEPTION from line "
	    "0 did not record wtl3132-status-wiring");
	check_no_stop(context, &rig);
out:
	sprint_rig_close(&rig);
}

/*
 * With M8 clear Status ORs in each result's bit [WTL3132 p. 28], so a
 * Status no instruction has written outright can still hold 1 on top of
 * power-up's 0, and the machine must save and restore: an overflow under
 * M5 sets it while its written bit stays clear.
 */
static void
test_sticky_status_restorable(test_context_t *context)
{
	uint32_t overflow = W32_DYN(.aadd = 5, .badd = 5, .cadd = 6,
	    .abin = W32_ABIN_B, .dst = W32_DST_NONE);
	uint32_t mode = M5_FPEX | M7_RESERVED | M10_RESERVED;
	sprint_control_t control;
	cm2_error_t error;
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	/*
	 * The fmode as a dynamic word alone, under the power-up static
	 * latch's misc function: a static word would first execute with
	 * the power-up dynamic latch, an fclsr, and an arithmetic function
	 * under mode 0 takes Status outright (wtl3132-stall).
	 */
	if (!fdynamic(context, &rig, W32_DYN(.aadd = mode & 31,
	    .cadd = (mode >> 5) & 31, .abin = (mode >> 10) & 7,
	    .badd = W32_MISC_FMODE, .dst = W32_DST_NONE)) ||
	    !fdynamic(context, &rig, W32_NOP_DYN) ||
	    !w32_load_register(context, &rig, 5, BIG) ||
	    !run_instr(context, &rig, w32_static(W32_F_FADD, true), overflow,
	    2))
		goto out;
	TEST_CHECK(context, (w32_of(context, &rig, 0).flags & FLAG_STATUS) !=
	    0, "the overflow left Status clear");
	if (TEST_REQUIRE(context, sprint_rig_control(&rig, 0, &control),
	    "no control"))
		TEST_CHECK(context, (control.fpu.written[0] >>
		    FPU_CLASS_W32_STATUS & 1) == 0, "Status counts as written");
	TEST_CHECK_STATUS(context, sprint_rig_restorable(&rig, &error),
	    CM2_OK, &error);
	check_no_stop(context, &rig);
out:
	sprint_rig_close(&rig);
}

/*
 * The mode register and Status [WTL3132 pp. 28, 37-38]: fmode loads
 * M4:M0 from Aadd, M9:M5 from Cadd and M12:M10 from Abin. With M5 set an
 * overflow sets Status, which drives FPEX on line 0, active high with
 * M8 set; with M8 set Status takes each result's bit, with M8 clear it
 * is sticky until fclsr; fstsr stores it in bit 0 of a store's word.
 */
static void
test_mode_and_status(test_context_t *context)
{
	uint32_t overflow = W32_DYN(.aadd = 5, .badd = 5, .cadd = 6,
	    .abin = W32_ABIN_B, .dst = W32_DST_NONE);
	uint32_t harmless = W32_DYN(.aadd = 7, .badd = 7, .cadd = 8,
	    .abin = W32_ABIN_B, .dst = W32_DST_NONE);
	uint32_t mode = M5_FPEX | M7_RESERVED | M8_ACTIVE_HIGH | M10_RESERVED;
	sprint_control_t control;
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (!w32_fmode(context, &rig, mode) || !idle(context, &rig, 1))
		goto out;
	if (TEST_REQUIRE(context, sprint_rig_control(&rig, 0, &control),
	    "no control"))
		TEST_CHECK(context, control.fpu.mode == mode, "fmode left the "
		    "mode 0x%04x, expected 0x%04x", control.fpu.mode, mode);
	TEST_CHECK(context, !sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3132_MODE_BITS), "a mode with M7 and M10 set "
	    "recorded wtl3132-mode-bits");

	/* 2^127 + 2^127 overflows: Status 1, FPEX high on line 0. */
	if (!w32_load_register(context, &rig, 5, BIG) ||
	    !w32_load_register(context, &rig, 7, ONE) ||
	    !run_instr(context, &rig, w32_static(W32_F_FADD, true),
	    overflow, 2) || !sop(context, &rig, CAPTURE_STATUS))
		goto out;
	TEST_CHECK(context, (w32_of(context, &rig, 0).flags & FLAG_STATUS) &&
	    (node_of(context, &rig, 0).slices[0] & 1) == 1, "an overflow "
	    "under M5 and M8: flags 0x%x, line 0 %u",
	    w32_of(context, &rig, 0).flags,
	    node_of(context, &rig, 0).slices[0] & 1);
	/* With M8 set Status takes the next result's 0. */
	if (!run_instr(context, &rig, w32_static(W32_F_FADD, true), harmless,
	    2))
		goto out;
	TEST_CHECK(context, (w32_of(context, &rig, 0).flags & FLAG_STATUS) ==
	    0, "Status survived a result under M8");

	/* With M8 clear Status is sticky until fclsr. */
	if (!w32_fmode(context, &rig, M5_FPEX | M7_RESERVED | M10_RESERVED) ||
	    !run_instr(context, &rig, w32_static(W32_F_FADD, true), overflow,
	    0) || !run_instr(context, &rig, w32_static(W32_F_FADD, true),
	    harmless, 2))
		goto out;
	TEST_CHECK(context, (w32_of(context, &rig, 0).flags & FLAG_STATUS) !=
	    0, "Status was not sticky with M8 clear");

	/* fstsr stores 1; then fclsr clears it and fstsr stores 0. */
	if (!load_bypass(context, &rig, 0xdead) ||
	    !fstatic(context, &rig, w32_static(W32_F_MISC, false)) ||
	    !fdynamic(context, &rig, W32_DYN(.badd = W32_MISC_FSTSR,
	    .io = W32_IO_FSTORE, .dst = W32_DST_NONE)) ||
	    !fdynamic(context, &rig, W32_NOP_DYN) ||
	    !sop(context, &rig, FB_WRITE_BYPASS))
		goto out;
	TEST_CHECK(context, node_of(context, &rig, 1).bypass == 1, "fstsr "
	    "stored 0x%08x", node_of(context, &rig, 1).bypass);
	if (!run_instr(context, &rig, w32_static(W32_F_MISC, false),
	    W32_DYN(.badd = W32_MISC_FCLSR, .dst = W32_DST_NONE), 1))
		goto out;
	TEST_CHECK(context, (w32_of(context, &rig, 0).flags & FLAG_STATUS) ==
	    0, "fclsr left Status set");
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3132_MISC) && sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3132_MODE_CHANGE), "fclsr, fstsr and a decision "
	    "after fmode did not record wtl3132-misc and -mode-change");

	/* An fmode that clears the reserved M7 records its reading. */
	if (w32_fmode(context, &rig, M5_FPEX))
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3132_MODE_BITS), "clearing M7 did not "
		    "record wtl3132-mode-bits");
	check_no_stop(context, &rig);
out:
	sprint_rig_close(&rig);
}

/*
 * The float bus (design-sprint-fpu.md 6.6): an fload from a bus nothing
 * drives loads all ones (float-bus-undriven-ones); one in the word an
 * fstore's word meets SPRINT's FB read takes SPRINT's word
 * (float-bus-conflict).
 */
static void
test_bus_readings(test_context_t *context)
{
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (fstatic(context, &rig, W32_IO_STATIC) &&
	    fdynamic(context, &rig, W32_DYN(.cadd = 3, .io = W32_IO_FLOAD,
	    .dst = W32_DST_NONE, .abin = W32_ABIN_ZERO)) &&
	    fdynamic(context, &rig, W32_NOP_DYN))
		TEST_CHECK(context, w32_of(context, &rig, 0).reg[3] ==
		    0xffffffff && sprint_rig_recorded(&rig,
		    CM2_INFERENCE_FLOAT_BUS_UNDRIVEN_ONES), "an undriven fload "
		    "left R3 0x%08x", w32_of(context, &rig, 0).reg[3]);
	sprint_rig_close(&rig);

	/*
	 * w: fstore R5; w + 1 decides it; w + 2 carries its word beside
	 * SPRINT's FB read of the bypass, and forms an fload of R4.
	 */
	if (!open_rig(context, &rig))
		return;
	if (w32_load_register(context, &rig, 5, ONE) &&
	    load_bypass(context, &rig, THREE) &&
	    fstatic(context, &rig, W32_IO_STATIC) &&
	    fdynamic(context, &rig, W32_DYN(.cadd = 5, .io = W32_IO_FSTORE,
	    .dst = W32_DST_NONE, .abin = W32_ABIN_ZERO)) &&
	    fdynamic(context, &rig, W32_NOP_DYN) &&
	    fword(context, &rig, SPRINT_RIG_SOP, FB_READ_BYPASS, false, true,
	    W32_DYN(.cadd = 4, .io = W32_IO_FLOAD, .dst = W32_DST_NONE,
	    .abin = W32_ABIN_ZERO)) &&
	    fdynamic(context, &rig, W32_NOP_DYN))
		TEST_CHECK(context, w32_of(context, &rig, 1).reg[4] == THREE &&
		    sprint_rig_recorded(&rig, CM2_INFERENCE_FLOAT_BUS_CONFLICT),
		    "a doubly driven fload left R4 0x%08x",
		    w32_of(context, &rig, 1).reg[4]);
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * A floadrc puts its word on the C bus in its first cycle, and its own
 * inputs that select the C bus receive it [WTL3132 p. 24] without the
 * wtl3132-c-bus reading; a C-bus operand of any other instruction rests
 * on it. A reserved function writes nothing, and its transfer happens
 * (wtl3132-reserved-op).
 */
static void
test_c_bus_and_reserved(test_context_t *context)
{
	sprint_rig_t rig;

	/*
	 * The power-up dynamic latch, 0, selects the C bus for ABin: a
	 * dynamic word first replaces it, so that no instruction formed
	 * from it reads the C bus.
	 */
	if (!open_rig(context, &rig))
		return;
	if (fdynamic(context, &rig, W32_NOP_DYN) && idle(context, &rig, 1) &&
	    w32_load_register(context, &rig, 5, ONE) &&
	    load_bypass(context, &rig, TWO) &&
	    fstatic(context, &rig, w32_static(W32_F_FADD, false)) &&
	    fword(context, &rig, SPRINT_RIG_SOP, FB_READ_BYPASS, false, true,
	    W32_DYN(.aadd = 5, .cadd = 9, .io = W32_IO_FLOADRC,
	    .abin = W32_ABIN_C, .dst = W32_DST_T2)) &&
	    fdynamic(context, &rig, W32_NOP_DYN) && idle(context, &rig, 3)) {
		wtl3132_node_t fpu = w32_of(context, &rig, 0);

		TEST_CHECK(context, fpu.reg[9] == TWO && fpu.treg[1] == THREE,
		    "floadrc: R9 0x%08x, R5 + C into T2 0x%08x", fpu.reg[9],
		    fpu.treg[1]);
		TEST_CHECK(context, !sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3132_C_BUS), "floadrc's own word "
		    "recorded wtl3132-c-bus");
	}
	if (run_instr(context, &rig, w32_static(W32_F_FADD, false),
	    W32_DYN(.aadd = 5, .abin = W32_ABIN_C, .dst = W32_DST_T3), 2))
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3132_C_BUS), "a C-bus operand did not "
		    "record wtl3132-c-bus");

	/* F = 4 with an fload: R2 loads, nothing else is written. */
	if (load_bypass(context, &rig, THREE) &&
	    fstatic(context, &rig, w32_static(W32_F_RESERVED, true)) &&
	    fword(context, &rig, SPRINT_RIG_SOP, FB_READ_BYPASS, false, true,
	    W32_DYN(.aadd = 5, .badd = 5, .cadd = 2, .io = W32_IO_FLOAD,
	    .abin = W32_ABIN_B, .dst = W32_DST_T1)) &&
	    fdynamic(context, &rig, W32_NOP_DYN) && idle(context, &rig, 3)) {
		wtl3132_node_t fpu = w32_of(context, &rig, 1);

		TEST_CHECK(context, fpu.reg[2] == THREE && fpu.treg[0] == 0,
		    "a reserved function: R2 0x%08x, T1 0x%08x", fpu.reg[2],
		    fpu.treg[0]);
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3132_RESERVED_OP), "a reserved function "
		    "did not record wtl3132-reserved-op");
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/* --- Bypasses, pre-emption, flags and stops --------------------------- */

/* An instruction that writes R[cadd] from R[aadd] + R[badd]. */
static uint32_t
add_into(uint32_t aadd, uint32_t badd, uint32_t cadd)
{
	return (W32_DYN(.aadd = aadd, .badd = badd, .cadd = cadd,
	    .abin = W32_ABIN_B, .dst = W32_DST_NONE));
}

/*
 * Input bypass [WTL3132 pp. 9, 23]: an instruction that loads R5 and
 * reads Aadd = Dadd = 5 takes the bus word as A under M3, and R5's old
 * value without it. With R5 = R6 = 1.0 and 3.0 on the bus, the sum into
 * T1 is 4.0 or 2.0; R5 loads 3.0 either way.
 */
static void
test_input_bypass(test_context_t *context)
{
	for (int m3 = 0; m3 < 2; m3++) {
		sprint_rig_t rig;

		if (!open_rig(context, &rig))
			return;
		if (w32_load_register(context, &rig, 5, ONE) &&
		    w32_load_register(context, &rig, 6, ONE) &&
		    w32_fmode(context, &rig, M_RESERVED |
		    (m3 ? M3_INPUT : 0)) &&
		    load_bypass(context, &rig, THREE) &&
		    fstatic(context, &rig, w32_static(W32_F_FADD, false)) &&
		    fword(context, &rig, SPRINT_RIG_SOP, FB_READ_BYPASS, false,
		    true, W32_DYN(.aadd = 5, .badd = 6, .cadd = 5,
		    .io = W32_IO_FLOAD, .abin = W32_ABIN_B,
		    .dst = W32_DST_T1)) &&
		    fdynamic(context, &rig, W32_NOP_DYN) &&
		    idle(context, &rig, 3)) {
			wtl3132_node_t fpu = w32_of(context, &rig, 0);

			TEST_CHECK(context, fpu.treg[0] == (m3 ?
			    UINT32_C(0x40800000) : TWO) && fpu.reg[5] == THREE,
			    "M3 %d: T1 0x%08x, R5 0x%08x", m3, fpu.treg[0],
			    fpu.reg[5]);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * Output bypass [WTL3132 pp. 20, 24]: an fstore of R6 formed in the
 * word an fadd's result for R6 finishes stores that result under M4 and
 * R6's old value without it. w: R5 + R5 = 2.0 into R6, which holds
 * 3.0, finishing at w + 3; the fstore forms at w + 3 and its word is
 * latched at w + 5.
 */
static void
test_output_bypass(test_context_t *context)
{
	for (int m4 = 0; m4 < 2; m4++) {
		sprint_rig_t rig;

		if (!open_rig(context, &rig))
			return;
		if (w32_load_register(context, &rig, 5, ONE) &&
		    w32_load_register(context, &rig, 6, THREE) &&
		    w32_fmode(context, &rig, M_RESERVED |
		    (m4 ? M4_OUTPUT : 0)) &&
		    load_bypass(context, &rig, 0xdead) &&
		    fstatic(context, &rig, w32_static(W32_F_FADD, true)) &&
		    fdynamic(context, &rig, add_into(5, 5, 6)) &&
		    fdynamic(context, &rig, W32_NOP_DYN) &&
		    fstatic(context, &rig, W32_IO_STATIC) &&
		    fdynamic(context, &rig, W32_DYN(.cadd = 6,
		    .io = W32_IO_FSTORE, .dst = W32_DST_NONE,
		    .abin = W32_ABIN_ZERO)) &&
		    fdynamic(context, &rig, W32_NOP_DYN) &&
		    sop(context, &rig, FB_WRITE_BYPASS))
			TEST_CHECK(context, node_of(context, &rig, 1).bypass ==
			    (m4 ? TWO : THREE), "M4 %d: the fstore stored "
			    "0x%08x", m4, node_of(context, &rig, 1).bypass);
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * Internal bypass [WTL3132 p. 20]: an instruction formed in the word an
 * earlier result for R6 finishes takes that result as A under M0 when
 * Aadd = 6, and as B under M11 when Badd = 6; without the bit it reads
 * R6's old value. R5 = 1.0, R6 = 3.0, R7 = 1.0; w: R5 + R5 = 2.0 into
 * R6, finishing at w + 3, where R6 + R7 or R7 + R6 forms into R8.
 */
static void
test_internal_bypass(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint16_t	 bit;
		uint32_t	 aadd, badd;
	} cases[] = {
		{ "A by M0", M0_BYPASS_A, 6, 7 },
		{ "B by M11", M11_BYPASS_B, 7, 6 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		for (int on = 0; on < 2; on++) {
			sprint_rig_t rig;

			if (!open_rig(context, &rig))
				return;
			if (w32_load_register(context, &rig, 5, ONE) &&
			    w32_load_register(context, &rig, 6, THREE) &&
			    w32_load_register(context, &rig, 7, ONE) &&
			    w32_fmode(context, &rig, M_RESERVED |
			    (on ? cases[i].bit : 0)) &&
			    fstatic(context, &rig, w32_static(W32_F_FADD,
			    true)) &&
			    fdynamic(context, &rig, add_into(5, 5, 6)) &&
			    fdynamic(context, &rig, W32_NOP_DYN) &&
			    fdynamic(context, &rig, W32_NOP_DYN) &&
			    fdynamic(context, &rig, add_into(cases[i].aadd,
			    cases[i].badd, 8)) &&
			    fdynamic(context, &rig, W32_NOP_DYN) &&
			    idle(context, &rig, 3))
				TEST_CHECK(context, w32_of(context, &rig,
				    0).reg[8] == (on ? THREE :
				    UINT32_C(0x40800000)), "%s %s: R8 0x%08x",
				    cases[i].what, on ? "set" : "clear",
				    w32_of(context, &rig, 0).reg[8]);
			check_no_stop(context, &rig);
			sprint_rig_close(&rig);
		}
	}
}

/*
 * Input over internal bypass (wtl3132-bypass-precedence): with M3 and M0
 * both set, an instruction that loads R6 and reads Aadd = Cadd = 6,
 * formed in the word an earlier result for R6 finishes, takes A from the
 * float bus. R5 = 1.0, R6 = 3.0, R7 = 1.0; w: R5 + R5 = 2.0 into R6,
 * finishing at w + 3, where the fload of R6 forms with 5.0 on the bus
 * and sums A + R7 into T1: 6.0 by input bypass, 3.0 had internal bypass
 * won, 4.0 had neither acted. R6 ends 5.0, the fload's D write
 * overriding the C write (wtl3132-same-cycle). The entry is recorded
 * when the instruction is decided; with M0 clear there is no conflict,
 * and an instruction no dynamic word decides records nothing.
 */
static void
test_bypass_precedence(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint16_t	 mode;
		bool		 decided;
		bool		 recorded;
	} cases[] = {
		{ "M3 and M0", M3_INPUT | M0_BYPASS_A, true, true },
		{ "M3 alone", M3_INPUT, true, false },
		{ "M3 and M0, cancelled", M3_INPUT | M0_BYPASS_A, false, false },
	};
	const uint32_t five = UINT32_C(0x40a00000), six = UINT32_C(0x40c00000);

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		sprint_rig_t rig;
		bool decided;

		if (!open_rig(context, &rig))
			return;
		if (!w32_load_register(context, &rig, 5, ONE) ||
		    !w32_load_register(context, &rig, 6, THREE) ||
		    !w32_load_register(context, &rig, 7, ONE) ||
		    !w32_fmode(context, &rig, M_RESERVED | cases[i].mode) ||
		    !load_bypass(context, &rig, five) ||
		    !fstatic(context, &rig, w32_static(W32_F_FADD, true)) ||
		    !fdynamic(context, &rig, add_into(5, 5, 6)) ||
		    !fdynamic(context, &rig, W32_NOP_DYN) ||
		    !fstatic(context, &rig, w32_static(W32_F_FADD, false)) ||
		    !fword(context, &rig, SPRINT_RIG_SOP, FB_READ_BYPASS, false,
		    true, W32_DYN(.aadd = 6, .badd = 7, .cadd = 6,
		    .io = W32_IO_FLOAD, .abin = W32_ABIN_B, .dst = W32_DST_T1)))
			goto next;
		if (cases[i].decided)
			decided = fdynamic(context, &rig, W32_NOP_DYN);
		else
			decided = idle(context, &rig, 1);
		if (!decided || !idle(context, &rig, 3))
			goto next;
		if (cases[i].decided) {
			wtl3132_node_t fpu = w32_of(context, &rig, 0);

			TEST_CHECK(context, fpu.treg[0] == six &&
			    fpu.reg[6] == five, "%s: T1 0x%08x, R6 0x%08x",
			    cases[i].what, fpu.treg[0], fpu.reg[6]);
		}
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_WTL3132_BYPASS_PRECEDENCE) ==
		    cases[i].recorded, "%s: wtl3132-bypass-precedence %s",
		    cases[i].what, cases[i].recorded ? "not recorded" :
		    "recorded");
next:
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * A floadrc pre-empts the C write of the instruction finishing in its
 * first cycle, unless that instruction is a flut [WTL3132 pp. 22, 24];
 * the pre-empted register takes the loaded word (wtl3132-same-cycle).
 * w: an fadd or a flut of R5 = 1.0 into R6, finishing at w + 3; a
 * floadrc of R9 forms at w + 3 with 3.0 on the bus.
 */
static void
test_floadrc_preempt(test_context_t *context)
{
	w32_operands_t in = { .a = ONE };
	w32_outcome_t flut;

	w32_arith(W32_FLUT, &in, &flut);
	for (int is_flut = 0; is_flut < 2; is_flut++) {
		sprint_rig_t rig;
		uint32_t first_static = is_flut ? w32_static(W32_F_MISC, true) :
		    w32_static(W32_F_FADD, true);
		uint32_t first = is_flut ? W32_DYN(.aadd = 5,
		    .badd = W32_MISC_FLUT, .cadd = 6, .abin = W32_ABIN_ZERO,
		    .dst = W32_DST_NONE) : add_into(5, 5, 6);

		if (!open_rig(context, &rig))
			return;
		if (w32_load_register(context, &rig, 5, ONE) &&
		    load_bypass(context, &rig, THREE) &&
		    fstatic(context, &rig, first_static) &&
		    fdynamic(context, &rig, first) &&
		    fdynamic(context, &rig, W32_NOP_DYN) &&
		    fstatic(context, &rig, W32_IO_STATIC) &&
		    fword(context, &rig, SPRINT_RIG_SOP, FB_READ_BYPASS, false,
		    true, W32_DYN(.cadd = 9, .io = W32_IO_FLOADRC,
		    .abin = W32_ABIN_ZERO, .dst = W32_DST_NONE)) &&
		    fdynamic(context, &rig, W32_NOP_DYN) &&
		    idle(context, &rig, 2)) {
			wtl3132_node_t fpu = w32_of(context, &rig, 0);

			TEST_CHECK(context, fpu.reg[9] == THREE &&
			    fpu.reg[6] == (is_flut ? flut.value : THREE),
			    "a floadrc beside a finishing %s: R9 0x%08x, R6 "
			    "0x%08x", is_flut ? "flut" : "fadd", fpu.reg[9],
			    fpu.reg[6]);
			if (!is_flut)
				TEST_CHECK(context, sprint_rig_recorded(&rig,
				    CM2_INFERENCE_WTL3132_SAME_CYCLE), "the "
				    "pre-empted write did not record "
				    "wtl3132-same-cycle");
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * Under Encn with M1 set (wtl3132-monadic-flags; WTL3132 pp. 27, 42):
 * fix and float write Condition from their range test and leave Zero;
 * fabs writes Zero and Condition 0. 1.0 - 1.0 first sets both; fix of
 * 1.0 is in range, fix of 2^127 is not, the integer 5 floats in range.
 */
static void
test_monadic_flags(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 badd, reg;
		uint8_t		 flags;
	} steps[] = {
		{ "fix of 1.0", W32_MISC_FIX, 5, FLAG_ZERO },
		{ "fix of 2^127", W32_MISC_FIX, 7, FLAG_ZERO | FLAG_CONDITION },
		{ "float of 5", W32_MISC_FLOAT, 8, FLAG_ZERO },
		{ "fabs of 1.0", W32_MISC_FABS, 5, 0 },
	};
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (!w32_load_register(context, &rig, 5, ONE) ||
	    !w32_load_register(context, &rig, 7, BIG) ||
	    !w32_load_register(context, &rig, 8, 5) ||
	    !w32_fmode(context, &rig, M_RESERVED | M1_FIX_NEAREST) ||
	    !run_instr(context, &rig, w32_static(W32_F_FSUB, true),
	    W32_DYN(.aadd = 5, .badd = 5, .cadd = 9, .abin = W32_ABIN_B,
	    .dst = W32_DST_NONE, .encn = true), 2))
		goto out;
	TEST_CHECK(context, w32_of(context, &rig, 0).flags ==
	    (FLAG_ZERO | FLAG_CONDITION), "1.0 - 1.0: flags 0x%x",
	    w32_of(context, &rig, 0).flags);
	for (size_t i = 0; i < CM2_NITEMS(steps); i++) {
		if (!run_instr(context, &rig, w32_static(W32_F_MISC, true),
		    W32_DYN(.aadd = steps[i].reg, .badd = steps[i].badd,
		    .cadd = 10, .abin = W32_ABIN_ZERO, .dst = W32_DST_NONE,
		    .encn = true), 2))
			goto out;
		TEST_CHECK(context, w32_of(context, &rig, 0).flags ==
		    steps[i].flags, "%s under M1: flags 0x%x, expected 0x%x",
		    steps[i].what, w32_of(context, &rig, 0).flags,
		    steps[i].flags);
	}
	TEST_CHECK(context, sprint_rig_recorded(&rig,
	    CM2_INFERENCE_WTL3132_MONADIC_FLAGS), "no wtl3132-monadic-flags "
	    "record");
	check_no_stop(context, &rig);
out:
	sprint_rig_close(&rig);
}

/*
 * Status from underflow under M5 [WTL3132 pp. 27-28, 37]: an
 * underflowing fsub sets it (wtl3132-underflow-status), a fused one
 * only under M2 (wtl3132-m2-underflow), and each records its reading.
 * 1.5 x 2^-126 - 2^-126 and 2^-126 x 0.5 both underflow.
 */
static void
test_underflow_status(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint32_t	 f;
		uint16_t	 mode;
		bool		 status, m2_record;
	} cases[] = {
		{ "fsub", W32_F_FSUB, 0, true, false },
		{ "fmac 0.0", W32_F_FMAC, 0, false, false },
		{ "fmac 0.0 under M2", W32_F_FMAC, M2_UNDERFLOW, true, true },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		bool fused = cases[i].f == W32_F_FMAC;
		sprint_rig_t rig;

		if (!open_rig(context, &rig))
			return;
		if (w32_load_register(context, &rig, 5, UINT32_C(0x00c00000)) &&
		    w32_load_register(context, &rig, 6, fused ?
		    UINT32_C(0x3f000000) : UINT32_C(0x00800000)) &&
		    w32_load_register(context, &rig, 7, UINT32_C(0x00800000)) &&
		    w32_fmode(context, &rig, M_RESERVED | M5_FPEX |
		    cases[i].mode) &&
		    run_instr(context, &rig, w32_static(cases[i].f, true),
		    W32_DYN(.aadd = fused ? 7 : 5, .badd = 6, .cadd = 9,
		    .abin = fused ? W32_ABIN_ZERO : W32_ABIN_B,
		    .dst = W32_DST_NONE), 2)) {
			TEST_CHECK(context, ((w32_of(context, &rig, 0).flags &
			    FLAG_STATUS) != 0) == cases[i].status,
			    "%s: flags 0x%x", cases[i].what,
			    w32_of(context, &rig, 0).flags);
			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3132_UNDERFLOW_STATUS) &&
			    sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3132_M2_UNDERFLOW) ==
			    cases[i].m2_record, "%s: underflow-status %d, "
			    "m2-underflow %d", cases[i].what,
			    sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3132_UNDERFLOW_STATUS),
			    sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3132_M2_UNDERFLOW));
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * fpu-power-up-zero (design-fpu.md 5.2): an instruction that reads
 * registers, latches or the mode its section has not written records
 * it; once the mode, both latches and its registers are written, the
 * same instruction records nothing of it.
 */
static void
test_power_up_zero(test_context_t *context)
{
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (run_instr(context, &rig, w32_static(W32_F_FADD, true),
	    add_into(5, 6, 7), 2))
		TEST_CHECK(context, sprint_rig_recorded(&rig,
		    CM2_INFERENCE_FPU_POWER_UP_ZERO), "an fadd of unwritten "
		    "registers did not record fpu-power-up-zero");
	sprint_rig_close(&rig);

	if (!open_rig(context, &rig))
		return;
	/*
	 * R0 too: the static word forms an instruction with the dynamic
	 * latch W32_NOP_DYN, which reads R0, and the fadd's word decides it.
	 */
	if (w32_load_register(context, &rig, 0, ONE) &&
	    w32_load_register(context, &rig, 5, ONE) &&
	    w32_load_register(context, &rig, 6, ONE) &&
	    w32_fmode(context, &rig, M_RESERVED)) {
		sprint_rig_renew(&rig);
		if (run_instr(context, &rig, w32_static(W32_F_FADD, true),
		    add_into(5, 6, 7), 2))
			TEST_CHECK(context, !sprint_rig_recorded(&rig,
			    CM2_INFERENCE_FPU_POWER_UP_ZERO) &&
			    w32_of(context, &rig, 0).reg[7] == TWO, "an fadd "
			    "of written state: R7 0x%08x, power-up record %d",
			    w32_of(context, &rig, 0).reg[7],
			    sprint_rig_recorded(&rig,
			    CM2_INFERENCE_FPU_POWER_UP_ZERO));
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/* The overflowing add's dynamic, R5 + R5 into R6, and the fclsr's. */
#define FCLSR_OVERFLOW							\
	W32_DYN(.aadd = 5, .badd = 5, .cadd = 6, .abin = W32_ABIN_B,	\
	    .dst = W32_DST_NONE)
#define FCLSR_DYN							\
	W32_DYN(.badd = W32_MISC_FCLSR, .dst = W32_DST_NONE,		\
	    .abin = W32_ABIN_ZERO)

/*
 * The dynamic word of w + k, for an fclsr formed at w + forming. One
 * formed at w + 2, a static word, forms from the dynamic latch w + 1
 * left, so w + 1 carries its dynamic; a later one is formed by its own
 * dynamic word.
 */
static uint32_t
dynamic_of_word(uint32_t k, uint32_t forming)
{
	bool latched_for_static = forming == 2 && k == 1;

	if (k == forming || latched_for_static)
		return (FCLSR_DYN);
	return (W32_NOP_DYN);
}

/* The words of one case, through the three idle words after the fclsr. */
static bool
run_fclsr_case(test_context_t *context, sprint_rig_t *rig, uint32_t forming)
{
	const fpu_step_t through_w2[] = {
		STEP_W32_FMODE(M5_FPEX | M8_ACTIVE_HIGH | M_RESERVED),
		STEP_W32_LOAD_REGISTER(5, BIG),
		STEP_STATIC(w32_static(W32_F_MISC, false)),
		STEP_DYNAMIC(FCLSR_OVERFLOW),
		STEP_STATIC(w32_static(W32_F_FADD, true)),
		STEP_DYNAMIC(dynamic_of_word(1, forming)),
		STEP_STATIC(w32_static(W32_F_MISC, false)),
	};
	const fpu_step_t drain[] = {
		STEP_DYNAMIC(W32_NOP_DYN),
		STEP_IDLE(3),
	};

	if (!RUN_STEPS(context, rig, through_w2))
		return (false);
	for (uint32_t k = 3; k <= forming; k++) {
		if (!fdynamic(context, rig, dynamic_of_word(k, forming)))
			return (false);
	}
	return (RUN_STEPS(context, rig, drain));
}

/*
 * fclsr clears Status in its first cycle, and an arithmetic result
 * updates Status in its fourth [WTL3132 pp. 28, 30]. With M5 and M8 set
 * Status takes each result's bit; 2^127 + 2^127, formed in word w,
 * overflows and sets it in cycle 4, word w + 3. Its dynamic is latched
 * under misc's static, where it names float with no writes, and w loads
 * fadd's static, so no other result lands near it. An fclsr formed at w + 2
 * clears it a cycle before the update, which leaves it set; one formed
 * at w + 4 clears it after. One formed at w + 3 clears it in the cycle
 * of the update: the clear lands after the update and Status ends clear,
 * a reading the data sheet leaves open (wtl3132-same-cycle), which only
 * that fclsr records.
 *
 * Word w + 1, a dynamic word, decides the fadd; w + 2 loads misc's
 * static with Cwen- set, cancelling the instruction w + 1 formed, and
 * forms misc's function from the dynamic latch w + 1 left: fclsr for
 * the first case, fabs with no writes otherwise. The dynamic words after
 * it form fabs with no writes, but for the fclsr.
 */

static void
test_fclsr_beside_status(test_context_t *context)
{
	static const struct {
		uint32_t	forming;	/* fclsr's word: w + forming */
		bool		status;
		bool		same_cycle;
	} cases[] = {
		{ 2, true, false },
		{ 3, false, true },
		{ 4, false, false },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		sprint_rig_t rig;

		if (!open_rig(context, &rig))
			return;
		if (run_fclsr_case(context, &rig, cases[i].forming)) {
			TEST_CHECK(context, ((w32_of(context, &rig, 0).flags &
			    FLAG_STATUS) != 0) == cases[i].status, "an fclsr "
			    "formed at w + %u left Status %s",
			    cases[i].forming, cases[i].status ? "clear" :
			    "set");
			TEST_CHECK(context, sprint_rig_recorded(&rig,
			    CM2_INFERENCE_WTL3132_SAME_CYCLE) ==
			    cases[i].same_cycle, "an fclsr formed at w + %u: "
			    "the wtl3132-same-cycle record", cases[i].forming);
		}
		check_no_stop(context, &rig);
		sprint_rig_close(&rig);
	}
}

/*
 * Whether a WTL3132 section's stages are at their windows' limits at N:
 * result stages due at N and N + 1, the drive stage at N - 1 and the
 * instruction formed at N - 1 pending.
 */
static bool
w32_at_limits(const fpu_control_t *fpu, uint64_t n)
{
	const fpu_drive_t *drive = &fpu->drive[(n - 1) % FPU_DRIVE_STAGES];

	for (uint64_t t = n; t <= n + 1; t++) {
		const fpu_result_t *stage = &fpu->result[t % FPU_RESULT_STAGES];

		if (stage->writes == 0 || stage->clock != t)
			return (false);
	}
	return (drive->valid && drive->clock == n - 1 &&
	    fpu->pending.valid && fpu->pending.clock == n - 1);
}

/*
 * A word that schedules a result and a store in every word it can,
 * which keeps every stage at its window's limit [WTL3132 pp. 16, 22;
 * wtl3132-stall]: each dynamic word decides the instruction the one
 * before formed, R1 + R2 into R3 and temporary 1 with an fstore of R3,
 * whose result is due two words on and whose store's word is on the
 * bus in the next word, where SPRINT's FB write latches it. From the
 * third such word on the stages are at their limits, N being the
 * clocked bundles, and no receive finds its stage taken.
 */
static void
test_stages_at_limits(test_context_t *context)
{
	const fpu_step_t prepare[] = {
		STEP_W32_FMODE(M_RESERVED),
		STEP_W32_LOAD_REGISTER(1, ONE),
		STEP_W32_LOAD_REGISTER(2, TWO),
		STEP_STATIC(w32_static(W32_F_FADD, true)),
	};
	uint32_t filling = W32_DYN(.aadd = 1, .badd = 2, .cadd = 3,
	    .abin = W32_ABIN_B, .dst = W32_DST_T1, .io = W32_IO_FSTORE);
	sprint_control_t control;
	sprint_rig_t rig;

	if (!open_rig(context, &rig))
		return;
	if (!RUN_STEPS(context, &rig, prepare))
		goto out;
	for (uint32_t word = 0; word < 8; word++) {
		uint64_t n;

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
		TEST_CHECK(context, w32_at_limits(&control.fpu, n), "filling "
		    "word %u: the stages are not at their limits at N = %llu",
		    word, (unsigned long long)n);
	}
	if (idle(context, &rig, 2)) {
		wtl3132_node_t fpu = w32_of(context, &rig, 1);

		TEST_CHECK(context, fpu.reg[3] == THREE &&
		    fpu.treg[0] == THREE && node_of(context, &rig, 1).bypass ==
		    THREE, "R3 0x%08x, T1 0x%08x, the stored word 0x%08x",
		    fpu.reg[3], fpu.treg[0], node_of(context, &rig, 1).bypass);
	}
	check_no_stop(context, &rig);
out:
	sprint_rig_close(&rig);
}

/*
 * SPRINT's state as the section and its nodes hold it, each element
 * zeroed before it is read, so that two snapshots compare by bytes.
 */
typedef struct snapshot {
	sprint_control_t	control;
	sprint_node_t		node[NODES];
} snapshot_t;

static bool
take_snapshot(sprint_rig_t *rig, snapshot_t *snapshot)
{
	if (!sprint_rig_control(rig, 0, &snapshot->control))
		return (false);
	for (uint32_t n = 0; n < NODES; n++) {
		if (!sprint_rig_node(rig, n, &snapshot->node[n]))
			return (false);
	}
	return (true);
}

/*
 * A strict machine stops at the first inference a word exercises, and a
 * stopped step changes nothing (design-fpu.md 6.1): the dynamic word
 * that decides the static word's instruction records wtl3132-stall, and
 * SPRINT's and the FPUs' state after the stop is the state before that
 * word: the latches, the pending instruction, the stages and every
 * node's registers.
 */
static void
test_strict_stop(test_context_t *context)
{
	snapshot_t before, after;
	cm2_error_t error;
	sprint_rig_t rig;

	if (!TEST_REQUIRE_STATUS(context, sprint_rig_open_strict_fpu(&rig,
	    NODES * 32, 64, 1, CM2_SPRINT_VERSION_2, CM2_FPU_WTL3132,
	    context->fastpaths, &error), CM2_OK, &error))
		return;
	if (!load_bypass(context, &rig, ONE) ||
	    !fstatic(context, &rig, w32_static(W32_F_FADD, true)))
		goto out;
	TEST_CHECK(context, strcmp(sprint_rig_stop(&rig), "none") == 0,
	    "a static word stopped: %s", sprint_rig_stop(&rig));
	if (!TEST_REQUIRE(context, take_snapshot(&rig, &before),
	    "no state before the word"))
		goto out;
	/* A stopped run's status is not CM2_OK; the stop is what counts. */
	(void)sprint_rig_fpu_word(&rig, SPRINT_RIG_SOP, FB_READ_BYPASS, false,
	    true, W32_DYN(.cadd = 5, .io = W32_IO_FLOAD, .dst = W32_DST_NONE,
	    .abin = W32_ABIN_ZERO), &error);
	TEST_CHECK(context, strcmp(sprint_rig_stop(&rig),
	    "strict-inference") == 0, "the deciding word stopped a strict "
	    "machine by %s", sprint_rig_stop(&rig));
	if (!TEST_REQUIRE(context, take_snapshot(&rig, &after),
	    "no state after the word"))
		goto out;
	TEST_CHECK(context, memcmp(&before.control, &after.control,
	    sizeof(before.control)) == 0, "the stopped word changed the "
	    "section's state");
	for (uint32_t n = 0; n < NODES; n++)
		TEST_CHECK(context, memcmp(&before.node[n], &after.node[n],
		    sizeof(before.node[n])) == 0, "the stopped word changed "
		    "node %u", n);
out:
	sprint_rig_close(&rig);
}

/* --- Random arithmetic against the reference wrapper ------------------ */

#define RANDOM_NODES	64
#define RANDOM_OPS	48
#define RESTORE_EVERY	8	/* operations between save-restore checks */

typedef struct rng {
	uint64_t	state;
} rng_t;

static uint32_t
next_u32(rng_t *rng)
{
	rng->state ^= rng->state << 13;
	rng->state ^= rng->state >> 7;
	rng->state ^= rng->state << 17;
	return ((uint32_t)(rng->state >> 16));
}

/*
 * An operand: mostly normal values near 1, with exponent fields at the
 * edges of the range (0, 1, 2, 253, 254 and 255) mixed in, so lanes fall
 * both inside and outside the fast path's domain.
 */
static uint32_t
random_operand(rng_t *rng)
{
	static const uint32_t edges[] = { 0, 1, 2, 126, 127, 128, 253, 254,
	    255 };
	uint32_t bits = next_u32(rng);
	uint32_t exponent;

	if ((next_u32(rng) & 3) == 0)
		exponent = edges[next_u32(rng) % CM2_NITEMS(edges)];
	else
		exponent = 120 + next_u32(rng) % 16;
	return ((bits & 0x807fffff) | exponent << 23);
}

/* One random instruction: its static, its dynamic and its reference. */
typedef struct random_op {
	const char	*name;
	uint32_t	 f, badd;	/* badd selects a misc function */
	w32_function_t	 function;
	uint32_t	 abin;
	bool		 mbin_c;
} random_op_t;

static const random_op_t random_ops[] = {
	{ "fadd", W32_F_FADD, 2, W32_FADD, W32_ABIN_B, false },
	{ "fsub", W32_F_FSUB, 2, W32_FSUB, W32_ABIN_B, false },
	{ "fsubr", W32_F_FSUBR, 2, W32_FSUBR, W32_ABIN_B, false },
	{ "fmac 0.0", W32_F_FMAC, 2, W32_FMAC, W32_ABIN_ZERO, false },
	{ "fmna 0.0", W32_F_FMNA, 2, W32_FMNA, W32_ABIN_ZERO, false },
	{ "fmns 0.0", W32_F_FMNS, 2, W32_FMNS, W32_ABIN_ZERO, false },
	{ "fmac", W32_F_FMAC, 2, W32_FMAC, W32_ABIN_B, false },
	{ "fmns 2.0", W32_F_FMNS, 2, W32_FMNS, W32_ABIN_TWO, false },
	{ "fabs", W32_F_MISC, W32_MISC_FABS, W32_FABS, W32_ABIN_ZERO, false },
	{ "float", W32_F_MISC, W32_MISC_FLOAT, W32_FLOAT, W32_ABIN_ZERO,
	    false },
	{ "fix", W32_F_MISC, W32_MISC_FIX, W32_FIX, W32_ABIN_ZERO, false },
	{ "flut", W32_F_MISC, W32_MISC_FLUT, W32_FLUT, W32_ABIN_ZERO, false },
};

/* Load each node's own word into register r: memory row, bypass, fload. */
static bool
load_per_node(test_context_t *context, sprint_rig_t *rig, uint32_t r,
    const uint32_t *words)
{
	for (uint32_t n = 0; n < RANDOM_NODES; n++) {
		if (!TEST_REQUIRE(context, sprint_rig_store(rig, n, 3, words[n],
		    0, 0), "store node %u", n))
			return (false);
	}
	if (!sop_at(context, rig,
	    SPRINT_RIG_SOP_FIELDS(.mb_device = SPRINT_RIG_BYPASS), 3, 0))
		return (false);
	return (fload(context, rig, r));
}

/* The lane readings and the inferences that record them (16.2). */
static const struct {
	uint32_t	reading;
	cm2_inference_t	inference;
} lane_readings[] = {
	{ W32_READ_SPECIAL_OPERANDS, CM2_INFERENCE_WTL3132_SPECIAL_OPERANDS },
	{ W32_READ_FUSED_ROUNDING, CM2_INFERENCE_WTL3132_FUSED_ROUNDING },
	{ W32_READ_UNDERFLOW, CM2_INFERENCE_WTL3132_UNDERFLOW },
	{ W32_READ_ZERO_SIGN, CM2_INFERENCE_WTL3132_ZERO_SIGN },
	{ W32_READ_FLOAT_RANGE, CM2_INFERENCE_WTL3132_FLOAT_RANGE },
	{ W32_READ_FIX, CM2_INFERENCE_WTL3132_FIX },
	{ W32_READ_FLUT_TABLE, CM2_INFERENCE_WTL3132_FLUT_TABLE },
};

/*
 * The readings of the instruction an op's static word forms with the
 * dynamic latch it finds, W32_NOP_DYN, which the op's dynamic word decides
 * (wtl3132-stall): R0 and R[fabs] in, ABin 0.0, fabs under a misc
 * static, writing R0 and no flag.
 */
static uint32_t
latched_readings(const random_op_t *op, const wtl3132_node_t *before)
{
	w32_operands_t in;
	w32_outcome_t out;

	bzero(&in, sizeof(in));
	in.a = before->reg[0];
	in.m = before->reg[W32_MISC_FABS];
	in.b_is_zero = true;
	w32_arith(op->f == W32_F_MISC ? W32_FABS : op->function, &in, &out);
	return (out.readings);
}

/*
 * A node's flags after an instruction under Encn with the power-up mode
 * (M1 and M5 clear) [WTL3132 pp. 27-28]: the six arithmetic functions
 * and fabs write Zero and Condition from the result, Status stays clear
 * while M5 is clear, and fix, float and flut leave the flags as they
 * were (wtl3132-monadic-flags).
 */
static uint8_t
flags_after(w32_function_t function, const w32_outcome_t *out,
    uint8_t before)
{
	switch (function) {
	case W32_FIX:
	case W32_FLOAT:
	case W32_FLUT:
		return (before);
	case W32_FSUBR:
	case W32_FSUB:
	case W32_FADD:
	case W32_FMNA:
	case W32_FMNS:
	case W32_FMAC:
	case W32_FABS:
		break;
	}
	return ((uint8_t)((out->zero ? FLAG_ZERO : 0) |
	    (out->condition ? FLAG_CONDITION : 0)));
}

static void
test_random_arithmetic(test_context_t *context)
{
	uint32_t a[RANDOM_NODES], b[RANDOM_NODES];
	uint8_t flags[RANDOM_NODES];
	rng_t rng = { UINT64_C(0x9e3779b97f4a7c15) };
	uint32_t mismatches = 0;
	cm2_error_t error;
	sprint_rig_t rig;

	if (!open_nodes(context, &rig, RANDOM_NODES))
		return;
	bzero(flags, sizeof(flags));
	for (uint32_t i = 0; i < RANDOM_OPS; i++) {
		const random_op_t *op = &random_ops[i % CM2_NITEMS(random_ops)];
		uint32_t readings = 0;

		for (uint32_t n = 0; n < RANDOM_NODES; n++) {
			a[n] = random_operand(&rng);
			b[n] = random_operand(&rng);
		}
		if (!load_per_node(context, &rig, 1, a) ||
		    !load_per_node(context, &rig, 2, b))
			break;
		for (uint32_t n = 0; n < RANDOM_NODES; n++) {
			wtl3132_node_t before = w32_of(context, &rig, n);

			readings |= latched_readings(op, &before);
		}
		/* The two instructions' records alone, from here on. */
		sprint_rig_renew(&rig);
		if (!run_instr(context, &rig, w32_static(op->f, true),
		    W32_DYN(.aadd = 1, .badd = op->badd, .cadd = 3,
		    .abin = op->abin, .dst = W32_DST_NONE,
		    .mbin_c = op->mbin_c, .encn = true), 2))
			break;
		for (uint32_t n = 0; n < RANDOM_NODES; n++) {
			w32_operands_t in;
			w32_outcome_t out;
			wtl3132_node_t got = w32_of(context, &rig, n);

			bzero(&in, sizeof(in));
			in.a = a[n];
			in.m = b[n];
			in.b = op->abin == W32_ABIN_B ? b[n] :
			    op->abin == W32_ABIN_TWO ? TWO : 0;
			in.b_is_zero = op->abin == W32_ABIN_ZERO;
			w32_arith(op->function, &in, &out);
			readings |= out.readings;
			flags[n] = flags_after(op->function, &out, flags[n]);
			if ((got.reg[3] != out.value || got.flags != flags[n]) &&
			    mismatches++ < 4)
				test_fail(context, __FILE__, __LINE__, "%s of "
				    "0x%08x and 0x%08x in node %u gave 0x%08x "
				    "flags 0x%x, the reference 0x%08x flags "
				    "0x%x", op->name, a[n], b[n], n,
				    got.reg[3], got.flags, out.value,
				    flags[n]);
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
		if (i % RESTORE_EVERY == RESTORE_EVERY - 1 &&
		    !TEST_REQUIRE_STATUS(context, sprint_rig_restorable(&rig,
		    &error), CM2_OK, &error))
			break;
	}
	TEST_CHECK(context, mismatches == 0, "%u lanes differed from the "
	    "reference", mismatches);
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * Decode (design-sprint-fpu.md 6.1): on a machine with FPUs a NOP that
 * carries FPU work acts under every setting of sprint-lazy, as the
 * action "fpu", not settle-only, so the section consumes SPRINT's field;
 * without FPU fields it acts only to settle.
 */
static void
test_nop_with_fpu_work(test_context_t *context)
{
	bool lazy = cm2_fastpath_enabled(context->fastpaths,
	    CM2_FASTPATH_SPRINT_LAZY);
	cm2_cycle_fields_t fields;
	array_cycle_t cycle;
	array_stop_t stop;
	sprint_rig_t rig;
	const array_part_cycle_t *slot;

	if (!open_rig(context, &rig))
		return;
	bzero(&fields, sizeof(fields));
	fields.cm_op = 0;
	fields.sprint_op = SPRINT_RIG_NOP;
	fields.fp_dynamic = true;
	fields.fp_instr = W32_NOP_DYN;
	bzero(&cycle, sizeof(cycle));
	bzero(&stop, sizeof(stop));
	array_decode(&rig.machine.params, &fields, &cycle, &stop);
	slot = &cycle.parts.slot[CM2_ARRAY_PART_SPRINT];
	TEST_CHECK(context, slot->acts && !slot->action.settle_only &&
	    strcmp(slot->action.name, "fpu") == 0 &&
	    (cycle.field_parts & (1U << CM2_ARRAY_PART_SPRINT)) != 0,
	    "a NOP with FPU work: acts %d, settle-only %d, name %s, field "
	    "parts 0x%02x", (int)slot->acts, (int)slot->action.settle_only,
	    slot->action.name != NULL ? slot->action.name : "none",
	    cycle.field_parts);

	fields.fp_dynamic = false;
	fields.fp_instr = 0;
	bzero(&cycle, sizeof(cycle));
	array_decode(&rig.machine.params, &fields, &cycle, &stop);
	slot = &cycle.parts.slot[CM2_ARRAY_PART_SPRINT];
	TEST_CHECK(context, slot->acts == !lazy, "a NOP without FPU fields "
	    "acts %d", (int)slot->acts);

	/* Such bundles run: an undriven fload by NOP words alone. */
	if (fstatic(context, &rig, W32_IO_STATIC) &&
	    fdynamic(context, &rig, W32_DYN(.cadd = 1, .io = W32_IO_FLOAD,
	    .dst = W32_DST_NONE, .abin = W32_ABIN_ZERO)) &&
	    fdynamic(context, &rig, W32_NOP_DYN))
		TEST_CHECK(context, w32_of(context, &rig, 0).reg[1] ==
		    0xffffffff, "NOP words left R1 0x%08x",
		    w32_of(context, &rig, 0).reg[1]);
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_load_add_store),
	TEST_CASE(test_stall),
	TEST_CASE(test_load_then_use),
	TEST_CASE(test_temporaries),
	TEST_CASE(test_flags_and_capture),
	TEST_CASE(test_fe_capture_wiring),
	TEST_CASE(test_mode_and_status),
	TEST_CASE(test_sticky_status_restorable),
	TEST_CASE(test_bus_readings),
	TEST_CASE(test_c_bus_and_reserved),
	TEST_CASE(test_input_bypass),
	TEST_CASE(test_output_bypass),
	TEST_CASE(test_internal_bypass),
	TEST_CASE(test_bypass_precedence),
	TEST_CASE(test_floadrc_preempt),
	TEST_CASE(test_monadic_flags),
	TEST_CASE(test_underflow_status),
	TEST_CASE(test_power_up_zero),
	TEST_CASE(test_fclsr_beside_status),
	TEST_CASE(test_stages_at_limits),
	TEST_CASE(test_strict_stop),
	TEST_CASE(test_random_arithmetic),
	TEST_CASE(test_nop_with_fpu_work),
};

int
main(void)
{
	return (test_main("fpu_wtl3132", cases, CM2_NITEMS(cases)));
}

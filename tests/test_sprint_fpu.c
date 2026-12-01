/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The interface between the SPRINT part and the FPU models, under each
 * fast-path set, checked through what each call's place in the receive
 * makes observable:
 *
 * - decode asks the configured model: a WTL3164 status load's dynamic
 *   word declares its stop on a WTL3164 machine and not on a WTL3132
 *   machine or one without FPUs;
 * - settling comes before the word: the first word the part acts in
 *   after words it did not act in finds the results that landed during
 *   them, on both models;
 * - the FPU's outputs come before SPRINT's operation: SPRINT's FB write
 *   latches the store's word the FPU drives in that word, and all ones
 *   the word before; a capture in a WTL3164's issue word takes the lines
 *   as they stood before it, and the next capture the FPEX it raised; a
 *   machine without FPUs drives nothing and its lines read 0;
 * - the FPU word comes after SPRINT's operation and receives the bus it
 *   formed: a load takes all ones when nothing drives the bus, SPRINT's
 *   word when SPRINT's FB read drives it, the FPU's own store's word when
 *   the FPU drives it, and SPRINT's word when both do, on both models;
 * - a stop after an FPU decision discards the whole word, SPRINT's
 *   effects with the FPU's: a strict WTL3132 and a strict WTL3164 stopped
 *   by the inference each model records, and a WTL3164 stopped by a
 *   status load that would leave the modeled timing, each beside a
 *   SPRINT word that changes state; SPRINT's and the FPUs' state after
 *   the stop is the state before the word.
 *
 * Timings come from the data sheets [WTL3132 pp. 16, 22; WTL3164 pp. 18,
 * 20, 71-72] and the boards' rules the models implement (wtl3132-stall),
 * each cited where it is used; the float bus's readings are
 * float-bus-undriven-ones and float-bus-conflict.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/inference.h>

#include "array/array_impl.h"
#include "sprint/sprint_impl.h"
#include "support/fpu_steps.h"
#include "support/fpu_words.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define NODES		2

#define ONE		UINT32_C(0x3f800000)
#define TWO		UINT32_C(0x40000000)
#define THREE		UINT32_C(0x40400000)

/* What SPRINT's bypass holds before a word whose FB write a test reads. */
#define STALE		UINT32_C(0xdeadbeef)
/* The word SPRINT's FB read drives beside an FPU load. */
#define SPRINT_WORD	UINT32_C(0x12345678)

/* The reserved bits a WTL3132 mode keeps set [WTL3132 pp. 37-38]. */
#define W32_MODE_RESERVED	0x0480

/* An SOP that captures the status lines and advances the pointer. */
#define CAPTURE_NEXT	SPRINT_RIG_SOP_FIELDS(.sb_write = 1,		\
			    .sb_pc = SPRINT_RIG_PC_ADD)

/* --- Machines and words ------------------------------------------------ */

static bool
open_model(test_context_t *context, sprint_rig_t *rig, cm2_fpu_t fpu,
    bool strict)
{
	cm2_error_t error;
	cm2_status_t status;

	if (strict)
		status = sprint_rig_open_strict_fpu(rig, NODES * 32, 64, 1,
		    CM2_SPRINT_VERSION_2, fpu, context->fastpaths, &error);
	else
		status = sprint_rig_open_fpu(rig, NODES * 32, 64, 1,
		    CM2_SPRINT_VERSION_2, fpu, context->fastpaths, &error);
	return (TEST_REQUIRE_STATUS(context, status, CM2_OK, &error));
}

/* A WTL3164 machine after cold boot's three status loads. */
static bool
open_w64(test_context_t *context, sprint_rig_t *rig)
{
	if (!open_model(context, rig, CM2_FPU_WTL3164, false))
		return (false);
	if (w64_cold_boot(context, rig))
		return (true);
	sprint_rig_close(rig);
	return (false);
}

/*
 * WTL3132 dynamic words [WTL3132 pp. 16, 22; wtl3132-stall]: the
 * instruction a dynamic word forms executes when the next word is
 * dynamic, so each transfer below is followed by W32_NOP_DYN. An fload
 * takes the bus of its forming word; an fstore's word is on the bus two
 * words after its forming word.
 */
static uint32_t
w32_dyn_fload(uint32_t r)
{
	return (W32_DYN(.cadd = r, .io = W32_IO_FLOAD, .dst = W32_DST_NONE,
	    .abin = W32_ABIN_ZERO));
}

static uint32_t
w32_dyn_fstore(uint32_t r)
{
	return (W32_DYN(.cadd = r, .io = W32_IO_FSTORE, .dst = W32_DST_NONE,
	    .abin = W32_ABIN_ZERO));
}

/*
 * WTL3164 dynamic words [WTL3164 pp. 18-20]: in I/O mode 8 a load takes
 * the bus in its own word; a store's word is on the bus two words after
 * its dynamic. Under the MONADIC NOP static, W64_DYN_NOP issues nothing.
 */
#define W64_DYN_NOP	w64_dynamic(0, 0, 0, W64_G_NOP, W64_X_NONE)

static uint32_t
w64_dyn_load_high(uint32_t r)
{
	return (w64_dynamic(0, r, 0, W64_G_NOP, W64_X_REG_HIGH));
}

static uint32_t
w64_dyn_store_high(uint32_t r)
{
	return (w64_dynamic(0, r, 0, W64_G_NOP, W64_X_STORE_HIGH));
}

/* --- Decode ------------------------------------------------------------ */

/*
 * Decode asks the configured model whether a dynamic word may stop: the
 * same STATUS-LOAD dynamic word declares part-unmodeled on a WTL3164
 * machine, whose model may raise it for a timing load, and on no other
 * machine; a WTL3164 dynamic word that loads nothing declares nothing.
 */
static void
test_decode_asks_model(test_context_t *context)
{
	const struct {
		cm2_fpu_t	 fpu;
		uint32_t	 fp_instr;
		bool		 declares;
		const char	*what;
	} cases[] = {
		{ CM2_FPU_WTL3164, w64_dynamic(0, 0, 0, W64_G_STATUS_LOAD,
		    W64_X_NONE), true, "a WTL3164's status load" },
		{ CM2_FPU_WTL3164, w64_dynamic(1, 2, 3, W64_G_NOP,
		    W64_X_REG_LOW), false, "a WTL3164's register load" },
		{ CM2_FPU_WTL3132, w64_dynamic(0, 0, 0, W64_G_STATUS_LOAD,
		    W64_X_NONE), false, "the same word on a WTL3132" },
		{ CM2_FPU_NONE, w64_dynamic(0, 0, 0, W64_G_STATUS_LOAD,
		    W64_X_NONE), false, "the same word without FPUs" },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_cycle_fields_t fields;
		array_cycle_t cycle;
		array_stop_t stop;
		const array_part_cycle_t *slot;
		sprint_rig_t rig;
		bool declares;

		if (!open_model(context, &rig, cases[i].fpu, false))
			return;
		bzero(&fields, sizeof(fields));
		fields.sprint_op = SPRINT_RIG_NOP;
		fields.fp_dynamic = true;
		fields.fp_instr = cases[i].fp_instr;
		bzero(&cycle, sizeof(cycle));
		bzero(&stop, sizeof(stop));
		array_decode(&rig.machine.params, &fields, &cycle, &stop);
		slot = &cycle.parts.slot[CM2_ARRAY_PART_SPRINT];
		declares = (slot->action.stops &
		    (1U << ARRAY_STOP_PART_UNMODELED)) != 0;
		TEST_CHECK(context, declares == cases[i].declares, "%s: "
		    "declares part-unmodeled %d, expected %d", cases[i].what,
		    (int)declares, (int)cases[i].declares);
		sprint_rig_close(&rig);
	}
}

/* --- Settling ---------------------------------------------------------- */

/*
 * The first word the part acts in after words it did not act in settles
 * before it acts, so it finds the results that landed during them.
 * Under sprint-lazy the idle words below are words the part does not
 * act in; without it they settle as they pass, which the expectation
 * does not depend on. In each sequence the store's own word, which
 * reads the sum's register, is that first word: everything else the
 * store needs, the stale bypass and the store's static, comes before
 * the idle words. A part that settled after its word would store the
 * register's old value, 0.
 *
 * On a WTL3132, 1.0 + 2.0 formed in w and decided in w + 1 lands at the
 * end of w + 3 [WTL3132 p. 16]; the fstore of the sum formed in w + 7,
 * after four idle words, reads it there and its word is latched in
 * w + 9 [WTL3132 p. 22].
 */
static void
settle_before_word_w32(test_context_t *context)
{
	const fpu_step_t steps[] = {
		STEP_W32_LOAD_REGISTER(1, ONE),
		STEP_W32_LOAD_REGISTER(2, TWO),
		STEP_LOAD_BYPASS(STALE),
		STEP_STATIC(w32_static(W32_F_FADD, true)),
		STEP_DYNAMIC(W32_DYN(.aadd = 1, .badd = 2, .cadd = 3,
		    .abin = W32_ABIN_B, .dst = W32_DST_NONE)),
		STEP_DYNAMIC(W32_NOP_DYN),
		STEP_STATIC(W32_IO_STATIC),
		STEP_IDLE(4),
		STEP_DYNAMIC(w32_dyn_fstore(3)),
		STEP_DYNAMIC(W32_NOP_DYN),
		STEP_SOP(FB_WRITE_BYPASS),
	};
	sprint_rig_t rig;

	if (!open_model(context, &rig, CM2_FPU_WTL3132, false))
		return;
	if (RUN_STEPS(context, &rig, steps))
		TEST_CHECK(context, node_of(context, &rig, 1).bypass == THREE,
		    "WTL3132: the store after idle words carried 0x%08x",
		    node_of(context, &rig, 1).bypass);
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/*
 * On a WTL3164, 1.0 + 2.0 issued in w lands at the end of w + 2; the
 * store of R5's high half issued in w + 5, after three idle words, reads
 * it there, and its word is on the bus in w + 7 [WTL3164 pp. 18, 20].
 */
static void
settle_before_word_w64(test_context_t *context)
{
	const fpu_step_t steps[] = {
		STEP_W64_LOAD_HIGH(1, ONE),
		STEP_W64_LOAD_HIGH(2, TWO),
		STEP_LOAD_BYPASS(STALE),
		STEP_STATIC(w64_static(W64_F_FADDSUB, true, true, false,
		    false)),
		STEP_DYNAMIC(w64_dynamic(1, 0, 5, 2, W64_X_NONE)),
		STEP_STATIC(W64_MONADIC_NOP),
		STEP_IDLE(3),
		STEP_DYNAMIC(w64_dyn_store_high(5)),
		STEP_IDLE(1),
		STEP_SOP(FB_WRITE_BYPASS),
	};
	sprint_rig_t rig;

	if (!open_w64(context, &rig))
		return;
	if (RUN_STEPS(context, &rig, steps))
		TEST_CHECK(context, node_of(context, &rig, 1).bypass == THREE,
		    "WTL3164: the store after idle words carried 0x%08x",
		    node_of(context, &rig, 1).bypass);
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

static void
test_settle_before_word(test_context_t *context)
{
	settle_before_word_w32(context);
	settle_before_word_w64(context);
}

/* --- The FPU's outputs before SPRINT's operation ----------------------- */

/*
 * SPRINT's FB write latches what the FPU drives in its own word: all
 * ones in the word after a store's forming or issue word, when no store
 * drives the bus, and the store's word in the word after that. Each
 * model stores 3.0 from R3 [WTL3132 p. 22; WTL3164 pp. 18, 20].
 */
static void
test_fb_write_takes_drive(test_context_t *context)
{
	const fpu_step_t w32_store[] = {
		STEP_W32_LOAD_REGISTER(3, THREE),
		STEP_LOAD_BYPASS(STALE),
		STEP_STATIC(W32_IO_STATIC),
		STEP_DYNAMIC(w32_dyn_fstore(3)),
		STEP_DYNAMIC_BESIDE(SPRINT_RIG_SOP, FB_WRITE_BYPASS,
		    W32_NOP_DYN),
	};
	const fpu_step_t w64_store[] = {
		STEP_W64_LOAD_HIGH(3, THREE),
		STEP_LOAD_BYPASS(STALE),
		STEP_STATIC(W64_MONADIC_NOP),
		STEP_DYNAMIC(w64_dyn_store_high(3)),
		STEP_SOP(FB_WRITE_BYPASS),
	};
	sprint_rig_t rig;

	if (!open_model(context, &rig, CM2_FPU_WTL3132, false))
		return;
	if (RUN_STEPS(context, &rig, w32_store)) {
		TEST_CHECK(context, node_of(context, &rig, 0).bypass ==
		    UINT32_MAX, "WTL3132: the FB write before the store's word "
		    "latched 0x%08x", node_of(context, &rig, 0).bypass);
		if (sop(context, &rig, FB_WRITE_BYPASS))
			TEST_CHECK(context, node_of(context, &rig, 0).bypass ==
			    THREE, "WTL3132: the FB write in the store's word "
			    "latched 0x%08x", node_of(context, &rig, 0).bypass);
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);

	if (!open_w64(context, &rig))
		return;
	if (RUN_STEPS(context, &rig, w64_store)) {
		TEST_CHECK(context, node_of(context, &rig, 0).bypass ==
		    UINT32_MAX, "WTL3164: the FB write before the store's word "
		    "latched 0x%08x", node_of(context, &rig, 0).bypass);
		if (sop(context, &rig, FB_WRITE_BYPASS))
			TEST_CHECK(context, node_of(context, &rig, 0).bypass ==
			    THREE, "WTL3164: the FB write in the store's word "
			    "latched 0x%08x", node_of(context, &rig, 0).bypass);
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/* Node n's captured line j at capture p: bit p of slice j. */
static uint32_t
captured(test_context_t *context, sprint_rig_t *rig, uint32_t n, uint32_t j,
    uint32_t p)
{
	return ((node_of(context, rig, n).slices[j] >> p) & 1);
}

/*
 * A capture takes the lines as they stood at the end of the word
 * before. Cold boot enables division by zero, and 1.0 / +0 raises FPEX
 * at the end of its issue word w [WTL3164 pp. 71-72]: a capture beside
 * the issue, in w, takes line 0 clear and the capture in w + 1 takes it
 * set. The lines a receive gives SPRINT are read from the settled state,
 * which the word's own FPU work does not change, so the first capture
 * pins their timing; the second pins the read's place in the receive,
 * since lines read after SPRINT's operation would reach only the next
 * word's capture, and the capture in w + 1 would take them clear.
 * Without FPUs a store field drives nothing, so an FB write two words
 * later latches all ones, and a capture beside an FPU field takes 0 on
 * every line (fpu-absent-inputs).
 */
static void
test_capture_takes_lines_before(test_context_t *context)
{
	const fpu_step_t divide[] = {
		STEP_W64_LOAD_HIGH(1, ONE),
		STEP_W64_LOAD_HIGH(2, 0),
		STEP_STATIC(w64_static(W64_F_FDIV, false, false, true, true)),
		STEP_DYNAMIC_BESIDE(SPRINT_RIG_SOP, CAPTURE_NEXT,
		    w64_dynamic(1, 0, 3, 2, W64_X_NONE)),
		STEP_SOP(CAPTURE_NEXT),
	};
	const fpu_step_t absent[] = {
		STEP_LOAD_BYPASS(STALE),
		STEP_STATIC(W64_MONADIC_NOP),
		STEP_DYNAMIC_BESIDE(SPRINT_RIG_SOP, CAPTURE_NEXT,
		    w64_dyn_store_high(3)),
		STEP_IDLE(1),
		STEP_SOP(FB_WRITE_BYPASS),
	};
	sprint_rig_t rig;

	if (!open_w64(context, &rig))
		return;
	if (RUN_STEPS(context, &rig, divide))
		TEST_CHECK(context, captured(context, &rig, 0, 0, 0) == 0 &&
		    captured(context, &rig, 0, 0, 1) == 1, "FPEX captured in "
		    "the issue word %u and the next %u", captured(context, &rig,
		    0, 0, 0), captured(context, &rig, 0, 0, 1));
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);

	if (!open_model(context, &rig, CM2_FPU_NONE, false))
		return;
	if (RUN_STEPS(context, &rig, absent)) {
		sprint_node_t node = node_of(context, &rig, 0);
		uint32_t lines = 0;

		for (uint32_t j = 0; j < CM2_NITEMS(node.slices); j++)
			lines |= node.slices[j] & 1;
		TEST_CHECK(context, node.bypass == UINT32_MAX && lines == 0,
		    "without FPUs: the FB write latched 0x%08x, the capture "
		    "took a line set %u", node.bypass, lines);
	}
	check_no_stop(context, &rig);
	sprint_rig_close(&rig);
}

/* --- The FPU word after SPRINT's operation ----------------------------- */

/* Who drives the float bus in the word of an FPU load. */
typedef enum bus_drivers {
	DRIVERS_NONE,
	DRIVERS_SPRINT,
	DRIVERS_FPU,
	DRIVERS_BOTH,
	DRIVERS_COUNT
} bus_drivers_t;

static const char *const driver_names[DRIVERS_COUNT] = {
	"no driver", "SPRINT", "the FPU", "both"
};

static bool
fpu_drives(bus_drivers_t drivers)
{
	return (drivers == DRIVERS_FPU || drivers == DRIVERS_BOTH);
}

static bool
sprint_drives(bus_drivers_t drivers)
{
	return (drivers == DRIVERS_SPRINT || drivers == DRIVERS_BOTH);
}

/* The SPRINT operation beside the load: an FB read of the bypass or none. */
static uint32_t
sprint_op_beside_load(bus_drivers_t drivers)
{
	return (sprint_drives(drivers) ? SPRINT_RIG_SOP : SPRINT_RIG_NOP);
}

static uint32_t
sprint_instr_beside_load(bus_drivers_t drivers)
{
	return (sprint_drives(drivers) ? FB_READ_BYPASS : 0);
}

/* The word a load takes, and the reading it records, by its drivers. */
static uint32_t
loaded_word(bus_drivers_t drivers)
{
	switch (drivers) {
	case DRIVERS_NONE:
		return (UINT32_MAX);
	case DRIVERS_FPU:
		return (THREE);
	case DRIVERS_SPRINT:
	case DRIVERS_BOTH:
	case DRIVERS_COUNT:
		break;
	}
	return (SPRINT_WORD);
}

static void
check_loaded(test_context_t *context, sprint_rig_t *rig, const char *model,
    bus_drivers_t drivers, uint32_t loaded)
{
	bool undriven = sprint_rig_recorded(rig,
	    CM2_INFERENCE_FLOAT_BUS_UNDRIVEN_ONES);
	bool conflict = sprint_rig_recorded(rig,
	    CM2_INFERENCE_FLOAT_BUS_CONFLICT);

	TEST_CHECK(context, loaded == loaded_word(drivers) &&
	    undriven == (drivers == DRIVERS_NONE) &&
	    conflict == (drivers == DRIVERS_BOTH), "%s, %s on the bus: "
	    "loaded 0x%08x, expected 0x%08x; undriven-ones %d, conflict %d",
	    model, driver_names[drivers], loaded, loaded_word(drivers),
	    (int)undriven, (int)conflict);
	check_no_stop(context, rig);
}

/*
 * A WTL3132 store of R3 formed in w drives the bus in w + 2, where R7's
 * fload forms; with no store, the word in w forms nothing.
 */
static void
word_takes_bus_w32(test_context_t *context, bus_drivers_t drivers)
{
	uint32_t store = fpu_drives(drivers) ? w32_dyn_fstore(3) : W32_NOP_DYN;
	const fpu_step_t setup[] = {
		STEP_W32_LOAD_REGISTER(3, THREE),
		STEP_LOAD_BYPASS(SPRINT_WORD),
	};
	const fpu_step_t steps[] = {
		STEP_STATIC(W32_IO_STATIC),
		STEP_DYNAMIC(store),
		STEP_DYNAMIC(W32_NOP_DYN),
		STEP_DYNAMIC_BESIDE(sprint_op_beside_load(drivers),
		    sprint_instr_beside_load(drivers), w32_dyn_fload(7)),
		STEP_DYNAMIC(W32_NOP_DYN),
	};
	sprint_rig_t rig;

	if (!open_model(context, &rig, CM2_FPU_WTL3132, false))
		return;
	if (!RUN_STEPS(context, &rig, setup))
		goto out;
	sprint_rig_renew(&rig);
	if (RUN_STEPS(context, &rig, steps))
		check_loaded(context, &rig, "WTL3132", drivers,
		    node_of(context, &rig, 1).wtl3132[0].reg[7]);
out:
	sprint_rig_close(&rig);
}

/*
 * A WTL3164 store of R3's high half issued in w drives the bus in w + 2,
 * where R7's high half loads; with no store, the word in w issues
 * nothing.
 */
static void
word_takes_bus_w64(test_context_t *context, bus_drivers_t drivers)
{
	uint32_t store = fpu_drives(drivers) ? w64_dyn_store_high(3) :
	    W64_DYN_NOP;
	const fpu_step_t setup[] = {
		STEP_W64_LOAD_HIGH(3, THREE),
		STEP_LOAD_BYPASS(SPRINT_WORD),
	};
	const fpu_step_t steps[] = {
		STEP_STATIC(W64_MONADIC_NOP),
		STEP_DYNAMIC(store),
		STEP_IDLE(1),
		STEP_DYNAMIC_BESIDE(sprint_op_beside_load(drivers),
		    sprint_instr_beside_load(drivers), w64_dyn_load_high(7)),
	};
	sprint_rig_t rig;
	uint64_t r7;

	if (!open_w64(context, &rig))
		return;
	if (!RUN_STEPS(context, &rig, setup))
		goto out;
	sprint_rig_renew(&rig);
	if (!RUN_STEPS(context, &rig, steps))
		goto out;
	r7 = node_of(context, &rig, 1).wtl3164[0].reg[7];
	check_loaded(context, &rig, "WTL3164", drivers, (uint32_t)(r7 >> 32));
out:
	sprint_rig_close(&rig);
}

/*
 * The FPU word receives the bus SPRINT's operation formed. Each model
 * loads R7 in the word in which a store of R3, 3.0, is on the bus or not,
 * beside SPRINT's FB read of SPRINT_WORD or not, on a rig renewed after
 * setting R3 so that the record holds the load's readings alone.
 */
static void
test_word_takes_bus(test_context_t *context)
{
	for (uint32_t d = 0; d < DRIVERS_COUNT; d++) {
		word_takes_bus_w32(context, (bus_drivers_t)d);
		word_takes_bus_w64(context, (bus_drivers_t)d);
	}
}

/* --- A stop after an FPU decision -------------------------------------- */

/*
 * SPRINT's state as the section and its nodes hold it, each element
 * zeroed before it is read, so that two snapshots compare by bytes.
 */
typedef struct snapshot {
	sprint_control_t	control;
	sprint_node_t		node[NODES];
} snapshot_t;

static bool
take_snapshot(test_context_t *context, sprint_rig_t *rig,
    snapshot_t *snapshot)
{
	bzero(snapshot, sizeof(*snapshot));
	if (!TEST_REQUIRE(context, sprint_rig_control(rig, 0,
	    &snapshot->control), "the section is unreadable"))
		return (false);
	for (uint32_t n = 0; n < NODES; n++) {
		if (!TEST_REQUIRE(context, sprint_rig_node(rig, n,
		    &snapshot->node[n]), "node %u is unreadable", n))
			return (false);
	}
	return (true);
}

/* What stops a word: the stop's reason, and for a strict stop its entry. */
typedef struct expected_stop {
	const char	*reason;
	cm2_inference_t	 inference;
} expected_stop_t;

/*
 * Run the stopping word and require the stop expected and the part's
 * state as it was before the word.
 */
static void
check_stopped_word(test_context_t *context, sprint_rig_t *rig,
    const char *what, const fpu_step_t *word, expected_stop_t expected)
{
	snapshot_t before, after;
	cm2_error_t error;

	if (!take_snapshot(context, rig, &before))
		return;
	/* A stopped run's status is not CM2_OK; the stop is what counts. */
	(void)sprint_rig_fpu_word(rig, word->op, word->instr, word->ld_stat,
	    word->dynamic, word->fp, &error);
	TEST_CHECK(context, strcmp(sprint_rig_stop(rig), expected.reason) ==
	    0 && sprint_rig_stop_inference(rig) == expected.inference,
	    "%s: stopped by %s (inference %d) at %s, expected %s (inference "
	    "%d)", what, sprint_rig_stop(rig),
	    (int)sprint_rig_stop_inference(rig), sprint_rig_stop_action(rig),
	    expected.reason, (int)expected.inference);
	if (!take_snapshot(context, rig, &after))
		return;
	TEST_CHECK(context, bcmp(&before.control, &after.control,
	    sizeof(before.control)) == 0, "%s: the stopped word changed the "
	    "section's state", what);
	for (uint32_t n = 0; n < NODES; n++)
		TEST_CHECK(context, bcmp(&before.node[n], &after.node[n],
		    sizeof(before.node[n])) == 0,
		    "%s: the stopped word changed node %u", what, n);
}

/*
 * A strict copy of a rig set up leniently, so that the first inference
 * the next word exercises is the one that stops it: on a strict machine
 * from power-up the set-up's own words would stop first, on the readings
 * of unwritten state the model records.
 */
static bool
strict_copy(test_context_t *context, sprint_rig_t *prepared,
    sprint_rig_t *strict)
{
	cm2_error_t error;
	cm2_status_t status;

	status = sprint_rig_copy_strict(prepared, strict, &error);
	sprint_rig_close(prepared);
	return (TEST_REQUIRE_STATUS(context, status, CM2_OK, &error));
}

/*
 * A strict WTL3132 whose next dynamic word decides an fadd that reads
 * only written state: the mode set, R0 and R1 loaded, and fadd's static,
 * whose word forms R0 + 0.0 from the dynamic latch W32_NOP_DYN left.
 */
static bool
open_strict_w32(test_context_t *context, sprint_rig_t *rig)
{
	const fpu_step_t setup[] = {
		STEP_W32_FMODE(W32_MODE_RESERVED),
		STEP_W32_LOAD_REGISTER(0, ONE),
		STEP_W32_LOAD_REGISTER(1, ONE),
		STEP_STATIC(w32_static(W32_F_FADD, true)),
	};
	sprint_rig_t prepared;

	if (!open_model(context, &prepared, CM2_FPU_WTL3132, false))
		return (false);
	if (!RUN_STEPS(context, &prepared, setup)) {
		sprint_rig_close(&prepared);
		return (false);
	}
	return (strict_copy(context, &prepared, rig));
}

/*
 * A strict WTL3164 after cold boot's status loads, with the MONADIC
 * static naming SR1, which they wrote, latched.
 */
static bool
open_strict_w64(test_context_t *context, sprint_rig_t *rig)
{
	sprint_rig_t prepared;

	if (!open_w64(context, &prepared))
		return (false);
	if (!fstatic(context, &prepared, w64_status_static(1))) {
		sprint_rig_close(&prepared);
		return (false);
	}
	return (strict_copy(context, &prepared, rig));
}

/*
 * A stop the FPU word raises discards the word's effects, SPRINT's
 * included, since commit installs both and discard drops both. Each
 * stopping word carries a SPRINT operation that would change SPRINT's
 * state: on the strict machines an LBL of the bypass's low half, which
 * reads nothing whose reading could stop the word first, and beside the
 * timing load an FB read with a capture that advances the status
 * pointer.
 * - A strict WTL3132: the dynamic word that decides an fadd records
 *   wtl3132-stall, the rule by which it executes.
 * - A strict WTL3164: a status store records wtl3164-status-store.
 * - A WTL3164: a status load of SR0 with bit 3 set selects a timing the
 *   model does not model, a part-unmodeled stop.
 */
static void
test_stop_after_decision(test_context_t *context)
{
	const fpu_step_t w32_decide = STEP_DYNAMIC_BESIDE(SPRINT_RIG_LBL,
	    0x1234, W32_DYN(.aadd = 1, .badd = 1, .cadd = 5,
	    .abin = W32_ABIN_B, .dst = W32_DST_T1));
	const fpu_step_t w64_status_store = STEP_DYNAMIC_BESIDE(
	    SPRINT_RIG_LBL, 0x1234, w64_dynamic(0, 0, 0, W64_G_STATUS_STORE,
	    W64_X_NONE));
	const fpu_step_t w64_timing_load = STEP_DYNAMIC_BESIDE(SPRINT_RIG_SOP,
	    SPRINT_RIG_SOP_FIELDS(.fb_read = 1, .fb_device = SPRINT_RIG_BYPASS,
	    .sb_write = 1, .sb_pc = SPRINT_RIG_PC_ADD), w64_dynamic(0, 0, 0,
	    W64_G_STATUS_LOAD, W64_X_NONE));
	const expected_stop_t w32_stall = {
		"strict-inference", CM2_INFERENCE_WTL3132_STALL
	};
	const expected_stop_t w64_store_reading = {
		"strict-inference", CM2_INFERENCE_WTL3164_STATUS_STORE
	};
	const expected_stop_t unmodeled = {
		"part-unmodeled", CM2_INFERENCE_NONE
	};
	const fpu_step_t timing_setup[] = {
		STEP_LOAD_BYPASS(UINT32_C(0x09) << 24),
		STEP_STATIC(w64_status_static(0)),
	};
	sprint_rig_t rig;

	if (open_strict_w32(context, &rig)) {
		check_stopped_word(context, &rig, "a strict WTL3132",
		    &w32_decide, w32_stall);
		sprint_rig_close(&rig);
	}

	if (open_strict_w64(context, &rig)) {
		check_stopped_word(context, &rig, "a strict WTL3164",
		    &w64_status_store, w64_store_reading);
		sprint_rig_close(&rig);
	}

	if (!open_w64(context, &rig))
		return;
	if (RUN_STEPS(context, &rig, timing_setup))
		check_stopped_word(context, &rig, "a WTL3164 timing load",
		    &w64_timing_load, unmodeled);
	sprint_rig_close(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_decode_asks_model),
	TEST_CASE(test_settle_before_word),
	TEST_CASE(test_fb_write_takes_drive),
	TEST_CASE(test_capture_takes_lines_before),
	TEST_CASE(test_word_takes_bus),
	TEST_CASE(test_stop_after_decision),
};

int
main(void)
{
	return (test_main("sprint_fpu", cases, CM2_NITEMS(cases)));
}

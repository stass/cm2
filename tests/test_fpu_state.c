/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FPU models' state and decode-time answers, for the WTL3132 and the
 * WTL3164 beside the SPRINT part:
 *
 * - fpu_may_stop() on every static and every dynamic field value of each
 *   FPU type: only a WTL3164's dynamic words may stop, and some of its
 *   status and code register loads do. The function takes the fields
 *   and the configuration and no model state, so decode's answer cannot
 *   depend on the state by construction;
 * - fpu_check_state() against each relation it checks, each broken once
 *   in a state a run reached, its diagnostic naming the relation;
 * - every stage at either edge of its canonical window, reached by a run
 *   that schedules a result and a store in every word: the state
 *   restores, and the restored copy runs on as the run that reached it
 *   does; one clock past each edge, at a position its clock does not
 *   select, with a third long operation or with a value in a free slot it
 *   is refused;
 * - a range built with a taken stage, on which fpu_word() fails the step
 *   with an internal error and leaves the state it was given untouched;
 * - fpu_describe() on every static and on every value of each dynamic
 *   field of each model, ASCII and truncated as snprintf() truncates.
 *
 * The canonical window of a stage is the set of clocks it can hold in
 * the state settled to N, the section's count of clocked bundles: a
 * result due two words after its acting word holds N or N + 1; a
 * WTL3132 store's word, on the bus in the word after its acting word,
 * N - 1; a WTL3164 store's word, on the bus two words after, N - 1 or N;
 * a WTL3164 divide or square root, due 10 to 30 words after its issue,
 * N to N + 29 [WTL3132 pp. 16, 22; WTL3164 pp. 45, 60;
 * wtl3164-divide-timing].
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "array/array_impl.h"
#include "fpu/fpu.h"
#include "fpu/fpu_impl.h"
#include "fpu/fpu_state.h"
#include "sprint/sprint_impl.h"
#include "support/fpu_steps.h"
#include "support/fpu_words.h"
#include "support/sprint_rig.h"

#include "harness.h"

#define NODES		2

/* Single-precision constants. */
#define ONE		UINT32_C(0x3f800000)
#define TWO		UINT32_C(0x40000000)

/* The reserved mode bits a WTL3132 mode keeps set [WTL3132 pp. 37-38]. */
#define W32_MODE_RESERVED	0x0480

/* --- Words through the rig ---------------------------------------------- */

static bool
open_model(test_context_t *context, sprint_rig_t *rig, cm2_fpu_t fpu)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, sprint_rig_open_fpu(rig,
	    NODES * 32, 64, 1, CM2_SPRINT_VERSION_2, fpu, context->fastpaths,
	    &error), CM2_OK, &error));
}

/*
 * The WTL3132 word that fills every stage it can: R1 + R2 into R3 and
 * temporary 1 under Encn, and an fstore of R3. Each such dynamic word
 * decides the instruction the one before formed, which schedules a
 * result two words on and a store's word in the deciding word itself
 * [WTL3132 pp. 16, 22, 28; wtl3132-stall], so after a run of them
 * the result stages hold N and N + 1 and the drive stage N - 1.
 */
#define W32_FILLING							\
	W32_DYN(.aadd = 1, .badd = 2, .cadd = 3, .abin = W32_ABIN_B,	\
	    .dst = W32_DST_T1, .io = W32_IO_FSTORE, .encn = true)

/* A WTL3132 machine with a mode, R1 = 1.0, R2 = 2.0 and fadd's static. */
static bool
w32_prepare(test_context_t *context, sprint_rig_t *rig)
{
	const fpu_step_t steps[] = {
		STEP_W32_FMODE(W32_MODE_RESERVED),
		STEP_W32_LOAD_REGISTER(1, ONE),
		STEP_W32_LOAD_REGISTER(2, TWO),
		STEP_STATIC(w32_static(W32_F_FADD, true)),
	};

	return (RUN_STEPS(context, rig, steps));
}

/* FADD of R1 and R2 [WTL3164 p. 111; basics.lisp]. */
#define W64_FADD	W64_STATIC(W64_F_FADDSUB, true, true, false, false)
/* FDIV of R[AADDR] by R[BADDR] [WTL3164 p. 114; basics.lisp]. */
#define W64_FDIV	W64_STATIC(W64_F_FDIV, false, false, true, true)
/* MONADIC, every select clear: BADDR 4 is DFSQRT [WTL3164 p. 154]. */
#define W64_MONADIC	W64_STATIC(W64_F_MONADIC, false, false, false, false)
/* DFSQRT with MAIN set, of R[AADDR] rather than X [WTL3164 p. 138]. */
#define W64_DFSQRT	W64_STATIC(W64_F_MONADIC, false, false, true, false)
/* 4.0 and 2.0 in double precision, a square root and its root. */
#define DOUBLE_FOUR	UINT64_C(0x4010000000000000)
#define DOUBLE_TWO	UINT64_C(0x4000000000000000)

/*
 * The WTL3164 word that fills every stage it can under FADD's static:
 * R1 + R2 into R5, landing two words on, and a store of R6's high half,
 * on the bus two words on [WTL3164 pp. 45, 111; NS32580 p. 21]. After a
 * run of them the result stages hold N and N + 1 and the drive stages
 * N - 1 and N.
 */
#define W64_FILLING	w64_dynamic(1, 6, 5, 2, W64_X_STORE_HIGH)

/* A WTL3164 machine after cold boot's status loads, R1, R2 and R6. */
static bool
w64_prepare(test_context_t *context, sprint_rig_t *rig)
{
	const fpu_step_t steps[] = {
		STEP_W64_COLD_BOOT,
		STEP_W64_LOAD_HIGH(1, ONE),
		STEP_W64_LOAD_HIGH(2, TWO),
		STEP_W64_LOAD_HIGH(6, TWO),
	};

	return (RUN_STEPS(context, rig, steps));
}

/* FADD's static and four filling words. */
static bool
w64_filling(test_context_t *context, sprint_rig_t *rig)
{
	const fpu_step_t steps[] = {
		STEP_STATIC(W64_FADD),
		STEP_DYNAMIC_TIMES(W64_FILLING, 4),
	};

	return (RUN_STEPS(context, rig, steps));
}

/*
 * DFSQRT of 4.0, loaded into R3, into R7, landing 30 words after its
 * issue word.
 */
static bool
w64_square_root(test_context_t *context, sprint_rig_t *rig)
{
	const fpu_step_t steps[] = {
		STEP_W64_LOAD_HIGH(3, (uint32_t)(DOUBLE_FOUR >> 32)),
		STEP_STATIC(W64_DFSQRT),
		STEP_DYNAMIC(w64_dynamic(3, 0, 7, W64_G_MUL0, W64_X_NONE)),
	};

	return (RUN_STEPS(context, rig, steps));
}

/* Whether node 0's R7 holds 2.0, the square root's result. */
static void
expect_root_landed(test_context_t *context, sprint_rig_t *rig,
    const char *what)
{
	sprint_node_t node;

	if (!TEST_REQUIRE(context, sprint_rig_node(rig, 0, &node),
	    "%s: node 0 is unreadable", what))
		return;
	TEST_CHECK(context, node.wtl3164[0].reg[7] == DOUBLE_TWO, "%s: R7 "
	    "holds 0x%016llx, not the square root of 4.0", what,
	    (unsigned long long)node.wtl3164[0].reg[7]);
}

/*
 * The dynamic of FDIV of R1 by R2 into register r, landing 10 words
 * after its issue.
 */
static uint32_t
w64_divide_into(uint32_t r)
{
	return (w64_dynamic(1, 0, r, 2, W64_X_NONE));
}

/* --- A model's state, as restore checks it ------------------------------ */

/*
 * One section's FPU state, read from a rig through the part's readers
 * into node arrays of the test's own, with the section's N: what restore
 * hands fpu_check_state(). The arrays are one block's, NODES of them in
 * use.
 */
typedef struct model_state {
	fpu_config_t	config;
	fpu_control_t	control;
	fpu_nodes_t	nodes;
	void		*storage;
	uint64_t	n;
} model_state_t;

static bool
capture_state(test_context_t *context, sprint_rig_t *rig, model_state_t *s)
{
	sprint_control_t control;

	bzero(s, sizeof(*s));
	s->config.type = rig->fpu;
	s->config.nodes = NODES;
	s->config.host_fast = cm2_fastpath_enabled(rig->fastpaths,
	    CM2_FASTPATH_FPU_HOST);
	s->storage = calloc(1, fpu_node_arrays_bytes(rig->fpu, 1));
	if (!TEST_REQUIRE(context, s->storage != NULL, "no memory"))
		return (false);
	fpu_node_arrays_place(rig->fpu, 1, s->storage, &s->nodes);
	if (!TEST_REQUIRE(context, sprint_rig_control(rig, 0, &control),
	    "the section's control is unreadable"))
		return (false);
	s->control = control.fpu;
	for (uint32_t n = 0; n < NODES; n++) {
		sprint_node_t node;

		if (!TEST_REQUIRE(context, sprint_rig_node(rig, n, &node),
		    "node %u is unreadable", n))
			return (false);
		if (rig->fpu == CM2_FPU_WTL3132)
			fpu_scatter_w32(&s->nodes, n, &node.wtl3132[0]);
		else
			fpu_scatter_w64(&s->nodes, n, &node.wtl3164[0]);
	}
	s->n = sprint_rig_clocked(rig, 0);
	return (TEST_REQUIRE(context, s->n != UINT64_MAX, "no clock count"));
}

static void
release_state(model_state_t *s)
{
	free(s->storage);
	s->storage = NULL;
}

/* A copy with storage of its own, so a case can change it freely. */
static bool
copy_state(test_context_t *context, const model_state_t *from,
    model_state_t *to)
{
	size_t bytes = fpu_node_arrays_bytes(from->config.type, 1);

	*to = *from;
	to->storage = malloc(bytes);
	if (!TEST_REQUIRE(context, to->storage != NULL, "no memory"))
		return (false);
	bcopy(from->storage, to->storage, bytes);
	fpu_node_arrays_place(from->config.type, 1, to->storage, &to->nodes);
	return (true);
}

static cm2_status_t
check_state(const model_state_t *s, cm2_error_t *error)
{
	cm2_error_clear(error);
	return (fpu_check_state(&s->config, &s->control, &s->nodes, 0, NODES,
	    s->n, error));
}

/*
 * The state passes restore's relations, or is refused with a message
 * containing names.
 */
static void
expect_accepted(test_context_t *context, const model_state_t *s,
    const char *what)
{
	cm2_error_t error;

	TEST_CHECK(context, check_state(s, &error) == CM2_OK, "%s: refused: "
	    "%s", what, error.message);
}

static void
expect_refused(test_context_t *context, const model_state_t *s,
    const char *names, const char *what)
{
	cm2_status_t status;
	cm2_error_t error;

	status = check_state(s, &error);
	TEST_CHECK(context, status == CM2_ERR_INVALID &&
	    strstr(error.message, names) != NULL, "%s: %s (\"%s\"), expected "
	    "a refusal naming \"%s\"", what, cm2_status_name(status),
	    error.message, names);
}

/* The index of the first result stage that is full, or empty, or -1. */
static int
result_stage(const fpu_control_t *control, bool full)
{
	for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++) {
		if (fpu_result_full(&control->result[p]) == full)
			return ((int)p);
	}
	return (-1);
}

/* The index of the full result stage due at clock t, or -1. */
static int
result_due_at(const fpu_control_t *control, uint64_t t)
{
	for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++) {
		if (fpu_result_full(&control->result[p]) &&
		    control->result[p].clock == t)
			return ((int)p);
	}
	return (-1);
}

static int
drive_due_at(const fpu_control_t *control, uint64_t t)
{
	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++) {
		if (control->drive[p].valid && control->drive[p].clock == t)
			return ((int)p);
	}
	return (-1);
}

static int
long_due_at(const fpu_control_t *control, uint64_t t)
{
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		if (fpu_result_full(&control->longop[p]) &&
		    control->longop[p].clock == t)
			return ((int)p);
	}
	return (-1);
}

static int
empty_long_stage(const fpu_control_t *control)
{
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		if (!fpu_result_full(&control->longop[p]))
			return ((int)p);
	}
	return (-1);
}

/*
 * Move result stage p, with its slots in every node, to the position
 * clock t selects and give it clock t; the old position empties.
 */
static void
move_result(model_state_t *s, uint32_t p, uint64_t t)
{
	uint32_t to = fpu_result_position(t);
	fpu_result_t stage = s->control.result[p];

	for (uint32_t n = 0; n < NODES; n++) {
		size_t from_at = fpu_at(n, FPU_RESULT_STAGES, p);
		size_t to_at = fpu_at(n, FPU_RESULT_STAGES, to);

		if (s->config.type == CM2_FPU_WTL3132) {
			uint32_t value = s->nodes.w32_result[from_at];
			uint8_t flags = s->nodes.w32_result_flags[from_at];

			s->nodes.w32_result[from_at] = 0;
			s->nodes.w32_result_flags[from_at] = 0;
			s->nodes.w32_result[to_at] = value;
			s->nodes.w32_result_flags[to_at] = flags;
		} else {
			uint64_t c = s->nodes.w64_result_c[from_at];
			uint64_t d = s->nodes.w64_result_d[from_at];
			uint8_t exc = s->nodes.w64_result_exc[from_at];
			uint8_t code = s->nodes.w64_result_code[from_at];

			s->nodes.w64_result_c[from_at] = 0;
			s->nodes.w64_result_d[from_at] = 0;
			s->nodes.w64_result_exc[from_at] = 0;
			s->nodes.w64_result_code[from_at] = 0;
			s->nodes.w64_result_c[to_at] = c;
			s->nodes.w64_result_d[to_at] = d;
			s->nodes.w64_result_exc[to_at] = exc;
			s->nodes.w64_result_code[to_at] = code;
		}
	}
	bzero(&s->control.result[p], sizeof(s->control.result[p]));
	stage.clock = t;
	s->control.result[to] = stage;
}

/* The same for drive stage p. */
static void
move_drive(model_state_t *s, uint32_t p, uint64_t t)
{
	uint32_t to = fpu_drive_position(t);

	for (uint32_t n = 0; n < NODES; n++) {
		size_t from_at = fpu_at(n, FPU_DRIVE_STAGES, p);
		size_t to_at = fpu_at(n, FPU_DRIVE_STAGES, to);
		uint32_t *slots = s->config.type == CM2_FPU_WTL3132 ?
		    s->nodes.w32_drive : s->nodes.w64_drive;
		uint32_t word = slots[from_at];

		slots[from_at] = 0;
		slots[to_at] = word;
	}
	bzero(&s->control.drive[p], sizeof(s->control.drive[p]));
	s->control.drive[to].valid = true;
	s->control.drive[to].clock = t;
}

/* --- fpu_may_stop() depends on fields and configuration only ------------ */

/*
 * Every answer fpu_may_stop() gives a type, counted by answer, and the
 * words without a dynamic field it marks: (LD STAT, dynamic) in each of
 * their four combinations, each with every 24-bit fp_instr.
 */
typedef struct may_stop_answers {
	uint64_t	count[FPU_MAY_STOP_COUNT];
	uint64_t	marked_without_dynamic;
} may_stop_answers_t;

static void
collect_answers(cm2_fpu_t type, may_stop_answers_t *answers)
{
	fpu_config_t config = { .type = type, .nodes = NODES };

	bzero(answers, sizeof(*answers));
	for (uint32_t combination = 0; combination < 4; combination++) {
		fpu_fields_t fp = {
			.ld_stat = (combination & 1) != 0,
			.dynamic = (combination & 2) != 0,
		};

		for (uint32_t instr = 0; instr < (UINT32_C(1) << 24);
		    instr++) {
			fpu_may_stop_t answer;

			fp.instr = instr;
			answer = fpu_may_stop(&config, &fp);
			if ((unsigned)answer < FPU_MAY_STOP_COUNT)
				answers->count[answer]++;
			if (!fp.dynamic && answer != FPU_MAY_STOP_NONE)
				answers->marked_without_dynamic++;
		}
	}
}

/*
 * Decode's answer, from the fields and the configuration alone, over
 * every field value of each type: a word that loads no latch's dynamic
 * can stop nothing, only a WTL3164 may stop, and among its answers are
 * both kinds of load that may leave the modeled machine. Which WTL3164
 * words are marked is test_fpu_wtl3164.c's test_may_stop. The answers
 * do not depend on the fast-path set, so the default set alone runs the
 * 2^26 words of each type.
 */
static void
test_may_stop_fields_only(test_context_t *context)
{
	static const cm2_fpu_t types[] = {
		CM2_FPU_NONE, CM2_FPU_WTL3132, CM2_FPU_WTL3164,
	};

	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()))
		return;
	for (size_t t = 0; t < CM2_NITEMS(types); t++) {
		may_stop_answers_t answers;

		collect_answers(types[t], &answers);
		TEST_CHECK(context, answers.marked_without_dynamic == 0,
		    "FPU type %u: %llu words without a dynamic field may "
		    "stop", (unsigned)types[t], (unsigned long long)
		    answers.marked_without_dynamic);
		if (types[t] != CM2_FPU_WTL3164) {
			TEST_CHECK(context, answers.count[FPU_MAY_STOP_NONE] ==
			    (UINT64_C(4) << 24), "FPU type %u: a word may "
			    "stop", (unsigned)types[t]);
			continue;
		}
		TEST_CHECK(context, answers.count[FPU_MAY_STOP_STATUS_LOAD] >
		    0 && answers.count[FPU_MAY_STOP_CODE_LOAD] > 0, "a WTL3164 "
		    "marks no status load (%llu) or no code register load "
		    "(%llu)", (unsigned long long)
		    answers.count[FPU_MAY_STOP_STATUS_LOAD],
		    (unsigned long long)answers.count[FPU_MAY_STOP_CODE_LOAD]);
	}
}

/* --- Restore's relations, each broken once ------------------------------ */

/*
 * The states the relations are broken in, each reached by a run:
 * - a WTL3132 with a mode, R1, R2 and R3 written and every stage full
 *   (results at N and N + 1 writing R3, temporary 1 and the flags; a
 *   store's word at N - 1; the instruction of N - 1 pending);
 * - a WTL3164 after cold boot's status loads, with R1, R2 and R6 loaded,
 *   a square root in flight and every result and drive stage full, after
 *   status codes have landed.
 * Registers 9 and up are unwritten in both.
 */
static bool
reach_w32_full(test_context_t *context, sprint_rig_t *rig)
{
	const fpu_step_t filling[] = { STEP_DYNAMIC_TIMES(W32_FILLING, 4) };

	if (!open_model(context, rig, CM2_FPU_WTL3132))
		return (false);
	if (!w32_prepare(context, rig))
		goto fail;
	if (!RUN_STEPS(context, rig, filling))
		goto fail;
	return (true);
fail:
	sprint_rig_close(rig);
	return (false);
}

static bool
reach_w64_full(test_context_t *context, sprint_rig_t *rig)
{
	if (!open_model(context, rig, CM2_FPU_WTL3164))
		return (false);
	if (!w64_prepare(context, rig))
		goto fail;
	if (!w64_square_root(context, rig))
		goto fail;
	if (!w64_filling(context, rig))
		goto fail;
	return (true);
fail:
	sprint_rig_close(rig);
	return (false);
}

/* One relation broken: how the state changes, and what the refusal names. */
typedef struct relation_case {
	const char	*what;
	const char	*names;
	void		(*change)(model_state_t *s);
} relation_case_t;

/* Relations both models share. */
static void
empty_stage_register(model_state_t *s)
{
	s->control.result[result_stage(&s->control, false)].reg = 1;
}

static void
empty_stage_temporary(model_state_t *s)
{
	s->control.result[result_stage(&s->control, false)].temp = 1;
}

static void
empty_long_clock(model_state_t *s)
{
	s->control.longop[empty_long_stage(&s->control)].clock = s->n + 5;
}

static void
stage_at_other_position(model_state_t *s)
{
	uint32_t full = (uint32_t)result_stage(&s->control, true);
	uint32_t empty = (uint32_t)result_stage(&s->control, false);

	s->control.result[empty] = s->control.result[full];
	bzero(&s->control.result[full], sizeof(s->control.result[full]));
}

static void
register_not_written(model_state_t *s)
{
	fpu_result_t *stage = &s->control.result[result_stage(&s->control,
	    true)];

	stage->writes &= (uint16_t)~FPU_WRITE_REG;
	stage->reg = 3;
}

static void
temporary_not_written(model_state_t *s)
{
	fpu_result_t *stage = &s->control.result[result_stage(&s->control,
	    true)];

	stage->writes &= (uint16_t)~FPU_WRITE_TEMP;
	stage->temp = 1;
}

static void
empty_drive_clock(model_state_t *s)
{
	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++) {
		if (!s->control.drive[p].valid) {
			s->control.drive[p].clock = s->n;
			return;
		}
	}
}

static void
latch_unwritten(model_state_t *s)
{
	s->control.static_latch = 0x30;
	s->control.written[0] &= ~(UINT64_C(1) << FPU_CLASS_STATIC_LATCH);
}

/* The WTL3132's relations. */
static void
w32_written_beyond(model_state_t *s)
{
	s->control.written[0] |= UINT64_C(1) << FPU_CLASS_W32_END;
}

static void
w32_pending_elsewhere(model_state_t *s)
{
	s->control.pending.clock = s->n - 2;
}

static void
w32_finishing_register(model_state_t *s)
{
	s->control.pending.finishing_writes = 0;
	s->control.pending.finishing_reg = 5;
}

static void
w32_mode_unwritten(model_state_t *s)
{
	s->control.written[0] &= ~(UINT64_C(1) << FPU_CLASS_MODE);
	s->control.mode_clock = 0;
}

static void
w32_mode_clock_late(model_state_t *s)
{
	s->control.mode_clock = s->n;
}

static void
w32_code_register(model_state_t *s)
{
	s->control.code_reg = 1;
}

static void
w32_code_clock(model_state_t *s)
{
	s->control.code_clock = 1;
}

static void
w32_fpex_clock(model_state_t *s)
{
	s->control.fpex_clock = 1;
}

static void
w32_temporary_zero(model_state_t *s)
{
	s->control.result[result_stage(&s->control, true)].temp = 0;
}

static void
w32_sticky_alone(model_state_t *s)
{
	fpu_result_t *stage = &s->control.result[result_stage(&s->control,
	    true)];

	stage->writes = (uint16_t)((stage->writes & ~FPU_WRITE_STATUS) |
	    FPU_WRITE_STICKY);
}

static void
w32_wtl3164_write(model_state_t *s)
{
	s->control.result[result_stage(&s->control, true)].writes |=
	    FPU_WRITE_CODE;
}

static void
w32_long_stage(model_state_t *s)
{
	s->control.longop[0].clock = s->n + 5;
	s->control.longop[0].writes = FPU_WRITE_DREG;
	s->control.longop[0].dreg = 4;
}

static void
w32_unwritten_register(model_state_t *s)
{
	s->nodes.w32_reg[fpu_at(1, 32, 9)] = ONE;
}

static void
w32_unwritten_condition(model_state_t *s)
{
	s->control.written[0] &= ~(UINT64_C(1) << FPU_CLASS_W32_CONDITION);
	s->nodes.w32_flags[1] |= 0x2;
}

static void
w32_unnamed_bank(model_state_t *s)
{
	uint32_t other = fpu_bank_position(s->control.pending.clock + 1);

	s->nodes.w32_operand[fpu_at(1, FPU_BANKS * FPU_OPERANDS,
	    FPU_OPERANDS * other + FPU_OPERAND_A)] = ONE;
}

static void
w32_empty_result_slot(model_state_t *s)
{
	s->nodes.w32_result[fpu_at(1, FPU_RESULT_STAGES,
	    (uint32_t)result_stage(&s->control, false))] = ONE;
}

static void
w32_empty_drive_slot(model_state_t *s)
{
	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++) {
		if (!s->control.drive[p].valid) {
			s->nodes.w32_drive[fpu_at(1, FPU_DRIVE_STAGES, p)] =
			    ONE;
			return;
		}
	}
}

static const relation_case_t w32_cases[] = {
	{ "an empty stage naming a register", "an empty result stage",
	    empty_stage_register },
	{ "an empty stage naming a temporary", "an empty result stage",
	    empty_stage_temporary },
	{ "an empty long stage with a clock", "an empty long stage",
	    empty_long_clock },
	{ "a stage at a position its clock does not select",
	    "whose position is another", stage_at_other_position },
	{ "a register named without its write",
	    "names a register it does not write", register_not_written },
	{ "a temporary named without its write",
	    "names a temporary it does not write", temporary_not_written },
	{ "an empty drive stage with a clock", "an empty drive stage",
	    empty_drive_clock },
	{ "an unwritten latch holding a value", "a latch holds",
	    latch_unwritten },
	{ "a written bit beyond the WTL3132's classes",
	    "beyond the WTL3132's classes", w32_written_beyond },
	{ "a pending instruction formed before N - 1",
	    "is not the one formed at", w32_pending_elsewhere },
	{ "a finishing register without its write",
	    "names a finishing register", w32_finishing_register },
	{ "a mode with the mode's written bit clear",
	    "with the mode's written bit clear", w32_mode_unwritten },
	{ "a mode clock at N", "mode_clock", w32_mode_clock_late },
	{ "a code register", "code register", w32_code_register },
	{ "a status code clock", "status code clock", w32_code_clock },
	{ "an FPEX clock", "FPEX clock", w32_fpex_clock },
	{ "a write of temporary 0", "writes temporary 0",
	    w32_temporary_zero },
	{ "a sticky write without Status", "is sticky without Status",
	    w32_sticky_alone },
	{ "a result stage with a WTL3164 write", "beyond the model's",
	    w32_wtl3164_write },
	{ "a full long stage", "beyond the model's", w32_long_stage },
	{ "an unwritten register holding a value", "has not written",
	    w32_unwritten_register },
	{ "an unwritten Condition set", "has not written",
	    w32_unwritten_condition },
	{ "operands in the bank no instruction names",
	    "which no instruction names", w32_unnamed_bank },
	{ "a value in an empty result stage's slot",
	    "in empty result stage", w32_empty_result_slot },
	{ "a word in an empty drive stage's slot", "in empty drive stage",
	    w32_empty_drive_slot },
};

/* The WTL3164's relations. */
static void
w64_written_beyond(model_state_t *s)
{
	s->control.written[1] |= UINT64_C(1) << (FPU_CLASS_W64_END - 64);
}

static void
w64_mode_written(model_state_t *s)
{
	s->control.written[0] |= UINT64_C(1) << FPU_CLASS_MODE;
}

static void
w64_pending(model_state_t *s)
{
	s->control.pending.valid = true;
	s->control.pending.clock = s->n - 1;
}

static void
w64_mode(model_state_t *s)
{
	s->control.mode = 0x5b8;
}

static void
w64_mode_clock(model_state_t *s)
{
	s->control.mode_clock = 1;
}

static void
w64_code_clock_late(model_state_t *s)
{
	s->control.code_clock = s->n;
}

static void
w64_code_clock_unwritten(model_state_t *s)
{
	s->control.written[FPU_CLASS_W64_CODE / 64] &=
	    ~(UINT64_C(1) << (FPU_CLASS_W64_CODE % 64));
	for (uint32_t n = 0; n < NODES; n++)
		s->nodes.w64_lines[n] &= 0x10;
}

static void
w64_fpex_clock_late(model_state_t *s)
{
	s->control.fpex_clock = s->n;
}

static void
w64_code_register_unwritten(model_state_t *s)
{
	/*
	 * The run's remembered words wrote every byte; CR0, which holds
	 * code word bits C15..C8 [WTL3164 p. 94], becomes unwritten with
	 * one of its bits set.
	 */
	s->control.written[FPU_CLASS_W64_CR / 64] &=
	    ~(UINT64_C(1) << (FPU_CLASS_W64_CR % 64));
	s->control.code_reg |= UINT64_C(1) << 8;
}

static void
w64_temporary_three(model_state_t *s)
{
	fpu_result_t *stage = &s->control.result[result_stage(&s->control,
	    true)];

	stage->writes |= FPU_WRITE_TEMP;
	stage->temp = 3;
}

static void
w64_wtl3132_write(model_state_t *s)
{
	s->control.result[result_stage(&s->control, true)].writes |=
	    FPU_WRITE_STATUS;
}

static void
w64_long_writes_register(model_state_t *s)
{
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		if (fpu_result_full(&s->control.longop[p])) {
			s->control.longop[p].writes |= FPU_WRITE_REG;
			s->control.longop[p].reg = 2;
			return;
		}
	}
}

static void
w64_long_one_clock(model_state_t *s)
{
	int full = -1, empty = -1;

	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		if (fpu_result_full(&s->control.longop[p]))
			full = (int)p;
		else
			empty = (int)p;
	}
	s->control.longop[empty] = s->control.longop[full];
}

static void
w64_unwritten_status_register(model_state_t *s)
{
	s->nodes.w64_sr[fpu_at(1, 12, 4)] = 1;
}

static void
w64_unwritten_register_half(model_state_t *s)
{
	s->nodes.w64_reg[fpu_at(1, 32, 9)] = 1;
}

static void
w64_timing(model_state_t *s)
{
	/* SR0 bits 7:3 set a timing the boards do not run [WTL3164 p. 66]. */
	s->nodes.w64_sr[fpu_at(1, 12, 0)] |= 0x08;
}

static void
w64_empty_result_slot(model_state_t *s)
{
	s->nodes.w64_result_d[fpu_at(1, FPU_RESULT_STAGES,
	    (uint32_t)result_stage(&s->control, false))] = 1;
}

static void
w64_empty_long_slot(model_state_t *s)
{
	s->nodes.w64_longop_code[fpu_at(1, FPU_LONG_STAGES,
	    (uint32_t)empty_long_stage(&s->control))] = 1;
}

static void
w64_empty_drive_slot(model_state_t *s)
{
	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++) {
		if (!s->control.drive[p].valid) {
			s->nodes.w64_drive[fpu_at(1, FPU_DRIVE_STAGES, p)] = 1;
			return;
		}
	}
}

static const relation_case_t w64_cases[] = {
	{ "an empty stage naming a register", "an empty result stage",
	    empty_stage_register },
	{ "an empty stage naming a temporary", "an empty result stage",
	    empty_stage_temporary },
	{ "an empty long stage with a clock", "an empty long stage",
	    empty_long_clock },
	{ "a stage at a position its clock does not select",
	    "whose position is another", stage_at_other_position },
	{ "a register named without its write",
	    "names a register it does not write", register_not_written },
	{ "a temporary named without its write",
	    "names a temporary it does not write", temporary_not_written },
	{ "an empty drive stage with a clock", "an empty drive stage",
	    empty_drive_clock },
	{ "an unwritten latch holding a value", "a latch holds",
	    latch_unwritten },
	{ "a written bit beyond the WTL3164's classes",
	    "beyond the WTL3164's classes", w64_written_beyond },
	{ "the WTL3132's mode written", "beyond the WTL3164's classes",
	    w64_mode_written },
	{ "a pending instruction", "a pending instruction", w64_pending },
	{ "a mode", "a mode", w64_mode },
	{ "a mode clock", "a mode", w64_mode_clock },
	{ "a status code clock at N", "the status code's clock",
	    w64_code_clock_late },
	{ "a status code clock with the code unwritten",
	    "the status code's clock", w64_code_clock_unwritten },
	{ "an FPEX clock at N", "FPEX event's clock", w64_fpex_clock_late },
	{ "an unwritten code register byte holding a value",
	    "code register byte 0", w64_code_register_unwritten },
	{ "a write of temporary 3", "writes temporary 3",
	    w64_temporary_three },
	{ "a result stage with a WTL3132 write", "beyond the model's",
	    w64_wtl3132_write },
	{ "a long stage writing a C value", "beyond the model's",
	    w64_long_writes_register },
	{ "two long stages with one clock", "the divide unit's spacing",
	    w64_long_one_clock },
	{ "an unwritten status register holding a value", "has not written",
	    w64_unwritten_status_register },
	{ "an unwritten register half holding a value", "has not written",
	    w64_unwritten_register_half },
	{ "a timing the model does not run", "a timing the model does not run",
	    w64_timing },
	{ "a value in an empty result stage's slot", "in an empty stage",
	    w64_empty_result_slot },
	{ "a value in an empty long stage's slot", "in an empty stage",
	    w64_empty_long_slot },
	{ "a word in an empty drive stage's slot", "in empty drive stage",
	    w64_empty_drive_slot },
};

/*
 * Whether the reached state has the shape the changes above assume: a
 * full and an empty result stage, an empty long stage, an empty drive
 * stage and, on a WTL3164, a full long stage. A change indexes the stage
 * it finds, so a run that left another shape fails here instead of
 * writing outside the stage arrays.
 */
static bool
has_relation_shape(test_context_t *context, const model_state_t *s)
{
	bool long_full = false, drive_empty = false;

	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		if (fpu_result_full(&s->control.longop[p]))
			long_full = true;
	}
	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++) {
		if (!s->control.drive[p].valid)
			drive_empty = true;
	}
	return (TEST_REQUIRE(context, result_stage(&s->control, true) >= 0 &&
	    result_stage(&s->control, false) >= 0 &&
	    empty_long_stage(&s->control) >= 0 && drive_empty &&
	    (s->config.type != CM2_FPU_WTL3164 || long_full), "the state the "
	    "run reached lacks a full or an empty stage a change needs"));
}

static void
run_relation_cases(test_context_t *context, const model_state_t *reached,
    const relation_case_t *cases, size_t count)
{
	expect_accepted(context, reached, "the state the run reached");
	if (!has_relation_shape(context, reached))
		return;
	for (size_t i = 0; i < count; i++) {
		model_state_t broken;

		if (!copy_state(context, reached, &broken))
			return;
		cases[i].change(&broken);
		expect_refused(context, &broken, cases[i].names,
		    cases[i].what);
		release_state(&broken);
	}
}

/*
 * Each relation restore checks, broken once in a state a run reached,
 * which passes them all: the refusal is CM2_ERR_INVALID and its message
 * names the relation. The machine fresh from power-up passes too, and a
 * pending instruction there, before any word, is refused; so is FPEX
 * raised on a WTL3164's lines before any word.
 */
static void
test_check_state_relations(test_context_t *context)
{
	model_state_t reached = { 0 };
	sprint_rig_t rig;

	if (reach_w32_full(context, &rig)) {
		if (capture_state(context, &rig, &reached))
			run_relation_cases(context, &reached, w32_cases,
			    CM2_NITEMS(w32_cases));
		release_state(&reached);
		sprint_rig_close(&rig);
	}
	if (reach_w64_full(context, &rig)) {
		if (capture_state(context, &rig, &reached))
			run_relation_cases(context, &reached, w64_cases,
			    CM2_NITEMS(w64_cases));
		release_state(&reached);
		sprint_rig_close(&rig);
	}

	if (open_model(context, &rig, CM2_FPU_WTL3132)) {
		if (capture_state(context, &rig, &reached)) {
			expect_accepted(context, &reached, "a WTL3132 at "
			    "power-up");
			reached.control.pending.valid = true;
			expect_refused(context, &reached, "before any word",
			    "a WTL3132 pending instruction at N = 0");
		}
		release_state(&reached);
		sprint_rig_close(&rig);
	}
	if (open_model(context, &rig, CM2_FPU_WTL3164)) {
		if (capture_state(context, &rig, &reached)) {
			expect_accepted(context, &reached, "a WTL3164 at "
			    "power-up");
			reached.nodes.w64_lines[1] = 0x10;
			expect_refused(context, &reached, "FPEX",
			    "a WTL3164 with FPEX raised at N = 0");
		}
		release_state(&reached);
		sprint_rig_close(&rig);
	}
}

/* --- Stages at their windows' edges -------------------------------------- */

/* Word i of a stream that continues a run; false when a word failed. */
typedef bool continuation_t(test_context_t *context, sprint_rig_t *rig,
    uint32_t i);

/* The WTL3132's: the filling word, a result and a store in every word. */
static bool
w32_continue(test_context_t *context, sprint_rig_t *rig, uint32_t i CM2_UNUSED)
{
	return (fdynamic(context, rig, W32_FILLING));
}

/*
 * The WTL3164's, in rounds of 12 words: FDIV's static and a divide into
 * R8, landing ten words on; FADD's static; then the filling word, a
 * result and a store in every word.
 */
static bool
w64_continue(test_context_t *context, sprint_rig_t *rig, uint32_t i)
{
	switch (i % 12) {
	case 0:
		return (fstatic(context, rig, W64_FDIV));
	case 1:
		return (fdynamic(context, rig, w64_divide_into(8)));
	case 2:
		return (fstatic(context, rig, W64_FADD));
	default:
		return (fdynamic(context, rig, W64_FILLING));
	}
}

/*
 * The state the run reached restores into a fresh machine, through the
 * part's saved form and restore's relations, and the copy runs on as
 * the original does: after each of `words` words of the continuation
 * both machines hold the same canonical state and inference record.
 */
static void
expect_runs_on(test_context_t *context, sprint_rig_t *rig,
    continuation_t *next, uint32_t words, const char *what)
{
	char difference[CM2_ERROR_MESSAGE_MAX];
	sprint_rig_t copy;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(context, sprint_rig_copy(rig, &copy, &error),
	    CM2_OK, &error))
		return;
	for (uint32_t i = 0; i < words; i++) {
		if (!next(context, rig, i))
			break;
		if (!next(context, &copy, i))
			break;
		if (!TEST_REQUIRE(context, !sprint_rig_differ(rig, &copy,
		    difference, sizeof(difference)), "%s: the restored copy "
		    "differs after %u words: %s", what, i + 1, difference))
			break;
	}
	sprint_rig_close(&copy);
}

/*
 * A copy of the state with one stage changed, which restore must refuse
 * as outside its window or at a position its clock does not select.
 */
static void
expect_result_refused(test_context_t *context, const model_state_t *s,
    uint64_t from, uint64_t to, const char *what)
{
	model_state_t moved;
	int p = result_due_at(&s->control, from);

	if (!TEST_REQUIRE(context, p >= 0, "%s: no result stage at %llu",
	    what, (unsigned long long)from))
		return;
	if (!copy_state(context, s, &moved))
		return;
	move_result(&moved, (uint32_t)p, to);
	expect_refused(context, &moved, "outside its window", what);
	release_state(&moved);
}

static void
expect_drive_refused(test_context_t *context, const model_state_t *s,
    uint64_t from, uint64_t to, const char *what)
{
	model_state_t moved;
	int p = drive_due_at(&s->control, from);

	if (!TEST_REQUIRE(context, p >= 0, "%s: no drive stage at %llu",
	    what, (unsigned long long)from))
		return;
	if (!copy_state(context, s, &moved))
		return;
	move_drive(&moved, (uint32_t)p, to);
	expect_refused(context, &moved, "outside its window or position",
	    what);
	release_state(&moved);
}

/* The long stage due at `from` moved to `to`, refused naming `names`. */
static void
expect_long_refused(test_context_t *context, const model_state_t *s,
    uint64_t from, uint64_t to, const char *names, const char *what)
{
	model_state_t moved;
	int p = long_due_at(&s->control, from);

	if (!TEST_REQUIRE(context, p >= 0, "%s: no long stage at %llu",
	    what, (unsigned long long)from))
		return;
	if (!copy_state(context, s, &moved))
		return;
	moved.control.longop[p].clock = to;
	expect_refused(context, &moved, names, what);
	release_state(&moved);
}

/*
 * A drive stage holding its clock at the position of another clock:
 * the stage moves, its clock stays.
 */
static void
expect_drive_misplaced(test_context_t *context, const model_state_t *s,
    uint64_t at, const char *what)
{
	model_state_t moved;
	int p = drive_due_at(&s->control, at);
	uint32_t other;

	if (!TEST_REQUIRE(context, p >= 0, "%s: no drive stage at %llu",
	    what, (unsigned long long)at))
		return;
	for (other = 0; other < FPU_DRIVE_STAGES; other++) {
		if (!s->control.drive[other].valid)
			break;
	}
	if (!TEST_REQUIRE(context, other < FPU_DRIVE_STAGES, "%s: no empty "
	    "drive stage", what))
		return;
	if (!copy_state(context, s, &moved))
		return;
	moved.control.drive[other] = moved.control.drive[p];
	bzero(&moved.control.drive[p], sizeof(moved.control.drive[p]));
	expect_refused(context, &moved, "outside its window or position",
	    what);
	release_state(&moved);
}

/*
 * The WTL3132 with every stage at its window's edge at once: a run of
 * filling words leaves results due at N and N + 1, a store's word at
 * N - 1 and the instruction formed at N - 1 pending. Restore accepts it
 * and the copy runs on; a result one clock before N or after N + 1, and
 * a store's word at N - 2 or at N, or at the position of another clock,
 * are refused.
 */
static void
test_w32_window_edges(test_context_t *context)
{
	model_state_t s = { 0 };
	sprint_rig_t rig;
	uint64_t n;

	if (!reach_w32_full(context, &rig))
		return;
	if (!capture_state(context, &rig, &s))
		goto out;
	n = s.n;
	TEST_CHECK(context, result_due_at(&s.control, n) >= 0 &&
	    result_due_at(&s.control, n + 1) >= 0 &&
	    drive_due_at(&s.control, n - 1) >= 0 &&
	    s.control.pending.valid && s.control.pending.clock == n - 1,
	    "the filling run left the stages short of their edges at N = "
	    "%llu", (unsigned long long)n);
	expect_accepted(context, &s, "every WTL3132 stage at an edge");
	expect_result_refused(context, &s, n, n - 1, "a result at N - 1");
	expect_result_refused(context, &s, n + 1, n + 2, "a result at N + 2");
	expect_drive_refused(context, &s, n - 1, n - 2, "a store at N - 2");
	expect_drive_refused(context, &s, n - 1, n, "a store at N");
	expect_drive_misplaced(context, &s, n - 1, "a store misplaced");
	expect_runs_on(context, &rig, w32_continue, 8, "the WTL3132 at its "
	    "edges");
out:
	release_state(&s);
	sprint_rig_close(&rig);
}

/*
 * The WTL3164's result and drive stages at their edges at once: a run
 * of filling words leaves results due at N and N + 1 and stores' words
 * at N - 1 and N. A result before N or after N + 1, a store's word at
 * N - 2 or N + 1 or at another clock's position, are refused.
 */
static void
test_w64_result_edges(test_context_t *context)
{
	model_state_t s = { 0 };
	sprint_rig_t rig;
	uint64_t n;

	if (!open_model(context, &rig, CM2_FPU_WTL3164))
		return;
	if (!w64_prepare(context, &rig))
		goto out;
	if (!w64_filling(context, &rig))
		goto out;
	if (!capture_state(context, &rig, &s))
		goto out;
	n = s.n;
	TEST_CHECK(context, result_due_at(&s.control, n) >= 0 &&
	    result_due_at(&s.control, n + 1) >= 0 &&
	    drive_due_at(&s.control, n - 1) >= 0 &&
	    drive_due_at(&s.control, n) >= 0, "the filling run left the "
	    "stages short of their edges at N = %llu", (unsigned long long)n);
	expect_accepted(context, &s, "every WTL3164 result and drive stage "
	    "at an edge");
	expect_result_refused(context, &s, n, n - 1, "a result at N - 1");
	expect_result_refused(context, &s, n + 1, n + 2, "a result at N + 2");
	expect_drive_refused(context, &s, n - 1, n - 2, "a store at N - 2");
	expect_drive_refused(context, &s, n, n + 1, "a store at N + 1");
	expect_drive_misplaced(context, &s, n, "a store misplaced");
	expect_runs_on(context, &rig, w64_continue, 24, "the WTL3164 at its "
	    "result and drive edges");
out:
	release_state(&s);
	sprint_rig_close(&rig);
}

/*
 * A square root issued in the last word is due at N + 29, the long
 * window's high edge; 29 words later it is due at N, the low edge. Each
 * state restores, and a long stage at N + 30 or N - 1 is refused; the
 * state at the low edge runs on past the landing.
 */
static void
w64_square_root_edges(test_context_t *context)
{
	model_state_t s = { 0 };
	sprint_rig_t rig;
	uint64_t n;

	if (!open_model(context, &rig, CM2_FPU_WTL3164))
		return;
	if (!w64_prepare(context, &rig))
		goto out;
	if (!w64_square_root(context, &rig))
		goto out;
	if (!capture_state(context, &rig, &s))
		goto out;
	n = s.n;
	TEST_CHECK(context, long_due_at(&s.control, n + 29) >= 0, "a square "
	    "root issued at N - 1 is not due at N + 29");
	expect_accepted(context, &s, "a long stage at N + 29");
	expect_long_refused(context, &s, n + 29, n + 30, "outside its window",
	    "a long stage at N + 30");
	release_state(&s);

	if (!idle(context, &rig, 29))
		goto out;
	if (!capture_state(context, &rig, &s))
		goto out;
	n = s.n;
	TEST_CHECK(context, long_due_at(&s.control, n) >= 0, "the square "
	    "root is not due at N");
	expect_accepted(context, &s, "a long stage at N");
	expect_long_refused(context, &s, n, n - 1, "outside its window",
	    "a long stage at N - 1");
	expect_runs_on(context, &rig, w64_continue, 14, "a long stage at N");
	expect_root_landed(context, &rig, "a long stage at N");
out:
	release_state(&s);
	sprint_rig_close(&rig);
}

/*
 * The state a square root issued in the last word leaves, its long stage
 * at N + 29, restores and runs on past the landing, 30 words later, and
 * the root lands in R7: the continuation's divides, issued while the
 * root is due two or more words later, are ignored [WTL3164 p. 60], and
 * its adds occupy the ALU, not the multiplier the unload needs [p. 59].
 */
static void
w64_square_root_runs_on(test_context_t *context)
{
	sprint_rig_t rig;

	if (!open_model(context, &rig, CM2_FPU_WTL3164))
		return;
	if (!w64_prepare(context, &rig))
		goto out;
	if (!w64_square_root(context, &rig))
		goto out;
	expect_runs_on(context, &rig, w64_continue, 32, "a long stage at "
	    "N + 29");
	expect_root_landed(context, &rig, "a long stage at N + 29");
out:
	sprint_rig_close(&rig);
}

/*
 * Two divides in flight, the second issued at issue + L - 1, which the
 * divide unit accepts [WTL3164 p. 60]: the earlier due at N and the
 * later at N + 9. The state restores and runs on; with the earlier at
 * N + 1, or the later at N + 8, it holds a pair no run leaves, the
 * second issue having been ignored, and restore refuses it.
 */
static void
w64_two_divides(test_context_t *context)
{
	const fpu_step_t divides[] = {
		STEP_STATIC(W64_FDIV),
		STEP_DYNAMIC(w64_divide_into(8)),
		STEP_IDLE(8),
		STEP_DYNAMIC(w64_divide_into(9)),
	};
	model_state_t s = { 0 };
	sprint_rig_t rig;
	uint64_t n;

	if (!open_model(context, &rig, CM2_FPU_WTL3164))
		return;
	if (!w64_prepare(context, &rig))
		goto out;
	if (!RUN_STEPS(context, &rig, divides))
		goto out;
	if (!capture_state(context, &rig, &s))
		goto out;
	n = s.n;
	TEST_CHECK(context, long_due_at(&s.control, n) >= 0 &&
	    long_due_at(&s.control, n + 9) >= 0, "two divides nine words "
	    "apart are not due at N and N + 9");
	expect_accepted(context, &s, "long stages at N and N + 9");
	expect_long_refused(context, &s, n, n + 1, "the earlier is not due "
	    "at N", "long stages at N + 1 and N + 9");
	expect_long_refused(context, &s, n + 9, n + 8, "the later is before "
	    "N + 9", "long stages at N and N + 8");
	expect_runs_on(context, &rig, w64_continue, 14, "long stages at N "
	    "and N + 9");
out:
	release_state(&s);
	sprint_rig_close(&rig);
}

/* The WTL3164's long stages at their edges, each reached by a run. */
static void
test_w64_long_edges(test_context_t *context)
{
	w64_square_root_edges(context);
	w64_square_root_runs_on(context);
	w64_two_divides(context);
}

/* --- A taken stage -------------------------------------------------------- */

/*
 * A lenient array for a step built by hand: its parameters are all zero,
 * so a record made through it is not a strict stop.
 */
static cm2_array_t lenient_array;

/*
 * One range of one block, built by hand: a control state, node arrays of
 * its own and a step of its own, with the receive's next state and load
 * list, for fpu_word() called directly at clock `clock`.
 */
typedef struct built_range {
	fpu_config_t	config;
	fpu_control_t	control;
	fpu_control_t	next;
	fpu_loads_t	loads;
	array_step_t	step;
	fpu_range_t	range;
	void		*storage;
	size_t		bytes;
	uint64_t	clock;
} built_range_t;

static bool
build_range(test_context_t *context, built_range_t *b, cm2_fpu_t type,
    uint64_t clock)
{
	bzero(b, sizeof(*b));
	b->config.type = type;
	b->config.nodes = NODES;
	b->bytes = fpu_node_arrays_bytes(type, 1);
	b->storage = calloc(1, b->bytes);
	if (!TEST_REQUIRE(context, b->storage != NULL, "no memory"))
		return (false);
	fpu_node_arrays_place(type, 1, b->storage, &b->range.nodes);
	b->step.array = &lenient_array;
	b->step.caller = ARRAY_CALLER_DRIVER;
	b->clock = clock;
	b->range.config = &b->config;
	b->range.first = 0;
	b->range.count = NODES;
	b->range.control = &b->control;
	b->range.next = &b->next;
	b->range.loads = &b->loads;
	b->range.step = &b->step;
	/* The latches have been written, as any run's have. */
	fpu_set_written(&b->control, FPU_CLASS_STATIC_LATCH);
	fpu_set_written(&b->control, FPU_CLASS_DYNAMIC_LATCH);
	return (true);
}

/* Fill every node slot of every array with one nonzero byte. */
static void
fill_slots(built_range_t *b)
{
	memset(b->storage, 0x5a, b->bytes);
}

/*
 * Node n of a built range in the saved form, which holds every value of
 * the state and none of the free slots a receive may write.
 */
typedef union saved_node {
	wtl3132_node_t	w32;
	wtl3164_node_t	w64;
} saved_node_t;

static void
gather_node(const built_range_t *b, uint32_t n, saved_node_t *node)
{
	bzero(node, sizeof(*node));
	if (b->config.type == CM2_FPU_WTL3132)
		fpu_gather_w32(&b->control, &b->range.nodes, n, &node->w32);
	else
		fpu_gather_w64(&b->control, &b->range.nodes, n, &node->w64);
}

/*
 * The receive at the range's clock on the built state: the step fails
 * with an internal error naming the stage, and the control state and
 * every node's saved form, the taken stage's slots among them, hold
 * what they held.
 */
static void
expect_taken(test_context_t *context, built_range_t *b, uint32_t dynamic,
    const char *stage, const char *what)
{
	uint32_t bus[NODES] = { 0 };
	fpu_fields_t fp = { .dynamic = true, .instr = dynamic };
	fpu_control_t control_before = b->control;
	saved_node_t before[NODES], after;

	for (uint32_t n = 0; n < NODES; n++)
		gather_node(b, n, &before[n]);
	fpu_word(&b->range, &fp, b->clock, bus, FPU_BUS_UNDRIVEN);
	TEST_CHECK(context, b->step.failed &&
	    b->step.failure_status == CM2_ERR_INTERNAL &&
	    strstr(b->step.failure, stage) != NULL, "%s: the step %s (\"%s\"), "
	    "expected an internal error naming the %s", what,
	    b->step.failed ? "failed" : "did not fail", b->step.failure,
	    stage);
	TEST_CHECK(context, bcmp(&control_before, &b->control,
	    sizeof(control_before)) == 0, "%s: the control state changed",
	    what);
	for (uint32_t n = 0; n < NODES; n++) {
		gather_node(b, n, &after);
		TEST_CHECK(context, bcmp(&before[n], &after,
		    sizeof(after)) == 0, "%s: node %u changed", what, n);
	}
}

/*
 * A WTL3132 range whose pending instruction, formed in the word before,
 * is R1 + R2 into R3 with an fstore of R3 under fadd's static.
 */
static bool
build_w32(test_context_t *context, built_range_t *b, uint64_t clock)
{
	if (!build_range(context, b, CM2_FPU_WTL3132, clock))
		return (false);
	fill_slots(b);
	b->control.static_latch = (uint16_t)w32_static(W32_F_FADD, true);
	b->control.dynamic_latch = W32_FILLING;
	b->control.pending.valid = true;
	b->control.pending.clock = clock - 1;
	b->control.pending.static_field = b->control.static_latch;
	b->control.pending.dynamic_field = b->control.dynamic_latch;
	b->control.pending.bus = FPU_BUS_UNDRIVEN;
	return (true);
}

static bool
build_w64(test_context_t *context, built_range_t *b, uint64_t clock,
    uint32_t static_field)
{
	if (!build_range(context, b, CM2_FPU_WTL3164, clock))
		return (false);
	fill_slots(b);
	/* Cold boot's timing, so no node runs one the model does not. */
	for (uint32_t n = 0; n < NODES; n++) {
		b->range.nodes.w64_sr[fpu_at(n, 12, 0)] = COLD_SR0;
		b->range.nodes.w64_sr[fpu_at(n, 12, 1)] = COLD_SR1;
	}
	b->control.static_latch = (uint16_t)static_field;
	return (true);
}

/* A full stage due at clock t. */
static fpu_result_t
full_stage(uint64_t t, uint16_t writes)
{
	fpu_result_t stage = { .clock = t, .writes = writes };

	return (stage);
}

/*
 * A receive that finds the stage it writes taken, which no state that
 * restore's relations accept holds, fails the step as a bug in the
 * model and writes nothing of the state it was given: the WTL3132's
 * result stage and drive stage, and the WTL3164's result stage, drive
 * stage and long stages, each taken in a range built by hand.
 */
static void
test_taken_stage(test_context_t *context)
{
	const uint64_t c = 40;
	built_range_t b;

	if (build_w32(context, &b, c)) {
		b.control.result[fpu_result_position(c + 2)] =
		    full_stage(c - 1, FPU_WRITE_REG);
		expect_taken(context, &b, W32_NOP_DYN, "result stage",
		    "a WTL3132 result stage taken");
		free(b.storage);
	}
	if (build_w32(context, &b, c)) {
		b.control.pending.static_field = (uint16_t)w32_static(
		    W32_F_FADD, false);
		b.control.drive[fpu_drive_position(c)].valid = true;
		b.control.drive[fpu_drive_position(c)].clock = c - 3;
		expect_taken(context, &b, W32_NOP_DYN, "drive stage",
		    "a WTL3132 drive stage taken");
		free(b.storage);
	}
	if (build_w64(context, &b, c, W64_FADD)) {
		b.control.result[fpu_result_position(c + 2)] =
		    full_stage(c - 1, FPU_WRITE_REG);
		expect_taken(context, &b, w64_dynamic(1, 0, 5, 2, W64_X_NONE),
		    "result stage", "a WTL3164 result stage taken");
		free(b.storage);
	}
	if (build_w64(context, &b, c, W64_MONADIC)) {
		b.control.drive[fpu_drive_position(c + 1)].valid = true;
		b.control.drive[fpu_drive_position(c + 1)].clock = c - 2;
		expect_taken(context, &b, w64_dynamic(0, 6, 0, W64_G_NOP,
		    W64_X_STORE_HIGH), "drive stage",
		    "a WTL3164 drive stage taken");
		free(b.storage);
	}
	if (build_w64(context, &b, c, W64_FDIV)) {
		/* Each lands by c + 1, so the issue is accepted. */
		for (uint32_t p = 0; p < FPU_LONG_STAGES; p++)
			b.control.longop[p] = full_stage(c + p,
			    FPU_WRITE_DREG);
		expect_taken(context, &b, w64_dynamic(1, 0, 8, 2, W64_X_NONE),
		    "long stage", "every WTL3164 long stage taken");
		free(b.storage);
	}
}

/* --- Traces ------------------------------------------------------------- */

static bool
all_ascii(const char *text)
{
	for (; *text != '\0'; text++) {
		if ((unsigned char)*text < 0x20 || (unsigned char)*text > 0x7e)
			return (false);
	}
	return (true);
}

/*
 * One description: printable ASCII, its length the one returned, and at
 * every buffer size from 0 to one past its length the same text cut at
 * size - 1 with a NUL, the length still returned, and nothing written
 * past the buffer.
 */
#define DESCRIBE_MAX	256

static void
check_description(test_context_t *context, const fpu_config_t *config,
    const fpu_fields_t *fp, const char *expected_part, const char *what)
{
	char full[DESCRIBE_MAX], cut[DESCRIBE_MAX + 1];
	size_t length;

	length = fpu_describe(config, fp, full, sizeof(full));
	if (!TEST_REQUIRE(context, length < sizeof(full) &&
	    strlen(full) == length && all_ascii(full), "%s: a description "
	    "of %zu bytes, \"%s\"", what, length, full))
		return;
	TEST_CHECK(context, expected_part == NULL ||
	    strstr(full, expected_part) != NULL, "%s: \"%s\" does not name "
	    "\"%s\"", what, full, expected_part);
	for (size_t size = 0; size <= length + 1; size++) {
		size_t kept = size == 0 ? 0 : (size - 1 < length ? size - 1 :
		    length);

		memset(cut, '#', sizeof(cut));
		if (!TEST_REQUIRE(context, fpu_describe(config, fp, cut,
		    size) == length, "%s: the length at size %zu", what, size))
			return;
		if (!TEST_REQUIRE(context, cut[size] == '#' && (size == 0 ||
		    (bcmp(cut, full, kept) == 0 && cut[kept] == '\0')),
		    "%s: the description cut at size %zu", what, size))
			return;
	}
}

/* A dynamic field of each model: its name, shift and width. */
typedef struct dynamic_field {
	const char	*name;
	uint32_t	 shift;
	uint32_t	 width;
} dynamic_field_t;

/* The WTL3132's [WTL3132 p. 32; wtl3132-spec.sbin4]. */
static const dynamic_field_t w32_fields[] = {
	{ "aadd", 19, 5 }, { "badd", 14, 5 }, { "cadd", 9, 5 },
	{ "mbin-", 8, 1 }, { "encn", 7, 1 }, { "ioct", 5, 2 },
	{ "adst0", 4, 1 }, { "adst1", 3, 1 }, { "abin", 0, 3 },
};

/* The WTL3164's [wtl3164-spec.sbin4; NS32580 pp. 20-21]. */
static const dynamic_field_t w64_fields[] = {
	{ "aaddr", 19, 5 }, { "efaddr", 14, 5 }, { "cdaddr", 9, 5 },
	{ "baddr", 4, 5 }, { "xcnt", 0, 4 },
};

static void
describe_model(test_context_t *context, cm2_fpu_t type,
    const dynamic_field_t *fields, size_t nfields)
{
	fpu_config_t config = { .type = type, .nodes = NODES };
	const char *prefix = type == CM2_FPU_WTL3132 ? "wtl3132" : "wtl3164";
	char what[96];

	for (uint32_t s = 0; s < 512; s++) {
		fpu_fields_t fp = { .ld_stat = true, .instr = s };

		(void)snprintf(what, sizeof(what), "%s static 0x%03x", prefix,
		    s);
		check_description(context, &config, &fp, prefix, what);
		fp.dynamic = true;
		check_description(context, &config, &fp, "; ", what);
	}
	for (size_t f = 0; f < nfields; f++) {
		for (uint32_t v = 0; v < (UINT32_C(1) << fields[f].width);
		    v++) {
			fpu_fields_t fp = { .dynamic = true,
			    .instr = v << fields[f].shift };

			(void)snprintf(what, sizeof(what), "%s dynamic %s %u",
			    prefix, fields[f].name, v);
			check_description(context, &config, &fp, "dynamic",
			    what);
		}
	}
}

/*
 * fpu_describe() on every static of each model, alone and beside a
 * dynamic, and on every value of each dynamic field, every description
 * checked at every size; the names of the functions, the transfers and
 * the selects the sources give [WTL3132 pp. 12, 18, 22; WTL3164
 * pp. 152-155; wtl3164-spec.sbin4]; and a machine without FPUs, which
 * describes nothing.
 */
static void
test_describe(test_context_t *context)
{
	static const struct {
		cm2_fpu_t	 type;
		bool		 ld_stat;
		uint32_t	 instr;
		const char	*named;
	} named[] = {
		{ CM2_FPU_WTL3132, true, 0x030, "static fadd" },
		{ CM2_FPU_WTL3132, true, 0x0f0, "static fmac cwen-" },
		{ CM2_FPU_WTL3132, true, 0x040, "static reserved" },
		{ CM2_FPU_WTL3132, true, 0x000, "static misc" },
		{ CM2_FPU_WTL3132, false, 0x60, "ioct fload" },
		{ CM2_FPU_WTL3132, false, 0x06, "abin 2.0" },
		{ CM2_FPU_WTL3164, true, W64_FADD, "static fadd abin aain" },
		{ CM2_FPU_WTL3164, true, W64_MONADIC, "static monadic" },
		{ CM2_FPU_WTL3164, true, 0x060, "static reserved" },
		{ CM2_FPU_WTL3164, false, 0x1, "xcnt store-low" },
		{ CM2_FPU_WTL3164, false, 0xf, "xcnt x-int" },
	};
	fpu_config_t none = { .type = CM2_FPU_NONE };
	fpu_fields_t fp = { .ld_stat = true, .dynamic = true, .instr = 0x30 };
	char buf[8] = "#";

	describe_model(context, CM2_FPU_WTL3132, w32_fields,
	    CM2_NITEMS(w32_fields));
	describe_model(context, CM2_FPU_WTL3164, w64_fields,
	    CM2_NITEMS(w64_fields));
	for (size_t i = 0; i < CM2_NITEMS(named); i++) {
		fpu_config_t config = { .type = named[i].type, .nodes = NODES };
		fpu_fields_t f = { .ld_stat = named[i].ld_stat,
		    .dynamic = !named[i].ld_stat, .instr = named[i].instr };

		check_description(context, &config, &f, named[i].named,
		    named[i].named);
	}
	TEST_CHECK(context, fpu_describe(&none, &fp, buf, sizeof(buf)) == 0 &&
	    buf[0] == '\0', "a machine without FPUs described its fields");
}

static const test_case_t cases[] = {
	TEST_CASE(test_may_stop_fields_only),
	TEST_CASE(test_check_state_relations),
	TEST_CASE(test_w32_window_edges),
	TEST_CASE(test_w64_result_edges),
	TEST_CASE(test_w64_long_edges),
	TEST_CASE(test_taken_stage),
	TEST_CASE(test_describe),
};

int
main(void)
{
	return (test_main("fpu_state", cases, CM2_NITEMS(cases)));
}

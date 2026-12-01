/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * What the FPU models' files share (docs/design-fpu.md): the generated
 * control structs, the written classes, the stages' positions, the load
 * list, the record funnel, and each model's hooks, which fpu.c calls
 * through its dispatch by FPU type. Only src/fpu and the models' tests
 * include it.
 */

#ifndef CM2_FPU_FPU_IMPL_H
#define CM2_FPU_FPU_IMPL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/error.h>
#include <cm2/inference.h>

#include "array/part.h"
#include "fpu/fpu.h"
#include "fpu/fpu_arith.h"
#include "sprint/sprint_state_types_gen.h"

/*
 * The models' latencies, in words from the acting word a to the clock at
 * whose end the work takes effect (design-fpu.md 5.1, 6.1, 6.2): the one
 * description the models' schedules, the restore relation's stage windows
 * and the stage rings' static assertions in fpu.c derive from.
 */
#define FPU_W32_RESULT_LATENCY		2	/* an arithmetic result */
#define FPU_W32_DRIVE_LATENCY		0	/* an fstore's or fstsr's word */
#define FPU_W64_RESULT_LATENCY		2	/* a result, a compare's code, a
						   chained product and sum */
#define FPU_W64_DRIVE_LATENCY		1	/* a store's word */
/*
 * The divide unit's at twice CLK [WTL3164 p. 60] (wtl3164-divide-timing):
 * the issue to the word in whose second half the result is written, from
 * which its first user may issue through the bypass, when its unload
 * waits for no multiplier word.
 */
#define FPU_W64_DIV_SINGLE_LATENCY	10
#define FPU_W64_SQRT_SINGLE_LATENCY	16
#define FPU_W64_DIV_DOUBLE_LATENCY	17
#define FPU_W64_SQRT_DOUBLE_LATENCY	30
#define FPU_W64_LONG_LATENCY_MIN	FPU_W64_DIV_SINGLE_LATENCY
#define FPU_W64_LONG_LATENCY_MAX	FPU_W64_SQRT_DOUBLE_LATENCY

/*
 * The kinds of stage, in the order settling and commit apply the stages
 * of one clock: the long stage before the result stage, so that a result
 * stage's write wins over a long operation's [WTL3164 p. 45].
 */
typedef enum fpu_stage_kind {
	FPU_STAGE_LONG,
	FPU_STAGE_RESULT
} fpu_stage_kind_t;

/* A stage's position: its clock modulo its ring (design-fpu.md 5.1). */
static inline uint32_t
fpu_result_position(uint64_t clock)
{
	return ((uint32_t)(clock % FPU_RESULT_STAGES));
}

static inline uint32_t
fpu_drive_position(uint64_t clock)
{
	return ((uint32_t)(clock % FPU_DRIVE_STAGES));
}

static inline uint32_t
fpu_bank_position(uint64_t clock)
{
	return ((uint32_t)(clock % FPU_BANKS));
}

/* Whether a stage holds work: an empty one is all zero. */
static inline bool
fpu_result_full(const fpu_result_t *stage)
{
	return (stage->writes != 0);
}

/* The section's written classes. */
static inline bool
fpu_class_written(const fpu_control_t *control, uint32_t class)
{
	return ((control->written[class / 64] >> (class % 64) & 1) != 0);
}

static inline void
fpu_set_written(fpu_control_t *control, uint32_t class)
{
	control->written[class / 64] |= UINT64_C(1) << (class % 64);
}

/* The even chip of node n, which names the node in records and stops. */
static inline uint32_t
fpu_chip(uint32_t n)
{
	return (2 * n);
}

/*
 * Record an inference in the receive, naming node n's even chip or, with
 * CM2_ARRAY_NO_CHIP, the fields alone. Settling has no step and records
 * nothing (invariant I4), so a NULL step records nothing.
 */
void		fpu_record(const fpu_range_t *range, cm2_inference_t inference,
		    uint32_t n);

/* The value slot of load k for node n. */
static inline uint32_t *
fpu_load_value(const fpu_range_t *range, uint32_t k, uint32_t n)
{
	return (&range->nodes.load_value[fpu_at(n, FPU_LOADS_MAX, k)]);
}

/*
 * Fail the step for a bug in the model, never a guest's doing: the step
 * is discarded and the array reports an internal error. A range without
 * a step (a benchmark driving the model directly) has nothing to fail
 * and ends the process.
 */
void		fpu_fail(const fpu_range_t *range, const char *format, ...)
		    CM2_PRINTFLIKE(2, 3);

/*
 * Add a load to the step's list and return its index, the caller filling
 * each node's value. A load whose target the configured model does not
 * have, or a word that made more than FPU_LOADS_MAX, is a bug in the
 * model and fails the step (fpu_fail()); the index returned then is a
 * valid slot the discarded step may scribble. So each model's commit
 * meets only its own targets.
 */
uint32_t	fpu_add_load(fpu_range_t *range, fpu_load_target_t target,
		    fpu_load_part_t part, uint32_t index);

/*
 * The index of the latest load in the step's list with this target and
 * index, any part, or -1: a register or temporary read "through the load
 * list" sees the word's own loads as they will land.
 */
int		fpu_find_load(const fpu_range_t *range,
		    fpu_load_target_t target, uint32_t index);

/*
 * Whether a stage the receive is about to write is free in the current
 * control state, as invariant I5 guarantees; a taken one fails the array
 * with CM2_ERR_INTERNAL, naming the stage, its position and the clock.
 */
bool		fpu_stage_free(const fpu_range_t *range, const char *stage,
		    uint32_t position, bool full, uint64_t clock);

/* A full stage due by some clock. */
typedef struct fpu_due {
	uint64_t		 clock;
	fpu_stage_kind_t	 kind;
	uint32_t		 position;
	const fpu_result_t	*stage;
} fpu_due_t;

#define FPU_DUE_MAX	(FPU_LONG_STAGES + FPU_RESULT_STAGES)

/*
 * The full stages whose clocks lie in [first, limit], in the order they
 * land: by clock, then by kind. Settling, commit and every read of the
 * end of a word take the order from here alone. Returns their number.
 */
uint32_t	fpu_stages_due(const fpu_control_t *control, uint64_t first,
		    uint64_t limit, fpu_due_t due[FPU_DUE_MAX]);

/* --- The WTL3132 (wtl3132.c) ----------------------------------------- */

void		w32_apply(const fpu_range_t *range, fpu_control_t *control,
		    const fpu_result_t *stage, uint32_t position);
void		w32_settle_form(fpu_range_t *range, uint64_t c,
		    const uint32_t *bus, fpu_bus_t source);
void		w32_word(fpu_range_t *range, const fpu_fields_t *fp,
		    uint64_t c, const uint32_t *bus, fpu_bus_t source);
uint32_t	w32_status_lines(const fpu_range_t *range, uint64_t c,
		    uint8_t *lines);
void		w32_commit(fpu_range_t *range);
cm2_status_t	w32_check_state(const fpu_control_t *control,
		    const fpu_nodes_t *nodes, uint32_t first, uint32_t count,
		    uint64_t n, cm2_error_t *error);
size_t		w32_describe(const fpu_fields_t *fp, char *buf, size_t size);

/* --- The WTL3164 (wtl3164.c) ----------------------------------------- */

void		w64_apply(const fpu_range_t *range, fpu_control_t *control,
		    const fpu_result_t *stage, fpu_stage_kind_t kind,
		    uint32_t position);
void		w64_word(fpu_range_t *range, const fpu_fields_t *fp,
		    uint64_t c, const uint32_t *bus, fpu_bus_t source);
uint32_t	w64_status_lines(const fpu_range_t *range, uint64_t c,
		    uint8_t *lines);
void		w64_commit(fpu_range_t *range, uint64_t c);
fpu_may_stop_t	w64_may_stop(const fpu_fields_t *fp);
cm2_status_t	w64_check_state(const fpu_control_t *control,
		    const fpu_nodes_t *nodes, uint32_t first, uint32_t count,
		    uint64_t n, cm2_error_t *error);
size_t		w64_describe(const fpu_fields_t *fp, char *buf, size_t size);

/*
 * The WTL3164's code word C41..C0 as the boards drive it from the static
 * and dynamic latches, C3..C0 zero (wtl3164.c).
 */
uint64_t	w64_code_word(uint32_t static_field, uint32_t dynamic_field);

/* What an encoding of the WTL3164's listing does when it issues. */
typedef enum w64_kind {
	W64_KIND_NOP,		/* nothing beyond its transfer */
	W64_KIND_RESULT,	/* one unit's result, or a compare's code and
				   condition, at w + 2 */
	W64_KIND_LONG,		/* the divide unit's result, at w + L */
	W64_KIND_CONCURRENT,	/* a product and a sum of the selects, at
				   w + 2 */
	W64_KIND_CHAINED,	/* a product and a sum with a latch, at
				   w + 2 */
	W64_KIND_RESET,		/* SR0 to SR11 zero */
	W64_KIND_EXCR,		/* issue the code register's word */
	W64_KIND_CODE_STORE,
	W64_KIND_CODE_LOAD,
	W64_KIND_STATUS_STORE,
	W64_KIND_STATUS_LOAD
} w64_kind_t;

/*
 * A row's operand by its select [WTL3164 pp. 152-153]: R[AADD] or X for
 * AAIN and MAIN, R[BADD] or Y for ABIN and MBIN.
 */
typedef enum w64_select {
	W64_SEL_NONE,
	W64_SEL_MAIN,
	W64_SEL_MBIN,
	W64_SEL_AAIN,
	W64_SEL_ABIN
} w64_select_t;

/*
 * A row's precision: single-precision operands and result, bits 63:32 of
 * a register; double-precision ones, the whole register; or an integer
 * or logical function's, which read the whole register and have no
 * floating format [p. 42].
 */
typedef enum w64_precision {
	W64_SINGLE,
	W64_DOUBLE,
	W64_INTEGER
} w64_precision_t;

/*
 * One encoding of the WTL3164's instruction listing [WTL3164 pp. 152-155].
 * A code word w is this row when (w & mask) == value; no two rows match
 * one word, which a unit test checks.
 */
typedef struct w64_function {
	uint64_t	mask;		/* the code word bits the row fixes */
	uint64_t	value;		/* their values, zero outside mask */
	const char	*mnemonic;	/* the listing's, for traces */
	uint8_t		kind;		/* w64_kind_t */
	uint8_t		op;		/* w64_operation_t: what it computes;
					   a chained row's add */
	uint8_t		product;	/* w64_operation_t: a chained row's
					   product */
	uint8_t		a;		/* w64_select_t: the first operand */
	uint8_t		b;		/* w64_select_t: the second */
	bool		v_first;	/* a chained row's add takes V, its
					   latch or R[BADD], as its first
					   operand and R[AADD] as its second */
	uint8_t		precision;	/* w64_precision_t */
	uint16_t	writes;		/* FPU_WRITE_ bits of its stage */
	bool		remembered;	/* the chip writes it into the code
					   register [p. 87] */
} w64_function_t;

extern const w64_function_t	w64_functions[];
extern const size_t		w64_function_count;

/* The row a code word is, or NULL for a reserved encoding. */
const w64_function_t *w64_decode(uint64_t word);

/* --- The host fast path (fpu_fast.c) ---------------------------------- */

/* The operations the fast path computes, on single-precision values. */
typedef enum fpu_fast_op {
	FPU_FAST_ADD,			/* a + b */
	FPU_FAST_SUB,			/* a - b */
	FPU_FAST_MUL,			/* a x b */
	FPU_FAST_NEG_MUL		/* -(a x b) */
} fpu_fast_op_t;

/* The lanes the fast path takes at most in one call: one block's. */
#define FPU_FAST_LANES	FPU_BLOCK_NODES

/*
 * Compute the lanes inside the domain (design-fpu.md 6.4): both operands
 * normal, the host's result's exponent field 2 to 254. For each lane j
 * below count it sets bit j of the returned mask when the lane is in the
 * domain, with value[j] its result and inexact[j] whether the result is
 * inexact; other lanes' outputs are unspecified and go to the wrapper.
 * The host's floating-point environment is set on entry and restored on
 * exit.
 */
uint32_t	fpu_fast_lanes(fpu_fast_op_t op, const uint32_t *a,
		    const uint32_t *b, uint32_t count, uint32_t *value,
		    bool *inexact);

/*
 * The outcome each wrapper gives an in-domain lane whose fast-path result
 * is value (and inexact): the definition the fast path is tested against
 * (tests/test_fpu_fast.c). sr2 is the WTL3164 node's enables.
 */
void		w32_fast_outcome(uint32_t value, w32_outcome_t *out);
void		w64_fast_outcome(uint32_t value, bool inexact, uint8_t sr2,
		    w64_outcome_t *out);

#endif /* CM2_FPU_FPU_IMPL_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FPU models' shared machinery (docs/design-fpu.md 5, 6.5, 7.1): the
 * dispatch of each call by FPU type, the stage table and its windows,
 * settling, the latches, the float-bus drive, the restore relations the
 * two models share, the storage of the node arrays and the saved form's
 * gather and scatter. The Weitek rules live in wtl3132.c and wtl3164.c.
 *
 * Work in flight sits in fixed stages of the control state, each
 * selected by the clock at whose end it takes effect. A stage's
 * canonical window is the set of clocks it can hold between bundles
 * N - 1 and N, in the state settled to N; each ring holds one clock more
 * than its widest window, and the clock a receive at c writes is the one
 * just past the window, whose previous occupant settling to c applied.
 * So the stage a receive writes is free by construction (invariant I5),
 * which the assertions below tie to the models' latencies.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/inference.h>

#include "array/part.h"
#include "core/internal.h"
#include "core/schema.h"
#include "fpu/fpu.h"
#include "fpu/fpu_impl.h"
#include "fpu/fpu_state.h"

/*
 * The stage rings against the latencies of fpu_impl.h. A result due at
 * a + L in a ring of L + 1 takes the position whose last occupant was due
 * at a - 1, which settling to a applied; a store's drive due at a + L
 * must miss the window's L + 1 clocks a - 1 to a + L - 1.
 */
_Static_assert(FPU_RESULT_STAGES == FPU_W32_RESULT_LATENCY + 1 &&
    FPU_RESULT_STAGES == FPU_W64_RESULT_LATENCY + 1,
    "a result ring holds one clock more than its window");
_Static_assert(FPU_DRIVE_STAGES >= FPU_W32_DRIVE_LATENCY + 2 &&
    FPU_DRIVE_STAGES >= FPU_W64_DRIVE_LATENCY + 2,
    "a drive ring holds its window and the clock a receive writes");
/*
 * A long issue at c is accepted only while every long operation in flight
 * lands by c + 1, so behind an accepted issue at most one stage is full,
 * the issue taking the other. That needs every latency to be at least 3:
 * an operation accepted at c then lands at c + 3 or later, so a long
 * issue in the next word, c + 1, finds it landing at its own c + 2 or
 * later and is ignored.
 */
_Static_assert(FPU_LONG_STAGES == 2 && FPU_W64_LONG_LATENCY_MIN >= 3,
    "an accepted long issue finds one long stage free");
_Static_assert(FPU_W64_SQRT_SINGLE_LATENCY >= FPU_W64_LONG_LATENCY_MIN &&
    FPU_W64_SQRT_SINGLE_LATENCY <= FPU_W64_LONG_LATENCY_MAX &&
    FPU_W64_DIV_DOUBLE_LATENCY >= FPU_W64_LONG_LATENCY_MIN &&
    FPU_W64_DIV_DOUBLE_LATENCY <= FPU_W64_LONG_LATENCY_MAX,
    "every long latency lies within the long window");

/* --- Shared helpers ---------------------------------------------------- */

void
fpu_record(const fpu_range_t *range, cm2_inference_t inference, uint32_t n)
{
	if (range->step == NULL)
		return;
	array_record(range->step, inference, n == CM2_ARRAY_NO_CHIP ?
	    CM2_ARRAY_NO_CHIP : fpu_chip(n));
}

void
fpu_fail(const fpu_range_t *range, const char *format, ...)
{
	char message[CM2_ERROR_MESSAGE_MAX];
	va_list arguments;

	va_start(arguments, format);
	(void)vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);
	if (range->step == NULL)
		cm2_fatal("%s", message);
	array_fail(range->step, "%s", message);
}

/* Whether the configured model has a load target. */
static bool
model_loads(cm2_fpu_t type, fpu_load_target_t target)
{
	switch (target) {
	case FPU_LOAD_REG:
		return (true);
	case FPU_LOAD_STATUS:
		return (type == CM2_FPU_WTL3132);
	case FPU_LOAD_X:
	case FPU_LOAD_Y:
	case FPU_LOAD_SR:
	case FPU_LOAD_SR_CLEAR:
	case FPU_LOAD_SOURCE:
		return (type == CM2_FPU_WTL3164);
	}
	return (false);
}

uint32_t
fpu_add_load(fpu_range_t *range, fpu_load_target_t target,
    fpu_load_part_t part, uint32_t index)
{
	fpu_loads_t *loads = range->loads;
	uint32_t k = loads->nloads;

	if (k >= FPU_LOADS_MAX) {
		fpu_fail(range, "fpu: a word made more than %d loads",
		    FPU_LOADS_MAX);
		return (FPU_LOADS_MAX - 1);
	}
	if (!model_loads(range->config->type, target)) {
		fpu_fail(range, "fpu: a load of target %d on FPU type %d",
		    (int)target, (int)range->config->type);
		return (k);
	}
	loads->load[k].target = target;
	loads->load[k].part = part;
	loads->load[k].index = (uint8_t)index;
	loads->nloads++;
	return (k);
}

int
fpu_find_load(const fpu_range_t *range, fpu_load_target_t target,
    uint32_t index)
{
	int found = -1;

	if (range->loads == NULL)
		return (-1);
	for (uint32_t k = 0; k < range->loads->nloads; k++) {
		if (range->loads->load[k].target == target &&
		    range->loads->load[k].index == index)
			found = (int)k;
	}
	return (found);
}

bool
fpu_stage_free(const fpu_range_t *range, const char *stage,
    uint32_t position, bool full, uint64_t clock)
{
	if (!full)
		return (true);
	fpu_fail(range, "fpu: the %s stage at position %u is taken "
	    "when the word at clock %llu writes it", stage, position,
	    (unsigned long long)clock);
	return (false);
}

/* --- Decode-time answers ------------------------------------------------ */

fpu_may_stop_t
fpu_may_stop(const fpu_config_t *config, const fpu_fields_t *fp)
{
	switch (config->type) {
	case CM2_FPU_WTL3132:
		return (FPU_MAY_STOP_NONE);
	case CM2_FPU_WTL3164:
		return (w64_may_stop(fp));
	case CM2_FPU_NONE:
		break;
	}
	return (FPU_MAY_STOP_NONE);
}

/* --- Settling ----------------------------------------------------------- */

/* Whether a lands before b: by clock, then by the kinds' order. */
static bool
due_before(const fpu_due_t *a, const fpu_due_t *b)
{
	if (a->clock != b->clock)
		return (a->clock < b->clock);
	return (a->kind < b->kind);
}

static fpu_result_t *
stage_of(fpu_control_t *control, fpu_stage_kind_t kind, uint32_t position)
{
	switch (kind) {
	case FPU_STAGE_LONG:
		return (&control->longop[position]);
	case FPU_STAGE_RESULT:
		return (&control->result[position]);
	}
	cm2_fatal("fpu: stage kind %d", (int)kind);
}

/* At most FPU_DUE_MAX stages are full, so an insertion sort orders them. */
uint32_t
fpu_stages_due(const fpu_control_t *control, uint64_t first, uint64_t limit,
    fpu_due_t due[FPU_DUE_MAX])
{
	static const struct {
		fpu_stage_kind_t	kind;
		uint32_t		stages;
	} kinds[] = {
		{ FPU_STAGE_LONG, FPU_LONG_STAGES },
		{ FPU_STAGE_RESULT, FPU_RESULT_STAGES },
	};
	uint32_t count = 0;

	for (size_t k = 0; k < CM2_NITEMS(kinds); k++) {
		for (uint32_t p = 0; p < kinds[k].stages; p++) {
			const fpu_result_t *stage = kinds[k].kind ==
			    FPU_STAGE_LONG ? &control->longop[p] :
			    &control->result[p];
			fpu_due_t entry;
			uint32_t at;

			if (!fpu_result_full(stage) || stage->clock < first ||
			    stage->clock > limit)
				continue;
			entry = (fpu_due_t){ stage->clock, kinds[k].kind, p,
			    stage };
			for (at = count; at > 0 && due_before(&entry,
			    &due[at - 1]); at--)
				due[at] = due[at - 1];
			due[at] = entry;
			count++;
		}
	}
	return (count);
}

/*
 * Apply every full stage due at or before `limit` to the range's nodes,
 * in the order fpu_stages_due() gives; each applied stage is emptied.
 */
static void
apply_due(fpu_range_t *range, uint64_t limit)
{
	fpu_control_t *control = range->control;
	fpu_due_t due[FPU_DUE_MAX];
	uint32_t count = fpu_stages_due(control, 0, limit, due);

	for (uint32_t i = 0; i < count; i++) {
		fpu_result_t *stage = stage_of(control, due[i].kind,
		    due[i].position);

		switch (range->config->type) {
		case CM2_FPU_WTL3132:
			w32_apply(range, control, stage, due[i].position);
			break;
		case CM2_FPU_WTL3164:
			w64_apply(range, control, stage, due[i].kind,
			    due[i].position);
			break;
		case CM2_FPU_NONE:
			break;
		}
		bzero(stage, sizeof(*stage));
	}
}

/* The drive stage holding clock t, or NULL. */
static fpu_drive_t *
drive_at(fpu_control_t *control, uint64_t t)
{
	fpu_drive_t *drive = &control->drive[fpu_drive_position(t)];

	return (drive->valid && drive->clock == t ? drive : NULL);
}

/* Each node's word a drive puts on the bus, from the model's slots. */
static uint32_t
drive_word(const fpu_range_t *range, uint32_t position, uint32_t n)
{
	size_t at = fpu_at(n, FPU_DRIVE_STAGES, position);

	return (range->config->type == CM2_FPU_WTL3132 ?
	    range->nodes.w32_drive[at] : range->nodes.w64_drive[at]);
}

/*
 * Settling to c (design-fpu.md 6.5): results due by c - 2; drives whose
 * bus cycle has passed; on a WTL3132, the instruction of cycle c - 1,
 * formed from the latches with the FPU's own drive of that cycle, or an
 * undriven bus, when the part did not act then; then results due at
 * c - 1. A drive with clock c - 1 stays: its word is word c's bus.
 */
void
fpu_settle(fpu_range_t *range, uint64_t c)
{
	fpu_control_t *control = range->control;
	uint32_t bus[FPU_BLOCK_NODES];
	uint32_t words_position = 0;
	fpu_drive_t *formed_bus = NULL;
	bool form;

	if (c == 0)
		return;
	if (c >= 2)
		apply_due(range, c - 2);

	form = range->config->type == CM2_FPU_WTL3132 &&
	    (!control->pending.valid || control->pending.clock < c - 1);
	if (c >= 2) {
		formed_bus = drive_at(control, c - 2);
		words_position = fpu_drive_position(c - 2);
	}
	if (form) {
		/*
		 * Form block by block, so the bus words fit one block's
		 * scratch; forming reads and writes node n alone.
		 */
		for (uint32_t done = 0; done < range->count;
		    done += FPU_BLOCK_NODES) {
			fpu_range_t part = *range;
			uint32_t lanes = range->count - done;

			if (lanes > FPU_BLOCK_NODES)
				lanes = FPU_BLOCK_NODES;
			part.first = range->first + done;
			part.count = lanes;
			for (uint32_t j = 0; j < lanes; j++)
				bus[j] = formed_bus != NULL ? drive_word(range,
				    words_position, part.first + j) :
				    FPU_BUS_UNDRIVEN_WORD;
			w32_settle_form(&part, c, bus, formed_bus != NULL ?
			    FPU_BUS_FPU : FPU_BUS_UNDRIVEN);
		}
	}

	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++) {
		fpu_drive_t *drive = &control->drive[p];

		if (drive->valid && drive->clock + 2 <= c)
			bzero(drive, sizeof(*drive));
	}
	apply_due(range, c - 1);
}

/* --- The receive --------------------------------------------------------- */

bool
fpu_bus_drive(const fpu_range_t *range, uint64_t c, uint32_t *words)
{
	const fpu_drive_t *drive;
	uint32_t position;

	if (c == 0)
		return (false);
	position = fpu_drive_position(c - 1);
	drive = &range->control->drive[position];
	if (!drive->valid || drive->clock != c - 1)
		return (false);
	for (uint32_t j = 0; j < range->count; j++)
		words[j] = drive_word(range, position, range->first + j);
	return (true);
}

uint32_t
fpu_status_lines(const fpu_range_t *range, uint64_t c, uint8_t *lines)
{
	switch (range->config->type) {
	case CM2_FPU_WTL3132:
		return (w32_status_lines(range, c, lines));
	case CM2_FPU_WTL3164:
		return (w64_status_lines(range, c, lines));
	case CM2_FPU_NONE:
		break;
	}
	for (uint32_t j = 0; j < range->count; j++)
		lines[j] = 0;
	return (0);
}

/*
 * The latches (design-fpu.md 6.1, 6.2): the static latch takes
 * fp_instr<8:0> in a static word, the dynamic latch fp_instr<23:0> in a
 * dynamic word, each filling its class.
 */
static void
latch_fields(fpu_control_t *next, const fpu_fields_t *fp)
{
	if (fp->ld_stat) {
		next->static_latch = (uint16_t)(fp->instr & 0x1ff);
		fpu_set_written(next, FPU_CLASS_STATIC_LATCH);
	}
	if (fp->dynamic) {
		next->dynamic_latch = fp->instr & 0xffffff;
		fpu_set_written(next, FPU_CLASS_DYNAMIC_LATCH);
	}
}

void
fpu_word(fpu_range_t *range, const fpu_fields_t *fp, uint64_t c,
    const uint32_t *bus, fpu_bus_t source)
{
	fpu_control_t *next = range->next;
	fpu_drive_t *carried;

	*next = *range->control;
	range->loads->nloads = 0;

	/* The drive this word's bus carried has done its work. */
	if (c > 0) {
		carried = drive_at(next, c - 1);
		if (carried != NULL)
			bzero(carried, sizeof(*carried));
	}
	latch_fields(next, fp);

	switch (range->config->type) {
	case CM2_FPU_WTL3132:
		w32_word(range, fp, c, bus, source);
		return;
	case CM2_FPU_WTL3164:
		w64_word(range, fp, c, bus, source);
		return;
	case CM2_FPU_NONE:
		break;
	}
}

void
fpu_commit(fpu_range_t *range, uint64_t c)
{
	switch (range->config->type) {
	case CM2_FPU_WTL3132:
		w32_commit(range);
		break;
	case CM2_FPU_WTL3164:
		w64_commit(range, c);
		break;
	case CM2_FPU_NONE:
		break;
	}
	range->loads->nloads = 0;
}

/* --- Restore's relations ------------------------------------------------- */

/*
 * Whether a result stage is empty or holds a clock of its window at the
 * position its clock selects: lo to hi, positions by the ring of `ring`
 * (0 for the long stages, which take any position).
 */
static cm2_status_t
check_result_stage(const char *name, const fpu_result_t *stage,
    uint32_t position, uint32_t ring, uint64_t lo, uint64_t hi,
    uint16_t allowed_writes, cm2_error_t *error)
{
	if (!fpu_result_full(stage)) {
		if (stage->clock != 0 || stage->reg != 0 || stage->dreg != 0 ||
		    stage->temp != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: an "
			    "empty %s stage %u holds fields", name, position));
		return (CM2_OK);
	}
	if (stage->clock < lo || stage->clock > hi)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: %s stage "
		    "%u holds clock %llu outside its window %llu to %llu",
		    name, position, (unsigned long long)stage->clock,
		    (unsigned long long)lo, (unsigned long long)hi));
	if (ring != 0 && stage->clock % ring != position)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: %s stage "
		    "%u holds clock %llu, whose position is another", name,
		    position, (unsigned long long)stage->clock));
	if ((stage->writes & ~allowed_writes) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: %s stage "
		    "%u writes 0x%03x, beyond the model's", name, position,
		    stage->writes));
	if (((stage->writes & FPU_WRITE_REG) == 0 && stage->reg != 0) ||
	    ((stage->writes & FPU_WRITE_DREG) == 0 && stage->dreg != 0))
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: %s stage "
		    "%u names a register it does not write", name, position));
	if ((stage->writes & FPU_WRITE_TEMP) == 0 && stage->temp != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: %s stage "
		    "%u names a temporary it does not write", name,
		    position));
	return (CM2_OK);
}

/* The window's low edge at N, clamped at 0. */
static uint64_t
window_low(uint64_t n, uint64_t back)
{
	return (n >= back ? n - back : 0);
}

/*
 * The spacing of two full long stages. The divide unit accepts a long
 * issue at c only while every operation in flight lands by c + 1 [WTL3164
 * p. 60], and the unload's delay moves only one due at c + 2, so the
 * state at N holds two only as a run leaves them: the earlier issued
 * before the later and accepted beside it, due at N, and the later
 * issued at N - 1, due from N - 1 + 10, N + 9. Two stages with one clock
 * are a case of either break.
 */
static cm2_status_t
check_long_spacing(const fpu_control_t *control, uint64_t n,
    cm2_error_t *error)
{
	const fpu_result_t *first = &control->longop[0];
	const fpu_result_t *second = &control->longop[1];
	uint64_t earlier, later;

	if (!fpu_result_full(first) || !fpu_result_full(second))
		return (CM2_OK);
	earlier = first->clock < second->clock ? first->clock : second->clock;
	later = first->clock < second->clock ? second->clock : first->clock;
	if (earlier != n)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: long "
		    "stages due at %llu and %llu break the divide unit's "
		    "spacing: the earlier is not due at N = %llu",
		    (unsigned long long)first->clock,
		    (unsigned long long)second->clock,
		    (unsigned long long)n));
	if (later < n + FPU_W64_LONG_LATENCY_MIN - 1)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: long "
		    "stages due at %llu and %llu break the divide unit's "
		    "spacing: the later is before N + %u",
		    (unsigned long long)first->clock,
		    (unsigned long long)second->clock,
		    (unsigned int)(FPU_W64_LONG_LATENCY_MIN - 1)));
	return (CM2_OK);
}

/*
 * The stage relations both models share (design-fpu.md 5.4), against N,
 * each window running to the latest clock a word before N can schedule,
 * by the latencies of fpu_impl.h: result stages in N, N + 1; long stages
 * in N to N + 29, two full only with the divide unit's spacing; drives in
 * N - 1 (and N on the WTL3164) at their clock's position.
 */
static cm2_status_t
check_stages(const fpu_config_t *config, const fpu_control_t *control,
    uint64_t n, cm2_error_t *error)
{
	bool w64 = config->type == CM2_FPU_WTL3164;
	uint32_t result_latency = w64 ? FPU_W64_RESULT_LATENCY :
	    FPU_W32_RESULT_LATENCY;
	uint32_t drive_latency = w64 ? FPU_W64_DRIVE_LATENCY :
	    FPU_W32_DRIVE_LATENCY;
	uint16_t result_writes, long_writes;
	cm2_status_t status;
	uint64_t drive_hi;

	result_writes = w64 ? (FPU_WRITE_REG | FPU_WRITE_DREG | FPU_WRITE_TEMP |
	    FPU_WRITE_FLAGS | FPU_WRITE_CODE | FPU_WRITE_CARRY |
	    FPU_WRITE_FPCN | FPU_WRITE_TAKEN) : (FPU_WRITE_REG |
	    FPU_WRITE_TEMP | FPU_WRITE_FLAGS | FPU_WRITE_STATUS |
	    FPU_WRITE_KEEP | FPU_WRITE_CONDITION | FPU_WRITE_STICKY);
	long_writes = w64 ? (FPU_WRITE_DREG | FPU_WRITE_FLAGS |
	    FPU_WRITE_CODE | FPU_WRITE_TAKEN) : 0;

	for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++) {
		status = check_result_stage("result", &control->result[p], p,
		    FPU_RESULT_STAGES, n, n + result_latency - 1,
		    result_writes, error);
		if (status != CM2_OK)
			return (status);
	}
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		const fpu_result_t *stage = &control->longop[p];

		status = check_result_stage("long", stage, p, 0, n, n +
		    FPU_W64_LONG_LATENCY_MAX - 1, long_writes, error);
		if (status != CM2_OK)
			return (status);
	}
	status = check_long_spacing(control, n, error);
	if (status != CM2_OK)
		return (status);

	drive_hi = window_low(n, 1) + drive_latency;
	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++) {
		const fpu_drive_t *drive = &control->drive[p];

		if (!drive->valid) {
			if (drive->clock != 0)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "fpu: an empty drive stage %u holds a "
				    "clock", p));
			continue;
		}
		if (n == 0 || drive->clock < window_low(n, 1) ||
		    drive->clock > drive_hi ||
		    fpu_drive_position(drive->clock) != p)
			return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: "
			    "drive stage %u holds clock %llu outside its "
			    "window or position", p,
			    (unsigned long long)drive->clock));
	}
	return (CM2_OK);
}

cm2_status_t
fpu_check_state(const fpu_config_t *config, const fpu_control_t *control,
    const fpu_nodes_t *nodes, uint32_t first, uint32_t count, uint64_t n,
    cm2_error_t *error)
{
	cm2_status_t status;

	switch (config->type) {
	case CM2_FPU_NONE:
		return (CM2_OK);
	case CM2_FPU_WTL3132:
	case CM2_FPU_WTL3164:
		break;
	}
	status = check_stages(config, control, n, error);
	if (status != CM2_OK)
		return (status);
	/*
	 * A class its section has not written reads 0 (fpu-power-up-zero),
	 * so it holds 0: the latches here, the models' own classes in their
	 * checks.
	 */
	if ((!fpu_class_written(control, FPU_CLASS_STATIC_LATCH) &&
	    control->static_latch != 0) ||
	    (!fpu_class_written(control, FPU_CLASS_DYNAMIC_LATCH) &&
	    control->dynamic_latch != 0))
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: a latch "
		    "holds a value its written bit says was never written"));
	switch (config->type) {
	case CM2_FPU_WTL3132:
		return (w32_check_state(control, nodes, first, count, n,
		    error));
	case CM2_FPU_WTL3164:
		return (w64_check_state(control, nodes, first, count, n,
		    error));
	case CM2_FPU_NONE:
		break;
	}
	return (CM2_OK);
}

/* --- Traces --------------------------------------------------------------- */

size_t
fpu_describe(const fpu_config_t *config, const fpu_fields_t *fp, char *buf,
    size_t size)
{
	switch (config->type) {
	case CM2_FPU_WTL3132:
		return (w32_describe(fp, buf, size));
	case CM2_FPU_WTL3164:
		return (w64_describe(fp, buf, size));
	case CM2_FPU_NONE:
		break;
	}
	if (size > 0)
		buf[0] = '\0';
	return (0);
}

/* --- Storage --------------------------------------------------------------- */

/*
 * Each model's node arrays as (member, elements per node), widest elements
 * first, so each array stays aligned behind the one before it.  The one list
 * drives both the size and the placement, so the two cannot disagree.
 */
#define W32_NODE_ARRAYS(X)						\
	X(w32_reg, 32)							\
	X(w32_treg, 3)							\
	X(w32_result, FPU_RESULT_STAGES)				\
	X(w32_drive, FPU_DRIVE_STAGES)					\
	X(w32_operand, FPU_BANKS * FPU_OPERANDS)			\
	X(load_value, FPU_LOADS_MAX)					\
	X(w32_flags, 1)							\
	X(w32_result_flags, FPU_RESULT_STAGES)

#define W64_NODE_ARRAYS(X)						\
	X(w64_reg, 32)							\
	X(w64_xyt, 4)							\
	X(w64_result_c, FPU_RESULT_STAGES)				\
	X(w64_result_d, FPU_RESULT_STAGES)				\
	X(w64_longop, FPU_LONG_STAGES)					\
	X(w64_drive, FPU_DRIVE_STAGES)					\
	X(load_value, FPU_LOADS_MAX)					\
	X(w64_sr, 12)							\
	X(w64_lines, 1)							\
	X(w64_result_exc, FPU_RESULT_STAGES)				\
	X(w64_longop_exc, FPU_LONG_STAGES)				\
	X(w64_result_code, FPU_RESULT_STAGES)				\
	X(w64_longop_code, FPU_LONG_STAGES)

/* The element size of one fpu_nodes_t member, without an object. */
#define NODE_ELEMENT_SIZE(member)	sizeof(*((fpu_nodes_t *)0)->member)

/* An array's bytes: every node of every block, a multiple of 32. */
static size_t
array_bytes(size_t element_size, uint32_t elements, uint32_t blocks)
{
	return ((size_t)blocks * 32 * elements * element_size);
}

/* Hands out the next `bytes` of the storage block and advances past them. */
static void *
take(uint8_t **at, size_t bytes)
{
	void *start = *at;

	*at += bytes;
	return (start);
}

#define ADD_ARRAY_BYTES(member, count)					\
	bytes += array_bytes(NODE_ELEMENT_SIZE(member), (count), blocks);

size_t
fpu_node_arrays_bytes(cm2_fpu_t type, uint32_t blocks)
{
	size_t bytes = 0;

	switch (type) {
	case CM2_FPU_WTL3132:
		W32_NODE_ARRAYS(ADD_ARRAY_BYTES)
		break;
	case CM2_FPU_WTL3164:
		W64_NODE_ARRAYS(ADD_ARRAY_BYTES)
		break;
	case CM2_FPU_NONE:
		break;
	}
	return (bytes);
}

/*
 * Each placement is a typed assignment: take() returns void *, which
 * converts to the member's own pointer type.
 */
#define PLACE_ARRAY(member, count)					\
	nodes->member = take(&at,					\
	    array_bytes(NODE_ELEMENT_SIZE(member), (count), blocks));

void
fpu_node_arrays_place(cm2_fpu_t type, uint32_t blocks, void *base,
    fpu_nodes_t *nodes)
{
	uint8_t *at = base;

	bzero(nodes, sizeof(*nodes));
	switch (type) {
	case CM2_FPU_WTL3132:
		W32_NODE_ARRAYS(PLACE_ARRAY)
		break;
	case CM2_FPU_WTL3164:
		W64_NODE_ARRAYS(PLACE_ARRAY)
		break;
	case CM2_FPU_NONE:
		break;
	}
}

/* --- The saved form ---------------------------------------------------------- */

void
fpu_gather_w32(const fpu_control_t *control, const fpu_nodes_t *nodes,
    uint32_t n, wtl3132_node_t *element)
{
	uint32_t bank = control->pending.valid ?
	    fpu_bank_position(control->pending.clock) : FPU_BANKS;

	bzero(element, sizeof(*element));
	for (uint32_t r = 0; r < 32; r++)
		element->reg[r] = nodes->w32_reg[fpu_at(n, 32, r)];
	for (uint32_t t = 0; t < 3; t++)
		element->treg[t] = nodes->w32_treg[fpu_at(n, 3, t)];
	element->flags = nodes->w32_flags[n];
	for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++) {
		if (!fpu_result_full(&control->result[p]))
			continue;
		element->result[p] = nodes->w32_result[fpu_at(n,
		    FPU_RESULT_STAGES, p)];
		element->result_flags[p] = nodes->w32_result_flags[fpu_at(n,
		    FPU_RESULT_STAGES, p)];
	}
	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++) {
		if (control->drive[p].valid)
			element->drive[p] = nodes->w32_drive[fpu_at(n,
			    FPU_DRIVE_STAGES, p)];
	}
	if (bank < FPU_BANKS) {
		for (uint32_t s = 0; s < FPU_OPERANDS; s++) {
			uint32_t k = FPU_OPERANDS * bank + s;

			element->operand[k] = nodes->w32_operand[fpu_at(n,
			    FPU_BANKS * FPU_OPERANDS, k)];
		}
	}
}

void
fpu_scatter_w32(const fpu_nodes_t *nodes, uint32_t n,
    const wtl3132_node_t *element)
{
	for (uint32_t r = 0; r < 32; r++)
		nodes->w32_reg[fpu_at(n, 32, r)] = element->reg[r];
	for (uint32_t t = 0; t < 3; t++)
		nodes->w32_treg[fpu_at(n, 3, t)] = element->treg[t];
	nodes->w32_flags[n] = element->flags;
	for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++) {
		nodes->w32_result[fpu_at(n, FPU_RESULT_STAGES, p)] =
		    element->result[p];
		nodes->w32_result_flags[fpu_at(n, FPU_RESULT_STAGES, p)] =
		    element->result_flags[p];
	}
	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++)
		nodes->w32_drive[fpu_at(n, FPU_DRIVE_STAGES, p)] =
		    element->drive[p];
	for (uint32_t k = 0; k < FPU_BANKS * FPU_OPERANDS; k++)
		nodes->w32_operand[fpu_at(n, FPU_BANKS * FPU_OPERANDS, k)] =
		    element->operand[k];
}

/*
 * The WTL3164's per-node stage slots, gathered where their stage is full
 * so an empty stage saves zeros.
 */
void
fpu_gather_w64(const fpu_control_t *control, const fpu_nodes_t *nodes,
    uint32_t n, wtl3164_node_t *element)
{
	bzero(element, sizeof(*element));
	for (uint32_t r = 0; r < 32; r++)
		element->reg[r] = nodes->w64_reg[fpu_at(n, 32, r)];
	for (uint32_t i = 0; i < 4; i++)
		element->xyt[i] = nodes->w64_xyt[fpu_at(n, 4, i)];
	for (uint32_t i = 0; i < 12; i++)
		element->sr[i] = nodes->w64_sr[fpu_at(n, 12, i)];
	element->lines = nodes->w64_lines[n];
	for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++) {
		size_t at = fpu_at(n, FPU_RESULT_STAGES, p);

		if (!fpu_result_full(&control->result[p]))
			continue;
		element->result_c[p] = nodes->w64_result_c[at];
		element->result_d[p] = nodes->w64_result_d[at];
		element->result_exc[p] = nodes->w64_result_exc[at];
		element->result_code[p] = nodes->w64_result_code[at];
	}
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		size_t at = fpu_at(n, FPU_LONG_STAGES, p);

		if (!fpu_result_full(&control->longop[p]))
			continue;
		element->longop[p] = nodes->w64_longop[at];
		element->longop_exc[p] = nodes->w64_longop_exc[at];
		element->longop_code[p] = nodes->w64_longop_code[at];
	}
	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++) {
		if (control->drive[p].valid)
			element->drive[p] = nodes->w64_drive[fpu_at(n,
			    FPU_DRIVE_STAGES, p)];
	}
}

void
fpu_scatter_w64(const fpu_nodes_t *nodes, uint32_t n,
    const wtl3164_node_t *element)
{
	for (uint32_t r = 0; r < 32; r++)
		nodes->w64_reg[fpu_at(n, 32, r)] = element->reg[r];
	for (uint32_t i = 0; i < 4; i++)
		nodes->w64_xyt[fpu_at(n, 4, i)] = element->xyt[i];
	for (uint32_t i = 0; i < 12; i++)
		nodes->w64_sr[fpu_at(n, 12, i)] = element->sr[i];
	nodes->w64_lines[n] = element->lines;
	for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++) {
		size_t at = fpu_at(n, FPU_RESULT_STAGES, p);

		nodes->w64_result_c[at] = element->result_c[p];
		nodes->w64_result_d[at] = element->result_d[p];
		nodes->w64_result_exc[at] = element->result_exc[p];
		nodes->w64_result_code[at] = element->result_code[p];
	}
	for (uint32_t p = 0; p < FPU_LONG_STAGES; p++) {
		size_t at = fpu_at(n, FPU_LONG_STAGES, p);

		nodes->w64_longop[at] = element->longop[p];
		nodes->w64_longop_exc[at] = element->longop_exc[p];
		nodes->w64_longop_code[at] = element->longop_code[p];
	}
	for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++)
		nodes->w64_drive[fpu_at(n, FPU_DRIVE_STAGES, p)] =
		    element->drive[p];
}

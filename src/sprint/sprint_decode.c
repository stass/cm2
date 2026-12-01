/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's decode (docs/design-sprint-fpu.md 6.1): the slot and the one
 * action each word declares, the write sets and pointer moves of an
 * SOP, and the decode-time stops. Decode reads the cycle fields and the
 * configuration only (invariant I3), through the decoded word
 * sprint_instr.c unpacks.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/fastpath.h>

#include "array/array_types.h"
#include "core/internal.h"
#include "fpu/fpu.h"
#include "sprint/sprint_impl.h"

#define ITEM(name)	ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_##name)
#define STOP(name)	ARRAY_STOP_BIT(ARRAY_STOP_##name)

/*
 * The storage elements and pointers an SOP's transfers write, for the
 * decode-time stops. Elements and pointers are compared by the
 * fields alone, never by a pointer's value.
 */
enum {
	ELEMENT_ROW,			/* + transposer: row p */
	ELEMENT_BYPASS = ELEMENT_ROW + SPRINT_TRANSPOSERS,
	ELEMENT_CONDITION,
	ELEMENT_SLICE,			/* slice p, or bit p of every slice */
	ELEMENT_COUNT
};

/* A pointer control per pointer: A to D, then the status pointer. */
typedef struct pointer_moves {
	uint8_t		pc[SPRINT_TRANSPOSERS + 1];	/* 0: none */
	bool		differ;		/* two different controls met */
	bool		once;		/* equal controls met */
} pointer_moves_t;

static void
move_pointer(pointer_moves_t *moves, uint32_t pointer, sprint_pc_t pc)
{
	if (pc == SPRINT_PC_NOP)
		return;
	if (moves->pc[pointer] == 0)
		moves->pc[pointer] = (uint8_t)pc;
	else if (moves->pc[pointer] == pc)
		moves->once = true;
	else
		moves->differ = true;
}

/*
 * The pointers one transfer's control moves: the sink's moves
 * transposer A's; an FB write of a transposer moves its companion's with
 * its own; the bypass and the condition register have no pointer, and
 * the float bus no path to the status transposer or the condition
 * register.
 */
static void
transfer_moves(const sprint_transfer_t *transfer, bool float_bus,
    pointer_moves_t *moves)
{
	sprint_device_t device = transfer->device;

	switch (device) {
	case SPRINT_DEV_SINK:
		move_pointer(moves, 0, transfer->pc);
		break;
	case SPRINT_DEV_STATUS:
		if (!float_bus)
			move_pointer(moves, SPRINT_POINTER_STATUS,
			    transfer->pc);
		break;
	case SPRINT_DEV_TA:
	case SPRINT_DEV_TB:
	case SPRINT_DEV_TC:
	case SPRINT_DEV_TD:
		move_pointer(moves, (uint32_t)(device - SPRINT_DEV_TA),
		    transfer->pc);
		if (float_bus && !transfer->drive)
			move_pointer(moves, (uint32_t)(sprint_companion(device) -
			    SPRINT_DEV_TA), transfer->pc);
		break;
	case SPRINT_DEV_BYPASS:
	case SPRINT_DEV_CONDITION:
		break;
	}
}

/* The element one transfer writes, or -1: a read writes none. */
static int
transfer_element(const sprint_transfer_t *transfer, bool float_bus)
{
	if (!transfer->active || transfer->drive)
		return (-1);
	switch (transfer->device) {
	case SPRINT_DEV_SINK:
		return (-1);
	case SPRINT_DEV_BYPASS:
		return (ELEMENT_BYPASS);
	case SPRINT_DEV_STATUS:
		return (float_bus ? -1 : ELEMENT_SLICE);
	case SPRINT_DEV_CONDITION:
		return (float_bus ? -1 : ELEMENT_CONDITION);
	case SPRINT_DEV_TA:
	case SPRINT_DEV_TB:
	case SPRINT_DEV_TC:
	case SPRINT_DEV_TD:
		return (ELEMENT_ROW + (int)(transfer->device - SPRINT_DEV_TA));
	}
	return (-1);
}

/* The pointer moves of an SOP, which decode and the receive share. */
static pointer_moves_t
sop_moves(const sprint_cycle_t *cycle)
{
	pointer_moves_t moves;

	bzero(&moves, sizeof(moves));
	if (cycle->u.sop.mb.active)
		transfer_moves(&cycle->u.sop.mb, false, &moves);
	if (cycle->u.sop.fb.active)
		transfer_moves(&cycle->u.sop.fb, true, &moves);
	move_pointer(&moves, SPRINT_POINTER_STATUS, cycle->u.sop.sb_pc);
	return (moves);
}

/* Whether two of an SOP's transfers write one storage element. */
static bool
sop_double_write(const sprint_cycle_t *cycle)
{
	bool written[ELEMENT_COUNT] = { false };
	int elements[3];

	elements[0] = transfer_element(&cycle->u.sop.mb, false);
	elements[1] = transfer_element(&cycle->u.sop.fb, true);
	elements[2] = cycle->u.sop.sb_write ? ELEMENT_SLICE : -1;
	for (size_t i = 0; i < CM2_NITEMS(elements); i++) {
		if (elements[i] < 0)
			continue;
		if (written[elements[i]])
			return (true);
		written[elements[i]] = true;
	}
	return (false);
}

bool
sprint_sop_moves(const sprint_cycle_t *cycle,
    uint8_t pc[SPRINT_TRANSPOSERS + 1])
{
	pointer_moves_t moves = sop_moves(cycle);

	for (uint32_t i = 0; i <= SPRINT_TRANSPOSERS; i++)
		pc[i] = moves.pc[i];
	return (moves.once);
}

/* Each transfer's device and pointer control, for the encodings no
   source defines. */
static bool
names_transposer_d(const sprint_transfer_t *transfer)
{
	return (transfer->active && transfer->device == SPRINT_DEV_TD);
}

static bool
reserved_pc(const sprint_transfer_t *transfer)
{
	return (transfer->pc == (sprint_pc_t)SPRINT_PC_RESERVED);
}

/*
 * An FB write of transposer B moves its companion's pointer and, under
 * a 0 condition bit, takes the companion's column; on version 1
 * the companion, transposer D, does not exist, and no source says what
 * the write does there.
 */
static bool
companion_absent(const sprint_config_t *config,
    const sprint_transfer_t *fb)
{
	return (config->version == CM2_SPRINT_VERSION_1 && fb->active &&
	    !fb->drive && fb->device == SPRINT_DEV_TB);
}

/* The names of the decode-time stops, each by its cause alone. */
static const char *const rug_register_stop_names[16] = {
	[10] = "sprint-rug-register-10", [11] = "sprint-rug-register-11",
	[12] = "sprint-rug-register-12", [13] = "sprint-rug-register-13",
	[14] = "sprint-rug-register-14", [15] = "sprint-rug-register-15",
};

int
sprint_isop_transfer_pointer(const sprint_transfer_t *transfer)
{
	if (!transfer->active || transfer->pc == SPRINT_PC_NOP)
		return (-1);
	switch (transfer->device) {
	case SPRINT_DEV_SINK:
		return (0);
	case SPRINT_DEV_TA:
	case SPRINT_DEV_TB:
	case SPRINT_DEV_TC:
	case SPRINT_DEV_TD:
		return ((int)(transfer->device - SPRINT_DEV_TA));
	case SPRINT_DEV_BYPASS:		/* no pointer */
	case SPRINT_DEV_STATUS:		/* never moved by an ISOP */
	case SPRINT_DEV_CONDITION:	/* no pointer */
		break;
	}
	return (-1);
}

/*
 * An ISOP's decode-time stop, or NULL: the encodings no source defines,
 * pointer control 3 and transposer D on version 1, in either of its
 * transfers, and two different controls on one pointer. Its one write,
 * the memory-bus transfer's, cannot meet another, since the offset read
 * writes nothing but its pointer.
 */
static const char *
isop_stop_name(const sprint_config_t *config, const sprint_cycle_t *cycle)
{
	const sprint_transfer_t *mb = &cycle->u.isop.mb;
	const sprint_transfer_t *offset = &cycle->u.isop.offset;
	int mb_pointer, offset_pointer;

	if (reserved_pc(mb) || reserved_pc(offset))
		return ("sprint-pointer-control-3");
	if (config->version == CM2_SPRINT_VERSION_1 &&
	    (names_transposer_d(mb) || names_transposer_d(offset)))
		return ("sprint-transposer-d");
	mb_pointer = sprint_isop_transfer_pointer(mb);
	offset_pointer = sprint_isop_transfer_pointer(offset);
	if (mb_pointer >= 0 && mb_pointer == offset_pointer &&
	    mb->pc != offset->pc)
		return ("sprint-pointers-differ");
	return (NULL);
}

/* The FPU model's view of the configuration, for its decode answers. */
static fpu_config_t
fpu_config_of(const sprint_config_t *config)
{
	fpu_config_t fc;

	bzero(&fc, sizeof(fc));
	fc.type = config->fpu;
	fc.nodes = config->nodes;
	return (fc);
}

/*
 * Whether a word's FPU fields carry work: a latch load, on a machine with
 * FPUs. Without FPUs they act on nothing.
 */
static bool
carries_fpu_work(const sprint_config_t *config, const sprint_cycle_t *cycle)
{
	return (config->fpu != CM2_FPU_NONE &&
	    (cycle->fp.ld_stat || cycle->fp.dynamic));
}

/*
 * The decode-time stop of a word, as the name of its cause, or NULL:
 * encodings no source defines, double writes and differing
 * controls, an ISOP in a build without its model, and a word that loads
 * both FPU latches. An ISOP beside a chip action
 * that reaches memory at the cycle's row stops in the array's decode,
 * which alone sees both (cycle_decode_stop()).
 */
static const char *
decode_stop_name(const sprint_config_t *config, const sprint_cycle_t *cycle)
{
	const sprint_transfer_t *mb, *fb;
	pointer_moves_t moves;
	if (cycle->op > SPRINT_OP_ISOP)
		return (cycle->op == 6 ? "sprint-op-6" : "sprint-op-7");
	if (cycle->fp.ld_stat && cycle->fp.dynamic)
		return ("fpu-latches-both");
	switch (cycle->op) {
	case SPRINT_OP_ISOP:
		if (!config->isop_model)
			return ("isop");
		return (isop_stop_name(config, cycle));
	case SPRINT_OP_RUG:
		if (cycle->u.rug.reg >= SPRINT_REGISTERS)
			return (rug_register_stop_names[cycle->u.rug.reg]);
		return (NULL);
	case SPRINT_OP_SOP:
		break;
	case SPRINT_OP_NOP:
	case SPRINT_OP_LBL:
	case SPRINT_OP_LBH:
	default:
		return (NULL);
	}
	mb = &cycle->u.sop.mb;
	fb = &cycle->u.sop.fb;
	if (reserved_pc(mb) || reserved_pc(fb) ||
	    cycle->u.sop.sb_pc == (sprint_pc_t)SPRINT_PC_RESERVED)
		return ("sprint-pointer-control-3");
	if (config->version == CM2_SPRINT_VERSION_1 &&
	    (names_transposer_d(mb) || names_transposer_d(fb)))
		return ("sprint-transposer-d");
	if (companion_absent(config, fb))
		return ("sprint-companion-d");
	if (sop_double_write(cycle))
		return ("sprint-double-write");
	moves = sop_moves(cycle);
	if (moves.differ)
		return ("sprint-pointers-differ");
	return (NULL);
}

/* Whether a word's MB transfer, or its SPRINT-RUG write, loads the lanes. */
bool
sprint_loads_lanes(const sprint_cycle_t *cycle)
{
	switch (cycle->op) {
	case SPRINT_OP_SOP:
		return (cycle->u.sop.mb.active && !cycle->u.sop.mb.drive &&
		    cycle->u.sop.mb.device != SPRINT_DEV_SINK);
	case SPRINT_OP_ISOP:
		return (cycle->u.isop.mb.active && !cycle->u.isop.mb.drive &&
		    cycle->u.isop.mb.device != SPRINT_DEV_SINK);
	case SPRINT_OP_RUG:
		return (!cycle->u.rug.read && cycle->u.rug.mb_enable);
	case SPRINT_OP_NOP:
	case SPRINT_OP_LBL:
	case SPRINT_OP_LBH:
	default:
		return (false);
	}
}

/* Whether a word drives the memory lanes: an active MB read, or a
   SPRINT-RUG read with MB-ENABLE. */
bool
sprint_drives_lanes(const sprint_cycle_t *cycle)
{
	switch (cycle->op) {
	case SPRINT_OP_SOP:
		return (cycle->u.sop.mb.active && cycle->u.sop.mb.drive);
	case SPRINT_OP_ISOP:
		return (cycle->u.isop.mb.active && cycle->u.isop.mb.drive);
	case SPRINT_OP_RUG:
		return (cycle->u.rug.read && cycle->u.rug.mb_enable);
	case SPRINT_OP_NOP:
	case SPRINT_OP_LBL:
	case SPRINT_OP_LBH:
	default:
		return (false);
	}
}

bool
sprint_mb_sink_write(const sprint_cycle_t *cycle)
{
	const sprint_transfer_t *mb;

	switch (cycle->op) {
	case SPRINT_OP_SOP:
		mb = &cycle->u.sop.mb;
		break;
	case SPRINT_OP_ISOP:
		mb = &cycle->u.isop.mb;
		break;
	case SPRINT_OP_NOP:
	case SPRINT_OP_LBL:
	case SPRINT_OP_LBH:
	case SPRINT_OP_RUG:
	default:
		return (false);
	}
	return (mb->active && !mb->drive && mb->device == SPRINT_DEV_SINK);
}

/*
 * Whether a word can detect a condition: an active MB write, a
 * SPRINT-RUG write with MB-ENABLE, an ISOP, or an SOP with SB-WE. An MB
 * write of the sink is active only by its pointer control, and loads
 * and checks nothing.
 */
static bool
may_detect(const sprint_cycle_t *cycle)
{
	if (sprint_loads_lanes(cycle))
		return (true);
	return (cycle->op == SPRINT_OP_ISOP ||
	    (cycle->op == SPRINT_OP_SOP && cycle->u.sop.sb_write));
}

/*
 * The actions of executing words, before any FPU work they may stop on,
 * each with its name: a NOP that carries FPU work is "fpu".
 */
#define BASE_ACTIONS(X)							\
	X(BASE_SOP, "sprint-sop")					\
	X(BASE_ISOP, "sprint-isop")					\
	X(BASE_RUG_READ, "sprint-rug-read")				\
	X(BASE_RUG_WRITE, "sprint-rug-write")				\
	X(BASE_RUG_WRITE_4, "sprint-rug-write register 4")		\
	X(BASE_LBL, "sprint-lbl")					\
	X(BASE_LBH, "sprint-lbh")					\
	X(BASE_FPU, "fpu")						\
	X(BASE_SETTLE, "sprint-settle")

typedef enum base_action {
#define BASE_ENUM(base, name)	base,
	BASE_ACTIONS(BASE_ENUM)
#undef BASE_ENUM
	BASE_COUNT
} base_action_t;

/*
 * Every action's name by its base and the FPU work it may stop on
 * (design-sprint-fpu.md 6.1): the base name, then "+" and the work's
 * name. Both indices are enums the table covers whole, so every pair
 * has a name by construction.
 */
static const char *const action_names[][FPU_MAY_STOP_COUNT] = {
#define BASE_NAMES(base, name)						\
	[base] = {							\
		[FPU_MAY_STOP_NONE] = name,				\
		[FPU_MAY_STOP_STATUS_LOAD] = name "+wtl3164-status-load", \
		[FPU_MAY_STOP_CODE_LOAD] = name "+wtl3164-code-load",	\
	},
	BASE_ACTIONS(BASE_NAMES)
#undef BASE_NAMES
};
_Static_assert(CM2_NITEMS(action_names) == BASE_COUNT,
    "an action base without names");
_Static_assert(FPU_MAY_STOP_COUNT == 3,
    "a may-stop work without a column in action_names");

static base_action_t
base_action(const sprint_config_t *config, const sprint_cycle_t *cycle)
{
	switch (cycle->op) {
	case SPRINT_OP_SOP:
		return (BASE_SOP);
	case SPRINT_OP_ISOP:
		return (BASE_ISOP);
	case SPRINT_OP_RUG:
		if (cycle->u.rug.read)
			return (BASE_RUG_READ);
		return (cycle->u.rug.reg == 4 ? BASE_RUG_WRITE_4 :
		    BASE_RUG_WRITE);
	case SPRINT_OP_LBL:
		return (BASE_LBL);
	case SPRINT_OP_LBH:
		return (BASE_LBH);
	case SPRINT_OP_NOP:
	default:
		return (carries_fpu_work(config, cycle) ? BASE_FPU :
		    BASE_SETTLE);
	}
}

/*
 * The name of an executing word's action, and through *may_stop whether
 * its FPU work may stop in the receive.
 */
static const char *
action_name(const sprint_config_t *config, const sprint_cycle_t *cycle,
    bool *may_stop)
{
	fpu_config_t fc = fpu_config_of(config);
	fpu_may_stop_t work = fpu_may_stop(&fc, &cycle->fp);

	*may_stop = work != FPU_MAY_STOP_NONE;
	return (action_names[base_action(config, cycle)][work]);
}

/*
 * The action of an executing word, a function of the decoded word.
 * A SPRINT-RUG write of register 4 declares the stop its receive
 * raises for a value that sets the test modes or the reserved memory
 * size, and declares arms, since it alone writes the enables. An
 * operation with an INSTR layout declares reads_instr.
 */
static void
executing_action(const sprint_config_t *config, const sprint_cycle_t *cycle,
    array_action_t *action)
{
	bool drives = sprint_drives_lanes(cycle);
	bool may_stop;

	bzero(action, sizeof(*action));
	action->name = action_name(config, cycle, &may_stop);
	action->part = CM2_ARRAY_PART_SPRINT;
	action->node_local = true;
	action->decode_stop = ARRAY_STOP_NONE;
	action->reads_instr = sprint_op_reads_instr(cycle->op);
	if (may_detect(cycle))
		action->errors = ARRAY_ERROR_BIT(ARRAY_ERROR_PART);
	action->late_global = cycle->op == SPRINT_OP_SOP ||
	    cycle->op == SPRINT_OP_ISOP;
	if (drives) {
		action->drives = ARRAY_BUS_MEMORY;
		action->ecc_check_lanes = true;
	}
	if (sprint_loads_lanes(cycle) || sprint_mb_sink_write(cycle))
		action->reads = ITEM(MEMORY);
	if (cycle->op == SPRINT_OP_RUG && !cycle->u.rug.read &&
	    cycle->u.rug.reg == 4) {
		action->stops = STOP(PART_UNMODELED);
		action->arms = true;
	}
	/* An ISOP reaches memory at each node's own row, from RAS/CAS. */
	action->node_rows = cycle->op == SPRINT_OP_ISOP;
	if (may_stop)
		action->stops |= STOP(PART_UNMODELED);
	action->use = action->late_global || action->errors != 0 || drives ?
	    ARRAY_PART_USE_OBSERVABLE : ARRAY_PART_USE_INTERNAL;
	/*
	 * A NOP whose FPU fields carry no work acts only with sprint-lazy
	 * off, to settle, and that is all it does, with FPUs or without. A
	 * NOP that carries FPU work acts under either setting and is an
	 * ordinary action, since a settle-only action may declare no work.
	 */
	action->settle_only = cycle->op == SPRINT_OP_NOP &&
	    !carries_fpu_work(config, cycle);
}

bool
sprint_decode_stops(const sprint_config_t *config,
    const cm2_cycle_fields_t *fields)
{
	array_part_cycle_t slot;
	sprint_cycle_t cycle;

	bzero(&slot, sizeof(slot));
	slot.decoded[0] = sprint_cycle_pack(fields);
	sprint_cycle_unpack(&slot, &cycle);
	return (decode_stop_name(config, &cycle) != NULL);
}

/*
 * The decode hook. A word acts when it carries a SPRINT operation or,
 * on a machine with FPUs, FPU work; without FPUs its FPU fields act on
 * nothing. With sprint-lazy off the part acts in every bundle, settling
 * each cycle: the eager reference of section 6.8.
 */
void
sprint_decode(const void *config_arg, const cm2_cycle_fields_t *fields,
    array_part_cycle_t *slot)
{
	const sprint_config_t *config = config_arg;
	sprint_cycle_t cycle;
	const char *stop;

	slot->decoded[0] = sprint_cycle_pack(fields);
	slot->decoded[1] = 0;
	sprint_cycle_unpack(slot, &cycle);

	stop = decode_stop_name(config, &cycle);
	if (stop != NULL) {
		bzero(&slot->action, sizeof(slot->action));
		slot->acts = true;
		slot->action.name = stop;
		slot->action.use = ARRAY_PART_USE_OBSERVABLE;
		slot->action.part = CM2_ARRAY_PART_SPRINT;
		slot->action.decode_stop = ARRAY_STOP_PART_UNMODELED;
		slot->action.stops = STOP(PART_UNMODELED);
		slot->action.node_local = true;
		return;
	}
	slot->acts = cycle.op != SPRINT_OP_NOP ||
	    carries_fpu_work(config, &cycle) ||
	    !cm2_fastpath_enabled(config->fastpaths,
	    CM2_FASTPATH_SPRINT_LAZY);
	if (slot->acts)
		executing_action(config, &cycle, &slot->action);
}

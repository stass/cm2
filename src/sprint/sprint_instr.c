/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's INSTR layouts (docs/design-sprint-fpu.md 5.2, 6.1, 7.5): the
 * one table of the layouts, sprint_instr_fields[], and TMC's July 1987
 * chart of SOP pairs. The slot keeps the raw fields, 45 bits, which
 * sprint_cycle_pack() packs and sprint_cycle_unpack() turns into a
 * sprint_cycle_t for decode (sprint_decode.c) and every hook. The
 * unpacking, the test-program syntax and the trace renderer all read
 * the layouts from the table, so there is one definition of them.
 *
 * The layouts are the 1991 definitions' field lists [ARC61 tape 2,
 * cm-optional defs/beta/f6101/sprint-chip-specification.sbin4], which
 * the 1987 opcode table repeats [VAS87 p. 12] (research survey 44,
 * finding 1):
 *
 *   SOP         0 FB read (1) or write (0); 1 SB-WE; 3:2 SB-PC;
 *               6:4 FB device; 8:7 FB-PC; 9 unused; 10 MB read or write;
 *               12:11 MB-PC; 15:13 MB device
 *   ISOP        0 EVEN-ODD; 3:1 unused; 6:4 offset device; 8:7 its
 *               pointer control; 9 unused; 10, 12:11, 15:13 as SOP's
 *   SPRINT-RUG  0 read (1) or write (0); 4:1 register; 5 MB-ENABLE;
 *               15:6 unused
 *   LBL, LBH    15:0 data
 *
 * The test-program names are those of design-sprint-fpu.md 7.5; a
 * direction is named read (1, SPRINT drives the bus) or write (0).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/fastpath.h>

#include "array/array_types.h"
#include "core/internal.h"
#include "sprint/sprint_impl.h"

/* The slot's packing of the raw fields in decoded[0]. */
#define PACK_OP_SHIFT		0	/* sprint_op, 3 bits */
#define PACK_INSTR_SHIFT	3	/* instr, 16 bits */
#define PACK_FP_INSTR_SHIFT	19	/* fp_instr, 24 bits */
#define PACK_LD_STAT_SHIFT	43
#define PACK_DYNAMIC_SHIFT	44

/* The names of SPRINT-OP's values; 6 and 7 have none. */
static const char *const op_name_list[] = {
	[SPRINT_OP_NOP] = "nop", [SPRINT_OP_SOP] = "sop",
	[SPRINT_OP_LBL] = "lbl", [SPRINT_OP_LBH] = "lbh",
	[SPRINT_OP_RUG] = "rug", [SPRINT_OP_ISOP] = "isop",
};

/* The devices of a transfer, by the 1991 device decoding. */
static const char *const device_name_list[SPRINT_DEVICES] = {
	[SPRINT_DEV_SINK] = "sink", [SPRINT_DEV_BYPASS] = "bypass",
	[SPRINT_DEV_STATUS] = "status", [SPRINT_DEV_TA] = "ta",
	[SPRINT_DEV_TB] = "tb", [SPRINT_DEV_TC] = "tc", [SPRINT_DEV_TD] = "td",
	[SPRINT_DEV_CONDITION] = "condition",
};

/* The pointer controls; the reserved value 3 has no name. */
static const char *const pc_name_list[] = {
	[SPRINT_PC_NOP] = "nop", [SPRINT_PC_POST_ADD] = "post-add",
	[SPRINT_PC_POST_CLEAR] = "post-clear",
};

/* A transfer's direction: 1 when SPRINT drives the bus. */
static const char *const rw_name_list[] = { "write", "read" };

#define NAMES(list)	{ (list), CM2_NITEMS(list) }

const sprint_names_t sprint_op_names = NAMES(op_name_list);
static const sprint_names_t device_names = NAMES(device_name_list);
static const sprint_names_t pc_names = NAMES(pc_name_list);
static const sprint_names_t rw_names = NAMES(rw_name_list);

/*
 * Every field of every layout, by operation: its identifier, the
 * operation, its test-program name, its lowest bit, its width and the
 * names of its values (NULL: numbers only).
 */
#define INSTR_LAYOUTS(X)						\
	X(SOP_FB_RW, SOP, "fb-rw", 0, 1, &rw_names)			\
	X(SOP_SB_WE, SOP, "sb-we", 1, 1, NULL)				\
	X(SOP_SB_PC, SOP, "sb-pc", 2, 2, &pc_names)			\
	X(SOP_FB_DEV, SOP, "fb-dev", 4, 3, &device_names)		\
	X(SOP_FB_PC, SOP, "fb-pc", 7, 2, &pc_names)			\
	X(SOP_MB_RW, SOP, "mb-rw", 10, 1, &rw_names)			\
	X(SOP_MB_PC, SOP, "mb-pc", 11, 2, &pc_names)			\
	X(SOP_MB_DEV, SOP, "mb-dev", 13, 3, &device_names)		\
	X(ISOP_EVEN_ODD, ISOP, "even-odd", 0, 1, NULL)			\
	X(ISOP_OFFSET_DEV, ISOP, "offset-dev", 4, 3, &device_names)	\
	X(ISOP_OFFSET_PC, ISOP, "offset-pc", 7, 2, &pc_names)		\
	X(ISOP_MB_RW, ISOP, "mb-rw", 10, 1, &rw_names)			\
	X(ISOP_MB_PC, ISOP, "mb-pc", 11, 2, &pc_names)			\
	X(ISOP_MB_DEV, ISOP, "mb-dev", 13, 3, &device_names)		\
	X(RUG_RW, RUG, "rug-rw", 0, 1, &rw_names)			\
	X(RUG_REG, RUG, "rug-reg", 1, 4, NULL)				\
	X(RUG_MB_ENABLE, RUG, "mb-enable", 5, 1, NULL)			\
	X(LBL_DATA, LBL, "data", 0, 16, NULL)				\
	X(LBH_DATA, LBH, "data", 0, 16, NULL)

/*
 * Every field lies within the 16 bits of INSTR; that a layout's fields
 * do not overlap and have distinct names is test_sprint_programs.c's.
 */
#define FIELD_FITS(id, op, name, shift, width, values)			\
	_Static_assert((shift) + (width) <= 16, name " lies outside INSTR");
INSTR_LAYOUTS(FIELD_FITS)
#undef FIELD_FITS

typedef enum instr_field_id {
#define FIELD_ID(id, op, name, shift, width, values)	FIELD_##id,
	INSTR_LAYOUTS(FIELD_ID)
#undef FIELD_ID
	FIELD_COUNT
} instr_field_id_t;

const sprint_instr_field_t sprint_instr_fields[] = {
#define FIELD_ROW(id, op, name, shift, width, values)			\
	[FIELD_##id] = { name, SPRINT_OP_##op, shift, width, values },
	INSTR_LAYOUTS(FIELD_ROW)
#undef FIELD_ROW
};

const size_t sprint_instr_field_count = FIELD_COUNT;

/* The value of one field of a layout in INSTR. */
static uint32_t
field_of(uint16_t instr, instr_field_id_t id)
{
	const sprint_instr_field_t *field = &sprint_instr_fields[id];

	return ((uint32_t)instr >> field->shift &
	    ((UINT32_C(1) << field->width) - 1));
}

/*
 * Whether INSTR sets a bit the layout of op leaves unused: one no row of
 * op names, so the unused bits follow from the rows that name the
 * fields. Called with a constant op, it folds to one mask.
 */
static bool
sets_unused(uint16_t instr, sprint_op_t op)
{
#define FIELD_BITS(id, op_, name, shift, width, values)		\
	| (SPRINT_OP_##op_ == op ? ((1U << (width)) - 1) << (shift) : 0U)
	uint16_t layout = (uint16_t)(0U INSTR_LAYOUTS(FIELD_BITS));
#undef FIELD_BITS

	return ((instr & (uint16_t)~layout) != 0);
}

/*
 * Whether op takes fields from INSTR: some row of the layouts names op.
 * SOP, ISOP, SPRINT-RUG, LBL and LBH do; NOP, whose FPU work takes its
 * instruction from fp_instr, has no layout.
 */
bool
sprint_op_reads_instr(sprint_op_t op)
{
	for (size_t i = 0; i < sprint_instr_field_count; i++) {
		if (sprint_instr_fields[i].op == (uint32_t)op)
			return (true);
	}
	return (false);
}

sprint_device_t
sprint_companion(sprint_device_t device)
{
	if (device < SPRINT_DEV_TA || device > SPRINT_DEV_TD)
		cm2_fatal("sprint_companion: device %d", (int)device);
	return ((sprint_device_t)(SPRINT_DEV_TA +
	    ((device - SPRINT_DEV_TA) ^ 2)));
}

/*
 * TMC's July 1987 chart of the SOP encodings that give undefined
 * results [VAS87 p. 28], as transcribed by research/sprint-fpu/
 * sprint-words.rb: for each float-bus transfer, by direction and device,
 * the memory-bus transfers it gives undefined results with, one bit per
 * memory-bus direction and device. The 16 rows of 16 cells are the
 * chart's 256. The chart has no float-bus row for the status transposer
 * or the condition register, nor a column for a memory-bus read of the
 * sink. Its cell for an FB read of transposer C with an MB write of the
 * condition register holds a faint mark in the scan, where the other
 * transposers' cells hold an X; it is transcribed as marked (research
 * survey 44, findings 3 and 17).
 */
#define DIR_W		0
#define DIR_R		1
#define CHART_INDEX(dir, device)	((dir) * SPRINT_DEVICES + (device))
#define MB(dir, dev)	((uint16_t)(1U << CHART_INDEX(DIR_##dir,	\
			    SPRINT_DEV_##dev)))
#define FB(dir, dev)	[CHART_INDEX(DIR_##dir, SPRINT_DEV_##dev)]

static const uint16_t vas87_chart[2 * SPRINT_DEVICES] = {
	FB(R, TA) = MB(R, TA) | MB(W, TA) | MB(W, CONDITION),
	FB(R, TB) = MB(R, TB) | MB(W, TB) | MB(W, CONDITION),
	FB(R, TC) = MB(R, TC) | MB(W, TC) | MB(W, CONDITION),
	FB(R, TD) = MB(R, TD) | MB(W, TD) | MB(W, CONDITION),
	FB(R, BYPASS) = MB(R, BYPASS) | MB(W, BYPASS),
	FB(R, SINK) = MB(R, TA) | MB(W, TA) | MB(W, TC),
	FB(W, TA) = MB(R, TA) | MB(R, TC) | MB(W, TA) | MB(W, TC) |
	    MB(W, CONDITION),
	FB(W, TB) = MB(R, TB) | MB(R, TD) | MB(W, TB) | MB(W, TD) |
	    MB(W, CONDITION),
	FB(W, TC) = MB(R, TA) | MB(R, TC) | MB(W, TA) | MB(W, TC) |
	    MB(W, CONDITION),
	FB(W, TD) = MB(R, TB) | MB(R, TD) | MB(W, TB) | MB(W, TD) |
	    MB(W, CONDITION),
	FB(W, BYPASS) = MB(R, BYPASS) | MB(W, BYPASS),
	FB(W, SINK) = MB(W, SINK),
};

bool
sprint_chart_undefined(const sprint_cycle_t *cycle)
{
	const sprint_transfer_t *mb = &cycle->u.sop.mb, *fb = &cycle->u.sop.fb;

	uint16_t row;
	uint32_t cell;

	if (cycle->op != SPRINT_OP_SOP || !mb->active || !fb->active)
		return (false);
	row = vas87_chart[CHART_INDEX(fb->drive ? DIR_R : DIR_W, fb->device)];
	cell = CHART_INDEX(mb->drive ? DIR_R : DIR_W, mb->device);
	return (((row >> cell) & 1) != 0);
}

/*
 * One transfer's fields: a transfer whose device is the sink, whose
 * direction is a write into SPRINT and whose pointer control is nop is
 * not active.
 */
static sprint_transfer_t
transfer_of(bool drive, uint32_t device, uint32_t pc)
{
	sprint_transfer_t transfer;

	transfer.drive = drive;
	transfer.device = (sprint_device_t)device;
	transfer.pc = (sprint_pc_t)pc;
	transfer.active = drive || device != SPRINT_DEV_SINK ||
	    pc != SPRINT_PC_NOP;
	return (transfer);
}

void
sprint_cycle_unpack(const array_part_cycle_t *slot, sprint_cycle_t *cycle)
{
	uint64_t packed = slot->decoded[0];
	uint16_t instr = (uint16_t)(packed >> PACK_INSTR_SHIFT);

	bzero(cycle, sizeof(*cycle));
	cycle->op = (sprint_op_t)(packed >> PACK_OP_SHIFT & 0x7);
	cycle->fp.instr = (uint32_t)(packed >> PACK_FP_INSTR_SHIFT & 0xffffff);
	cycle->fp.ld_stat = (packed >> PACK_LD_STAT_SHIFT & 1) != 0;
	cycle->fp.dynamic = (packed >> PACK_DYNAMIC_SHIFT & 1) != 0;
	switch (cycle->op) {
	case SPRINT_OP_SOP:
		cycle->u.sop.fb = transfer_of(field_of(instr,
		    FIELD_SOP_FB_RW) != 0, field_of(instr, FIELD_SOP_FB_DEV),
		    field_of(instr, FIELD_SOP_FB_PC));
		cycle->u.sop.sb_write = field_of(instr, FIELD_SOP_SB_WE) != 0;
		cycle->u.sop.sb_pc = (sprint_pc_t)field_of(instr,
		    FIELD_SOP_SB_PC);
		cycle->u.sop.mb = transfer_of(field_of(instr,
		    FIELD_SOP_MB_RW) != 0, field_of(instr, FIELD_SOP_MB_DEV),
		    field_of(instr, FIELD_SOP_MB_PC));
		cycle->unused_set = sets_unused(instr, SPRINT_OP_SOP);
		break;
	case SPRINT_OP_ISOP:
		cycle->u.isop.odd = field_of(instr, FIELD_ISOP_EVEN_ODD) != 0;
		cycle->u.isop.offset = transfer_of(true, field_of(instr,
		    FIELD_ISOP_OFFSET_DEV), field_of(instr,
		    FIELD_ISOP_OFFSET_PC));
		cycle->u.isop.mb = transfer_of(field_of(instr,
		    FIELD_ISOP_MB_RW) != 0, field_of(instr, FIELD_ISOP_MB_DEV),
		    field_of(instr, FIELD_ISOP_MB_PC));
		cycle->unused_set = sets_unused(instr, SPRINT_OP_ISOP);
		break;
	case SPRINT_OP_RUG:
		cycle->u.rug.read = field_of(instr, FIELD_RUG_RW) != 0;
		cycle->u.rug.reg = (uint8_t)field_of(instr, FIELD_RUG_REG);
		cycle->u.rug.mb_enable = field_of(instr,
		    FIELD_RUG_MB_ENABLE) != 0;
		cycle->unused_set = sets_unused(instr, SPRINT_OP_RUG);
		break;
	case SPRINT_OP_LBL:
		cycle->u.data = (uint16_t)field_of(instr, FIELD_LBL_DATA);
		cycle->unused_set = sets_unused(instr, SPRINT_OP_LBL);
		break;
	case SPRINT_OP_LBH:
		cycle->u.data = (uint16_t)field_of(instr, FIELD_LBH_DATA);
		cycle->unused_set = sets_unused(instr, SPRINT_OP_LBH);
		break;
	case SPRINT_OP_NOP:
	default:
		/*
		 * A NOP and the undefined operations 6 and 7 have no layout
		 * and read no INSTR bit, so none of their bits is unused.
		 */
		break;
	}
}

uint64_t
sprint_cycle_pack(const cm2_cycle_fields_t *fields)
{
	return (((uint64_t)(fields->sprint_op & 0x7) << PACK_OP_SHIFT) |
	    ((uint64_t)fields->instr << PACK_INSTR_SHIFT) |
	    ((uint64_t)(fields->fp_instr & 0xffffff) << PACK_FP_INSTR_SHIFT) |
	    ((uint64_t)(fields->fp_ld_stat ? 1 : 0) << PACK_LD_STAT_SHIFT) |
	    ((uint64_t)(fields->fp_dynamic ? 1 : 0) << PACK_DYNAMIC_SHIFT));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The matrix boards' bounded model.
 *
 * The 1991 software reaches a register block on each processor board, the
 * matrix RUG, through a READ or a LOADI whose chip-select value has bit
 * 12 set, the board in bits 11:5 and the register in bits 4:0 (manual
 * 5.8). selected_chip() reduces that value to the section's selection,
 * and the select table involves this part in a section whose selection
 * addresses a board in a READ or a LOADI. The model covers what cold boot
 * and cmverify's hot-board check do with the block:
 *
 * - a READ of register 0, the status register, drives the section's
 *   instruction bus with the status word (inference board-status);
 * - a LOADI to register 0 changes nothing on the board (inference
 *   board-status-loadi). Such LOADIs come from two places. Cold boot's
 *   search for the highest chip on a machine of 128 boards writes there,
 *   and its result does not depend on the read back that follows
 *   [ARC611 etc.sun4/coldboot-paris, __CMI_find_high_chip_address,
 *   static analysis; research survey 55]. And cmverify's hot-board check
 *   ends with the chip-select register naming the last board's status
 *   register, so the LOADIs of routines that do not load the register
 *   are addressed there until one does [ARC611 etc.sun4/cmverify, static
 *   analysis; ARC611 microcode-cm2/paris-ucode.cs; research survey 56];
 * - a LOADI to register 2 clears the board's bus parity, which the model
 *   never sets, so it changes nothing;
 * - any other READ or LOADI of the block, register 1, the configuration
 *   EEPROM, among them, stops as part-unmodeled on the board's first
 *   chip, and so does a bundle whose ENC-FLD-B forces a board parity
 *   error, at decode.
 *
 * The register numbers and the status layout are the 1991 software's
 * [ARC61 tape 2, cm-optional
 * defs/beta/f6101/matrix-board-specification.sbin4,
 * paris/hardware/common/f6101/common-ucode-interface.lisp; manual 5.8],
 * and cold boot's uses of them are manual 16.4's. The part reaches its
 * own section only and keeps no state.
 */

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/cdefs.h>
#include <cm2/inference.h>

#include "array/array_tables.h"
#include "array/array_types.h"
#include "array/board.h"
#include "array/part.h"

/*
 * The status register's memory-part field, bits 14:12: 1, 2 or 4 for
 * 65,536, 262,144 or 1,048,576 bits per processor (manual 5.8).
 */
#define BOARD_STATUS_PARTS_SHIFT	12

/* What a section's cycle and selection ask of its board. */
typedef enum board_use {
	BOARD_USE_NONE,		/* no board addressed in a READ or LOADI */
	BOARD_USE_STATUS_READ,	/* READ of register 0 */
	BOARD_USE_STATUS_LOADI,	/* LOADI to register 0 */
	BOARD_USE_PARITY_CLEAR,	/* LOADI to register 2 */
	BOARD_USE_UNMODELED	/* any other READ or LOADI of the block */
} board_use_t;

/*
 * ENC-FLD-B's MATRIX-PARITY-ERROR code forces a parity error on the
 * processor boards' buffers (companion 3.9), which the bounded model does
 * not cover: the bundle stops at decode.
 */
static const array_action_t board_parity_error = {
	.name = "matrix-parity-error",
	.use = ARRAY_PART_USE_OBSERVABLE,
	.part = CM2_ARRAY_PART_MATRIX_BOARD,
	.decode_stop = ARRAY_STOP_PART_UNMODELED,
	.stops = ARRAY_STOP_BIT(ARRAY_STOP_PART_UNMODELED),
};

static board_use_t	board_use(const array_step_t *step);
static uint16_t		board_status(uint32_t memory_bits);

static void
board_decode(const void *config CM2_UNUSED, const cm2_cycle_fields_t *fields,
    array_part_cycle_t *slot)
{
	if (fields->enc_b != ENC_B_MATRIX_PARITY_ERROR)
		return;
	slot->acts = true;
	slot->action = board_parity_error;
}

/*
 * A status read drives the whole instruction bus at the board's first
 * chip, the index at which a board's drive of the bus is kept (part.h).
 * The selection puts that chip in the range's section.
 */
static void
board_drive(const void *self, const array_step_t *step, array_bus_t bus,
    array_range_t range CM2_UNUSED, array_part_drive_t *mine)
{
	const array_board_t *board = self;
	uint32_t first_chip;

	if (bus != ARRAY_BUS_INSTR || board_use(step) != BOARD_USE_STATUS_READ)
		return;
	first_chip = array_step_selection(step)->first_chip;
	mine->value[first_chip] = board->status;
	mine->driven[first_chip] = 0xffff;
}

/*
 * A status read records board-status, and a LOADI to the status register
 * records board-status-loadi, on the board's first chip; a use the model
 * does not cover stops there, a stop the select entry declares.
 */
static void
board_receive(void *self CM2_UNUSED, array_step_t *step,
    array_range_t range CM2_UNUSED)
{
	const array_selection_t *selection = array_step_selection(step);

	switch (board_use(step)) {
	case BOARD_USE_STATUS_READ:
		array_record(step, CM2_INFERENCE_BOARD_STATUS,
		    selection->first_chip);
		break;
	case BOARD_USE_STATUS_LOADI:
		array_record(step, CM2_INFERENCE_BOARD_STATUS_LOADI,
		    selection->first_chip);
		break;
	case BOARD_USE_UNMODELED:
		array_raise(step, selection->entry, ARRAY_STOP_PART_UNMODELED,
		    selection->first_chip);
		break;
	case BOARD_USE_PARITY_CLEAR:
	case BOARD_USE_NONE:
		break;
	}
}

/* The model keeps no state, so there is nothing to commit or drop. */
static void
board_commit(void *self CM2_UNUSED, array_range_t range CM2_UNUSED)
{
}

static void
board_discard(void *self CM2_UNUSED)
{
}

static bool
board_idle(const void *self CM2_UNUSED)
{
	return (true);
}

static const cm2_array_part_ops_t board_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = board_decode,
	.drive = board_drive,
	.receive = board_receive,
	.commit = board_commit,
	.discard = board_discard,
	.idle = board_idle,
};

void
array_board_install(cm2_array_params_t *params, array_board_t *board)
{
	board->status = board_status(params->memory_bits);
	params->part_state[CM2_ARRAY_PART_MATRIX_BOARD] =
	    CM2_ARRAY_PART_MODELED;
	params->part_ops[CM2_ARRAY_PART_MATRIX_BOARD] = &board_ops;
	params->part_config[CM2_ARRAY_PART_MATRIX_BOARD] = board;
	params->part_self[CM2_ARRAY_PART_MATRIX_BOARD] = board;
}

bool
array_board_installed(const cm2_array_params_t *params)
{
	return (params->part_state[CM2_ARRAY_PART_MATRIX_BOARD] ==
	    CM2_ARRAY_PART_MODELED &&
	    params->part_ops[CM2_ARRAY_PART_MATRIX_BOARD] == &board_ops);
}

/* The use of the board the step's section addresses. */
static board_use_t
board_use(const array_step_t *step)
{
	const array_selection_t *selection = array_step_selection(step);
	array_op_t op = array_step_cycle(step)->op;

	if (selection->kind != ARRAY_SELECT_BOARD ||
	    (op != ARRAY_OP_READ && op != ARRAY_OP_LOADI))
		return (BOARD_USE_NONE);
	if (op == ARRAY_OP_READ &&
	    selection->board_reg == ARRAY_BOARD_REG_STATUS)
		return (BOARD_USE_STATUS_READ);
	if (op == ARRAY_OP_LOADI &&
	    selection->board_reg == ARRAY_BOARD_REG_STATUS)
		return (BOARD_USE_STATUS_LOADI);
	if (op == ARRAY_OP_LOADI &&
	    selection->board_reg == ARRAY_BOARD_REG_PARITY_CLEAR)
		return (BOARD_USE_PARITY_CLEAR);
	return (BOARD_USE_UNMODELED);
}

/*
 * The status word of a working board (inference board-status): bits
 * 11:0, every bit the 1991 error mask covers, clear, since the model
 * raises no board error; bit 15 clear, since it has no configuration
 * memory to be busy; and bits 14:12 the memory-part code of the
 * machine's size, 0 for the sizes only test machines have, a code TMC's
 * decoder reports as no memory. Bit 7 has a second name, DC-on, under
 * which a working board might set it; the model follows the mask, under
 * which a 1 there is an error [ARC61 tape 2, cm-optional
 * paris/hardware/common/f6101/common-ucode-interface.lisp,
 * matrix-board-error-p; hardware/error/f6101/find-cm-error.lisp,
 * find-hot-boards; manual 5.8]. TMC's status tester expects the same of
 * a working board: bits 11:0, DC-on among them, 0, and the code of the
 * memory size; it skips the configuration-busy bit [ARC61 tape 2,
 * cm-optional diagnostics/chip/f6102/matrix-rug-tester.sbin4; research
 * survey 39].
 */
static uint16_t
board_status(uint32_t memory_bits)
{
	uint16_t parts;

	switch (memory_bits) {
	case 65536:
		parts = 1;
		break;
	case 262144:
		parts = 2;
		break;
	case 1048576:
		parts = 4;
		break;
	default:
		parts = 0;
		break;
	}
	return ((uint16_t)(parts << BOARD_STATUS_PARTS_SHIFT));
}

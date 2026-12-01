/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The I/O part's step hooks: the decode of IO-CNTL and the I/O select,
 * and what a command does in its section.
 *
 * The sequencer issues an I/O command through IO-CNTL in formats 2 and 3:
 * 1 READ-REG, 2 WRITE-REG, 3 and 5 READ-BLOCK of bank A and B, 4 and 6
 * WRITE-BLOCK of bank A and B, and 7 reserved [companion 3.11;
 * research/microword-fields.txt]. A command goes to the boards the
 * section's I/O select names, whose bits 9:2 name backplanes and bits
 * 1:0 a board number (inference io-select-decode). A register read
 * releases the section's instruction bus, which the answering board
 * drives; with no board answering the bus reads 0xFFFF (inference
 * undriven-bus-ones), sampled by the array in settle_instr_bus() as a
 * READ's word is.
 *
 * A command the configured board answers reaches the board (fb.c): a
 * register command its register table, a block command its transfer
 * engine as a superword access. The receive computes the board's next
 * state as the part's pending command and the commit applies it, so the
 * board changes only by a step that completes. The chips' I/O lines are
 * the chips' state, which the array's I/O table loads in a block
 * command's cycle; in a READ-BLOCK each chip takes its line from the
 * value hook here, the superword the board fetched before or released.
 * A command no board answers changes nothing but what the array samples
 * and the lines the chips release.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/cdefs.h>
#include <cm2/inference.h>

#include "array/array_types.h"
#include "array/part.h"
#include "core/internal.h"
#include "core/machine_sizes.h"
#include "io/io.h"
#include "io/io_impl.h"
#include "io/io_state_gen.h"

#define ITEM(name)	ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_##name)
#define STOP(name)	ARRAY_STOP_BIT(ARRAY_STOP_##name)

/* IO-CNTL's reserved code [companion 3.11]. */
#define IO_CNTL_RESERVED	7

/*
 * The slot's packing of an io_cycle_t in decoded[0]: each member at its
 * shift, under its mask once shifted down.
 */
#define PACK_COMMAND_SHIFT	0	/* io_command_t */
#define PACK_COMMAND_MASK	0x7u
#define PACK_BANK_SHIFT		3
#define PACK_BANK_MASK		0x1u
#define PACK_SELECT_SHIFT	4	/* IO-SELECT */
#define PACK_SELECT_MASK	0x3ffu
#define PACK_VALUE_SHIFT	14	/* INSTR */
#define PACK_VALUE_MASK		0xffffu

/*
 * The actions of the four commands, as on a machine without a board.
 * Each reads what the chips present to it whether or not a board
 * listens: READ-REG samples the instruction bus, WRITE-REG takes its
 * value from INSTR, and WRITE-BLOCK reads each chip's level, its global
 * latch under Global-Enable, which every chip drives on its I/O pin in a
 * write [BETA pp. 7-9]. Only a board can stop a command or drive the
 * bus, so io_decode() adds those declarations where the machine has one.
 * No action reads memory or takes per-node rows, so none keeps a bundle
 * off the one-pass step by the lanes.
 */
static const array_action_t read_reg_action = {
	.name = "io-read-reg", .use = ARRAY_PART_USE_OBSERVABLE,
	.part = CM2_ARRAY_PART_IO, .reads_bus = true,
};

static const array_action_t write_reg_action = {
	.name = "io-write-reg", .use = ARRAY_PART_USE_INTERNAL,
	.part = CM2_ARRAY_PART_IO, .reads_instr = true,
};

static const array_action_t read_block_action = {
	.name = "io-read-block", .use = ARRAY_PART_USE_OBSERVABLE,
	.part = CM2_ARRAY_PART_IO,
};

static const array_action_t write_block_action = {
	.name = "io-write-block", .use = ARRAY_PART_USE_OBSERVABLE,
	.part = CM2_ARRAY_PART_IO,
	.reads = ITEM(GLOBAL_LATCH) | ITEM(GLOBAL_ENABLE),
};

/* IO-CNTL 7 is reserved: a fact of the fields, stopped at decode. */
static const array_action_t reserved_action = {
	.name = "io-cntl-reserved-7", .use = ARRAY_PART_USE_OBSERVABLE,
	.part = CM2_ARRAY_PART_IO, .decode_stop = ARRAY_STOP_PART_UNMODELED,
	.stops = STOP(PART_UNMODELED),
};

static uint64_t		io_cycle_pack(const io_cycle_t *cycle);
static bool		all_zero(const void *p, size_t length);

/*
 * Decode a cycle's I/O fields into the part's slot. The decode sees no
 * section, so a slot is the same in every section of the cycle; which
 * section's board answers is the receive's question. The register a
 * command addresses is not in the slot: the receive reads it from the
 * MADDR lines where a board answers.
 */
static void
io_decode(const void *config, const cm2_cycle_fields_t *fields,
    array_part_cycle_t *slot)
{
	const cm2_io_config_t *io = config;
	io_cycle_t cycle = { .select = fields->io_select };

	switch (fields->io_cntl) {
	case 0:
		return;
	case IO_CNTL_RESERVED:
		slot->acts = true;
		slot->action = reserved_action;
		return;
	case 1:
		cycle.command = IO_COMMAND_READ_REG;
		slot->action = read_reg_action;
		break;
	case 2:
		cycle.command = IO_COMMAND_WRITE_REG;
		cycle.value = fields->instr;
		slot->action = write_reg_action;
		break;
	case 3:
	case 5:
		cycle.command = IO_COMMAND_READ_BLOCK;
		cycle.bank = fields->io_cntl == 5;
		slot->action = read_block_action;
		break;
	case 4:
	case 6:
		cycle.command = IO_COMMAND_WRITE_BLOCK;
		cycle.bank = fields->io_cntl == 6;
		slot->action = write_block_action;
		break;
	default:
		/* IO-CNTL is three bits wide (microword-fields.txt). */
		cm2_fatal("io_decode: IO-CNTL %u", fields->io_cntl);
	}
	/*
	 * A board may stop any command it answers and drives the bus in a
	 * register read it answers.
	 */
	if (io->framebuffer) {
		slot->action.stops |= STOP(PART_UNMODELED);
		if (cycle.command == IO_COMMAND_READ_REG)
			slot->action.may_drive |= ARRAY_BUS_INSTR;
	}
	slot->acts = true;
	slot->decoded[0] = io_cycle_pack(&cycle);
	slot->decoded[1] = 0;
}

/*
 * The board's drive of the instruction bus in a register read it
 * answers: the readback register as it stands before the step, the whole
 * bus, kept at the board's first chip as a board's drive is. The drive
 * writes that one entry, in the call whose range holds the chip, so the
 * bus is driven whole and once however the section is split into ranges.
 */
static void
io_drive(const void *self, const array_step_t *step, array_bus_t bus,
    array_range_t range, array_part_drive_t *mine)
{
	const io_part_t *io = self;
	io_cycle_t cycle = io_cycle_unpack(
	    &array_step_cycle(step)->parts.slot[CM2_ARRAY_PART_IO]);

	if (bus != ARRAY_BUS_INSTR || cycle.command != IO_COMMAND_READ_REG ||
	    !io_board_answers(io, array_step_section(step), cycle.select))
		return;
	if (io->first_chip < range.first_block * ARRAY_BLOCK_CHIPS ||
	    io->first_chip >= range.end_block * ARRAY_BLOCK_CHIPS)
		return;
	mine->value[io->first_chip] = io->board->regs.readback;
	mine->driven[io->first_chip] = 0xffff;
}

/*
 * A command in the range's section. A register command the board answers
 * goes to its register table and a block command to its transfer engine;
 * each computes the pending command or, where the board's model does not
 * cover the command, leaves the stop to this hook. Every stop is
 * part-unmodeled on the board's first chip. A
 * register read no board answers on a machine with a board rests on the
 * select's decode, which says the board stays silent; on a machine
 * without one there is nothing to answer, and the bus reads 0xFFFF
 * either way.
 */
static void
io_receive(void *self, array_step_t *step, array_range_t range CM2_UNUSED)
{
	io_part_t *io = self;
	const array_part_cycle_t *slot =
	    &array_step_cycle(step)->parts.slot[CM2_ARRAY_PART_IO];
	io_cycle_t cycle = io_cycle_unpack(slot);
	bool modeled = false;

	if (!io->config.framebuffer)
		return;
	if (!io_board_answers(io, array_step_section(step), cycle.select)) {
		if (cycle.command == IO_COMMAND_READ_REG)
			array_record(step, CM2_INFERENCE_IO_SELECT_DECODE,
			    CM2_ARRAY_NO_CHIP);
		return;
	}
	array_record(step, CM2_INFERENCE_IO_SELECT_DECODE, CM2_ARRAY_NO_CHIP);
	switch (cycle.command) {
	case IO_COMMAND_READ_REG:
	case IO_COMMAND_WRITE_REG:
		modeled = fb_register_command(io, step, &cycle);
		break;
	case IO_COMMAND_READ_BLOCK:
	case IO_COMMAND_WRITE_BLOCK:
		modeled = fb_block_command(io, step, &cycle);
		break;
	case IO_COMMAND_NONE:
		/* The slot acts only with a command (io_decode()). */
		array_fail(step, "io: the slot acts without a command");
		return;
	}
	if (!modeled)
		array_raise(step, &slot->action, ARRAY_STOP_PART_UNMODELED,
		    io->first_chip);
}

/*
 * The array commits once for each clocked section, and only the board's
 * section computes a pending command, so the board changes at most once
 * a step whatever the number of sections. An applied write command
 * advances the picture's generation.
 */
static void
io_commit(void *self, array_range_t range CM2_UNUSED)
{
	io_part_t *io = self;

	if (!io->pending.valid)
		return;
	fb_apply(io->board, &io->pending);
	if (io->pending.write)
		io->generation++;
	io->pending.valid = false;
}

/* A stopped step leaves the board as it was: drop the pending command. */
static void
io_discard(void *self)
{
	io_part_t *io = self;

	io->pending.valid = false;
}

/*
 * The I/O line a chip loads in a READ-BLOCK's cycle, the only cycle
 * whose chips' entry reads the I/O system's value: where the board
 * answers, a chip of the named bank of the board's backplane loads its
 * line's bit of the superword the board fetched before this step; every
 * other chip's line is released (inference io-block-lines, which the
 * receive records). A chip's line is its index within its bank, which
 * is its index within the backplane modulo 256.
 */
static uint16_t
io_value(const void *self, array_step_t *step, array_part_value_t what,
    uint32_t chip, uint32_t arg CM2_UNUSED)
{
	const io_part_t *io = self;
	io_cycle_t cycle = io_cycle_unpack(
	    &array_step_cycle(step)->parts.slot[CM2_ARRAY_PART_IO]);
	uint32_t section = array_step_section(step);
	uint32_t in_section;
	bool board_answers, board_backplane, named_bank;

	if (what != ARRAY_VALUE_IO_LINE ||
	    cycle.command != IO_COMMAND_READ_BLOCK ||
	    chip / io->section_chips != section) {
		/*
		 * Only the chips' read entry asks: for the I/O line, in a
		 * READ-BLOCK's cycle, of a chip of the section stepping.
		 */
		array_fail(step, "io: value %d of chip %u in command %d",
		    (int)what, chip, (int)cycle.command);
		return (ARRAY_IO_LINE_RELEASED);
	}
	in_section = chip % io->section_chips;
	board_answers = io_board_answers(io, section, cycle.select);
	board_backplane = in_section / IO_BACKPLANE_CHIPS == io->half;
	named_bank = (in_section / IO_BANK_CHIPS) % 2 == cycle.bank;
	if (!board_answers || !board_backplane || !named_bank)
		return (ARRAY_IO_LINE_RELEASED);
	return ((uint16_t)fb_driven_line(io->board,
	    in_section % IO_BANK_CHIPS));
}

/* No command keeps work in flight past its own step. */
static bool
io_idle(const void *self CM2_UNUSED)
{
	return (true);
}

const cm2_array_part_ops_t io_part_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = io_decode,
	.drive = io_drive,
	.receive = io_receive,
	.commit = io_commit,
	.discard = io_discard,
	.idle = io_idle,
	.value = io_value,
	.differs = io_part_differs,
	.encode = io_part_encode,
	.restore = io_part_restore,
	.layout = io_part_layout,
	.max_bytes = io_part_max_bytes,
};

cm2_status_t
io_part_create(const io_part_params_t *params, io_part_t **out,
    cm2_error_t *error)
{
	const cm2_io_config_t *config = &params->io;
	uint32_t processors = params->sections * params->section_chips * 16;
	io_part_t *io;
	size_t charge;
	cm2_status_t status;

	*out = NULL;
	if (!config->framebuffer &&
	    (config->backplane != 0 || config->board_id != 0))
		return (cm2_error_set(error, CM2_ERR_INVALID, "io: backplane "
		    "%u and board number %u without a board",
		    config->backplane, config->board_id));
	if (config->framebuffer && !cm2_backplane_present(processors,
	    params->sections, config->backplane))
		return (cm2_error_set(error, CM2_ERR_INVALID, "io: backplane "
		    "%u is not in a machine of %u processors and %u "
		    "sections", config->backplane, processors,
		    params->sections));
	if (config->framebuffer &&
	    (config->board_id < 1 || config->board_id > CM2_IO_BOARD_IDS))
		return (cm2_error_set(error, CM2_ERR_INVALID, "io: board "
		    "number %u is not 1 to %u", config->board_id,
		    CM2_IO_BOARD_IDS));
	/* The board's storage, about 8 MiB, exists only with a board. */
	charge = sizeof(*io) + (config->framebuffer ? sizeof(fb_board_t) : 0);
	status = cm2_budget_charge(params->budget, CM2_RESOURCE_HOST_MEMORY,
	    charge, error);
	if (status != CM2_OK)
		return (status);
	io = calloc(1, sizeof(*io));
	if (io != NULL && config->framebuffer) {
		io->board = calloc(1, sizeof(*io->board));
		if (io->board == NULL) {
			free(io);
			io = NULL;
		}
	}
	if (io == NULL) {
		cm2_budget_release(params->budget, CM2_RESOURCE_HOST_MEMORY,
		    charge);
		return (cm2_error_set(error, CM2_ERR_NOMEM, "io: no memory "
		    "for the part"));
	}
	io->config = *config;
	io->section_chips = params->section_chips;
	io->state.backplane = config->backplane;
	io->state.board_id = config->board_id;
	if (config->framebuffer) {
		io->section = (config->backplane - 1u) / 2u;
		io->half = (config->backplane - 1u) % 2u;
		io->first_chip = io->section * params->section_chips +
		    io->half * IO_BACKPLANE_CHIPS;
		fb_board_reset(io->board, &io->config, FB_BOARD_RESET_POWER_UP);
	}
	io->budget = params->budget;
	io->charged = charge;
	*out = io;
	return (CM2_OK);
}

void
io_part_free(io_part_t *io)
{
	if (io == NULL)
		return;
	cm2_budget_release(io->budget, CM2_RESOURCE_HOST_MEMORY, io->charged);
	free(io->board);
	free(io);
}

/* The display fields are compared too, though no step reads them. */
bool
io_part_at_power_up(const io_part_t *io)
{
	const fb_board_t *board = io->board;
	fb_regs_t zero_regs;

	if (io->pending.valid || io->state.backplane != io->config.backplane ||
	    io->state.board_id != io->config.board_id)
		return (false);
	if (board == NULL)
		return (true);
	bzero(&zero_regs, sizeof(zero_regs));
	return (!fb_regs_differs(&board->regs, &zero_regs, &io->config,
	    CM2_SCHEMA_COMPARED, NULL) &&
	    all_zero(board->scratch, sizeof(board->scratch)) &&
	    all_zero(board->red, sizeof(board->red)) &&
	    all_zero(board->green, sizeof(board->green)) &&
	    all_zero(board->blue, sizeof(board->blue)) &&
	    all_zero(board->overlay, sizeof(board->overlay)) &&
	    all_zero(board->lut, sizeof(board->lut)) &&
	    board->display_start == 0);
}

/*
 * Whether the length bytes at p are all 0: the first is, and each byte
 * equals the one after it, which bcmp() compares a word at a time.
 */
static bool
all_zero(const void *p, size_t length)
{
	const uint8_t *bytes = p;

	if (length == 0)
		return (true);
	return (bytes[0] == 0 && bcmp(bytes, bytes + 1, length - 1) == 0);
}

void
io_part_install(io_part_t *io, cm2_array_params_t *params)
{
	params->part_state[CM2_ARRAY_PART_IO] = CM2_ARRAY_PART_MODELED;
	params->part_ops[CM2_ARRAY_PART_IO] = &io_part_ops;
	params->part_config[CM2_ARRAY_PART_IO] = &io->config;
	params->part_self[CM2_ARRAY_PART_IO] = io;
}

bool
io_part_installed(const cm2_array_params_t *params)
{
	return (params->part_state[CM2_ARRAY_PART_IO] ==
	    CM2_ARRAY_PART_MODELED &&
	    params->part_ops[CM2_ARRAY_PART_IO] == &io_part_ops);
}

static uint64_t
io_cycle_pack(const io_cycle_t *cycle)
{
	return (((uint64_t)(cycle->command & PACK_COMMAND_MASK) <<
	    PACK_COMMAND_SHIFT) |
	    ((uint64_t)(cycle->bank & PACK_BANK_MASK) << PACK_BANK_SHIFT) |
	    ((uint64_t)(cycle->select & PACK_SELECT_MASK) <<
	    PACK_SELECT_SHIFT) |
	    ((uint64_t)(cycle->value & PACK_VALUE_MASK) << PACK_VALUE_SHIFT));
}

io_cycle_t
io_cycle_unpack(const array_part_cycle_t *slot)
{
	uint64_t packed = slot->decoded[0];
	io_cycle_t cycle;

	cycle.command = (io_command_t)((packed >> PACK_COMMAND_SHIFT) &
	    PACK_COMMAND_MASK);
	cycle.bank = (uint8_t)((packed >> PACK_BANK_SHIFT) & PACK_BANK_MASK);
	cycle.select = (uint16_t)((packed >> PACK_SELECT_SHIFT) &
	    PACK_SELECT_MASK);
	cycle.value = (uint16_t)((packed >> PACK_VALUE_SHIFT) &
	    PACK_VALUE_MASK);
	return (cycle);
}

/*
 * Whether the board answers a command in section: the board is in this
 * section, the section's select names its backplane, and bits 1:0 hold
 * its number, which is never 0 (inference io-select-decode). A section
 * reads only the bits of its own backplanes, so the bits of other
 * sections' backplanes change nothing here.
 */
bool
io_board_answers(const io_part_t *io, uint32_t section, uint16_t select)
{
	if (!io->config.framebuffer || section != io->section)
		return (false);
	return ((select & IO_SELECT_BACKPLANE(io->config.backplane)) != 0 &&
	    IO_SELECT_BOARD(select) == io->config.board_id);
}

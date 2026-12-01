/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The framebuffer's transfers (src/io/fb.c) and the chips' I/O lines
 * (src/array/), on the engine-test machines of src/array/generator.h
 * with a board:
 *
 *  - the transfer engine: the library's three stepping cases, WIDTH 0,
 *    WIDTH and OFFSET read when used, a START-ADDRESS taking effect at
 *    the next SET-XFER-GO, XFERCNTL bit 9, and the wrap at the end of
 *    video memory, recorded at the access after the step that wrapped;
 *  - superword writes: every line of each bank of the board's backplane
 *    lands at the pixel and plane TMC's oracle gives, a chip whose
 *    Global-Enable is clear gives 1, and the overlay keeps planes 0 to 3;
 *  - superword reads: the pipe, the lines of the named bank and only
 *    those, the levels holding until the next block command, LOADA's
 *    latch, the overlay's planes 4 to 7 reading 0, and the lines released
 *    where no board answers;
 *  - the serial port's half-block address and word layout;
 *  - every XFERCNTL and SYSCNTL case outside the board's model stopping,
 *    and the restore's refusal of an I/O line outside its three states;
 *  - the one-pass step taking the commands of a write and a read loop,
 *    and not the status poll;
 *  - engine pairs with a board: random streams of the chips' operations
 *    mixed with register and block commands, TMC's write and read loops
 *    and its status poll among them, on the machines and backplanes the
 *    board can occupy, compared with the reference engine under no fast
 *    path, bit for bit, the I/O part's state included;
 *  - the display state: two boards that differ only in the colour
 *    tables LUT-GO loaded and in the start pointer run one random stream
 *    and agree on everything else, since nothing the machine computes
 *    reads either.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "array/array_impl.h"
#include "array/array_types.h"
#include "array/generator.h"
#include "array/part.h"
#include "core/schema.h"
#include "io/io.h"
#include "io/io_impl.h"
#include "io/io_state_gen.h"
#include "harness.h"

/* IO-CNTL's codes [companion 3.11]: bank A, 0, or bank B, 1. */
#define IO_CNTL_READ_REG		1
#define IO_CNTL_WRITE_REG		2
#define IO_CNTL_READ_BLOCK(bank)	((uint8_t)(3u + 2u * (bank)))
#define IO_CNTL_WRITE_BLOCK(bank)	((uint8_t)(4u + 2u * (bank)))

/* The registers [constants.lisp; research survey 58, finding 6]. */
#define REG_SYSCNTL		0x00u
#define REG_XFERCNTL		0x01u
#define REG_OFFSET		0x02u
#define REG_WIDTH		0x04u
#define REG_START		0x05u
#define REG_LOAD_START		0x06u
#define REG_XFER_GO		0x0au
#define REG_LUT_GO		0x0bu
#define REG_CRTC_DATA		0x0eu
#define REG_STATUS		0x0fu
#define REG_CRTC_ADDR		0x1eu
#define REG_AUTOINC		0x20u
#define REG_READBACK		0x30u
#define REG_VMEM		0x57u
#define REG_SCRATCH		0x60u

/*
 * XFERCNTL's bits and SYSCNTL's wide transfer mode [constants.lisp;
 * research survey 58, finding 8].
 */
#define XFER_DIAG		0x1000u
#define XFER_SUPERWORD		0x0800u
#define XFER_WRITE		0x0400u
#define XFER_HALF		0x0200u
#define XFER_BUFFER(b)		((uint16_t)((b) << 6))
#define XFER_PLANE(p)		((uint16_t)((p) << 3))
#define XFER_EIGHT_PLANES	(XFER_PLANE(7) | 7u)
#define SYS_WIDE		0x0001u

#define BUFFER_RED		0
#define BUFFER_GREEN		1
#define BUFFER_BLUE		2
#define BUFFER_OVERLAY		3

/* The superword write and read of eight planes of the red buffer. */
#define SUPERWORD_WRITE		(SUPERWORD_READ | XFER_WRITE)
#define SUPERWORD_READ		(XFER_SUPERWORD | XFER_EIGHT_PLANES)

/*
 * A backplane's chips, 512, in two banks of 256, the lines of a block
 * command; the frame's 256 columns of blocks, 2,048 pixels, and its
 * 1,024 rows; the transfer address's range, in quarter blocks.
 */
#define BACKPLANE_CHIPS		512u
#define BANK_LINES		256u
#define FRAME_BLOCK_COLUMNS	256u
#define FRAME_HEIGHT		1024u
#define QUARTERS		262144u
#define MAX_CHIPS		2048u	/* of 32,768 processors */

/* A machine shape and the board in it. */
typedef struct board_case {
	array_gen_shape_t	shape;
	cm2_io_config_t		io;
} board_case_t;

#define SHAPE(p, s)							\
	{ .processors = (p), .memory_bits = 64, .sections = (s),	\
	    .chip_kind = CM2_CHIP_BETA }

static const board_case_t board_8k = { SHAPE(8192, 1), { true, 1, 1 } };

/*
 * The board in its section's own backplane, in the buffered one beside
 * it, and in a later section.
 */
static const board_case_t transfer_boards[] = {
	{ SHAPE(8192, 1), { true, 1, 1 } },
	{ SHAPE(16384, 1), { true, 2, 2 } },
	{ SHAPE(16384, 2), { true, 3, 3 } },
};

/* A machine with a board, and where the board's lines lie. */
typedef struct transfer {
	test_context_t		*context;
	const board_case_t	*board;
	array_gen_machine_t	 m;
	uint16_t		 select;	/* names the board */
	uint32_t		 first_chip;	/* of the board's backplane */
	uint32_t		 chips;		/* of the machine */
} transfer_t;

/* --- Machines and commands ---------------------------------------------- */

/*
 * The select that names a board: its backplane's mask bit and its
 * number (manual 11.1).
 */
static uint16_t
board_select(const cm2_io_config_t *io)
{
	return ((uint16_t)(IO_SELECT_BACKPLANE(io->backplane) | io->board_id));
}

/*
 * Backplanes 2s + 1 and 2s + 2 are section s's, the second holding the
 * section's chips 512 to 1,023 (manual 11.1).
 */
static uint32_t
backplane_first_chip(const board_case_t *board)
{
	uint32_t section_chips = board->shape.processors / 16 /
	    board->shape.sections;
	uint32_t backplane = board->io.backplane - 1u;

	return (backplane / 2u * section_chips +
	    backplane % 2u * BACKPLANE_CHIPS);
}

static bool
open_transfer(test_context_t *context, transfer_t *t,
    const board_case_t *board, cm2_fastpath_set_t fastpaths)
{
	cm2_error_t error;

	bzero(t, sizeof(*t));
	t->context = context;
	t->board = board;
	if (board->io.framebuffer) {
		t->select = board_select(&board->io);
		t->first_chip = backplane_first_chip(board);
	}
	t->chips = board->shape.processors / 16;
	return (TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(&t->m,
	    &board->shape, CM2_SPRINT_VERSION_2, &board->io, fastpaths,
	    &error), CM2_OK, &error));
}

/*
 * A bundle clocking every section, each record a NOP with an I/O command
 * of code under select, MADDR reg and INSTR value.
 */
static cm2_bundle_t
io_bundle(const transfer_t *t, uint8_t code, uint16_t select, uint32_t reg,
    uint16_t value)
{
	cm2_bundle_t bundle;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = (uint8_t)((1u << t->board->shape.sections) - 1);
	cm2_bundle_set_one_group(&bundle);
	for (uint32_t s = 0; s < t->board->shape.sections; s++) {
		bundle.section[s].fields.io_cntl = code;
		bundle.section[s].fields.io_select = select;
		bundle.section[s].fields.maddr = reg;
		bundle.section[s].fields.instr = value;
	}
	return (bundle);
}

/*
 * Issue bundle and execute it. True when the array has not stopped; with
 * stop, the stop is read into it, and the call is true when the array
 * has stopped.
 */
static bool
execute(transfer_t *t, const cm2_bundle_t *bundle,
    cm2_array_stop_info_t *stop)
{
	cm2_array_issued_t issued;
	cm2_array_stop_info_t read;
	cm2_array_view_t view;
	cm2_error_t error;
	bool stopped;

	if (!TEST_REQUIRE_STATUS(t->context, cm2_array_issue(t->m.array,
	    bundle, &issued, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(t->context, cm2_array_observe(t->m.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return (false);
	stopped = cm2_array_read_stop(&view, &read, &error) == CM2_OK;
	if (stop != NULL)
		*stop = read;
	return (stop != NULL ? stopped : !stopped);
}

/* A command to the board that must not stop. */
static bool
command(transfer_t *t, uint8_t code, uint32_t reg, uint16_t value)
{
	cm2_bundle_t bundle = io_bundle(t, code, t->select, reg, value);

	return (TEST_REQUIRE(t->context, execute(t, &bundle, NULL),
	    "IO-CNTL %u at register 0x%x, value 0x%04x, stopped", code, reg,
	    value));
}

#define WRITE(t, reg, value)	\
	command((t), IO_CNTL_WRITE_REG, (reg), (value))
#define READ(t, reg)		command((t), IO_CNTL_READ_REG, (reg), 0)
#define BLOCK(t, code)		command((t), (code), 0, 0)

/* Set a transfer up as the library does, and start it with SET-XFER-GO. */
static bool
go(transfer_t *t, uint16_t xfercntl, uint16_t start, uint16_t width,
    uint16_t offset)
{
	return (WRITE(t, REG_XFERCNTL, xfercntl) &&
	    WRITE(t, REG_START, start) && WRITE(t, REG_WIDTH, width) &&
	    WRITE(t, REG_OFFSET, offset) && WRITE(t, REG_XFER_GO, 0));
}

/* One chip element, by restore. */
static bool
restore_chip(transfer_t *t, uint32_t chip, cm2_array_chip_field_t field,
    uint64_t value)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_CHIP, .field = field, .chip = chip,
	};
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(t->context, cm2_array_restore(t->m.array,
	    &item, value, &error), CM2_OK, &error));
}

/*
 * The level line l of a bank drives in a WRITE-BLOCK, through its chip's
 * Global-Enable and global latch.
 */
static bool
set_level(transfer_t *t, uint32_t bank, uint32_t line, bool enabled,
    bool latched)
{
	uint32_t chip = t->first_chip + BANK_LINES * bank + line;

	return (restore_chip(t, chip, CM2_ARRAY_CHIP_GLOBAL_ENABLE, enabled) &&
	    restore_chip(t, chip, CM2_ARRAY_CHIP_GLOBAL_LATCH, latched));
}

/* Every chip's element field through one view. */
static bool
read_chips(transfer_t *t, cm2_array_chip_field_t field,
    uint64_t values[MAX_CHIPS])
{
	cm2_array_item_t item = { .kind = CM2_ARRAY_ITEM_CHIP, .field = field };
	cm2_array_view_t view;
	cm2_error_t error;

	if (!TEST_REQUIRE_STATUS(t->context, cm2_array_observe(t->m.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return (false);
	for (item.chip = 0; item.chip < t->chips; item.chip++) {
		if (!TEST_REQUIRE_STATUS(t->context, cm2_array_read(&view,
		    &item, &values[item.chip], &error), CM2_OK, &error))
			return (false);
	}
	return (true);
}

/* Whether the machine's inference record holds the inference. */
static bool
exercised(transfer_t *t, cm2_inference_t inference)
{
	cm2_array_view_t view;

	if (cm2_array_observe(t->m.array, CM2_ARRAY_NOW, &view, NULL) !=
	    CM2_OK)
		return (false);
	return (array_gen_exercised(&t->m, inference, NULL));
}

/* The machine's stop, as text: "running" when it has not stopped. */
static const char *
stop_text(array_gen_machine_t *m, char *text, size_t size)
{
	cm2_array_stop_info_t stop;
	cm2_array_view_t view;

	if (cm2_array_observe(m->array, CM2_ARRAY_NOW, &view, NULL) !=
	    CM2_OK || cm2_array_read_stop(&view, &stop, NULL) != CM2_OK)
		return ("running");
	(void)snprintf(text, size, "%s, part %s, action %s, chip %u",
	    stop.reason, stop.part != NULL ? stop.part : "-",
	    stop.action != NULL ? stop.action : "-", stop.chip);
	return (text);
}

/* --- Video memory and TMC's oracle -------------------------------------- */

/*
 * Video memory is block-major: block b of 8 x 4 pixels holds pixels 32b
 * to 32b + 31, its row y at 8y to 8y + 7, and the frame's blocks run 256
 * to a row [research survey 58, findings 2 and 8].
 */
static uint32_t
block_pixel(uint32_t block, uint32_t x, uint32_t y)
{
	return (32 * block + 8 * y + x);
}

static uint32_t
frame_pixel(uint32_t x, uint32_t y)
{
	return (block_pixel(FRAME_BLOCK_COLUMNS * (y / 4) + x / 8, x % 8,
	    y % 4));
}

static uint8_t *
buffer_of(transfer_t *t, int buffer)
{
	fb_board_t *board = t->m.io->board;

	switch (buffer) {
	case BUFFER_RED:
		return (board->red);
	case BUFFER_GREEN:
		return (board->green);
	case BUFFER_BLUE:
		return (board->blue);
	default:
		return (board->overlay);
	}
}

/*
 * TMC's oracle for a superword write: line l of a bank, chip k = l mod 32
 * of the bank's board l / 32, feeds that board's plane of the block's
 * pixel (k mod 8, (k div 8) mod 4) [verifiers.lisp, FIND-X-Y-Z-VALUE;
 * research survey 67, finding 6].
 */
typedef struct line_place {
	uint32_t	x;
	uint32_t	y;
	uint32_t	plane;
} line_place_t;

static line_place_t
oracle_place(uint32_t line)
{
	uint32_t k = line % 32;
	line_place_t place = { k % 8, (k / 8) % 4, line / 32 };

	return (place);
}

/* The bit of a block's pixels that line l of a superword carries. */
static bool
oracle_bit(const uint8_t *pixels, uint32_t block, uint32_t line)
{
	line_place_t place = oracle_place(line);

	return (((pixels[block_pixel(block, place.x, place.y)] >>
	    place.plane) & 1u) != 0);
}

/* --- The transfer engine ------------------------------------------------ */

/*
 * The library's three stepping cases (research survey 67, finding 5):
 * a superword tile 64 blocks wide at START-ADDRESS 0x100, WIDTH 64 and
 * OFFSET 772, reaches block 0x13F at its 64th access and then block
 * 0x200; the serial tile of the same size, WIDTH 128 and OFFSET 770,
 * reaches the row's last half block, 639, at its 128th access and then
 * half block 1,024; WRITE-PIXEL's WIDTH 1 and OFFSET 0 keep the address.
 * At power-up Global-Enable is clear, so every line of a WRITE-BLOCK
 * reads 1 and each block it writes holds 0xFF.
 */
static void
test_stepping_cases(test_context_t *context)
{
	transfer_t t;
	const fb_regs_t *regs;
	const uint8_t *red;

	if (!open_transfer(context, &t, &board_8k, context->fastpaths))
		return;
	regs = &t.m.io->board->regs;
	red = t.m.io->board->red;

	/* 1. The superword tile. */
	if (go(&t, SUPERWORD_WRITE, 0x100, 64, 772) &&
	    TEST_REQUIRE(context, regs->address == 1024 && regs->left == 63,
	    "superword tile: SET-XFER-GO leaves address %u, left %u",
	    regs->address, regs->left)) {
		for (uint32_t k = 1; k <= 64; k++) {
			uint32_t expected = k < 64 ? 1024 + 4 * k : 2048;

			if (!BLOCK(&t, IO_CNTL_WRITE_BLOCK(0)) ||
			    !TEST_REQUIRE(context, regs->address == expected,
			    "superword tile: access %u leaves address %u, not "
			    "%u", k, regs->address, expected))
				break;
		}
		TEST_CHECK(context, red[block_pixel(0x100, 0, 0)] == 0xff &&
		    red[block_pixel(0x13f, 7, 3)] == 0xff &&
		    red[block_pixel(0x140, 0, 0)] == 0 &&
		    red[block_pixel(0x200, 0, 0)] == 0, "superword tile: "
		    "blocks 0x100, 0x13f, 0x140, 0x200 hold 0x%02x 0x%02x "
		    "0x%02x 0x%02x", red[block_pixel(0x100, 0, 0)],
		    red[block_pixel(0x13f, 7, 3)],
		    red[block_pixel(0x140, 0, 0)],
		    red[block_pixel(0x200, 0, 0)]);
		if (BLOCK(&t, IO_CNTL_WRITE_BLOCK(0)))
			TEST_CHECK(context, red[block_pixel(0x200, 0, 0)] ==
			    0xff, "superword tile: the 65th access misses "
			    "block 0x200");
	}

	/* 2. The serial tile, writing every bit of plane 0 of each half. */
	if (go(&t, XFER_WRITE | XFER_BUFFER(BUFFER_GREEN), 0x100, 128, 770) &&
	    TEST_REQUIRE(context, regs->address == 1024 && regs->left == 127,
	    "serial tile: SET-XFER-GO leaves address %u, left %u",
	    regs->address, regs->left)) {
		const uint8_t *green = t.m.io->board->green;

		for (uint32_t k = 1; k <= 128; k++) {
			uint32_t expected = k < 128 ? 1024 + 2 * k : 2048;

			if (!WRITE(&t, REG_VMEM, 0xffff) ||
			    !TEST_REQUIRE(context, regs->address == expected,
			    "serial tile: access %u leaves address %u, not %u",
			    k, regs->address, expected))
				break;
		}
		TEST_CHECK(context, green[block_pixel(0x100, 0, 0)] == 1 &&
		    green[block_pixel(0x13f, 7, 3)] == 1 &&
		    green[block_pixel(0x140, 0, 0)] == 0, "serial tile: "
		    "blocks 0x100, 0x13f, 0x140 hold 0x%02x 0x%02x 0x%02x",
		    green[block_pixel(0x100, 0, 0)],
		    green[block_pixel(0x13f, 7, 3)],
		    green[block_pixel(0x140, 0, 0)]);
	}

	/* 3. WRITE-PIXEL. */
	if (go(&t, XFER_WRITE | XFER_HALF, 0x123, 1, 0) &&
	    TEST_REQUIRE(context, regs->address == 4 * 0x123 + 2 &&
	    regs->left == 0, "WRITE-PIXEL: SET-XFER-GO leaves address %u, "
	    "left %u", regs->address, regs->left)) {
		for (uint32_t k = 1; k <= 3; k++) {
			if (!WRITE(&t, REG_VMEM, 0) ||
			    !TEST_REQUIRE(context, regs->address ==
			    4 * 0x123 + 2 && regs->left == 0, "WRITE-PIXEL: "
			    "access %u leaves address %u, left %u", k,
			    regs->address, regs->left))
				break;
		}
	}
	array_gen_machine_destroy(&t.m);
}

/*
 * WIDTH 0 is 65,536 accesses a row; WIDTH and OFFSET are read when a row
 * ends, not at SET-XFER-GO; a START-ADDRESS written during a transfer
 * waits for the next SET-XFER-GO; XFERCNTL bit 9 starts the address two
 * quarter blocks into START-ADDRESS's block (inference fb-stepping).
 */
static void
test_stepping_rules(test_context_t *context)
{
	transfer_t t;
	const fb_regs_t *regs;

	if (!open_transfer(context, &t, &board_8k, context->fastpaths))
		return;
	regs = &t.m.io->board->regs;

	if (go(&t, SUPERWORD_WRITE, 0x10, 0, 0))
		TEST_CHECK(context, regs->left == 65535, "WIDTH 0 leaves %u "
		    "accesses after the first", regs->left);

	/* A START-ADDRESS written mid-transfer. */
	if (WRITE(&t, REG_START, 0x20) &&
	    BLOCK(&t, IO_CNTL_WRITE_BLOCK(1)))
		TEST_CHECK(context, regs->address == 4 * 0x10 + 4 &&
		    t.m.io->board->red[block_pixel(0x10, 0, 0)] == 0xff &&
		    t.m.io->board->red[block_pixel(0x20, 0, 0)] == 0,
		    "a START-ADDRESS written mid-transfer moved it to %u",
		    regs->address);
	if (WRITE(&t, REG_XFER_GO, 0))
		TEST_CHECK(context, regs->address == 4 * 0x20, "SET-XFER-GO "
		    "does not take the START-ADDRESS written before it: %u",
		    regs->address);

	/* WIDTH 2, then WIDTH 3 and OFFSET 200 written mid-row. */
	if (go(&t, SUPERWORD_WRITE, 0, 2, 100) &&
	    BLOCK(&t, IO_CNTL_WRITE_BLOCK(0)) &&
	    TEST_REQUIRE(context, regs->address == 4 && regs->left == 0,
	    "WIDTH 2: the first access leaves address %u, left %u",
	    regs->address, regs->left) &&
	    WRITE(&t, REG_WIDTH, 3) && WRITE(&t, REG_OFFSET, 200) &&
	    BLOCK(&t, IO_CNTL_WRITE_BLOCK(0)) &&
	    TEST_REQUIRE(context, regs->address == 204 && regs->left == 2,
	    "the row's end leaves address %u, left %u, not 204 and 2: WIDTH "
	    "and OFFSET are not read when used", regs->address,
	    regs->left) && BLOCK(&t, IO_CNTL_WRITE_BLOCK(0)))
		TEST_CHECK(context, regs->address == 208 && regs->left == 1,
		    "the next access leaves address %u, left %u",
		    regs->address, regs->left);

	/* Bit 9. */
	if (go(&t, XFER_WRITE | XFER_HALF, 7, 0, 0))
		TEST_CHECK(context, regs->address == 30, "bit 9 starts at %u, "
		    "not 30", regs->address);
	if (go(&t, XFER_WRITE, 7, 0, 0))
		TEST_CHECK(context, regs->address == 28, "bit 9 clear starts "
		    "at %u, not 28", regs->address);
	array_gen_machine_destroy(&t.m);
}

/*
 * The address wraps modulo 2^18 quarter blocks. A transfer whose access
 * uses the last block steps past the end and records nothing, since no
 * access used the wrapped address; the access after it reaches block 0
 * and records fb-address-wrap; SET-XFER-GO forgets the wrap.
 */
static void
test_address_wrap(test_context_t *context)
{
	transfer_t t;
	const fb_regs_t *regs;
	const uint8_t *red;

	if (!open_transfer(context, &t, &board_8k, context->fastpaths))
		return;
	regs = &t.m.io->board->regs;
	red = t.m.io->board->red;
	if (!go(&t, SUPERWORD_WRITE, 0xffff, 0, 0) ||
	    !TEST_REQUIRE(context, regs->address == QUARTERS - 4 &&
	    !regs->past_end, "SET-XFER-GO at 0xffff: address %u, past the "
	    "end %d", regs->address, regs->past_end)) {
		array_gen_machine_destroy(&t.m);
		return;
	}
	if (BLOCK(&t, IO_CNTL_WRITE_BLOCK(0)))
		TEST_CHECK(context, regs->address == 0 && regs->past_end &&
		    red[block_pixel(0xffff, 0, 0)] == 0xff &&
		    !exercised(&t, CM2_INFERENCE_FB_ADDRESS_WRAP), "the last "
		    "block's access: address %u, past the end %d, block "
		    "0xffff 0x%02x, the wrap recorded %d", regs->address,
		    regs->past_end, red[block_pixel(0xffff, 0, 0)],
		    exercised(&t, CM2_INFERENCE_FB_ADDRESS_WRAP));
	if (BLOCK(&t, IO_CNTL_WRITE_BLOCK(0)))
		TEST_CHECK(context, regs->address == 4 &&
		    red[block_pixel(0, 0, 0)] == 0xff &&
		    exercised(&t, CM2_INFERENCE_FB_ADDRESS_WRAP), "the access "
		    "after the wrap: address %u, block 0 0x%02x, the wrap "
		    "recorded %d", regs->address, red[block_pixel(0, 0, 0)],
		    exercised(&t, CM2_INFERENCE_FB_ADDRESS_WRAP));
	if (WRITE(&t, REG_XFER_GO, 0))
		TEST_CHECK(context, !regs->past_end, "SET-XFER-GO keeps the "
		    "wrap");
	array_gen_machine_destroy(&t.m);
}

/* --- Superword writes --------------------------------------------------- */

/*
 * The blocks the map writes, in order from MAP_BLOCK: MAP_BITS blocks of
 * a bit of each line's number, MAP_BITS of its complement, one with
 * every chip's Global-Enable clear and one with every chip enabled and
 * its latch 0.
 */
#define MAP_BLOCK	0x0321u
#define MAP_BITS	8		/* a line's number, 0 to 255 */
#define MAP_DISABLED	(MAP_BLOCK + 2 * MAP_BITS)
#define MAP_LOW		(MAP_DISABLED + 1)
#define MAP_BLOCKS	(2 * MAP_BITS + 2)

/*
 * Write the map's blocks from a bank's lines, the other bank's chips
 * driving 1 throughout: in block j below MAP_BITS line l drives bit j of
 * l, in block MAP_BITS + j the complement of that bit; then
 * MAP_DISABLED, every chip's Global-Enable clear and its latch 0, and
 * MAP_LOW, every chip enabled with its latch 0.
 */
static bool
write_map(transfer_t *t, uint32_t bank, int buffer)
{
	if (!go(t, (uint16_t)(SUPERWORD_WRITE | XFER_BUFFER(buffer)),
	    MAP_BLOCK, 0, 0))
		return (false);
	for (uint32_t line = 0; line < BANK_LINES; line++) {
		if (!set_level(t, 1u - bank, line, true, true))
			return (false);
	}
	for (uint32_t block = MAP_BLOCK; block < MAP_BLOCK + MAP_BLOCKS;
	    block++) {
		uint32_t j = block - MAP_BLOCK;

		for (uint32_t line = 0; line < BANK_LINES; line++) {
			bool bit = ((line >> (j % MAP_BITS)) & 1u) != 0;
			bool enabled = block != MAP_DISABLED;
			bool latched = j < MAP_BITS ? bit :
			    j < 2 * MAP_BITS ? !bit : false;

			if (!set_level(t, bank, line, enabled, latched))
				return (false);
		}
		if (!BLOCK(t, IO_CNTL_WRITE_BLOCK(bank)))
			return (false);
	}
	return (true);
}

/*
 * Each line of a superword write lands at the pixel and plane of TMC's
 * oracle, for both banks of the board's backplane in every position the
 * transfer boards take (inference fb-plane-map). Reading back line l's
 * bit from the sixteen blocks write_map() wrote at the oracle's place
 * must give l and its complement, so no line lands elsewhere and no two
 * share a place. A chip whose Global-Enable is clear gives 1
 * (inference io-block-lines), whatever its latch; an enabled chip gives
 * its latch.
 */
static void
test_superword_plane_map(test_context_t *context)
{
	for (size_t b = 0; b < CM2_NITEMS(transfer_boards); b++) {
		for (uint32_t bank = 0; bank < 2; bank++) {
			transfer_t t;
			const uint8_t *red;
			uint32_t wrong = 0;

			if (!open_transfer(context, &t, &transfer_boards[b],
			    context->fastpaths))
				return;
			red = t.m.io->board->red;
			if (!write_map(&t, bank, BUFFER_RED)) {
				array_gen_machine_destroy(&t.m);
				return;
			}
			for (uint32_t line = 0; line < BANK_LINES; line++) {
				uint32_t value = 0, complement = 0;

				for (uint32_t j = 0; j < MAP_BITS; j++) {
					value |= (uint32_t)oracle_bit(red,
					    MAP_BLOCK + j, line) << j;
					complement |= (uint32_t)oracle_bit(red,
					    MAP_BLOCK + MAP_BITS + j, line) <<
					    j;
				}
				if ((value != line ||
				    complement != (~line & 0xffu)) &&
				    wrong++ == 0)
					TEST_CHECK(context, false, "backplane "
					    "%u, bank %u: line %u's place "
					    "holds %u and %u", t.board->io.
					    backplane, bank, line, value,
					    complement);
			}
			for (uint32_t i = 0; i < 32; i++) {
				uint8_t clear = red[block_pixel(MAP_DISABLED,
				    i % 8, i / 8)];
				uint8_t low = red[block_pixel(MAP_LOW, i % 8,
				    i / 8)];

				if ((clear != 0xff || low != 0) &&
				    wrong++ == 0)
					TEST_CHECK(context, false, "backplane "
					    "%u, bank %u: pixel %u reads "
					    "0x%02x with Global-Enable clear "
					    "and 0x%02x with latches 0",
					    t.board->io.backplane, bank, i,
					    clear, low);
			}
			TEST_CHECK(context, wrong == 0, "%u wrong places",
			    wrong);
			array_gen_machine_destroy(&t.m);
		}
	}
}

/*
 * The overlay holds planes 0 to 3 (inference fb-overlay-planes): a
 * superword write of every line high stores 0x0F, and the write records
 * the inference.
 */
static void
test_superword_overlay(test_context_t *context)
{
	transfer_t t;
	const uint8_t *overlay;

	if (!open_transfer(context, &t, &board_8k, context->fastpaths))
		return;
	overlay = t.m.io->board->overlay;
	if (go(&t, (uint16_t)(SUPERWORD_WRITE | XFER_BUFFER(BUFFER_OVERLAY)),
	    0x40, 0, 0) && BLOCK(&t, IO_CNTL_WRITE_BLOCK(1)))
		TEST_CHECK(context, overlay[block_pixel(0x40, 0, 0)] == 0x0f &&
		    overlay[block_pixel(0x40, 7, 3)] == 0x0f &&
		    exercised(&t, CM2_INFERENCE_FB_OVERLAY_PLANES), "the "
		    "overlay holds 0x%02x, the inference recorded %d",
		    overlay[block_pixel(0x40, 0, 0)],
		    exercised(&t, CM2_INFERENCE_FB_OVERLAY_PLANES));
	array_gen_machine_destroy(&t.m);
}

/* --- Superword reads ---------------------------------------------------- */

/* What the I/O lines are expected to hold. */
typedef enum drive {
	DRIVE_NONE,	/* every line released */
	DRIVE_ZERO,	/* the bank's lines low, every other released */
	DRIVE_BLOCK	/* the bank's lines a block's superword */
} drive_t;

/*
 * Every chip's I/O line against the expectation, and after a LOADA, its
 * I/O latch and io-from-pin against its line.
 */
static void
check_lines(transfer_t *t, const char *when, drive_t drive, uint32_t bank,
    const uint8_t *pixels, uint32_t block)
{
	uint64_t lines[MAX_CHIPS];
	uint32_t first = t->first_chip + BANK_LINES * bank;

	if (!read_chips(t, CM2_ARRAY_CHIP_IO_LINE, lines))
		return;
	for (uint32_t chip = 0; chip < t->chips; chip++) {
		uint64_t expected = ARRAY_IO_LINE_RELEASED;

		if (drive != DRIVE_NONE && chip >= first &&
		    chip < first + BANK_LINES)
			expected = drive == DRIVE_BLOCK &&
			    oracle_bit(pixels, block, chip - first) ?
			    ARRAY_IO_LINE_HIGH : ARRAY_IO_LINE_LOW;
		if (!TEST_REQUIRE(t->context, lines[chip] == expected,
		    "backplane %u, %s: chip %u's line is %llu, not %llu",
		    t->board->io.backplane, when, chip,
		    (unsigned long long)lines[chip],
		    (unsigned long long)expected))
			return;
	}
}

/* After a LOADA: each chip's I/O latch and io-from-pin from its line. */
static void
check_latched(transfer_t *t)
{
	uint64_t lines[MAX_CHIPS], latch[MAX_CHIPS], from_pin[MAX_CHIPS];

	if (!read_chips(t, CM2_ARRAY_CHIP_IO_LINE, lines) ||
	    !read_chips(t, CM2_ARRAY_CHIP_IO_LATCH, latch) ||
	    !read_chips(t, CM2_ARRAY_CHIP_IO_FROM_PIN, from_pin))
		return;
	for (uint32_t chip = 0; chip < t->chips; chip++) {
		if (!TEST_REQUIRE(t->context, latch[chip] ==
		    (lines[chip] == ARRAY_IO_LINE_HIGH) && from_pin[chip] ==
		    (lines[chip] == ARRAY_IO_LINE_RELEASED), "backplane %u: "
		    "chip %u latched %llu, from the pin %llu, from line %llu",
		    t->board->io.backplane, chip,
		    (unsigned long long)latch[chip],
		    (unsigned long long)from_pin[chip],
		    (unsigned long long)lines[chip]))
			return;
	}
}

/* A LOADA of row 0 in every section. */
static bool
loada(transfer_t *t)
{
	cm2_bundle_t bundle = io_bundle(t, 0, 0, 0, 0);

	for (uint32_t s = 0; s < t->board->shape.sections; s++)
		bundle.section[s].fields.cm_op = ARRAY_OP_LOADA;
	return (TEST_REQUIRE(t->context, execute(t, &bundle, NULL),
	    "the LOADA stopped"));
}

#define PIPE_BLOCK	0x0567u		/* the first block the reads fetch */

/*
 * The read pipe (inference fb-read-pipe): after SET-XFER-GO, the priming
 * READ-BLOCK drives the named bank's lines low, the empty pipe, and
 * fetches the first block; each READ-BLOCK after it drives the block
 * the previous one fetched. Only the named bank of the board's
 * backplane is driven, every other chip's line released; the levels
 * hold across bundles without a block command, register writes among
 * them; a LOADA latches 1 where a line is high; a READ-BLOCK no board
 * answers releases every line and moves nothing; a WRITE-BLOCK releases
 * every line.
 */
static void
test_read_pipe(test_context_t *context)
{
	for (size_t b = 0; b < CM2_NITEMS(transfer_boards); b++) {
		for (uint32_t bank = 0; bank < 2; bank++) {
			uint32_t other = 1u - bank;
			cm2_bundle_t unanswered, nop;
			transfer_t t;
			uint8_t *red;

			if (!open_transfer(context, &t, &transfer_boards[b],
			    context->fastpaths))
				return;
			red = t.m.io->board->red;
			for (uint32_t i = 0; i < 4 * 32; i++)
				red[32 * PIPE_BLOCK + i] =
				    (uint8_t)(37u * i + 11u);
			unanswered = io_bundle(&t, IO_CNTL_READ_BLOCK(bank), 0,
			    0, 0);
			nop = io_bundle(&t, 0, 0, 0, 0);
			check_lines(&t, "power-up", DRIVE_NONE, 0, NULL, 0);
			if (go(&t, SUPERWORD_READ, PIPE_BLOCK, 0, 0) &&
			    BLOCK(&t, IO_CNTL_READ_BLOCK(bank)))
				check_lines(&t, "the priming read", DRIVE_ZERO,
				    bank, NULL, 0);
			if (execute(&t, &nop, NULL))
				check_lines(&t, "a NOP after it", DRIVE_ZERO,
				    bank, NULL, 0);
			if (BLOCK(&t, IO_CNTL_READ_BLOCK(bank)))
				check_lines(&t, "the second read",
				    DRIVE_BLOCK, bank, red, PIPE_BLOCK);
			if (loada(&t))
				check_latched(&t);
			if (BLOCK(&t, IO_CNTL_READ_BLOCK(other)))
				check_lines(&t, "the other bank's read",
				    DRIVE_BLOCK, other, red, PIPE_BLOCK + 1);
			if (TEST_REQUIRE(context, execute(&t, &unanswered,
			    NULL), "the unanswered read stopped"))
				check_lines(&t, "an unanswered read",
				    DRIVE_NONE, 0, NULL, 0);
			if (BLOCK(&t, IO_CNTL_READ_BLOCK(bank)) &&
			    WRITE(&t, REG_XFERCNTL, SUPERWORD_WRITE))
				check_lines(&t, "a register write after a "
				    "read", DRIVE_BLOCK, bank, red,
				    PIPE_BLOCK + 2);
			if (loada(&t))
				check_latched(&t);
			if (BLOCK(&t, IO_CNTL_WRITE_BLOCK(bank)))
				check_lines(&t, "a WRITE-BLOCK", DRIVE_NONE, 0,
				    NULL, 0);
			array_gen_machine_destroy(&t.m);
		}
	}
}

/*
 * The overlay's pixels hold four bits, so a superword read of an overlay
 * block whose pixels are all 0x0F drives lines 0 to 127, planes 0 to 3,
 * high and lines 128 to 255 low.
 */
static void
test_read_overlay(test_context_t *context)
{
	uint64_t lines[MAX_CHIPS];
	transfer_t t;

	if (!open_transfer(context, &t, &board_8k, context->fastpaths))
		return;
	for (uint32_t i = 0; i < 2 * 32; i++)
		t.m.io->board->overlay[32 * 0x80 + i] = 0x0f;
	if (go(&t, (uint16_t)(SUPERWORD_READ | XFER_BUFFER(BUFFER_OVERLAY)),
	    0x80, 0, 0) && BLOCK(&t, IO_CNTL_READ_BLOCK(0)) &&
	    BLOCK(&t, IO_CNTL_READ_BLOCK(0)) &&
	    read_chips(&t, CM2_ARRAY_CHIP_IO_LINE, lines)) {
		for (uint32_t line = 0; line < BANK_LINES; line++) {
			uint64_t expected = line < 128 ? ARRAY_IO_LINE_HIGH :
			    ARRAY_IO_LINE_LOW;

			if (!TEST_REQUIRE(context, lines[line] == expected,
			    "overlay line %u is %llu, not %llu", line,
			    (unsigned long long)lines[line],
			    (unsigned long long)expected))
				break;
		}
		TEST_CHECK(context, exercised(&t,
		    CM2_INFERENCE_FB_OVERLAY_PLANES), "the overlay read "
		    "records nothing");
	}
	array_gen_machine_destroy(&t.m);
}

/*
 * Without a board, on a machine whose I/O system has none and on one
 * without the I/O system, a READ-BLOCK releases every line, whatever it
 * held: the read entry's value is released where nothing drives a line.
 */
static void
test_read_without_board(test_context_t *context)
{
	static const board_case_t io_none = { SHAPE(8192, 1),
	    { false, 0, 0 } };
	array_gen_shape_t shape = io_none.shape;
	transfer_t t;
	cm2_error_t error;

	for (int machine = 0; machine < 2; machine++) {
		cm2_bundle_t read_block;

		bzero(&t, sizeof(t));
		t.context = context;
		t.board = &io_none;
		t.chips = shape.processors / 16;
		if (machine == 0 ? !open_transfer(context, &t, &io_none,
		    context->fastpaths) : !TEST_REQUIRE_STATUS(context,
		    array_gen_machine_create(&t.m, &shape, context->fastpaths,
		    &error), CM2_OK, &error))
			return;
		read_block = io_bundle(&t, IO_CNTL_READ_BLOCK(0),
		    board_select(&board_8k.io), 0, 0);
		if (restore_chip(&t, 5, CM2_ARRAY_CHIP_IO_LINE,
		    ARRAY_IO_LINE_HIGH) && restore_chip(&t, 300,
		    CM2_ARRAY_CHIP_IO_LINE, ARRAY_IO_LINE_LOW) &&
		    TEST_REQUIRE(context, execute(&t, &read_block, NULL),
		    "machine %d: the READ-BLOCK stopped", machine))
			check_lines(&t, machine == 0 ? "io none" :
			    "no I/O system", DRIVE_NONE, 0, NULL, 0);
		array_gen_machine_destroy(&t.m);
	}
}

/* --- The serial port ---------------------------------------------------- */

/*
 * The serial port reaches the half block the library addresses for pixel
 * (x, y), 512 floor(y / 4) + 2 floor(x / 8) + (floor(y / 2) mod 2), with
 * bit x mod 8 of the word on even rows and 8 + x mod 8 on odd ones
 * (research survey 58, finding 8): for points across the frame, in each
 * buffer and several planes, a pattern written through VMEM-PORT lands
 * bit i at pixel (x0 + i mod 8, y0 + i / 8) of the half block's corner
 * (x0, y0), in the plane alone, nowhere outside the half block, and
 * reads back through VMEM-PORT. WIDTH 1 and OFFSET 0 keep the address.
 */
static void
test_serial_port(test_context_t *context)
{
	static const struct {
		uint32_t	x, y;
		int		buffer;
		uint32_t	plane;
	} points[] = {
		{ 0, 0, BUFFER_RED, 0 },
		{ 13, 6, BUFFER_GREEN, 3 },
		{ 2047, 1023, BUFFER_BLUE, 7 },
		{ 100, 1, BUFFER_OVERLAY, 2 },
		{ 517, 514, BUFFER_RED, 5 },
	};
	const uint16_t pattern = 0xa5c3;
	transfer_t t;

	if (!open_transfer(context, &t, &board_8k, context->fastpaths))
		return;
	for (size_t p = 0; p < CM2_NITEMS(points); p++) {
		uint32_t x = points[p].x, y = points[p].y;
		uint32_t half = 512 * (y / 4) + 2 * (x / 8) + (y / 2) % 2;
		uint32_t x0 = x - x % 8, y0 = y - y % 2;
		uint16_t xfer = (uint16_t)(XFER_BUFFER(points[p].buffer) |
		    XFER_PLANE(points[p].plane) |
		    (half % 2 != 0 ? XFER_HALF : 0));
		const uint8_t *pixels = buffer_of(&t, points[p].buffer);
		uint8_t bit = (uint8_t)(1u << points[p].plane);
		uint32_t wrong = 0;

		if (!go(&t, (uint16_t)(xfer | XFER_WRITE), (uint16_t)(half / 2),
		    1, 0) || !WRITE(&t, REG_VMEM, pattern))
			break;
		for (uint32_t i = 0; i < 16; i++) {
			uint8_t pixel = pixels[frame_pixel(x0 + i % 8,
			    y0 + i / 8)];
			uint8_t expected = ((pattern >> i) & 1u) != 0 ? bit : 0;

			if (pixel != expected && wrong++ == 0)
				TEST_CHECK(context, false, "point (%u, %u): "
				    "pixel (%u, %u) holds 0x%02x, not 0x%02x",
				    x, y, x0 + i % 8, y0 + i / 8, pixel,
				    expected);
		}
		if (y0 + 2 < FRAME_HEIGHT && pixels[frame_pixel(x0, y0 + 2)] !=
		    0 && wrong++ == 0)
			TEST_CHECK(context, false, "point (%u, %u): the row "
			    "below the half block changed", x, y);
		if (x0 > 0 && pixels[frame_pixel(x0 - 1, y0)] != 0 &&
		    wrong++ == 0)
			TEST_CHECK(context, false, "point (%u, %u): the pixel "
			    "left of the half block changed", x, y);
		TEST_CHECK(context, wrong == 0 && t.m.io->board->regs.address ==
		    2 * half, "point (%u, %u): %u wrong pixels, address %u, "
		    "not %u", x, y, wrong, t.m.io->board->regs.address,
		    2 * half);
		if (WRITE(&t, REG_XFERCNTL, xfer) && READ(&t, REG_VMEM))
			TEST_CHECK(context, t.m.io->board->regs.readback ==
			    pattern, "point (%u, %u) reads back 0x%04x",
			    x, y, t.m.io->board->regs.readback);
	}
	array_gen_machine_destroy(&t.m);
}

/*
 * The overlay has no planes 4 to 7 (inference fb-overlay-planes): a
 * serial write there changes nothing, a read gives 0, and both record
 * the inference.
 */
static void
test_serial_overlay(test_context_t *context)
{
	uint16_t xfer = (uint16_t)(XFER_BUFFER(BUFFER_OVERLAY) |
	    XFER_PLANE(5));
	transfer_t t;

	if (!open_transfer(context, &t, &board_8k, context->fastpaths))
		return;
	t.m.io->board->overlay[0] = 0x0f;
	if (go(&t, (uint16_t)(xfer | XFER_WRITE), 0, 1, 0) &&
	    WRITE(&t, REG_VMEM, 0xffff))
		TEST_CHECK(context, t.m.io->board->overlay[0] == 0x0f &&
		    t.m.io->board->overlay[1] == 0 &&
		    exercised(&t, CM2_INFERENCE_FB_OVERLAY_PLANES), "a write "
		    "to overlay plane 5: pixels 0x%02x 0x%02x, the inference "
		    "recorded %d", t.m.io->board->overlay[0],
		    t.m.io->board->overlay[1],
		    exercised(&t, CM2_INFERENCE_FB_OVERLAY_PLANES));
	if (WRITE(&t, REG_READBACK, 0x1234) && WRITE(&t, REG_XFERCNTL, xfer) &&
	    READ(&t, REG_VMEM))
		TEST_CHECK(context, t.m.io->board->regs.readback == 0,
		    "overlay plane 5 reads 0x%04x",
		    t.m.io->board->regs.readback);
	array_gen_machine_destroy(&t.m);
}

/* --- Stops and refusals ------------------------------------------------- */

/*
 * Every transfer outside the board's model stops as part-unmodeled on
 * the board's first chip, naming the I/O part and the command, and the
 * stopped step leaves the board as it was: a block command on the serial
 * path or in the other direction, through the diagnostic stage, of two
 * or four planes, of a group ending below plane 7, or in wide transfer
 * mode; a serial access on the superword path, in the other direction or
 * through the diagnostic stage.
 */
static void
test_unmodeled_transfers(test_context_t *context)
{
	static const struct {
		const char	*what;
		uint16_t	 syscntl;
		uint16_t	 xfercntl;
		uint8_t		 code;
		uint32_t	 reg;
		const char	*action;
	} stopping[] = {
		{ "a WRITE-BLOCK on the serial path", 0,
		    XFER_WRITE | XFER_EIGHT_PLANES, IO_CNTL_WRITE_BLOCK(0), 0,
		    "io-write-block" },
		{ "a READ-BLOCK on the serial path", 0, XFER_EIGHT_PLANES,
		    IO_CNTL_READ_BLOCK(0), 0, "io-read-block" },
		{ "a WRITE-BLOCK set up to read", 0, SUPERWORD_READ,
		    IO_CNTL_WRITE_BLOCK(1), 0, "io-write-block" },
		{ "a READ-BLOCK set up to write", 0, SUPERWORD_WRITE,
		    IO_CNTL_READ_BLOCK(1), 0, "io-read-block" },
		{ "a superword write through the diagnostic stage", 0,
		    XFER_DIAG | SUPERWORD_WRITE, IO_CNTL_WRITE_BLOCK(0), 0,
		    "io-write-block" },
		{ "a write of two planes", 0, XFER_SUPERWORD | XFER_WRITE |
		    XFER_PLANE(7) | 5u, IO_CNTL_WRITE_BLOCK(0), 0,
		    "io-write-block" },
		{ "a read of four planes", 0, XFER_SUPERWORD | XFER_PLANE(7) |
		    6u, IO_CNTL_READ_BLOCK(0), 0, "io-read-block" },
		{ "a group ending at plane 6", 0, XFER_SUPERWORD | XFER_WRITE |
		    XFER_PLANE(6) | 7u, IO_CNTL_WRITE_BLOCK(0), 0,
		    "io-write-block" },
		{ "wide transfer mode", SYS_WIDE, SUPERWORD_WRITE,
		    IO_CNTL_WRITE_BLOCK(0), 0, "io-write-block" },
		{ "a serial write on the superword path", 0,
		    XFER_SUPERWORD | XFER_WRITE, IO_CNTL_WRITE_REG, REG_VMEM,
		    "io-write-reg" },
		{ "a serial read on the superword path", 0, XFER_SUPERWORD,
		    IO_CNTL_READ_REG, REG_VMEM, "io-read-reg" },
		{ "a serial read set up to write", 0, XFER_WRITE,
		    IO_CNTL_READ_REG, REG_VMEM, "io-read-reg" },
		{ "a serial write set up to read", 0, 0, IO_CNTL_WRITE_REG,
		    REG_VMEM, "io-write-reg" },
		{ "a serial write through the diagnostic stage", 0,
		    XFER_DIAG | XFER_WRITE, IO_CNTL_WRITE_REG, REG_VMEM,
		    "io-write-reg" },
	};

	for (size_t i = 0; i < CM2_NITEMS(stopping); i++) {
		cm2_array_stop_info_t stop;
		cm2_bundle_t bundle;
		fb_regs_t before;
		transfer_t t;

		if (!open_transfer(context, &t, &board_8k, context->fastpaths))
			return;
		bundle = io_bundle(&t, stopping[i].code, t.select,
		    stopping[i].reg, 0xffff);
		if (WRITE(&t, REG_SYSCNTL, stopping[i].syscntl) &&
		    go(&t, stopping[i].xfercntl, 0x10, 0, 0)) {
			before = t.m.io->board->regs;
			if (TEST_REQUIRE(context, execute(&t, &bundle, &stop),
			    "%s does not stop", stopping[i].what))
				TEST_CHECK(context, strcmp(stop.reason,
				    "part-unmodeled") == 0 && stop.part !=
				    NULL && strcmp(stop.part, "io") == 0 &&
				    stop.action != NULL && strcmp(stop.action,
				    stopping[i].action) == 0 && stop.chip ==
				    t.first_chip, "%s: stop %s, part %s, "
				    "action %s, chip %u", stopping[i].what,
				    stop.reason, stop.part != NULL ?
				    stop.part : "-", stop.action != NULL ?
				    stop.action : "-", stop.chip);
			TEST_CHECK(context, !fb_regs_differs(
			    &t.m.io->board->regs, &before, &t.m.io->config,
			    CM2_SCHEMA_COMPARED, NULL) &&
			    t.m.io->board->red[block_pixel(0x10, 0, 0)] == 0 &&
			    t.m.io->board->green[block_pixel(0x10, 0, 0)] == 0,
			    "%s changed the board", stopping[i].what);
		}
		array_gen_machine_destroy(&t.m);
	}
}

/*
 * An I/O line has three states: the restore takes released, low and
 * high, and refuses 3, which the element's two bits could hold.
 */
static void
test_line_restore(test_context_t *context)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_CHIP, .field = CM2_ARRAY_CHIP_IO_LINE,
		.chip = 7,
	};
	cm2_error_t error;
	transfer_t t;

	if (!open_transfer(context, &t, &board_8k, context->fastpaths))
		return;
	for (uint64_t value = 0; value <= ARRAY_IO_LINE_HIGH; value++)
		TEST_CHECK_STATUS(context, cm2_array_restore(t.m.array, &item,
		    value, &error), CM2_OK, &error);
	TEST_CHECK_STATUS(context, cm2_array_restore(t.m.array, &item, 3,
	    &error), CM2_ERR_INVALID, &error);
	array_gen_machine_destroy(&t.m);
}

/* --- The one-pass step -------------------------------------------------- */

static uint64_t
one_pass_bundles(const transfer_t *t)
{
	cm2_array_item_t item = {
		.kind = CM2_ARRAY_ITEM_COUNTER,
		.field = CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES,
	};

	return (array_read_item(t->m.array, &item));
}

/*
 * Where the machine takes the one-pass step, the commands of a write
 * loop, the register writes that start the transfer and its
 * WRITE-BLOCKs (without the STOREs of TMC's loop, which load the
 * globals), take it for every bundle, as do those of a read loop and
 * its READ-BLOCKs; the status poll's READ-REGs take the step bus by
 * bus, since the board may drive the instruction bus (the chips-alone
 * counter shows it). With the one pass switched off, no bundle takes it.
 */
static void
test_one_pass(test_context_t *context)
{
	transfer_t t;
	uint64_t before, write_loop, read_loop;

	if (!open_transfer(context, &t, &board_8k, context->fastpaths))
		return;
	/* Without the one pass the counter stays where it is. */
	write_loop = t.m.array->step_alone ? 13 : 0;
	read_loop = t.m.array->step_alone ? 9 : 0;
	before = one_pass_bundles(&t);
	if (go(&t, SUPERWORD_WRITE, 0x10, 4, 4 * 253)) {
		for (uint32_t k = 0; k < 8; k++)
			(void)BLOCK(&t, IO_CNTL_WRITE_BLOCK(k % 2));
		TEST_CHECK(context, one_pass_bundles(&t) == before +
		    write_loop, "%llu of the write loop's 13 bundles took "
		    "the one pass, not %llu", (unsigned long long)
		    (one_pass_bundles(&t) - before),
		    (unsigned long long)write_loop);
	}
	before = one_pass_bundles(&t);
	if (go(&t, SUPERWORD_READ, 0x10, 4, 4 * 253)) {
		for (uint32_t k = 0; k < 4; k++)
			(void)BLOCK(&t, IO_CNTL_READ_BLOCK(0));
		TEST_CHECK(context, one_pass_bundles(&t) == before +
		    read_loop, "%llu of the read loop's 9 bundles took the "
		    "one pass, not %llu", (unsigned long long)
		    (one_pass_bundles(&t) - before),
		    (unsigned long long)read_loop);
	}
	before = one_pass_bundles(&t);
	if (READ(&t, REG_STATUS) && READ(&t, REG_READBACK))
		TEST_CHECK(context, one_pass_bundles(&t) == before,
		    "the poll's reads took the one pass");
	array_gen_machine_destroy(&t.m);
}

/* --- Random command streams --------------------------------------------- */

#define LOOP_MAX	12		/* superwords or polls of a loop */
#define QUEUE_MAX	(5 + 4 * LOOP_MAX)

/*
 * A stream of the chips' operations, from the generator's legal stream,
 * mixed with I/O commands to a board: one bundle in four carries a
 * random command, and one in 32 begins one of TMC's loops, a superword
 * write or read loop or a status poll, whose bundles follow from queue.
 * The stream keeps the XFERCNTL it last wrote to the board, so that its
 * accesses are ones the board's model covers. With stops, now and then
 * it draws a command outside the model instead, which stops the
 * machine; a stream runs a few hundred bundles before that. Without
 * display, it writes neither LOAD-START-POINTER nor LUT-GO, the two
 * commands that set the board's display state.
 */
typedef struct io_stream {
	array_gen_stream_t	 chips;
	uint16_t		 select;	/* names the board */
	bool			 stops;
	bool			 display;	/* may set the display state */
	uint16_t		 xfercntl;	/* as last written */
	cm2_bundle_t		 queue[QUEUE_MAX];
	uint32_t		 queued;
	uint32_t		 next;
	uint64_t		 loops;		/* begun */
	uint64_t		 commands;	/* bundles with a command */
	/* The last write loop's transfer, which a read loop reads back. */
	bool			 wrote;
	uint16_t		 write_start;
	uint32_t		 write_width;
	uint32_t		 write_buffer;
} io_stream_t;

/* One time in STOP_ODDS that a draw may leave the model, it does. */
#define STOP_ODDS	64

static void
io_stream_init(io_stream_t *s, const board_case_t *board, uint64_t seed,
    bool stops, bool display)
{
	bzero(s, sizeof(*s));
	array_gen_stream_init(&s->chips, &board->shape, seed, true);
	s->select = board_select(&board->io);
	s->stops = stops;
	s->display = display;
}

/* Whether this draw leaves the board's model. */
static bool
leave_model(io_stream_t *s)
{
	return (s->stops && array_gen_one_in(&s->chips.random, STOP_ODDS));
}

/*
 * Put a command into every clocked record of bundle. A register command
 * replaces the chips' operation with a NOP, which reads no INSTR bit and
 * no memory, so that the bus-read rule does not stop it, unless keep_op
 * asks to keep the operation, which may then stop the machine; a block
 * command keeps the operation, LOADA and STORE among them.
 */
static void
put_command(io_stream_t *stream, cm2_bundle_t *bundle, uint8_t code,
    uint16_t select, uint32_t reg, uint16_t value, bool keep_op)
{
	if (code == IO_CNTL_WRITE_REG && reg == REG_XFERCNTL &&
	    select == stream->select)
		stream->xfercntl = value;
	stream->commands++;
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		cm2_cycle_fields_t *fields = &bundle->section[s].fields;

		fields->io_cntl = code;
		fields->io_select = select;
		if (code == IO_CNTL_READ_REG || code == IO_CNTL_WRITE_REG) {
			if (!keep_op) {
				fields->cm_op = ARRAY_OP_NOP;
				fields->we_cntl = 0;
			}
			fields->maddr = reg;
			fields->instr = value;
		}
	}
}

/*
 * An XFERCNTL the board's model covers, in either direction and on
 * either path, any buffer, or leaving the model, any value at all.
 */
static uint16_t
draw_xfercntl(io_stream_t *s)
{
	array_gen_random_t *random = &s->chips.random;
	uint16_t buffer = XFER_BUFFER(array_gen_below(random, 4));
	uint16_t write = array_gen_one_in(random, 2) ? XFER_WRITE : 0;

	if (leave_model(s))
		return ((uint16_t)array_gen_below(random, 1u << 16));
	if (array_gen_one_in(random, 2))
		return ((uint16_t)(XFER_SUPERWORD | XFER_EIGHT_PLANES | write |
		    buffer));
	return ((uint16_t)(write | buffer | XFER_PLANE(array_gen_below(random,
	    8)) | (array_gen_one_in(random, 2) ? XFER_HALF : 0)));
}

/*
 * An access the board's model covers under the XFERCNTL the stream last
 * wrote: on the superword path a block command in its direction, on
 * either bank; on the serial path a VMEM-PORT command in its direction.
 * Leaving the model, it is any block command, which may stop.
 */
static void
draw_access(io_stream_t *s, cm2_bundle_t *bundle, uint16_t select)
{
	array_gen_random_t *random = &s->chips.random;
	bool write = (s->xfercntl & XFER_WRITE) != 0;
	uint8_t bank = (uint8_t)array_gen_below(random, 2);

	if (leave_model(s))
		put_command(s, bundle, (uint8_t)(3 + array_gen_below(random,
		    4)), select, 0, 0, false);
	else if ((s->xfercntl & XFER_SUPERWORD) != 0)
		put_command(s, bundle, write ? IO_CNTL_WRITE_BLOCK(bank) :
		    IO_CNTL_READ_BLOCK(bank), select, 0, 0, false);
	else
		put_command(s, bundle, write ? IO_CNTL_WRITE_REG :
		    IO_CNTL_READ_REG, select, REG_VMEM,
		    (uint16_t)array_gen_below(random, 1u << 16), false);
}

/*
 * A random command: a register write, with wide transfer mode only
 * where it leaves the model; a register read; or an access. A register
 * command that leaves the model keeps the chips' operation, which may
 * meet the bus-read rule.
 */
static void
draw_command(io_stream_t *s, cm2_bundle_t *bundle)
{
	/* The display state's two writers last, so a draw can skip them. */
	static const uint32_t written[] = {
		REG_SYSCNTL, REG_XFERCNTL, REG_OFFSET, REG_WIDTH, REG_START,
		REG_XFER_GO, REG_CRTC_ADDR, REG_CRTC_DATA, REG_AUTOINC,
		REG_READBACK, REG_SCRATCH, REG_LOAD_START, REG_LUT_GO,
	};
	uint32_t writers = CM2_NITEMS(written) - (s->display ? 0 : 2);
	static const uint32_t read[] = {
		REG_STATUS, REG_READBACK, REG_SCRATCH,
	};
	array_gen_random_t *random = &s->chips.random;
	uint16_t select = array_gen_one_in(random, 8) ?
	    (uint16_t)array_gen_below(random, 1u << 10) : s->select;
	uint32_t pick = array_gen_below(random, 8), reg;
	uint16_t value = (uint16_t)array_gen_below(random, 1u << 16);
	bool keep_op;

	if (pick < 3) {
		reg = written[array_gen_below(random, writers)];
		if (reg == REG_XFERCNTL)
			value = draw_xfercntl(s);
		if (reg == REG_SYSCNTL) {
			bool wide = leave_model(s);

			if (!wide)
				value &= (uint16_t)~SYS_WIDE;
		}
		keep_op = leave_model(s);
		put_command(s, bundle, IO_CNTL_WRITE_REG, select, reg, value,
		    keep_op);
	} else if (pick < 4) {
		reg = read[array_gen_below(random, CM2_NITEMS(read))];
		keep_op = leave_model(s);
		put_command(s, bundle, IO_CNTL_READ_REG, select, reg, 0,
		    keep_op);
	} else {
		draw_access(s, bundle, select);
	}
}

/* Queue a bundle of the chips' stream with a command, or none at code 0. */
static void
queue_command(io_stream_t *s, uint8_t code, uint32_t reg, uint16_t value)
{
	cm2_bundle_t *bundle = &s->queue[s->queued++];

	array_gen_bundle(&s->chips, bundle);
	if (code != 0)
		put_command(s, bundle, code, s->select, reg, value, false);
}

/* Queue a LOADA of a row the stream may address, in every section. */
static void
queue_loada(io_stream_t *s)
{
	cm2_bundle_t *bundle = &s->queue[s->queued++];

	array_gen_bundle(&s->chips, bundle);
	ARRAY_FOREACH_CLOCKED(sec, bundle->clocked) {
		cm2_cycle_fields_t *fields = &bundle->section[sec].fields;

		fields->cm_op = ARRAY_OP_LOADA;
		fields->instr = 0;
		fields->we_cntl = 0;
		fields->io_cntl = 0;
	}
}

/*
 * One of TMC's loops: set-up of XFERCNTL, START-ADDRESS, WIDTH and
 * OFFSET and SET-XFER-GO, then a superword write loop of a word of the
 * chips' stream, STOREs among them, before each WRITE-BLOCK; a read loop
 * of a priming READ-BLOCK, then READ-BLOCK and LOADA pairs, the LOADA
 * taking the superword the READ-BLOCK put on the lines; or a status poll
 * of READ-REGs of STATUS and the readback register. A read loop after a
 * write loop reads the write loop's buffer from its START-ADDRESS with
 * its WIDTH, so that its READ-BLOCKs fetch what the write stored and
 * drive lines high as well as low.
 */
static void
queue_loop(io_stream_t *s)
{
	array_gen_random_t *random = &s->chips.random;
	uint32_t count = 1 + array_gen_below(random, LOOP_MAX);
	uint32_t width = 1 + array_gen_below(random, 8);
	uint32_t kind = array_gen_below(random, 3);
	uint8_t bank = (uint8_t)array_gen_below(random, 2);
	uint16_t start = (uint16_t)array_gen_below(random, 1u << 16);
	uint32_t buffer = array_gen_below(random, 4);

	s->queued = 0;
	s->next = 0;
	s->loops++;
	if (kind == 0) {
		s->wrote = true;
		s->write_start = start;
		s->write_width = width;
		s->write_buffer = buffer;
	} else if (kind == 1 && s->wrote) {
		start = s->write_start;
		width = s->write_width;
		buffer = s->write_buffer;
	}
	if (kind < 2) {
		uint16_t xfer = (uint16_t)(XFER_SUPERWORD | XFER_EIGHT_PLANES |
		    XFER_BUFFER(buffer) | (kind == 0 ? XFER_WRITE : 0));

		queue_command(s, IO_CNTL_WRITE_REG, REG_XFERCNTL, xfer);
		queue_command(s, IO_CNTL_WRITE_REG, REG_START, start);
		queue_command(s, IO_CNTL_WRITE_REG, REG_WIDTH,
		    (uint16_t)width);
		queue_command(s, IO_CNTL_WRITE_REG, REG_OFFSET,
		    (uint16_t)(4 * (257 - width)));
		queue_command(s, IO_CNTL_WRITE_REG, REG_XFER_GO, 0);
	}
	switch (kind) {
	case 0:
		for (uint32_t k = 0; k < count; k++) {
			queue_command(s, 0, 0, 0);
			queue_command(s, IO_CNTL_WRITE_BLOCK(bank), 0, 0);
		}
		break;
	case 1:
		queue_command(s, IO_CNTL_READ_BLOCK(bank), 0, 0);
		for (uint32_t k = 0; k < count; k++) {
			queue_command(s, IO_CNTL_READ_BLOCK(bank), 0, 0);
			queue_loada(s);
		}
		break;
	default:
		for (uint32_t k = 0; k < count; k++) {
			queue_command(s, IO_CNTL_READ_REG, REG_STATUS, 0);
			queue_command(s, 0, 0, 0);
			queue_command(s, IO_CNTL_READ_REG, REG_READBACK, 0);
			queue_command(s, 0, 0, 0);
		}
		break;
	}
}

static void
io_stream_bundle(io_stream_t *s, cm2_bundle_t *bundle)
{
	if (s->next == s->queued && array_gen_one_in(&s->chips.random, 32))
		queue_loop(s);
	if (s->next < s->queued) {
		*bundle = s->queue[s->next++];
		return;
	}
	array_gen_bundle(&s->chips, bundle);
	if (array_gen_one_in(&s->chips.random, 4))
		draw_command(s, bundle);
}

/* --- Engine pairs ------------------------------------------------------- */

#define PAIR_DEFAULT_BUNDLES	1500	/* a machine's, under the default set */
#define PAIR_OTHER_BUNDLES	300	/* under each other set */
#define PAIR_COMPARE_EVERY	16

/*
 * The reference machine's fast paths: none, but the main machine's
 * sprint-lazy and sprint-narrow-marks, which change only what SPRINT's
 * marks say; SPRINT's own suite compares those with their references.
 */
static cm2_fastpath_set_t
reference_fastpaths(cm2_fastpath_set_t main)
{
	cm2_fastpath_set_t set = main;

	for (int f = 0; f < CM2_FASTPATH_COUNT; f++) {
		if (f == CM2_FASTPATH_SPRINT_LAZY ||
		    f == CM2_FASTPATH_SPRINT_NARROW_MARKS)
			continue;
		set = cm2_fastpath_set_without(set, (cm2_fastpath_t)f);
	}
	return (set);
}

typedef struct pair {
	test_context_t	*context;
	transfer_t	 main;
	transfer_t	 reference;
	bool		 failed;
} pair_t;

static void
restore_both(void *self, const cm2_array_item_t *item, uint64_t value)
{
	pair_t *pair = self;
	cm2_error_t error;

	if (cm2_array_restore(pair->main.m.array, item, value, &error) !=
	    CM2_OK || cm2_array_restore(pair->reference.m.array, item, value,
	    &error) != CM2_OK) {
		TEST_CHECK(pair->context, false, "initial state: %s",
		    error.message);
		pair->failed = true;
	}
}

/* The two machines' first difference, reported once; true if any. */
static bool
pair_differs(pair_t *pair, const io_stream_t *s, uint64_t seed,
    uint64_t bundle)
{
	char difference[CM2_ERROR_MESSAGE_MAX];
	array_gen_rows_t rows = { .count = 0 };
	const io_part_t *io = pair->main.m.io;
	cm2_error_t error;

	/*
	 * The comparison settles both machines; the board they agree on
	 * keeps its fields canonical.
	 */
	if (!array_gen_differ(&pair->main.m, &pair->reference.m, true, &rows,
	    difference, sizeof(difference))) {
		if (fb_board_check(io->board, &io->config, &error) == CM2_OK)
			return (false);
		(void)snprintf(difference, sizeof(difference), "the board "
		    "fails its check: %s", error.message);
	}
	TEST_CHECK(pair->context, false, "backplane %u of %u processors in "
	    "%u sections, seed 0x%" PRIx64 ", bundle %" PRIu64 " (%" PRIu64
	    " commands, %" PRIu64 " loops): %s",
	    pair->main.board->io.backplane,
	    pair->main.board->shape.processors,
	    pair->main.board->shape.sections, seed, bundle, s->commands,
	    s->loops, difference);
	return (true);
}

/*
 * One machine and its reference on streams of seed, from a random
 * initial state, for bundles bundles; a stop ends a stream after the
 * whole comparison, and the next stream starts on fresh machines.
 * Returns the bundles that executed with a command.
 */
static uint64_t
run_pair(test_context_t *context, const board_case_t *board, uint64_t seed,
    uint64_t bundles)
{
	uint64_t done = 0, commands = 0;

	while (done < bundles) {
		pair_t pair = { .context = context };
		io_stream_t stream;
		bool diverged = false;

		if (!open_transfer(context, &pair.main, board,
		    context->fastpaths))
			return (commands);
		if (!open_transfer(context, &pair.reference, board,
		    reference_fastpaths(context->fastpaths))) {
			array_gen_machine_destroy(&pair.main.m);
			return (commands);
		}
		io_stream_init(&stream, board, seed, true, true);
		array_gen_initial_state(&stream.chips, restore_both, &pair);
		while (!pair.failed && done < bundles) {
			cm2_bundle_t bundle;
			cm2_error_t error;
			cm2_array_issued_t issued;

			io_stream_bundle(&stream, &bundle);
			if (!TEST_REQUIRE_STATUS(context, cm2_array_issue(
			    pair.main.m.array, &bundle, &issued, &error),
			    CM2_OK, &error) || !TEST_REQUIRE_STATUS(context,
			    cm2_array_issue(pair.reference.m.array, &bundle,
			    &issued, &error), CM2_OK, &error)) {
				pair.failed = true;
				break;
			}
			done++;
			if (done % PAIR_COMPARE_EVERY != 0)
				continue;
			if (pair_differs(&pair, &stream, seed, done)) {
				diverged = true;
				break;
			}
			if (cm2_array_run_state(pair.main.m.array) !=
			    CM2_ARRAY_RUNNING)
				break;
		}
		if (!diverged && !pair.failed)
			diverged = pair_differs(&pair, &stream, seed, done);
		commands += stream.commands;
		array_gen_machine_destroy(&pair.main.m);
		array_gen_machine_destroy(&pair.reference.m);
		if (diverged || pair.failed)
			return (commands);
		seed = seed * UINT64_C(6364136223846793005) + 1;
	}
	return (commands);
}

/*
 * Engine pairs with a board: on the machines the board can occupy, a
 * board at backplane 1 of 8,192 processors; at backplanes 1 and 2 of
 * 16,384 in one section; at backplane 3 of 16,384 in two sections; at
 * backplanes 2 and 3 of 32,768 in two, the board in each section; and at
 * backplanes 5 and 7 of 32,768 in four, the machine of the case's fast
 * paths and the reference engine run the same streams and agree on the
 * whole state, the I/O part's through its differs hook, the inference
 * record and the stop record. Each of the array's fast paths is off in
 * some set the suite runs, so every engine pair they make is compared.
 * The streams reach the array directly, so the sequencer's fast paths
 * (run-ahead, idle and active skipping, repeats) take no part.
 */
static void
test_engine_pairs(test_context_t *context)
{
	static const board_case_t boards[] = {
		{ SHAPE(8192, 1), { true, 1, 1 } },
		{ SHAPE(16384, 1), { true, 1, 2 } },
		{ SHAPE(16384, 1), { true, 2, 3 } },
		{ SHAPE(16384, 2), { true, 3, 1 } },
		{ SHAPE(32768, 2), { true, 2, 1 } },
		{ SHAPE(32768, 2), { true, 3, 2 } },
		{ SHAPE(32768, 4), { true, 5, 1 } },
		{ SHAPE(32768, 4), { true, 7, 3 } },
	};
	bool default_set = cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default());
	uint64_t bundles = default_set ? PAIR_DEFAULT_BUNDLES :
	    PAIR_OTHER_BUNDLES;

	for (size_t b = 0; b < CM2_NITEMS(boards); b++) {
		uint64_t commands = run_pair(context, &boards[b],
		    UINT64_C(0xf0b0000000000000) + b, bundles);

		TEST_CHECK(context, commands >= bundles / 8, "backplane %u of "
		    "%u processors: %" PRIu64 " bundles with a command",
		    boards[b].io.backplane, boards[b].shape.processors,
		    commands);
	}
}

/* --- The display state -------------------------------------------------- */

#define DISPLAY_BUNDLES		2000
#define DISPLAY_WORDS		8

/*
 * Give a board a display state of its own: colour tables LUT-GO copies
 * from scratch words DISPLAY_WORDS of which hold words of seed, then the
 * start pointer seed; then overwrite those words and AUTOINC with the
 * values every board gets, so the boards differ in their display states
 * alone.
 */
static bool
set_display_state(transfer_t *t, uint16_t seed)
{
	if (!WRITE(t, REG_AUTOINC, 0x400))
		return (false);
	for (uint16_t w = 0; w < DISPLAY_WORDS; w++) {
		if (!WRITE(t, REG_SCRATCH, (uint16_t)(seed * 31u + w)))
			return (false);
	}
	if (!WRITE(t, REG_AUTOINC, 0x400) || !WRITE(t, REG_LUT_GO, 0) ||
	    !WRITE(t, REG_LOAD_START, seed) || !WRITE(t, REG_AUTOINC, 0x400))
		return (false);
	for (uint16_t w = 0; w < DISPLAY_WORDS; w++) {
		if (!WRITE(t, REG_SCRATCH, w))
			return (false);
	}
	return (WRITE(t, REG_AUTOINC, 0));
}

/*
 * Compare two machines whose boards may differ in their display states:
 * with b's display state set to a's for the comparison, and put back.
 * Both machines are settled first, so that no queued command applies to
 * a board after the swap.
 */
static bool
display_differs(test_context_t *context, transfer_t *a, transfer_t *b,
    uint64_t bundle)
{
	fb_board_t *board = b->m.io->board;
	uint8_t lut[FB_LUT_BYTES];
	uint16_t start;
	char difference[CM2_ERROR_MESSAGE_MAX];
	array_gen_rows_t rows = { .count = 0 };
	cm2_array_view_t view;
	cm2_error_t error;
	bool differs;

	if (!TEST_REQUIRE_STATUS(context, cm2_array_observe(a->m.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error) ||
	    !TEST_REQUIRE_STATUS(context, cm2_array_observe(b->m.array,
	    CM2_ARRAY_NOW, &view, &error), CM2_OK, &error))
		return (true);
	start = board->display_start;
	bcopy(board->lut, lut, sizeof(lut));
	bcopy(a->m.io->board->lut, board->lut, sizeof(lut));
	board->display_start = a->m.io->board->display_start;
	differs = array_gen_differ(&a->m, &b->m, true, &rows, difference,
	    sizeof(difference));
	bcopy(lut, board->lut, sizeof(lut));
	board->display_start = start;
	if (differs)
		TEST_CHECK(context, false, "bundle %" PRIu64 ": the boards "
		    "differ beyond their display states: %s", bundle,
		    difference);
	return (differs);
}

/*
 * Nothing the machine computes reads the display state: two boards that
 * differ only in their colour tables and start pointers, set by LUT-GO
 * and LOAD-START-POINTER from scratch words later overwritten, run one
 * random stream and agree on every result and on every field but those
 * two, which still differ at the end. The second machine's sense
 * outputs, stops and inference records are compared through the whole
 * state, RDATA among them.
 */
static void
test_display_state_independent(test_context_t *context)
{
	transfer_t a, b;
	io_stream_t stream;

	if (!open_transfer(context, &a, &board_8k, context->fastpaths))
		return;
	if (!open_transfer(context, &b, &board_8k, context->fastpaths)) {
		array_gen_machine_destroy(&a.m);
		return;
	}
	if (!set_display_state(&a, 0x1111) || !set_display_state(&b, 0x2222) ||
	    !TEST_REQUIRE(context, a.m.io->board->display_start !=
	    b.m.io->board->display_start && bcmp(a.m.io->board->lut,
	    b.m.io->board->lut, FB_LUT_BYTES) != 0, "the boards' display "
	    "states are alike") || display_differs(context, &a, &b, 0))
		goto out;
	io_stream_init(&stream, &board_8k, UINT64_C(0xd15b1a7000000001),
	    false, false);
	for (uint64_t n = 1; n <= DISPLAY_BUNDLES; n++) {
		cm2_array_issued_t issued;
		cm2_bundle_t bundle;
		cm2_error_t error;

		io_stream_bundle(&stream, &bundle);
		if (!TEST_REQUIRE_STATUS(context, cm2_array_issue(a.m.array,
		    &bundle, &issued, &error), CM2_OK, &error) ||
		    !TEST_REQUIRE_STATUS(context, cm2_array_issue(b.m.array,
		    &bundle, &issued, &error), CM2_OK, &error))
			goto out;
		if (n % PAIR_COMPARE_EVERY == 0 &&
		    display_differs(context, &a, &b, n))
			goto out;
		if (cm2_array_run_state(a.m.array) != CM2_ARRAY_RUNNING)
			break;
	}
	if (!display_differs(context, &a, &b, DISPLAY_BUNDLES)) {
		char text[CM2_ERROR_MESSAGE_MAX];

		TEST_CHECK(context, stream.commands > DISPLAY_BUNDLES / 8 &&
		    a.m.io->board->display_start !=
		    b.m.io->board->display_start && bcmp(a.m.io->board->lut,
		    b.m.io->board->lut, FB_LUT_BYTES) != 0, "%" PRIu64
		    " commands, ending %s; or the display states became "
		    "alike",
		    stream.commands, stop_text(&a.m, text, sizeof(text)));
	}
out:
	array_gen_machine_destroy(&a.m);
	array_gen_machine_destroy(&b.m);
}

static const test_case_t cases[] = {
	TEST_CASE(test_stepping_cases),
	TEST_CASE(test_stepping_rules),
	TEST_CASE(test_address_wrap),
	TEST_CASE(test_superword_plane_map),
	TEST_CASE(test_superword_overlay),
	TEST_CASE(test_read_pipe),
	TEST_CASE(test_read_overlay),
	TEST_CASE(test_read_without_board),
	TEST_CASE(test_serial_port),
	TEST_CASE(test_serial_overlay),
	TEST_CASE(test_unmodeled_transfers),
	TEST_CASE(test_line_restore),
	TEST_CASE(test_one_pass),
	TEST_CASE(test_engine_pairs),
	TEST_CASE(test_display_state_independent),
};

int
main(void)
{
	return (test_main("fb_transfer", cases, CM2_NITEMS(cases)));
}

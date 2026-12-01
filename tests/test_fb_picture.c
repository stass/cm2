/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The framebuffer's renderer (src/io/fb_picture.c) and the picture's
 * inspection functions:
 *
 *  - each reading V1 to V9 on a constructed board: the enables, both
 *    sizes, replication on both monitors, the scan-line entries and the
 *    NTSC fields, each tag and an unknown one with the tag's row, a run
 *    crossing the end of the block addresses, 8-bit and 24-bit colour,
 *    the three overlay cases and the overlay switched off, and the
 *    colour tables and start pointer LUT-GO and LOAD-START-POINTER set
 *    on a machine;
 *  - bounds: random boards render without a fault, inside width x
 *    height, under the sanitizers;
 *  - purity: rendering twice gives the same bytes and
 *    leaves the machine's state digest as it was;
 *  - the generation: on a random command stream, a step that leaves the
 *    generation leaves the picture, and the write commands advance it,
 *    WRITE-BLOCK among them;
 *  - cm2_inspect_picture() and cm2_inspect_picture_generation() on a
 *    machine with a framebuffer, at power-up and after queued writes
 *    they execute first, on one without and on a handle on none.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/inspect.h>
#include <cm2/machine.h>

#include "array/generator.h"
#include "array/part.h"
#include "core/inspect_impl.h"
#include "core/machine_impl.h"
#include "io/fb_picture.h"
#include "io/io.h"
#include "io/io_impl.h"
#include "support/machine_drive.h"
#include "harness.h"

/* SYSCNTL's bits the readings name [constants.lisp]. */
#define SYS_OVERLAY		0x0002u
#define SYS_GENLOCK		0x0004u
#define SYS_VIDEO		0x0008u
#define SYS_DISPLAY		0x0010u
#define SYS_NTSC		0x0020u
#define SYS_SPECIAL_8		0x0080u
#define SYS_ZOOM_OF(z)		((uint16_t)((z) << 8))	/* bits 14:8 */
#define SYS_NO_ZOOM		0x8000u
#define SYS_SHOWN		(SYS_VIDEO | SYS_DISPLAY)

/* The scan-line tags [slag.lisp]. */
#define TAG_RED			0x3f0u
#define TAG_GREEN		0x3a0u
#define TAG_BLUE		0x350u
#define TAG_ALL			0x000u
#define TAG_ROW_OF(r)		((uint16_t)((r) << 10))	/* bits 11:10 */

/* The colour tables' bases in the 777 table bytes (reading V9). */
#define LUT_GREEN		256u
#define LUT_BLUE		512u

/* IO-CNTL's register codes [companion 3.11] and the registers used. */
#define IO_CNTL_READ_REG	1
#define IO_CNTL_WRITE_REG	2
#define REG_SYSCNTL		0x00u
#define REG_XFERCNTL		0x01u
#define REG_OFFSET		0x02u
#define REG_WIDTH		0x04u
#define REG_START		0x05u
#define REG_LOAD_START		0x06u
#define REG_XFER_GO		0x0au
#define REG_LUT_GO		0x0bu
#define REG_STATUS		0x0fu
#define REG_AUTOINC		0x20u
#define REG_READBACK		0x30u
#define REG_VMEM		0x57u
#define REG_SCRATCH		0x60u
#define IO_CNTL_READ_BLOCK	3	/* bank 0 */
#define IO_CNTL_WRITE_BLOCK	4	/* bank 0 */
#define XFER_WRITE		0x0400u
#define XFER_SUPERWORD_RED	0x083fu	/* superword, red, eight planes */
#define XFER_SERIAL_OVERLAY_2	0x04d0u	/* serial write of overlay plane 2 */

/* The board, number 1 in backplane 1, of an 8,192-processor machine. */
static const array_gen_shape_t shape_8k = {
	.processors = 8192, .memory_bits = 64, .sections = 1,
	.chip_kind = CM2_CHIP_BETA,
};
static const cm2_io_config_t board_1_1 = { true, 1, 1 };
#define SELECT_1_1		(IO_SELECT_BACKPLANE(1) | 1u)

/* --- A constructed board ------------------------------------------------ */

/* A board of its own and a picture to render it into. */
typedef struct canvas {
	fb_board_t	*board;
	cm2_picture_t	 picture;
} canvas_t;

/*
 * A board of zeros and a picture buffer; false, the case skipped, under
 * a fast-path set other than the default, since the renderer reads the
 * board alone and no fast path reaches it.
 */
static bool
canvas_open(test_context_t *context, canvas_t *c)
{
	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()))
		return (false);
	c->board = calloc(1, sizeof(*c->board));
	c->picture.rgb = malloc(CM2_PICTURE_MAX_BYTES);
	c->picture.width = c->picture.height = 0;
	if (TEST_REQUIRE(context, c->board != NULL && c->picture.rgb != NULL,
	    "out of memory"))
		return (true);
	free(c->board);
	free(c->picture.rgb);
	return (false);
}

static void
canvas_close(canvas_t *c)
{
	free(c->board);
	free(c->picture.rgb);
}

static bool
render(test_context_t *context, canvas_t *c)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, fb_render(c->board, &c->picture,
	    &error), CM2_OK, &error));
}

/* Pixel (x, y)'s colour as one number, 0xRRGGBB. */
static uint32_t
at(const canvas_t *c, uint32_t x, uint32_t y)
{
	const uint8_t *p = c->picture.rgb + 3 * ((size_t)y * c->picture.width +
	    x);

	return ((uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]);
}

/* Whether every pixel of the picture is black. */
static bool
all_black(const canvas_t *c)
{
	size_t bytes = (size_t)3 * c->picture.width * c->picture.height;

	for (size_t i = 0; i < bytes; i++) {
		if (c->picture.rgb[i] != 0)
			return (false);
	}
	return (true);
}

/* The video memory index of column x of row r of block b. */
static uint32_t
pixel_of(uint32_t block, uint32_t row, uint32_t x)
{
	return (32u * block + 8u * row + x);
}

/* Scan-line entry at scratch address addr: a block address and a tag. */
static void
put_entry(fb_board_t *board, uint16_t addr, uint16_t block, uint16_t tag)
{
	board->scratch[addr] = block;
	board->scratch[(uint16_t)(addr + 1u)] = tag;
}

/*
 * Tables that tell components apart: red entry v is v, green entry v is
 * v ^ 0x55 and blue entry v is v ^ 0xaa; overlay colour k is
 * (0x10 k, 0x20 k, 0x30 k).
 */
static void
put_tables(fb_board_t *board)
{
	for (uint32_t v = 0; v < 256; v++) {
		board->lut[v] = (uint8_t)v;
		board->lut[LUT_GREEN + v] = (uint8_t)(v ^ 0x55u);
		board->lut[LUT_BLUE + v] = (uint8_t)(v ^ 0xaau);
	}
	for (uint32_t k = 1; k <= 3; k++) {
		board->lut[767 + k] = (uint8_t)(0x10 * k);
		board->lut[770 + k] = (uint8_t)(0x20 * k);
		board->lut[773 + k] = (uint8_t)(0x30 * k);
	}
}

/* The colour 8-bit value v shows through put_tables()'s tables. */
static uint32_t
grey(uint32_t v)
{
	return (v << 16 | (v ^ 0x55u) << 8 | (v ^ 0xaau));
}

/*
 * A shown high-resolution picture without zoom whose every line takes
 * the red buffer's row 0 of block 0 onwards, from a scan-line table at
 * 0x1000, with red pixel p holding p mod 251 + 1 and put_tables()'s
 * colours.
 */
static void
put_red_lines(fb_board_t *board)
{
	board->regs.syscntl = SYS_SHOWN | SYS_NO_ZOOM;
	board->display_start = 0x1000;
	for (uint32_t j = 0; j < 1024; j++)
		put_entry(board, (uint16_t)(0x1000 + 2 * j), 0, TAG_RED);
	for (uint32_t p = 0; p < FB_PIXELS; p++)
		board->red[p] = (uint8_t)(p % 251 + 1);
	put_tables(board);
}

/* --- The readings ------------------------------------------------------- */

/*
 * V1: the picture is black unless video and the display are both
 * enabled; genlock and special-8 change nothing.
 */
static void
test_enables(test_context_t *context)
{
	static const uint16_t enables[] = {
		0, SYS_VIDEO, SYS_DISPLAY, SYS_SHOWN,
	};
	canvas_t c;

	if (!canvas_open(context, &c))
		return;
	put_red_lines(c.board);
	for (size_t i = 0; i < CM2_NITEMS(enables); i++) {
		c.board->regs.syscntl = enables[i] | SYS_NO_ZOOM;
		if (!render(context, &c))
			break;
		TEST_CHECK(context, all_black(&c) == (enables[i] != SYS_SHOWN),
		    "SYSCNTL 0x%04x: black %d", c.board->regs.syscntl,
		    (int)all_black(&c));
	}
	c.board->regs.syscntl = SYS_SHOWN | SYS_NO_ZOOM;
	if (render(context, &c)) {
		uint32_t plain = at(&c, 9, 3);

		c.board->regs.syscntl |= SYS_GENLOCK | SYS_SPECIAL_8;
		if (render(context, &c))
			TEST_CHECK(context, at(&c, 9, 3) == plain &&
			    plain == grey(pixel_of(1, 0, 1) % 251 + 1),
			    "genlock and special-8 change the picture: 0x%06x, "
			    "0x%06x", plain, at(&c, 9, 3));
	}
	canvas_close(&c);
}

/* V2: 640 x 512 in NTSC mode, 1,280 x 1,024 otherwise, blank or shown. */
static void
test_sizes(test_context_t *context)
{
	static const struct {
		uint16_t	syscntl;
		uint32_t	width, height;
	} cases[] = {
		{ 0, 1280, 1024 }, { SYS_SHOWN, 1280, 1024 },
		{ SYS_NTSC, 640, 512 }, { SYS_NTSC | SYS_SHOWN, 640, 512 },
	};
	canvas_t c;

	if (!canvas_open(context, &c))
		return;
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		c.board->regs.syscntl = cases[i].syscntl;
		if (!render(context, &c))
			break;
		TEST_CHECK(context, c.picture.width == cases[i].width &&
		    c.picture.height == cases[i].height, "SYSCNTL 0x%04x: "
		    "%u x %u", cases[i].syscntl, c.picture.width,
		    c.picture.height);
	}
	canvas_close(&c);
}

/*
 * V3: each pixel shows f times across: on the high-resolution monitor
 * 1 under bit 15, else zoom + 1; in NTSC mode floor((v - 8) / 9) + 1
 * for v of 8 or more and 1 below.
 */
static void
test_replication(test_context_t *context)
{
	static const struct {
		uint16_t	syscntl;
		uint32_t	factor;
	} cases[] = {
		{ SYS_NO_ZOOM, 1 },
		{ SYS_NO_ZOOM | SYS_ZOOM_OF(5), 1 },
		{ SYS_ZOOM_OF(0), 1 },
		{ SYS_ZOOM_OF(1), 2 },
		{ SYS_ZOOM_OF(3), 4 },
		{ SYS_ZOOM_OF(127), 128 },
		{ SYS_NTSC | SYS_ZOOM_OF(0), 1 },
		{ SYS_NTSC | SYS_ZOOM_OF(7), 1 },
		{ SYS_NTSC | SYS_ZOOM_OF(8), 1 },
		{ SYS_NTSC | SYS_ZOOM_OF(16), 1 },
		{ SYS_NTSC | SYS_ZOOM_OF(17), 2 },
		{ SYS_NTSC | SYS_ZOOM_OF(26), 3 },
		{ SYS_NTSC | SYS_ZOOM_OF(127), 14 },
		{ SYS_NTSC | SYS_NO_ZOOM | SYS_ZOOM_OF(17), 2 },
	};
	canvas_t c;

	if (!canvas_open(context, &c))
		return;
	put_red_lines(c.board);
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		uint32_t f = cases[i].factor, wrong = 0;

		c.board->regs.syscntl = cases[i].syscntl | SYS_SHOWN;
		if (!render(context, &c))
			break;
		for (uint32_t x = 0; x < c.picture.width; x++) {
			uint32_t s = x / f;

			if (at(&c, x, 0) != grey(pixel_of(s / 8, 0, s % 8) %
			    251 + 1))
				wrong++;
		}
		TEST_CHECK(context, wrong == 0, "SYSCNTL 0x%04x: %u of line "
		    "0's pixels are not those of replication %u",
		    c.board->regs.syscntl, wrong, f);
	}
	canvas_close(&c);
}

/*
 * V4: displayed line j takes the entry at start + 2j, modulo 65,536; in
 * NTSC mode even lines take the even field's entries from start, odd
 * lines the odd field's from start + 486, and lines 486 to 511 are
 * black. Each line here shows block j's row 0, so the block a line
 * shows names the entry it took.
 */
static void
test_lines(test_context_t *context)
{
	canvas_t c;
	uint32_t wrong = 0;

	if (!canvas_open(context, &c))
		return;
	put_tables(c.board);
	for (uint32_t p = 0; p < FB_PIXELS; p++)
		c.board->red[p] = (uint8_t)(p / 32 % 251 + 1);
	/* High resolution, the table wrapping past scratch word 65,535. */
	c.board->regs.syscntl = SYS_SHOWN | SYS_NO_ZOOM;
	c.board->display_start = 0xfff0;
	for (uint32_t j = 0; j < 1024; j++)
		put_entry(c.board, (uint16_t)(0xfff0 + 2 * j), (uint16_t)j,
		    TAG_RED);
	if (render(context, &c)) {
		for (uint32_t j = 0; j < 1024; j++)
			wrong += at(&c, 0, j) != grey(j % 251 + 1);
		TEST_CHECK(context, wrong == 0, "high resolution: %u lines "
		    "take another entry", wrong);
	}
	/* NTSC: the even field at 0x2000, the odd one 486 words later. */
	c.board->regs.syscntl = SYS_NTSC | SYS_SHOWN;
	c.board->display_start = 0x2000;
	for (uint32_t k = 0; k < 243; k++) {
		put_entry(c.board, (uint16_t)(0x2000 + 2 * k),
		    (uint16_t)(2 * k), TAG_RED);
		put_entry(c.board, (uint16_t)(0x2000 + 486 + 2 * k),
		    (uint16_t)(2 * k + 1), TAG_RED);
	}
	for (uint32_t k = 243; k < 300; k++)
		put_entry(c.board, (uint16_t)(0x2000 + 486 + 2 * k), 5,
		    TAG_RED);
	wrong = 0;
	if (render(context, &c)) {
		for (uint32_t j = 0; j < 512; j++) {
			uint32_t expected = j < 486 ? grey(j % 251 + 1) : 0;

			wrong += at(&c, 0, j) != expected;
		}
		TEST_CHECK(context, wrong == 0, "NTSC: %u lines take another "
		    "entry or are not black past 485", wrong);
	}
	canvas_close(&c);
}

/*
 * V5: a tag's bits 9:0 name the buffer, red, green, blue or all three,
 * and any other value leaves the line black; bits 11:10 name the row.
 * Every buffer's pixel p holds a value of its own, and a tag's bits
 * 15:12 change nothing.
 */
typedef enum shown_buffer {
	SHOWN_RED, SHOWN_GREEN, SHOWN_BLUE, SHOWN_ALL, SHOWN_NONE
} shown_buffer_t;

static void
test_tags(test_context_t *context)
{
	static const struct {
		uint16_t	tag;
		shown_buffer_t	shown;
	} cases[] = {
		{ TAG_RED, SHOWN_RED }, { TAG_GREEN, SHOWN_GREEN },
		{ TAG_BLUE, SHOWN_BLUE }, { TAG_ALL, SHOWN_ALL },
		{ 0x3f1, SHOWN_NONE }, { 0x001, SHOWN_NONE },
		{ 0x3ff, SHOWN_NONE }, { 0xf000 | TAG_GREEN, SHOWN_GREEN },
	};
	canvas_t c;

	if (!canvas_open(context, &c))
		return;
	put_tables(c.board);
	for (uint32_t p = 0; p < FB_PIXELS; p++) {
		c.board->red[p] = (uint8_t)(p % 61 + 1);
		c.board->green[p] = (uint8_t)(p % 67 + 70);
		c.board->blue[p] = (uint8_t)(p % 71 + 140);
	}
	c.board->regs.syscntl = SYS_SHOWN | SYS_NO_ZOOM;
	c.board->display_start = 0;
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		for (uint32_t row = 0; row < 4; row++) {
			uint16_t tag = (uint16_t)(cases[i].tag |
			    TAG_ROW_OF(row));
			uint32_t p = pixel_of(40, row, 3), expected;

			put_entry(c.board, 0, 40, tag);
			if (!render(context, &c))
				goto out;
			switch (cases[i].shown) {
			case SHOWN_RED:
				expected = grey(c.board->red[p]);
				break;
			case SHOWN_GREEN:
				expected = grey(c.board->green[p]);
				break;
			case SHOWN_BLUE:
				expected = grey(c.board->blue[p]);
				break;
			case SHOWN_ALL:
				expected = (uint32_t)c.board->red[p] << 16 |
				    (uint32_t)(c.board->green[p] ^ 0x55u) << 8 |
				    (c.board->blue[p] ^ 0xaau);
				break;
			case SHOWN_NONE:
			default:
				expected = 0;
				break;
			}
			TEST_CHECK(context, at(&c, 3, 0) == expected, "tag "
			    "0x%04x: 0x%06x, expected 0x%06x", tag,
			    at(&c, 3, 0), expected);
		}
	}
out:
	canvas_close(&c);
}

/*
 * V6: pixel s of a line lies in block (A + s / 8) mod 65,536, so a run
 * from block 0xfffe goes on through 0xffff into block 0.
 */
static void
test_run(test_context_t *context)
{
	canvas_t c;
	uint32_t wrong = 0;

	if (!canvas_open(context, &c))
		return;
	put_red_lines(c.board);
	put_entry(c.board, 0x1000, 0xfffe, TAG_RED | TAG_ROW_OF(2));
	if (render(context, &c)) {
		for (uint32_t x = 0; x < 64; x++) {
			uint16_t block = (uint16_t)(0xfffe + x / 8);
			uint32_t value = pixel_of(block, 2, x % 8) % 251 + 1;

			wrong += at(&c, x, 0) != grey(value);
		}
		TEST_CHECK(context, wrong == 0, "%u of the run's first 64 "
		    "pixels come from elsewhere", wrong);
	}
	canvas_close(&c);
}

/*
 * V7: an 8-bit pixel's value indexes all three tables, a 24-bit pixel's
 * three values each its own table.
 */
static void
test_colour(test_context_t *context)
{
	canvas_t c;
	uint32_t p = pixel_of(0, 0, 0);

	if (!canvas_open(context, &c))
		return;
	for (uint32_t i = 0; i < FB_LUT_BYTES; i++)
		c.board->lut[i] = (uint8_t)(i * 7 + i / 256 * 3 + 1);
	c.board->red[p] = 0x12;
	c.board->green[p] = 0x34;
	c.board->blue[p] = 0x56;
	c.board->regs.syscntl = SYS_SHOWN | SYS_NO_ZOOM;
	put_entry(c.board, 0, 0, TAG_BLUE);
	put_entry(c.board, 2, 0, TAG_ALL);
	if (render(context, &c)) {
		const uint8_t *lut = c.board->lut;
		uint32_t eight = (uint32_t)lut[0x56] << 16 |
		    (uint32_t)lut[LUT_GREEN + 0x56] << 8 | lut[LUT_BLUE + 0x56];
		uint32_t full = (uint32_t)lut[0x12] << 16 |
		    (uint32_t)lut[LUT_GREEN + 0x34] << 8 | lut[LUT_BLUE + 0x56];

		TEST_CHECK(context, at(&c, 0, 0) == eight, "8-bit: 0x%06x, "
		    "expected 0x%06x", at(&c, 0, 0), eight);
		TEST_CHECK(context, at(&c, 0, 1) == full, "24-bit: 0x%06x, "
		    "expected 0x%06x", at(&c, 0, 1), full);
	}
	canvas_close(&c);
}

/*
 * V8: with the overlay shown, a value whose colour number k is 1 to 3
 * shows overlay colour k, else bit 2 shows white and bit 3 black, and 0
 * shows the buffer; with it switched off every pixel shows the buffer.
 */
static void
test_overlay(test_context_t *context)
{
	static const struct {
		uint8_t		overlay;
		uint32_t	shown;		/* 0xffffffff: the buffer */
	} cases[] = {
		{ 0x0, 0xffffffffu },
		{ 0x1, 0x102030 }, { 0x2, 0x204060 }, { 0x3, 0x306090 },
		{ 0x4, 0xffffff }, { 0x8, 0x000000 }, { 0xc, 0xffffff },
		{ 0x5, 0x102030 }, { 0xb, 0x306090 },
	};
	canvas_t c;

	if (!canvas_open(context, &c))
		return;
	put_red_lines(c.board);
	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		uint32_t p = pixel_of(0, 0, 4);
		uint32_t buffer = grey(c.board->red[p]);

		c.board->overlay[p] = cases[i].overlay;
		c.board->regs.syscntl = SYS_SHOWN | SYS_NO_ZOOM | SYS_OVERLAY;
		if (!render(context, &c))
			break;
		TEST_CHECK(context, at(&c, 4, 0) == (cases[i].shown ==
		    0xffffffffu ? buffer : cases[i].shown), "overlay 0x%x: "
		    "0x%06x", cases[i].overlay, at(&c, 4, 0));
		c.board->regs.syscntl &= (uint16_t)~SYS_OVERLAY;
		if (!render(context, &c))
			break;
		TEST_CHECK(context, at(&c, 4, 0) == buffer, "overlay 0x%x "
		    "switched off: 0x%06x", cases[i].overlay, at(&c, 4, 0));
	}
	canvas_close(&c);
}

/* --- A machine with a board --------------------------------------------- */

static bool
open_machine(test_context_t *context, array_gen_machine_t *m)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, array_gen_machine_create_io(m,
	    &shape_8k, CM2_SPRINT_VERSION_2, &board_1_1, context->fastpaths,
	    &error), CM2_OK, &error));
}

/*
 * Queue one command to the board, in a NOP of the chips, on an array of
 * one section; the array executes it when next observed.
 */
static bool
issue_command(cm2_array_t *array, uint8_t code, uint32_t reg,
    uint16_t value)
{
	cm2_bundle_t bundle;
	cm2_array_issued_t issued;
	cm2_error_t error;

	bzero(&bundle, sizeof(bundle));
	bundle.clocked = 1;
	cm2_bundle_set_one_group(&bundle);
	bundle.section[0].fields.io_cntl = code;
	bundle.section[0].fields.io_select = SELECT_1_1;
	bundle.section[0].fields.maddr = reg;
	bundle.section[0].fields.instr = value;
	return (cm2_array_issue(array, &bundle, &issued, &error) == CM2_OK);
}

/*
 * Issue one command to the board and execute it; true when the array is
 * still running.
 */
static bool
command(array_gen_machine_t *m, uint8_t code, uint32_t reg, uint16_t value)
{
	cm2_array_view_t view;
	cm2_error_t error;

	if (!issue_command(m->array, code, reg, value))
		return (false);
	if (cm2_array_observe(m->array, CM2_ARRAY_NOW, &view, &error) !=
	    CM2_OK)
		return (false);
	return (cm2_array_run_state(m->array) == CM2_ARRAY_RUNNING);
}

#define WRITE(m, reg, value)	command((m), IO_CNTL_WRITE_REG, (reg), (value))

/* One register write of a list. */
typedef struct reg_write {
	uint32_t	reg;
	uint16_t	value;
} reg_write_t;

/* Each write of the list in turn; false at the first that stops. */
static bool
write_all(array_gen_machine_t *m, const reg_write_t *writes, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		if (!WRITE(m, writes[i].reg, writes[i].value))
			return (false);
	}
	return (true);
}

/* The machine's I/O part, settled. */
static const io_part_t *
machine_io(array_gen_machine_t *m)
{
	return (array_part_settled(m->array, CM2_ARRAY_PART_IO));
}

static bool
render_machine(test_context_t *context, array_gen_machine_t *m,
    cm2_picture_t *picture)
{
	cm2_error_t error;

	return (TEST_REQUIRE_STATUS(context, io_picture_render(machine_io(m),
	    picture, &error), CM2_OK, &error));
}

/*
 * V9: LUT-GO copies the low bytes of 777 scratch words from AUTOINC on
 * into the tables, red, green, blue and the overlay colours, and
 * LOAD-START-POINTER's value is the shown scan-line table's address.
 * Scratch word 0x400 + i holds 0xab00 + t(i), t(i) being i + 85 (i /
 * 256) + 1 modulo 256, so pixel value 0 shows (t(0), t(256), t(512)).
 */
static void
test_tables(test_context_t *context)
{
	/*
	 * Line 1's entry at 0x1002, block 0 under an unknown tag; LUT-GO
	 * from 0x400; the table at 0x1000 shown.
	 */
	static const reg_write_t shown[] = {
		{ REG_AUTOINC, 0x1002 }, { REG_SCRATCH, 0 },
		{ REG_SCRATCH, 0x3f1 }, { REG_AUTOINC, 0x400 },
		{ REG_LUT_GO, 0 }, { REG_LOAD_START, 0x1000 },
		{ REG_SYSCNTL, SYS_SHOWN | SYS_NO_ZOOM },
	};
	array_gen_machine_t m;
	cm2_picture_t picture = { .rgb = malloc(CM2_PICTURE_MAX_BYTES) };
	bool ok;
	uint32_t wrong = 0;

	if (!TEST_REQUIRE(context, picture.rgb != NULL, "out of memory"))
		return;
	if (!open_machine(context, &m)) {
		free(picture.rgb);
		return;
	}
	ok = WRITE(&m, REG_AUTOINC, 0x400);
	for (uint32_t i = 0; ok && i < FB_LUT_BYTES; i++)
		ok = WRITE(&m, REG_SCRATCH, (uint16_t)(0xab00u |
		    ((i + 85u * (i / 256) + 1u) & 0xffu)));
	if (ok)
		ok = write_all(&m, shown, CM2_NITEMS(shown));
	if (!TEST_REQUIRE(context, ok, "a register write stopped"))
		goto out;
	for (uint32_t i = 0; i < FB_LUT_BYTES; i++)
		wrong += machine_io(&m)->board->lut[i] != (uint8_t)(i + 85u *
		    (i / 256) + 1u);
	TEST_CHECK(context, wrong == 0 &&
	    machine_io(&m)->board->display_start == 0x1000, "%u table bytes "
	    "differ, start 0x%04x", wrong,
	    machine_io(&m)->board->display_start);
	if (render_machine(context, &m, &picture)) {
		const uint8_t *line0 = picture.rgb;
		const uint8_t *line1 = picture.rgb + 3 * picture.width;

		TEST_CHECK(context, line0[0] == 1 && line0[1] == 86 &&
		    line0[2] == 171 && line1[0] == 0 && line1[1] == 0 &&
		    line1[2] == 0, "line 0 shows %u %u %u, line 1 %u %u %u",
		    line0[0], line0[1], line0[2], line1[0], line1[1],
		    line1[2]);
	}
out:
	array_gen_machine_destroy(&m);
	free(picture.rgb);
}

/* --- Bounds and purity -------------------------------------------------- */

#define BOUNDS_BOARDS		12
#define GUARD_BYTE		0xa5u

/*
 * Random bytes from the board's scratch memory to its end, eight at a
 * time; of the registers, the renderer reads SYSCNTL alone.
 */
static void
randomize_board(fb_board_t *board, array_gen_random_t *random)
{
	uint8_t *bytes = (uint8_t *)board;
	size_t i = offsetof(fb_board_t, scratch);

	for (; i + 8 <= sizeof(*board); i += 8) {
		uint64_t word = array_gen_next(random);

		memcpy(bytes + i, &word, 8);
	}
	for (; i < sizeof(*board); i++)
		bytes[i] = (uint8_t)array_gen_below(random, 256);
}

/*
 * Random boards: every scratch word, table byte and pixel random, the
 * overlay within its four bits, as the board keeps it, SYSCNTL random
 * but shown,
 * the zoom at its largest in a third of them, and a scan-line table
 * whose every entry has a tag that names a buffer, any row and a block
 * address near the end of the block addresses in half of them, at a
 * start pointer near the end of scratch memory in those. Every line
 * renders, without a fault, and no byte past width x height of the
 * buffer is written.
 */
static void
test_bounds(test_context_t *context)
{
	static const uint16_t tags[] = {
		TAG_RED, TAG_GREEN, TAG_BLUE, TAG_ALL,
	};
	array_gen_random_t random;
	canvas_t c;

	if (!canvas_open(context, &c))
		return;
	array_gen_seed(&random, UINT64_C(0xb0a2d5));
	for (uint32_t n = 0; n < BOUNDS_BOARDS; n++) {
		bool near_end = n % 2 == 0;
		size_t used, untouched = 0;
		fb_board_t *board = c.board;

		randomize_board(board, &random);
		for (uint32_t p = 0; p < FB_PIXELS; p++)
			board->overlay[p] &= 0xfu;
		board->regs.syscntl = (uint16_t)(array_gen_below(&random,
		    1u << 16) | SYS_SHOWN);
		if (n % 3 == 0)
			board->regs.syscntl = (uint16_t)((board->regs.syscntl &
			    ~SYS_NO_ZOOM) | SYS_ZOOM_OF(127));
		if (near_end)
			board->display_start = (uint16_t)(0xffff -
			    array_gen_below(&random, 16));
		for (uint32_t j = 0; j < 1024; j++) {
			uint16_t block = near_end ? (uint16_t)(0xffff -
			    array_gen_below(&random, 4)) :
			    (uint16_t)array_gen_below(&random, 1u << 16);
			uint16_t tag = (uint16_t)(tags[array_gen_below(&random,
			    4)] | TAG_ROW_OF(array_gen_below(&random, 4)) |
			    array_gen_below(&random, 16) << 12);

			put_entry(board, (uint16_t)(board->display_start +
			    2 * j), block, tag);
		}
		memset(c.picture.rgb, GUARD_BYTE, CM2_PICTURE_MAX_BYTES);
		if (!render(context, &c))
			break;
		used = (size_t)3 * c.picture.width * c.picture.height;
		for (size_t i = used; i < CM2_PICTURE_MAX_BYTES; i++)
			untouched += c.picture.rgb[i] == GUARD_BYTE;
		TEST_CHECK(context, used <= CM2_PICTURE_MAX_BYTES &&
		    untouched == CM2_PICTURE_MAX_BYTES - used, "board %u: "
		    "%zu bytes past the picture written",
		    n, CM2_PICTURE_MAX_BYTES - used - untouched);
	}
	{
		cm2_picture_t none = { .rgb = NULL };
		cm2_error_t error;

		TEST_CHECK_STATUS(context, fb_render(c.board, &none, &error),
		    CM2_ERR_INVALID, &error);
	}
	canvas_close(&c);
}

/*
 * F8: two renders of one state give the same bytes in every member, and
 * the machine's state digest, memory included, is the same before and
 * after.
 */
static void
test_pure(test_context_t *context)
{
	/* Line 0 shows all three buffers from block 7, with the overlay. */
	static const reg_write_t shown[] = {
		{ REG_AUTOINC, 0 }, { REG_SCRATCH, 7 },
		{ REG_SCRATCH, TAG_ALL },
		{ REG_SYSCNTL, SYS_SHOWN | SYS_OVERLAY | SYS_ZOOM_OF(2) },
	};
	array_gen_machine_t m;
	cm2_picture_t a = { .rgb = malloc(CM2_PICTURE_MAX_BYTES) };
	cm2_picture_t b = { .rgb = malloc(CM2_PICTURE_MAX_BYTES) };
	uint64_t before, after;
	cm2_error_t error;

	if (!TEST_REQUIRE(context, a.rgb != NULL && b.rgb != NULL,
	    "out of memory") || !open_machine(context, &m)) {
		free(a.rgb);
		free(b.rgb);
		return;
	}
	if (!TEST_REQUIRE(context, write_all(&m, shown, CM2_NITEMS(shown)),
	    "a register write stopped"))
		goto out;
	if (!TEST_REQUIRE_STATUS(context, cm2_array_state_digest(m.array, true,
	    &before, &error), CM2_OK, &error))
		goto out;
	memset(a.rgb, 1, CM2_PICTURE_MAX_BYTES);
	memset(b.rgb, 2, CM2_PICTURE_MAX_BYTES);
	if (!render_machine(context, &m, &a) ||
	    !render_machine(context, &m, &b))
		goto out;
	if (!TEST_REQUIRE_STATUS(context, cm2_array_state_digest(m.array,
	    true, &after, &error), CM2_OK, &error))
		goto out;
	TEST_CHECK(context, a.width == b.width && a.height == b.height &&
	    memcmp(a.rgb, b.rgb, (size_t)3 * a.width * a.height) == 0 &&
	    before == after, "two renders differ, or the digest moved from "
	    "0x%016llx to 0x%016llx", (unsigned long long)before,
	    (unsigned long long)after);
out:
	array_gen_machine_destroy(&m);
	free(a.rgb);
	free(b.rgb);
}

/* --- The generation ----------------------------------------------------- */

#define GENERATION_COMMANDS	160

/*
 * A random register command the board's model covers, kept in step with
 * the XFERCNTL it last wrote so that a VMEM-PORT access goes the serial
 * path's way; one that would go the other way is a SCRATCH access.
 */
static void
draw_register_command(array_gen_random_t *random, uint16_t *xfercntl,
    uint8_t *code, uint32_t *reg, uint16_t *value)
{
	static const uint32_t written[] = {
		REG_SYSCNTL, REG_XFERCNTL, REG_OFFSET, REG_WIDTH, REG_START,
		REG_LOAD_START, REG_XFER_GO, REG_LUT_GO, REG_AUTOINC,
		REG_SCRATCH, REG_VMEM,
	};
	static const uint32_t read[] = {
		REG_STATUS, REG_READBACK, REG_SCRATCH, REG_VMEM,
	};
	bool write = array_gen_one_in(random, 2);

	*value = (uint16_t)array_gen_below(random, 1u << 16);
	if (write) {
		*code = IO_CNTL_WRITE_REG;
		*reg = written[array_gen_below(random, CM2_NITEMS(written))];
	} else {
		*code = IO_CNTL_READ_REG;
		*reg = read[array_gen_below(random, CM2_NITEMS(read))];
	}
	switch (*reg) {
	case REG_SYSCNTL:
		/* Shown in most draws, never in wide transfer mode. */
		*value = (uint16_t)((*value | (array_gen_one_in(random, 4) ?
		    0 : SYS_SHOWN)) & ~1u);
		break;
	case REG_XFERCNTL:
		/* The serial path, either way, any buffer and plane. */
		*value &= 0x07ffu & ~0x0800u;
		*xfercntl = *value;
		break;
	case REG_VMEM:
		if (((*xfercntl & XFER_WRITE) != 0) != write)
			*reg = REG_SCRATCH;
		break;
	default:
		break;
	}
}

/*
 * On a random stream of register commands, after every command: where
 * the generation stands, the picture stands; every write command the
 * board answers advances the generation by one and every read leaves it.
 * The stream must meet both kinds and change the picture. It renders
 * after every command, so it runs under the default fast paths alone;
 * the rule holds by construction under every engine, since only the I/O
 * part's own commit advances the generation and every engine calls that
 * commit the same way.
 */
static void
test_generation(test_context_t *context)
{
	array_gen_machine_t m;
	array_gen_random_t random;
	cm2_picture_t pictures[2] = {
		{ .rgb = malloc(CM2_PICTURE_MAX_BYTES) },
		{ .rgb = malloc(CM2_PICTURE_MAX_BYTES) },
	};
	uint32_t reads = 0, changes = 0;
	uint16_t xfercntl = 0;
	uint64_t generation;

	if (!cm2_fastpath_set_equal(context->fastpaths,
	    cm2_fastpath_set_default()))
		goto skip;
	if (!TEST_REQUIRE(context, pictures[0].rgb != NULL &&
	    pictures[1].rgb != NULL, "out of memory") ||
	    !open_machine(context, &m))
		goto skip;
	array_gen_seed(&random, UINT64_C(0x9e2e7a71));
	generation = io_picture_generation(machine_io(&m));
	if (!render_machine(context, &m, &pictures[0]))
		goto out;
	for (uint32_t n = 1; n <= GENERATION_COMMANDS; n++) {
		cm2_picture_t *now = &pictures[n % 2];
		const cm2_picture_t *then = &pictures[(n + 1) % 2];
		uint64_t next;
		uint32_t reg;
		uint16_t value;
		uint8_t code;
		bool same;

		draw_register_command(&random, &xfercntl, &code, &reg, &value);
		if (!TEST_REQUIRE(context, command(&m, code, reg, value),
		    "command %u, IO-CNTL %u at 0x%x, stopped", n, code, reg) ||
		    !render_machine(context, &m, now))
			goto out;
		next = io_picture_generation(machine_io(&m));
		same = now->width == then->width && now->height ==
		    then->height && memcmp(now->rgb, then->rgb,
		    (size_t)3 * now->width * now->height) == 0;
		TEST_CHECK(context, next == generation +
		    (code == IO_CNTL_WRITE_REG ? 1 : 0), "command %u, IO-CNTL "
		    "%u at 0x%x: generation %llu after %llu", n, code, reg,
		    (unsigned long long)next, (unsigned long long)generation);
		TEST_CHECK(context, next != generation || same, "command %u, "
		    "IO-CNTL %u at 0x%x: the picture changed under generation "
		    "%llu", n, code, reg, (unsigned long long)next);
		reads += code == IO_CNTL_READ_REG;
		changes += !same;
		generation = next;
	}
	TEST_CHECK(context, reads > 0 && changes > 0, "%u reads and %u "
	    "picture changes: the stream exercises too little", reads,
	    changes);
out:
	array_gen_machine_destroy(&m);
skip:
	free(pictures[0].rgb);
	free(pictures[1].rgb);
}

/*
 * The block commands: a WRITE-BLOCK of a superword write transfer
 * advances the generation by one, and a READ-BLOCK of a read transfer
 * leaves it.
 */
static void
test_block_generation(test_context_t *context)
{
	static const reg_write_t write_transfer[] = {
		{ REG_XFERCNTL, XFER_SUPERWORD_RED | XFER_WRITE },
		{ REG_START, 0 }, { REG_WIDTH, 0 }, { REG_OFFSET, 0 },
		{ REG_XFER_GO, 0 },
	};
	static const reg_write_t read_transfer[] = {
		{ REG_XFERCNTL, XFER_SUPERWORD_RED }, { REG_XFER_GO, 0 },
	};
	array_gen_machine_t m;
	uint64_t before;

	if (!open_machine(context, &m))
		return;
	if (!TEST_REQUIRE(context, write_all(&m, write_transfer,
	    CM2_NITEMS(write_transfer)), "the write transfer's set-up stopped"))
		goto out;
	before = io_picture_generation(machine_io(&m));
	if (TEST_REQUIRE(context, command(&m, IO_CNTL_WRITE_BLOCK, 0, 0),
	    "the WRITE-BLOCK stopped"))
		TEST_CHECK(context, io_picture_generation(machine_io(&m)) ==
		    before + 1, "the WRITE-BLOCK took the generation from %llu "
		    "to %llu", (unsigned long long)before,
		    (unsigned long long)io_picture_generation(machine_io(&m)));
	if (!TEST_REQUIRE(context, write_all(&m, read_transfer,
	    CM2_NITEMS(read_transfer)), "the read transfer's set-up stopped"))
		goto out;
	before = io_picture_generation(machine_io(&m));
	if (TEST_REQUIRE(context, command(&m, IO_CNTL_READ_BLOCK, 0, 0),
	    "the READ-BLOCK stopped"))
		TEST_CHECK(context, io_picture_generation(machine_io(&m)) ==
		    before, "the READ-BLOCK moved the generation");
out:
	array_gen_machine_destroy(&m);
}

/* --- Inspection --------------------------------------------------------- */

/*
 * Ten register writes that put white on columns 0 to 7 of every line:
 * the picture shown with the overlay; line 0's entry, at 0, names block
 * 0's row 0 in the red buffer, and every other line's, all zeros, the
 * same row in all three; and a serial write of overlay plane 2, white,
 * in row 0 of block 0.
 */
static const reg_write_t white_columns[] = {
	{ REG_SYSCNTL, SYS_SHOWN | SYS_OVERLAY | SYS_NO_ZOOM },
	{ REG_AUTOINC, 0 }, { REG_SCRATCH, 0 }, { REG_SCRATCH, TAG_RED },
	{ REG_LOAD_START, 0 }, { REG_XFERCNTL, XFER_SERIAL_OVERLAY_2 },
	{ REG_START, 0 }, { REG_WIDTH, 0 }, { REG_XFER_GO, 0 },
	{ REG_VMEM, 0x00ff },
};

/* The colour of pixel (x, y) of a picture, as 0xRRGGBB. */
static uint32_t
picture_at(const cm2_picture_t *picture, uint32_t x, uint32_t y)
{
	const uint8_t *p = picture->rgb + 3 * ((size_t)y * picture->width +
	    x);

	return ((uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]);
}

/*
 * After white_columns' writes, queued and not yet executed: the
 * functions execute them first, so the generation counts the ten, and
 * the picture has its white columns.
 */
static void
check_inspection_after_writes(test_context_t *context, cm2_machine_t *m,
    cm2_picture_t *picture)
{
	cm2_inspection_t inspection;
	cm2_error_t error;
	uint64_t generation = 0;

	for (size_t i = 0; i < CM2_NITEMS(white_columns); i++) {
		if (!TEST_REQUIRE(context, issue_command(machine_array(m),
		    IO_CNTL_WRITE_REG, white_columns[i].reg,
		    white_columns[i].value), "write %zu was refused", i))
			return;
	}
	cm2_inspection_init(&inspection, m);
	if (TEST_REQUIRE_STATUS(context, cm2_inspect_picture_generation(
	    &inspection, &generation, &error), CM2_OK, &error))
		TEST_CHECK(context, generation == CM2_NITEMS(white_columns),
		    "generation %llu after %zu writes",
		    (unsigned long long)generation, CM2_NITEMS(white_columns));
	if (!TEST_REQUIRE_STATUS(context, cm2_inspect_picture(&inspection,
	    picture, &error), CM2_OK, &error))
		return;
	TEST_CHECK(context, picture_at(picture, 0, 0) == 0xffffff &&
	    picture_at(picture, 7, 1023) == 0xffffff &&
	    picture_at(picture, 8, 0) == 0 && picture_at(picture, 1279, 1023) ==
	    0, "the white columns: 0x%06x 0x%06x 0x%06x 0x%06x",
	    picture_at(picture, 0, 0), picture_at(picture, 7, 1023),
	    picture_at(picture, 8, 0), picture_at(picture, 1279, 1023));
}

/*
 * The inspection functions on machines of tests/data/cm2-8k.conf: with
 * a framebuffer, generation 0 and a blank high-resolution picture at
 * power-up, a picture without a pixel buffer refused, and the picture of
 * queued writes (check_inspection_after_writes()); without one, and on a
 * handle on no machine, both refused.
 */
static void
test_inspection(test_context_t *context)
{
	cm2_picture_t picture = { .rgb = malloc(CM2_PICTURE_MAX_BYTES) };
	cm2_machine_params_t params;
	cm2_inspection_t inspection;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;
	uint64_t generation = 99;
	bool black = true;

	if (!TEST_REQUIRE(context, picture.rgb != NULL, "out of memory"))
		return;
	machine_drive_config(&config);
	config.io = board_1_1;
	machine_drive_params(&params, context->fastpaths, 1000000);
	if (!TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    &m, &error), CM2_OK, &error)) {
		free(picture.rgb);
		return;
	}
	cm2_inspection_init(&inspection, m);
	TEST_CHECK_STATUS(context, cm2_inspect_picture_generation(&inspection,
	    &generation, &error), CM2_OK, &error);
	TEST_CHECK(context, generation == 0, "generation %llu at power-up",
	    (unsigned long long)generation);
	memset(picture.rgb, 0xff, CM2_PICTURE_MAX_BYTES);
	if (TEST_REQUIRE_STATUS(context, cm2_inspect_picture(&inspection,
	    &picture, &error), CM2_OK, &error)) {
		for (size_t i = 0; i < (size_t)3 * 1280 * 1024; i++)
			black &= picture.rgb[i] == 0;
		TEST_CHECK(context, picture.width == 1280 &&
		    picture.height == 1024 && black, "power-up picture: %u x "
		    "%u, black %d", picture.width, picture.height, (int)black);
	}
	{
		cm2_picture_t none = { .rgb = NULL };

		TEST_CHECK_STATUS(context, cm2_inspect_picture(&inspection,
		    &none, &error), CM2_ERR_INVALID, &error);
	}
	check_inspection_after_writes(context, m, &picture);
	cm2_machine_destroy(m);

	machine_drive_config(&config);
	if (TEST_REQUIRE_STATUS(context, cm2_machine_create(&config, &params,
	    &m, &error), CM2_OK, &error)) {
		cm2_inspection_init(&inspection, m);
		TEST_CHECK_STATUS(context, cm2_inspect_picture_generation(
		    &inspection, &generation, &error), CM2_ERR_INVALID, &error);
		TEST_CHECK_STATUS(context, cm2_inspect_picture(&inspection,
		    &picture, &error), CM2_ERR_INVALID, &error);
		cm2_machine_destroy(m);
	}
	cm2_inspection_init(&inspection, NULL);
	TEST_CHECK_STATUS(context, cm2_inspect_picture_generation(&inspection,
	    &generation, &error), CM2_ERR_INVALID, &error);
	TEST_CHECK_STATUS(context, cm2_inspect_picture(&inspection, &picture,
	    &error), CM2_ERR_INVALID, &error);
	free(picture.rgb);
}

static const test_case_t cases[] = {
	TEST_CASE(test_enables),
	TEST_CASE(test_sizes),
	TEST_CASE(test_replication),
	TEST_CASE(test_lines),
	TEST_CASE(test_tags),
	TEST_CASE(test_run),
	TEST_CASE(test_colour),
	TEST_CASE(test_overlay),
	TEST_CASE(test_tables),
	TEST_CASE(test_bounds),
	TEST_CASE(test_pure),
	TEST_CASE(test_generation),
	TEST_CASE(test_block_generation),
	TEST_CASE(test_inspection),
};

int
main(void)
{
	return (test_main("fb_picture", cases, CM2_NITEMS(cases)));
}

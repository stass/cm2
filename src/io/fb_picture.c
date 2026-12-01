/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The framebuffer's scan-out: the picture the board would put on the
 * monitor, computed from the board's state alone, and the picture's two
 * readers for the inspection functions. Nothing here is a step hook, and
 * nothing the machine computes reads the picture.
 *
 * What the monitor shows rests on readings of the library and the
 * technical summaries, which enter no registry because they decide
 * nothing but the picture: SYSCNTL's enables, size and replication
 * [constants.lisp; low-level.lisp, MAKE-SYSCNTL-WORD, MONITOR-ID-WIDTH,
 * MONITOR-ID-HEIGHT], the scan-line table's entries, fields and tags
 * [slag.lisp; research survey 58, finding 11], and the colour tables and
 * the overlay [TS90 pp. 116-117].
 *
 * Every index is reduced where it is formed: scratch addresses modulo
 * 65,536 by their type, block addresses modulo 65,536, pixels below
 * FB_PIXELS since a block address is 16 bits, colour-table entries below
 * 768 since pixels are bytes, and the overlay colours below FB_LUT_BYTES
 * since an overlay colour's number is at most 3.
 */

#include <stdbool.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/error.h>
#include <cm2/inspect.h>

#include "io/fb_picture.h"
#include "io/io_impl.h"

/* SYSCNTL, register 0x00 [constants.lisp]. */
#define SYS_OVERLAY		0x0002u		/* bit 1: the overlay shows */
#define SYS_VIDEO		0x0008u		/* bit 3: video enable */
#define SYS_DISPLAY		0x0010u		/* bit 4: display enable */
#define SYS_NTSC		0x0020u		/* bit 5: the NTSC monitor */
#define SYS_ZOOM(s)		(((s) >> 8) & 0x7fu)	/* bits 14:8 */
#define SYS_NO_ZOOM		0x8000u		/* bit 15 */

/* The two monitors' sizes [low-level.lisp]. */
#define HIRES_WIDTH		1280u
#define HIRES_HEIGHT		1024u
#define NTSC_WIDTH		640u
#define NTSC_HEIGHT		512u

/*
 * In NTSC mode lines below 486 alternate between the even field's table,
 * at the start pointer, and the odd field's, 486 scratch words after it;
 * lines 486 to 511 are black [slag.lisp].
 */
#define NTSC_SHOWN_LINES	486u
#define NTSC_ODD_FIELD		486u

/* A scan-line tag: bits 9:0 the buffer, bits 11:10 the row [slag.lisp]. */
#define TAG_BUFFER(tag)		((tag) & 0x3ffu)
#define TAG_ROW(tag)		(((tag) >> 10) & 3u)
#define TAG_RED			0x3f0u
#define TAG_GREEN		0x3a0u
#define TAG_BLUE		0x350u
#define TAG_ALL			0x000u

/*
 * The colour tables' layout in the board's 777 table bytes: red, green
 * and blue entries of 256 each, then overlay colour k's red, green and
 * blue at 767 + k, 770 + k and 773 + k for k of 1 to 3 [constants.lisp].
 */
#define LUT_GREEN		256u
#define LUT_BLUE		512u
#define LUT_OVERLAY_RED		767u
#define LUT_OVERLAY_GREEN	770u
#define LUT_OVERLAY_BLUE	773u

/* An overlay pixel's bits beyond its colour number [TS90 p. 117]. */
#define OVERLAY_COLOUR(o)	((o) & 3u)
#define OVERLAY_WHITE		0x4u

/* Which buffers a displayed line shows. */
typedef enum line_source {
	LINE_BLACK,		/* no entry, or an unknown tag */
	LINE_RED,		/* 8-bit colour from one buffer */
	LINE_GREEN,
	LINE_BLUE,
	LINE_ALL		/* 24-bit colour from all three */
} line_source_t;

/* One displayed line, as its scan-line entry describes it. */
typedef struct scan_line {
	line_source_t	source;		/* LINE_BLACK: the line stays black */
	uint16_t	block;		/* its first pixel's block address */
	uint32_t	row;		/* its row within each block, 0 to 3 */
} scan_line_t;

/* What every line of one picture shares, from SYSCNTL decoded once. */
typedef struct scan_out {
	const fb_board_t *board;
	uint32_t	 width;		/* monitor pixels a line */
	uint32_t	 factor;	/* monitor pixels a memory pixel */
	bool		 overlay_shown;
} scan_out_t;

static uint32_t		replication(uint16_t syscntl);
static scan_line_t	decode_line(const fb_board_t *board, uint32_t line);
static line_source_t	tag_source(uint16_t tag);
static void		render_line(const scan_out_t *out,
			    const scan_line_t *scan, uint8_t *line_rgb);
static void		pixel_colour(const scan_out_t *out,
			    line_source_t source, uint32_t pixel,
			    uint8_t colour[3]);

/*
 * The picture is black but where SYSCNTL enables both video and the
 * display; each displayed line takes its scan-line entry, whose block
 * address and tag place it in video memory, and shows its buffer's
 * pixels through the colour tables, the overlay above them.
 */
cm2_status_t
fb_render(const fb_board_t *board, cm2_picture_t *picture,
    cm2_error_t *error)
{
	uint16_t syscntl = board->regs.syscntl;
	bool ntsc = (syscntl & SYS_NTSC) != 0;
	scan_out_t out;

	if (picture->rgb == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the picture has no pixel buffer"));
	picture->width = ntsc ? NTSC_WIDTH : HIRES_WIDTH;
	picture->height = ntsc ? NTSC_HEIGHT : HIRES_HEIGHT;
	bzero(picture->rgb, (size_t)picture->width * picture->height * 3);
	if ((syscntl & SYS_VIDEO) == 0 || (syscntl & SYS_DISPLAY) == 0)
		return (CM2_OK);

	out.board = board;
	out.width = picture->width;
	out.factor = replication(syscntl);
	out.overlay_shown = (syscntl & SYS_OVERLAY) != 0;
	for (uint32_t line = 0; line < picture->height; line++) {
		scan_line_t scan = decode_line(board, line);
		uint8_t *line_rgb = picture->rgb +
		    (size_t)3 * picture->width * line;

		if (scan.source != LINE_BLACK)
			render_line(&out, &scan, line_rgb);
	}
	return (CM2_OK);
}

/*
 * How many monitor pixels each pixel of video memory takes across: on
 * the high-resolution monitor 1 under bit 15 and zoom + 1 otherwise; in
 * NTSC mode the inverse of the library's min(8 + 9z, 127), 1 below 8.
 * In NTSC mode bit 15 is not read, the renderer's choice (an inference):
 * no source says what it does on that monitor.
 */
static uint32_t
replication(uint16_t syscntl)
{
	uint32_t zoom = SYS_ZOOM(syscntl);

	if ((syscntl & SYS_NTSC) != 0)
		return (zoom >= 8 ? (zoom - 8) / 9 + 1 : 1);
	return ((syscntl & SYS_NO_ZOOM) != 0 ? 1 : zoom + 1);
}

/*
 * A displayed line's scan-line entry: its block address at the entry's
 * scratch address and its tag in the word after it. Line j's entry lies
 * at start + 2j; in NTSC mode at start + 2 (j / 2) for an even line and
 * 486 words further for an odd one, and lines 486 and above have none.
 */
static scan_line_t
decode_line(const fb_board_t *board, uint32_t line)
{
	scan_line_t scan = { LINE_BLACK, 0, 0 };
	uint16_t start = board->display_start;
	uint16_t entry_address, tag;

	if ((board->regs.syscntl & SYS_NTSC) == 0) {
		entry_address = (uint16_t)(start + 2u * line);
	} else if (line < NTSC_SHOWN_LINES) {
		uint32_t field = line % 2 != 0 ? NTSC_ODD_FIELD : 0;

		entry_address = (uint16_t)(start + field + 2u * (line / 2));
	} else {
		return (scan);
	}
	tag = board->scratch[(uint16_t)(entry_address + 1u)];
	scan.source = tag_source(tag);
	scan.block = board->scratch[entry_address];
	scan.row = TAG_ROW(tag);
	return (scan);
}

/* What a tag's buffer field names; any other value leaves it black. */
static line_source_t
tag_source(uint16_t tag)
{
	switch (TAG_BUFFER(tag)) {
	case TAG_RED:
		return (LINE_RED);
	case TAG_GREEN:
		return (LINE_GREEN);
	case TAG_BLUE:
		return (LINE_BLUE);
	case TAG_ALL:
		return (LINE_ALL);
	}
	return (LINE_BLACK);
}

/*
 * One displayed line: monitor pixel x shows pixel s = x / factor of the
 * line's run, which lies in block (block + s / 8) mod 65,536, at the
 * line's row and column s mod 8 of it.
 */
static void
render_line(const scan_out_t *out, const scan_line_t *scan,
    uint8_t *line_rgb)
{
	for (uint32_t x = 0; x < out->width; x++) {
		uint32_t s = x / out->factor;
		uint16_t run_block = (uint16_t)(scan->block + s / 8);
		uint32_t pixel = 32u * run_block + 8u * scan->row + s % 8;

		pixel_colour(out, scan->source, pixel, line_rgb + 3 * x);
	}
}

/*
 * A pixel's colour: in 8-bit colour the line's buffer's value indexes
 * all three tables, so it stands for each component's value, and in
 * 24-bit colour each buffer's value indexes its own table. With the
 * overlay shown, a nonzero overlay value replaces it with overlay colour
 * k for a colour number k of 1 to 3, else white for bit 2 and black for
 * bit 3; the order of those three cases is the renderer's choice. TS90
 * gives the overlay's white and black as about 10% brighter than white
 * and darker than black, which the picture approximates as 0xff and
 * 0x00.
 */
static void
pixel_colour(const scan_out_t *out, line_source_t source, uint32_t pixel,
    uint8_t colour[3])
{
	const fb_board_t *board = out->board;
	const uint8_t *lut = board->lut;
	uint8_t overlay = board->overlay[pixel];
	uint8_t red = board->red[pixel], green = board->green[pixel];
	uint8_t blue = board->blue[pixel];
	uint32_t k;

	switch (source) {
	case LINE_BLACK:		/* fb_render() leaves the line black */
		return;
	case LINE_RED:
		green = blue = red;
		break;
	case LINE_GREEN:
		red = blue = green;
		break;
	case LINE_BLUE:
		red = green = blue;
		break;
	case LINE_ALL:
		break;
	}
	colour[0] = lut[red];
	colour[1] = lut[LUT_GREEN + green];
	colour[2] = lut[LUT_BLUE + blue];
	if (!out->overlay_shown || overlay == 0)
		return;
	k = OVERLAY_COLOUR(overlay);
	if (k != 0) {
		colour[0] = lut[LUT_OVERLAY_RED + k];
		colour[1] = lut[LUT_OVERLAY_GREEN + k];
		colour[2] = lut[LUT_OVERLAY_BLUE + k];
	} else {
		bool white = (overlay & OVERLAY_WHITE) != 0;

		colour[0] = colour[1] = colour[2] = white ? 0xff : 0x00;
	}
}

uint64_t
io_picture_generation(const io_part_t *io)
{
	return (io->board == NULL ? 0 : io->generation);
}

cm2_status_t
io_picture_render(const io_part_t *io, cm2_picture_t *picture,
    cm2_error_t *error)
{
	if (io->board == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the machine has no framebuffer"));
	return (fb_render(io->board, picture, error));
}

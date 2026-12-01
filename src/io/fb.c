/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The framebuffer: what the board does at each register a WRITE-REG or
 * READ-REG it answers names, its scratch memory, LUT-GO, the scan-line
 * table's address and STATUS, and its transfer engine, which steps
 * through video memory for the superword accesses of the block commands
 * and for the serial port, VMEM-PORT.
 *
 * A command is computed in two halves. The receive's half,
 * fb_register_command() or fb_block_command(), reads the board as it
 * stood before the step and writes only the part's pending command; the
 * commit's half, fb_apply(), writes the board from it. A step that stops
 * drops the pending command, so the board changes only by a step that
 * completes.
 *
 * The register numbers, the names, the STATUS bits and the layouts of
 * XFERCNTL and SYSCNTL are the library's [constants.lisp; research
 * survey 58, findings 6, 8, 11].
 *
 * Video memory is block-major: block b of 8 x 4 pixels holds pixels 32b
 * to 32b + 31, row y of the block at 8y to 8y + 7. The transfer engine
 * counts its address in quarter blocks, one 8-pixel row each; a
 * superword access reaches the block address / 4, all eight planes of
 * its 32 pixels, and a serial access the half block address / 2, one
 * plane of 16 pixels. Every index into video memory is formed from the
 * 18-bit address, so it stays below FB_PIXELS.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/cdefs.h>
#include <cm2/inference.h>

#include "array/part.h"
#include "core/internal.h"
#include "io/io_impl.h"

/* Register numbers below it may have a row; every number above stops. */
#define FB_REGISTERS		128u

/*
 * The raster at the 7 MHz clock, the only one the configuration accepts
 * (inference fb-status): a frame is a sixtieth of the clock's periods,
 * 7,000,000 / 60, and its sync pulse 3 lines of the 1,061 a frame holds,
 * 3 x 116,666 / 1,061, both rounded down.
 */
#define FB_RASTER_FRAME		116666u
#define FB_RASTER_SYNC		329u

/*
 * STATUS: bits 0 to 5 read their idle, error-free values (NVM not busy,
 * which is active low, no MADDR error, no instruction error, LUT-GO not
 * pending, transfer not pending, no thermal warning), bit 6 is vertical
 * sync and bits 15:11 read 0 (inference fb-status).
 */
#define FB_STATUS_IDLE		0x003Fu
#define FB_STATUS_SYNC		0x0040u

/*
 * The library's scratch words all lie below it; a word at or above it
 * rests on the scratch memory's size (inference fb-scratch-size).
 */
#define FB_SCRATCH_USED		0x2800u

/*
 * Video memory's quarter blocks, the transfer address's range, 18 bits:
 * 65,536 blocks of four rows.
 */
#define FB_QUARTERS		262144u

/*
 * XFERCNTL, register 0x01: bit 12 diagnoses the stage register; bit 11
 * chooses the superword path, clear for the serial path; bit 10 is the
 * direction, set for a write; bit 9 starts the serial path at a block's
 * second half block; bits 7:6 name the buffer; bits 5:3 a serial access's
 * plane, or a group's last plane; bits 2:0 the plane count, 7 for eight
 * [constants.lisp; research survey 58, finding 8].
 */
#define FB_XFER_DIAG_STAGE	0x1000u
#define FB_XFER_SUPERWORD	0x0800u
#define FB_XFER_WRITE		0x0400u
#define FB_XFER_HALF		0x0200u
#define FB_XFER_BUFFER(x)	(((x) >> 6) & 3u)
#define FB_XFER_PLANE(x)	(((x) >> 3) & 7u)
#define FB_XFER_PLANES(x)	((x) & 7u)
#define FB_XFER_EIGHT_PLANES	7u

/* SYSCNTL bit 0, wide transfer mode [constants.lisp]. */
#define FB_SYS_WIDE		0x0001u

/* The overlay buffer's planes, 0 to 3 [TS90 p. 115]. */
#define FB_OVERLAY_MASK		0x0fu

/* The registers a write stores, each a field of fb_regs_t. */
typedef enum fb_store {
	FB_STORE_SYSCNTL,
	FB_STORE_XFERCNTL,
	FB_STORE_OFFSET,
	FB_STORE_WIDTH,
	FB_STORE_START,
	FB_STORE_AUTOINC,
	FB_STORE_READBACK
} fb_store_t;

/* What a WRITE-REG does at a register. */
typedef enum fb_write {
	FB_WRITE_STOP,		/* outside the board's model */
	FB_WRITE_STORE,		/* the value replaces a register */
	FB_WRITE_START,		/* LOAD-START-POINTER */
	FB_WRITE_GO,		/* SET-XFER-GO */
	FB_WRITE_LUT_GO,
	FB_WRITE_IGNORE,	/* the sync generator's registers */
	FB_WRITE_VMEM,		/* the serial port */
	FB_WRITE_SCRATCH	/* the scratch port */
} fb_write_t;

/* What a READ-REG loads the readback register with at a register. */
typedef enum fb_read {
	FB_READ_STOP,		/* outside the board's model */
	FB_READ_STATUS,
	FB_READ_READBACK,
	FB_READ_VMEM,
	FB_READ_SCRATCH
} fb_read_t;

/* What the board does at one register, in the library's terms. */
typedef struct fb_register {
	const char	*name;		/* the library's name; NULL for none */
	fb_write_t	 write;
	fb_read_t	 read;
	fb_store_t	 store;		/* FB_WRITE_STORE only */
} fb_register_t;

/*
 * Indexed by register number. A number the initializer does not name is
 * all zero: no name, and a write and a read that stop.
 */
static const fb_register_t fb_registers[FB_REGISTERS] = {
	[0x00] = { "SYSCNTL", FB_WRITE_STORE, FB_READ_STOP,
	    FB_STORE_SYSCNTL },
	[0x01] = { "XFERCNTL", FB_WRITE_STORE, FB_READ_STOP,
	    FB_STORE_XFERCNTL },
	[0x02] = { "OFFSET", FB_WRITE_STORE, FB_READ_STOP, FB_STORE_OFFSET },
	[0x04] = { "WIDTH", FB_WRITE_STORE, FB_READ_STOP, FB_STORE_WIDTH },
	[0x05] = { "START-ADDRESS", FB_WRITE_STORE, FB_READ_STOP,
	    FB_STORE_START },
	[0x06] = { "LOAD-START-POINTER", FB_WRITE_START, FB_READ_STOP, 0 },
	[0x0a] = { "SET-XFER-GO", FB_WRITE_GO, FB_READ_STOP, 0 },
	[0x0b] = { "LUT-GO", FB_WRITE_LUT_GO, FB_READ_STOP, 0 },
	[0x0e] = { "CRTC-DATA", FB_WRITE_IGNORE, FB_READ_STOP, 0 },
	[0x0f] = { "STATUS", FB_WRITE_STOP, FB_READ_STATUS, 0 },
	[0x1e] = { "CRTC-ADDR", FB_WRITE_IGNORE, FB_READ_STOP, 0 },
	[0x20] = { "AUTOINC", FB_WRITE_STORE, FB_READ_STOP,
	    FB_STORE_AUTOINC },
	[0x30] = { "INSTR-READBACK", FB_WRITE_STORE, FB_READ_READBACK,
	    FB_STORE_READBACK },
	[0x57] = { "VMEM-PORT", FB_WRITE_VMEM, FB_READ_VMEM, 0 },
	[0x60] = { "SCRATCH-PORT", FB_WRITE_SCRATCH, FB_READ_SCRATCH, 0 },
};

static const fb_register_t	*fb_register(uint32_t reg);
static bool	write_register(fb_pending_t *pending, const fb_board_t *board,
		    array_step_t *step, const fb_register_t *entry,
		    uint16_t value);
static bool	read_register(fb_pending_t *pending, const fb_board_t *board,
		    array_step_t *step, const fb_register_t *entry);
static void	store_register(fb_regs_t *regs, fb_store_t store,
		    uint16_t value);
static uint16_t	fb_status(uint64_t clock);
static void	fb_go(fb_regs_t *regs);
static void	fb_step(fb_regs_t *regs, uint32_t step);
static bool	superword_allowed(const fb_regs_t *regs, bool write);
static bool	serial_allowed(const fb_regs_t *regs, bool write);
static void	superword_write(fb_pending_t *pending, const io_part_t *io,
		    array_step_t *step, uint8_t bank);
static void	superword_read(fb_pending_t *pending, const fb_board_t *board,
		    array_step_t *step);
static void	serial_access(fb_pending_t *pending, const fb_board_t *board,
		    array_step_t *step, bool write, uint16_t value);
static void	record_access(array_step_t *step, const fb_regs_t *regs);
static size_t	buffer_offset(fb_buffer_t buffer);
static const uint8_t *buffer_pixels(const fb_board_t *board,
		    fb_buffer_t buffer);
static uint8_t	*writable_pixels(fb_board_t *board, fb_buffer_t buffer);

/*
 * The register a command reaches is the one the MADDR lines name, read
 * where the board acts; a read drives the readback register before the
 * step on the bus (io_drive()) and loads it with the register's value
 * here (inferences io-register-bus, fb-readback-copy).
 */
bool
fb_register_command(io_part_t *io, array_step_t *step,
    const io_cycle_t *cycle)
{
	const fb_register_t *entry = fb_register(array_step_maddr(step));
	fb_pending_t *pending = &io->pending;
	bool modeled;

	array_record(step, CM2_INFERENCE_IO_REGISTER_BUS, CM2_ARRAY_NO_CHIP);
	array_record(step, CM2_INFERENCE_FB_POWER_UP, CM2_ARRAY_NO_CHIP);
	bzero(pending, sizeof(*pending));
	pending->regs = io->board->regs;
	pending->write = cycle->command == IO_COMMAND_WRITE_REG;
	if (pending->write) {
		modeled = write_register(pending, io->board, step, entry,
		    cycle->value);
	} else {
		array_record(step, CM2_INFERENCE_FB_READBACK_COPY,
		    CM2_ARRAY_NO_CHIP);
		modeled = read_register(pending, io->board, step, entry);
	}
	pending->valid = modeled;
	return (modeled);
}

static bool
write_register(fb_pending_t *pending, const fb_board_t *board,
    array_step_t *step, const fb_register_t *entry, uint16_t value)
{
	uint16_t autoinc = pending->regs.autoinc;

	switch (entry->write) {
	case FB_WRITE_STOP:
		return (false);
	case FB_WRITE_GO:
		fb_go(&pending->regs);
		return (true);
	case FB_WRITE_VMEM:
		if (!serial_allowed(&pending->regs, true))
			return (false);
		serial_access(pending, board, step, true, value);
		return (true);
	case FB_WRITE_STORE:
		store_register(&pending->regs, entry->store, value);
		return (true);
	case FB_WRITE_START:
		pending->effect = FB_EFFECT_START;
		pending->word = value;
		return (true);
	case FB_WRITE_LUT_GO:
		/*
		 * The copy reads FB_LUT_BYTES words from AUTOINC on, modulo
		 * the memory's size; one of them is at FB_SCRATCH_USED or
		 * above unless all fit below it without wrapping.
		 */
		array_record(step, CM2_INFERENCE_FB_LUT_GO, CM2_ARRAY_NO_CHIP);
		if ((uint32_t)autoinc + FB_LUT_BYTES - 1 >= FB_SCRATCH_USED)
			array_record(step, CM2_INFERENCE_FB_SCRATCH_SIZE,
			    CM2_ARRAY_NO_CHIP);
		pending->effect = FB_EFFECT_LUT_GO;
		pending->index = autoinc;
		return (true);
	case FB_WRITE_IGNORE:
		return (true);
	case FB_WRITE_SCRATCH:
		if (autoinc >= FB_SCRATCH_USED)
			array_record(step, CM2_INFERENCE_FB_SCRATCH_SIZE,
			    CM2_ARRAY_NO_CHIP);
		pending->effect = FB_EFFECT_SCRATCH;
		pending->index = autoinc;
		pending->word = value;
		pending->regs.autoinc = (uint16_t)(autoinc + 1u);
		return (true);
	}
	return (false);
}

static bool
read_register(fb_pending_t *pending, const fb_board_t *board,
    array_step_t *step, const fb_register_t *entry)
{
	uint16_t autoinc = pending->regs.autoinc;

	switch (entry->read) {
	case FB_READ_STOP:
		return (false);
	case FB_READ_VMEM:
		if (!serial_allowed(&pending->regs, false))
			return (false);
		serial_access(pending, board, step, false, 0);
		return (true);
	case FB_READ_STATUS:
		array_record(step, CM2_INFERENCE_FB_STATUS, CM2_ARRAY_NO_CHIP);
		pending->regs.readback =
		    fb_status(array_step_section_clock(step));
		return (true);
	case FB_READ_READBACK:
		return (true);
	case FB_READ_SCRATCH:
		if (autoinc >= FB_SCRATCH_USED)
			array_record(step, CM2_INFERENCE_FB_SCRATCH_SIZE,
			    CM2_ARRAY_NO_CHIP);
		_Static_assert(FB_SCRATCH_WORDS == 65536u,
		    "a 16-bit AUTOINC indexes scratch memory");
		pending->regs.readback = board->scratch[autoinc];
		pending->regs.autoinc = (uint16_t)(autoinc + 1u);
		return (true);
	}
	return (false);
}

static void
store_register(fb_regs_t *regs, fb_store_t store, uint16_t value)
{
	switch (store) {
	case FB_STORE_SYSCNTL:
		regs->syscntl = value;
		break;
	case FB_STORE_XFERCNTL:
		regs->xfercntl = value;
		break;
	case FB_STORE_OFFSET:
		regs->offset = value;
		break;
	case FB_STORE_WIDTH:
		regs->width = value;
		break;
	case FB_STORE_START:
		regs->start = value;
		break;
	case FB_STORE_AUTOINC:
		regs->autoinc = value;
		break;
	case FB_STORE_READBACK:
		regs->readback = value;
		break;
	}
}

/*
 * STATUS in the bundle after clock bundles have clocked the board's
 * section: in sync for the first FB_RASTER_SYNC bundles of every frame.
 */
static uint16_t
fb_status(uint64_t clock)
{
	if (clock % FB_RASTER_FRAME < FB_RASTER_SYNC)
		return (FB_STATUS_IDLE | FB_STATUS_SYNC);
	return (FB_STATUS_IDLE);
}

/*
 * A block command the board answers is a superword access: a
 * WRITE-BLOCK writes one block of the buffer XFERCNTL names from the
 * levels of the named bank's chips, and a READ-BLOCK fetches one into
 * the read pipe, whose previous superword the chips' lines take through
 * fb_driven_line(). Each steps the transfer address by a block.
 */
bool
fb_block_command(io_part_t *io, array_step_t *step, const io_cycle_t *cycle)
{
	fb_pending_t *pending = &io->pending;
	bool write = cycle->command == IO_COMMAND_WRITE_BLOCK;

	bzero(pending, sizeof(*pending));
	pending->regs = io->board->regs;
	pending->write = write;
	array_record(step, CM2_INFERENCE_IO_BLOCK_LINES, CM2_ARRAY_NO_CHIP);
	array_record(step, CM2_INFERENCE_FB_POWER_UP, CM2_ARRAY_NO_CHIP);
	if (!superword_allowed(&pending->regs, write))
		return (false);
	array_record(step, CM2_INFERENCE_FB_PLANE_MAP, CM2_ARRAY_NO_CHIP);
	record_access(step, &pending->regs);
	if (write) {
		superword_write(pending, io, step, cycle->bank);
	} else {
		array_record(step, CM2_INFERENCE_FB_READ_PIPE,
		    CM2_ARRAY_NO_CHIP);
		superword_read(pending, io->board, step);
	}
	fb_step(&pending->regs, 4);
	pending->valid = true;
	return (true);
}

/*
 * The superword accesses the board's model covers: the superword path in
 * the command's direction, without the diagnostic stage, the eight-plane
 * group ending at plane 7, outside wide transfer mode. Machines of 4,096
 * processors or more send eight planes (research survey 67, finding 6),
 * and the live library never sets wide transfer mode (research survey
 * 67, finding 10).
 */
static bool
superword_allowed(const fb_regs_t *regs, bool write)
{
	uint16_t xfer = regs->xfercntl;

	return ((xfer & FB_XFER_SUPERWORD) != 0 &&
	    ((xfer & FB_XFER_WRITE) != 0) == write &&
	    (xfer & FB_XFER_DIAG_STAGE) == 0 &&
	    FB_XFER_PLANES(xfer) == FB_XFER_EIGHT_PLANES &&
	    FB_XFER_PLANE(xfer) == 7 &&
	    (regs->syscntl & FB_SYS_WIDE) == 0);
}

/*
 * The serial accesses the board's model covers: the serial path in the
 * command's direction, set for a WRITE-REG, without the diagnostic stage.
 */
static bool
serial_allowed(const fb_regs_t *regs, bool write)
{
	uint16_t xfer = regs->xfercntl;

	return ((xfer & FB_XFER_SUPERWORD) == 0 &&
	    ((xfer & FB_XFER_WRITE) != 0) == write &&
	    (xfer & FB_XFER_DIAG_STAGE) == 0);
}

/*
 * What every access rests on: the stepping rule, and the wrap when a
 * step since SET-XFER-GO carried the address past the end of video
 * memory (inferences fb-stepping, fb-address-wrap).
 */
static void
record_access(array_step_t *step, const fb_regs_t *regs)
{
	array_record(step, CM2_INFERENCE_FB_STEPPING, CM2_ARRAY_NO_CHIP);
	if (regs->past_end)
		array_record(step, CM2_INFERENCE_FB_ADDRESS_WRAP,
		    CM2_ARRAY_NO_CHIP);
}

/*
 * A WRITE-BLOCK: each chip of the named bank of the board's backplane
 * drives its pin with its global latch where Global-Enable is set, and
 * the pin reads 1 where it is clear, from the state before the step
 * (inference io-block-lines). In TMC's write loop the STORE before the
 * WRITE-BLOCK leaves each chip's data bit in its global latch (research
 * survey 58, finding 8). Line l = 32b + 8y + x, the chip's place in its
 * bank, feeds plane b of pixel (x, y) of the block (inference
 * fb-plane-map), so it sets bit l / 32 of the block's pixel l mod 32.
 * The overlay keeps planes 0 to 3 (inference fb-overlay-planes).
 */
static void
superword_write(fb_pending_t *pending, const io_part_t *io,
    array_step_t *step, uint8_t bank)
{
	cm2_array_item_t enable = { .kind = CM2_ARRAY_ITEM_CHIP,
	    .field = CM2_ARRAY_CHIP_GLOBAL_ENABLE };
	cm2_array_item_t latch = { .kind = CM2_ARRAY_ITEM_CHIP,
	    .field = CM2_ARRAY_CHIP_GLOBAL_LATCH };
	uint32_t first = io->first_chip + IO_BANK_CHIPS * bank;
	fb_buffer_t buffer =
	    (fb_buffer_t)FB_XFER_BUFFER(pending->regs.xfercntl);

	for (uint32_t line = 0; line < IO_BANK_CHIPS; line++) {
		bool enabled, latched;

		enable.chip = first + line;
		latch.chip = first + line;
		enabled = array_step_read(step, &enable) != 0;
		latched = array_step_read(step, &latch) != 0;
		if (!enabled || latched)
			pending->pixels[line % 32] |=
			    (uint8_t)(1u << (line / 32));
	}
	if (buffer == FB_BUFFER_OVERLAY) {
		array_record(step, CM2_INFERENCE_FB_OVERLAY_PLANES,
		    CM2_ARRAY_NO_CHIP);
		for (uint32_t i = 0; i < 32; i++)
			pending->pixels[i] &= FB_OVERLAY_MASK;
	}
	pending->effect = FB_EFFECT_SUPERWORD;
	pending->buffer = buffer;
	pending->pixel = 32 * (pending->regs.address / 4);
}

/*
 * A READ-BLOCK fetches the block at the transfer address into the read
 * pipe: byte 4b + y of the superword holds plane b of row y, pixel x at
 * bit x, so line l = 32b + 8y + x finds pixel (x, y)'s plane b at bit
 * l mod 8 of byte l / 8 (inferences fb-read-pipe, fb-plane-map). The
 * overlay's pixels hold four bits, so its planes 4 to 7 read 0
 * (inference fb-overlay-planes).
 */
static void
superword_read(fb_pending_t *pending, const fb_board_t *board,
    array_step_t *step)
{
	fb_buffer_t buffer =
	    (fb_buffer_t)FB_XFER_BUFFER(pending->regs.xfercntl);
	const uint8_t *block = buffer_pixels(board, buffer) +
	    32 * (pending->regs.address / 4);

	if (buffer == FB_BUFFER_OVERLAY)
		array_record(step, CM2_INFERENCE_FB_OVERLAY_PLANES,
		    CM2_ARRAY_NO_CHIP);
	for (uint32_t plane = 0; plane < 8; plane++) {
		for (uint32_t row = 0; row < 4; row++) {
			uint8_t byte = 0;

			for (uint32_t x = 0; x < 8; x++)
				byte |= (uint8_t)(((block[8 * row + x] >>
				    plane) & 1u) << x);
			pending->regs.fetched[4 * plane + row] = byte;
		}
	}
}

array_io_line_t
fb_driven_line(const fb_board_t *board, uint32_t line)
{
	uint8_t byte = board->regs.fetched[(line % IO_BANK_CHIPS) / 8];

	return (((byte >> (line % 8)) & 1u) != 0 ? ARRAY_IO_LINE_HIGH :
	    ARRAY_IO_LINE_LOW);
}

/*
 * A serial access at VMEM-PORT reaches the half block address / 2, whose
 * 16 pixels lie consecutive in block-major video memory from its first:
 * word bit i holds plane XFERCNTL names of pixel i of them, the half
 * block's first row in bits 7:0 and its second in bits 15:8, the
 * library's layout (research survey 58, finding 8). A write changes that
 * plane of the 16 pixels; a read loads the readback register with it.
 * The overlay has no planes 4 to 7: a write there changes nothing and a
 * read gives 0 (inference fb-overlay-planes).
 */
static void
serial_access(fb_pending_t *pending, const fb_board_t *board,
    array_step_t *step, bool write, uint16_t value)
{
	uint16_t xfer = pending->regs.xfercntl;
	fb_buffer_t buffer = (fb_buffer_t)FB_XFER_BUFFER(xfer);
	uint32_t plane = FB_XFER_PLANE(xfer);
	uint32_t half_block = pending->regs.address / 2;
	uint32_t first = 32 * (half_block / 2) + 16 * (half_block % 2);
	bool missing_plane = buffer == FB_BUFFER_OVERLAY && plane >= 4;

	record_access(step, &pending->regs);
	if (missing_plane)
		array_record(step, CM2_INFERENCE_FB_OVERLAY_PLANES,
		    CM2_ARRAY_NO_CHIP);
	if (write) {
		/* A write to a missing plane leaves the board as it was. */
		if (!missing_plane) {
			pending->effect = FB_EFFECT_SERIAL;
			pending->buffer = buffer;
			pending->plane = (uint8_t)plane;
			pending->pixel = first;
			pending->word = value;
		}
	} else {
		const uint8_t *pixels = buffer_pixels(board, buffer) + first;
		uint16_t word = 0;

		for (uint32_t i = 0; i < 16; i++)
			word |= (uint16_t)(((pixels[i] >> plane) & 1u) << i);
		pending->regs.readback = word;
	}
	fb_step(&pending->regs, 2);
}

/*
 * SET-XFER-GO: the transfer starts at START-ADDRESS's first row, or on
 * the serial path its second half block when XFERCNTL bit 9 is set, with
 * a full row of WIDTH accesses ahead, WIDTH 0 meaning 65,536, and an
 * empty read pipe (inferences fb-stepping, fb-read-pipe).
 */
static void
fb_go(fb_regs_t *regs)
{
	regs->address = ((uint32_t)regs->start << 2) |
	    ((regs->xfercntl & FB_XFER_HALF) != 0 ? 2u : 0u);
	regs->left = (uint16_t)(regs->width - 1u);
	regs->past_end = false;
	bzero(regs->fetched, sizeof(regs->fetched));
}

/*
 * After an access: every WIDTH-th access since SET-XFER-GO adds OFFSET,
 * every other access its own step, 4 for a superword and 2 for a serial
 * access; WIDTH and OFFSET are read as they stand when used (inference
 * fb-stepping). The address wraps modulo 2^18 quarter blocks, and the
 * wrap is remembered until the next SET-XFER-GO (inference
 * fb-address-wrap).
 */
static void
fb_step(fb_regs_t *regs, uint32_t step)
{
	uint32_t next;

	if (regs->left == 0) {
		next = regs->address + regs->offset;
		regs->left = (uint16_t)(regs->width - 1u);
	} else {
		next = regs->address + step;
		regs->left--;
	}
	if (next >= FB_QUARTERS)
		regs->past_end = true;
	regs->address = next & (FB_QUARTERS - 1u);
}

/* Where one of the board's buffers lies in the board. */
static size_t
buffer_offset(fb_buffer_t buffer)
{
	switch (buffer) {
	case FB_BUFFER_RED:
		return (offsetof(fb_board_t, red));
	case FB_BUFFER_GREEN:
		return (offsetof(fb_board_t, green));
	case FB_BUFFER_BLUE:
		return (offsetof(fb_board_t, blue));
	case FB_BUFFER_OVERLAY:
		return (offsetof(fb_board_t, overlay));
	}
	cm2_fatal("fb: buffer %d", (int)buffer);
}

/* The pixels of one of the board's buffers. */
static const uint8_t *
buffer_pixels(const fb_board_t *board, fb_buffer_t buffer)
{
	return ((const uint8_t *)board + buffer_offset(buffer));
}

/* The same, to write; only the commit writes a buffer. */
static uint8_t *
writable_pixels(fb_board_t *board, fb_buffer_t buffer)
{
	return ((uint8_t *)board + buffer_offset(buffer));
}

/*
 * The registers first, then the one effect, so an effect that reads
 * scratch memory or AUTOINC reads them as the command found them:
 * LUT-GO changes neither (inference fb-lut-go). The colour tables take
 * each word's low byte, entry e from word index + e modulo the memory's
 * size. A pixel effect's pixels lie below FB_PIXELS, as the receive
 * formed its first pixel from the 18-bit transfer address: a superword's
 * 32 at 32 (address / 4), a serial word's 16 at 16 (address / 2).
 */
void
fb_apply(fb_board_t *board, const fb_pending_t *pending)
{
	uint8_t *pixels;

	_Static_assert(FB_SCRATCH_WORDS == 65536u,
	    "a 16-bit index reaches only scratch memory");
	_Static_assert(8u * FB_QUARTERS == FB_PIXELS,
	    "an 18-bit transfer address reaches only video memory");
	board->regs = pending->regs;
	switch (pending->effect) {
	case FB_EFFECT_NONE:
		break;
	case FB_EFFECT_SUPERWORD:
		pixels = writable_pixels(board, pending->buffer);
		bcopy(pending->pixels, pixels + pending->pixel,
		    sizeof(pending->pixels));
		break;
	case FB_EFFECT_SERIAL:
		pixels = writable_pixels(board, pending->buffer) +
		    pending->pixel;
		for (uint32_t i = 0; i < 16; i++) {
			uint8_t bit = (uint8_t)(1u << pending->plane);

			if (((pending->word >> i) & 1u) != 0)
				pixels[i] |= bit;
			else
				pixels[i] &= (uint8_t)~bit;
		}
		break;
	case FB_EFFECT_SCRATCH:
		board->scratch[pending->index] = pending->word;
		break;
	case FB_EFFECT_LUT_GO:
		for (uint32_t e = 0; e < FB_LUT_BYTES; e++)
			board->lut[e] = (uint8_t)(board->scratch[
			    (pending->index + e) % FB_SCRATCH_WORDS] & 0xffu);
		break;
	case FB_EFFECT_START:
		board->display_start = pending->word;
		break;
	}
}

const char *
fb_register_name(uint32_t reg)
{
	return (fb_register(reg)->name);
}

/* The register MADDR names; every number above the table stops. */
static const fb_register_t *
fb_register(uint32_t reg)
{
	static const fb_register_t none;

	return (reg < FB_REGISTERS ? &fb_registers[reg] : &none);
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The I/O part's private types, shared by the files of src/io/.
 */

#ifndef CM2_IO_IO_IMPL_H
#define CM2_IO_IO_IMPL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/budget.h>
#include <cm2/config.h>

#include "array/array_types.h"
#include "array/part.h"
#include "io/io.h"
#include "io/io_state_types_gen.h"

/* An I/O command, as the part's decode reads IO-CNTL. */
typedef enum io_command {
	IO_COMMAND_NONE,	/* IO-CNTL 0: the part does not act */
	IO_COMMAND_READ_REG,	/* 1 */
	IO_COMMAND_WRITE_REG,	/* 2 */
	IO_COMMAND_READ_BLOCK,	/* 3 (bank A) and 5 (bank B) */
	IO_COMMAND_WRITE_BLOCK	/* 4 (bank A) and 6 (bank B) */
} io_command_t;

/* The I/O part's slot in a decoded cycle, packed in decoded[0]. */
typedef struct io_cycle {
	io_command_t	command;
	uint8_t		bank;		/* block commands: 0 for A, 1 for B */
	uint16_t	select;		/* io_select: the select's bits 9:0 */
	uint16_t	value;		/* WRITE-REG: INSTR */
} io_cycle_t;

/*
 * The select bit that names backplane b: bit b + 1. Bits 1:0 hold the I/O
 * board number, 0 naming no board (inference io-select-decode).
 */
#define IO_SELECT_BACKPLANE(b)	(1u << ((b) + 1))
#define IO_SELECT_BOARD(s)	((s) & 3u)

/*
 * A backplane holds 512 chips, 8,192 processors, in two banks of 256
 * chips: bank A first, on processor boards 0 to 7, then bank B
 * [manual 16.6; research survey 67, findings 1 and 2].
 */
#define IO_BACKPLANE_CHIPS	512
#define IO_BANK_CHIPS		256

/* What a board command changes beyond the registers. */
typedef enum fb_effect {
	FB_EFFECT_NONE,
	FB_EFFECT_SUPERWORD,	/* 32 pixels of one buffer */
	FB_EFFECT_SERIAL,	/* one plane of 16 pixels */
	FB_EFFECT_SCRATCH,	/* one scratch word */
	FB_EFFECT_LUT_GO,	/* the colour tables, from scratch memory */
	FB_EFFECT_START		/* the scan-line table's address */
} fb_effect_t;

/* The buffers XFERCNTL bits 7:6 name, in its order. */
typedef enum fb_buffer {
	FB_BUFFER_RED,
	FB_BUFFER_GREEN,
	FB_BUFFER_BLUE,
	FB_BUFFER_OVERLAY
} fb_buffer_t;

/*
 * The board's next state after the one command a step gives it,
 * computed by the receive from the state before the step and applied by
 * the commit. valid is false between steps. A scratch index is 16 bits,
 * so it lies in scratch memory by its type; a pixel effect's first pixel
 * is formed from the 18-bit transfer address, so its pixels lie below
 * FB_PIXELS.
 */
typedef struct fb_pending {
	bool		valid;
	bool		write;		/* WRITE-REG or WRITE-BLOCK */
	fb_regs_t	regs;		/* the registers after the command */
	fb_effect_t	effect;
	fb_buffer_t	buffer;		/* the pixel effects */
	uint8_t		plane;		/* FB_EFFECT_SERIAL: 0 to 7 */
	uint32_t	pixel;		/* the pixel effects' first pixel */
	uint16_t	index;		/* scratch word, or LUT-GO's first */
	uint16_t	word;		/* the serial, scratch or start value */
	uint8_t		pixels[32];	/* FB_EFFECT_SUPERWORD */
} fb_pending_t;

/* The I/O part's self, which the machine creates and owns. */
struct io_part {
	cm2_io_config_t	 config;	/* the decode's configuration */
	uint32_t	 section;	/* the board's section */
	uint32_t	 half;		/* 0: its own backplane; 1: buffered */
	uint32_t	 section_chips;
	uint32_t	 first_chip;	/* the first chip of its backplane */
	io_state_t	 state;		/* schema state: the board's position */
	fb_board_t	*board;		/* schema state; NULL without a board */
	fb_pending_t	 pending;
	/*
	 * The write commands the commit has applied and the restores, for
	 * the picture's observers; not state: no snapshot saves it and no
	 * comparison reads it. A read changes nothing the renderer reads,
	 * so the command's direction alone decides.
	 */
	uint64_t	 generation;
	cm2_budget_t	*budget;	/* charged at creation */
	size_t		 charged;	/* bytes to release at free */
};

/* The command a decoded I/O slot holds. */
io_cycle_t	io_cycle_unpack(const array_part_cycle_t *slot);

/*
 * Whether the board answers a command in section: the board is in this
 * section, the section's select names its backplane, and bits 1:0 hold
 * its number. False on a machine without a board.
 */
bool		io_board_answers(const io_part_t *io, uint32_t section,
		    uint16_t select);

/*
 * The board's part of a register command it answers in step: the
 * command cycle names, at the register MADDR names, computed from the
 * state before the step into io->pending, with the records it rests
 * on. False when the register table has no model of the command at that
 * register; io->pending is then left invalid, and the caller stops.
 */
bool		fb_register_command(io_part_t *io, array_step_t *step,
		    const io_cycle_t *cycle);

/*
 * The board's part of a block command it answers in step, a superword
 * access, computed as fb_register_command() computes a register
 * command's; false, with io->pending left invalid, when XFERCNTL or
 * SYSCNTL asks for a transfer outside the board's model.
 */
bool		fb_block_command(io_part_t *io, array_step_t *step,
		    const io_cycle_t *cycle);

/*
 * The line a READ-BLOCK the board answers drives on line l of the named
 * bank, 0 to 255: bit l mod 8 of byte l / 8 of the superword the
 * previous READ-BLOCK fetched, from the board before the step
 * (inference fb-read-pipe).
 */
array_io_line_t	fb_driven_line(const fb_board_t *board, uint32_t line);

/* Apply a valid pending command to the board: registers, then effect. */
void		fb_apply(fb_board_t *board, const fb_pending_t *pending);

/* The library's name of register reg, or NULL for one it does not name. */
const char	*fb_register_name(uint32_t reg);

/*
 * The part's snapshot hooks (io_state.c), as part.h describes them. The
 * saved form is io_state's form followed, with a board, by fb_board's.
 */
bool		io_part_differs(const void *self, const void *other,
		    cm2_schema_difference_t *difference);
void		io_part_encode(const void *self,
		    const cm2_schema_writer_t *out);
cm2_status_t	io_part_restore(void *self, const uint64_t *clocks,
		    const uint8_t *bytes, size_t length, cm2_error_t *error);
void		io_part_layout(const cm2_schema_writer_t *out);
size_t		io_part_max_bytes(const void *self);

#endif /* CM2_IO_IO_IMPL_H */

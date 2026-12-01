/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The I/O system as a part of the array: the commands the microword's
 * IO-CNTL field issues to the I/O boards, and the one board a
 * configuration may name, a framebuffer. Every machine the machine layer
 * builds has the part, with or without a board; a machine without one
 * still executes every command, and a register read there reads an
 * undriven instruction bus, 0xFFFF.
 *
 * The part's object is its self, and its configuration is the
 * cm2_io_config_t inside it (cm2_array_params_t.part_self and
 * part_config). Whoever creates it installs it in the parameters before
 * cm2_array_create() with io_part_install(), keeps it while the array
 * lives and frees it after.
 */

#ifndef CM2_IO_IO_H
#define CM2_IO_IO_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>

typedef struct io_part io_part_t;	/* private to src/io/ */

/* What the machine gives the I/O part at creation. */
typedef struct io_part_params {
	cm2_io_config_t	 io;		/* checked by the configuration */
	uint32_t	 sections;	/* 1, 2 or 4 */
	uint32_t	 section_chips;	/* chips per section */
	cm2_budget_t	*budget;	/* charged for the part's memory */
} io_part_params_t;

/*
 * Make the I/O part at power-up: every register, scratch word and
 * pixel 0, every line released. With a board, the sections must be
 * whole backplanes and the board's backplane one the machine has, else
 * CM2_ERR_INVALID. Charges the part's bytes, and with a board its
 * storage, to the host-memory level first: CM2_ERR_BUDGET when the
 * budget refuses, CM2_ERR_NOMEM when an allocation fails, and nothing is
 * left held.
 */
cm2_status_t	io_part_create(const io_part_params_t *params,
		    io_part_t **out, cm2_error_t *error);

/*
 * Free the part and release its charge; NULL is allowed. The budget
 * io_part_create() charged must still exist.
 */
void		io_part_free(io_part_t *io);

/* The part's hooks, for cm2_array_params_t.part_ops. */
extern const cm2_array_part_ops_t	io_part_ops;

/* Make the part the modeled I/O system of the array params describe. */
void		io_part_install(io_part_t *io, cm2_array_params_t *params);

/*
 * Whether params hold a part as io_part_install() leaves it: the I/O
 * system modeled with the part's hooks. Then part_config is the part's
 * cm2_io_config_t.
 */
bool		io_part_installed(const cm2_array_params_t *params);

/*
 * Whether the part is as io_part_create() leaves it: no command pending
 * and, with a board, every register, scratch word, pixel and display
 * field 0. Reads the whole board, about 8 MiB.
 */
bool		io_part_at_power_up(const io_part_t *io);

#endif /* CM2_IO_IO_H */

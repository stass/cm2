/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The matrix boards' bounded model (design-array.md 7.2): the processor
 * boards' register block as far as the 1991 cold boot uses it, the
 * status register and the bus-parity clear. The model keeps no state;
 * every board of a machine reports the same status word, which follows
 * from the machine's memory size.
 */

#ifndef CM2_ARRAY_BOARD_H
#define CM2_ARRAY_BOARD_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>

/*
 * The registers of a board's block the bounded model covers, by their
 * number in chip-select bits 4:0 (manual 5.8): the status register, which
 * a READ reads, and the bus-parity clear, which a LOADI writes.
 */
#define ARRAY_BOARD_REG_STATUS		0
#define ARRAY_BOARD_REG_PARITY_CLEAR	2
#define ARRAY_BOARD_REG_MASK		0x1fU

/*
 * What a machine's boards report: their status register's value. The
 * structure is the part's configuration and its self at once; whoever
 * installs it keeps it in place while the array lives.
 */
typedef struct array_board {
	uint16_t	status;		/* register 0, on every board */
} array_board_t;

/*
 * Make the matrix board a modeled part of the array params describe,
 * with board as its configuration and self, its status word taken from
 * params->memory_bits, which must already hold the machine's size.
 */
void	array_board_install(cm2_array_params_t *params, array_board_t *board);

/* Whether params hold the matrix board array_board_install() makes. */
bool	array_board_installed(const cm2_array_params_t *params);

#endif /* CM2_ARRAY_BOARD_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The RUG register map: the 32 registers a RUG cycle's 5-bit REG field
 * names, which owns each, and how the chip-owned ones pack their fields,
 * from bit 0 in the order of the 1991 definitions, which match BETA's map
 * register by register and field by field [BETA pp. 14-18; ARC61 tape 2,
 * cm-optional defs/beta/f6101/chip-specification.sbin4; research survey
 * 19, finding 8]. Bit i of a register moves to or from processor i's A or
 * C latch in a RUG cycle [BETA p. 9].
 *
 * Which fields a RUG write sets follows the 1991 write mask, which covers
 * status, error and spy fields [ARC61 tape 2, cm-optional
 * defs/beta/f6101/interpret-rug.lisp]; for the status register that
 * includes the input and global latches (inference rug-spy-writable) and
 * pin-test-p, whose 1 the chips refuse as the modeled stop pin-test.
 * Registers without fields here (request, cube-out, cube-in, spread, the
 * illegal register and the sink) are handled by the engines' register
 * read and write functions: request is the flag-6 plane, and cube-out
 * reads the router's wire output (design-router.md 5.2). The router
 * registers belong to the router part (src/net/router.c).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "array/array_tables.h"
#include "array/part.h"
#include "core/internal.h"

static const rug_field_t flip0_fields[] = {
	{ "flip0", 0, 16, CM2_ARRAY_CHIP_FLIP0, true },
};

static const rug_field_t flip1_fields[] = {
	{ "flip1", 0, 16, CM2_ARRAY_CHIP_FLIP1, true },
};

/* The error code holds one bit per code, bit 10 + n for code n. */
static const rug_field_t error_fields[] = {
	{ "signal-all-errors", 0, 1, CM2_ARRAY_CHIP_SIGNAL_ALL_ERRORS, true },
	{ "error-enable", 1, 1, CM2_ARRAY_CHIP_ERROR_ENABLE, true },
	{ "global-enable", 2, 1, CM2_ARRAY_CHIP_GLOBAL_ENABLE, true },
	{ "led-enable", 3, 1, CM2_ARRAY_CHIP_LED_ENABLE, true },
	{ "syndrome", 4, 6, CM2_ARRAY_CHIP_SYNDROME, true },
	{ "error-code", 10, 6, CM2_ARRAY_CHIP_ERROR_CODE, true },
};

/*
 * Bits 9-15 are unused and read as 0 (inference rug-unused-bits). The cs
 * field reads the chip's selection in the reading cycle (inference
 * status-cs-sense), so its element, the CS latch, is the chip's but the
 * value read is not; the reference engine supplies it.
 */
static const rug_field_t status_fields[] = {
	{ "parity-p", 0, 1, CM2_ARRAY_CHIP_PARITY_P, true },
	{ "pin-test-p", 1, 1, CM2_ARRAY_CHIP_PIN_TEST_P, true },
	{ "input-latch", 2, 1, CM2_ARRAY_CHIP_IO_LATCH, true },
	{ "global-latch", 3, 1, CM2_ARRAY_CHIP_GLOBAL_LATCH, true },
	{ "cs", 4, 1, CM2_ARRAY_CHIP_CS_LATCH, false },
	{ "serial-number", 5, 4, CM2_ARRAY_CHIP_SERIAL_NUMBER, false },
};

/* Bits 14-15 are unused and read as 0 (inference rug-unused-bits). */
static const rug_field_t cube_control_fields[] = {
	{ "which-dims-receive", 0, 5, CM2_ARRAY_CHIP_WDR, true },
	{ "which-dims-send", 5, 5, CM2_ARRAY_CHIP_WDS, true },
	{ "cube-sel-xor", 10, 4, CM2_ARRAY_CHIP_CUBE_SEL_XOR, true },
};

/*
 * Each entry names its register, and compiles only when its owner agrees
 * with ARRAY_ROUTER_REGISTERS, the router's registers (part.h): the
 * array's size is negative otherwise.
 */
#define OWNED_BY_ROUTER(reg, router)					\
	(0 * sizeof(char[((ARRAY_ROUTER_REGISTERS >> (reg) & 1) != 0) ==	\
	    (router) ? 1 : -1]))
#define ROUTER(reg, name)						\
	[(reg)] = { (name), RUG_OWNER_ROUTER + OWNED_BY_ROUTER(reg, true),	\
	    NULL, 0 }
#define CHIPS(reg, name, fields)					\
	[(reg)] = { (name), RUG_OWNER_CHIPS + OWNED_BY_ROUTER(reg, false), \
	    (fields), CM2_NITEMS(fields) }
#define CHIPS_SPECIAL(reg, name)					\
	[(reg)] = { (name), RUG_OWNER_CHIPS + OWNED_BY_ROUTER(reg, false), \
	    NULL, 0 }

/*
 * Registers 3-14, the heart's state for each cube dimension, and 15-16,
 * the cell address, have no names of their own here; programs name them
 * by number.
 */
const rug_register_t rug_registers[RUG_REG_COUNT] = {
	ROUTER(0, "empty-p"),
	CHIPS_SPECIAL(RUG_REG_REQUEST, "request"),
	ROUTER(2, "match-box"),
	ROUTER(3, NULL), ROUTER(4, NULL), ROUTER(5, NULL), ROUTER(6, NULL),
	ROUTER(7, NULL), ROUTER(8, NULL), ROUTER(9, NULL), ROUTER(10, NULL),
	ROUTER(11, NULL), ROUTER(12, NULL), ROUTER(13, NULL), ROUTER(14, NULL),
	ROUTER(15, NULL), ROUTER(16, NULL),
	CHIPS(RUG_REG_FLIP0, "flip0", flip0_fields),
	CHIPS(RUG_REG_FLIP1, "flip1", flip1_fields),
	CHIPS(RUG_REG_ERROR, "error", error_fields),
	ROUTER(20, "message-p"),
	CHIPS(RUG_REG_STATUS, "status", status_fields),
	CHIPS(RUG_REG_CUBE_CONTROL, "cube-control", cube_control_fields),
	ROUTER(23, "router-mode"),
	ROUTER(24, "bad-wire-bits"),
	ROUTER(25, "parity-errors"),
	CHIPS_SPECIAL(RUG_REG_CUBE_OUT, "cube-out"),
	CHIPS_SPECIAL(RUG_REG_CUBE_IN, "cube-in"),
	ROUTER(28, "heart"),
	CHIPS_SPECIAL(RUG_REG_SPREAD, "spread"),
	CHIPS_SPECIAL(RUG_REG_ILLEGAL, "illegal-30"),
	CHIPS_SPECIAL(RUG_REG_SINK, "sink"),
};

_Static_assert(CM2_NITEMS(rug_registers) == 32,
    "the RUG map covers the whole 5-bit REG field");

bool
array_rug_is_router(uint32_t reg)
{
	if (reg >= RUG_REG_COUNT)
		cm2_fatal("RUG register %u out of range", reg);
	return ((ARRAY_ROUTER_REGISTERS >> reg & 1) != 0);
}

bool
array_router_action(const cm2_cycle_fields_t *fields)
{
	if (fields->cm_op == ARRAY_OP_ROUTE)
		return (true);
	return (fields->cm_op == ARRAY_OP_RUG &&
	    instr_get(fields->instr, INSTR_RUG_RW) == 0 &&
	    instr_get(fields->instr, INSTR_RUG_NEWS) == 0 &&
	    array_rug_is_router(instr_get(fields->instr, INSTR_RUG_REG)));
}

bool
rug_register_find(const char *name, size_t length, uint8_t *reg)
{
	for (unsigned int i = 0; i < RUG_REG_COUNT; i++) {
		const char *candidate = rug_registers[i].name;

		if (candidate == NULL || strlen(candidate) != length ||
		    memcmp(candidate, name, length) != 0)
			continue;
		*reg = (uint8_t)i;
		return (true);
	}
	return (false);
}

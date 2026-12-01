/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The INSTR layout of each CM opcode: the only place a bit position of an
 * INSTR field is written down. Every row is BETA's cycle table [BETA
 * p. 7], whose field names and positions the 1991 definitions repeat
 * [ARC61 tape 2, cm-optional defs/beta/f6101/beta-chip-instructions.sbin4,
 * beta-chip-rug-instructions.sbin4; research survey 16, finding 49]. For
 * each opcode the fields, the must-be-zero bits and the don't-care bits
 * partition INSTR<15:0>; test_array_tables.c checks it.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "array/array_tables.h"
#include "core/internal.h"

const instr_field_t instr_fields[INSTR_FIELD_COUNT] = {
	[INSTR_LOADA_FLAGR] = { "flagr", ARRAY_OP_LOADA, 0, 3 },
	[INSTR_LOADA_BSEL] = { "bsel", ARRAY_OP_LOADA, 3, 1 },
	[INSTR_LOADA_ALUC] = { "aluc", ARRAY_OP_LOADA, 4, 8 },
	[INSTR_LOADA_PMODE] = { "pmode", ARRAY_OP_LOADA, 15, 1 },
	[INSTR_LOADB_COND] = { "cond", ARRAY_OP_LOADB, 0, 3 },
	[INSTR_LOADB_INV] = { "inv", ARRAY_OP_LOADB, 3, 1 },
	[INSTR_LOADB_ALUS] = { "alus", ARRAY_OP_LOADB, 4, 8 },
	[INSTR_LOADB_PMODE] = { "pmode", ARRAY_OP_LOADB, 15, 1 },
	[INSTR_STORE_FLAGW] = { "flagw", ARRAY_OP_STORE, 0, 3 },
	[INSTR_STORE_EDGE] = { "edge", ARRAY_OP_STORE, 7, 1 },
	[INSTR_STORE_CUBE] = { "cube", ARRAY_OP_STORE, 8, 4 },
	[INSTR_STORE_PMODE] = { "pmode", ARRAY_OP_STORE, 15, 1 },
	[INSTR_LOADI_DATA] = { "data", ARRAY_OP_LOADI, 0, 16 },
	[INSTR_ROUTE_CYCLE] = { "cycle", ARRAY_OP_ROUTE, 0, 6 },
	[INSTR_ROUTE_CHECK] = { "check", ARRAY_OP_ROUTE, 6, 2 },
	[INSTR_ROUTE_XOR] = { "xor", ARRAY_OP_ROUTE, 8, 4 },
	[INSTR_ROUTE_SNARF] = { "snarf", ARRAY_OP_ROUTE, 12, 3 },
	[INSTR_ROUTE_ODD] = { "odd", ARRAY_OP_ROUTE, 15, 1 },
	[INSTR_RUG_RW] = { "rw", ARRAY_OP_RUG, 0, 1 },
	[INSTR_RUG_AC] = { "ac", ARRAY_OP_RUG, 1, 1 },
	[INSTR_RUG_NEWS] = { "news", ARRAY_OP_RUG, 2, 1 },
	[INSTR_RUG_REG] = { "reg", ARRAY_OP_RUG, 4, 5 },
	[INSTR_RUG_PMODE] = { "pmode", ARRAY_OP_RUG, 15, 1 },
};

const size_t instr_field_count = INSTR_FIELD_COUNT;

/* BETA p. 7 marks these bits "must be 0". */
const uint16_t instr_mbz_mask[ARRAY_OP_COUNT] = {
	[ARRAY_OP_NOP] = 0x0000,
	[ARRAY_OP_LOADA] = 0x7000,	/* 14:12 */
	[ARRAY_OP_LOADB] = 0x7000,	/* 14:12 */
	[ARRAY_OP_STORE] = 0x7078,	/* 6:3, 14:12 */
	[ARRAY_OP_READ] = 0x0000,
	[ARRAY_OP_LOADI] = 0x0000,
	[ARRAY_OP_ROUTE] = 0x0000,
	[ARRAY_OP_RUG] = 0x7e08,	/* 3, 14:9 */
};

/*
 * NOP's bits are don't-care, and in a READ the selected chip drives the
 * instruction pins, so no chip reads them [BETA pp. 7-8].
 */
const uint16_t instr_dont_care_mask[ARRAY_OP_COUNT] = {
	[ARRAY_OP_NOP] = 0xffff,
	[ARRAY_OP_READ] = 0xffff,
};

static void	check_field(instr_field_id_t id);

uint16_t
instr_field_mask(instr_field_id_t id)
{
	const instr_field_t *field;

	check_field(id);
	field = &instr_fields[id];
	return ((uint16_t)(((1U << field->width) - 1) << field->low_bit));
}

uint16_t
instr_get(uint16_t instr, instr_field_id_t id)
{
	const instr_field_t *field;

	check_field(id);
	field = &instr_fields[id];
	return ((uint16_t)((instr >> field->low_bit) &
	    ((1U << field->width) - 1)));
}

/* value must fit the field; callers check it against the width first. */
uint16_t
instr_put(uint16_t instr, instr_field_id_t id, uint16_t value)
{
	const instr_field_t *field;
	uint16_t mask;

	check_field(id);
	field = &instr_fields[id];
	if ((uint32_t)value >> field->width != 0)
		cm2_fatal("INSTR field %s: value %u is wider than %u bits",
		    field->name, value, field->width);
	mask = instr_field_mask(id);
	return ((uint16_t)((instr & ~mask) | (value << field->low_bit)));
}

bool
instr_field_find(array_op_t op, const char *name, size_t length,
    instr_field_id_t *id)
{
	for (int i = 0; i < INSTR_FIELD_COUNT; i++) {
		const instr_field_t *field = &instr_fields[i];

		if (field->op != op || strlen(field->name) != length ||
		    memcmp(field->name, name, length) != 0)
			continue;
		*id = (instr_field_id_t)i;
		return (true);
	}
	return (false);
}

/*
 * The INSTR bits a chip reads in op: those of the opcode's fields and its
 * must-be-zero bits, which the decode reads to record
 * instr-unused-bits-ignored. NOP's and READ's rows list neither. Each
 * opcode's fields, must-be-zero bits and don't-care bits partition bits
 * 15:0 (test_instr_partition holds the tables to it), so the bits read
 * are the complement of the don't-care bits, found in constant time on
 * every decode.
 */
uint16_t
instr_read_bits(array_op_t op)
{
	if ((int)op < 0 || op >= ARRAY_OP_COUNT)
		cm2_fatal("opcode %d out of range", (int)op);
	return ((uint16_t)~instr_dont_care_mask[op]);
}

/* Field identifiers come from cm2 code, never from input. */
static void
check_field(instr_field_id_t id)
{
	if ((int)id < 0 || id >= INSTR_FIELD_COUNT)
		cm2_fatal("INSTR field %d out of range", (int)id);
}

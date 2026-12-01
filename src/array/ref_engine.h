/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The reference engine's state, for ref_engine.c and for the test that
 * holds the engine's budget charge to what ref_create() allocates.
 * Nothing else includes this.
 */

#ifndef CM2_ARRAY_REF_ENGINE_H
#define CM2_ARRAY_REF_ENGINE_H

#include <stdint.h>

#include <cm2/array.h>

#include "platform/platform.h"

typedef struct ref_chip {
	uint16_t	plane[CM2_ARRAY_PLANE_COUNT];
	uint16_t	field[CM2_ARRAY_CHIP_ENGINE_FIELD_COUNT];
} ref_chip_t;

typedef struct ref_engine {
	const cm2_array_params_t *params;
	uint32_t	 chips;
	uint32_t	 rows;
	ref_chip_t	*current;
	ref_chip_t	*next;
	/* Per chip and written item: the elements this step has loaded. */
	uint16_t	*coverage;
	/* Per chip: the syndrome of this step's memory check, or 0. */
	uint8_t		*syndrome;
	cm2_vm_region_t	 data_region;
	cm2_vm_region_t	 check_region;
	uint16_t	*data;		/* data[row * chips + chip] */
	uint8_t		*check;		/* stored check bits XOR E(0) */
	uint32_t	 parity_chips;	/* chips whose Parity-p is set */
	/* Bit r: the write funnel has stored a deviating word at row r. */
	uint64_t	*deviation_rows;
	bool		 any_deviation_row;	/* a bit of it is set */
} ref_engine_t;

#endif /* CM2_ARRAY_REF_ENGINE_H */

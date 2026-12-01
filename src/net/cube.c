/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The cube-wire part (design-router.md 6.1, 7.3): the twelve wires each
 * chip has, wire d joining the chip whose physical address is a to the
 * chip whose address is a XOR 2^d. The chips drive their cube pins into
 * the array's drive slot under their own SENDR and WDS (cube_chip.c);
 * once per latching bundle, after every drive, this part resolves every
 * chip's pins from the slot, and the latching chips load from the result
 * under their own LATCHR and WDR.
 *
 * The part keeps no state. It builds its far-chip table once from the
 * machine's size and first chip, and its resolution reads only the drive
 * slot, the bundle's clocked mask and partition groups and that table,
 * once over every chip, so the order in which sections drove cannot
 * change the result (invariant R5). A wire joins its two chips only when
 * both chips' sections are clocked and in one partition group, so each
 * group is a machine of its own (invariant R6).
 */

#include <stdint.h>
#include <stdlib.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/error.h>

#include "array/part.h"
#include "core/internal.h"
#include "net/net.h"

/* The cube dimensions: twelve wires per chip. */
#define CUBE_DIMENSIONS	12

struct cube {
	uint32_t	 chips;
	uint32_t	 sections;
	uint32_t	 chips_per_section;
	/* far[d * chips + i]: chip i's far chip on wire d, or NO_CHIP. */
	uint32_t	*far;
	cm2_budget_t	*budget;
	uint64_t	 charge;
};

static bool	cube_idle(const void *self);
static void	cube_resolve(const void *self, const array_step_t *step,
		    const array_part_drive_t *chips, array_cube_pins_t *out);

/*
 * Reach: any records, since a wire joins chips of different sections
 * whose records may differ. The part has no decode, since it reads no
 * field (the chips decode CUBE-CNTL, design-array 6.9), and no drive,
 * receive, commit or discard: it changes nothing but what the chips
 * latch.
 */
const cm2_array_part_ops_t cube_part_ops = {
	.reach = CM2_ARRAY_REACH_ANY_RECORDS,
	.idle = cube_idle,
	.resolve = cube_resolve,
};

cm2_status_t
cube_create(const cm2_array_params_t *params, cube_t **cubep,
    cm2_error_t *error)
{
	uint32_t chips = params->processors / 16;
	size_t table = (size_t)chips * CUBE_DIMENSIONS * sizeof(uint32_t);
	uint64_t charge = sizeof(cube_t) + table;
	cube_t *cube;
	cm2_status_t status;

	*cubep = NULL;
	status = cm2_budget_charge(params->budget, CM2_RESOURCE_HOST_MEMORY,
	    charge, error);
	if (status != CM2_OK)
		return (status);
	cube = calloc(1, sizeof(*cube));
	if (cube != NULL)
		cube->far = malloc(table);
	if (cube == NULL || cube->far == NULL) {
		free(cube);
		cm2_budget_release(params->budget, CM2_RESOURCE_HOST_MEMORY,
		    charge);
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the cube wires of %u chips", chips));
	}
	cube->chips = chips;
	cube->sections = params->sections;
	cube->chips_per_section = chips / params->sections;
	cube->budget = params->budget;
	cube->charge = charge;

	/*
	 * The array holds the chips first_chip to first_chip + chips - 1 of
	 * the physical 4,096 (design-array.md 6.9); a far chip outside them
	 * has no wire in this machine.
	 */
	for (uint32_t d = 0; d < CUBE_DIMENSIONS; d++) {
		for (uint32_t i = 0; i < chips; i++) {
			uint32_t address = (params->first_chip + i) ^ (1U << d);

			cube->far[d * chips + i] =
			    address >= params->first_chip &&
			    address - params->first_chip < chips ?
			    address - params->first_chip : CM2_ARRAY_NO_CHIP;
		}
	}
	*cubep = cube;
	return (CM2_OK);
}

void
cube_destroy(cube_t *cube)
{
	if (cube == NULL)
		return;
	cm2_budget_release(cube->budget, CM2_RESOURCE_HOST_MEMORY,
	    cube->charge);
	free(cube->far);
	free(cube);
}

static bool
cube_idle(const void *self CM2_UNUSED)
{
	return (true);
}

/*
 * Every chip's pins at once (design-router.md 6.1). A pin carries its own
 * chip's drive and, where the wire joins the far chip, the far chip's
 * drive of the same dimension. A wire's value is its one driver's, 0 with
 * none (inference cube-pin-undriven, which the latching chip records);
 * with two drivers it is a conflict, on which a latching chip stops. A
 * wire whose far chip exists but is not joined is cut (inference
 * cube-group-cut). The chips drive nothing in a section the bundle does
 * not clock, so an unclocked chip's own drive is 0.
 */
static void
cube_resolve(const void *self, const array_step_t *step,
    const array_part_drive_t *chips, array_cube_pins_t *out)
{
	const cube_t *cube = self;
	uint32_t group[CM2_ARRAY_MAX_SECTIONS];

	for (uint32_t s = 0; s < cube->sections; s++)
		group[s] = array_step_section_group(step, s);

	for (uint32_t i = 0; i < cube->chips; i++) {
		uint32_t own_group = group[i / cube->chips_per_section];
		uint16_t own_driven = chips->driven[i] & 0x0fff;
		uint16_t far_driven = 0, far_value = 0, cut = 0;

		for (uint32_t d = 0; d < CUBE_DIMENSIONS; d++) {
			uint32_t f = cube->far[d * cube->chips + i];
			uint16_t wire = (uint16_t)(1U << d);

			if (f == CM2_ARRAY_NO_CHIP)
				continue;
			if (own_group == CM2_ARRAY_MAX_SECTIONS ||
			    group[f / cube->chips_per_section] != own_group) {
				cut |= wire;
				continue;
			}
			far_driven |= chips->driven[f] & wire;
			far_value |= chips->value[f] & chips->driven[f] & wire;
		}
		out[i].driven = own_driven | far_driven;
		out[i].conflict = own_driven & far_driven;
		out[i].value = (uint16_t)((chips->value[i] & own_driven) |
		    far_value);
		out[i].cut = cut;
	}
}

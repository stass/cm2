/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The chips' side of the cube wires (design-array.md 6.9,
 * design-router.md 6.2): which chips send and latch under a CUBE-CNTL
 * code, what a sending chip drives by its Which-Dims-Send and what a
 * latching chip loads by its Which-Dims-Receive. Both engines call these
 * functions chip by chip, so the transfer has one definition; the
 * cube-wire part (src/net/cube.c) joins the pins in between.
 *
 * A transfer uses the values its own cycle loads (inference
 * cube-transfer-post-load): the engine passes R, cube-select, the I/O
 * latch and the edge latch as the cycle leaves them, and the functions
 * record the inference when a latch the transfer uses is among the items
 * the section's actions load.
 */

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/inference.h>

#include "array/array_impl.h"
#include "array/array_tables.h"

static uint8_t	cube_group(const array_step_t *step, uint32_t chip);
static bool	cube_send_loads_r(uint64_t writes);
static bool	chip_in_groups(array_step_t *step, uint32_t chip,
		    uint8_t groups);
static bool	one_group(uint8_t groups);
static void	record_post_load(array_step_t *step, uint64_t writes,
		    uint64_t used);

#define ITEM(name)	ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_##name)

/*
 * The pins a Which-Dims value names: n for 0-11, all twelve for 18
 * (19, CUBE_ROUTER_WIRES, is defined in array_tables.h).
 */
#define CUBE_SELECT_LIMIT	12
#define CUBE_ALL_PINS		18
#define CUBE_ECC5_LATCH		28
#define CUBE_IO_LATCH		29
#define CUBE_EDGE_LATCH		30
#define CUBE_NOTHING		31
#define CUBE_PINS_MASK		0x0fffU

/*
 * A chip's cube group: the group CUBE-CNTL calls even when its physical
 * address has an even number of 1s, and the group it calls odd otherwise
 * (inference cube-chip-parity, design-array.md 6.9), which
 * array_cube_record_cycle() records for every cycle that consults it.
 */
static uint8_t
cube_group(const array_step_t *step, uint32_t chip)
{
	uint32_t address = step->array->params.first_chip + chip;

	return (__builtin_parity(address) == 0 ? ARRAY_CUBE_GROUP_EVEN :
	    ARRAY_CUBE_GROUP_ODD);
}

/*
 * The one definition of what a cycle loads into the latches a cube
 * transfer reads, which the chips' receive, drive and latch all use
 * (inference cube-transfer-post-load). A sending chip drives as its
 * cycle leaves R and cube-select: an action that loads R (LOADB,
 * RUG-NEWS, by the decode tables' writes) loads it with the checked
 * memory word of the resolved lanes in the chip's mode, and the one that
 * loads cube-select, STORE's, loads array_store_cube_select().
 */
array_cube_latches_t
array_cube_send_latches(array_step_t *step, uint32_t chip, uint64_t writes,
    const array_cube_send_before_t *before)
{
	const array_cycle_t *cycle = step->cycle;
	array_cube_latches_t latches = {
		.r = before->r, .cube_select = before->cube_select,
	};

	if (cube_send_loads_r(writes)) {
		uint32_t lanes = array_step_lanes(step, chip);

		latches.r = ecc_check_read((uint16_t)lanes,
		    (uint8_t)(lanes >> 16), before->parity_mode).data;
	}
	if (cycle->op == ARRAY_OP_STORE && (writes & ITEM(CUBE_SELECT)) != 0)
		latches.cube_select = array_store_cube_select(cycle,
		    before->cube_sel_xor);
	return (latches);
}

/*
 * Whether the items a section's actions write (writes) include R, so
 * that a sending chip drives R as the cycle loads it, from the resolved
 * lanes: the one test array_cube_send_latches() acts on and
 * array_cube_send_reads_lanes() predicts at decode.
 */
static bool
cube_send_loads_r(uint64_t writes)
{
	return ((writes & ITEM(R)) != 0);
}

/*
 * Whether a sending chip's drive in section s may read the resolved
 * memory lanes: the section's chips send (cycle->cube_sends, empty for a
 * send-only code no latch hears) and its actions load R, which a sending
 * chip drives as its cycle loads it (array_cube_send_latches()). The
 * decode cannot see a chip's WDS, so the answer covers every WDS, though
 * only a send under WDS 0 to 11 or 18 uses R. The one-pass step fills
 * the lanes before the cube pins where this holds; a send that read the
 * lanes where it does not would find them unresolved and fail the array.
 */
bool
array_cube_send_reads_lanes(const array_cycle_t *cycle, uint32_t s)
{
	uint64_t reads, writes;

	if (cycle->cube_sends == 0)
		return (false);
	array_section_actions(cycle, s, &reads, &writes);
	return (cube_send_loads_r(writes));
}

/* STORE loads cube-select with CUBE XOR cube-sel-xor [BETA p. 16]. */
uint8_t
array_store_cube_select(const array_cycle_t *cycle, uint16_t cube_sel_xor)
{
	return ((uint8_t)((cycle->u.store.cube ^ cube_sel_xor) & 0xf));
}

/*
 * The section's edge latch as a cycle leaves it: a STORE loads it from
 * its EDGE field, and every other cycle keeps it [BETA p. 8].
 */
bool
array_cycle_edge(const array_cycle_t *cycle, bool before)
{
	return (cycle->op == ARRAY_OP_STORE ? cycle->u.store.edge : before);
}

/*
 * Whether a chip sends in the step: its group is among the code's
 * senders, which are none for a send-only code no section of its
 * partition group hears (array_cycle_t.cube_sends).
 */
bool
array_cube_chip_sends(array_step_t *step, uint32_t chip)
{
	return (chip_in_groups(step, chip, step->cycle->cube_sends));
}

/* Whether a chip latches in the step: its group is among the code's. */
bool
array_cube_chip_latches(array_step_t *step, uint32_t chip)
{
	return (chip_in_groups(step, chip, step->cycle->cube_latches));
}

/*
 * Under codes 0 and 7 every chip acts alike, so only codes that name one
 * group need a chip's group (design-array.md 6.9).
 */
static bool
chip_in_groups(array_step_t *step, uint32_t chip, uint8_t groups)
{
	if (groups == 0)
		return (false);
	if (groups == ARRAY_CUBE_GROUPS)
		return (true);
	return ((cube_group(step, chip) & groups) != 0);
}

/*
 * What a sending chip drives on its cube pins by its WDS [BETA p. 23;
 * design-array.md 6.9]: pin n with R of processor cube-select for 0-11,
 * pins 0-11 with R of processors 0-11 for 18, the router's wire output
 * for 19, nothing for 31; any other value is the stop
 * reserved-cube-select. The section's cube entry declares every raise and
 * the router's value.
 */
void
array_cube_send(array_step_t *step, uint32_t chip, uint8_t wds,
    const array_cube_latches_t *latches, uint64_t writes, uint16_t *value,
    uint16_t *driven)
{
	const array_action_t *entry = step->cycle->actions[ARRAY_TABLE_CUBE];

	*value = 0;
	*driven = 0;
	if (wds < CUBE_SELECT_LIMIT) {
		*driven = (uint16_t)(1U << wds);
		*value = (uint16_t)((latches->r >> (latches->cube_select &
		    0xf) & 1U) << wds);
		record_post_load(step, writes, ITEM(R) | ITEM(CUBE_SELECT));
	} else if (wds == CUBE_ALL_PINS) {
		*driven = CUBE_PINS_MASK;
		*value = (uint16_t)(latches->r & CUBE_PINS_MASK);
		record_post_load(step, writes, ITEM(R));
	} else if (wds == CUBE_ROUTER_WIRES) {
		*driven = CUBE_PINS_MASK;
		*value = (uint16_t)(array_step_part_value(step, entry,
		    CM2_ARRAY_PART_ROUTER, ARRAY_VALUE_WIRE_OUT, chip, 0) &
		    CUBE_PINS_MASK);
	} else if (wds != CUBE_NOTHING) {
		array_raise(step, entry, ARRAY_STOP_RESERVED_CUBE_SELECT, chip);
	}
}

/*
 * What a latching chip loads into cube-in by its WDR [BETA p. 24;
 * design-array.md 6.9]: the extent of processors it loads, with their
 * bits in *value. Cube-in of processor cube-select takes pin n for 0-11,
 * the I/O latch for 29 and the edge latch for 30; processors 0-11 take
 * pins 0-11 and 12-15 take 0 for 18; 31 loads nothing; 28 is the stop
 * ecc5-latch and any other value the stop reserved-cube-select.
 *
 * A pin the chip loads carries its wire as the cube-wire part resolved
 * it: the chip stops on a wire both ends drive (cube-wire-conflict), and
 * records cube-pin-undriven for a wire nothing drives and cube-group-cut
 * for a wire cut at a group's boundary (design-router.md 6.1).
 */
uint16_t
array_cube_latch(array_step_t *step, uint32_t chip, uint8_t wdr,
    const array_cube_latches_t *latches, uint64_t writes, uint16_t *value)
{
	const array_action_t *entry = step->cycle->actions[ARRAY_TABLE_CUBE];
	uint16_t selected = (uint16_t)(1U << (latches->cube_select & 0xf));
	uint16_t used = 0, extent = 0;
	array_cube_pins_t pins;

	*value = 0;
	if (wdr < CUBE_SELECT_LIMIT)
		used = (uint16_t)(1U << wdr);
	else if (wdr == CUBE_ALL_PINS)
		used = CUBE_PINS_MASK;

	if (used != 0) {
		pins = array_step_cube_pins(step, chip);
		if ((pins.conflict & used) != 0)
			array_raise(step, entry, ARRAY_STOP_CUBE_WIRE_CONFLICT,
			    chip);
		if ((used & ~pins.driven) != 0)
			array_record(step, CM2_INFERENCE_CUBE_PIN_UNDRIVEN,
			    chip);
		if ((pins.cut & used) != 0)
			array_record(step, CM2_INFERENCE_CUBE_GROUP_CUT, chip);
		if (wdr == CUBE_ALL_PINS) {
			extent = 0xffff;
			*value = (uint16_t)(pins.value & CUBE_PINS_MASK);
		} else {
			extent = selected;
			*value = (uint16_t)((pins.value >> wdr & 1U) <<
			    (latches->cube_select & 0xf));
			record_post_load(step, writes, ITEM(CUBE_SELECT));
		}
		return (extent);
	}

	switch (wdr) {
	case CUBE_ECC5_LATCH:
		array_raise(step, entry, ARRAY_STOP_ECC5_LATCH, chip);
		break;
	case CUBE_IO_LATCH:
		extent = selected;
		*value = latches->io_latch ? selected : 0;
		if (latches->io_from_pin)
			array_record(step, CM2_INFERENCE_IO_PIN_RELEASED, chip);
		record_post_load(step, writes, ITEM(CUBE_SELECT) |
		    ITEM(IO_LATCH));
		break;
	case CUBE_EDGE_LATCH:
		extent = selected;
		*value = latches->edge ? selected : 0;
		record_post_load(step, writes, ITEM(CUBE_SELECT) | ITEM(EDGE));
		break;
	case CUBE_NOTHING:
		break;
	default:
		array_raise(step, entry, ARRAY_STOP_RESERVED_CUBE_SELECT, chip);
		break;
	}
	return (extent);
}

/*
 * The inferences the cube decoder records for the cycle alone, naming no
 * chip, since the code and the addresses decide them: a nonzero
 * CUBE-CNTL code reaches the chips' SENDR and LATCHR pins as its signals'
 * names say (inference cube-cntl-pins), a send-only code included,
 * heard or not; and a cycle in which only one cube group sends or
 * latches consults every chip's group (inference cube-chip-parity).
 */
void
array_cube_record_cycle(array_step_t *step)
{
	const array_cycle_t *cycle = step->cycle;

	if (cycle->cube_cntl != 0)
		array_record(step, CM2_INFERENCE_CUBE_CNTL_PINS,
		    CM2_ARRAY_NO_CHIP);
	if (one_group(cycle->cube_sends) || one_group(cycle->cube_latches))
		array_record(step, CM2_INFERENCE_CUBE_CHIP_PARITY,
		    CM2_ARRAY_NO_CHIP);
}

/* Whether a set of cube groups names exactly one. */
static bool
one_group(uint8_t groups)
{
	return (groups == ARRAY_CUBE_GROUP_EVEN ||
	    groups == ARRAY_CUBE_GROUP_ODD);
}

/*
 * A transfer that uses a latch its own cycle loads rests on
 * cube-transfer-post-load (design-router.md 6.2).
 */
static void
record_post_load(array_step_t *step, uint64_t writes, uint64_t used)
{
	if ((writes & used) != 0)
		array_record(step, CM2_INFERENCE_CUBE_TRANSFER_POST_LOAD,
		    CM2_ARRAY_NO_CHIP);
}

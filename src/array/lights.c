/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The front-panel lights, built into the array side.
 *
 * The CM-2 has one light per processor chip. A light latches its chip's
 * LED-CS pin when its section's sequencer strobes it, with the LATCH-LED
 * code of ENC-FLD-A, and holds that value until the next strobe [DEF5
 * pp. 8, 12; SEQSCH sheets 36, 41; PARIS60 p. 307; manual 11.4]. Each
 * sequencer's strobe latches its own section's lights (the reading
 * light-strobe-section, manual 11.4; a latch per chip is an inference).
 * The model keeps, per light, the latch and the number of cycles it held
 * "lit" before its section's last strobe; per section, the cycle of that
 * strobe. The cycles lit up to any later cycle t follow in closed form:
 * the stored total, plus t minus the last strobe's cycle if the latch is
 * lit. So the state changes only at a strobe, a quiescent array stays
 * quiescent between strobes, and every read is exact.
 *
 * The lights are observation-only state: no sense output, register, cost
 * or stop reads them, so no result of a run depends on them. That holds
 * by construction: this file's state is reached only through the
 * functions below, whose callers are the step driver (the receive and
 * the commit), the item reads and restores, and cm2_array_read_lights();
 * the lights' action declares no bus, no stop and no error; and the
 * step's item read and cm2_array_read() refuse the lights' items. Nothing
 * here raises, records or drives anything.
 *
 * Layout. The lights of one 1,024-processor block, 64 chips, share one
 * 64-bit latch word, bit i for the block's chip i, and one copy of the
 * section's last strobe cycle. Every block of a section holds the same
 * cycle, because a strobe acts on every range of its section in one step
 * and a stop discards the whole step; keeping it per block means each
 * block is written only by the range that holds it.
 *
 * Staging. The receive writes a step's results to the next_ copies and
 * the commit copies them back for the ranges that received, so a step
 * that stops or fails after the receive leaves the lights as they were:
 * every receive rewrites the staged values it later commits, and a
 * discarded step's staged values are never read.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>

#include "array/array_impl.h"
#include "core/internal.h"

/* The largest lit-cycle total and last-strobe cycle: below 2^63. */
#define LIGHTS_VALUE_MAX	(CM2_ARRAY_CYCLE_LIMIT - 1)

/*
 * The lights of one block: bit i of latch for the block's chip i, lit
 * when set; latched_at, the cycle of the section's last strobe. Bits
 * beyond the machine's last chip are 0.
 */
typedef struct array_light_block {
	uint64_t	latch;
	uint64_t	latched_at;	/* below 2^63 */
} array_light_block_t;

/*
 * lit_before[c] counts the cycles before chip c's section's last strobe
 * in which its latch held "lit". The next_ arrays hold a step's results
 * until the commit.
 */
struct array_lights {
	array_light_block_t	*block;			/* blocks entries */
	uint64_t		*lit_before;		/* chips entries */
	array_light_block_t	*next_block;
	uint64_t		*next_lit_before;
	uint32_t		 blocks;
	uint32_t		 chips;
};

static uint64_t	capped_sum(uint64_t a, uint64_t b);
static uint64_t	lit_cycles(const array_lights_t *lights, uint32_t chip,
		    uint64_t cycle);

uint64_t
array_lights_host_bytes(uint32_t chips)
{
	uint64_t blocks = array_block_count(chips);

	return (sizeof(array_lights_t) +
	    2 * blocks * sizeof(array_light_block_t) +
	    2 * (uint64_t)chips * sizeof(uint64_t));
}

/*
 * Power-up: every latch dark, every total and strobe cycle 0 (the reading
 * light-power-up, manual 11.4, an unknown).
 */
cm2_status_t
array_lights_create(uint32_t chips, array_lights_t **lightsp,
    cm2_error_t *error)
{
	array_lights_t *lights;

	*lightsp = NULL;
	lights = calloc(1, sizeof(*lights));
	if (lights == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the front-panel lights"));
	lights->chips = chips;
	lights->blocks = array_block_count(chips);
	lights->block = calloc(lights->blocks, sizeof(array_light_block_t));
	lights->next_block = calloc(lights->blocks,
	    sizeof(array_light_block_t));
	lights->lit_before = calloc(chips, sizeof(uint64_t));
	lights->next_lit_before = calloc(chips, sizeof(uint64_t));
	if (lights->block == NULL || lights->next_block == NULL ||
	    lights->lit_before == NULL || lights->next_lit_before == NULL) {
		array_lights_destroy(lights);
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the front-panel lights"));
	}
	*lightsp = lights;
	return (CM2_OK);
}

void
array_lights_destroy(array_lights_t *lights)
{
	if (lights == NULL)
		return;
	free(lights->block);
	free(lights->next_block);
	free(lights->lit_before);
	free(lights->next_lit_before);
	free(lights);
}

/*
 * The lit word of a block in a strobing cycle: bit i set when the
 * block's chip i lights its light. The one function that implements the
 * readings of what a light latches, each named by the manual's label
 * (manual 11.4):
 *
 * - light-capture, an inference: a strobe latches the value its own
 *   STORE latches into the Global-latch, not the latch's value from
 *   before it. The blinker places LATCH-LED in the STORE whose carries
 *   are the bit to show (manual 11.4). Under the alternative the STORE
 *   line would read in->led_enable & in->global_latch.
 * - light-lit, conflicting in its condition term, established otherwise:
 *   in a STORE, LED-CS carries the Global-latch's output, gated by
 *   Led-Enable [BETA pp. 8, 16, 29], so a light is lit where Led-Enable
 *   is set and no processor of its chip has condition and carry both 1,
 *   every processor holding 0 [PARIS60 p. 307]; Global-Enable gates the
 *   global pin, not LED-CS (an inference from BETA pp. 16, 28-29). In a
 *   ROUTE the pin carries the OR of the chip's message-present latches
 *   [BETA pp. 9, 29], gated by Led-Enable; which level lights the light
 *   is unknown, and no shipped microcode strobes in a ROUTE (manual
 *   11.4).
 * - light-undriven, unknown: with the pin undriven, in any other cycle,
 *   the latch takes "dark"; Led-Enable clear gives dark by the gate
 *   above.
 */
uint64_t
array_lights_lit_word(array_op_t op, const array_light_inputs_t *in,
    uint64_t chip_mask)
{
	uint64_t lit = 0;

	switch (op) {
	case ARRAY_OP_STORE:
		lit = in->led_enable & ~in->term;
		break;
	case ARRAY_OP_ROUTE:
		lit = in->led_enable & in->term;
		break;
	case ARRAY_OP_NOP:
	case ARRAY_OP_LOADA:
	case ARRAY_OP_LOADB:
	case ARRAY_OP_READ:
	case ARRAY_OP_LOADI:
	case ARRAY_OP_RUG:
	case ARRAY_OP_COUNT:
		break;
	}
	return (lit & chip_mask);
}

/*
 * The strobe of the step's range, bundle k: each block folds the cycles
 * since its section's previous strobe into the totals of the lights that
 * held "lit" through them, then loads every latch from the block's lit
 * word and records k. Cycles up to k - 1 count under the old latch, k
 * onward under the new one. Only the lit lights' totals change, so the
 * fold visits the set bits of the old latch and nothing else; the commit
 * copies back exactly those.
 */
void
array_lights_receive(cm2_array_t *array, array_step_t *step)
{
	array_lights_t *lights = array->lights;
	const array_range_t range = step->range;
	uint64_t k = array_step_bundle_cycle(step);
	array_op_t op = array_step_cycle(step)->op;

	for (uint32_t b = range.first_block; b < range.end_block; b++) {
		const array_light_block_t *current = &lights->block[b];
		const array_light_inputs_t *inputs;
		uint64_t elapsed, held;

		inputs = array_step_light_inputs(step, b);
		if (inputs == NULL)
			return;
		/* A restore may leave the last strobe after k; nothing elapsed. */
		elapsed = k > current->latched_at ?
		    k - current->latched_at : 0;
		for (held = current->latch; held != 0; held &= held - 1) {
			uint32_t chip = b * ARRAY_BLOCK_CHIPS +
			    (uint32_t)__builtin_ctzll(held);

			lights->next_lit_before[chip] = capped_sum(
			    lights->lit_before[chip], elapsed);
		}
		lights->next_block[b].latch = array_lights_lit_word(op, inputs,
		    array_block_chip_mask(lights->chips, b));
		lights->next_block[b].latched_at = k;
	}
}

/*
 * The commit of a range the receive served: the totals of the lights
 * that were lit before the strobe, which the receive folded, then each
 * block's latch and strobe cycle.
 */
void
array_lights_commit(cm2_array_t *array, array_range_t range)
{
	array_lights_t *lights = array->lights;

	for (uint32_t b = range.first_block; b < range.end_block; b++) {
		uint64_t held;

		for (held = lights->block[b].latch; held != 0;
		    held &= held - 1) {
			uint32_t chip = b * ARRAY_BLOCK_CHIPS +
			    (uint32_t)__builtin_ctzll(held);

			lights->lit_before[chip] =
			    lights->next_lit_before[chip];
		}
		lights->block[b] = lights->next_block[b];
	}
}

/*
 * One lights element, as stored: a chip's latch or total, or a section's
 * last strobe cycle, which its first block holds for every block of it.
 * The caller checked the item's indices.
 */
uint64_t
array_lights_read_item(const cm2_array_t *array, const cm2_array_item_t *item)
{
	const array_lights_t *lights = array->lights;
	uint32_t block;

	if (item->kind == CM2_ARRAY_ITEM_SECTION &&
	    item->field == CM2_ARRAY_SECTION_LIGHT_LATCHED_AT) {
		block = array_section_range(array, item->section).first_block;
		return (lights->block[block].latched_at);
	}
	if (item->kind == CM2_ARRAY_ITEM_CHIP &&
	    item->field == CM2_ARRAY_CHIP_LIGHT_LATCH) {
		block = item->chip / ARRAY_BLOCK_CHIPS;
		return (lights->block[block].latch >>
		    (item->chip % ARRAY_BLOCK_CHIPS) & 1);
	}
	if (item->kind == CM2_ARRAY_ITEM_CHIP &&
	    item->field == CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE)
		return (lights->lit_before[item->chip]);
	cm2_fatal("%s field %u is not a light's",
	    cm2_array_item_kind_name(item->kind), item->field);
}

/*
 * Restore one lights element. Each restores alone and no restore checks
 * one against another, because the reads are defined on every
 * combination: a total near 2^63 is capped and a last strobe after the
 * cycle count counts nothing. The caller checked the indices and that
 * the value fits the field's width, which bounds a total and a strobe
 * cycle below 2^63 and a latch to 0 or 1.
 */
void
array_lights_restore(cm2_array_t *array, const cm2_array_item_t *item,
    uint64_t value)
{
	array_lights_t *lights = array->lights;
	array_range_t range;
	uint64_t bit;

	if (item->kind == CM2_ARRAY_ITEM_SECTION &&
	    item->field == CM2_ARRAY_SECTION_LIGHT_LATCHED_AT) {
		range = array_section_range(array, item->section);
		for (uint32_t b = range.first_block; b < range.end_block; b++)
			lights->block[b].latched_at = value;
		return;
	}
	if (item->kind == CM2_ARRAY_ITEM_CHIP &&
	    item->field == CM2_ARRAY_CHIP_LIGHT_LATCH) {
		bit = UINT64_C(1) << (item->chip % ARRAY_BLOCK_CHIPS);
		if (value != 0)
			lights->block[item->chip / ARRAY_BLOCK_CHIPS].latch |=
			    bit;
		else
			lights->block[item->chip / ARRAY_BLOCK_CHIPS].latch &=
			    ~bit;
		return;
	}
	if (item->kind == CM2_ARRAY_ITEM_CHIP &&
	    item->field == CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE) {
		lights->lit_before[item->chip] = value;
		return;
	}
	cm2_fatal("%s field %u is not a light's",
	    cm2_array_item_kind_name(item->kind), item->field);
}

/*
 * Lights first to first + count - 1 at cycle, a view's cycle, which every
 * section's last strobe precedes in a state reached by execution. The
 * caller checked the range against the machine's chips.
 */
void
array_lights_read_run(const cm2_array_t *array, uint64_t cycle,
    uint32_t first, uint32_t count, cm2_light_reading_t *out)
{
	const array_lights_t *lights = array->lights;

	for (uint32_t i = 0; i < count; i++) {
		uint32_t chip = first + i;
		uint32_t block = chip / ARRAY_BLOCK_CHIPS;

		out[i].lit_cycles = lit_cycles(lights, chip, cycle);
		out[i].lit = (lights->block[block].latch >>
		    (chip % ARRAY_BLOCK_CHIPS) & 1) != 0;
	}
}

/*
 * A light's lit cycles at cycle t: its total before the last strobe,
 * plus, if its latch is lit, the cycles from that strobe to t, capped
 * below 2^63. Both terms are below 2^63, so their sum cannot wrap.
 */
static uint64_t
lit_cycles(const array_lights_t *lights, uint32_t chip, uint64_t cycle)
{
	const array_light_block_t *block =
	    &lights->block[chip / ARRAY_BLOCK_CHIPS];
	uint64_t since = 0;

	if ((block->latch >> (chip % ARRAY_BLOCK_CHIPS) & 1) != 0 &&
	    cycle > block->latched_at)
		since = cycle - block->latched_at;
	return (capped_sum(lights->lit_before[chip], since));
}

/*
 * a + b for a, b below 2^63, capped at 2^63 - 1; the sum is below 2^64,
 * so it cannot wrap.
 */
static uint64_t
capped_sum(uint64_t a, uint64_t b)
{
	uint64_t sum = a + b;

	return (sum > LIGHTS_VALUE_MAX ? LIGHTS_VALUE_MAX : sum);
}

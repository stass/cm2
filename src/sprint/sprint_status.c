/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * SPRINT's checks and outputs (docs/design-sprint-fpu.md 6.7, 6.11): the
 * load check of one half, what a word's flags detect, the error and
 * global outputs, and the conditions a configuration arms, each a pure
 * function of register values, so the receive, the issue hook and the
 * tests share one definition; and the two facts kept per block beside
 * the state, the arming summary and the written bits (5.3), with their
 * one writers.
 */

#include <stdbool.h>
#include <stdint.h>

#include "array/array_tables.h"
#include "sprint/sprint_impl.h"

/*
 * The load check of one half, with s the half's syndrome, the
 * resolved check lanes XOR E of the resolved data lanes:
 *
 *   s = 0                         D used; status unchanged
 *   the column of data bit i      D with bit i inverted; SBE-h; syndrome
 *   one bit set                   D; SBE-h; syndrome
 *   anything else                 D; SBE-h and DBE-h; syndrome
 *
 * [ARC61 tape 2, cm-optional diagnostics/sprint/f6100/ecc-tests.sbin4,
 * the single-bit and double-bit tests; defs/beta/f6101/ecc.lisp;
 * hardware/error/f6101/find-cm-error.lisp, which decodes SPRINT's
 * syndromes with the chips' table.] The odd-weight syndromes that match
 * no column count as uncorrectable, as for the chips.
 */
sprint_check_t
sprint_load_check(uint16_t data, uint8_t syndrome, uint32_t half)
{
	const ecc_syndrome_t *meaning = &ecc_syndromes[syndrome &
	    ECC_CHECK_MASK];
	sprint_check_t check = { .data = data, .set = 0, .syndrome = 0 };

	if ((syndrome & ECC_CHECK_MASK) == 0)
		return (check);
	check.syndrome = (uint32_t)(syndrome & ECC_CHECK_MASK) <<
	    SPRINT_STATUS_SYNDROME_SHIFT(half);
	check.set = SPRINT_STATUS_SBE(half);
	switch (meaning->class) {
	case ECC_DATA_BIT:
		check.data = (uint16_t)(data ^ (1U << meaning->bit));
		break;
	case ECC_CHECK_BIT:
		break;
	case ECC_UNCORRECTABLE_EVEN:
	case ECC_UNCORRECTABLE_ODD:
		check.set |= SPRINT_STATUS_DBE(half);
		break;
	case ECC_CLEAN:
		break;
	}
	return (check);
}

/*
 * The conditions status flags name, as SPRINT_ARMED_ bits: a word
 * detects a condition where its own check sets the condition's flag.
 */
uint8_t
sprint_detected(uint32_t set)
{
	uint8_t detected = 0;

	if ((set & (SPRINT_STATUS_SBE(0) | SPRINT_STATUS_SBE(1))) != 0)
		detected |= SPRINT_ARMED_SBE;
	if ((set & (SPRINT_STATUS_DBE(0) | SPRINT_STATUS_DBE(1))) != 0)
		detected |= SPRINT_ARMED_DBE;
	if ((set & SPRINT_STATUS_VP_ERROR) != 0)
		detected |= SPRINT_ARMED_VP;
	if ((set & SPRINT_STATUS_FLOAT_EXCEPTION) != 0)
		detected |= SPRINT_ARMED_FE;
	return (detected);
}

/*
 * The conditions a configuration lets through to the error output, one
 * row per error enable of register 4: each needs ERROR-EN and its
 * own enable, and the floating-point exception SIGNAL-FE too, without
 * which no capture sets its flag [VAS87 p. 10].
 */
uint8_t
sprint_armed(uint32_t config)
{
	uint8_t armed = 0;

	if ((config & SPRINT_CONFIG_ERROR_ENABLE) == 0)
		return (0);
	if ((config & SPRINT_CONFIG_ERR_ON_SBE) != 0)
		armed |= SPRINT_ARMED_SBE;
	if ((config & SPRINT_CONFIG_ERR_ON_DBE) != 0)
		armed |= SPRINT_ARMED_DBE;
	if ((config & SPRINT_CONFIG_ERR_ON_VP) != 0)
		armed |= SPRINT_ARMED_VP;
	if ((config & SPRINT_CONFIG_ERR_ON_FE) != 0 &&
	    (config & SPRINT_CONFIG_SIGNAL_FE) != 0)
		armed |= SPRINT_ARMED_FE;
	return (armed);
}

/*
 * The error output: ERROR-EN and some condition the word detected
 * whose own enable is set, under the configuration as it stands after
 * the word [VAS87 p. 10].
 */
bool
sprint_error_output(uint32_t config, uint8_t detected)
{
	return ((sprint_armed(config) & detected) != 0);
}

/*
 * The global output of an SOP or ISOP word: GLOBAL-EN and the sticky
 * VP-ERROR or FLOAT-EXCEPTION [VAS87 pp. 11-13].
 */
bool
sprint_global_output(uint32_t config, uint32_t status)
{
	return ((config & SPRINT_CONFIG_GLOBAL_ENABLE) != 0 &&
	    (status & (SPRINT_STATUS_VP_ERROR |
	    SPRINT_STATUS_FLOAT_EXCEPTION)) != 0);
}

/* --- The arming summary ----------------------------------------------- */

uint8_t
sprint_block_armed(const sprint_config_t *config,
    const sprint_nodes_view_t *nodes, uint32_t block)
{
	uint32_t first = block * SPRINT_BLOCK_NODES;
	uint8_t armed = 0;

	for (uint32_t n = first;
	    n < first + SPRINT_BLOCK_NODES && n < config->nodes; n++)
		armed |= sprint_armed(nodes->config[n]);
	return (armed);
}

void
sprint_store_config(const sprint_store_t *store, uint32_t n, uint32_t value)
{
	sprint_nodes_view_t view;

	store->nodes->config[n] = value & SPRINT_CONFIG_STORED;
	view = sprint_nodes_view(store->nodes);
	store->armed[n / SPRINT_BLOCK_NODES] = sprint_block_armed(
	    store->config, &view, n / SPRINT_BLOCK_NODES);
}

/* --- Written bits ----------------------------------------------------- */

bool
sprint_class_written(const sprint_block_t *blocks, uint32_t block,
    uint32_t class)
{
	return ((blocks[block].written[class / 64] >> (class % 64) & 1) != 0);
}

void
sprint_set_written(sprint_block_t *blocks, uint32_t block, uint32_t class)
{
	blocks[block].written[class / 64] |= UINT64_C(1) << (class % 64);
}

/* Whether every node of block b has one value at index k of field. */
static bool
uniform_u8(const sprint_store_t *store, const uint8_t *field,
    uint32_t elements, uint32_t k, uint32_t block)
{
	uint32_t first = block * SPRINT_BLOCK_NODES;
	uint32_t nodes = store->config->nodes;
	uint8_t value = field[sprint_at(first, elements, k)];

	for (uint32_t n = first + 1; n < first + SPRINT_BLOCK_NODES &&
	    n < nodes; n++) {
		if (field[sprint_at(n, elements, k)] != value)
			return (false);
	}
	return (true);
}

/*
 * A class is written when the effect loads it whole in every node of
 * the block, so a row or slice counts only when every node's pointer
 * names the same one, and a status merge, a capture or a formed address
 * writes none.
 */
void
sprint_effect_written(const sprint_store_t *store,
    const sprint_effect_t *effect, uint32_t block)
{
	const sprint_nodes_t *nodes = store->nodes;
	uint32_t first = block * SPRINT_BLOCK_NODES;
	uint32_t p;
	int class;

	switch ((sprint_effect_kind_t)effect->kind) {
	case SPRINT_EFFECT_BYPASS:
		if ((effect->arg & SPRINT_BYPASS_LOW) != 0)
			sprint_set_written(store->blocks, block,
			    SPRINT_CLASS_BYPASS_LOW);
		if ((effect->arg & SPRINT_BYPASS_HIGH) != 0)
			sprint_set_written(store->blocks, block,
			    SPRINT_CLASS_BYPASS_HIGH);
		break;
	case SPRINT_EFFECT_CONDITION:
		sprint_set_written(store->blocks, block,
		    SPRINT_CLASS_CONDITION);
		break;
	case SPRINT_EFFECT_ROW:
		if (!uniform_u8(store, nodes->ptr, SPRINT_TRANSPOSERS,
		    effect->arg, block))
			break;
		p = sprint_pointer(nodes->ptr, first, effect->arg);
		sprint_set_written(store->blocks, block, SPRINT_CLASS_ROW +
		    effect->arg * SPRINT_ROWS + p);
		break;
	case SPRINT_EFFECT_SLICE:
		if (!uniform_u8(store, nodes->status_ptr, 1, 0, block))
			break;
		p = nodes->status_ptr[first];
		if (p < SPRINT_SLICES)
			sprint_set_written(store->blocks, block,
			    SPRINT_CLASS_SLICE + p);
		break;
	case SPRINT_EFFECT_STATUS:
		if (effect->arg == SPRINT_STATUS_REPLACE)
			sprint_set_written(store->blocks, block,
			    SPRINT_CLASS_STATUS);
		break;
	case SPRINT_EFFECT_REGISTER:
		class = sprint_register_class(effect->arg);
		if (class >= 0) {
			sprint_set_written(store->blocks, block,
			    (uint32_t)class);
			break;
		}
		for (uint32_t d = 0;
		    d < sprint_transposers(store->config->version); d++)
			sprint_set_written(store->blocks, block,
			    SPRINT_CLASS_POINTER + d);
		break;
	case SPRINT_EFFECT_POINTER:
		if (effect->pc != SPRINT_PC_POST_CLEAR)
			break;
		sprint_set_written(store->blocks, block,
		    effect->arg == SPRINT_POINTER_STATUS ?
		    SPRINT_CLASS_STATUS_POINTER :
		    SPRINT_CLASS_POINTER + effect->arg);
		break;
	case SPRINT_EFFECT_CAPTURE:
	case SPRINT_EFFECT_FORMED:
		break;
	}
}

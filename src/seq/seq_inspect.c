/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Reading a core's registers by name (seq_register_read() in seq.h).
 *
 * The names come from the state schema's field table of a core,
 * seq_core_fields[], which the lookup walks, so a register added to the
 * schema is readable with no edit here. A register's element is read by
 * its kind and size: an unsigned integer, an enumeration or a flag by
 * its size; a nested owner's elements in its own table's order, each of
 * its fields' elements in turn, so the ALU status reads by flag and a
 * microword by 32-bit word.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <cm2/error.h>
#include <cm2/machine.h>
#include <cm2/microcode.h>

#include "seq/seq.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"

static bool	read_pseudo_register(const seq_t *seq, uint32_t core,
		    const char *name, uint64_t *value);
static cm2_seq_run_state_t run_state(const seq_core_t *core);
static bool	read_element(const cm2_schema_field_t *field,
		    const uint8_t *owner, uint32_t index, uint64_t *value);
static uint64_t	read_unsigned(const uint8_t *element, size_t size);

cm2_status_t
seq_register_read(const seq_t *seq, uint32_t core, const char *name,
    uint32_t index, uint64_t *value, cm2_error_t *error)
{
	const cm2_schema_field_t *field;

	if (core >= seq_core_count(seq))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the machine has no sequencer %u", core));
	if (read_pseudo_register(seq, core, name, value)) {
		if (index != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "%s takes no index", name));
		return (CM2_OK);
	}
	for (uint32_t f = 0; f < SEQ_CORE_FIELD_COUNT; f++) {
		field = &seq_core_fields[f];
		if (strcmp(name, field->name) != 0)
			continue;
		if (read_element(field, (const uint8_t *)seq_core(seq, core),
		    index, value))
			return (CM2_OK);
		if (field->array)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "index %u is out of range for %s, which has %u "
			    "elements", index, name,
			    (unsigned int)field->count));
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "index %u is out of range for %s", index, name));
	}
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "no sequencer register is named \"%.32s\"", name));
}

/*
 * The registers the schema does not hold: derived from committed state,
 * or, for "ififo-words" and "ofifo-words", the core's observed counts,
 * counted by cm2 and not machine state.
 */
static bool
read_pseudo_register(const seq_t *seq, uint32_t core, const char *name,
    uint64_t *value)
{
	seq_memories_view_t mem;

	if (strcmp(name, "micro-address") == 0) {
		*value = seq_next_micro_address(seq_core(seq, core));
		return (true);
	}
	if (strcmp(name, "run-state") == 0) {
		*value = run_state(seq_core(seq, core));
		return (true);
	}
	seq_memories_view(seq, core, &mem);
	if (strcmp(name, "ififo-count") == 0) {
		*value = seq_fifo_count(mem.ififo);
		return (true);
	}
	if (strcmp(name, "ofifo-count") == 0) {
		*value = seq_ofifo_count(mem.ofifo);
		return (true);
	}
	if (strcmp(name, "ififo-words") == 0) {
		*value = seq_core_observed(seq, core)->ififo_words;
		return (true);
	}
	if (strcmp(name, "ofifo-words") == 0) {
		*value = seq_core_observed(seq, core)->ofifo_words;
		return (true);
	}
	return (false);
}

/*
 * The run state: RESET decides first, since a reset held
 * active keeps the core from running whatever else holds; then the
 * breakpoint hold; then RUN, through seq_core_running(), the one
 * definition of a running core.
 */
static cm2_seq_run_state_t
run_state(const seq_core_t *core)
{
	if ((core->ucsr0_written & SEQ_UCSR0_RESET) != 0)
		return (CM2_SEQ_RUN_RESET);
	if (core->breakpoint_held)
		return (CM2_SEQ_RUN_HELD);
	if (seq_core_running(core))
		return (CM2_SEQ_RUN_RUNNING);
	return (CM2_SEQ_RUN_HALTED);
}

/*
 * Element index of field in the owner struct at owner, or false when
 * the field has no such element. A nested owner's elements are counted
 * across its fields, which seq_core's nested owners hold as integers or
 * flags only.
 */
static bool
read_element(const cm2_schema_field_t *field, const uint8_t *owner,
    uint32_t index, uint64_t *value)
{
	const uint8_t *nested_owner = owner + field->offset;
	const cm2_schema_field_t *nested;

	if (field->kind != CM2_SCHEMA_OWNER) {
		if (index >= field->count)
			return (false);
		*value = read_unsigned(owner + field->offset +
		    (size_t)index * field->size, field->size);
		return (true);
	}
	if (field->count != 1)
		cm2_fatal("register %s: an array of nested owners has no "
		    "reader", field->name);
	for (uint32_t f = 0; f < field->nested_count; f++) {
		nested = &field->nested[f];
		if (nested->kind == CM2_SCHEMA_OWNER)
			cm2_fatal("register %s: an owner nested twice has no "
			    "reader", field->name);
		if (index < nested->count)
			return (read_element(nested, nested_owner, index,
			    value));
		index -= nested->count;
	}
	return (false);
}

/*
 * An unsigned integer, an enumeration or a flag, which the schema keeps
 * non-negative: copied into an unsigned integer of its size.
 */
static uint64_t
read_unsigned(const uint8_t *element, size_t size)
{
	uint8_t u8;
	uint16_t u16;
	uint32_t u32;
	uint64_t u64;

	switch (size) {
	case sizeof(u8):
		memcpy(&u8, element, sizeof(u8));
		return (u8);
	case sizeof(u16):
		memcpy(&u16, element, sizeof(u16));
		return (u16);
	case sizeof(u32):
		memcpy(&u32, element, sizeof(u32));
		return (u32);
	case sizeof(u64):
		memcpy(&u64, element, sizeof(u64));
		return (u64);
	default:
		break;
	}
	cm2_fatal("a register of %zu bytes has no reader", size);
}

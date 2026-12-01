/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * What a core exports, as pure functions of its registers and its FIFO
 * chips' counts: its run state, its composite error, the FIFO and status
 * lines the Nexus and the FEBI read, and UCSR0 and UCSR1 as a host reads
 * them.
 *
 * The lines come from one function, seq_lines_form(), for the committed
 * state and for the state a slot predicts, so the lines a slot reports
 * are the lines its commit leaves. The FIFO lines are one list,
 * CM2_SEQ_FIFO_LINES, which the struct and both comparisons expand; a
 * group state is those lines and the core fields SEQ_GROUP_CORE_FIELDS
 * lists, and its form and comparison expand both lists.
 */

#include <stdbool.h>
#include <stdint.h>
#include <strings.h>

#include "seq/seq_units.h"

bool
seq_core_running(const seq_core_t *core)
{
	uint32_t ucsr0 = core->ucsr0_written;

	return ((ucsr0 & SEQ_UCSR0_RUN) != 0 &&
	    (ucsr0 & SEQ_UCSR0_RESET) == 0 && !core->breakpoint_held);
}

/* The bank bits are UA<17:16>, above the store's 16-bit address. */
uint32_t
seq_next_micro_address(const seq_core_t *core)
{
	return (((uint32_t)core->bank << 16) | core->next_address);
}

/*
 * An error PAL combines the latches under UCSR0's three masks into the
 * composite error, UC ERROR to the Nexus and LOCAL ERR to status bit 0
 * [companion 4.7]: the sequencer errors count unless bit 6 masks them,
 * the CM errors unless bit 7 does and the I/O errors unless bit 8 does.
 * Beyond the parity errors and the forced trap, whose path the
 * diagnostics establish, this is the reading seq-composite-error.
 */
bool
seq_composite_error(const seq_core_t *core)
{
	return ((core->ucsr1_latched & seq_counted_errors(core)) != 0);
}

uint32_t
seq_counted_errors(const seq_core_t *core)
{
	uint32_t ucsr0 = core->ucsr0_written;
	uint32_t counted = 0;

	if ((ucsr0 & SEQ_UCSR0_MASK_SEQ) == 0)
		counted |= SEQ_UCSR1_SEQ_ERRORS;
	if ((ucsr0 & SEQ_UCSR0_MASK_CM) == 0)
		counted |= SEQ_UCSR1_CM_ERRORS;
	if ((ucsr0 & SEQ_UCSR0_MASK_IO) == 0)
		counted |= SEQ_UCSR1_IO_ERRORS;
	return (counted);
}

/*
 * The Nexus returns to every member of a group the OR of the members'
 * committed composite errors (reading nexus-error-combine). A mask bit
 * beyond the cores the environment holds names no core.
 */
bool
seq_group_error(const seq_core_t *cores, uint8_t mask, bool *differs)
{
	bool any = false, all = true;

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		bool error;

		if ((mask & (1u << x)) == 0)
			continue;
		error = seq_composite_error(&cores[x]);
		any = any || error;
		all = all && error;
	}
	*differs = any && !all;
	return (any);
}

/*
 * The lines (manual 10.2; IDT7201 p. 4):
 *
 * - the input FIFO is full at 512 words in its chips, half full above
 *   256, and ready, room for at least 256 more, at 256 or fewer (reading
 *   seq-fifo-lines); it is empty when its chips are, whatever the holding
 *   register holds, as TMC's 1991 FIFO test reads UCSR0 bit 18 (research
 *   survey 31, finding 2); its capacity is the chips' free room, the
 *   holding register's place not counted, 0 while the core is held in
 *   reset;
 * - the output FIFO is full at 512 words, half full above 256, empty at
 *   none and ready while it holds a word.
 */
void
seq_fifo_lines(uint32_t ififo_count, uint32_t ofifo_count, bool in_reset,
    seq_group_state_t *state)
{
	state->ififo_capacity = in_reset ? 0 :
	    (uint16_t)(SEQ_FIFO_DEPTH - ififo_count);
	state->ififo_empty = ififo_count == 0;
	state->ififo_ready = ififo_count <= SEQ_FIFO_HALF;
	state->ififo_half = ififo_count > SEQ_FIFO_HALF;
	state->ififo_full = ififo_count == SEQ_FIFO_DEPTH;
	state->ofifo_words = (uint16_t)ofifo_count;
	state->ofifo_empty = ofifo_count == 0;
	state->ofifo_ready = ofifo_count > 0;
	state->ofifo_half = ofifo_count > SEQ_FIFO_HALF;
	state->ofifo_full = ofifo_count == SEQ_FIFO_DEPTH;
}

/*
 * The FIFO lines' values from seq_fifo_lines(), the exception from the
 * counted latches, and each value's provenance. A value carries a
 * reading in its own provenance wherever the readings it was chosen
 * among would give it another value: ififo_ready while the
 * chips hold 256 to 511 words, ififo_empty while the chips are empty and
 * the holding register full, the capacity while the holding register is
 * full (a FIFO without prefetch would take one word fewer), and the
 * exception while it rests on a latch other than the two parity errors
 * and the forced trap. Every other value carries none.
 */
void
seq_lines_form(const seq_core_t *core, uint32_t ififo_count,
    uint32_t ofifo_count, cm2_seq_lines_t *lines)
{
	bool in_reset = (core->ucsr0_written & SEQ_UCSR0_RESET) != 0;
	uint32_t counted = core->ucsr1_latched & seq_counted_errors(core);
	seq_group_state_t values;

	seq_fifo_lines(ififo_count, ofifo_count, in_reset, &values);
	/* Zeroed first, padding included, so lines compare byte for byte. */
	bzero(lines, sizeof(*lines));
#define LINE_VALUE(type, name)	lines->name = values.name;
	CM2_SEQ_FIFO_LINES(LINE_VALUE)
#undef LINE_VALUE
	lines->exception = counted != 0;

	if (ififo_count >= SEQ_FIFO_HALF && ififo_count < SEQ_FIFO_DEPTH)
		lines->prov.ififo_ready = CM2_SEQ_PROV_IFIFO_READY;
	if (ififo_count == 0 && core->ififo_head_full)
		lines->prov.ififo_empty = CM2_SEQ_PROV_IFIFO_EMPTY;
	if (core->ififo_head_full)
		lines->prov.ififo_capacity = CM2_SEQ_PROV_IFIFO_CAPACITY;
	if ((counted & ~SEQ_UCSR1_DIAGNOSED) != 0)
		lines->prov.exception = CM2_SEQ_PROV_EXCEPTION;
}

/* The values first, then each value's provenance, from the one list. */
bool
seq_lines_equal(const cm2_seq_lines_t *a, const cm2_seq_lines_t *b)
{
	cm2_seq_skew_t skew;

	if (a->exception != b->exception ||
	    a->prov.exception != b->prov.exception)
		return (false);
	if (!cm2_seq_fifo_lines_equal(a, b, &skew))
		return (false);
#define PROV_DIFFERS(type, name)					\
	if (a->prov.name != b->prov.name)				\
		return (false);
	CM2_SEQ_FIFO_LINES(PROV_DIFFERS)
#undef PROV_DIFFERS
	return (true);
}

bool
cm2_seq_fifo_lines_equal(const cm2_seq_lines_t *a, const cm2_seq_lines_t *b,
    cm2_seq_skew_t *skew)
{
#define X(type, name)							\
	if (a->name != b->name) {					\
		skew->line = #name;					\
		skew->first_value = (uint32_t)a->name;			\
		skew->other_value = (uint32_t)b->name;			\
		return (false);						\
	}
	CM2_SEQ_FIFO_LINES(X)
#undef X
	return (true);
}

void
seq_group_state_form(const seq_core_t *core, const cm2_seq_lines_t *lines,
    seq_group_state_t *state)
{
#define FROM_LINES(type, name)	state->name = lines->name;
	CM2_SEQ_FIFO_LINES(FROM_LINES)
#undef FROM_LINES
#define FROM_CORE(type, name)	state->name = core->name;
	SEQ_GROUP_CORE_FIELDS(FROM_CORE)
#undef FROM_CORE
}

bool
seq_group_states_in_step(const seq_group_state_t *a,
    const seq_group_state_t *b, cm2_seq_skew_t *skew)
{
#define IN_STEP(type, name)						\
	if (a->name != b->name) {					\
		skew->line = #name;					\
		skew->first_value = (uint32_t)a->name;			\
		skew->other_value = (uint32_t)b->name;			\
		return (false);						\
	}
	CM2_SEQ_FIFO_LINES(IN_STEP)
	SEQ_GROUP_CORE_FIELDS(IN_STEP)
#undef IN_STEP
	return (true);
}

/*
 * UCSR0's composition (manual 10.2): the bits the host wrote and reads
 * back; bit 4, the run state's breakpoint hold; bits 16 to 21, the
 * core's input and output full, half-full and empty lines, read 1 when
 * their condition holds, the senses of the rev 4 drawing (reading
 * seq-host-registers); bits 22 to 24 and 31, the lines the Nexus
 * returns, which in a group in step are the core's own; bit 25 the saved
 * global; bit 26 the returned global the read samples; bits 28:27 the
 * time-sharing register's bits 1:0; bit 15 the I/O ready line, taken to
 * be the sequencer's LOCAL IO READY, which reads 1 on every machine
 * (inference io-ready-always). Bits 5 and 12:10 are write only and read
 * 0.
 */
uint32_t
seq_ucsr0_compose(const seq_core_t *core, const cm2_seq_lines_t *lines,
    bool received_global)
{
	uint32_t value = core->ucsr0_written & SEQ_UCSR0_WRITTEN_BITS;

	if (core->breakpoint_held)
		value |= SEQ_UCSR0_BREAKPOINT;
	if (lines->ififo_full)
		value |= SEQ_UCSR0_IFIFO_FULL;
	if (lines->ififo_half)
		value |= SEQ_UCSR0_IFIFO_HALF | SEQ_UCSR0_NEXUS_IFIFO_HALF;
	if (lines->ififo_empty)
		value |= SEQ_UCSR0_IFIFO_EMPTY | SEQ_UCSR0_NEXUS_IFIFO_EMPTY;
	if (lines->ofifo_full)
		value |= SEQ_UCSR0_OFIFO_FULL;
	if (lines->ofifo_half)
		value |= SEQ_UCSR0_OFIFO_HALF | SEQ_UCSR0_NEXUS_OFIFO_HALF;
	if (lines->ofifo_empty)
		value |= SEQ_UCSR0_OFIFO_EMPTY | SEQ_UCSR0_NEXUS_OFIFO_EMPTY;
	if (core->saved_global)
		value |= SEQ_UCSR0_SAVED_GLOBAL;
	if (received_global)
		value |= SEQ_UCSR0_RECEIVED_GLOBAL;
	if (SEQ_IO_READY)
		value |= SEQ_UCSR0_IO_READY;
	value |= (uint32_t)(core->time_share & 3u) << SEQ_UCSR0_TIME_SHARE_SHIFT;
	return (value);
}

/*
 * UCSR1's composition (manual 8.5): the latches, bit 0 the core's own
 * composite error, bit 19 IFOR, the reserved bits 30:21 read 1 through
 * the bus pull-ups, bit 31 NEXUS ERROR over the core's group. The thermal
 * warnings are 0 in the configured machine.
 */
uint32_t
seq_ucsr1_compose(const seq_core_t *core, bool group_error)
{
	uint32_t value = (core->ucsr1_latched & SEQ_UCSR1_LATCHES) |
	    SEQ_UCSR1_RESERVED;

	if (seq_composite_error(core))
		value |= SEQ_UCSR1_COMPOSITE;
	if (core->ififo_head_full)
		value |= SEQ_UCSR1_IFOR;
	if (group_error)
		value |= SEQ_UCSR1_NEXUS_COMPOSITE;
	return (value);
}

/*
 * Register 2's composition (manual 10.3), the reading seq-registers-2-3:
 * the board reads bit 10 back after an RC delay and bit 11 as the
 * EEPROM's ready line, inverted [SEQSCH sheet 6]; the model returns bits
 * 10:0 as written at once and bit 11 as 0. No drawing shows what drives
 * bits 31:12, and the bus pull-ups that make UCSR1's undriven bits read
 * 1 (manual 8.5) give 1 if nothing does.
 */
uint32_t
seq_reg2_compose(const seq_core_t *core)
{
	return ((core->reg2 & SEQ_REG2_KEPT) | SEQ_REG2_UNDRIVEN);
}

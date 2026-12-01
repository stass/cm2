/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Sequencing: the sixteen branch conditions and the IDT49C410A, a 2910
 * with 16-bit addresses and a 33-word stack [IDT410 pp. 1, 3-8; companion
 * 2.2, 2.3].
 *
 * Every condition reads committed state: the board registers the values
 * the condition multiplexer selects before the word that tests them
 * [SEQSCH sheets 2, 21, 38]. The 2910 then picks one of four addresses,
 * the micro-PC (the executing address plus one), D (the branch-address
 * bus), R (the register/counter) or the top of the stack, and updates its
 * stack and counter.
 */

#include <stdbool.h>
#include <stdint.h>

#include "core/internal.h"
#include "seq/microword.h"
#include "seq/seq_units.h"

static void	stack_push(seq_2910_state_t *state, uint16_t value,
		    seq_2910_out_t *out);
static void	stack_pop(seq_2910_state_t *state);
static void	take_top(const seq_2910_state_t *state, seq_2910_out_t *out);

/*
 * The test passes when the selected condition, inverted when INVT-BR is
 * set, is true; code 0 is constant false, so it passes only inverted
 * [companion 2.2: CC is tied high and the condition drives CCEN].
 *
 * Conditions 6 and 7 read the output FIFO's half-full and empty lines as
 * the Nexus returns them, which in a group in step are the core's own
 * (readings seq-fifo-lines and nexus-signal-path). Condition 14 is the
 * host's time-sharing request, UCSR0 bit 29 while time-sharing bit 2 is
 * clear and bit 30 while it is set [companion 2.10]. The I/O ready line
 * of conditions 4 and 11 reads 1 on every machine (inference
 * io-ready-always): TMC's I/O microcode tests it only to wait for a
 * board, and no source says when a board drops it [research survey 67,
 * finding 8]. The shift ends of conditions 12 and 13 float after a word
 * that did not shift the register file, which is a modeled stop.
 */
seq_test_t
seq_branch_test(const seq_core_t *core, const cm2_seq_lines_t *lines,
    uint8_t condition, bool invert)
{
	seq_test_t test = { .passes = false, .stops = false };
	bool value = false;

	switch (condition) {
	case MICROWORD_BR_CNTL_NOP:
		value = false;
		break;
	case MICROWORD_BR_CNTL_SAVED_GLOBAL:
		value = core->saved_global;
		break;
	case MICROWORD_BR_CNTL_SR31:
		value = (core->sr >> 31) != 0;
		break;
	case MICROWORD_BR_CNTL_SR0:
		value = (core->sr & 1) != 0;
		break;
	case MICROWORD_BR_CNTL_IO_READY:
		value = SEQ_IO_READY;
		break;
	case MICROWORD_BR_CNTL_IFOR_AND_NOT_IO_READY:
		value = core->ififo_head_full && !SEQ_IO_READY;
		break;
	case MICROWORD_BR_CNTL_IFOR:
		value = core->ififo_head_full;
		break;
	case MICROWORD_BR_CNTL_NOT_OFIR:
		value = lines->ofifo_half;
		break;
	case MICROWORD_BR_CNTL_OF_EMPTY:
		value = lines->ofifo_empty;
		break;
	case MICROWORD_BR_CNTL_ADDR_ZERO:
		value = core->status.zero;
		break;
	case MICROWORD_BR_CNTL_ADDR_CO:
		value = core->status.carry;
		break;
	case MICROWORD_BR_CNTL_ADDR_NEG:
		value = core->status.negative;
		break;
	case MICROWORD_BR_CNTL_RAM31:
	case MICROWORD_BR_CNTL_RAM0:
		if (!core->status.ram_ends_valid) {
			test.stops = true;
			test.stop = CM2_SEQ_STOP_RAM_END_UNDEFINED;
			return (test);
		}
		value = condition == MICROWORD_BR_CNTL_RAM31 ?
		    core->status.ram31 : core->status.ram0;
		break;
	case MICROWORD_BR_CNTL_TS_HOST_TO_MICRO:
		if ((core->time_share & 4) == 0)
			value = (core->ucsr0_written & SEQ_UCSR0_HOST_TS_LOOP) != 0;
		else
			value = (core->ucsr0_written &
			    SEQ_UCSR0_HOST_TS_SUSPEND) != 0;
		break;
	default:
		/* Code 15 is undefined; such a word never executes. */
		cm2_fatal("BR-CNTL code %u reached execution",
		    (unsigned int)condition);
	}

	test.passes = value != invert;
	return (test);
}

/*
 * The instruction set of the IDT49C410A [IDT410 pp. 3-8; companion 2.2].
 * JMAP and CJV select an external source for D through enables the board
 * leaves unconnected, so JMAP is an unconditional jump to the bus and CJV
 * is CJP (reading seq-branch-timing). The instructions marked "no test"
 * in the data sheet ignore passes.
 */
void
seq_2910(uint8_t instruction, bool passes, uint16_t bus, uint16_t micro_pc,
    seq_2910_state_t *state, seq_2910_out_t *out)
{
	out->next = micro_pc;
	out->source = SEQ_NEXT_MICRO_PC;
	out->counter_loaded = false;
	out->stack_full = false;
	out->empty_top = false;

	switch (instruction) {
	case MICROWORD_SEQ_I_JZ:
		state->depth = 0;
		out->next = 0;
		out->source = SEQ_NEXT_ZERO;
		break;
	case MICROWORD_SEQ_I_CJS:
		if (passes) {
			stack_push(state, micro_pc, out);
			out->next = bus;
			out->source = SEQ_NEXT_BUS;
		}
		break;
	case MICROWORD_SEQ_I_JMAP:
		out->next = bus;
		out->source = SEQ_NEXT_BUS;
		break;
	case MICROWORD_SEQ_I_CJP:
	case MICROWORD_SEQ_I_CJV:
		if (passes) {
			out->next = bus;
			out->source = SEQ_NEXT_BUS;
		}
		break;
	case MICROWORD_SEQ_I_PUSH:
		stack_push(state, micro_pc, out);
		if (passes) {
			state->counter = bus;
			out->counter_loaded = true;
		}
		break;
	case MICROWORD_SEQ_I_JSRP:
		stack_push(state, micro_pc, out);
		if (passes) {
			out->next = bus;
			out->source = SEQ_NEXT_BUS;
		} else {
			out->next = state->counter;
			out->source = SEQ_NEXT_COUNTER;
		}
		break;
	case MICROWORD_SEQ_I_JRP:
		if (passes) {
			out->next = bus;
			out->source = SEQ_NEXT_BUS;
		} else {
			out->next = state->counter;
			out->source = SEQ_NEXT_COUNTER;
		}
		break;
	case MICROWORD_SEQ_I_RFCT:
		if (state->counter != 0) {
			take_top(state, out);
			state->counter--;
		} else {
			stack_pop(state);
		}
		break;
	case MICROWORD_SEQ_I_RPCT:
		if (state->counter != 0) {
			out->next = bus;
			out->source = SEQ_NEXT_BUS;
			state->counter--;
		}
		break;
	case MICROWORD_SEQ_I_CRTN:
		if (passes) {
			take_top(state, out);
			stack_pop(state);
		}
		break;
	case MICROWORD_SEQ_I_CJPP:
		if (passes) {
			out->next = bus;
			out->source = SEQ_NEXT_BUS;
			stack_pop(state);
		}
		break;
	case MICROWORD_SEQ_I_LDCT:
		state->counter = bus;
		out->counter_loaded = true;
		break;
	case MICROWORD_SEQ_I_LOOP:
		if (passes)
			stack_pop(state);
		else
			take_top(state, out);
		break;
	case MICROWORD_SEQ_I_CONT:
		break;
	case MICROWORD_SEQ_I_TWB:
		if (state->counter == 0) {
			stack_pop(state);
			if (!passes) {
				out->next = bus;
				out->source = SEQ_NEXT_BUS;
			}
		} else {
			if (passes)
				stack_pop(state);
			else
				take_top(state, out);
			state->counter--;
		}
		break;
	default:
		cm2_fatal("SEQ-I code %u out of range",
		    (unsigned int)instruction);
	}
}

/*
 * A push onto 33 entries overwrites the top and leaves the depth at 33;
 * every push that leaves 33 entries asserts FULL, which the board latches
 * as the stack-full error [IDT410 pp. 3, 5; SEQSCH sheets 21-22; reading
 * seq-stack-model]. The depth never leaves 0..33, so the index stays in
 * the array.
 */
static void
stack_push(seq_2910_state_t *state, uint16_t value, seq_2910_out_t *out)
{
	if (state->depth < SEQ_STACK_DEPTH)
		state->depth++;
	state->stack[state->depth - 1] = value;
	if (state->depth == SEQ_STACK_DEPTH)
		out->stack_full = true;
}

/* A pop from an empty stack leaves it empty [IDT410 p. 5]. */
static void
stack_pop(seq_2910_state_t *state)
{
	if (state->depth > 0)
		state->depth--;
}

/*
 * The top of the stack as the next address. With the stack empty the
 * chip drives unknown data [IDT410 p. 5], which the caller turns into a
 * modeled stop; the address is then 0, never an index outside the stack.
 */
static void
take_top(const seq_2910_state_t *state, seq_2910_out_t *out)
{
	out->source = SEQ_NEXT_TOP;
	if (state->depth == 0) {
		out->empty_top = true;
		out->next = 0;
		return;
	}
	out->next = state->stack[state->depth - 1];
}

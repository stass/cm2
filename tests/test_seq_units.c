/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer's functional units, one by one: the 2901 ALU, the branch
 * conditions, the 2910, MADDR's lines and the bounds checkers, the FIFO
 * rings, the lines a core exports, the composition of UCSR0 and UCSR1,
 * the register list's checks and the stop table.
 *
 * Each oracle is written from the source it cites, independently of the
 * production code: the ALU's arithmetic against 64-bit sums and
 * differences, its logic carries by rippling each 4-bit slice's Cn+4
 * equation of the 2901's figure 9 (the production code composes generate
 * and propagate terms instead), MADDR's lines from a per-line table.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "harness.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/schema_random.h"
#include "support/seq_fixture.h"
#include "support/seq_form.h"

/* A small deterministic generator for operands and states. */
static uint64_t
next_random(uint64_t *state)
{
	uint64_t x = *state;

	x ^= x << 13;
	x ^= x >> 7;
	x ^= x << 17;
	*state = x;
	return (x);
}

static uint32_t
random32(uint64_t *state)
{
	return ((uint32_t)(next_random(state) >> 16));
}

/* Decode a word built from field values. */
static void
decoded_word(microword_t *w, const seq_field_value_t *fields, size_t n)
{
	cm2_microword_t raw;

	seq_word_build(&raw, fields, n);
	microword_decode(&raw, w);
}

/*
 * The operands of DP-SOURCE, from the companion's table 3.4 and the
 * 2901's [AM2901 p. 5-7]: which of A, B, Q, D and 0 are R and S.
 */
enum operand { OP_A, OP_B, OP_Q, OP_D, OP_ZERO };

static const struct {
	enum operand	r;
	enum operand	s;
} source_table[8] = {
	{ OP_A, OP_Q }, { OP_A, OP_B }, { OP_ZERO, OP_Q }, { OP_ZERO, OP_B },
	{ OP_ZERO, OP_A }, { OP_D, OP_A }, { OP_D, OP_Q }, { OP_D, OP_ZERO },
};

static uint32_t
operand_value(enum operand which, uint32_t a, uint32_t b, uint32_t q,
    uint32_t d)
{
	switch (which) {
	case OP_A:
		return (a);
	case OP_B:
		return (b);
	case OP_Q:
		return (q);
	case OP_D:
		return (d);
	case OP_ZERO:
		break;
	}
	return (0);
}

/*
 * The function's result and carry by 64-bit arithmetic [IDT402 p. 8]:
 * ADD is R + S + Cn; SUBR is S - R, minus one when Cn is 0, with the
 * carry meaning "no borrow"; SUBS is R - S likewise.
 */
static void
arithmetic_oracle(uint8_t function, uint32_t r, uint32_t s, bool cn,
    uint32_t *f, bool *carry)
{
	uint64_t sum;

	switch (function) {
	case MICROWORD_DP_ALU_ADD:
		sum = (uint64_t)r + s + (cn ? 1 : 0);
		*f = (uint32_t)sum;
		*carry = sum > UINT32_MAX;
		break;
	case MICROWORD_DP_ALU_SUBR:
		*f = s - r - (cn ? 0 : 1);
		*carry = cn ? s >= r : s > r;
		break;
	default:
		*f = r - s - (cn ? 0 : 1);
		*carry = cn ? r >= s : r > s;
		break;
	}
}

/*
 * The carry of a logic function by rippling each slice's Cn+4 output, the
 * 2901's figure 9 [AM2901 p. 5-8], with Pi = Ri + Si and Gi = RiSi:
 *
 *	OR	Cn+4 = not(P3P2P1P0) + Cn
 *	AND	Cn+4 = G3 + G2 + G1 + G0 + Cn
 *	NOTRS	AND with Ri inverted
 *	EXNOR	Cn+4 = not(G3 + P3G2 + P3P2G1 + P3P2P1P0(G0 + not Cn))
 *	EXOR	EXNOR with Ri inverted
 */
static bool
logic_carry_oracle(uint8_t function, uint32_t r, uint32_t s, bool cn)
{
	bool carry = cn;

	if (function == MICROWORD_DP_ALU_NOTRS ||
	    function == MICROWORD_DP_ALU_EXOR)
		r = ~r;
	for (int slice = 0; slice < 8; slice++) {
		uint32_t rs = (r >> (4 * slice)) & 0xf;
		uint32_t ss = (s >> (4 * slice)) & 0xf;
		bool p[4], g[4];

		for (int i = 0; i < 4; i++) {
			p[i] = (((rs | ss) >> i) & 1) != 0;
			g[i] = (((rs & ss) >> i) & 1) != 0;
		}
		switch (function) {
		case MICROWORD_DP_ALU_OR:
			carry = !(p[3] && p[2] && p[1] && p[0]) || carry;
			break;
		case MICROWORD_DP_ALU_AND:
		case MICROWORD_DP_ALU_NOTRS:
			carry = g[3] || g[2] || g[1] || g[0] || carry;
			break;
		default:
			carry = !(g[3] || (p[3] && g[2]) ||
			    (p[3] && p[2] && g[1]) ||
			    (p[3] && p[2] && p[1] && p[0] && (g[0] || !carry)));
			break;
		}
	}
	return (carry);
}

static uint32_t
logic_oracle(uint8_t function, uint32_t r, uint32_t s)
{
	switch (function) {
	case MICROWORD_DP_ALU_OR:
		return (r | s);
	case MICROWORD_DP_ALU_AND:
		return (r & s);
	case MICROWORD_DP_ALU_NOTRS:
		return (~r & s);
	case MICROWORD_DP_ALU_EXOR:
		return (r ^ s);
	default:
		return (~(r ^ s));
	}
}

/*
 * One DP-SOURCE, DP-ALU and DP-CN on a core whose register 5 is A,
 * register 9 is B, with D on the D bus, against the oracles; DP-DESTINATION
 * NOP so nothing is written. Status zero and negative follow F [SEQSCH
 * sheet 10].
 */
static void
check_alu_case(test_context_t *context, const seq_core_t *core, uint32_t d,
    uint8_t source, uint8_t function, uint8_t cn)
{
	const seq_field_value_t fields[] = {
		{ MICROWORD_FIELD_DP_SOURCE, source },
		{ MICROWORD_FIELD_DP_ALU, function },
		{ MICROWORD_FIELD_DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP },
		{ MICROWORD_FIELD_DP_CN, cn },
		{ MICROWORD_FIELD_DP_A, 5 },
		{ MICROWORD_FIELD_DP_B, 9 },
	};
	uint32_t a = core->reg[5], b = core->reg[9], q = core->q;
	uint32_t r = operand_value(source_table[source].r, a, b, q, d);
	uint32_t s = operand_value(source_table[source].s, a, b, q, d);
	seq_alu_out_t out;
	microword_t w;
	uint32_t f;
	bool carry;

	decoded_word(&w, fields, CM2_NITEMS(fields));
	seq_alu(&w, core, d, &out);
	if (function <= MICROWORD_DP_ALU_SUBS) {
		arithmetic_oracle(function, r, s, cn != 0, &f, &carry);
	} else {
		f = logic_oracle(function, r, s);
		carry = logic_carry_oracle(function, r, s, cn != 0);
	}
	TEST_CHECK(context, out.f == f && out.status.carry == carry,
	    "source %u function %u cn %u on r 0x%08x s 0x%08x: F 0x%08x "
	    "carry %d, expected 0x%08x %d", source, function, cn, r, s, out.f,
	    out.status.carry, f, carry);
	TEST_CHECK(context, out.status.zero == (f == 0) &&
	    out.status.negative == ((f >> 31) != 0), "status of F 0x%08x", f);
	TEST_CHECK(context, out.status.carry_from_logic ==
	    (function >= MICROWORD_DP_ALU_OR), "carry_from_logic for function %u",
	    function);
	TEST_CHECK(context, !out.reg_write && !out.q_write && out.output == f,
	    "NOP writes nothing and outputs F");
}

/*
 * Every DP-ALU function with every DP-SOURCE and both carries in, on the
 * edge values and on random operands.
 */
static void
test_alu_functions(test_context_t *context)
{
	static const uint32_t edges[] = { 0, 1, 0x7fffffff, 0x80000000,
	    0xffffffff, 0x0000ffff, 0xffff0000, 0x11111111 };
	uint64_t state = 0x9e3779b97f4a7c15;
	seq_core_t core;

	for (int trial = 0; trial < 400; trial++) {
		bool edge = trial < 64;
		uint32_t d;

		bzero(&core, sizeof(core));
		core.reg[5] = edge ? edges[trial % 8] : random32(&state);
		core.reg[9] = edge ? edges[(trial / 8) % 8] : random32(&state);
		core.q = random32(&state);
		d = edge ? edges[(trial + 3) % 8] : random32(&state);
		for (uint8_t source = 0; source < 8; source++) {
			for (uint8_t function = 0; function < 8; function++) {
				check_alu_case(context, &core, d, source,
				    function, 0);
				check_alu_case(context, &core, d, source,
				    function, 1);
			}
		}
	}
}

/*
 * Every destination's writes and output [companion 3.4; IDT402 p. 8]:
 * the A port on the output for DFA, FDA and RAMA; zero fill on every
 * shift; the shift ends after a down and an up shift of the register
 * file, and undefined after any other word, Q shifts included.
 */
static void
test_alu_destinations(test_context_t *context)
{
	static const struct {
		uint8_t		dest;
		int		reg;	/* -1 none; 0 D; 1 F; 2 F>>1; 3 F<<1 */
		int		q;	/* -1 none; 0 D; 1 F; 2 Q>>1; 3 Q<<1 */
		bool		output_a;
		int		ends;	/* 0 undefined; 1 down; 2 up */
	} table[16] = {
		{ MICROWORD_DP_DESTINATION_DFF, 0, 1, false, 0 },
		{ MICROWORD_DP_DESTINATION_DFA, 0, 1, true, 0 },
		{ MICROWORD_DP_DESTINATION_FDF, 1, 0, false, 0 },
		{ MICROWORD_DP_DESTINATION_FDA, 1, 0, true, 0 },
		{ MICROWORD_DP_DESTINATION_XQDF, -1, 2, false, 0 },
		{ MICROWORD_DP_DESTINATION_DXF, 0, -1, false, 0 },
		{ MICROWORD_DP_DESTINATION_XQUF, -1, 3, false, 0 },
		{ MICROWORD_DP_DESTINATION_XDF, -1, 0, false, 0 },
		{ MICROWORD_DP_DESTINATION_QREG, -1, 1, false, 0 },
		{ MICROWORD_DP_DESTINATION_NOP, -1, -1, false, 0 },
		{ MICROWORD_DP_DESTINATION_RAMA, 1, -1, true, 0 },
		{ MICROWORD_DP_DESTINATION_RAMF, 1, -1, false, 0 },
		{ MICROWORD_DP_DESTINATION_RAMQD, 2, 2, false, 1 },
		{ MICROWORD_DP_DESTINATION_RAMD, 2, -1, false, 1 },
		{ MICROWORD_DP_DESTINATION_RAMQU, 3, 3, false, 2 },
		{ MICROWORD_DP_DESTINATION_RAMU, 3, -1, false, 2 },
	};
	static const uint32_t a_values[] = { 0x80000001, 0x7ffffffe };
	seq_core_t core;

	for (size_t i = 0; i < CM2_NITEMS(table); i++) {
		for (size_t v = 0; v < CM2_NITEMS(a_values); v++) {
			seq_field_value_t fields[] = {
				{ MICROWORD_FIELD_DP_SOURCE,
				    MICROWORD_DP_SOURCE_ZA },
				{ MICROWORD_FIELD_DP_ALU, MICROWORD_DP_ALU_OR },
				{ MICROWORD_FIELD_DP_DESTINATION,
				    table[i].dest },
				{ MICROWORD_FIELD_DP_A, 3 },
				{ MICROWORD_FIELD_DP_B, 4 },
			};
			uint32_t a = a_values[v], d = 0x12345678;
			uint32_t f = a, q = 0x80000001;
			uint32_t want_reg = 0, want_q = 0;
			seq_alu_out_t out;
			microword_t w;

			bzero(&core, sizeof(core));
			core.reg[3] = a;
			core.q = q;
			decoded_word(&w, fields, CM2_NITEMS(fields));
			seq_alu(&w, &core, d, &out);

			switch (table[i].reg) {
			case 0: want_reg = d; break;
			case 1: want_reg = f; break;
			case 2: want_reg = f >> 1; break;
			case 3: want_reg = f << 1; break;
			default: break;
			}
			switch (table[i].q) {
			case 0: want_q = d; break;
			case 1: want_q = f; break;
			case 2: want_q = q >> 1; break;
			case 3: want_q = q << 1; break;
			default: break;
			}
			TEST_CHECK(context, out.reg_write == (table[i].reg >= 0) &&
			    (!out.reg_write || out.reg_value == want_reg),
			    "destination %u: register write %d 0x%08x",
			    table[i].dest, out.reg_write, out.reg_value);
			TEST_CHECK(context, out.q_write == (table[i].q >= 0) &&
			    (!out.q_write || out.q_value == want_q),
			    "destination %u: Q write %d 0x%08x",
			    table[i].dest, out.q_write, out.q_value);
			TEST_CHECK(context, out.output == (table[i].output_a ?
			    core.reg[3] : out.f), "destination %u output",
			    table[i].dest);
			TEST_CHECK(context, out.status.ram_ends_valid ==
			    (table[i].ends != 0), "destination %u shift ends "
			    "defined", table[i].dest);
			if (table[i].ends == 1)
				TEST_CHECK(context, out.status.ram0 == ((f & 1) != 0)
				    && !out.status.ram31,
				    "down shift: RAM0 the bit out, RAM31 fill");
			if (table[i].ends == 2)
				TEST_CHECK(context, out.status.ram31 ==
				    ((f >> 31) != 0) && !out.status.ram0,
				    "up shift: RAM31 the bit out, RAM0 fill");
			if (table[i].ends == 0)
				TEST_CHECK(context, !out.status.ram0 &&
				    !out.status.ram31, "undefined ends read 0");
		}
	}
}

/* A 2910 run from a state; returns the output and the new state. */
static seq_2910_out_t
run_2910(uint8_t instruction, bool passes, uint8_t depth, uint16_t counter,
    seq_2910_state_t *state)
{
	seq_2910_out_t out;

	bzero(state, sizeof(*state));
	for (uint8_t i = 0; i < depth; i++)
		state->stack[i] = (uint16_t)(0x100 + i);
	state->depth = depth;
	state->counter = counter;
	seq_2910(instruction, passes, 0x4000, 0x0011, state, &out);
	return (out);
}

/*
 * Every instruction with the test passing and failing, from the
 * IDT49C410A's table [IDT410 pp. 3-8; companion 2.2]: next address,
 * stack depth after, counter after. D is 0x4000, the micro-PC 0x11, R 5,
 * and two entries on the stack, the top 0x101.
 */
static void
test_2910_instructions(test_context_t *context)
{
	static const struct {
		uint8_t		instruction;
		bool		passes;
		uint16_t	next;
		uint8_t		depth;
		uint16_t	counter;
	} table[] = {
		{ MICROWORD_SEQ_I_JZ, true, 0, 0, 5 },
		{ MICROWORD_SEQ_I_JZ, false, 0, 0, 5 },
		{ MICROWORD_SEQ_I_CJS, true, 0x4000, 3, 5 },
		{ MICROWORD_SEQ_I_CJS, false, 0x11, 2, 5 },
		{ MICROWORD_SEQ_I_JMAP, false, 0x4000, 2, 5 },
		{ MICROWORD_SEQ_I_CJP, true, 0x4000, 2, 5 },
		{ MICROWORD_SEQ_I_CJP, false, 0x11, 2, 5 },
		{ MICROWORD_SEQ_I_PUSH, true, 0x11, 3, 0x4000 },
		{ MICROWORD_SEQ_I_PUSH, false, 0x11, 3, 5 },
		{ MICROWORD_SEQ_I_JSRP, true, 0x4000, 3, 5 },
		{ MICROWORD_SEQ_I_JSRP, false, 5, 3, 5 },
		{ MICROWORD_SEQ_I_CJV, true, 0x4000, 2, 5 },
		{ MICROWORD_SEQ_I_CJV, false, 0x11, 2, 5 },
		{ MICROWORD_SEQ_I_JRP, true, 0x4000, 2, 5 },
		{ MICROWORD_SEQ_I_JRP, false, 5, 2, 5 },
		{ MICROWORD_SEQ_I_RFCT, false, 0x101, 2, 4 },
		{ MICROWORD_SEQ_I_RPCT, false, 0x4000, 2, 4 },
		{ MICROWORD_SEQ_I_CRTN, true, 0x101, 1, 5 },
		{ MICROWORD_SEQ_I_CRTN, false, 0x11, 2, 5 },
		{ MICROWORD_SEQ_I_CJPP, true, 0x4000, 1, 5 },
		{ MICROWORD_SEQ_I_CJPP, false, 0x11, 2, 5 },
		{ MICROWORD_SEQ_I_LDCT, false, 0x11, 2, 0x4000 },
		{ MICROWORD_SEQ_I_LOOP, true, 0x11, 1, 5 },
		{ MICROWORD_SEQ_I_LOOP, false, 0x101, 2, 5 },
		{ MICROWORD_SEQ_I_CONT, true, 0x11, 2, 5 },
		{ MICROWORD_SEQ_I_TWB, true, 0x11, 1, 4 },
		{ MICROWORD_SEQ_I_TWB, false, 0x101, 2, 4 },
	};
	seq_2910_state_t state;
	seq_2910_out_t out;

	for (size_t i = 0; i < CM2_NITEMS(table); i++) {
		out = run_2910(table[i].instruction, table[i].passes, 2, 5,
		    &state);
		TEST_CHECK(context, out.next == table[i].next &&
		    state.depth == table[i].depth &&
		    state.counter == table[i].counter && !out.empty_top,
		    "SEQ-I %u test %d: next 0x%x depth %u R 0x%x, expected "
		    "0x%x %u 0x%x", table[i].instruction, table[i].passes,
		    out.next, state.depth, state.counter, table[i].next,
		    table[i].depth, table[i].counter);
	}
	/* A push pushes the micro-PC. */
	out = run_2910(MICROWORD_SEQ_I_CJS, true, 2, 5, &state);
	TEST_CHECK(context, state.stack[2] == 0x11, "CJS pushes the micro-PC");
}

/*
 * The counter instructions at R = 0 and R = 1, and TWB's four cases
 * [IDT410 p. 6; companion 2.2].
 */
static void
test_2910_counter_cases(test_context_t *context)
{
	seq_2910_state_t state;
	seq_2910_out_t out;

	out = run_2910(MICROWORD_SEQ_I_RFCT, false, 2, 0, &state);
	TEST_CHECK(context, out.next == 0x11 && state.depth == 1 &&
	    state.counter == 0, "RFCT at R = 0 pops and continues");
	out = run_2910(MICROWORD_SEQ_I_RFCT, false, 2, 1, &state);
	TEST_CHECK(context, out.next == 0x101 && state.depth == 2 &&
	    state.counter == 0, "RFCT at R = 1 loops to the top");
	out = run_2910(MICROWORD_SEQ_I_RPCT, false, 2, 0, &state);
	TEST_CHECK(context, out.next == 0x11 && state.counter == 0,
	    "RPCT at R = 0 continues");
	out = run_2910(MICROWORD_SEQ_I_RPCT, false, 2, 1, &state);
	TEST_CHECK(context, out.next == 0x4000 && state.counter == 0,
	    "RPCT at R = 1 jumps to D");

	out = run_2910(MICROWORD_SEQ_I_TWB, true, 2, 0, &state);
	TEST_CHECK(context, out.next == 0x11 && state.depth == 1 &&
	    state.counter == 0, "TWB, R = 0, pass: pop, continue");
	out = run_2910(MICROWORD_SEQ_I_TWB, false, 2, 0, &state);
	TEST_CHECK(context, out.next == 0x4000 && state.depth == 1 &&
	    state.counter == 0, "TWB, R = 0, fail: pop, go to D");
	out = run_2910(MICROWORD_SEQ_I_TWB, true, 2, 3, &state);
	TEST_CHECK(context, out.next == 0x11 && state.depth == 1 &&
	    state.counter == 2, "TWB, R != 0, pass: pop, continue, R - 1");
	out = run_2910(MICROWORD_SEQ_I_TWB, false, 2, 3, &state);
	TEST_CHECK(context, out.next == 0x101 && state.depth == 2 &&
	    state.counter == 2, "TWB, R != 0, fail: top, R - 1");
}

/*
 * The stack's edges [IDT410 pp. 3, 5; SEQSCH sheets 21-22]: a push at
 * depth 33 overwrites the top and asserts FULL, as does the push that
 * reaches 33; a pop at depth 0 leaves it empty; CRTN, RFCT, LOOP and TWB
 * going to the top of an empty stack report it.
 */
static void
test_2910_stack_edges(test_context_t *context)
{
	seq_2910_state_t state;
	seq_2910_out_t out;

	out = run_2910(MICROWORD_SEQ_I_PUSH, false, 33, 5, &state);
	TEST_CHECK(context, state.depth == 33 && state.stack[32] == 0x11 &&
	    state.stack[31] == 0x100 + 31 && out.stack_full,
	    "a push onto 33 entries overwrites the top and is full");
	out = run_2910(MICROWORD_SEQ_I_PUSH, false, 32, 5, &state);
	TEST_CHECK(context, state.depth == 33 && out.stack_full,
	    "the push that leaves 33 entries is full");
	out = run_2910(MICROWORD_SEQ_I_PUSH, false, 31, 5, &state);
	TEST_CHECK(context, state.depth == 32 && !out.stack_full,
	    "a push that leaves 32 entries is not full");
	out = run_2910(MICROWORD_SEQ_I_LOOP, true, 0, 5, &state);
	TEST_CHECK(context, state.depth == 0 && !out.empty_top &&
	    out.next == 0x11, "a pop at depth 0 leaves the stack empty");

	out = run_2910(MICROWORD_SEQ_I_CRTN, true, 0, 5, &state);
	TEST_CHECK(context, out.empty_top, "CRTN to an empty top");
	out = run_2910(MICROWORD_SEQ_I_RFCT, false, 0, 5, &state);
	TEST_CHECK(context, out.empty_top, "RFCT to an empty top");
	out = run_2910(MICROWORD_SEQ_I_LOOP, false, 0, 5, &state);
	TEST_CHECK(context, out.empty_top, "LOOP to an empty top");
	out = run_2910(MICROWORD_SEQ_I_TWB, false, 0, 5, &state);
	TEST_CHECK(context, out.empty_top, "TWB to an empty top");
	out = run_2910(MICROWORD_SEQ_I_RFCT, false, 0, 0, &state);
	TEST_CHECK(context, !out.empty_top,
	    "RFCT at R = 0 pops without using the top");
}

/*
 * Each branch condition and INVT-BR [companion 2.2, 2.3]: code 0 is
 * false; condition 14 reads UCSR0 bit 29 or bit 30 by time-sharing bit 2
 * [companion 2.10]; the I/O ready line of 4 and 11 reads 1 on every
 * machine (inference io-ready-always); 12 and 13 stop with
 * ram-end-undefined after a word that did not shift.
 */
static void
test_branch_conditions(test_context_t *context)
{
	cm2_seq_lines_t lines;
	seq_core_t core;
	seq_test_t test;

	bzero(&core, sizeof(core));
	bzero(&lines, sizeof(lines));
	test = seq_branch_test(&core, &lines, MICROWORD_BR_CNTL_NOP, false);
	TEST_CHECK(context, !test.passes && !test.stops, "condition 0 fails");
	test = seq_branch_test(&core, &lines, MICROWORD_BR_CNTL_NOP, true);
	TEST_CHECK(context, test.passes, "condition 0 inverted passes");

	core.saved_global = true;
	core.sr = 0x80000000;
	core.ififo_head_full = true;
	core.status.zero = true;
	lines.ofifo_half = true;
	TEST_CHECK(context, seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_SAVED_GLOBAL, false).passes, "condition 1");
	TEST_CHECK(context, seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_SR31, false).passes, "condition 2: SR bit 31");
	TEST_CHECK(context, !seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_SR0, false).passes, "condition 3: SR bit 0");
	TEST_CHECK(context, seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_IFOR, false).passes, "condition 5: IFOR");
	TEST_CHECK(context, seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_NOT_OFIR, false).passes,
	    "condition 6: output half full");
	TEST_CHECK(context, !seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_OF_EMPTY, false).passes,
	    "condition 7: output empty");
	TEST_CHECK(context, seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_ADDR_ZERO, false).passes, "condition 8");
	TEST_CHECK(context, !seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_ADDR_ZERO, true).passes, "condition 8 inverted");
	TEST_CHECK(context, !seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_ADDR_CO, false).passes, "condition 9");
	TEST_CHECK(context, !seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_ADDR_NEG, false).passes, "condition 10");

	test = seq_branch_test(&core, &lines, MICROWORD_BR_CNTL_IO_READY,
	    false);
	TEST_CHECK(context, !test.stops && test.passes,
	    "condition 4: the I/O ready line reads 1");
	test = seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_IFOR_AND_NOT_IO_READY, false);
	TEST_CHECK(context, !test.stops && !test.passes,
	    "condition 11: IFOR and not ready is 0 with IFOR set");
	core.ififo_head_full = false;
	test = seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_IFOR_AND_NOT_IO_READY, true);
	TEST_CHECK(context, !test.stops && test.passes,
	    "condition 11 inverted passes with IFOR clear");
	core.ififo_head_full = true;
	test = seq_branch_test(&core, &lines, MICROWORD_BR_CNTL_RAM0, false);
	TEST_CHECK(context, test.stops &&
	    test.stop == CM2_SEQ_STOP_RAM_END_UNDEFINED,
	    "condition 13 after no shift stops");
	core.status.ram_ends_valid = true;
	core.status.ram31 = true;
	TEST_CHECK(context, seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_RAM31, false).passes &&
	    !seq_branch_test(&core, &lines, MICROWORD_BR_CNTL_RAM0,
	    false).passes, "conditions 12 and 13 after a shift");

	core.ucsr0_written = SEQ_UCSR0_HOST_TS_LOOP;
	core.time_share = 0;
	TEST_CHECK(context, seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_TS_HOST_TO_MICRO, false).passes,
	    "condition 14 reads bit 29 while time-sharing bit 2 is 0");
	core.time_share = 4;
	TEST_CHECK(context, !seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_TS_HOST_TO_MICRO, false).passes,
	    "condition 14 reads bit 30 while time-sharing bit 2 is 1");
	core.ucsr0_written = SEQ_UCSR0_HOST_TS_SUSPEND;
	TEST_CHECK(context, seq_branch_test(&core, &lines,
	    MICROWORD_BR_CNTL_TS_HOST_TO_MICRO, false).passes,
	    "condition 14: bit 30");
}

/*
 * MADDR's lines for codes 0 to 2, with walking ones and walking zeros,
 * against the per-line table of manual 5.3 (the source bit each line
 * carries under each code), and the cold-boot probe addresses under
 * code 2 [manual 16.4].
 */
static void
test_maddr_lines(test_context_t *context)
{
	/* source[code][line]: the bit of p on that line. */
	static const int source[3][20] = {
		{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
		    17, 18, 19 },
		{ 0, 1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14, 15, 16, 8,
		    17, 9, 19 },
		{ 0, 1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14, 15, 16, 17, 8,
		    18, 9, 19 },
	};

	for (uint32_t code = 0; code < 3; code++) {
		for (int bit = 0; bit < 20; bit++) {
			for (int zeros = 0; zeros < 2; zeros++) {
				uint32_t p = UINT32_C(1) << bit;
				uint32_t want = 0;

				if (zeros)
					p = ~p & 0xfffff;
				for (int line = 0; line < 20; line++) {
					if (((p >> source[code][line]) & 1) != 0)
						want |= UINT32_C(1) << line;
				}
				TEST_CHECK(context, seq_maddr_lines(p, code) ==
				    want, "code %u p 0x%05x: lines 0x%05x, "
				    "expected 0x%05x", code, p,
				    seq_maddr_lines(p, code), want);
			}
		}
	}
	TEST_CHECK(context, seq_maddr_lines(0xe0000, 2) == 0xa8000 &&
	    seq_maddr_lines(0x60000, 2) == 0x28000 &&
	    seq_maddr_lines(0x20000, 2) == 0x08000,
	    "the probe's three addresses under the 1-Mbit code");
	TEST_CHECK(context, seq_maddr_rows_differ(0, 1u << 8) &&
	    seq_maddr_rows_differ(0, 1u << 17) &&
	    seq_maddr_rows_differ(0, 1u << 19) &&
	    !seq_maddr_rows_differ(0, 0xff) &&
	    !seq_maddr_rows_differ(0, 1u << 16) &&
	    !seq_maddr_rows_differ(0, 1u << 18),
	    "rows on lines 8-15, 17 and 19 [manual 5.3]");
}

/*
 * The bounds checkers on each side of each bound: both bounds of both
 * windows are inclusive, and the comparison takes address bits 19:4, so
 * a bound admits its whole 16-address block [rev-4-uwdefs, LD MADDR;
 * manual 5.6; research survey 38]. The windows are 0x10-0x20 and
 * 0x40-0x60 in units of 16; each v is tried at the first and the last
 * address of its block, and once with output bits above 19 set, which
 * the checkers do not see.
 */
static void
test_bounds(test_context_t *context)
{
	static const uint16_t bound[4] = { 0x10, 0x20, 0x40, 0x60 };
	/* ORed onto v << 4: the block's first and last address, high bits. */
	static const uint32_t extra_bits[] = { 0x0, 0xf, 0xfff00007 };
	static const struct {
		uint32_t	v;
		uint32_t	latch;
	} table[] = {
		{ 0x00, SEQ_UCSR1_BELOW },
		{ 0x0f, SEQ_UCSR1_BELOW },
		{ 0x10, 0 },
		{ 0x1f, 0 },
		{ 0x20, 0 },
		{ 0x21, SEQ_UCSR1_BETWEEN },
		{ 0x3f, SEQ_UCSR1_BETWEEN },
		{ 0x40, 0 },
		{ 0x5f, 0 },
		{ 0x60, 0 },
		{ 0x61, SEQ_UCSR1_ABOVE },
		{ 0xffff, SEQ_UCSR1_ABOVE },
	};

	for (size_t i = 0; i < CM2_NITEMS(table); i++) {
		for (size_t j = 0; j < CM2_NITEMS(extra_bits); j++) {
			uint32_t output = (table[i].v << 4) | extra_bits[j];
			seq_bounds_t b = seq_bounds_check(output, bound);

			TEST_CHECK(context, b.error == (table[i].latch != 0) &&
			    b.latch == table[i].latch,
			    "output 0x%08x: error %d latch 0x%x", output,
			    b.error, b.latch);
		}
	}
}

/*
 * Windows out of order, as they are while a program reloads the bound
 * registers one at a time. The drawing forms each error from its own
 * comparisons: below when v < ul, above when v > sh, between when
 * uh < v < sl, each latched on its own [SEQSCH sheet 30; companion 2.8;
 * research survey 38]. So an address inside one window can still latch
 * an error, and one address can latch two.
 */
static void
test_bounds_unordered(test_context_t *context)
{
	static const struct {
		uint16_t	bound[4];	/* ul, uh, sl, sh */
		uint32_t	v;
		uint32_t	latch;
	} table[] = {
		/* In the user window, above a scratch window below it. */
		{ { 0x10, 0x20, 0x05, 0x08 }, 0x15, SEQ_UCSR1_ABOVE },
		/* In the scratch window, below a user window above it. */
		{ { 0x40, 0x60, 0x10, 0x20 }, 0x15, SEQ_UCSR1_BELOW },
		/* Below the user window and above the scratch window. */
		{ { 0x10, 0x20, 0x00, 0x08 }, 0x09,
		    SEQ_UCSR1_BELOW | SEQ_UCSR1_ABOVE },
		/* The user window loaded, the scratch window still zero. */
		{ { 0x00, 0x60, 0x00, 0x00 }, 0x30, SEQ_UCSR1_ABOVE },
		{ { 0x00, 0x60, 0x00, 0x00 }, 0x00, 0 },
		/* Overlapping windows: nothing between them. */
		{ { 0x10, 0x40, 0x20, 0x60 }, 0x30, 0 },
		{ { 0x10, 0x40, 0x20, 0x60 }, 0x61, SEQ_UCSR1_ABOVE },
	};

	for (size_t i = 0; i < CM2_NITEMS(table); i++) {
		uint32_t output = table[i].v << 4;
		seq_bounds_t b = seq_bounds_check(output, table[i].bound);

		TEST_CHECK(context, b.error == (table[i].latch != 0) &&
		    b.latch == table[i].latch,
		    "windows 0x%x-0x%x, 0x%x-0x%x, v 0x%x: error %d latch "
		    "0x%x, expected 0x%x", table[i].bound[0], table[i].bound[1],
		    table[i].bound[2], table[i].bound[3], table[i].v, b.error,
		    b.latch, table[i].latch);
	}
}

/* The bound registers as LD-MADDR loads them from 20-bit addresses. */
static void
set_bounds(uint16_t bound[4], uint32_t user_low, uint32_t user_high,
    uint32_t scratch_low, uint32_t scratch_high)
{
	bound[0] = (uint16_t)((user_low >> 4) & 0xffffu);
	bound[1] = (uint16_t)((user_high >> 4) & 0xffffu);
	bound[2] = (uint16_t)((scratch_low >> 4) & 0xffffu);
	bound[3] = (uint16_t)((scratch_high >> 4) & 0xffffu);
}

/*
 * TMC's 1991 MADDR diagnostic expects inclusive bounds at block
 * granularity. Its two edge tests, as their compiled host code sets the
 * windows and reads status bits 7 and 9 [ARC61 tape 2, cm-optional
 * diagnostics/microcontroller/f6100/uc-maddr.sbin4,
 * TEST-UC-MADDR-HI-BOUND and TEST-UC-MADDR-LO-BOUND, static analysis;
 * research survey 38]:
 * - user window 0 to 0, scratch window 0 to B, for B each power of 2
 *   from 16 to 2^19: address B + 15 is legal, B + 16 above the scratch
 *   window;
 * - every bound opened to 0 to 0xFFFFF, then the scratch lower bound
 *   0xFFFFF: address 0xFFFF0 is legal; then the user lower bound B:
 *   B is legal, B - 1 below the user window.
 * Under exclusive upper bounds the first and the second case would latch
 * the above-window error. The tests probe the scratch window's upper
 * bound and the user window's lower bound only. These are the probes
 * alone: the diagnostic as a whole still fails under the model, whose
 * checked bound loads compare against the bounds they replace (reading
 * seq-bounds-model; research survey 38, finding 6).
 */
static void
test_bounds_tmc_diagnostic(test_context_t *context)
{
	uint16_t bound[4];
	seq_bounds_t b;

	for (uint32_t edge = 16; edge < (1u << 20); edge <<= 1) {
		set_bounds(bound, 0, 0, 0, edge);
		b = seq_bounds_check(edge + 15, bound);
		TEST_CHECK(context, !b.error, "scratch upper bound 0x%05x: "
		    "0x%05x latched 0x%x", edge, edge + 15, b.latch);
		b = seq_bounds_check(edge + 16, bound);
		TEST_CHECK(context, b.latch == SEQ_UCSR1_ABOVE,
		    "scratch upper bound 0x%05x: 0x%05x latched 0x%x", edge,
		    edge + 16, b.latch);
	}

	set_bounds(bound, 0, 0xfffff, 0xfffff, 0xfffff);
	b = seq_bounds_check(0xffff0, bound);
	TEST_CHECK(context, !b.error, "both upper bounds 0xFFFFF: 0xFFFF0 "
	    "latched 0x%x", b.latch);
	for (uint32_t edge = 16; edge < (1u << 20); edge <<= 1) {
		set_bounds(bound, edge, 0xfffff, 0xfffff, 0xfffff);
		b = seq_bounds_check(edge, bound);
		TEST_CHECK(context, !b.error, "user lower bound 0x%05x: "
		    "latched 0x%x", edge, b.latch);
		b = seq_bounds_check(edge - 1, bound);
		TEST_CHECK(context, b.latch == SEQ_UCSR1_BELOW,
		    "user lower bound 0x%05x: 0x%05x latched 0x%x", edge,
		    edge - 1, b.latch);
	}
}

/*
 * Cold boot's windows after its memory probe, user 0 to 0x600 and
 * scratch 0x600 to PML - 1, for each memory size PML (manual 16.4): its
 * memory check moves from 0x600 up to PML - 2, which lies in the block
 * of the scratch upper bound, so every address it reaches is legal, and
 * so is PML - 1; PML itself, where memory ends, is above the window
 * [research survey 36, finding 7; research survey 38].
 */
static void
test_bounds_cold_boot(test_context_t *context)
{
	static const uint32_t pml[] = { 0x10000, 0x40000, 0x100000 };
	uint16_t bound[4];
	seq_bounds_t b;

	for (size_t i = 0; i < CM2_NITEMS(pml); i++) {
		uint32_t legal[] = { 0x600, 0x60f, pml[i] - 2, pml[i] - 1 };

		set_bounds(bound, 0, 0x600, 0x600, pml[i] - 1);
		for (size_t j = 0; j < CM2_NITEMS(legal); j++) {
			b = seq_bounds_check(legal[j], bound);
			TEST_CHECK(context, !b.error,
			    "PML 0x%x: 0x%05x latched 0x%x", pml[i], legal[j],
			    b.latch);
		}
		if (pml[i] < (1u << 20)) {
			b = seq_bounds_check(pml[i], bound);
			TEST_CHECK(context, b.latch == SEQ_UCSR1_ABOVE,
			    "PML 0x%x: PML latched 0x%x", pml[i], b.latch);
		}
	}
}

/*
 * The FIFO rings: every accepted word comes out once, in order, across
 * the ring's wrap; a peek at an offset from the oldest word reads it
 * without moving anything, and a peek past the newest gives nothing; a
 * full ring refuses a push and an empty one a pop, changing nothing.
 */
static void
test_fifo_ring(test_context_t *context)
{
	seq_fifo_t *fifo;
	cm2_seq_word_t word, out, peeked;
	uint32_t next_in = 0, next_out = 0;

	fifo = seq_fifo_create();
	if (!TEST_REQUIRE(context, fifo != NULL, "allocate a ring"))
		return;
	seq_fifo_clear(fifo);
	TEST_CHECK(context, !seq_fifo_pop(fifo, &out) &&
	    !seq_fifo_peek(fifo, 0, &out), "an empty FIFO gives nothing");
	for (int round = 0; round < 3; round++) {
		while (seq_fifo_count(fifo) < SEQ_FIFO_DEPTH) {
			word.data = next_in++;
			word.parity_ok = (word.data % 3) != 0;
			TEST_REQUIRE(context, seq_fifo_push(fifo, &word),
			    "push below 512");
		}
		word.data = 0xdead;
		TEST_CHECK(context, !seq_fifo_push(fifo, &word) &&
		    seq_fifo_count(fifo) == SEQ_FIFO_DEPTH,
		    "a full FIFO refuses a push");
		TEST_CHECK(context, seq_fifo_peek(fifo, SEQ_FIFO_DEPTH - 1,
		    &peeked) && peeked.data == next_in - 1 &&
		    !seq_fifo_peek(fifo, SEQ_FIFO_DEPTH, &peeked) &&
		    seq_fifo_count(fifo) == SEQ_FIFO_DEPTH,
		    "a peek reads the newest word and nothing past it");
		for (int i = 0; i < 300; i++) {
			TEST_REQUIRE(context, seq_fifo_peek(fifo, 0, &peeked),
			    "peek of a nonempty FIFO");
			TEST_REQUIRE(context, seq_fifo_pop(fifo, &out),
			    "pop of a nonempty FIFO");
			TEST_CHECK(context, peeked.data == out.data &&
			    peeked.parity_ok == out.parity_ok,
			    "the peek read the word the pop takes");
			TEST_CHECK(context, out.data == next_out &&
			    out.parity_ok == ((next_out % 3) != 0),
			    "word %u in order with its flag", next_out);
			next_out++;
		}
	}
	seq_fifo_destroy(fifo);
}

/* The tag the output ring test gives word n: every value 0 to 3. */
static uint8_t
ring_quarter(uint32_t n)
{
	return ((uint8_t)((n * 7 + n / 5) & 3));
}

/*
 * The output ring keeps each word's quarter tag with the word: every
 * accepted word comes out once, in order, with its flag and its tag,
 * across the ring's wrap past slot 511; a peek reads a word and its tag
 * without moving anything; a full ring refuses a push and an empty one a
 * pop; a clear empties it.
 */
static void
test_ofifo_ring(test_context_t *context)
{
	uint32_t next_in = 0, next_out = 0, misplaced = 0;
	seq_ofifo_word_t word, out, peeked;
	seq_ofifo_t *ofifo;

	ofifo = seq_ofifo_create();
	if (!TEST_REQUIRE(context, ofifo != NULL, "allocate an output ring"))
		return;
	TEST_CHECK(context, seq_ofifo_count(ofifo) == 0 &&
	    !seq_ofifo_pop(ofifo, &out) && !seq_ofifo_peek(ofifo, 0, &out),
	    "a fresh output ring is empty");
	for (int round = 0; round < 3; round++) {
		while (seq_ofifo_count(ofifo) < SEQ_FIFO_DEPTH) {
			word.data = next_in;
			word.parity_ok = (next_in % 3) != 0;
			word.quarter = ring_quarter(next_in);
			next_in++;
			TEST_REQUIRE(context, seq_ofifo_push(ofifo, &word),
			    "push below 512");
		}
		word.quarter = 3;
		TEST_CHECK(context, !seq_ofifo_push(ofifo, &word) &&
		    seq_ofifo_count(ofifo) == SEQ_FIFO_DEPTH,
		    "a full output ring refuses a push");
		TEST_CHECK(context, seq_ofifo_peek(ofifo, SEQ_FIFO_DEPTH - 1,
		    &peeked) && peeked.data == next_in - 1 &&
		    peeked.quarter == ring_quarter(next_in - 1) &&
		    !seq_ofifo_peek(ofifo, SEQ_FIFO_DEPTH, &peeked),
		    "a peek reads the newest word with its tag, and nothing "
		    "past it");
		for (int i = 0; i < 300; i++) {
			if (!seq_ofifo_peek(ofifo, 0, &peeked) ||
			    !seq_ofifo_pop(ofifo, &out) ||
			    peeked.data != out.data ||
			    peeked.quarter != out.quarter ||
			    out.data != next_out ||
			    out.parity_ok != ((next_out % 3) != 0) ||
			    out.quarter != ring_quarter(next_out))
				misplaced++;
			next_out++;
		}
	}
	TEST_CHECK(context, misplaced == 0, "%u words left the ring out of "
	    "order or without their flag or tag", misplaced);
	seq_ofifo_clear(ofifo);
	TEST_CHECK(context, seq_ofifo_count(ofifo) == 0 &&
	    !seq_ofifo_peek(ofifo, 0, &out), "a clear empties the ring");
	seq_ofifo_destroy(ofifo);
}

static void
push_tagged(void *argument)
{
	const uint8_t *quarter = argument;
	seq_ofifo_word_t word = { .data = 1, .parity_ok = true,
	    .quarter = *quarter };
	seq_ofifo_t *ofifo = seq_ofifo_create();

	if (ofifo != NULL)
		(void)seq_ofifo_push(ofifo, &word);
}

/*
 * Whether pushing a word tagged quarter into an empty output ring stops
 * through cm2_fatal(), in a child process.
 */
static bool
ofifo_push_aborts(uint8_t quarter)
{
	return (test_child_aborts(push_tagged, &quarter));
}

/*
 * The output ring's one way in admits quarters alone: a tag of 4 stops
 * through cm2_fatal(), a tag of 3 goes in.
 */
static void
test_ofifo_quarter_range(test_context_t *context)
{
	TEST_CHECK(context, ofifo_push_aborts(4), "a word tagged 4 enters "
	    "the output ring");
	TEST_CHECK(context, !ofifo_push_aborts(3), "a word tagged 3 stops "
	    "the push");
}

/*
 * The quarter tag is the section, modulo 4, of a chip select's chip or
 * board in sections of 2^shift chips (manual 5.8): chips at each
 * section's edges in sections of 512 and 1,024 chips, a board's register
 * (bit 12 set) beside its first chip's section, the top of the 13-bit
 * register, and the 64-chip sections of the sequencer tests' array.
 */
static void
test_quarter_tag(test_context_t *context)
{
	static const struct {
		uint16_t	chip_select;
		uint8_t		shift;
		uint8_t		tag;
	} cases[] = {
		{ 0, 9, 0 }, { 511, 9, 0 }, { 512, 9, 1 },
		{ 1535, 9, 2 }, { 2047, 9, 3 }, { 2048, 9, 0 },
		{ 0, 10, 0 }, { 1023, 10, 0 }, { 1024, 10, 1 },
		{ 3072, 10, 3 }, { 4095, 10, 3 },
		/* board b's register r: 0x1000 | 32b | r */
		{ 0x1000, 10, 0 }, { 0x1000 | 32 * 32 | 31, 10, 1 },
		{ 0x1000 | 127 * 32, 10, 3 }, { 0x1000 | 16 * 32, 9, 1 },
		{ 0x1000 | 63 * 32 | 5, 9, 3 },
		{ 0x1fff, 9, 3 }, { 0x1fff, 10, 3 },
		{ 63, 6, 0 }, { 64, 6, 1 }, { 255, 6, 3 }, { 256, 6, 0 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++)
		TEST_CHECK(context, seq_quarter_tag(cases[i].chip_select,
		    cases[i].shift) == cases[i].tag, "chip select 0x%x in "
		    "sections of 2^%u chips: tag %u, expected %u",
		    cases[i].chip_select, (unsigned int)cases[i].shift,
		    seq_quarter_tag(cases[i].chip_select, cases[i].shift),
		    cases[i].tag);
}

/* Lines of a core with given chip counts, holding register and reset. */
static cm2_seq_lines_t
lines_of(uint32_t ififo, uint32_t ofifo, bool head_full, bool reset)
{
	cm2_seq_lines_t lines;
	seq_core_t core;

	bzero(&core, sizeof(core));
	core.ififo_head_full = head_full;
	if (reset)
		core.ucsr0_written = SEQ_UCSR0_RESET;
	seq_lines_form(&core, ififo, ofifo, &lines);
	return (lines);
}

/*
 * The lines at 255, 256, 257, 511 and 512 words [manual 10.2; IDT7201
 * p. 4], capacity 0 in reset, and the provenance: IFIFO_READY exactly at
 * 256 to 511 words, IFIFO_EMPTY exactly while the chips are empty and the
 * holding register full, IFIFO_CAPACITY while the register is full. The
 * input FIFO is empty when its chips are, whatever the holding register
 * holds, and its capacity never counts the register's place, as TMC's
 * 1991 FIFO test reads them (research survey 31, finding 2).
 */
static void
test_lines(test_context_t *context)
{
	static const uint32_t counts[] = { 0, 255, 256, 257, 511, 512 };
	cm2_seq_lines_t l;

	for (size_t i = 0; i < CM2_NITEMS(counts); i++) {
		uint32_t n = counts[i];

		l = lines_of(n, n, false, false);
		TEST_CHECK(context, l.ififo_capacity == 512 - n &&
		    l.ififo_full == (n == 512) && l.ififo_half == (n > 256) &&
		    l.ififo_ready == (n <= 256) && l.ififo_empty == (n == 0),
		    "input lines at %u words", n);
		TEST_CHECK(context, l.ofifo_words == n &&
		    l.ofifo_full == (n == 512) && l.ofifo_half == (n > 256) &&
		    l.ofifo_empty == (n == 0) && l.ofifo_ready == (n > 0),
		    "output lines at %u words", n);
		TEST_CHECK(context, ((l.prov.ififo_ready &
		    CM2_SEQ_PROV_IFIFO_READY) != 0) == (n >= 256 && n <= 511),
		    "IFIFO_READY at %u words", n);
		TEST_CHECK(context, l.prov.ififo_capacity == 0 &&
		    l.prov.ififo_empty == 0 && l.prov.ififo_half == 0 &&
		    l.prov.ififo_full == 0 && l.prov.ofifo_words == 0 &&
		    l.prov.ofifo_empty == 0 && l.prov.ofifo_ready == 0 &&
		    l.prov.ofifo_half == 0 && l.prov.ofifo_full == 0 &&
		    l.prov.exception == 0, "only ififo_ready carries a "
		    "reading at %u words", n);
	}
	l = lines_of(0, 0, true, false);
	TEST_CHECK(context, l.ififo_empty && l.ififo_capacity == 512 &&
	    (l.prov.ififo_empty & CM2_SEQ_PROV_IFIFO_EMPTY) != 0 &&
	    (l.prov.ififo_capacity & CM2_SEQ_PROV_IFIFO_CAPACITY) != 0,
	    "empty chips and a full holding register: empty, capacity 512");
	l = lines_of(1, 0, true, false);
	TEST_CHECK(context, !l.ififo_empty && l.ififo_capacity == 511 &&
	    (l.prov.ififo_empty & CM2_SEQ_PROV_IFIFO_EMPTY) == 0,
	    "IFIFO_EMPTY only while the chips are empty");
	l = lines_of(512, 0, true, false);
	TEST_CHECK(context, l.ififo_full && l.ififo_capacity == 0,
	    "full chips and a full holding register: 513 words, capacity 0");
	l = lines_of(3, 0, false, true);
	TEST_CHECK(context, l.ififo_capacity == 0, "capacity 0 in reset");
}

/*
 * Every line of CM2_SEQ_FIFO_LINES made to differ alone is found by
 * cm2_seq_fifo_lines_equal(), with its name and both values.
 */
static void
test_fifo_lines_equal(test_context_t *context)
{
	cm2_seq_lines_t a, b;
	cm2_seq_skew_t skew;

	bzero(&a, sizeof(a));
#define X(type, name)							\
	b = a;								\
	b.name = (type)1;						\
	TEST_CHECK(context, !cm2_seq_fifo_lines_equal(&a, &b, &skew) &&	\
	    strcmp(skew.line, #name) == 0 && skew.first_value == 0 &&	\
	    skew.other_value == 1, "line %s differing alone", #name);
	CM2_SEQ_FIFO_LINES(X)
#undef X
#define PROV(type, name)						\
	b = a;								\
	b.prov.name = 1;						\
	TEST_CHECK(context, cm2_seq_fifo_lines_equal(&a, &b, &skew) &&	\
	    !seq_lines_equal(&a, &b), "the provenance of %s is no FIFO "	\
	    "line but changes the lines", #name);
	CM2_SEQ_FIFO_LINES(PROV)
#undef PROV
	b = a;
	b.prov.exception = 1;
	TEST_CHECK(context, cm2_seq_fifo_lines_equal(&a, &b, &skew) &&
	    !seq_lines_equal(&a, &b),
	    "the exception's provenance changes the lines");
}

/*
 * The composite error under the masks, the group OR and its differs
 * flag, and the exception's provenance, which a latch other than the two
 * parity errors and the forced trap sets [companion 4.7].
 */
static void
test_composite_error(test_context_t *context)
{
	seq_core_t cores[CM2_ARRAY_MAX_SECTIONS];
	cm2_seq_lines_t l;
	bool differs;

	bzero(cores, sizeof(cores));
	cores[1].ucsr1_latched = SEQ_UCSR1_STACK_FULL;
	TEST_CHECK(context, seq_composite_error(&cores[1]),
	    "an unmasked sequencer error is the composite error");
	cores[1].ucsr0_written = SEQ_UCSR0_MASK_SEQ;
	TEST_CHECK(context, !seq_composite_error(&cores[1]),
	    "bit 6 masks the sequencer errors");
	cores[1].ucsr1_latched = SEQ_UCSR1_CM_UPPER;
	TEST_CHECK(context, seq_composite_error(&cores[1]),
	    "bit 6 leaves the CM errors");
	cores[1].ucsr0_written = SEQ_UCSR0_MASK_CM;
	TEST_CHECK(context, !seq_composite_error(&cores[1]),
	    "bit 7 masks the CM errors");

	cores[1].ucsr0_written = 0;
	TEST_CHECK(context, seq_group_error(cores, 0x3, &differs) && differs,
	    "the group OR, members differing");
	TEST_CHECK(context, !seq_group_error(cores, 0x1, &differs) &&
	    !differs, "a group of one without an error");
	cores[0].ucsr1_latched = SEQ_UCSR1_FORCED_TRAP;
	TEST_CHECK(context, seq_group_error(cores, 0x3, &differs) && !differs,
	    "every member in error");

	seq_lines_form(&cores[0], 0, 0, &l);
	TEST_CHECK(context, l.exception &&
	    (l.prov.exception & CM2_SEQ_PROV_EXCEPTION) == 0,
	    "the forced trap's exception carries no reading");
	seq_lines_form(&cores[1], 0, 0, &l);
	TEST_CHECK(context, l.exception &&
	    (l.prov.exception & CM2_SEQ_PROV_EXCEPTION) != 0,
	    "a CM error's exception carries seq-composite-error");
}

/*
 * UCSR0, UCSR1 and register 2 as a host reads them [manual 8.5, 10.2,
 * 10.3]; UCSR0 bit 15 under the reading io-ready-always, register 2
 * under seq-registers-2-3.
 */
static void
test_register_composition(test_context_t *context)
{
	cm2_seq_lines_t l;
	seq_core_t core;
	uint32_t v;

	bzero(&core, sizeof(core));
	core.ucsr0_written = SEQ_UCSR0_RUN | SEQ_UCSR0_MASK_CM |
	    SEQ_UCSR0_HOST_TS_SUSPEND;
	core.breakpoint_held = true;
	core.saved_global = true;
	core.time_share = 6;
	l = lines_of(300, 0, false, false);
	v = seq_ucsr0_compose(&core, &l, true);
	TEST_CHECK(context, v == (SEQ_UCSR0_RUN | SEQ_UCSR0_MASK_CM |
	    SEQ_UCSR0_HOST_TS_SUSPEND | SEQ_UCSR0_BREAKPOINT |
	    SEQ_UCSR0_IFIFO_HALF | SEQ_UCSR0_NEXUS_IFIFO_HALF |
	    SEQ_UCSR0_OFIFO_EMPTY | SEQ_UCSR0_NEXUS_OFIFO_EMPTY |
	    SEQ_UCSR0_SAVED_GLOBAL | SEQ_UCSR0_RECEIVED_GLOBAL |
	    SEQ_UCSR0_IO_READY |
	    (UINT32_C(2) << SEQ_UCSR0_TIME_SHARE_SHIFT)), "UCSR0 0x%08x", v);

	core.ucsr1_latched = SEQ_UCSR1_ABOVE;
	core.ififo_head_full = true;
	v = seq_ucsr1_compose(&core, true);
	TEST_CHECK(context, v == (SEQ_UCSR1_ABOVE | SEQ_UCSR1_COMPOSITE |
	    SEQ_UCSR1_IFOR | SEQ_UCSR1_RESERVED | SEQ_UCSR1_NEXUS_COMPOSITE),
	    "UCSR1 0x%08x", v);

	core.reg2 = 0x5a5;
	v = seq_reg2_compose(&core);
	TEST_CHECK(context, v == 0xfffff5a5u, "register 2 0x%08x", v);
	core.reg2 = 0;
	v = seq_reg2_compose(&core);
	TEST_CHECK(context, v == 0xfffff000u, "register 2 0x%08x: bit 11 "
	    "reads 0, bits 31:12 read 1", v);
}

/*
 * Every stop's value and name, against a table of the test's own:
 * recordings carry the values, so a renumbering or a renaming fails
 * here, and a stop added to the list without an entry here fails the
 * count.
 */
static void
test_stop_names(test_context_t *context)
{
	static const struct {
		cm2_seq_stop_reason_t	 reason;
		int			 value;
		const char		*name;
	} stops[] = {
		{ CM2_SEQ_STOP_UNDEFINED_MICROWORD, 0, "undefined-microword" },
		{ CM2_SEQ_STOP_DIAGNOSTICS_REGISTER, 1,
		    "diagnostics-register" },
		{ CM2_SEQ_STOP_MADDR_CODE_3, 2, "maddr-code-3" },
		{ CM2_SEQ_STOP_STACK_EMPTY, 3, "stack-empty" },
		{ CM2_SEQ_STOP_RAM_END_UNDEFINED, 4, "ram-end-undefined" },
		{ CM2_SEQ_STOP_IO_ABSENT, 5, "io-absent" },
		{ CM2_SEQ_STOP_COUNTER_CONFLICT, 6, "counter-conflict" },
		{ CM2_SEQ_STOP_SHIFT_CONFLICT, 7, "shift-conflict" },
		{ CM2_SEQ_STOP_MONITOR_CONFLICT, 8, "monitor-conflict" },
		{ CM2_SEQ_STOP_DIAGNOSTIC_MODE, 9, "diagnostic-mode" },
		{ CM2_SEQ_STOP_REGISTER_MODE_3, 10, "register-mode-3" },
		{ CM2_SEQ_STOP_CONTROL_STORE_BUSY, 11, "control-store-busy" },
		{ CM2_SEQ_STOP_GANG_SKEW, 12, "gang-skew" },
		{ CM2_SEQ_STOP_UNKNOWN_CONTROL_STORE, 13,
		    "unknown-control-store" },
		{ CM2_SEQ_STOP_BUDGET, 14, "budget" },
		{ CM2_SEQ_STOP_OFIFO_OVERRUN, 15, "ofifo-overrun" },
		{ CM2_SEQ_STOP_PUSH_IN_RESET, 16, "push-in-reset" },
		{ CM2_SEQ_STOP_NVM_ACCESS, 17, "nvm-access" },
	};

	TEST_CHECK(context, CM2_NITEMS(stops) == CM2_SEQ_STOP_COUNT,
	    "%zu stops named here, %d in the list", CM2_NITEMS(stops),
	    (int)CM2_SEQ_STOP_COUNT);
	for (size_t i = 0; i < CM2_NITEMS(stops); i++) {
		TEST_CHECK(context, (int)stops[i].reason == stops[i].value,
		    "stop %s has value %d, not %d", stops[i].name,
		    (int)stops[i].reason, stops[i].value);
		TEST_CHECK(context, strcmp(cm2_seq_stop_name(stops[i].reason),
		    stops[i].name) == 0, "stop %d is named %s, not %s",
		    stops[i].value, cm2_seq_stop_name(stops[i].reason),
		    stops[i].name);
		TEST_CHECK(context, cm2_seq_stop_name_lookup(
		    (uint32_t)stops[i].value) != NULL &&
		    strcmp(cm2_seq_stop_name_lookup((uint32_t)stops[i].value),
		    stops[i].name) == 0, "the lookup names stop %d",
		    stops[i].value);
	}
}

/*
 * A code from outside, such as a recording's END record, that names no
 * stop is a diagnostic, never an abort: the lookup returns NULL for the
 * first code past the list, a large code and the all-ones code.
 */
static void
test_stop_name_lookup_unknown(test_context_t *context)
{
	static const uint32_t unknown[] = {
		CM2_SEQ_STOP_COUNT, CM2_SEQ_STOP_COUNT + 1, 0x7fffffffu,
		0xffffffu, UINT32_MAX,
	};

	for (size_t i = 0; i < CM2_NITEMS(unknown); i++)
		TEST_CHECK(context, cm2_seq_stop_name_lookup(unknown[i]) == NULL,
		    "code 0x%x names no stop", (unsigned int)unknown[i]);
}

/* The parameters the core checks below read: a rev-4 scratch RAM. */
static const seq_params_t check_params = { .cores = 1,
    .scratch_words = 16384 };

/* Whether seq_core_check() passes core. */
static bool
canonical(const seq_core_t *core)
{
	cm2_error_t error = { 0 };

	return (seq_core_check(core, &check_params, &error) == CM2_OK);
}

/*
 * Whether seq_core_check() refuses core, naming path first, or an element
 * of the field path names.
 */
static bool
refused_as(const seq_core_t *core, const char *path)
{
	cm2_error_t error = { 0 };
	size_t length = strlen(path);

	if (seq_core_check(core, &check_params, &error) != CM2_ERR_INVALID)
		return (false);
	return (strncmp(error.message, path, length) == 0 &&
	    (error.message[length] == ' ' || error.message[length] == ':' ||
	    error.message[length] == '['));
}

/*
 * The core's checks: for every integer or enumeration field, a core whose
 * field alone holds a value just beyond its maximum or outside its mask
 * is refused by that field's name, each field found through
 * seq_core_fields[]; the check hooks and relations are refused by name
 * too, and a zero core passes.
 */
static void
test_core_checks(test_context_t *context)
{
	const cm2_schema_field_t *field;
	seq_core_t core;

	for (uint32_t f = 0; f < SEQ_CORE_FIELD_COUNT; f++) {
		field = &seq_core_fields[f];
		if (field->kind != CM2_SCHEMA_UINT &&
		    field->kind != CM2_SCHEMA_ENUM)
			continue;
		if (field->size < sizeof(uint64_t) &&
		    field->maximum >= (UINT64_C(1) << (8 * field->size)) - 1 &&
		    field->mask == field->maximum)
			continue;	/* every stored value is legal */
		bzero(&core, sizeof(core));
		if (field->mask != field->maximum && field->mask != 0)
			schema_set_integer(field, &core, field->count - 1,
			    ~field->mask & ((UINT64_C(1) << (8 * field->size)) -
			    1));
		else
			schema_set_integer(field, &core, field->count - 1,
			    field->maximum + 1);
		TEST_CHECK(context, refused_as(&core, field->name), "%s "
		    "beyond its bounds is refused by its name", field->name);
	}

	bzero(&core, sizeof(core));
	TEST_CHECK(context, canonical(&core),
	    "a zero core is canonical");
	core.stack_depth = 34;
	TEST_CHECK(context, refused_as(&core, "stack_depth"),
	    "a stack depth above 33");
	core.stack_depth = 0;
	core.scratch_counter = 16384;
	TEST_CHECK(context, refused_as(&core, "scratch_counter"),
	    "a counter beyond the RAM");
	core.scratch_counter = 0;
	core.slots_running = 1;
	TEST_CHECK(context, refused_as(&core, "slots_running"),
	    "slots counted on a halted core");
	core.ucsr0_written = SEQ_UCSR0_RUN;
	TEST_CHECK(context, canonical(&core),
	    "slots counted on a running core");
	core.ucsr0_written |= SEQ_UCSR0_CONTINUE;
	TEST_CHECK(context, refused_as(&core, "ucsr0_written"),
	    "a write-only UCSR0 bit kept");
	core.ucsr0_written = SEQ_UCSR0_RUN;
	core.ucsr1_latched = SEQ_UCSR1_NEXUS_COMPOSITE;
	TEST_CHECK(context, refused_as(&core, "ucsr1_latched"),
	    "a composed UCSR1 bit latched");
	core.ucsr1_latched = 0;
	core.page_mode = SEQ_PAGE_MODE_FAULT_NEVER + 1;
	TEST_CHECK(context, refused_as(&core, "page_mode"),
	    "a page mode beyond the three codes");
	core.page_mode = SEQ_PAGE_MODE_NORMAL;
	core.pm_mode = (seq_pm_mode_t)(SEQ_PM_REFRESHES + 1);
	TEST_CHECK(context, refused_as(&core, "pm_mode"),
	    "a monitor mode beyond the five codes");
	core.pm_mode = SEQ_PM_NONE;
	core.pm_next = (seq_pm_next_t)(SEQ_PM_NEXT_FAULT + 1);
	TEST_CHECK(context, refused_as(&core, "pm_next"),
	    "a one-slot count beyond the three codes");
	core.pm_next = SEQ_PM_NEXT_FAULT;
	TEST_CHECK(context, canonical(&core),
	    "a one-slot page-fault count");
	core.pm_next = SEQ_PM_NEXT_NONE;
	core.ofifo_held = (seq_ofifo_held_t)(SEQ_OFIFO_HELD_HIGH + 1);
	TEST_CHECK(context, refused_as(&core, "ofifo_held"),
	    "an output assembly beyond the three states");
	core.ofifo_held = SEQ_OFIFO_HELD_NONE;
	core.status.zero = true;
	core.status.negative = true;
	TEST_CHECK(context, refused_as(&core, "status.negative"),
	    "a result both zero and "
	    "negative");
	core.status.zero = false;
	TEST_CHECK(context, canonical(&core),
	    "a negative result");
	core.status.negative = false;
	core.trap_vector = 3;
	TEST_CHECK(context, refused_as(&core, "trap_vector"),
	    "a vector without a pending trap");
	core.trap_pending = true;
	core.trap_vector = 2;
	TEST_CHECK(context, refused_as(&core, "trap_vector"),
	    "vector 2 is never produced");
	core.trap_vector = 6;
	core.status.ram0 = true;
	TEST_CHECK(context, refused_as(&core, "status.ram0"),
	    "undefined shift ends that are "
	    "not 0");
	core.status.ram0 = false;

	core.trap_address = 0x100;
	TEST_CHECK(context, refused_as(&core, "trap_address"),
	    "a trap address beside a host vector");
	core.trap_vector = 3;
	TEST_CHECK(context, canonical(&core),
	    "a trap address beside vector 3");
	core.trap_pending = false;
	core.trap_vector = 0;
	TEST_CHECK(context, refused_as(&core, "trap_address"),
	    "a trap address without a pending trap");
	core.trap_address = 0;

	core.ucsr0_written = SEQ_UCSR0_RUN | SEQ_UCSR0_RESET_ERROR;
	TEST_CHECK(context, canonical(&core),
	    "RESET ERROR with the latches clear");
	core.ucsr1_latched = SEQ_UCSR1_STACK_FULL;
	TEST_CHECK(context, refused_as(&core, "ucsr1_latched"),
	    "RESET ERROR with a latch set");
	core.ucsr0_written = SEQ_UCSR0_RUN;
	core.ucsr1_latched = 0;

	for (uint8_t request = 1; request < SEQ_TRAP_VECTOR_HOST; request++) {
		core.host_trap = request;
		TEST_CHECK(context, refused_as(&core, "host_trap"),
		    "host trap request %u", request);
	}
	core.host_trap = SEQ_TRAP_VECTOR_HOST;
	TEST_CHECK(context, canonical(&core),
	    "host trap request 4");
	core.host_trap = 0;

	core.reset_word_next = true;
	core.trap_pending = true;
	core.trap_vector = 5;
	TEST_CHECK(context, refused_as(&core, "trap_pending"),
	    "a pending trap beside the reset word");
	core.trap_pending = false;
	core.trap_vector = 0;
	core.trap_enable = true;
	TEST_CHECK(context, refused_as(&core, "trap_enable"),
	    "traps enabled beside the reset word");
	core.trap_enable = false;
	TEST_CHECK(context, canonical(&core),
	    "the reset word pending as reset leaves it");
	core.reset_word_next = false;

	core.ofifo_pending = 0x1234;
	core.ofifo_pending_valid = true;
	core.ofifo_pending_parity_ok = true;
	core.ofifo_pending_quarter = 4;
	TEST_CHECK(context, refused_as(&core, "ofifo_pending_quarter"),
	    "a pending word's tag above 3");
	core.ofifo_pending_quarter = 3;
	TEST_CHECK(context, canonical(&core),
	    "a pending output word and its tag");
	core.ofifo_pending_quarter = 0;
	core.ofifo_held = SEQ_OFIFO_HELD_LOW;
	TEST_CHECK(context, refused_as(&core, "ofifo_held"),
	    "a pending word beside a waiting low half");
	core.ofifo_held = SEQ_OFIFO_HELD_HIGH;
	TEST_CHECK(context, refused_as(&core, "ofifo_held"),
	    "a pending word beside a waiting high half");
	core.ofifo_held = SEQ_OFIFO_HELD_NONE;
	core.ofifo_pending_valid = false;
	core.ofifo_pending_parity_ok = false;
	TEST_CHECK(context, refused_as(&core, "ofifo_pending"),
	    "a word while none is pending");
	core.ofifo_pending = 0;
	core.ofifo_pending_parity_ok = true;
	TEST_CHECK(context, refused_as(&core, "ofifo_pending_parity_ok"),
	    "a parity flag while no word is pending");
	core.ofifo_pending_parity_ok = false;
	core.ofifo_pending_quarter = 1;
	TEST_CHECK(context, refused_as(&core, "ofifo_pending_quarter"),
	    "a tag while no word is pending");
	core.ofifo_pending_quarter = 0;
	TEST_CHECK(context, canonical(&core),
	    "no pending word, all 0");
}

/*
 * Core, under RESET and off its reset image in member alone, is
 * accepted by the core's checks and refused at the end of its restore,
 * by member's name.
 */
static void
check_reset_member(test_context_t *context, const seq_core_t *core,
    const char *member)
{
	seq_form_bytes_t saved = { 0 };
	char expected[64];
	seq_form_t *form;
	seq_fixture_t f;
	cm2_error_t error = { 0 };
	cm2_status_t status;
	bool stopped;

	status = seq_fixture_init(&f, 1, cm2_fastpath_set_default(), &error);
	if (!TEST_REQUIRE_STATUS(context, status, CM2_OK, &error))
		return;
	TEST_CHECK(context, canonical(core), "under RESET, %s off its image: "
	    "the registers alone are refused", member);
	(void)snprintf(expected, sizeof(expected), "core[0].%s = ", member);
	form = seq_form_take(f.seq);
	form->core[0] = *core;
	seq_form_encode(form, &saved);
	status = seq_restore_state(f.seq, &f.machine, saved.bytes,
	    saved.length, &stopped, &error);
	TEST_CHECK(context, status == CM2_ERR_INVALID &&
	    strstr(error.message, expected) != NULL, "under RESET, %s off its "
	    "image: the restore's end said %s", member, error.message);
	seq_form_bytes_free(&saved);
	seq_form_free(form);
	seq_fixture_fini(&f);
}

/*
 * While RESET is set, a core equals its reset image in every member a
 * reset sets, so restore takes no RESET state a run cannot leave: each
 * member of the image changed alone is refused by its name at the
 * restore's end, and a member the reset keeps may hold any value.
 */
static void
test_reset_image(test_context_t *context)
{
	seq_core_t written, image, core;

	bzero(&written, sizeof(written));
	written.ucsr0_written = SEQ_UCSR0_RUN | SEQ_UCSR0_RESET;
	written.ififo_head = 0x5150;
	written.ififo_head_parity_ok = true;
	written.reg[3] = 0x1234;
	written.counter = 7;
	written.pipe_op = 9;
	written.trap_pending = true;
	written.trap_vector = SEQ_TRAP_VECTOR_HOST;
	seq_reset_image(&written, &image);
	TEST_CHECK(context, canonical(&image),
	    "the reset image, with kept values, is canonical");
	TEST_CHECK(context, image.reset_word_next && !image.ififo_head_full &&
	    image.pipe_op == 0 && !image.trap_pending &&
	    image.trap_vector == 0 && image.ififo_head == 0x5150 &&
	    image.reg[3] == 0x1234 && image.counter == 7 &&
	    image.ucsr0_written == written.ucsr0_written,
	    "the image clears what a reset clears and keeps the holding "
	    "register's word, the registers, the counter and UCSR0");

	core = image;
	core.ofifo_lo = 1;
	check_reset_member(context, &core, "ofifo_lo");
	core = image;
	core.ofifo_hi = 1;
	check_reset_member(context, &core, "ofifo_hi");
	core = image;
	core.ofifo_held = SEQ_OFIFO_HELD_LOW;
	check_reset_member(context, &core, "ofifo_held");
	core = image;
	core.ififo_head_full = true;
	check_reset_member(context, &core, "ififo_head_full");
	core = image;
	core.host_trap = SEQ_TRAP_VECTOR_HOST;
	check_reset_member(context, &core, "host_trap");
	core = image;
	core.pipe_op = 1;
	check_reset_member(context, &core, "pipe_op");
	core = image;
	core.breakpoint_held = true;
	check_reset_member(context, &core, "breakpoint_held");
	core = image;
	core.reset_word_next = false;
	check_reset_member(context, &core, "reset_word_next");
	core = image;
	core.reset_word_next = false;
	core.trap_enable = true;
	check_reset_member(context, &core, "trap_enable");

	/* A pending word under RESET breaks a register rule already. */
	core = image;
	core.ofifo_pending_valid = true;
	TEST_CHECK(context, refused_as(&core, "ofifo_pending_valid"),
	    "a pending word under RESET");
}

static const test_case_t cases[] = {
	TEST_CASE(test_alu_functions),
	TEST_CASE(test_alu_destinations),
	TEST_CASE(test_2910_instructions),
	TEST_CASE(test_2910_counter_cases),
	TEST_CASE(test_2910_stack_edges),
	TEST_CASE(test_branch_conditions),
	TEST_CASE(test_maddr_lines),
	TEST_CASE(test_bounds),
	TEST_CASE(test_bounds_unordered),
	TEST_CASE(test_bounds_tmc_diagnostic),
	TEST_CASE(test_bounds_cold_boot),
	TEST_CASE(test_fifo_ring),
	TEST_CASE(test_ofifo_ring),
	TEST_CASE(test_ofifo_quarter_range),
	TEST_CASE(test_quarter_tag),
	TEST_CASE(test_lines),
	TEST_CASE(test_fifo_lines_equal),
	TEST_CASE(test_composite_error),
	TEST_CASE(test_register_composition),
	TEST_CASE(test_stop_names),
	TEST_CASE(test_stop_name_lookup_unknown),
	TEST_CASE(test_core_checks),
	TEST_CASE(test_reset_image),
};

int
main(void)
{
	return (test_main("seq_units", cases, CM2_NITEMS(cases)));
}

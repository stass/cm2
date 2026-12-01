/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer's ALU: two IDT49C402A slices, equivalent to eight AMD
 * 2901s with carry lookahead, computed as one 32-bit step [IDT402 p. 1;
 * companion 2.6].
 *
 * DP-SOURCE picks the operand pair (R, S) from the registers DP-A and
 * DP-B address (A and B), Q, the D bus and zero; DP-ALU computes F from R,
 * S and the carry in DP-CN; DP-DESTINATION says what the register file
 * (always register B) and Q receive and whether the 2901 output is F or
 * the A port [companion 3.4; IDT402 pp. 7-8; AM2901 pp. 5-7].
 */

#include <stdbool.h>
#include <stdint.h>

#include "core/internal.h"
#include "seq/microword.h"
#include "seq/seq_units.h"

/* A 2901 slice is four bits wide; the 32-bit ALU has eight groups. */
#define GROUP_BITS	4
#define GROUPS		8
#define GROUP_MASK	UINT32_C(0xf)
#define SIGN_BIT	UINT32_C(0x80000000)

static void	alu_operands(const microword_t *w, const seq_core_t *core,
		    uint32_t dbus, uint32_t *r, uint32_t *s);
static uint32_t	alu_function(uint8_t function, uint32_t r, uint32_t s,
		    bool cn);
static bool	exnor_group_carry(uint32_t r, uint32_t s, bool cn);
static void	alu_destination(const microword_t *w, const seq_core_t *core,
		    uint32_t dbus, seq_alu_out_t *out);

void
seq_alu(const microword_t *w, const seq_core_t *core, uint32_t dbus,
    seq_alu_out_t *out)
{
	uint32_t r, s;
	bool cn = w->dp_cn != 0;

	alu_operands(w, core, dbus, &r, &s);
	out->f = alu_function(w->dp_alu, r, s, cn);
	alu_destination(w, core, dbus, out);
	out->dbus_used = out->dbus_used || w->dp_source >=
	    MICROWORD_DP_SOURCE_DA;

	/*
	 * The status the next word's conditions read, latched on every
	 * microcode clock: the slices' wired zero outputs, F bit 31 and the
	 * carry [SEQSCH sheet 10; companion 2.3]. The shift ends are set by
	 * alu_destination().
	 */
	out->status.zero = out->f == 0;
	out->status.negative = (out->f & SIGN_BIT) != 0;
	out->status.carry = seq_alu_carry(w->dp_alu, r, s, cn);
	out->status.carry_from_logic = seq_alu_is_logic(w->dp_alu);
}

bool
seq_alu_is_logic(uint8_t function)
{
	return (function >= MICROWORD_DP_ALU_OR);
}

/*
 * The carry out. For ADD, SUBR and SUBS it is the carry out of the 33-bit
 * sum the function forms [IDT402 p. 8]. For the logic functions the 2901
 * drives its carry from the same generate and propagate terms its add
 * uses, by the equations of the data sheet's figure 9, and the 32-bit ALU
 * chains the eight groups' carries by lookahead, as the slices combine
 * them [AM2901 p. 5-8]. That the 49C402A composes the groups this way is
 * the reading seq-alu-logic-carry. Per group, with Pi = Ri | Si and
 * Gi = Ri & Si:
 *
 * - OR: the group propagates and generates when some Pi is 0, so the
 *   carry is Cn or some bit where R | S is 0;
 * - AND: the group propagates and generates when some Gi is 1, so the
 *   carry is Cn or some bit where R & S is 1; NOTRS is AND with R
 *   inverted;
 * - EXNOR: the figure's terms, which chain from group to group
 *   (exnor_group_carry()); EXOR is EXNOR with R inverted.
 */
bool
seq_alu_carry(uint8_t function, uint32_t r, uint32_t s, bool cn)
{
	uint64_t sum;

	switch (function) {
	case MICROWORD_DP_ALU_ADD:
		sum = (uint64_t)r + s + (cn ? 1 : 0);
		break;
	case MICROWORD_DP_ALU_SUBR:
		sum = (uint64_t)s + (uint32_t)~r + (cn ? 1 : 0);
		break;
	case MICROWORD_DP_ALU_SUBS:
		sum = (uint64_t)r + (uint32_t)~s + (cn ? 1 : 0);
		break;
	case MICROWORD_DP_ALU_OR:
		return (cn || (r | s) != UINT32_MAX);
	case MICROWORD_DP_ALU_AND:
		return (cn || (r & s) != 0);
	case MICROWORD_DP_ALU_NOTRS:
		return (cn || (~r & s) != 0);
	case MICROWORD_DP_ALU_EXOR:
		return (exnor_group_carry(~r, s, cn));
	case MICROWORD_DP_ALU_EXNOR:
		return (exnor_group_carry(r, s, cn));
	default:
		cm2_fatal("DP-ALU code %u out of range", (unsigned int)function);
	}
	return ((sum >> 32) != 0);
}

/*
 * EXNOR's carry by the 2901's figure 9, group by group. A group's
 * propagate output P-bar is G3 + G2 + G1 + G0 and its generate output
 * G-bar is G3 + P3G2 + P3P2G1 + P3P2P1P0, both active low, so the group
 * passes a carry when no bit generates and produces one when G-bar is
 * false. The lookahead carries the result into the next group.
 */
static bool
exnor_group_carry(uint32_t r, uint32_t s, bool cn)
{
	bool carry = cn;

	for (int group = 0; group < GROUPS; group++) {
		uint32_t shift = (uint32_t)(group * GROUP_BITS);
		uint32_t p = ((r | s) >> shift) & GROUP_MASK;
		uint32_t g = ((r & s) >> shift) & GROUP_MASK;
		bool p0 = (p & 1) != 0, p1 = (p & 2) != 0;
		bool p2 = (p & 4) != 0, p3 = (p & 8) != 0;
		bool g1 = (g & 2) != 0, g2 = (g & 4) != 0, g3 = (g & 8) != 0;
		bool g_bar = g3 || (p3 && g2) || (p3 && p2 && g1) ||
		    (p3 && p2 && p1 && p0);
		bool p_bar = g != 0;

		carry = !g_bar || (!p_bar && carry);
	}
	return (carry);
}

/* (R, S) by DP-SOURCE [companion 3.4; AM2901 p. 5-7]. */
static void
alu_operands(const microword_t *w, const seq_core_t *core, uint32_t dbus,
    uint32_t *r, uint32_t *s)
{
	uint32_t a = core->reg[w->dp_a % SEQ_REGISTERS];
	uint32_t b = core->reg[w->dp_b % SEQ_REGISTERS];

	switch (w->dp_source) {
	case MICROWORD_DP_SOURCE_AQ:
		*r = a;
		*s = core->q;
		break;
	case MICROWORD_DP_SOURCE_AB:
		*r = a;
		*s = b;
		break;
	case MICROWORD_DP_SOURCE_ZQ:
		*r = 0;
		*s = core->q;
		break;
	case MICROWORD_DP_SOURCE_ZB:
		*r = 0;
		*s = b;
		break;
	case MICROWORD_DP_SOURCE_ZA:
		*r = 0;
		*s = a;
		break;
	case MICROWORD_DP_SOURCE_DA:
		*r = dbus;
		*s = a;
		break;
	case MICROWORD_DP_SOURCE_DQ:
		*r = dbus;
		*s = core->q;
		break;
	case MICROWORD_DP_SOURCE_DZ:
		*r = dbus;
		*s = 0;
		break;
	default:
		cm2_fatal("DP-SOURCE code %u out of range",
		    (unsigned int)w->dp_source);
	}
}

/* F by DP-ALU [companion 3.4; IDT402 p. 8]; F is the low 32 bits. */
static uint32_t
alu_function(uint8_t function, uint32_t r, uint32_t s, bool cn)
{
	uint32_t carry_in = cn ? 1 : 0;

	switch (function) {
	case MICROWORD_DP_ALU_ADD:
		return (r + s + carry_in);
	case MICROWORD_DP_ALU_SUBR:
		return (s + ~r + carry_in);
	case MICROWORD_DP_ALU_SUBS:
		return (r + ~s + carry_in);
	case MICROWORD_DP_ALU_OR:
		return (r | s);
	case MICROWORD_DP_ALU_AND:
		return (r & s);
	case MICROWORD_DP_ALU_NOTRS:
		return (~r & s);
	case MICROWORD_DP_ALU_EXOR:
		return (r ^ s);
	case MICROWORD_DP_ALU_EXNOR:
		return (~(r ^ s));
	default:
		cm2_fatal("DP-ALU code %u out of range", (unsigned int)function);
	}
}

/*
 * What DP-DESTINATION writes and puts on the 2901 output [companion 3.4;
 * IDT402 p. 8]. Codes 0-7 are the 49C402A's additions, which take the D
 * bus into the register file or Q; codes 8-15 are the 2901's. The output
 * is the A port for DFA, FDA and RAMA, as the data sheet gives it, and F
 * otherwise.
 *
 * Shifts move toward bit 0 ("down") or bit 31 ("up") and fill with 0, and
 * Q does not feed the register file's end: the register file cannot
 * rotate on the drawing, and in the March 1987 design neither it nor Q
 * rotates [companion 2.6; DEF5 p. 20]; the reading is seq-alu-shift-ends.
 * After a shift of the register file the latched shift ends hold the bit
 * shifted out and the fill; after any other word they are undefined.
 */
static void
alu_destination(const microword_t *w, const seq_core_t *core,
    uint32_t dbus, seq_alu_out_t *out)
{
	uint32_t a = core->reg[w->dp_a % SEQ_REGISTERS];
	uint32_t f = out->f;

	out->output = f;
	out->reg_write = false;
	out->q_write = false;
	out->reg_value = 0;
	out->q_value = 0;
	out->shifts = false;
	out->dbus_used = false;
	out->status.ram0 = false;
	out->status.ram31 = false;
	out->status.ram_ends_valid = false;

	switch (w->dp_destination) {
	case MICROWORD_DP_DESTINATION_DFF:
	case MICROWORD_DP_DESTINATION_DFA:
		out->reg_write = true;
		out->reg_value = dbus;
		out->q_write = true;
		out->q_value = f;
		out->dbus_used = true;
		break;
	case MICROWORD_DP_DESTINATION_FDF:
	case MICROWORD_DP_DESTINATION_FDA:
		out->reg_write = true;
		out->reg_value = f;
		out->q_write = true;
		out->q_value = dbus;
		out->dbus_used = true;
		break;
	case MICROWORD_DP_DESTINATION_XQDF:
		out->q_write = true;
		out->q_value = core->q >> 1;
		out->shifts = true;
		break;
	case MICROWORD_DP_DESTINATION_DXF:
		out->reg_write = true;
		out->reg_value = dbus;
		out->dbus_used = true;
		break;
	case MICROWORD_DP_DESTINATION_XQUF:
		out->q_write = true;
		out->q_value = core->q << 1;
		out->shifts = true;
		break;
	case MICROWORD_DP_DESTINATION_XDF:
		out->q_write = true;
		out->q_value = dbus;
		out->dbus_used = true;
		break;
	case MICROWORD_DP_DESTINATION_QREG:
		out->q_write = true;
		out->q_value = f;
		break;
	case MICROWORD_DP_DESTINATION_NOP:
		break;
	case MICROWORD_DP_DESTINATION_RAMA:
	case MICROWORD_DP_DESTINATION_RAMF:
		out->reg_write = true;
		out->reg_value = f;
		break;
	case MICROWORD_DP_DESTINATION_RAMQD:
	case MICROWORD_DP_DESTINATION_RAMD:
		out->reg_write = true;
		out->reg_value = f >> 1;
		out->shifts = true;
		out->status.ram0 = (f & 1) != 0;
		out->status.ram_ends_valid = true;
		if (w->dp_destination == MICROWORD_DP_DESTINATION_RAMQD) {
			out->q_write = true;
			out->q_value = core->q >> 1;
		}
		break;
	case MICROWORD_DP_DESTINATION_RAMQU:
	case MICROWORD_DP_DESTINATION_RAMU:
		out->reg_write = true;
		out->reg_value = f << 1;
		out->shifts = true;
		out->status.ram31 = (f & SIGN_BIT) != 0;
		out->status.ram_ends_valid = true;
		if (w->dp_destination == MICROWORD_DP_DESTINATION_RAMQU) {
			out->q_write = true;
			out->q_value = core->q << 1;
		}
		break;
	default:
		cm2_fatal("DP-DESTINATION code %u out of range",
		    (unsigned int)w->dp_destination);
	}

	if (w->dp_destination == MICROWORD_DP_DESTINATION_DFA ||
	    w->dp_destination == MICROWORD_DP_DESTINATION_FDA ||
	    w->dp_destination == MICROWORD_DP_DESTINATION_RAMA)
		out->output = a;
}

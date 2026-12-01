/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The hooks of the formed members of a section record: the values that
 * are neither one field's copy nor the datapath's own.
 *
 * A hook's only argument is its member's input structure, generated from
 * the member line in the field table: the fields its formed= list names
 * and the view members its view= list names, each gated view member 0 in
 * a word whose gate fields are all zero. A hook therefore cannot read a
 * field or view member its line leaves out, so the member list says
 * exactly what reaches the array side and the generated read sets say
 * what a word's records depend on, by construction. Each computes its
 * own member alone, so no hook
 * depends on another's result or on the order of the assignments in
 * microword_form(). Each returns a value that fits its member, given a
 * canonical view; formation masks the result all the same.
 *
 * Formation records no inference. Where a value rests on a labelled
 * inference, the hooks mark it: in the provenance when the value's reader
 * must decide whether a result uses it, in the inferred mask when the
 * word's own fields already say a result does. The array records both
 * when it executes the bundle.
 */

#include <stdbool.h>
#include <stdint.h>

#include <cm2/bundle_gen.h>

#include "seq/microword.h"
#include "seq/microword_form_gen.h"

/*
 * The nanoinstruction INSTR<15:0> that the merge forms: FLAG is
 * INSTR<3:0>, ALU-SF INSTR<11:4> and PMODE INSTR<15:12>, each XORed with
 * the same bits of the Y bus when ARG-INSTR is set [S-UWDEFS FLAG,
 * ALU-SF, PMODE, ARG-INSTR; SEQSCH sheet 31].
 *
 * The shifts below are bit positions on the INSTR bus, not in the
 * microword, so the field table does not give them. They hold the
 * fields' widths implicitly: ALU-SF starts where FLAG's 4 bits end, PMODE
 * where ALU-SF's 8 end, and PMODE's top bit, its bit 3, is INSTR<15>. A
 * change to one of the three widths in the table must change them, and
 * test_instr_merge in tests/test_microword_form.c checks every bit.
 */
#define INSTR_ALU_SHIFT		4
#define INSTR_PMODE_SHIFT	12
#define INSTR_BITS		UINT32_C(0xffff)
/*
 * In ROUTE, INSTR<15> is the odd flip-flop instead of the merge's bit
 * (inference: the documentation's "OP6" read as ROUTE [BETA p. 7;
 * SEQSCH sheet 31]).
 */
#define INSTR_ROUTE_ODD_BIT	(UINT32_C(1) << 15)
/* PMODE<3> is INSTR<15>. */
#define PMODE_INSTR_15_SHIFT	3

/* The FPU instruction bus is LIT<23:0> [S-UWDEFS FPARG-INSTR]. */
#define FP_INSTRUCTION_BITS	MICROWORD_FORM_FP_INSTR_MASK

/* The load bits the view carries for the provenance to copy. */
#define VIEW_LOADS		(CM2_PROVENANCE_MADDR | \
				    CM2_PROVENANCE_CHIP_SELECT | \
				    CM2_PROVENANCE_ODD | \
				    CM2_PROVENANCE_IO_SELECT)

static uint32_t	merged_instr_bit_15(const microword_form_inferred_in_t *in);

/*
 * The view= gates are "the field is nonzero", while the hooks test for
 * opcodes: instr and inferred read the odd flip-flop only in ROUTE, and
 * inferred reads bound_error only when an opcode is not NOP. Each gate is
 * a superset of the words in which its hook reads the member, and so a
 * view member a closed gate leaves 0 is never one the hook reads, only
 * while ROUTE is not 0 and NOP is 0 in both opcode fields [S-UWDEFS
 * CM-OP-SF, SPRINT-OP-SF].
 */
_Static_assert(MICROWORD_CM_OP_SF_ROUTE != 0,
    "the odd flip-flop is read in ROUTE, under a nonzero CM-OP-SF");
_Static_assert(MICROWORD_CM_OP_SF_NOP == 0 && MICROWORD_SPRINT_OP_SF_NOP == 0,
    "bound_error is read under an opcode other than NOP, a nonzero one");

/*
 * In formats 4 (FP-STATIC) and 5 (FP-DYNAMIC) the FPU instruction bus
 * carries LIT<23:0>, XORed with Y<23:0> when FPARG-INSTR is set; in the
 * other formats nothing reads it, and the record carries 0.
 */
uint32_t
microword_form_fp_instr(const microword_form_fp_instr_in_t *in)
{
	uint32_t instruction;

	if (in->lit_vert != MICROWORD_LIT_VERT_FP_STATIC &&
	    in->lit_vert != MICROWORD_LIT_VERT_FP_DYNAMIC)
		return (0);

	instruction = in->lit & FP_INSTRUCTION_BITS;
	if (in->fparg_instr != 0)
		instruction ^= in->ybus & FP_INSTRUCTION_BITS;
	return (instruction);
}

/*
 * INSTR<15:0>: PMODE, ALU-SF and FLAG, XORed with Y<15:0> when ARG-INSTR
 * is set; in ROUTE, bit 15 is the odd flip-flop as it stands during the
 * word.
 */
uint32_t
microword_form_instr(const microword_form_instr_in_t *in)
{
	uint32_t instr;

	instr = ((uint32_t)in->pmode << INSTR_PMODE_SHIFT) |
	    ((uint32_t)in->alu_sf << INSTR_ALU_SHIFT) | in->flag;
	if (in->arg_instr != 0)
		instr ^= in->ybus & INSTR_BITS;

	if (in->cm_op_sf == MICROWORD_CM_OP_SF_ROUTE) {
		instr &= ~INSTR_ROUTE_ODD_BIT;
		if (in->odd)
			instr |= INSTR_ROUTE_ODD_BIT;
	}
	return (instr);
}

/* LD STAT: asserted in format 4 alone [S-UWDEFS LIT-VERT]. */
uint32_t
microword_form_fp_ld_stat(const microword_form_fp_ld_stat_in_t *in)
{
	return (in->lit_vert == MICROWORD_LIT_VERT_FP_STATIC ? 1 : 0);
}

/*
 * STALL negated: the sequencer asserts STALL under every LIT-VERT value
 * but 5 [S-UWDEFS LIT-VERT]; the record carries the complement so that 0
 * is idle.
 */
uint32_t
microword_form_fp_dynamic(const microword_form_fp_dynamic_in_t *in)
{
	return (in->lit_vert == MICROWORD_LIT_VERT_FP_DYNAMIC ? 1 : 0);
}

/*
 * The values that may rest on a contested reading of the word: the
 * registers it loads, as the sequencer decided the loads, and INSTR<11:4>
 * when it comes from a nonzero ALU byte in LIT-32 or FP-NULL, the two
 * formats in which the field's own documentation does not place it (the
 * presence of ALU-SF in every format is a labelled inference).
 */
uint32_t
microword_form_provenance(const microword_form_provenance_in_t *in)
{
	uint32_t provenance = in->loads & VIEW_LOADS;

	if ((in->lit_vert == MICROWORD_LIT_VERT_LIT_32 ||
	    in->lit_vert == MICROWORD_LIT_VERT_FP_NULL) && in->alu_sf != 0)
		provenance |= CM2_PROVENANCE_ALU_BYTE;
	return (provenance);
}

/*
 * The inferences the word itself implies a result uses:
 *
 * - instr-route-odd, in a ROUTE whose odd flip-flop differs from the bit
 *   the merge would give INSTR<15>: the array decodes INSTR<15> in every
 *   ROUTE, so the reading decides a result there;
 * - static-fparg-absent, in format 4 with STATIC-FPARG-INSTR set: LD STAT
 *   latches the static field in every format-4 word, and on a CM-2 the
 *   bit is taken to do nothing;
 * - opcode-ignores-bound-error, when a bounds comparison fails in a word
 *   that issues a CM or SPRINT operation: the opcode PAL takes the bound
 *   errors, and an issued operation is taken to reach the boards as the
 *   word gives it (a NOP issues nothing to suppress).
 *
 * The readings the sequencer applies in executing the word travel in the
 * record's seq_marks, which the sequencer fills; this hook sets none.
 */
uint32_t
microword_form_inferred(const microword_form_inferred_in_t *in)
{
	uint32_t inferred = 0;
	uint32_t odd = in->odd ? 1 : 0;

	if (in->cm_op_sf == MICROWORD_CM_OP_SF_ROUTE &&
	    odd != merged_instr_bit_15(in))
		inferred |= CM2_INFERRED_INSTR_ROUTE_ODD;
	if (in->lit_vert == MICROWORD_LIT_VERT_FP_STATIC &&
	    in->static_fparg_instr != 0)
		inferred |= CM2_INFERRED_STATIC_FPARG_ABSENT;
	if (in->bound_error && (in->cm_op_sf != MICROWORD_CM_OP_SF_NOP ||
	    in->sprint_op_sf != MICROWORD_SPRINT_OP_SF_NOP))
		inferred |= CM2_INFERRED_OPCODE_IGNORES_BOUND_ERROR;
	return (inferred);
}

/*
 * Bit 15 of the ARG-INSTR merge, PMODE<3> XORed with Y<15> when ARG-INSTR
 * is set: computed here from the inferred hook's own inputs, so that the
 * hook does not depend on the instr hook.
 */
static uint32_t
merged_instr_bit_15(const microword_form_inferred_in_t *in)
{
	uint32_t bit = ((uint32_t)in->pmode >> PMODE_INSTR_15_SHIFT) & 1u;

	if (in->arg_instr != 0)
		bit ^= (in->ybus & INSTR_ROUTE_ODD_BIT) != 0 ? 1u : 0u;
	return (bit);
}

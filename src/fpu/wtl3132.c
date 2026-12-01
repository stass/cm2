/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The WTL3132 model's control (docs/design-fpu.md 6.1): its fields, the
 * board's STALL rule, the pipeline's timing, its flags, modes and status
 * lines. The only place the WTL3132's bit positions are written; its
 * arithmetic is wtl3132_arith.c's.
 *
 * Every word forms an instruction from the two latches as the word
 * leaves them and the word's float bus; the next word decides it: a
 * dynamic word executes it, any other word cancels it (wtl3132-stall).
 * An instruction formed in word w has cycle k in word w + k - 1:
 *
 *   cycle 1  operands A and B read, the bus word loaded, a store's word
 *            read; fclsr's clear
 *   cycle 2  ABin and a C-bus MBin read; the multiply
 *   cycle 3  the ALU and rounding; a store's word on the bus
 *   cycle 4  the result written: register, temporary, flags, Status
 *
 * Forming captures the cycle-1 operands into operand bank w mod 2, which
 * only the next control state makes live. Everything else waits for the
 * deciding word w + 1, in which the part acts whether or not
 * sprint-lazy is on: the cycle-1 writes become loads of that word, which
 * the instruction it forms reads through the load list; the cycle-2
 * operands are read; the arithmetic runs; the result takes the result
 * stage of clock w + 3 and a store's word the drive stage of clock
 * w + 1; and the readings are recorded. A cancelled instruction leaves
 * nothing and records nothing.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>
#include <cm2/inference.h>

#include "core/internal.h"
#include "fpu/fpu.h"
#include "fpu/fpu_arith.h"
#include "fpu/fpu_impl.h"
#include "fpu/wtl3132_fields.h"

#define WORD_TWO		UINT32_C(0x40000000)	/* 2.0 */

/* The mode register's bits [WTL3132 pp. 37-38]. */
#define MODE_M0_BYPASS_A	0x0001	/* internal bypass, Aadd = Cadd */
#define MODE_M1_FIX_NEAREST	0x0002
#define MODE_M2_UNDERFLOW	0x0004	/* reserved; TMC: FPEX on underflow */
#define MODE_M3_INPUT_BYPASS	0x0008
#define MODE_M4_OUTPUT_BYPASS	0x0010
#define MODE_M5_FPEX		0x0020
#define MODE_M6_COPROCESSOR	0x0040
#define MODE_M7_RESERVED	0x0080
#define MODE_M8_ACTIVE_HIGH	0x0100	/* and Status not sticky */
#define MODE_M9_DOUBLE_PUMP	0x0200
#define MODE_M10_RESERVED	0x0400
#define MODE_M11_BYPASS_B	0x0800	/* internal bypass, Badd = Cadd */
#define MODE_M12_Y_LATE		0x1000

/* Each node's register file and temporaries [WTL3132 pp. 9, 16]. */
#define W32_REGISTERS		32
#define W32_TEMPS		3

/* The flags in w32_flags and w32_result_flags. */
#define FLAG_ZERO		0x1
#define FLAG_CONDITION		0x2
#define FLAG_STATUS		0x4

/* What a decoded instruction does. */
typedef enum instr_kind {
	KIND_ARITH,		/* fsubr, fsub, fadd, fmna, fmns, fmac */
	KIND_MONADIC,		/* fabs, float, fix, flut */
	KIND_FCLSR,
	KIND_FSTSR,
	KIND_FMODE,
	KIND_RESERVED		/* wtl3132-reserved-op */
} instr_kind_t;

/* One instruction, from its static and dynamic fields. */
typedef struct instr {
	instr_kind_t	kind;
	w32_function_t	function;	/* KIND_ARITH and KIND_MONADIC */
	bool		fused;		/* fmna, fmns, fmac */
	bool		c_write;	/* Cwen- = 0 */
	uint32_t	temp;		/* 1 to 3, or 0 for none */
	bool		encn;
	uint32_t	ioct;
	uint32_t	abin;
	bool		mbin_c_bus;	/* Mbin- = 1: the multiplier takes C */
	uint32_t	aadd, badd, cadd;
} instr_t;

/* F [WTL3132 p. 12, Figs. 9-10]; F = 0 selects a misc function. */
static const struct {
	instr_kind_t	kind;
	w32_function_t	function;
	bool		fused;
} functions[8] = {
	[STATIC_F_MISC] = { KIND_MONADIC, W32_FABS, false },	/* by Badd */
	[STATIC_F_FSUBR] = { KIND_ARITH, W32_FSUBR, false },
	[STATIC_F_FSUB] = { KIND_ARITH, W32_FSUB, false },
	[STATIC_F_FADD] = { KIND_ARITH, W32_FADD, false },
	[STATIC_F_RESERVED] = { KIND_RESERVED, W32_FADD, false },
	[STATIC_F_FMNA] = { KIND_ARITH, W32_FMNA, true },
	[STATIC_F_FMNS] = { KIND_ARITH, W32_FMNS, true },
	[STATIC_F_FMAC] = { KIND_ARITH, W32_FMAC, true },
};

/* The misc functions by Badd [WTL3132 pp. 12, 14]; the rest reserved. */
static const struct {
	instr_kind_t	kind;
	w32_function_t	function;
} misc_functions[32] = {
	[0] = { KIND_FCLSR, W32_FABS },
	[1] = { KIND_FSTSR, W32_FABS },
	[2] = { KIND_RESERVED, W32_FABS },
	[3] = { KIND_FMODE, W32_FABS },
	[4] = { KIND_MONADIC, W32_FABS },
	[5] = { KIND_MONADIC, W32_FLOAT },
	[6] = { KIND_MONADIC, W32_FIX },
	[7] = { KIND_MONADIC, W32_FLUT },
	[8] = { KIND_RESERVED, W32_FABS }, [9] = { KIND_RESERVED, W32_FABS },
	[10] = { KIND_RESERVED, W32_FABS }, [11] = { KIND_RESERVED, W32_FABS },
	[12] = { KIND_RESERVED, W32_FABS }, [13] = { KIND_RESERVED, W32_FABS },
	[14] = { KIND_RESERVED, W32_FABS }, [15] = { KIND_RESERVED, W32_FABS },
	[16] = { KIND_RESERVED, W32_FABS }, [17] = { KIND_RESERVED, W32_FABS },
	[18] = { KIND_RESERVED, W32_FABS }, [19] = { KIND_RESERVED, W32_FABS },
	[20] = { KIND_RESERVED, W32_FABS }, [21] = { KIND_RESERVED, W32_FABS },
	[22] = { KIND_RESERVED, W32_FABS }, [23] = { KIND_RESERVED, W32_FABS },
	[24] = { KIND_RESERVED, W32_FABS }, [25] = { KIND_RESERVED, W32_FABS },
	[26] = { KIND_RESERVED, W32_FABS }, [27] = { KIND_RESERVED, W32_FABS },
	[28] = { KIND_RESERVED, W32_FABS }, [29] = { KIND_RESERVED, W32_FABS },
	[30] = { KIND_RESERVED, W32_FABS }, [31] = { KIND_RESERVED, W32_FABS },
};

/*
 * Adst, with Adst1 in the low bit of TMC's two-bit field, by the data
 * sheet's encoding: 0 temporary 3, 1 temporary 1, 2 temporary 2, 3 none
 * [WTL3132 p. 16, Fig. 14; wtl3132-spec.sbin4].
 */
static const uint32_t adst_temps[4] = { 3, 1, 2, 0 };

static instr_t
decode_instr(uint32_t static_field, uint32_t dynamic_field)
{
	uint32_t f = (static_field >> STATIC_F_SHIFT) & 7;
	instr_t in;

	in.abin = dynamic_field & 7;
	in.temp = adst_temps[((dynamic_field & DYNAMIC_ADST1) != 0 ? 1 : 0) |
	    ((dynamic_field & DYNAMIC_ADST0) != 0 ? 2 : 0)];
	in.ioct = (dynamic_field >> DYNAMIC_IOCT_SHIFT) & 3;
	in.encn = (dynamic_field & DYNAMIC_ENCN) != 0;
	in.mbin_c_bus = (dynamic_field & DYNAMIC_MBIN_N) != 0;
	in.cadd = (dynamic_field >> DYNAMIC_CADD_SHIFT) & 31;
	in.badd = (dynamic_field >> DYNAMIC_BADD_SHIFT) & 31;
	in.aadd = (dynamic_field >> DYNAMIC_AADD_SHIFT) & 31;
	in.c_write = (static_field & STATIC_CWEN_N) == 0;

	in.kind = functions[f].kind;
	in.function = functions[f].function;
	in.fused = functions[f].fused;
	if (f == STATIC_F_MISC) {
		in.kind = misc_functions[in.badd].kind;
		in.function = misc_functions[in.badd].function;
	}
	if (in.kind == KIND_ARITH && in.abin == ABIN_RESERVED)
		in.kind = KIND_RESERVED;
	return (in);
}

/* Whether an instruction gives a value on the C bus in its fourth cycle. */
static bool
has_result(const instr_t *in)
{
	return (in->kind == KIND_ARITH || in->kind == KIND_MONADIC);
}

static bool
loads_word(const instr_t *in)
{
	return (in->ioct == IOCT_FLOAD || in->ioct == IOCT_FLOADRC);
}

/* Whether the instruction reads the B bus, and the C bus in cycle 2. */
static bool
reads_b_bus(const instr_t *in)
{
	return (in->kind == KIND_ARITH && (in->abin == ABIN_B_BUS ||
	    (in->fused && !in->mbin_c_bus)));
}

static bool
reads_c_bus(const instr_t *in)
{
	return (in->kind == KIND_ARITH && (in->abin == ABIN_C_BUS ||
	    (in->fused && in->mbin_c_bus)));
}

/* --- Node state ----------------------------------------------------------- */

static uint32_t *
reg_of(const fpu_range_t *range, uint32_t n, uint32_t r)
{
	return (&range->nodes.w32_reg[fpu_at(n, W32_REGISTERS, r)]);
}

static uint32_t *
temp_of(const fpu_range_t *range, uint32_t n, uint32_t temp)
{
	return (&range->nodes.w32_treg[fpu_at(n, W32_TEMPS, temp - 1)]);
}

static uint32_t *
operand_of(const fpu_range_t *range, uint32_t n, uint32_t bank,
    uint32_t slot)
{
	return (&range->nodes.w32_operand[fpu_at(n, FPU_BANKS * FPU_OPERANDS,
	    FPU_OPERANDS * bank + slot)]);
}

static uint32_t *
result_of(const fpu_range_t *range, uint32_t n, uint32_t position)
{
	return (&range->nodes.w32_result[fpu_at(n, FPU_RESULT_STAGES,
	    position)]);
}

static uint8_t *
result_flags_of(const fpu_range_t *range, uint32_t n, uint32_t position)
{
	return (&range->nodes.w32_result_flags[fpu_at(n, FPU_RESULT_STAGES,
	    position)]);
}

/* The result stage due at clock t in a control state, or NULL. */
static const fpu_result_t *
result_due(const fpu_control_t *control, uint64_t t)
{
	const fpu_result_t *stage = &control->result[fpu_result_position(t)];

	return (fpu_result_full(stage) && stage->clock == t ? stage : NULL);
}

/* --- Settling's application ------------------------------------------------ */

/*
 * A result lands at the end of its clock: the register, the temporary,
 * the flags its write bits name, each node its own value. A write that
 * fills its class in every node sets the class's written bit; a sticky
 * Status OR leaves the class as it was.
 */
void
w32_apply(const fpu_range_t *range, fpu_control_t *control,
    const fpu_result_t *stage, uint32_t position)
{
	uint16_t writes = stage->writes;

	for (uint32_t n = range->first; n < range->first + range->count; n++) {
		uint32_t value = *result_of(range, n, position);
		uint8_t bits = *result_flags_of(range, n, position);
		uint8_t *flags = &range->nodes.w32_flags[n];

		if ((writes & FPU_WRITE_REG) != 0)
			*reg_of(range, n, stage->reg) = value;
		if ((writes & FPU_WRITE_TEMP) != 0)
			*temp_of(range, n, stage->temp) = value;
		if ((writes & FPU_WRITE_FLAGS) != 0)
			*flags = (uint8_t)((*flags & ~(FLAG_ZERO |
			    FLAG_CONDITION)) | (bits & (FLAG_ZERO |
			    FLAG_CONDITION)));
		if ((writes & FPU_WRITE_CONDITION) != 0)
			*flags = (uint8_t)((*flags & ~FLAG_CONDITION) |
			    (bits & FLAG_CONDITION));
		if ((writes & FPU_WRITE_STATUS) != 0) {
			if ((writes & FPU_WRITE_STICKY) != 0)
				*flags |= (uint8_t)(bits & FLAG_STATUS);
			else
				*flags = (uint8_t)((*flags & ~FLAG_STATUS) |
				    (bits & FLAG_STATUS));
		}
	}
	if ((writes & FPU_WRITE_REG) != 0)
		fpu_set_written(control, FPU_CLASS_W32_REG + stage->reg);
	if ((writes & FPU_WRITE_TEMP) != 0)
		fpu_set_written(control, FPU_CLASS_W32_TEMP + stage->temp - 1);
	if ((writes & FPU_WRITE_FLAGS) != 0) {
		fpu_set_written(control, FPU_CLASS_W32_ZERO);
		fpu_set_written(control, FPU_CLASS_W32_CONDITION);
	}
	if ((writes & FPU_WRITE_CONDITION) != 0)
		fpu_set_written(control, FPU_CLASS_W32_CONDITION);
	if ((writes & FPU_WRITE_STATUS) != 0 &&
	    (writes & FPU_WRITE_STICKY) == 0)
		fpu_set_written(control, FPU_CLASS_W32_STATUS);
}

/* --- Forming --------------------------------------------------------------- */

/*
 * Where a forming happens: in settling, into the control state from the
 * registers as they stand; in the receive, into the next control state,
 * the registers read through the step's load list, which holds the
 * cycle-1 writes of the instruction the word decided.
 */
typedef struct former {
	fpu_range_t		*range;
	fpu_control_t		*dst;		/* takes the pending instruction */
	const fpu_control_t	*settled;	/* the stages as of the word */
	uint64_t		 clock;		/* the forming word */
	const uint32_t		*bus;		/* bus[n - first] */
	fpu_bus_t		 source;
	bool			 through_loads;
} former_t;

/*
 * The load of the forming word's own deciding word that writes register
 * r, which the forming reads through, or -1: the same in every node.
 */
static int
formed_load(const former_t *f, uint32_t r)
{
	return (f->through_loads ? fpu_find_load(f->range, FPU_LOAD_REG, r) :
	    -1);
}

/* Register r of node n as cycle 1 reads it, k its formed_load(). */
static uint32_t
formed_reg(const former_t *f, uint32_t n, uint32_t r, int k)
{
	if (k >= 0)
		return (*fpu_load_value(f->range, (uint32_t)k, n));
	return (*reg_of(f->range, n, r));
}

/*
 * Whether the result finishing in a pending instruction's first cycle
 * writes register r through the C port, by the forming's note.
 */
static bool
finishing_writes_reg(const fpu_pending_t *noted, uint32_t r)
{
	return ((noted->finishing_writes & FPU_WRITE_REG) != 0 &&
	    noted->finishing_reg == r);
}

/*
 * The bypasses of cycle 1, the same in every node, by the mode the
 * forming word leaves [WTL3132 pp. 9, 20, 23]: input bypass gives A the
 * loaded word when the instruction loads register Aadd; internal bypass
 * gives A or B the result finishing in cycle 1 when its C write names
 * the operand's register; output bypass gives a store that result when
 * it writes the stored register. Where input and internal bypass would
 * both give A, input bypass wins, and input_over_internal notes it
 * (wtl3132-bypass-precedence).
 *
 * The forming computes them from its pending note, and the decide again
 * from the same note under the same mode, since only a decided fmode
 * changes the mode and it does so before the word forms; so the decide
 * records what the forming did.
 */
typedef struct bypasses {
	bool	input_a;
	bool	internal_a;
	bool	internal_b;
	bool	output;
	bool	input_over_internal;
} bypasses_t;

static bypasses_t
bypasses_of(const instr_t *in, uint16_t mode, const fpu_pending_t *noted)
{
	bool internal_a_named = (mode & MODE_M0_BYPASS_A) != 0 &&
	    finishing_writes_reg(noted, in->aadd);
	bypasses_t by;

	by.input_a = loads_word(in) && in->aadd == in->cadd &&
	    (mode & MODE_M3_INPUT_BYPASS) != 0;
	by.internal_a = !by.input_a && internal_a_named;
	by.input_over_internal = by.input_a && internal_a_named;
	by.internal_b = (mode & MODE_M11_BYPASS_B) != 0 &&
	    finishing_writes_reg(noted, in->badd);
	by.output = in->ioct == IOCT_FSTORE && in->kind != KIND_FSTSR &&
	    (mode & MODE_M4_OUTPUT_BYPASS) != 0 &&
	    finishing_writes_reg(noted, in->cadd);
	return (by);
}

/*
 * Whether the forming reads a class its section has not written: the
 * latches and the mode it forms under, and the registers and Status its
 * operands and store take from state rather than from a bypass.
 */
static bool
reads_unwritten(const instr_t *in, const bypasses_t *by,
    const fpu_control_t *written)
{
	bool unwritten = false;

	if (!fpu_class_written(written, FPU_CLASS_STATIC_LATCH) ||
	    !fpu_class_written(written, FPU_CLASS_DYNAMIC_LATCH) ||
	    !fpu_class_written(written, FPU_CLASS_MODE))
		unwritten = true;
	if (has_result(in) && !by->input_a && !by->internal_a &&
	    !fpu_class_written(written, FPU_CLASS_W32_REG + in->aadd))
		unwritten = true;
	if (reads_b_bus(in) && !by->internal_b &&
	    !fpu_class_written(written, FPU_CLASS_W32_REG + in->badd))
		unwritten = true;
	if (in->ioct == IOCT_FSTORE) {
		if (in->kind == KIND_FSTSR) {
			if (!fpu_class_written(written, FPU_CLASS_W32_STATUS))
				unwritten = true;
		} else if (!by->output && !fpu_class_written(written,
		    FPU_CLASS_W32_REG + in->cadd)) {
			unwritten = true;
		}
	}
	return (unwritten);
}

/*
 * What the result finishing in an instruction's first cycle means for
 * it, derived at decide time from the facts its forming noted
 * (pending.finishing_writes and finishing_reg), every case one reading
 * of wtl3132-same-cycle:
 * - preempts: the instruction's D write overrides that result's C write
 *   to register `preempted`: a floadrc's, unless the result is a flut's,
 *   whose C write the floadrc does not pre-empt [WTL3132 pp. 22, 24],
 *   and an fload's own register;
 * - status_update: the result updates Status, which an fclsr's clear
 *   follows.
 */
typedef struct cycle1_overlap {
	bool	preempts;
	uint8_t	preempted;
	bool	status_update;
} cycle1_overlap_t;

static cycle1_overlap_t
cycle1_overlap(const instr_t *in, const fpu_pending_t *pending)
{
	uint8_t writes = pending->finishing_writes;
	cycle1_overlap_t overlap = { false, 0, false };

	if ((writes & FPU_WRITE_REG) != 0 && ((in->ioct == IOCT_FLOADRC &&
	    (writes & FPU_WRITE_KEEP) == 0) || (loads_word(in) &&
	    pending->finishing_reg == in->cadd))) {
		overlap.preempts = true;
		overlap.preempted = pending->finishing_reg;
	}
	overlap.status_update = in->kind == KIND_FCLSR &&
	    (writes & FPU_WRITE_STATUS) != 0;
	return (overlap);
}

/*
 * Form the instruction of the forming word from the latches as the word
 * leaves them: the pending instruction and its notes into f->dst, its
 * cycle-1 operands into bank clock mod 2.
 */
static void
form(const former_t *f)
{
	fpu_range_t *range = f->range;
	fpu_control_t *dst = f->dst;
	const fpu_result_t *finishing = result_due(f->settled, f->clock);
	uint32_t bank = fpu_bank_position(f->clock);
	uint32_t finishing_position = fpu_result_position(f->clock);
	instr_t in = decode_instr(dst->static_latch, dst->dynamic_latch);
	bypasses_t by;
	int load_a, load_b, load_c;
	bool status_cleared;

	dst->pending.valid = true;
	dst->pending.clock = f->clock;
	dst->pending.static_field = dst->static_latch;
	dst->pending.dynamic_field = dst->dynamic_latch;
	dst->pending.bus = (uint8_t)f->source;
	if (finishing != NULL) {
		/* The WTL3132's FPU_WRITE_ bits all lie in bits 7:0. */
		dst->pending.finishing_writes = (uint8_t)finishing->writes;
		dst->pending.finishing_reg = (finishing->writes &
		    FPU_WRITE_REG) != 0 ? finishing->reg : 0;
	} else {
		dst->pending.finishing_writes = 0;
		dst->pending.finishing_reg = 0;
	}
	by = bypasses_of(&in, dst->mode, &dst->pending);
	dst->pending.unwritten = reads_unwritten(&in, &by, dst);

	/*
	 * What a load of the deciding word means for the operands, the same
	 * in every node: the loads of Aadd, Badd and Cadd, and whether an
	 * fclsr there clears Status, which fstsr then stores as 0.
	 */
	load_a = formed_load(f, in.aadd);
	load_b = formed_load(f, in.badd);
	load_c = formed_load(f, in.cadd);
	status_cleared = f->through_loads &&
	    fpu_find_load(range, FPU_LOAD_STATUS, 0) >= 0;

	for (uint32_t n = range->first; n < range->first + range->count; n++) {
		uint32_t bus = f->bus[n - range->first];
		uint32_t finishing_value = finishing != NULL ?
		    *result_of(range, n, finishing_position) : 0;
		uint32_t a, b, word = 0;

		if (by.input_a)
			a = bus;
		else if (by.internal_a)
			a = finishing_value;
		else
			a = formed_reg(f, n, in.aadd, load_a);
		b = by.internal_b ? finishing_value : formed_reg(f, n, in.badd,
		    load_b);
		if (loads_word(&in))
			word = bus;
		else if (in.ioct == IOCT_FSTORE && in.kind == KIND_FSTSR)
			word = status_cleared ? 0 : (range->nodes.w32_flags[n] &
			    FLAG_STATUS) != 0;
		else if (in.ioct == IOCT_FSTORE)
			word = by.output ? finishing_value :
			    formed_reg(f, n, in.cadd, load_c);
		*operand_of(range, n, bank, FPU_OPERAND_WORD) = word;
		*operand_of(range, n, bank, FPU_OPERAND_A) = a;
		*operand_of(range, n, bank, FPU_OPERAND_B) = b;
	}
}

void
w32_settle_form(fpu_range_t *range, uint64_t c, const uint32_t *bus,
    fpu_bus_t source)
{
	former_t f;

	f.range = range;
	f.dst = range->control;
	f.settled = range->control;
	f.clock = c - 1;
	f.bus = bus;
	f.source = source;
	f.through_loads = false;
	form(&f);
}

/* --- Deciding ----------------------------------------------------------------- */

/* The inference of each W32_READ_ bit the arithmetic reports. */
static const struct {
	uint32_t	bit;
	cm2_inference_t	inference;
} reading_entries[] = {
	{ W32_READ_SPECIAL_OPERANDS, CM2_INFERENCE_WTL3132_SPECIAL_OPERANDS },
	{ W32_READ_FUSED_ROUNDING, CM2_INFERENCE_WTL3132_FUSED_ROUNDING },
	{ W32_READ_UNDERFLOW, CM2_INFERENCE_WTL3132_UNDERFLOW },
	{ W32_READ_ZERO_SIGN, CM2_INFERENCE_WTL3132_ZERO_SIGN },
	{ W32_READ_FLOAT_RANGE, CM2_INFERENCE_WTL3132_FLOAT_RANGE },
	{ W32_READ_FIX, CM2_INFERENCE_WTL3132_FIX },
	{ W32_READ_FLUT_TABLE, CM2_INFERENCE_WTL3132_FLUT_TABLE },
};

/* What an execution's lanes rest on, each with the first node to show it. */
typedef struct lane_facts {
	uint32_t	readings;
	uint32_t	reading_node[CM2_NITEMS(reading_entries)];
	bool		status_by_underflow;	/* an add-type underflow
						   set Status */
	bool		underflow;		/* some lane underflowed */
	uint32_t	underflow_node;
	uint32_t	status_node;
} lane_facts_t;

static void
note_lane(lane_facts_t *facts, const w32_outcome_t *out, uint32_t n)
{
	for (size_t i = 0; i < CM2_NITEMS(reading_entries); i++) {
		if ((out->readings & reading_entries[i].bit) == 0 ||
		    (facts->readings & reading_entries[i].bit) != 0)
			continue;
		facts->readings |= reading_entries[i].bit;
		facts->reading_node[i] = n;
	}
	if (out->underflow && !facts->underflow) {
		facts->underflow = true;
		facts->underflow_node = n;
	}
}

static void
record_lane_facts(const fpu_range_t *range, const lane_facts_t *facts)
{
	for (size_t i = 0; i < CM2_NITEMS(reading_entries); i++) {
		if ((facts->readings & reading_entries[i].bit) != 0)
			fpu_record(range, reading_entries[i].inference,
			    facts->reading_node[i]);
	}
}

/* The fast path's operation for an execution, or false for none. */
static bool
fast_op_of(const instr_t *in, fpu_fast_op_t *op, bool *swap)
{
	*swap = false;
	switch (in->function) {
	case W32_FADD:
		*op = FPU_FAST_ADD;
		return (true);
	case W32_FSUB:
		*op = FPU_FAST_SUB;
		return (true);
	case W32_FSUBR:
		*op = FPU_FAST_SUB;
		*swap = true;
		return (true);
	case W32_FMAC:
		*op = FPU_FAST_MUL;
		return (in->abin == ABIN_ZERO);
	case W32_FMNA:
	case W32_FMNS:
		*op = FPU_FAST_NEG_MUL;
		return (in->abin == ABIN_ZERO);
	case W32_FABS:
	case W32_FLOAT:
	case W32_FIX:
	case W32_FLUT:
		break;
	}
	return (false);
}

/*
 * The arithmetic of one block's lanes: in-domain lanes on the host's
 * arithmetic when fpu-host is on, every other lane through the wrapper.
 * operands[j] are lane j's inputs; outcomes[j] take its outcome.
 */
static void
compute_lanes(const fpu_range_t *range, const instr_t *in,
    const w32_operands_t *operands, uint32_t lanes, w32_outcome_t *outcomes)
{
	uint32_t a[FPU_BLOCK_NODES], b[FPU_BLOCK_NODES], value[FPU_BLOCK_NODES];
	bool inexact[FPU_BLOCK_NODES];
	uint32_t in_domain = 0;
	fpu_fast_op_t op;
	bool swap;

	if (range->config->host_fast && fast_op_of(in, &op, &swap)) {
		for (uint32_t j = 0; j < lanes; j++) {
			uint32_t second = in->fused ? operands[j].m :
			    operands[j].b;

			a[j] = swap ? second : operands[j].a;
			b[j] = swap ? operands[j].a : second;
		}
		in_domain = fpu_fast_lanes(op, a, b, lanes, value, inexact);
	}
	for (uint32_t j = 0; j < lanes; j++) {
		if ((in_domain >> j & 1) != 0)
			w32_fast_outcome(value[j], &outcomes[j]);
		else
			w32_arith(in->function, &operands[j], &outcomes[j]);
	}
}

/*
 * The write bits of an execution's result (design-fpu.md 6.1): the C
 * write, the temporary, Zero and Condition under Encn for the six
 * arithmetic functions and fabs, Condition alone under Encn and M1 for
 * fix and float's range test, Status for the six arithmetic functions
 * by the mode (held clear while M5 is 0, sticky while M8 is 0), and
 * flut's mark.
 */
static uint8_t
result_writes(const instr_t *in, uint16_t mode)
{
	uint8_t writes = 0;
	bool m1 = (mode & MODE_M1_FIX_NEAREST) != 0;

	if (in->c_write)
		writes |= FPU_WRITE_REG;
	if (in->temp != 0)
		writes |= FPU_WRITE_TEMP;
	if (in->encn && (in->kind == KIND_ARITH || in->function == W32_FABS))
		writes |= FPU_WRITE_FLAGS;
	if (in->encn && m1 && (in->function == W32_FIX ||
	    in->function == W32_FLOAT))
		writes |= FPU_WRITE_CONDITION;
	if (in->kind == KIND_ARITH) {
		writes |= FPU_WRITE_STATUS;
		if ((mode & MODE_M5_FPEX) != 0 &&
		    (mode & MODE_M8_ACTIVE_HIGH) == 0)
			writes |= FPU_WRITE_STICKY;
	}
	if (in->function == W32_FLUT)
		writes |= FPU_WRITE_KEEP;
	return (writes);
}

/* Whether a function is one whose underflow sets Status by TMC's note. */
static bool
add_type(w32_function_t function)
{
	return (function == W32_FADD || function == W32_FSUB ||
	    function == W32_FSUBR);
}

/*
 * Node n's Status bit for an arithmetic result: 0 while M5 is 0;
 * otherwise set by an overflow, by an underflowing fadd, fsub or fsubr
 * (wtl3132-underflow-status) and, with M2 set, by any underflow
 * (wtl3132-m2-underflow) [WTL3132 pp. 27-28, 37].
 */
static bool
status_bit(const instr_t *in, uint16_t mode, const w32_outcome_t *out,
    bool *by_underflow)
{
	*by_underflow = false;
	if ((mode & MODE_M5_FPEX) == 0)
		return (false);
	if (out->overflow)
		return (true);
	if (out->underflow && (add_type(in->function) ||
	    (mode & MODE_M2_UNDERFLOW) != 0)) {
		*by_underflow = true;
		return (true);
	}
	return (false);
}

/* The flags a result stage carries for one lane. */
static uint8_t
result_flag_bits(const w32_outcome_t *out, bool status)
{
	uint8_t bits = 0;

	if (out->zero)
		bits |= FLAG_ZERO;
	if (out->condition)
		bits |= FLAG_CONDITION;
	if (status)
		bits |= FLAG_STATUS;
	return (bits);
}

/*
 * The cycle-2 operand ABin selects in node n, as it stands in the
 * deciding word a: a temporary as the settled state holds it, since a
 * temporary written in cycle 2 reads its old value; the C bus; the B
 * bus; or a constant [WTL3132 p. 18].
 */
static uint32_t
abin_value(const fpu_range_t *range, const instr_t *in, uint32_t n,
    uint32_t b_bus, uint32_t c_bus)
{
	switch (in->abin) {
	case ABIN_C_BUS:
		return (c_bus);
	case ABIN_B_BUS:
		return (b_bus);
	case ABIN_TEMP2:
		return (*temp_of(range, n, 2));
	case ABIN_TEMP1:
		return (*temp_of(range, n, 1));
	case ABIN_TEMP3:
		return (*temp_of(range, n, 3));
	case ABIN_TWO:
		return (WORD_TWO);
	case ABIN_ZERO:
	case ABIN_RESERVED:
	default:
		return (0);
	}
}

/* The temporary ABin reads, or 0 for none. */
static uint32_t
abin_temp(const instr_t *in)
{
	switch (in->abin) {
	case ABIN_TEMP2:
		return (2);
	case ABIN_TEMP1:
		return (1);
	case ABIN_TEMP3:
		return (3);
	default:
		return (0);
	}
}

/*
 * The records of the cycle-2 operands, the same in every node: the C bus
 * other than a floadrc's own (wtl3132-c-bus), a temporary read in the
 * cycle a result writes it (wtl3132-same-cycle), and a temporary its
 * section has not written (fpu-power-up-zero).
 */
static void
record_cycle2(const fpu_range_t *range, const instr_t *in,
    const fpu_result_t *writing)
{
	uint32_t temp = abin_temp(in);

	if (reads_c_bus(in) && in->ioct != IOCT_FLOADRC)
		fpu_record(range, CM2_INFERENCE_WTL3132_C_BUS,
		    CM2_ARRAY_NO_CHIP);
	if (in->kind != KIND_ARITH || temp == 0)
		return;
	if (writing != NULL && (writing->writes & FPU_WRITE_TEMP) != 0 &&
	    writing->temp == temp)
		fpu_record(range, CM2_INFERENCE_WTL3132_SAME_CYCLE,
		    CM2_ARRAY_NO_CHIP);
	if (!fpu_class_written(range->control, FPU_CLASS_W32_TEMP + temp - 1))
		fpu_record(range, CM2_INFERENCE_FPU_POWER_UP_ZERO,
		    CM2_ARRAY_NO_CHIP);
}

/*
 * The readings an execution's result rests on: its lanes' own
 * (record_lane_facts()), then per-instruction Status under M8
 * (wtl3132-misc); Status set by an underflow, of an add-type function
 * or a fused one (wtl3132-underflow-status), or under M2
 * (wtl3132-m2-underflow); and the monadic functions' flags under Encn
 * (wtl3132-monadic-flags).
 */
static void
record_result_rules(const fpu_range_t *range, const instr_t *in,
    uint16_t mode, const lane_facts_t *facts)
{
	bool m1 = (mode & MODE_M1_FIX_NEAREST) != 0;

	record_lane_facts(range, facts);
	if (in->kind == KIND_MONADIC && in->encn && ((in->function ==
	    W32_FABS && m1) || in->function == W32_FIX ||
	    in->function == W32_FLOAT))
		fpu_record(range, CM2_INFERENCE_WTL3132_MONADIC_FLAGS,
		    CM2_ARRAY_NO_CHIP);
	if (in->kind != KIND_ARITH)
		return;
	if ((mode & MODE_M5_FPEX) != 0 && (mode & MODE_M8_ACTIVE_HIGH) != 0)
		fpu_record(range, CM2_INFERENCE_WTL3132_MISC,
		    CM2_ARRAY_NO_CHIP);
	if (facts->status_by_underflow && add_type(in->function))
		fpu_record(range, CM2_INFERENCE_WTL3132_UNDERFLOW_STATUS,
		    facts->status_node);
	if (in->fused && facts->underflow)
		fpu_record(range, CM2_INFERENCE_WTL3132_UNDERFLOW_STATUS,
		    facts->underflow_node);
	if ((mode & MODE_M2_UNDERFLOW) != 0 && facts->underflow)
		fpu_record(range, CM2_INFERENCE_WTL3132_M2_UNDERFLOW,
		    facts->underflow_node);
}

/*
 * Run an executing instruction's arithmetic and give its result the
 * result stage of clock a + 2 (FPU_W32_RESULT_LATENCY), each node's value
 * and flags in the stage's slot, which only the next control state makes
 * live.
 */
static void
execute_result(fpu_range_t *range, const instr_t *in, uint64_t a,
    uint32_t bank)
{
	const fpu_control_t *settled = range->control;
	const fpu_result_t *writing = result_due(settled, a);
	uint32_t writing_position = fpu_result_position(a);
	uint64_t clock = a + FPU_W32_RESULT_LATENCY;
	uint32_t position = fpu_result_position(clock);
	uint16_t mode = settled->mode;
	uint8_t writes = result_writes(in, mode);
	w32_operands_t operands[FPU_BLOCK_NODES];
	w32_outcome_t outcomes[FPU_BLOCK_NODES];
	lane_facts_t facts = { 0 };
	fpu_result_t *stage;

	record_cycle2(range, in, writing);
	if (writes != 0 && !fpu_stage_free(range, "result", position,
	    fpu_result_full(&settled->result[position]), a))
		return;

	for (uint32_t done = 0; done < range->count; done += FPU_BLOCK_NODES) {
		uint32_t lanes = range->count - done;

		if (lanes > FPU_BLOCK_NODES)
			lanes = FPU_BLOCK_NODES;
		for (uint32_t j = 0; j < lanes; j++) {
			uint32_t n = range->first + done + j;
			uint32_t b_bus = *operand_of(range, n, bank,
			    FPU_OPERAND_B);
			uint32_t c_bus;

			/*
			 * The C bus a C-bus MBin or ABin takes: a floadrc's
			 * own word [WTL3132 p. 24]; otherwise the result
			 * written in cycle 2, MBin's as ABin's
			 * (wtl3132-c-bus). The data sheet has both ports
			 * receive a floadrc's word by the end of cycle 1,
			 * skewed by one cycle from the programmer's view as
			 * ABin is not delayed; it gives no cycle for any
			 * other C-bus MBin, which the model reads with
			 * ABin, an inference.
			 */
			if (in->ioct == IOCT_FLOADRC)
				c_bus = *operand_of(range, n, bank,
				    FPU_OPERAND_WORD);
			else
				c_bus = writing != NULL ? *result_of(range, n,
				    writing_position) : 0;
			operands[j].a = *operand_of(range, n, bank,
			    FPU_OPERAND_A);
			operands[j].m = in->mbin_c_bus ? c_bus : b_bus;
			operands[j].b = abin_value(range, in, n, b_bus, c_bus);
			operands[j].b_is_zero = in->abin == ABIN_ZERO;
			operands[j].m1 = (mode & MODE_M1_FIX_NEAREST) != 0;
		}
		compute_lanes(range, in, operands, lanes, outcomes);
		for (uint32_t j = 0; j < lanes; j++) {
			uint32_t n = range->first + done + j;
			bool by_underflow, status;

			status = in->kind == KIND_ARITH && status_bit(in, mode,
			    &outcomes[j], &by_underflow);
			if (status && by_underflow &&
			    !facts.status_by_underflow) {
				facts.status_by_underflow = true;
				facts.status_node = n;
			}
			note_lane(&facts, &outcomes[j], n);
			*result_of(range, n, position) = outcomes[j].value;
			*result_flags_of(range, n, position) =
			    result_flag_bits(&outcomes[j], status);
		}
	}

	record_result_rules(range, in, mode, &facts);
	if (writes == 0)
		return;
	stage = &range->next->result[position];
	stage->clock = clock;
	stage->writes = writes;
	stage->reg = (writes & FPU_WRITE_REG) != 0 ? (uint8_t)in->cadd : 0;
	stage->temp = (writes & FPU_WRITE_TEMP) != 0 ? (uint8_t)in->temp : 0;
}

/*
 * The cycle-1 writes of an executing instruction, as loads of the
 * deciding word: the loaded register, the C write it overrides, and
 * fclsr's clear of Status.
 */
static void
execute_loads(fpu_range_t *range, const instr_t *in,
    const fpu_pending_t *pending, uint32_t bank)
{
	fpu_control_t *next = range->next;
	cycle1_overlap_t overlap = cycle1_overlap(in, pending);
	uint32_t k;

	if (loads_word(in)) {
		k = fpu_add_load(range, FPU_LOAD_REG, FPU_PART_WORD, in->cadd);
		for (uint32_t n = range->first; n < range->first + range->count;
		    n++)
			*fpu_load_value(range, k, n) = *operand_of(range, n,
			    bank, FPU_OPERAND_WORD);
		fpu_set_written(next, FPU_CLASS_W32_REG + in->cadd);
		if (pending->bus == FPU_BUS_UNDRIVEN)
			fpu_record(range, CM2_INFERENCE_FLOAT_BUS_UNDRIVEN_ONES,
			    CM2_ARRAY_NO_CHIP);
		if (pending->bus == FPU_BUS_CONFLICT)
			fpu_record(range, CM2_INFERENCE_FLOAT_BUS_CONFLICT,
			    CM2_ARRAY_NO_CHIP);
	}
	if (overlap.preempts) {
		fpu_record(range, CM2_INFERENCE_WTL3132_SAME_CYCLE,
		    CM2_ARRAY_NO_CHIP);
		if (overlap.preempted != in->cadd) {
			k = fpu_add_load(range, FPU_LOAD_REG, FPU_PART_WORD,
			    overlap.preempted);
			for (uint32_t n = range->first;
			    n < range->first + range->count; n++)
				*fpu_load_value(range, k, n) =
				    *operand_of(range, n, bank,
				    FPU_OPERAND_WORD);
			fpu_set_written(next, FPU_CLASS_W32_REG +
			    overlap.preempted);
		}
	}
	if (in->kind == KIND_FCLSR) {
		k = fpu_add_load(range, FPU_LOAD_STATUS, FPU_PART_WORD, 0);
		for (uint32_t n = range->first; n < range->first + range->count;
		    n++)
			*fpu_load_value(range, k, n) = 0;
		fpu_set_written(next, FPU_CLASS_W32_STATUS);
		if (overlap.status_update)
			fpu_record(range, CM2_INFERENCE_WTL3132_SAME_CYCLE,
			    CM2_ARRAY_NO_CHIP);
	}
}

/*
 * fmode loads M0 to M4 from Aadd, M5 to M9 from Cadd and M10 to M12 from
 * Abin, in effect for the instructions decided after it [WTL3132 pp.
 * 37-38]. M6, M9 and M12 select the board's wiring and M7 and M10 are
 * reserved, kept at 1 (wtl3132-mode-bits).
 */
static void
execute_fmode(fpu_range_t *range, const instr_t *in, uint64_t a)
{
	fpu_control_t *next = range->next;
	uint16_t mode = (uint16_t)(in->aadd | in->cadd << 5 | in->abin << 10);

	next->mode = mode;
	next->mode_clock = a;
	fpu_set_written(next, FPU_CLASS_MODE);
	if ((mode & (MODE_M6_COPROCESSOR | MODE_M9_DOUBLE_PUMP |
	    MODE_M12_Y_LATE)) != 0 || (mode & MODE_M7_RESERVED) == 0 ||
	    (mode & MODE_M10_RESERVED) == 0)
		fpu_record(range, CM2_INFERENCE_WTL3132_MODE_BITS,
		    CM2_ARRAY_NO_CHIP);
}

/*
 * An fstore's word, or fstsr's status word, takes the drive stage of
 * clock a (FPU_W32_DRIVE_LATENCY), on the bus in word a + 1 [WTL3132
 * pp. 22, 24, 28].
 */
static void
execute_store(fpu_range_t *range, uint64_t a, uint32_t bank)
{
	uint64_t clock = a + FPU_W32_DRIVE_LATENCY;
	uint32_t position = fpu_drive_position(clock);
	fpu_drive_t *drive;

	if (!fpu_stage_free(range, "drive", position,
	    range->control->drive[position].valid, a))
		return;
	for (uint32_t n = range->first; n < range->first + range->count; n++)
		range->nodes.w32_drive[fpu_at(n, FPU_DRIVE_STAGES, position)] =
		    *operand_of(range, n, bank, FPU_OPERAND_WORD);
	drive = &range->next->drive[position];
	drive->valid = true;
	drive->clock = clock;
}

/*
 * Decide the pending instruction in a dynamic word a: it executes. Its
 * operands wait in its bank; its readings are recorded here.
 */
static void
execute(fpu_range_t *range, uint64_t a)
{
	const fpu_control_t *settled = range->control;
	const fpu_pending_t *pending = &settled->pending;
	uint32_t bank = fpu_bank_position(pending->clock);
	instr_t in = decode_instr(pending->static_field,
	    pending->dynamic_field);

	if (pending->unwritten)
		fpu_record(range, CM2_INFERENCE_FPU_POWER_UP_ZERO,
		    CM2_ARRAY_NO_CHIP);
	if (bypasses_of(&in, settled->mode, pending).input_over_internal)
		fpu_record(range, CM2_INFERENCE_WTL3132_BYPASS_PRECEDENCE,
		    CM2_ARRAY_NO_CHIP);
	if (in.encn)
		fpu_record(range, CM2_INFERENCE_WTL3132_ENCN,
		    CM2_ARRAY_NO_CHIP);
	if (fpu_class_written(settled, FPU_CLASS_MODE) &&
	    settled->mode_clock < a && a - settled->mode_clock <= 3)
		fpu_record(range, CM2_INFERENCE_WTL3132_MODE_CHANGE,
		    CM2_ARRAY_NO_CHIP);

	execute_loads(range, &in, pending, bank);
	switch (in.kind) {
	case KIND_ARITH:
	case KIND_MONADIC:
		execute_result(range, &in, a, bank);
		break;
	case KIND_FCLSR:
	case KIND_FSTSR:
		fpu_record(range, CM2_INFERENCE_WTL3132_MISC,
		    CM2_ARRAY_NO_CHIP);
		break;
	case KIND_FMODE:
		execute_fmode(range, &in, a);
		break;
	case KIND_RESERVED:
		fpu_record(range, CM2_INFERENCE_WTL3132_RESERVED_OP,
		    CM2_ARRAY_NO_CHIP);
		break;
	}
	if (in.ioct == IOCT_FSTORE)
		execute_store(range, a, bank);
}

/*
 * The receive at c (design-fpu.md 6.5): decide the instruction formed in
 * cycle c - 1, then form the instruction of cycle c from the latches as
 * this word leaves them and the word's bus, its registers read through
 * the load list.
 */
void
w32_word(fpu_range_t *range, const fpu_fields_t *fp, uint64_t c,
    const uint32_t *bus, fpu_bus_t source)
{
	const fpu_pending_t *pending = &range->control->pending;
	former_t f;

	if (c > 0 && (!pending->valid || pending->clock != c - 1)) {
		fpu_fail(range, "fpu: the word at clock %llu finds no "
		    "instruction formed in the cycle before",
		    (unsigned long long)c);
		return;
	}
	if (fp->dynamic) {
		fpu_record(range, CM2_INFERENCE_WTL3132_STALL,
		    CM2_ARRAY_NO_CHIP);
		if (c > 0)
			execute(range, c);
	}

	f.range = range;
	f.dst = range->next;
	f.settled = range->control;
	f.clock = c;
	f.bus = bus;
	f.source = source;
	f.through_loads = true;
	form(&f);
}

/* --- Outputs, commit, restore, traces ----------------------------------------- */

/*
 * The outputs as they stand at the end of cycle c - 1: FPEX from Status,
 * active high with M8 set and inverted otherwise [WTL3132 p. 28], on
 * line 0; Zero and FPCN, the Condition flag, on lines 1 and 2; lines 3
 * and 4 at 0 (wtl3132-status-wiring, design-sprint-fpu.md 6.6).
 */
uint32_t
w32_status_lines(const fpu_range_t *range, uint64_t c CM2_UNUSED,
    uint8_t *lines)
{
	const fpu_control_t *control = range->control;
	bool active_high = (control->mode & MODE_M8_ACTIVE_HIGH) != 0;
	uint32_t facts = 0;

	for (uint32_t j = 0; j < range->count; j++) {
		uint8_t flags = range->nodes.w32_flags[range->first + j];
		bool status = (flags & FLAG_STATUS) != 0;
		uint8_t byte = 0;

		if (status == active_high)
			byte |= 0x1;
		if ((flags & FLAG_ZERO) != 0)
			byte |= 0x2;
		if ((flags & FLAG_CONDITION) != 0)
			byte |= 0x4;
		lines[j] = byte;
	}
	if (!fpu_class_written(control, FPU_CLASS_W32_ZERO) ||
	    !fpu_class_written(control, FPU_CLASS_W32_CONDITION) ||
	    !fpu_class_written(control, FPU_CLASS_W32_STATUS) ||
	    !fpu_class_written(control, FPU_CLASS_MODE))
		facts |= FPU_LINES_UNWRITTEN;
	return (facts);
}

void
w32_commit(fpu_range_t *range)
{
	const fpu_loads_t *loads = range->loads;

	for (uint32_t k = 0; k < loads->nloads; k++) {
		const fpu_load_t *load = &loads->load[k];

		for (uint32_t n = range->first; n < range->first + range->count;
		    n++) {
			uint32_t value = *fpu_load_value(range, k, n);

			switch (load->target) {
			case FPU_LOAD_REG:
				*reg_of(range, n, load->index & 31) = value;
				break;
			case FPU_LOAD_STATUS:
				range->nodes.w32_flags[n] &=
				    (uint8_t)~FLAG_STATUS;
				break;
			case FPU_LOAD_X:
			case FPU_LOAD_Y:
			case FPU_LOAD_SR:
			case FPU_LOAD_SR_CLEAR:
			case FPU_LOAD_SOURCE:
				/* fpu_add_load() refuses them on a WTL3132. */
				break;
			}
		}
	}
}

/* Whether node n's slots of a bank are all zero. */
static bool
bank_zero(const fpu_nodes_t *nodes, uint32_t n, uint32_t bank)
{
	for (uint32_t s = 0; s < FPU_OPERANDS; s++) {
		if (nodes->w32_operand[fpu_at(n, FPU_BANKS * FPU_OPERANDS,
		    FPU_OPERANDS * bank + s)] != 0)
			return (false);
	}
	return (true);
}

/*
 * Whether node n's register file, temporaries and flags hold 0 in every
 * class its section has not written, as power-up leaves them, apart
 * from what results accumulate there. Status is the one that
 * accumulates: with M5 set and M8 clear each result ORs its bit into
 * Status without writing it outright [WTL3132 p. 28], so an unwritten
 * Status holds power-up's 0 with those bits ORed in, which may be 1.
 */
static bool
unwritten_zero(const fpu_control_t *control, const fpu_nodes_t *nodes,
    uint32_t n)
{
	static const struct {
		uint32_t	class;
		uint8_t		flag;
	} flag_classes[] = {
		{ FPU_CLASS_W32_ZERO, FLAG_ZERO },
		{ FPU_CLASS_W32_CONDITION, FLAG_CONDITION },
	};

	for (uint32_t r = 0; r < W32_REGISTERS; r++) {
		if (!fpu_class_written(control, FPU_CLASS_W32_REG + r) &&
		    nodes->w32_reg[fpu_at(n, W32_REGISTERS, r)] != 0)
			return (false);
	}
	for (uint32_t t = 0; t < W32_TEMPS; t++) {
		if (!fpu_class_written(control, FPU_CLASS_W32_TEMP + t) &&
		    nodes->w32_treg[fpu_at(n, W32_TEMPS, t)] != 0)
			return (false);
	}
	for (size_t i = 0; i < CM2_NITEMS(flag_classes); i++) {
		if (!fpu_class_written(control, flag_classes[i].class) &&
		    (nodes->w32_flags[n] & flag_classes[i].flag) != 0)
			return (false);
	}
	return (true);
}

/*
 * The WTL3132's own relations: its written bits; the pending instruction
 * formed at N - 1 once N > 0 and zero before; the bank it does not name,
 * and the slots of empty stages, zero in every node; mode_clock zero
 * until the mode is written and below N after; the WTL3164's code
 * register, status code clock and FPEX clock zero; temporaries 1 to 3.
 */
cm2_status_t
w32_check_state(const fpu_control_t *control, const fpu_nodes_t *nodes,
    uint32_t first, uint32_t count, uint64_t n, cm2_error_t *error)
{
	const fpu_pending_t *pending = &control->pending;
	uint32_t named_bank;

	if (control->written[1] != 0 || (control->written[0] >>
	    FPU_CLASS_W32_END) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: written "
		    "bits beyond the WTL3132's classes"));
	if (n == 0) {
		fpu_pending_t zero = { 0 };

		if (bcmp(pending, &zero, sizeof(zero)) != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: a "
			    "pending instruction before any word"));
	} else if (!pending->valid || pending->clock != n - 1) {
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: the "
		    "pending instruction is not the one formed at %llu",
		    (unsigned long long)(n - 1)));
	}
	/* The bus note is an fpu_bus_t by its field's width. */
	if ((pending->finishing_writes & FPU_WRITE_REG) == 0 &&
	    pending->finishing_reg != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: the "
		    "pending instruction names a finishing register it does "
		    "not write"));
	if (!fpu_class_written(control, FPU_CLASS_MODE) && control->mode != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: mode 0x%04x "
		    "with the mode's written bit clear", control->mode));
	if (!fpu_class_written(control, FPU_CLASS_MODE) ?
	    control->mode_clock != 0 : control->mode_clock >= n)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: "
		    "mode_clock %llu with the mode's written bit %s",
		    (unsigned long long)control->mode_clock,
		    fpu_class_written(control, FPU_CLASS_MODE) ? "set" :
		    "clear"));
	if (control->code_reg != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: a WTL3132 "
		    "with a code register"));
	if (control->code_clock != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: a WTL3132 "
		    "with a status code clock"));
	if (control->fpex_clock != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: a WTL3132 "
		    "with an FPEX clock"));
	for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++) {
		const fpu_result_t *stage = &control->result[p];

		if ((stage->writes & FPU_WRITE_TEMP) != 0 && stage->temp == 0)
			return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: "
			    "result stage %u writes temporary 0", p));
		if ((stage->writes & FPU_WRITE_STICKY) != 0 &&
		    (stage->writes & FPU_WRITE_STATUS) == 0)
			return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: "
			    "result stage %u is sticky without Status", p));
	}

	named_bank = pending->valid ? fpu_bank_position(pending->clock) :
	    FPU_BANKS;
	for (uint32_t node = first; node < first + count; node++) {
		if (!unwritten_zero(control, nodes, node))
			return (cm2_error_set(error, CM2_ERR_INVALID, "fpu: node "
			    "%u holds a value in a class its section has not "
			    "written", node));
		for (uint32_t b = 0; b < FPU_BANKS; b++) {
			if (b != named_bank && !bank_zero(nodes, node, b))
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "fpu: node %u holds operands in bank %u, "
				    "which no instruction names", node, b));
		}
		for (uint32_t p = 0; p < FPU_RESULT_STAGES; p++) {
			size_t at = fpu_at(node, FPU_RESULT_STAGES, p);

			if (!fpu_result_full(&control->result[p]) &&
			    (nodes->w32_result[at] != 0 ||
			    nodes->w32_result_flags[at] != 0))
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "fpu: node %u holds a value in empty "
				    "result stage %u", node, p));
		}
		for (uint32_t p = 0; p < FPU_DRIVE_STAGES; p++) {
			if (!control->drive[p].valid &&
			    nodes->w32_drive[fpu_at(node, FPU_DRIVE_STAGES,
			    p)] != 0)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "fpu: node %u holds a word in empty drive "
				    "stage %u", node, p));
		}
	}
	return (CM2_OK);
}

/* The names of F and the misc functions, for traces. */
static const char *const function_names[8] = {
	"misc", "fsubr", "fsub", "fadd", "reserved", "fmna", "fmns", "fmac",
};
static const char *const ioct_names[4] = {
	"nop", "floadrc", "fstore", "fload",
};
static const char *const abin_names[8] = {
	"c", "b", "t2", "t1", "t3", "reserved", "2.0", "0.0",
};
static const char *const adst_names[4] = { "t3", "t1", "t2", "none" };

size_t
w32_describe(const fpu_fields_t *fp, char *buf, size_t size)
{
	uint32_t instr = fp->instr;
	char static_part[48] = "", dynamic_part[112] = "";
	int length;

	if (fp->ld_stat)
		(void)snprintf(static_part, sizeof(static_part),
		    "wtl3132 static %s%s",
		    function_names[(instr >> STATIC_F_SHIFT) & 7],
		    (instr & STATIC_CWEN_N) != 0 ? " cwen-" : "");
	if (fp->dynamic)
		(void)snprintf(dynamic_part, sizeof(dynamic_part),
		    "wtl3132 dynamic aadd %u badd %u cadd %u abin %s adst %s "
		    "ioct %s%s%s", (instr >> DYNAMIC_AADD_SHIFT) & 31,
		    (instr >> DYNAMIC_BADD_SHIFT) & 31,
		    (instr >> DYNAMIC_CADD_SHIFT) & 31, abin_names[instr & 7],
		    adst_names[((instr & DYNAMIC_ADST1) != 0 ? 1 : 0) |
		    ((instr & DYNAMIC_ADST0) != 0 ? 2 : 0)],
		    ioct_names[(instr >> DYNAMIC_IOCT_SHIFT) & 3],
		    (instr & DYNAMIC_ENCN) != 0 ? " encn" : "",
		    (instr & DYNAMIC_MBIN_N) != 0 ? " mbin-c" : "");
	length = snprintf(buf, size, "%s%s%s", static_part,
	    fp->ld_stat && fp->dynamic ? "; " : "", dynamic_part);
	return (length < 0 ? 0 : (size_t)length);
}

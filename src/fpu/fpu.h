/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FPU models' interface to the SPRINT part (docs/design-fpu.md 7.1):
 * the WTL3132 and the WTL3164, each node's FPU beside its SPRINT chip,
 * run by the part through this header alone.
 *
 * An FPU is a function of its fields, its section's clock and its own
 * node state. The part owns the storage, the float bus, the status lines
 * and the order of the calls; the model owns the Weitek rules. Control
 * (the latches, the WTL3132's mode and pending instruction, the work in
 * flight and the section's written classes) follows from the fields and
 * the clock alone, so the part keeps it once per block, equal in every
 * block of a section, as fpu_control_t inside its own control state.
 * Data (registers, flags, status registers, the values of the work in
 * flight) is per node, in block-major arrays the part allocates.
 *
 * Work in flight sits in fixed stages of fpu_control_t, each selected by
 * the clock of the work it holds, so the stage a receive writes is free
 * by construction (invariant I5). A stage takes effect at the end of its
 * clock; settling applies the stages due before a clock, lazily, by the
 * rules an eager model applies every cycle (invariant I4).
 *
 * The control state's structs, fpu_control_t and the stages it holds, are
 * generated from the part's state schema (src/sprint/state.schema), whose
 * types header includes this one for the constants below; the models
 * include that types header for the structs.
 */

#ifndef CM2_FPU_FPU_H
#define CM2_FPU_FPU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/config.h>
#include <cm2/error.h>

#include "array/array_types.h"
#include "array/part.h"

/* The FPU fields of a bundle, which any SPRINT-OP may carry. */
typedef struct fpu_fields {
	bool		ld_stat;	/* LD STAT: load the static latch */
	bool		dynamic;	/* STALL negated: load the dynamic one */
	uint32_t	instr;		/* fp_instr<23:0> */
} fpu_fields_t;

/*
 * What a result writes. Each model uses its own subset, and the bits say
 * how a write is made, the same in every node of a section; the values
 * written are each node's own.
 */
#define FPU_WRITE_REG		0x001	/* register reg: the WTL3132's
					   result; the WTL3164's C value, the
					   ALU's */
#define FPU_WRITE_TEMP		0x002	/* temporary temp: WTL3132 1-3;
					   WTL3164 1 for T0, 2 for T1, from
					   the D value */
#define FPU_WRITE_FLAGS		0x004	/* WTL3132 Zero and Condition;
					   WTL3164 its exceptions into SR3 */
#define FPU_WRITE_STATUS	0x008	/* WTL3132 Status takes the bit */
#define FPU_WRITE_CODE		0x010	/* WTL3164 status code and FPEX */
#define FPU_WRITE_KEEP		0x020	/* WTL3132 flut: a floadrc does not
					   pre-empt its C write */
#define FPU_WRITE_CONDITION	0x040	/* WTL3132 Condition alone: fix and
					   float's range test under M1 */
#define FPU_WRITE_STICKY	0x080	/* WTL3132, with FPU_WRITE_STATUS:
					   Status ORs the bit in, as it does
					   with M8 clear, rather than taking
					   it */
#define FPU_WRITE_DREG		0x100	/* WTL3164 register dreg: the D
					   value, the multiplier's or the
					   divide unit's */
#define FPU_WRITE_CARRY		0x200	/* WTL3164 SR11 bit 4 */
#define FPU_WRITE_FPCN		0x400	/* WTL3164 SR11 bit 5 */
#define FPU_WRITE_TAKEN		0x800	/* WTL3164 SR11 bit 7 ORs the FPEX
					   bit */

#define FPU_RESULT_STAGES	3	/* at clock mod 3 */
#define FPU_LONG_STAGES		2	/* any one the current state leaves
					   empty */
#define FPU_DRIVE_STAGES	3	/* at clock mod 3 */
#define FPU_OPERANDS		3	/* the bus or stored word, A, B */
#define FPU_BANKS		2	/* WTL3132 operand banks, at the
					   forming word mod 2 */

/* A WTL3132 operand bank's slots, FPU_OPERANDS of them. */
#define FPU_OPERAND_WORD	0	/* the bus word, or the stored word */
#define FPU_OPERAND_A		1
#define FPU_OPERAND_B		2

/* Who drove the float bus in a word (design-sprint-fpu.md 6.6). */
typedef enum fpu_bus {
	FPU_BUS_SPRINT,			/* SPRINT's FB read */
	FPU_BUS_FPU,			/* the FPU's store */
	FPU_BUS_UNDRIVEN,		/* all ones */
	FPU_BUS_CONFLICT		/* both: SPRINT's word */
} fpu_bus_t;

/* A word nothing drives on the float bus (float-bus-undriven-ones). */
#define FPU_BUS_UNDRIVEN_WORD	UINT32_C(0xffffffff)

/*
 * The written classes of fpu_control_t.written: a bit per class of FPU
 * state, a class being what one load or result fills whole. Bits 0 to 2
 * are the two latches and the WTL3132's mode, then the configured
 * model's own classes. Every FPU write covers its whole section, so the
 * bits are the section's (design-fpu.md 5.2).
 */
#define FPU_CLASS_STATIC_LATCH	0
#define FPU_CLASS_DYNAMIC_LATCH	1
#define FPU_CLASS_MODE		2	/* WTL3132 only */
#define FPU_CLASS_W32_REG	3	/* + register, 32 of them */
#define FPU_CLASS_W32_TEMP	35	/* + temporary - 1, 3 of them */
#define FPU_CLASS_W32_ZERO	38
#define FPU_CLASS_W32_CONDITION	39
#define FPU_CLASS_W32_STATUS	40
#define FPU_CLASS_W32_END	41
#define FPU_CLASS_W64_REG	3	/* + 2 register + half, 64 */
#define FPU_CLASS_W64_X		67	/* + half: X's halves */
#define FPU_CLASS_W64_Y		69	/* + half: Y's halves */
#define FPU_CLASS_W64_T0	71
#define FPU_CLASS_W64_T1	72
#define FPU_CLASS_W64_SR	73	/* + register, 12 of them */
#define FPU_CLASS_W64_CODE	85	/* the status code */
#define FPU_CLASS_W64_CR	86	/* + byte: the code register's bytes
					   CR0 to CR5 */
#define FPU_CLASS_W64_END	92
#define FPU_CLASS_LOW_HALF	0	/* a 64-bit value's halves */
#define FPU_CLASS_HIGH_HALF	1

/*
 * The status lines 0 to 4 a node's FPU drives into SPRINT's status
 * transposer, as the board wires them (design-sprint-fpu.md 6.6): bit j
 * of fpu_status_lines()'s byte is line j.
 */
#define FPU_LINES		5

/* What a capture of the lines rests on, from fpu_status_lines(). */
#define FPU_LINES_UNWRITTEN	0x1	/* a line reads a class the section
					   has not written:
					   fpu-power-up-zero */
#define FPU_LINES_HELD		0x2	/* a WTL3164 code that landed more
					   than one word before:
					   wtl3164-status-lines */

/* The control state, generated from the part's schema. */
typedef struct fpu_control fpu_control_t;

/* What a model is created with; constant for the machine's life. */
typedef struct fpu_config {
	cm2_fpu_t	type;		/* CM2_FPU_WTL3132 or CM2_FPU_WTL3164 */
	uint32_t	nodes;		/* the machine's nodes */
	bool		host_fast;	/* fpu-host on in the machine's set */
} fpu_config_t;

/*
 * Each model's per-node arrays (design-fpu.md 5.2), block-major over the
 * whole machine: element k of a K-element field of node n at
 * fpu_at(n, K, k). The other model's pointers are NULL. A stage's slots
 * are indexed by its position (design-fpu.md 5.1). w32_operand holds
 * bank k's slot s at element FPU_OPERANDS * k + s; w64_xyt holds X, Y,
 * T0 and T1; w32_result_flags holds Zero, Condition and Status in bits
 * 0 to 2, w32_flags likewise.
 */
typedef struct fpu_nodes {
	uint32_t	*w32_reg, *w32_treg;
	uint8_t		*w32_flags;
	uint32_t	*w32_result, *w32_drive, *w32_operand;
	uint8_t		*w32_result_flags;
	uint64_t	*w64_reg, *w64_xyt;
	uint8_t		*w64_sr, *w64_lines;
	uint64_t	*w64_result_c, *w64_result_d, *w64_longop;
	uint8_t		*w64_result_exc, *w64_longop_exc;
	uint8_t		*w64_result_code, *w64_longop_code;
	uint32_t	*w64_drive;
	uint32_t	*load_value;	/* [b][FPU_LOADS_MAX][j]: scratch */
} fpu_nodes_t;

/* The nodes of a block, which the node arrays keep together. */
#define FPU_BLOCK_NODES	32

/* The index of element k of a K-element per-node field of node n. */
static inline size_t
fpu_at(uint32_t n, uint32_t elements, uint32_t k)
{
	return (((size_t)(n / FPU_BLOCK_NODES) * elements + k) *
	    FPU_BLOCK_NODES + n % FPU_BLOCK_NODES);
}

/* The most loads one word makes (design-fpu.md 5.3). */
#define FPU_LOADS_MAX	3

typedef enum fpu_load_target {
	FPU_LOAD_REG,			/* WTL3132 register; WTL3164 register
					   half or integer, by `part` */
	FPU_LOAD_STATUS,		/* WTL3132: fclsr clears Status */
	FPU_LOAD_X,			/* WTL3164 X, by `part` */
	FPU_LOAD_Y,			/* WTL3164 Y, by `part` */
	FPU_LOAD_SR,			/* WTL3164 status register `index` */
	FPU_LOAD_SR_CLEAR,		/* WTL3164 RESET: SR0 to SR11 zero */
	FPU_LOAD_SOURCE			/* WTL3164 the issue's source
					   exceptions: the value's bits 7:0
					   ORed into SR3, and where bit 8 is
					   set FPEX TAKEN set; FPEX written
					   in every node, bit 8 */
} fpu_load_target_t;

typedef enum fpu_load_part {
	FPU_PART_WORD,			/* the whole 32-bit word */
	FPU_PART_LOW,			/* bits 31:0 */
	FPU_PART_HIGH,			/* bits 63:32 */
	FPU_PART_INTEGER		/* bits 52:21, the rest cleared */
} fpu_load_part_t;

/* One load of a step: what it writes, its value per node elsewhere. */
typedef struct fpu_load {
	fpu_load_target_t target;
	fpu_load_part_t	part;
	uint8_t		index;		/* register or status register */
} fpu_load_t;

/*
 * The step's loads, applied by fpu_commit() in list order, on a WTL3164
 * after the stages due at the end of the word; load k's value for node n
 * sits in fpu_nodes_t.load_value at fpu_at(n, FPU_LOADS_MAX, k).
 */
typedef struct fpu_loads {
	uint8_t		nloads;		/* at most FPU_LOADS_MAX */
	fpu_load_t	load[FPU_LOADS_MAX];
} fpu_loads_t;

/*
 * Everything a model may reach while the part steps one range of one
 * section: nothing else. The part fills it for each call.
 */
typedef struct fpu_range {
	const fpu_config_t	*config;
	fpu_nodes_t		 nodes;
	uint32_t		 first;		/* the range's first node */
	uint32_t		 count;		/* nodes in the range */
	fpu_control_t		*control;	/* the range's first block's
						   control; settling rewrites
						   it, the receive reads it */
	fpu_control_t		*next;		/* the receive's next control */
	fpu_loads_t		*loads;		/* the receive's load list */
	array_step_t		*step;		/* records and stops; NULL
						   outside a receive */
	const array_action_t	*action;	/* the part's declaration */
} fpu_range_t;

/*
 * The work a dynamic word may stop on in the receive, for which the part
 * declares part-unmodeled (design-sprint-fpu.md 6.1).
 */
typedef enum fpu_may_stop {
	FPU_MAY_STOP_NONE,
	FPU_MAY_STOP_STATUS_LOAD,	/* wtl3164-status-load: a timing
					   setting other than cold boot's */
	FPU_MAY_STOP_CODE_LOAD,		/* wtl3164-code-load: code register
					   bytes that differ between nodes */
	FPU_MAY_STOP_COUNT
} fpu_may_stop_t;

/* Decode time. The work a dynamic word may stop on in the receive. */
fpu_may_stop_t	fpu_may_stop(const fpu_config_t *config,
		    const fpu_fields_t *fp);

/*
 * Bring the range to clock c (design-fpu.md 6.5): applies the results due
 * before c and, on a WTL3132, forms the instruction of cycle c - 1 when
 * the part did not act then. Rewrites the range's node state and
 * *control in place, records nothing, raises nothing, and does nothing
 * the second time. The part then copies *control into the range's other
 * blocks.
 */
void		fpu_settle(fpu_range_t *range, uint64_t c);

/*
 * Receive at clock c, on a settled range: whether the FPU drives the
 * float bus in word c, and if so each node's word in words[n - first].
 * Reads only.
 */
bool		fpu_bus_drive(const fpu_range_t *range, uint64_t c,
		    uint32_t *words);

/*
 * Receive at clock c, on a settled range: status lines 0 to 4 of each
 * node in lines[n - first], as the chip's outputs stand at the end of
 * cycle c - 1. Returns the FPU_LINES_ facts the lines rest on, which the
 * part records when a capture takes them. Reads only.
 */
uint32_t	fpu_status_lines(const fpu_range_t *range, uint64_t c,
		    uint8_t *lines);

/*
 * Receive at clock c, after SPRINT's operation (design-fpu.md 6.5): bus
 * holds each node's float-bus word in word c, bus[n - first], and source
 * who drove it. Writes only *next, which the caller starts as a copy of
 * *control, *loads and the slots of stages and banks that *control leaves
 * empty; records and stops through range->step.
 */
void		fpu_word(fpu_range_t *range, const fpu_fields_t *fp,
		    uint64_t c, const uint32_t *bus, fpu_bus_t source);

/*
 * Commit word c: on a WTL3164, apply the long and result stages with
 * clock c to the range's nodes and empty them in *range->control, the
 * control state being installed; then apply the load list, in list
 * order, so a load is the last writer of its word.
 */
void		fpu_commit(fpu_range_t *range, uint64_t c);

/*
 * Restore's relation check for one section's control and nodes
 * (design-fpu.md 5.4), against n, the section's count of clocked
 * bundles: CM2_ERR_INVALID naming the relation, the stage and the first
 * node that breaks it.
 */
cm2_status_t	fpu_check_state(const fpu_config_t *config,
		    const fpu_control_t *control, const fpu_nodes_t *nodes,
		    uint32_t first, uint32_t count, uint64_t n,
		    cm2_error_t *error);

/*
 * The trace's comment for a word's FPU fields: the fields by the
 * model's names, at most size - 1 characters and a NUL, ASCII only.
 * Returns the length it would have written, as snprintf() does.
 */
size_t		fpu_describe(const fpu_config_t *config,
		    const fpu_fields_t *fp, char *buf, size_t size);

/*
 * Storage. The bytes of the configured model's node arrays for a
 * machine of `blocks` blocks, scratch included, and the arrays placed in
 * one zeroed allocation of that size, aligned for 64-bit elements. For
 * CM2_FPU_NONE, 0 bytes and every pointer NULL.
 */
size_t		fpu_node_arrays_bytes(cm2_fpu_t type, uint32_t blocks);
void		fpu_node_arrays_place(cm2_fpu_t type, uint32_t blocks,
		    void *base, fpu_nodes_t *nodes);

#endif /* CM2_FPU_FPU_H */

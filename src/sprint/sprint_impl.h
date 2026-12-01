/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * What the SPRINT part's files share (docs/design-sprint-fpu.md): the
 * decoded word, the registers' layouts, the classes of state the written
 * bits name, the node arrays, the step's scratch and the schema's
 * context. Only src/sprint and SPRINT's own tests include it.
 */

#ifndef CM2_SPRINT_SPRINT_IMPL_H
#define CM2_SPRINT_SPRINT_IMPL_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/config.h>
#include <cm2/inference.h>

#include "array/array_types.h"
#include "array/part.h"
#include "fpu/fpu.h"
#include "sprint/sprint.h"
#include "sprint/sprint_state_types_gen.h"

/* A node is two chips, 32 processors; a block 32 nodes. */
#define SPRINT_BLOCK_NODES	32
#define SPRINT_MAX_NODES	2048
#define SPRINT_MAX_BLOCKS	(SPRINT_MAX_NODES / SPRINT_BLOCK_NODES)
#define SPRINT_TRANSPOSERS	4	/* A to D; D only on version 2 */
#define SPRINT_ROWS		32	/* a transposer's rows and pointers */
#define SPRINT_SLICES		13	/* the status transposer's slices */
#define SPRINT_REGISTERS	10	/* SPRINT-RUG registers 0 to 9 */
#define SPRINT_REG_RAS_CAS	7	/* the RAS/CAS register */

/* SPRINT-OP, microword bits 87:85 [research/microword-fields.txt]. */
typedef enum sprint_op {
	SPRINT_OP_NOP, SPRINT_OP_SOP, SPRINT_OP_LBL, SPRINT_OP_LBH,
	SPRINT_OP_RUG, SPRINT_OP_ISOP		/* 6 and 7 stop at decode */
} sprint_op_t;

/* What a transfer names, by the 1991 device decoding. */
typedef enum sprint_device {
	SPRINT_DEV_SINK, SPRINT_DEV_BYPASS, SPRINT_DEV_STATUS,
	SPRINT_DEV_TA, SPRINT_DEV_TB, SPRINT_DEV_TC, SPRINT_DEV_TD,
	SPRINT_DEV_CONDITION
} sprint_device_t;

#define SPRINT_DEVICES		8

/* Pointer control; the value 3 is reserved and stops at decode. */
typedef enum sprint_pc {
	SPRINT_PC_NOP, SPRINT_PC_POST_ADD, SPRINT_PC_POST_CLEAR
} sprint_pc_t;

#define SPRINT_PC_RESERVED	3

/* One bus transfer of an SOP or ISOP. */
typedef struct sprint_transfer {
	bool		active;		/* moves data or a pointer */
	bool		drive;		/* SPRINT drives the bus (a "read") */
	sprint_device_t	device;
	sprint_pc_t	pc;
} sprint_transfer_t;

/* One decoded word: the operation's own fields, then the FPU's. */
typedef struct sprint_cycle {
	sprint_op_t	op;
	union {
		struct {			/* SPRINT_OP_SOP */
			sprint_transfer_t mb, fb;
			bool		sb_write;	/* capture status */
			sprint_pc_t	sb_pc;		/* status pointer */
		} sop;
		struct {			/* SPRINT_OP_ISOP */
			sprint_transfer_t mb;
			sprint_transfer_t offset;	/* offset bus read */
			bool		odd;		/* EVEN-ODD */
		} isop;
		struct {			/* SPRINT_OP_RUG */
			uint8_t		reg;		/* 0 to 9 */
			bool		read;		/* register to bypass */
			bool		mb_enable;
		} rug;
		uint16_t	data;		/* SPRINT_OP_LBL and _LBH */
	} u;
	bool		unused_set;	/* the layout's unused bits were set */
	fpu_fields_t	fp;		/* the FPU fields: design-fpu.md 7.1 */
} sprint_cycle_t;

/*
 * Register 3, the status register: the four memory-check flags, the
 * floating-point exception and the VP error, and each half's syndrome
 * [ARC61 tape 2, cm-optional
 * defs/beta/f6101/sprint-chip-specification.sbin4; research survey 44].
 */
#define SPRINT_STATUS_SBE(half)		(UINT32_C(0x01) << (half))
#define SPRINT_STATUS_DBE(half)		(UINT32_C(0x04) << (half))
#define SPRINT_STATUS_FLOAT_EXCEPTION	UINT32_C(0x10)
#define SPRINT_STATUS_VP_ERROR		UINT32_C(0x20)
#define SPRINT_STATUS_SYNDROME_SHIFT(half)	(6U + 6U * (half))
#define SPRINT_STATUS_SYNDROME_MASK(half)				\
	(UINT32_C(0x3f) << SPRINT_STATUS_SYNDROME_SHIFT(half))

/*
 * Register 4, the configuration register, from bit 0 [same
 * specification]. Bits 15:12, the serial number, read from the version
 * and are never stored.
 */
#define SPRINT_CONFIG_ERROR_ENABLE	UINT32_C(0x00001)
#define SPRINT_CONFIG_GLOBAL_ENABLE	UINT32_C(0x00002)
#define SPRINT_CONFIG_ERR_ON_SBE	UINT32_C(0x00004)
#define SPRINT_CONFIG_ERR_ON_DBE	UINT32_C(0x00008)
#define SPRINT_CONFIG_ERR_ON_VP		UINT32_C(0x00010)
#define SPRINT_CONFIG_ERR_ON_FE		UINT32_C(0x00020)
#define SPRINT_CONFIG_SIGNAL_FE		UINT32_C(0x00040)
#define SPRINT_CONFIG_MEMORY_SHIFT	7	/* bits 8:7, the memory size */
#define SPRINT_CONFIG_MEMORY_MASK	UINT32_C(0x00180)
#define SPRINT_CONFIG_FUNCTIONAL_TEST	UINT32_C(0x00200)
#define SPRINT_CONFIG_PARAMETRIC_TEST	UINT32_C(0x00400)
#define SPRINT_CONFIG_EVEN_ODD		UINT32_C(0x00800)
#define SPRINT_CONFIG_SERIAL_SHIFT	12	/* bits 15:12 */
#define SPRINT_CONFIG_AB_SCRATCH	UINT32_C(0x10000)
#define SPRINT_CONFIG_FB_WRITE_COND	UINT32_C(0x20000)
#define SPRINT_CONFIG_FB_READ_COND	UINT32_C(0x40000)
#define SPRINT_CONFIG_STORED		UINT32_C(0x70fff)
/* The memory-size value the definitions reserve. */
#define SPRINT_CONFIG_MEMORY_RESERVED	3U

/* What the last SPRINT word did, for the adjacent-word rule. */
#define SPRINT_LAST_MB_TA	0x01	/* an MB write of transposer A */
#define SPRINT_LAST_MB_TB	0x02	/* of transposer B */
#define SPRINT_LAST_MB_TC	0x04	/* of transposer C */
#define SPRINT_LAST_MB_TD	0x08	/* of transposer D */
#define SPRINT_LAST_MB_COND	0x10	/* of the condition register */
#define SPRINT_LAST_RUG_WRITE	0x20	/* a SPRINT-RUG write */
#define SPRINT_LAST_SOP		0x40	/* an SOP or ISOP */

/*
 * A formed address (design-sprint-fpu.md 6.5), as address formation
 * returns it and the pipeline's effects carry it: the 20-bit address in
 * bits 19:0 and how it was formed, the SPRINT_IA_ flags, above them.
 */
#define SPRINT_ADDRESS_MASK	UINT32_C(0xfffff)
#define SPRINT_IA_FLAGS_SHIFT	20

/* How a formed address was formed, kept with it. */
#define SPRINT_IA_BAD		0x1	/* out of range: VP-SCRATCH, bad */
#define SPRINT_IA_BOUND_EQUAL	0x2	/* the offset equalled the bound */
#define SPRINT_IA_OFFSET_SOURCE	0x4	/* sprint-offset-source applied */

/*
 * A flag of the landed address alone: it landed at the end of a word
 * that wrote register 7, and RAS/CAS kept it over the written value
 * (sprint-ras-cas-order). Formation never sets it, so the pipeline's
 * flags never hold it.
 */
#define SPRINT_RAS_CAS_OVER_WRITE	0x8

/*
 * The classes of SPRINT state the written bits name: what one load fills
 * whole (5.3, invariant I12). Registers 0 to 4 and 7 to 9, each pointer
 * of register 5 and the status pointer, each half of the bypass, the
 * condition register, each transposer row and each status slice.
 */
enum {
	SPRINT_CLASS_VP_BASE,
	SPRINT_CLASS_VP_SIZE,
	SPRINT_CLASS_VP_SCRATCH,
	SPRINT_CLASS_STATUS,
	SPRINT_CLASS_CONFIG,
	SPRINT_CLASS_RAS_CAS,
	SPRINT_CLASS_FB_LOW,
	SPRINT_CLASS_FB_HIGH,
	SPRINT_CLASS_POINTER,		/* + transposer, 4 of them */
	SPRINT_CLASS_STATUS_POINTER = SPRINT_CLASS_POINTER + 4,
	SPRINT_CLASS_BYPASS_LOW,
	SPRINT_CLASS_BYPASS_HIGH,
	SPRINT_CLASS_CONDITION,
	SPRINT_CLASS_ROW,		/* + 32 transposer + row, 128 */
	SPRINT_CLASS_SLICE = SPRINT_CLASS_ROW + SPRINT_TRANSPOSERS *
	    SPRINT_ROWS,		/* + slice, 13 */
	SPRINT_CLASSES = SPRINT_CLASS_SLICE + SPRINT_SLICES
};

_Static_assert(SPRINT_CLASSES == 157, "157 classes of SPRINT state");
_Static_assert(SPRINT_CLASSES <= 64 * 3, "the written bits hold them");

/*
 * Every per-node field of SPRINT's state, once (5.3):
 * X(FIELD, name, type) for the schema's node field SPRINT_NODE_FIELD_FIELD
 * (src/sprint/state.schema), whose member `name` of sprint_node_t holds
 * the node's elements and whose node array is the member `name` of
 * sprint_nodes_t, with elements of `type`. The node arrays, their
 * allocation and the gather and scatter of a node's saved element are
 * made from this list and the schema's field table (sprint.c), so a field
 * is stored, allocated, saved and restored with no other edit, and
 * sprint.c checks when it compiles that the list names every SPRINT
 * field of the node owner once.
 */
#define SPRINT_NODE_ARRAYS(X)						\
	X(VP_BASE, vp_base, uint32_t)		/* register 0 */	\
	X(VP_SIZE, vp_size, uint32_t)		/* register 1 */	\
	X(VP_SCRATCH, vp_scratch, uint32_t)	/* register 2 */	\
	X(STATUS, status, uint32_t)		/* register 3 */	\
	X(CONFIG, config, uint32_t)		/* register 4, stored */ \
	X(PTR, ptr, uint8_t)			/* register 5: 4 */	\
	X(STATUS_PTR, status_ptr, uint8_t)	/* register 6 */	\
	X(RAS_CAS, ras_cas, uint32_t)		/* register 7, landed */ \
	X(RAS_CAS_FLAGS, ras_cas_flags, uint8_t) /* SPRINT_IA_, OVER_WRITE */ \
	X(FB_LOW, fb_low, uint16_t)		/* register 8 */	\
	X(FB_HIGH, fb_high, uint16_t)		/* register 9 */	\
	X(BYPASS, bypass, uint32_t)					\
	X(CONDITION, condition, uint32_t)				\
	X(ROWS, rows, uint32_t)			/* 4 x 32 */		\
	X(SLICES, slices, uint32_t)		/* 13 */		\
	X(IA_ADDR, ia_addr, uint32_t)		/* in flight */		\
	X(IA_FLAGS, ia_flags, uint8_t)		/* its SPRINT_IA_ bits */

/*
 * The node arrays, each over blocks * 32 nodes, laid out block-major:
 * element k of node 32b + j at (b * K + k) * 32 + j for a field of K
 * elements, so a scalar field is indexed by the node. The nodes past the
 * machine's in a partial block stay zero.
 */
#define SPRINT_NODE_ARRAY_MEMBER(field, name, type)	type *name;
typedef struct sprint_nodes {
	SPRINT_NODE_ARRAYS(SPRINT_NODE_ARRAY_MEMBER)
} sprint_nodes_t;
#undef SPRINT_NODE_ARRAY_MEMBER

/*
 * The same arrays, read-only: what the receive reads the state before
 * the step through (invariant I2), and what every other reader takes. A
 * const sprint_nodes_t would not do, since only its pointers, not the
 * elements they point to, would be const.
 */
#define SPRINT_NODE_ARRAY_READER(field, name, type)	const type *name;
typedef struct sprint_nodes_view {
	SPRINT_NODE_ARRAYS(SPRINT_NODE_ARRAY_READER)
} sprint_nodes_view_t;
#undef SPRINT_NODE_ARRAY_READER

/* The read-only view of the node arrays. */
static inline sprint_nodes_view_t
sprint_nodes_view(const sprint_nodes_t *nodes)
{
	sprint_nodes_view_t view;

#define SPRINT_NODE_ARRAY_VIEW(field, name, type)	view.name = nodes->name;
	SPRINT_NODE_ARRAYS(SPRINT_NODE_ARRAY_VIEW)
#undef SPRINT_NODE_ARRAY_VIEW
	return (view);
}

/* The index of element k of a K-element field of node n. */
static inline uint32_t
sprint_at(uint32_t n, uint32_t elements, uint32_t k)
{
	return (((n / SPRINT_BLOCK_NODES) * elements + k) *
	    SPRINT_BLOCK_NODES + n % SPRINT_BLOCK_NODES);
}

/* Row r of transposer d of node n. */
static inline uint32_t
sprint_row_at(uint32_t n, uint32_t d, uint32_t r)
{
	return (sprint_at(n, SPRINT_TRANSPOSERS * SPRINT_ROWS,
	    d * SPRINT_ROWS + r));
}

/*
 * An effect: one per-node field the step changes, with the range's next
 * values in the effect buffer, one per node, or for a pointer the control
 * commit applies to each node's pointer. Commit applies the device
 * and register writes first, at the pointers before the step, then the
 * pointers, then the formed address, so the order of the list within
 * each group does not matter: decode stops a word whose writes meet.
 *
 * An effect marked selected_only acts only in the nodes an ISOP selects,
 * as the work's selected[] records them: an ISOP's memory-bus transfer,
 * which a deselected SPRINT does not make [VAS87 p. 13]. Its written bits
 * follow only in a block whose every node it acts in.
 */
typedef enum sprint_effect_kind {
	SPRINT_EFFECT_BYPASS,		/* the next bypass, arg the halves
					   written, SPRINT_BYPASS_ */
	SPRINT_EFFECT_CONDITION,	/* the next condition register */
	SPRINT_EFFECT_ROW,		/* row p of transposer arg, p its
					   pointer */
	SPRINT_EFFECT_SLICE,		/* slice p, p the status pointer,
					   when p < 13 */
	SPRINT_EFFECT_CAPTURE,		/* bit p of each slice j < 13 from
					   bit j of the value */
	SPRINT_EFFECT_STATUS,		/* the next register 3, arg
					   SPRINT_STATUS_ */
	SPRINT_EFFECT_REGISTER,		/* register arg: 0-2, 4-9 */
	SPRINT_EFFECT_POINTER,		/* pointer arg (0-3, or 4 for the
					   status pointer) by control pc */
	SPRINT_EFFECT_FORMED		/* an address formed: bits 19:0, its
					   SPRINT_IA_ flags in 22:20 */
} sprint_effect_kind_t;

#define SPRINT_POINTER_STATUS	4	/* the status pointer's arg */

/*
 * How a status effect makes the next status: a load check's flags merged
 * into the old status, which writes no class, or a register-3 write,
 * which writes the status.
 */
#define SPRINT_STATUS_MERGE	0
#define SPRINT_STATUS_REPLACE	1

/* The halves of the bypass a bypass effect writes: its written bits. */
#define SPRINT_BYPASS_LOW	1	/* bits 15:0: LBL */
#define SPRINT_BYPASS_HIGH	2	/* bits 31:16: LBH */
#define SPRINT_BYPASS_WHOLE	3	/* every other bypass write */

typedef struct sprint_effect {
	uint8_t		kind;		/* sprint_effect_kind_t */
	uint8_t		arg;
	uint8_t		pc;		/* sprint_pc_t, for a pointer */
	bool		selected_only;	/* only where an ISOP selects */
} sprint_effect_t;

/*
 * The most effects a word makes, the largest row of sprint_xfer.c's
 * table of 5.3, which checks it when it compiles: an SOP's.
 */
#define SPRINT_EFFECTS_MAX	8

/*
 * What a receive leaves for its range's commit, kept in the range's
 * first block: the effects, whether the address in flight lands at the
 * end of the word, and the next control state.
 */
typedef struct sprint_pending {
	bool		 valid;
	uint8_t		 count;
	sprint_effect_t	 effect[SPRINT_EFFECTS_MAX];
	bool		 land;
	sprint_control_t next;
	fpu_loads_t	 fpu_loads;	/* the FPU model's loads (6.9) */
} sprint_pending_t;

/* What a node's load check found in the word's lanes. */
typedef struct sprint_lane_check {
	uint32_t	set;		/* status flags it sets */
	uint32_t	syndromes;	/* each half's syndrome field, or 0 */
} sprint_lane_check_t;

/* The step's scratch, never state. */
typedef struct sprint_work {
	sprint_pending_t *pending;	/* per block */
	uint32_t	 *values;	/* [b][k][j]: effect k's values */
	uint32_t	 *words;	/* per node: the resolved lanes */
	sprint_lane_check_t *checks;	/* per node: its load check */
	uint8_t		 *syndromes;	/* 2 per node */
	bool		 *selected;	/* per node: an ISOP selects it */
	uint32_t	 *fpu_drive;	/* per node: the FPU's store word */
	uint8_t		 *fpu_lines;	/* per node: FPU status lines 0-4 */
	uint32_t	 *float_bus;	/* per node: the float bus (6.6) */
	uint32_t	 *offset_word;	/* per node: the offset bus's word */
} sprint_work_t;

/*
 * Where effect k's value for node n waits between the receive and the
 * commit: each block keeps SPRINT_EFFECTS_MAX rows of one value a node.
 */
static inline uint32_t *
sprint_value_slot(const sprint_work_t *work, uint32_t k, uint32_t n)
{
	return (&work->values[((n / SPRINT_BLOCK_NODES) * SPRINT_EFFECTS_MAX +
	    k) * SPRINT_BLOCK_NODES + n % SPRINT_BLOCK_NODES]);
}

/*
 * The context of the state schema (src/sprint/state.schema): the
 * machine's variant and sizes, and for a restore's relations each
 * section's count of clocked bundles.
 */
typedef struct sprint_context {
	cm2_sprint_t	version;
	cm2_fpu_t	fpu;
	uint32_t	nodes;
	uint32_t	blocks;
	uint32_t	sections;
	uint64_t	clocks[CM2_ARRAY_MAX_SECTIONS];
} sprint_context_t;

/*
 * The part's storage as the files beside sprint.c reach it to change it:
 * what the private sprint_t keeps, which sprint.c alone sees, for a
 * commit or a restore.
 */
typedef struct sprint_store {
	const sprint_config_t	*config;
	sprint_nodes_t		*nodes;
	sprint_block_t		*blocks;	/* written bits */
	uint8_t			*armed;		/* arming summaries */
} sprint_store_t;

/* Transposer d's pointer in node n, from the node arrays' ptr. */
static inline uint32_t
sprint_pointer(const uint8_t *ptr, uint32_t n, uint32_t d)
{
	return (ptr[sprint_at(n, SPRINT_TRANSPOSERS, d)]);
}

/* The transposers a version has: A to C, or A to D. */
static inline uint32_t
sprint_transposers(cm2_sprint_t version)
{
	return (version == CM2_SPRINT_VERSION_2 ? SPRINT_TRANSPOSERS :
	    SPRINT_TRANSPOSERS - 1);
}

/* --- sprint_instr.c: the layouts and the chart ----------------------- */

/* The slot's packing of a word's raw fields, which unpack reads. */
uint64_t	sprint_cycle_pack(const cm2_cycle_fields_t *fields);

/* The decoded word of a slot sprint_decode() filled. */
void		sprint_cycle_unpack(const array_part_cycle_t *slot,
		    sprint_cycle_t *cycle);

/* Whether an SOP's two active transfers form a pair TMC's July 1987
   chart calls undefined [VAS87 p. 28]. */
bool		sprint_chart_undefined(const sprint_cycle_t *cycle);

/*
 * Whether an operation takes fields from INSTR, which its action
 * declares as reads_instr: an operation with a layout above.
 */
bool		sprint_op_reads_instr(sprint_op_t op);

/* A transposer's companion: A and C, B and D [CMIS p. 9]. */
sprint_device_t	sprint_companion(sprint_device_t device);

/* --- sprint_decode.c: decode, the action and decode-time stops ------- */

/* The decode hook: the slot and the action from the fields. */
void		sprint_decode(const void *config,
		    const cm2_cycle_fields_t *fields,
		    array_part_cycle_t *slot);

/*
 * The control each pointer of an executing SOP moves by, 0 for none:
 * pc[d] for transposer d's, pc[SPRINT_POINTER_STATUS] for the status
 * pointer's. Returns whether equal controls met on one pointer,
 * which moves it once (sprint-pointer-once).
 */
bool		sprint_sop_moves(const sprint_cycle_t *cycle,
		    uint8_t pc[SPRINT_TRANSPOSERS + 1]);

/* Whether a word latches the memory lanes into SPRINT and checks them:
   an active MB write of a device, or a SPRINT-RUG write with MB-ENABLE. */
bool		sprint_loads_lanes(const sprint_cycle_t *cycle);

/*
 * Whether a word is an SOP's or ISOP's active MB write of the sink,
 * active only by its pointer control: it latches nothing, but reads the
 * lanes' check to learn whether a result rests on sprint-sink-device.
 * Decode declares the read and the receive makes it by this one test.
 */
bool		sprint_mb_sink_write(const sprint_cycle_t *cycle);

/* Whether a word drives the memory lanes: an active MB read, or a
   SPRINT-RUG read with MB-ENABLE. */
bool		sprint_drives_lanes(const sprint_cycle_t *cycle);

/*
 * Whether the float bus, and the offset bus that every float-bus read
 * and every ISOP's offset read drives, has a path to a device: every
 * device but the status transposer and the condition register. A
 * transfer of either on those buses latches nothing, drives nothing,
 * forms no address and moves no pointer (sprint-fb-no-path, 6.3, 6.5).
 */
static inline bool
sprint_float_bus_path(sprint_device_t device)
{
	return (device != SPRINT_DEV_STATUS && device != SPRINT_DEV_CONDITION);
}

/*
 * The pointer one of an ISOP's transfers, its memory-bus transfer or its
 * offset read, moves by its control, as a pointer effect names it (0 to
 * 3), or -1 for none: the sink's control moves transposer A's pointer
 * and a transposer's its own; the bypass and the condition register have
 * no pointer; an ISOP never moves the status pointer (sprint-isop-status);
 * and the offset read has no path to the status transposer
 * (sprint_float_bus_path()).
 */
int		sprint_isop_transfer_pointer(const sprint_transfer_t *transfer);

/* --- sprint_xfer.c: the words on node state, effects, registers ------ */

/*
 * The nodes of the range a receive reads and records for (6.5): every
 * node, or, in an ISOP's memory-bus transfer, which a deselected SPRINT
 * does not make [VAS87 p. 13], the selected nodes, or, for the bypass a
 * deselected SPRINT drives for an MB read instead, the deselected nodes,
 * as the work's selected[] holds them. Zero, the bzero'd value, is every
 * node.
 */
typedef enum sprint_scope {
	SPRINT_SCOPE_ALL = 0,
	SPRINT_SCOPE_SELECTED,
	SPRINT_SCOPE_DESELECTED
} sprint_scope_t;

/*
 * One range's receive (6.2): the view through which sprint_xfer.c runs a
 * word. It holds the state before the step read-only, so a transfer
 * writes nothing but the range's pending effects and next values in the
 * work's buffer (invariant I2); sprint.c settles the range before it
 * makes the view and installs the next control state after.
 */
typedef struct sprint_receive {
	const sprint_config_t	*config;
	const sprint_nodes_view_t *nodes;
	const sprint_block_t	*blocks;	/* written bits */
	sprint_work_t		*work;
	array_step_t		*step;
	const array_action_t	*action;
	sprint_cycle_t		 cycle;
	array_range_t		 range;
	uint32_t		 first;		/* the range's nodes */
	uint32_t		 end;
	uint64_t		 clock;		/* the section clock c */
	sprint_control_t	 control;	/* settled to c */
	sprint_pending_t	*pending;	/* emptied for the word */
	bool			 words;		/* the lanes were read */
	sprint_scope_t		 scope;		/* the nodes it reads for */
	/*
	 * The SPRINT_LAST_ facts of the SPRINT word in the bundle just
	 * before this one in the section, or 0 when that bundle had none.
	 */
	uint8_t			 last_facts;
	/*
	 * The FPU's outputs in the word (6.6, 6.9): whether a store's word
	 * is due on the float bus, in the work's fpu_drive; the status
	 * lines in its fpu_lines, 0 on a machine without FPUs, and the
	 * FPU_LINES_ facts a capture of them records.
	 */
	bool			 fpu_drives;
	uint32_t		 fpu_lines_facts;
	/* Who drives the float bus in the word, from sprint_float_bus(). */
	fpu_bus_t		 float_source;
} sprint_receive_t;

/*
 * The float bus in the word (6.6), from the state before the step: each
 * node's word in the work's float_bus and who drove it in
 * r->float_source. SPRINT's word in an SOP that reads a device with a
 * path onto the bus, the FPU's store word otherwise, all ones when
 * neither drives it; SPRINT's word when both do. On a machine without
 * FPUs only an FB write reads the bus, so a word without one leaves the
 * words unformed, though r->float_source is set. The word on the offset
 * bus, from an SOP's FB read or an ISOP's offset read, goes into the
 * work's offset_word, the offsets of its addresses (6.5). Precedes
 * sprint_receive_word(), which reads them.
 */
void		sprint_float_bus(sprint_receive_t *r);

/*
 * Run the word on the range: its effects into the pending element, its
 * outputs raised, its records made; *facts takes its SPRINT_LAST_ bits.
 * Fails the step for an operation that never reaches the receive.
 */
void		sprint_receive_word(sprint_receive_t *r, uint8_t *facts);

/*
 * The word node n drives on the memory lanes in a word that drives them:
 * an MB read's device word, or the old bypass under a SPRINT-RUG read
 * with MB-ENABLE, from the state before the step.
 */
uint32_t	sprint_drive_word(const sprint_nodes_view_t *nodes,
		    const sprint_cycle_t *cycle, uint32_t n);

/* The 32 rows of transposer d in node n, gathered. */
void		sprint_gather_rows(const sprint_nodes_view_t *nodes, uint32_t n,
		    uint32_t d, uint32_t rows[SPRINT_ROWS]);

/*
 * The written class SPRINT-RUG register reg, below 10, loads whole, or
 * -1 for register 5, which loads the class of each pointer.
 */
int		sprint_register_class(uint32_t reg);

/* The bits a SPRINT-RUG write of register reg, below 10, stores. */
uint32_t	sprint_write_mask(cm2_sprint_t version, uint32_t reg);

/*
 * Store value, as a register effect carries it, in register reg of
 * node n: the one writer of SPRINT-RUG's registers.
 */
void		sprint_store_register(const sprint_store_t *store, uint32_t n,
		    uint32_t reg, uint32_t value);

/* --- sprint_status.c: checks, outputs, arming and written bits ------- */

/*
 * One half's load check: the data the load uses and what it adds
 * to register 3, from the half's data lanes and syndrome.
 */
typedef struct sprint_check {
	uint16_t	data;		/* corrected where a column matches */
	uint32_t	set;		/* status flags to set */
	uint32_t	syndrome;	/* 0, or the half's syndrome field */
} sprint_check_t;

sprint_check_t	sprint_load_check(uint16_t data, uint8_t syndrome,
		    uint32_t half);

/*
 * What a word detected in one node, the error conditions of the outputs'
 * formula, as SPRINT_ARMED_ bits.
 */
#define SPRINT_ARMED_SBE	0x1	/* single-bit memory error */
#define SPRINT_ARMED_DBE	0x2	/* double-bit memory error */
#define SPRINT_ARMED_VP		0x4	/* VP error */
#define SPRINT_ARMED_FE		0x8	/* floating-point exception */

/* The conditions a load check's status flags detect. */
uint8_t		sprint_detected(uint32_t set);

/* The error output for detections under a configuration. */
bool		sprint_error_output(uint32_t config, uint8_t detected);

/* The global output of an SOP or ISOP word. */
bool		sprint_global_output(uint32_t config, uint32_t status);

/* The conditions one node's configuration arms. */
uint8_t		sprint_armed(uint32_t config);

/* A block's arming summary: what its nodes' enables arm (6.11). */
uint8_t		sprint_block_armed(const sprint_config_t *config,
		    const sprint_nodes_view_t *nodes, uint32_t block);

/*
 * The one writer of node n's configuration register, by a commit or a
 * restore: it keeps the stored bits and recomputes the node's block's
 * arming summary, so the summary follows every change of the enables.
 */
void		sprint_store_config(const sprint_store_t *store, uint32_t n,
		    uint32_t value);

/* Whether block b has written class `class`, and setting it (I12). */
bool		sprint_class_written(const sprint_block_t *blocks,
		    uint32_t block, uint32_t class);
void		sprint_set_written(sprint_block_t *blocks, uint32_t block,
		    uint32_t class);

/*
 * The written bits one effect sets in block b, before the effect is
 * applied (invariant I12).
 */
void		sprint_effect_written(const sprint_store_t *store,
		    const sprint_effect_t *effect, uint32_t block);

/* --- sprint_indirect.c: address formation ---------------------------- */

/*
 * The address a node forms from offset o: o's bits 19:0, the
 * condition bit at the source's pointer, and the node's registers 0 to
 * 2 and configuration. Returns the address in bits 19:0 and its
 * SPRINT_IA_ flags in bits 22:20.
 */
uint32_t	sprint_form_address(uint32_t offset, bool condition,
		    uint32_t vp_base, uint32_t vp_size, uint32_t vp_scratch,
		    uint32_t config);

/*
 * Whether an ISOP whose EVEN-ODD bit is odd selects a node whose
 * configuration is config: the bit equals configuration bit 11
 * [VAS87 p. 13].
 */
bool		sprint_isop_selects(bool odd, uint32_t config);

/* --- sprint_alloc.c: the part's heap ---------------------------------- */

/*
 * A zeroed block of bytes, or NULL when the host refuses it, and its
 * release, NULL allowed: the one source and sink of the part's heap.
 */
void		*sprint_alloc(size_t bytes);
void		sprint_free(void *block);

#endif /* CM2_SPRINT_SPRINT_IMPL_H */

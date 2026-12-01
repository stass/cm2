/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The array side's internal vocabulary: the decoded cycle, the actions a
 * cycle selects from the decode tables, selections, marks and stops.
 *
 * A bundle reaches the chips only as decoded cycles. array_decode() turns
 * one section record's cycle fields into an array_cycle_t: one entry of
 * each decode table (an action), each part's slot, the row and the write
 * enables. An action names what the cycle does to one kind of state and
 * declares everything else that can follow from it: the stops and error
 * codes it can raise, the buses it drives, the part it involves and the
 * items it reads and loads. Whatever a step does beyond its state writes
 * (raise a stop or an error, drive a bus) it does through an action that
 * declares it, and the marks of a bundle are derived from the same
 * declarations, so no list of what a cycle can do is kept anywhere else.
 */

#ifndef CM2_ARRAY_TYPES_H
#define CM2_ARRAY_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/inference.h>

/* The CM opcodes, numbered as the chips' three OP pins [BETA p. 7]. */
typedef enum array_op {
	ARRAY_OP_NOP,
	ARRAY_OP_LOADA,
	ARRAY_OP_LOADB,
	ARRAY_OP_STORE,
	ARRAY_OP_READ,
	ARRAY_OP_LOADI,
	ARRAY_OP_ROUTE,
	ARRAY_OP_RUG,
	ARRAY_OP_COUNT
} array_op_t;

/*
 * A RUG operation, numbered by R/W + 2 A/C + 4 NEWS, the values of
 * INSTR<2:0> [BETA pp. 7, 9-10].
 */
typedef enum array_rug_op {
	ARRAY_RUG_W_C,		/* register <- C, A <- memory */
	ARRAY_RUG_R_C,		/* C <- register, memory <- flip(A) */
	ARRAY_RUG_W_A,		/* register <- A, C <- memory */
	ARRAY_RUG_R_A,		/* A <- register, memory <- flip(C) */
	ARRAY_RUG_RESERVED_4,	/* write, C, NEWS: modeled stop */
	ARRAY_RUG_NEWS,		/* R and cube-in <- memory */
	ARRAY_RUG_RESERVED_6,	/* write, A, NEWS: no-op, an inference */
	ARRAY_RUG_CUBE,		/* cube-in <- memory */
	ARRAY_RUG_OP_COUNT
} array_rug_op_t;

/*
 * The two cube groups CUBE-CNTL names, as bits: the group it calls even,
 * the chips whose physical address has an even number of 1s, and the
 * group it calls odd (inference cube-chip-parity, design-array.md 6.9).
 */
#define ARRAY_CUBE_GROUP_EVEN	0x1
#define ARRAY_CUBE_GROUP_ODD	0x2
#define ARRAY_CUBE_GROUPS	(ARRAY_CUBE_GROUP_EVEN | ARRAY_CUBE_GROUP_ODD)

/* The halves of every chip's data lanes that the DRAM latches. */
typedef struct array_write {
	bool		lo;		/* WE LO: pins 0-7 */
	bool		hi;		/* WE HI: pins 8-15 */
} array_write_t;

typedef struct array_loada {
	uint8_t		flagr;		/* INSTR<2:0>: flag read into F */
	bool		bsel;		/* INSTR<3>: also load B */
	uint8_t		aluc;		/* INSTR<11:4>: carry table */
} array_loada_t;

typedef struct array_loadb {
	uint8_t		cond;		/* INSTR<2:0>: flag read into COND */
	bool		inv;		/* INSTR<3>: invert it */
	uint8_t		alus;		/* INSTR<11:4>: sum table */
} array_loadb_t;

typedef struct array_store {
	uint8_t		flagw;		/* INSTR<2:0>: flag written */
	bool		edge;		/* INSTR<7>: edge latch */
	uint8_t		cube;		/* INSTR<11:8>: XOR into cube-select */
} array_store_t;

typedef struct array_rug {
	array_rug_op_t	op;		/* INSTR<2:0> */
	uint8_t		reg;		/* INSTR<8:4> */
} array_rug_t;

typedef struct array_route {
	uint8_t		cycle;		/* INSTR<5:0> */
	uint8_t		check;		/* INSTR<7:6> */
	uint8_t		xor_bits;	/* INSTR<11:8> */
	uint8_t		snarf;		/* INSTR<14:12> */
	bool		odd;		/* INSTR<15> */
} array_route_t;

/*
 * The buses a step resolves, each a bit of a mask, in the order the step
 * resolves them: the three groups of memory lanes, then the lines whose
 * drivers may read the resolved memory lanes.
 */
typedef enum array_bus {
	ARRAY_BUS_LO = 0x01,	/* data pins 0-7 */
	ARRAY_BUS_HI = 0x02,	/* data pins 8-15 */
	ARRAY_BUS_CHECK = 0x04,	/* check pins 0-5 */
	ARRAY_BUS_INSTR = 0x08,	/* a section's instruction bus in READ */
	ARRAY_BUS_CUBE = 0x10,	/* the chips' cube pins */
	ARRAY_BUS_GLOBAL = 0x20	/* the chips' global pins */
} array_bus_t;

#define ARRAY_BUS_MEMORY	(ARRAY_BUS_LO | ARRAY_BUS_HI | ARRAY_BUS_CHECK)
#define ARRAY_BUS_COUNT		6
#define ARRAY_BUS_ALL		((1U << ARRAY_BUS_COUNT) - 1)

/* What one section's chip-select value addresses in it (6.8). */
typedef enum array_select_kind {
	ARRAY_SELECT_CHIP,	/* a chip of the section */
	ARRAY_SELECT_BOARD,	/* a board of the section: bit 12 set */
	ARRAY_SELECT_NONE	/* no chip or board of the section */
} array_select_kind_t;

/*
 * What the I/O table's entry for a cycle does to the chips' I/O lines
 * (array_io_line_t): nothing; load each chip's line from the I/O
 * system's value for it, as READ-BLOCK does; or release every line, as
 * WRITE-BLOCK does, in which the chips drive their own pins and no board
 * drives a line (inference io-block-lines).
 */
typedef enum array_io_load {
	ARRAY_IO_LOAD_NONE,
	ARRAY_IO_LOAD_VALUE,
	ARRAY_IO_LOAD_RELEASE
} array_io_load_t;

/* How an action involves a part other than the chips. */
typedef enum array_part_use {
	ARRAY_PART_USE_NONE,		/* the chips and memory only */
	ARRAY_PART_USE_INTERNAL,	/* changes only that part's own state */
	ARRAY_PART_USE_OBSERVABLE	/* reads its state or lets it drive */
} array_part_use_t;

/*
 * The modeled stops, as S(name, value, text, description, source): the one
 * list the enumeration, the count and the reason table (array_stop_reasons[])
 * are expanded from, so a reason without a name or a count that misses one
 * cannot be written.
 *
 * Each value is written here and is append-only: a reason the model adds
 * takes the next value, and none is renumbered or reused, because a
 * machine's stop code carries the value and recordings keep that code.
 * The values also order precedence: of two stops that name the same chip,
 * the one with the smaller value is kept. Value 0 is ARRAY_STOP_NONE,
 * which no stop has.
 */
#define ARRAY_STOPS(S)							\
	S(PART_UNMODELED, 1, "part-unmodeled",				\
	    "a bundle needs a part that has no model, or a case the "	\
	    "part's model does not cover", "design 1.2")		\
	S(RESERVED_FLAG, 2, "reserved-flag",				\
	    "a LOADA or LOADB reads flag 4 or 5", "BETA p. 5")		\
	S(RESERVED_RUG_OP, 3, "reserved-rug-op",			\
	    "RUG operation 4 (write, C, NEWS)", "BETA p. 10")		\
	S(UNKNOWN_RUG_READ, 4, "unknown-rug-read",			\
	    "a RUG read of register 26, cube-out", "BETA p. 17")	\
	S(RESERVED_WRITE_ENABLE, 5, "reserved-write-enable",		\
	    "WE-CNTL 3", "companion 3.11")				\
	S(FLOATING_WRITE, 6, "floating-write",				\
	    "a written memory lane that nothing drives",		\
	    "the lane rule of the step")				\
	S(BUS_CONFLICT, 7, "bus-conflict",				\
	    "a memory lane with two or more drivers",			\
	    "the lane rule of the step")				\
	S(PIN_TEST, 8, "pin-test",					\
	    "a RUG write sets pin-test-p, a mode no source describes",	\
	    "BETA p. 16")						\
	S(RESERVED_CUBE_SELECT, 9, "reserved-cube-select",		\
	    "SENDR or LATCHR with a reserved WDS or WDR value",		\
	    "BETA pp. 23-24")						\
	S(ECC5_LATCH, 10, "ecc5-latch",					\
	    "LATCHR with WDR 28, whose latch no source says "		\
	    "when loads",						\
	    "BETA p. 24")						\
	S(LATCHR_CONFLICT, 11, "latchr-conflict",			\
	    "LATCHR during ROUTE, RUG-NEWS or RUG-CUBE",		\
	    "BETA pp. 6-7")						\
	S(STRICT_INFERENCE, 12, "strict-inference",			\
	    "strict mode, and the bundle or sample exercised an "	\
	    "inference", "design 1.2")					\
	S(CUBE_WIRE_CONFLICT, 13, "cube-wire-conflict",			\
	    "a chip latches a cube pin whose wire both ends drive",	\
	    "no source describes two drivers on a cube wire")		\
	S(BUS_READ_CONFLICT, 14, "bus-read-conflict",			\
	    "a cycle that reads the instruction bus holds a second "	\
	    "bus read or an action that reads INSTR",		\
	    "the sequencer releases INSTR in a bus read [BETA p. 7]")

typedef enum array_stop_reason {
	ARRAY_STOP_NONE = 0,
#define S(name, value, text, description, source)			\
	ARRAY_STOP_##name = value,
	ARRAY_STOPS(S)
#undef S
} array_stop_reason_t;

/*
 * The number of reasons with ARRAY_STOP_NONE: one per entry of the list,
 * plus NONE. It is also one past the largest value, because the values
 * run from 1 without a gap. The assertions below keep every value between
 * 1 and the count, where there are as many places as entries, so a gap
 * means two entries share a value. That initializes one entry of the
 * reason table twice, which the build's warnings refuse, and leaves the
 * gap's entry empty, which test_stop_reasons finds.
 */
enum {
#define S(name, value, text, description, source)	+ 1
	ARRAY_STOP_REASON_COUNT = 1 ARRAY_STOPS(S)
#undef S
};

#define S(name, value, text, description, source)			\
	_Static_assert(value > ARRAY_STOP_NONE &&			\
	    value < ARRAY_STOP_REASON_COUNT, #name " outside 1 to the count");
ARRAY_STOPS(S)
#undef S

#define ARRAY_STOP_BIT(reason)	((uint32_t)1 << (reason))

/*
 * The error codes a chip records, bit n of its code field [BETA p. 14],
 * and the part code. A part raises ARRAY_ERROR_PART for its own error
 * output, with the raising node's even chip: it joins the error line of
 * that chip's half in the raising bundle, enters no chip's error register
 * and passes no chip enable, since the part's own enables gate it
 * (design-array.md 6.7). It lies above the chips' codes, so no loop over
 * those meets it.
 */
typedef enum array_error_code {
	ARRAY_ERROR_ROUTER,		/* 0: router message parity */
	ARRAY_ERROR_INSTRUCTION_PARITY,	/* 1 */
	ARRAY_ERROR_MEMORY_PARITY,	/* 2 */
	ARRAY_ERROR_CORRECTED,		/* 3: corrected single-bit error */
	ARRAY_ERROR_UNCORRECTABLE,	/* 4 */
	ARRAY_ERROR_ILLEGAL_RUG,	/* 5 */
	ARRAY_ERROR_CODE_COUNT,		/* the chips' codes */
	ARRAY_ERROR_PART = 7		/* a part's error output */
} array_error_code_t;

/*
 * The part code lies above the chips' codes and within the eight bits of a
 * code field (ARRAY_ERROR_BIT() makes a uint8_t).
 */
_Static_assert(ARRAY_ERROR_CODE_COUNT <= ARRAY_ERROR_PART &&
    ARRAY_ERROR_PART < 8, "the part code lies above the chips' codes, "
    "within a byte");

#define ARRAY_ERROR_BIT(code)	((uint8_t)(1U << (code)))
#define ARRAY_ERROR_MEMORY_CHECKS					\
	(ARRAY_ERROR_BIT(ARRAY_ERROR_MEMORY_PARITY) |			\
	    ARRAY_ERROR_BIT(ARRAY_ERROR_CORRECTED) |			\
	    ARRAY_ERROR_BIT(ARRAY_ERROR_UNCORRECTABLE))

/* An item bit of array_action_t.reads and .writes. */
#define ARRAY_ITEM_BIT(item)	((uint64_t)1 << (item))

_Static_assert(CM2_ARRAY_WRITTEN_COUNT <= 64,
    "an action's item sets have one bit per written item");
_Static_assert(ARRAY_STOP_REASON_COUNT <= 32,
    "an action's stop set has one bit per stop reason");
_Static_assert(CM2_ARRAY_PART_COUNT <= 8,
    "an action's value parts have one bit per part");

/*
 * An action: one entry of a decode table, or a part's declaration for a
 * cycle. It names what a cycle does to one kind of state and declares
 * everything else the cycle can do because of it. Memory among its reads
 * means the chips load the resolved memory lanes, and so may raise the
 * memory-check errors. value_parts names the parts whose values the
 * chips may read under the action, through array_step_part_value(): the
 * one way a chip takes a value from a part, which that function holds
 * to this declaration. A part whose value an action reads counts for
 * scheduling wherever the action is selected, but the step calls none of
 * its hooks for the read, which changes no part's state
 * (array_selection_t).
 */
typedef struct array_action {
	const char		*name;		/* for stop records, traces */
	array_part_use_t	 use;
	cm2_array_part_t	 part;		/* the part used, unless NONE */
	array_stop_reason_t	 decode_stop;	/* raised at issue, or NONE */
	uint32_t		 stops;		/* bit r: may raise stop r */
	uint8_t			 errors;	/* bit n: may raise error n */
	uint8_t			 drives;	/* ARRAY_BUS_*: when selected */
	uint8_t			 may_drive;	/* ARRAY_BUS_*: sometimes */
	/*
	 * reads_bus: the section's sequencer releases its instruction bus
	 * in this cycle, so the bus carries its one driver's word, or 0xFFFF
	 * with none, and the read-data pipeline records the word; the
	 * chips' READ entry and the I/O system's register read declare it.
	 * reads_instr, part actions only: the part's work takes a value from
	 * the bundle's INSTR field; what the chips read of INSTR is the
	 * INSTR table's row for the opcode, instr_read_bits(). The decode
	 * reads both for the bus-read rule.
	 */
	bool			 reads_bus;
	bool			 reads_instr;
	bool			 node_local;	/* acts within each node only */
	uint8_t			 value_parts;	/* bit p: reads part p's values */
	uint64_t		 reads;		/* item bits read */
	uint64_t		 writes;	/* item bits (partly) loaded */
	/*
	 * Part actions only (design-array.md 7.2). ecc_check_lanes: the
	 * check lanes the action drives carry E of the resolved data lanes,
	 * which the resolver computes, and the part's drive hook is not
	 * called for them. arms: the action may change what the part's
	 * issue hook reads. late_global: the action may assert the late
	 * global line of its chips' halves (array_part_late_global()).
	 * settle_only: the slot acts only so that the part's hooks run and
	 * it settles in the bundle, as an eager reference path does; the
	 * action reads none of its part's bundle fields and declares
	 * nothing but an internal use, so its part takes part in the
	 * section without consuming a field (array_selection_t.field_parts).
	 * node_rows: memory is reached at the rows the part's rows hook
	 * gives each node, not at the cycle's row (design-array.md 6.1).
	 */
	bool			 ecc_check_lanes;
	bool			 node_rows;
	bool			 arms;
	bool			 late_global;
	bool			 settle_only;
	/*
	 * The front-panel lights' action only: it loads the lights' items,
	 * which makes the cycle active.
	 */
	bool			 loads_lights;
	/*
	 * The I/O table's entries only: what the entry loads into the
	 * chips' io-line elements, which have no written bit; a load makes
	 * the cycle active.
	 */
	array_io_load_t		 io_load;
} array_action_t;

/*
 * The chips' decode tables. A cycle selects at most one entry of each,
 * through an index the decoder derives from the cycle fields; the select
 * table is indexed per section, from its selection and its cycle's
 * opcode.
 */
typedef enum array_table {
	ARRAY_TABLE_OPCODE,	/* the opcode, LOADA's BSEL, RUG's op, PMODE */
	ARRAY_TABLE_RUG_REG,	/* the RUG register and the access */
	ARRAY_TABLE_FLAG_READ,	/* FLAGR or COND */
	ARRAY_TABLE_FLAG_WRITE,	/* FLAGW */
	ARRAY_TABLE_WRITE,	/* WE-CNTL */
	ARRAY_TABLE_CUBE,	/* CUBE-CNTL: SENDR and LATCHR */
	ARRAY_TABLE_FORCE,	/* ENC-FLD-A's forced parity error */
	ARRAY_TABLE_IO,		/* IO-CNTL: the I/O lines' read or write entry */
	ARRAY_TABLE_COUNT
} array_table_t;

/* One section's selection and the select table's entry for it. */
typedef struct array_selection {
	array_select_kind_t	 kind;
	uint32_t		 index;		/* the chip or board, by kind */
	uint32_t		 first_chip;	/* a board's first chip */
	uint8_t			 board_reg;	/* a board's chip-select<4:0> */
	const array_action_t	*entry;		/* the select table's entry */
	/*
	 * The modeled parts the section's cycle involves, bit p for part p,
	 * derived once at decode (array_select()). hook_parts: the parts
	 * whose hooks the step calls, those whose slot acts or whose part an
	 * action's use names. used_parts: those and the parts whose values an
	 * action reads, which scheduling counts (chips-alone, the marks); a
	 * value read changes no part's state, so it calls no hook.
	 * field_parts: the used parts but those that only settle, whose
	 * bundle fields the section's cycle consumes, which the provenance
	 * recorders count.
	 */
	uint8_t			 hook_parts;
	uint8_t			 used_parts;
	uint8_t			 field_parts;
} array_selection_t;

_Static_assert(CM2_ARRAY_PART_COUNT <= 8, "a part mask fits a byte");

/* What a step may do, derived at issue over every section's actions. */
typedef struct array_marks {
	bool		may_stop;
	bool		may_raise_error;
	bool		node_local;
	/*
	 * Every section's cycle is a NOP and none of the actions it selects
	 * declares a stop, an error, a bus, a part use or an item it loads.
	 */
	bool		idle;
} array_marks_t;

/*
 * One part's slot in a decoded cycle: whether the part acts, the action
 * declaring what it can do, and its decoded fields, whose layout is the
 * part's own.
 */
typedef struct array_part_cycle {
	bool		acts;
	array_action_t	action;
	uint64_t	decoded[2];
} array_part_cycle_t;

typedef struct array_part_cycles {
	array_part_cycle_t	slot[CM2_ARRAY_PART_COUNT];
} array_part_cycles_t;

/*
 * The owners a record's cycle fields act on: the owner of each field
 * whose value acts and of each code an encoded field holds, as
 * bundle_fields_owners() collects them from the field table.
 */
typedef struct array_field_owners {
	uint32_t	parts;		/* bit p: a field or code of part p */
	bool		others;		/* one of an owner but the chips, the */
					/* memory port and the parts */
} array_field_owners_t;

/*
 * A decoded cycle, shared by the sections whose records agree. Everything
 * but selection[] is a function of the cycle fields, the machine's
 * parameters and the parts' configuration; selection[s] is a function of
 * section s's chip select and the opcode.
 */
typedef struct array_cycle {
	uint64_t		cycle;		/* issue cycle */
	array_op_t		op;
	union {
		array_loada_t	loada;
		array_loadb_t	loadb;
		array_store_t	store;
		uint16_t	loadi_data;	/* INSTR<15:0> */
		array_rug_t	rug;
		array_route_t	route;
	} u;
	/*
	 * MADDR through memory_row_index(), in a cycle that reaches memory
	 * at the cycle's row; 0 and not aliased in a cycle whose memory
	 * port takes a part's per-node rows (node_rows_parts). Read only
	 * through array_cycle_row() and array_cycle_memory_row().
	 */
	uint32_t		maddr_row;
	bool			row_aliased;	/* lines above the memory set */
	array_write_t		write;
	/* INSTR<15> in LOADA, LOADB, STORE and RUG. */
	bool			pmode;
	bool			parity_bad;	/* forces CM-PARITY-ERROR */
	/* The must-be-zero INSTR bits that are set. */
	uint16_t		mbz_set;
	/*
	 * The CUBE-CNTL code, and its SENDR and LATCHR as cube groups
	 * (ARRAY_CUBE_GROUP_* bits): the groups whose chips send and those
	 * whose chips latch [companion 3.11]. cube_sends is 0 for a
	 * send-only code no chip of its partition group hears
	 * (design-router.md 6.1).
	 */
	uint8_t			cube_cntl;
	bool			router_action;	/* array_router_action() */
	/*
	 * The modeled parts, and over the decode tables' entries and the
	 * acting parts' slots, those whose hooks the step calls, those
	 * whose bundle fields an action consumes (the hook parts but a slot
	 * that only settles) and those whose values an entry reads, bit p for
	 * part p; array_select() adds
	 * the select entry's for each section (array_selection_t).
	 */
	uint8_t			modeled_parts;
	uint8_t			hook_parts;
	uint8_t			value_parts;
	uint8_t			field_parts;	/* hook parts but settle-only */
	/*
	 * The acting parts whose action declares node_rows, bit p for part
	 * p: memory is reached at the rows their rows hook gives, at most
	 * one part's (array_step_memory_row()).
	 */
	uint8_t			node_rows_parts;
	uint8_t			cube_sends;
	uint8_t			cube_latches;
	uint8_t			group;		/* bit s: section s runs it */
	array_field_owners_t	owners;		/* of its cycle fields */
	uint64_t		reads;		/* all the actions' reads */
	uint64_t		writes;		/* all the actions' writes */
	/*
	 * The CM2_PROVENANCE_ values the chips' cycle uses (design-array
	 * 5.2): MADDR when an action reads or writes memory, ODD when
	 * WE-CNTL 2 or a ROUTE reads it, ALU-BYTE when the opcode's INSTR
	 * row reads a bit of 11:4. Acting parts add their fields at the step.
	 */
	uint8_t			uses;
	/*
	 * The bus-read rule's readers, from the decode's pass over the
	 * cycle's actions in rank order: bus_reader, the first action that
	 * declares reads_bus, at bus_reader_rank, or NULL when none does;
	 * bus_other, the first other action that reads the bus or INSTR, or
	 * NULL. The select entries declare neither, so every section of the
	 * cycle reads the bus alike (array_cycle_reads_bus()). A part's
	 * action is its slot's, inside this cycle, so the pointers are
	 * followed only by the decode that set them; afterwards only
	 * whether bus_reader is NULL is read.
	 */
	const array_action_t	*bus_reader;
	uint32_t		bus_reader_rank;
	const array_action_t	*bus_other;
	array_selection_t	selection[CM2_ARRAY_MAX_SECTIONS];
	const array_action_t	*actions[ARRAY_TABLE_COUNT];	/* NULL: none */
	/*
	 * The front-panel lights' action, under ENC-FLD-A's LATCH-LED: the
	 * cycle strobes the lights of each section that runs it. NULL: the
	 * lights do not act.
	 */
	const array_action_t	*lights;
	array_part_cycles_t	parts;
} array_cycle_t;

/*
 * A modeled stop. Precedence compares chip, reason, action rank and
 * inference in that order (array_stop_precedes()); a field that does not
 * apply holds a fixed value, so it never decides between two stops.
 */
typedef struct array_stop {
	uint64_t		 cycle;		/* the bundle that stopped */
	array_stop_reason_t	 reason;	/* ARRAY_STOP_NONE: no stop */
	uint32_t		 chip;		/* raising chip, or NO_CHIP */
	uint32_t		 action_rank;	/* ARRAY_NO_ACTION_RANK: none */
	const char		*action_name;	/* NULL: no action */
	/* bus-read-conflict: the other action it names; else NULL */
	const char		*detail;
	cm2_array_part_t	 part;		/* for part-unmodeled */
	cm2_inference_t		 inference;	/* for strict-inference */
} array_stop_t;

/* The rank of no action, after every action of a section. */
#define ARRAY_NO_ACTION_RANK	UINT32_MAX

/* The cycle_of[] entry of a section the bundle does not clock. */
#define ARRAY_NO_CYCLE		UINT8_MAX

/*
 * A queued bundle: one decoded cycle per group of agreeing clocked
 * sections, and what issue derived over every clocked section. A section
 * outside clocked has no decoded cycle: its cycle_of[] entry is
 * ARRAY_NO_CYCLE, and array_bundle_cycle() refuses it.
 */
typedef struct array_bundle {
	uint64_t	cycle;		/* issue cycle */
	array_marks_t	marks;		/* over the clocked sections */
	array_stop_t	decode_stop;	/* reason ARRAY_STOP_NONE: none */
	uint8_t		clocked;	/* bit s: section s steps */
	uint8_t		ncycles;	/* 1 when the clocked agree */
	/* Each clocked section's index into cycles[]. */
	uint8_t		cycle_of[CM2_ARRAY_MAX_SECTIONS];
	bool		added_status_write;	/* in the mark summary */
	bool		added_deviating_write;	/* likewise */
	uint8_t		added_arming;		/* likewise, bit p for part p */
	/*
	 * The packed engine's one-pass step may take the bundle: in every
	 * clocked section the step bus by bus would call no part's rows or
	 * drive hook and the chips' pass computes what the chips do
	 * (array_chips_alone()), and if a part or a cube send may read the
	 * lanes, no clocked section drives or writes one
	 * (array_lanes_undriven()).
	 */
	bool		chips_alone;
	/*
	 * Some clocked section's part may read the lanes
	 * (array_parts_read_lanes()), or its chips' cube send may
	 * (array_cube_send_reads_lanes()). With chips_alone set, the one
	 * pass fills every clocked section's lanes with the stored words
	 * before the cube pins and the first receive (fill_stored_lanes());
	 * with chips_alone clear nothing reads it, and the decode may leave
	 * it partial.
	 */
	bool		lanes_read;
	/*
	 * The step bus by bus's cube bus drives or resolves something: some
	 * clocked section's chips declare the cube pins, or the bundle
	 * latches. With chips_alone set, the one pass runs the cube pins
	 * through step_bus() before its first receive; with chips_alone
	 * clear nothing reads it, and the decode may leave it partial.
	 */
	bool		cube_bus;
	/*
	 * The cube wires' bundle-wide fact, from the records and groups
	 * alone (design-router.md 6.1): whether some clocked section's code
	 * latches, so that the pins resolve.
	 */
	bool		latching;
	/*
	 * The records as issued: traces write them, and the recorders read
	 * each clocked section's inference masks from them.
	 */
	cm2_bundle_t	records;
	array_cycle_t	cycles[];	/* room for one per section */
} array_bundle_t;

#endif /* CM2_ARRAY_TYPES_H */

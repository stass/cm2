/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The decoder: the one place a section record becomes chip semantics.
 *
 * array_decode() turns one set of cycle fields into an array_cycle_t by
 * looking each field up in a decode table. Every table has one entry for
 * every value of its index and no default branch, so a field value the
 * sources leave undefined selects an entry that names a modeled stop, and
 * a value whose meaning rests on an inference selects an entry whose step
 * function records it. An entry is an array_action_t: what the cycle does
 * to one kind of state, and everything else that can follow from it (the
 * stops and error codes it may raise, the buses it drives, the part it
 * involves, the items it reads and loads). The marks of a bundle and the
 * checks of the raise functions are derived from these declarations, so
 * no list of what a cycle can do is kept anywhere else.
 *
 * array_select() reduces one section's chip select to that section's
 * selection through selected_chip(), the only place a chip-select value
 * becomes an index. array_decode_bundle() groups the sections whose cycle
 * fields agree, decodes each group once, selects per section, takes the
 * bundle's decode-time stop and derives its marks.
 *
 * Each entry's behavior, reads and writes come from the cycle definitions
 * [BETA pp. 5-10, 14-18, 21-24] as the step functions of ref_engine.c
 * transcribe them; the citations are given there.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/bundle.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "array/part.h"
#include "core/internal.h"

#define ITEM(name)	ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_##name)
#define STOP(name)	ARRAY_STOP_BIT(ARRAY_STOP_##name)
#define ERROR(name)	ARRAY_ERROR_BIT(ARRAY_ERROR_##name)
#define VALUE_PART(p)	((uint8_t)(1U << (p)))
#define ROUTER_VALUES	VALUE_PART(CM2_ARRAY_PART_ROUTER)

/*
 * An action that can raise an error code also reads the enables of the
 * error pin, which carries the code in the next cycle [BETA pp. 14, 21-22].
 */
#define ERROR_PIN_READS	(ITEM(SIGNAL_ALL_ERRORS) | ITEM(ERROR_ENABLE))

/*
 * INSTR<11:4>, the bits the microword's ALU byte drives in every format,
 * an inference (companion 3.6; design-array.md 5.1), which the record's
 * provenance marks as alu-byte-every-format.
 */
#define ALU_BYTE_BITS	0x0ff0U

/*
 * The memory check of a cycle that loads from memory: the check bits
 * compared in the cycle's mode, which depends on Parity-p unless the
 * cycle's own PMODE bit is set [BETA pp. 7-9, 16, 21].
 */
#define MEMORY_LOAD_READS(pmode)					\
	(ITEM(MEMORY) | ERROR_PIN_READS | ((pmode) ? 0 : ITEM(PARITY_P)))

/* A cycle that drives memory takes its check bits in the same mode. */
#define MODE_READS(pmode)	((pmode) ? 0 : ITEM(PARITY_P))

/*
 * The opcode table's index: the opcode, split by LOADA's BSEL and by the
 * RUG operation, whose actions differ, times INSTR<15>: the PMODE bit of
 * the opcodes that have one, which decides whether the cycle reads
 * Parity-p, and ROUTE's odd bit, which decides the half it drives.
 */
typedef enum opcode_variant {
	VARIANT_NOP,
	VARIANT_LOADA,
	VARIANT_LOADA_BSEL,
	VARIANT_LOADB,
	VARIANT_STORE,
	VARIANT_READ,
	VARIANT_LOADI,
	VARIANT_ROUTE,
	VARIANT_RUG_W_C,
	VARIANT_RUG_R_C,
	VARIANT_RUG_W_A,
	VARIANT_RUG_R_A,
	VARIANT_RUG_RESERVED_4,
	VARIANT_RUG_NEWS,
	VARIANT_RUG_RESERVED_6,
	VARIANT_RUG_CUBE,
	VARIANT_COUNT
} opcode_variant_t;

_Static_assert((int)VARIANT_RUG_W_C + (int)ARRAY_RUG_OP_COUNT ==
    (int)VARIANT_COUNT,
    "the RUG variants are numbered as the RUG operations");

#define OPCODE_INDEX(variant, pmode)	((variant) * 2 + ((pmode) ? 1 : 0))

/*
 * Opcodes without a PMODE bit fill both slots of their variant with the
 * same entry, so the table still has one entry per index value.
 */
#define NO_PMODE(variant, ...)						\
	[OPCODE_INDEX(variant, false)] = { __VA_ARGS__ },		\
	[OPCODE_INDEX(variant, true)] = { __VA_ARGS__ }

/*
 * LOADA: F from flag FLAGR, A and C from memory, the I/O latch from the
 * I/O pin, ALU-CARRY from ALUC, and with BSEL, B from cube-in or, where
 * the chip's WDS is 19, from the router's route bus [BETA p. 7], which
 * going backward carries what the router grants from the request flag.
 * Whether a chip reads the router follows from its WDS, chip state, so
 * the entry declares the router's value rather than a use of it, and an
 * unmodeled router stops on the chips that read it
 * (array_action_stops()). It declares no stop of its own: the route bus
 * has a value in every router state. Its effects on the router are kept
 * by the section's pending field, not by a router action.
 */
#define LOADA_ENTRY(entry_name, pmode, bsel)				\
	.name = (entry_name),						\
	.errors = ARRAY_ERROR_MEMORY_CHECKS, .node_local = true,	\
	.value_parts = (bsel) ? ROUTER_VALUES : 0,			\
	.reads = MEMORY_LOAD_READS(pmode) |				\
	    ((bsel) ? ITEM(CUBE_IN) | ITEM(WDS) | ITEM(FLAG6) : 0),	\
	.writes = ITEM(A) | ITEM(C) | ITEM(F) | ITEM(IO_LATCH) |	\
	    ITEM(ALU_CARRY) | ((bsel) ? ITEM(B) : 0)

/* LOADB: COND from flag COND XOR INV, B and R from memory, ALU-SUM. */
#define LOADB_ENTRY(entry_name, pmode)					\
	.name = (entry_name), .errors = ARRAY_ERROR_MEMORY_CHECKS,	\
	.node_local = true,						\
	.reads = MEMORY_LOAD_READS(pmode),				\
	.writes = ITEM(B) | ITEM(R) | ITEM(COND) | ITEM(ALU_SUM)

/*
 * STORE: the data lanes take flip(sum) where COND and C elsewhere, the
 * check lanes the mode's check bits; the global pin, gated by
 * Global-Enable; the global latch, the edge latch and cube-select. Its
 * effects on the router are kept by the section's pending field
 * (design-router.md 6.5).
 */
#define STORE_ENTRY(entry_name, pmode)					\
	.name = (entry_name), .drives = ARRAY_BUS_MEMORY,		\
	.may_drive = ARRAY_BUS_GLOBAL, .node_local = true,		\
	.reads = ITEM(A) | ITEM(B) | ITEM(C) | ITEM(F) | ITEM(COND) |	\
	    ITEM(ALU_SUM) | ITEM(ALU_CARRY) | ITEM(FLIP0) |		\
	    ITEM(FLIP1) | ITEM(CUBE_SEL_XOR) | ITEM(GLOBAL_ENABLE) |	\
	    MODE_READS(pmode),						\
	.writes = ITEM(GLOBAL_LATCH) | ITEM(EDGE) | ITEM(CUBE_SELECT)

/*
 * The four register cycles. A write cycle moves A or C into the register
 * the RUG_REG entry names and loads the other latch from memory; a read
 * cycle loads A or C from the register, ALU-SUM with 0xF0 and COND with a
 * constant, and drives memory with the other latch through the flipper.
 * Every RUG operation latches CS.
 */
#define RUG_WRITE_ENTRY(entry_name, pmode, source, loaded)		\
	.name = (entry_name), .errors = ARRAY_ERROR_MEMORY_CHECKS,	\
	.node_local = true,						\
	.reads = MEMORY_LOAD_READS(pmode) | ITEM(source),		\
	.writes = ITEM(loaded) | ITEM(CS_LATCH)

#define RUG_READ_ENTRY(entry_name, pmode, driven, loaded)		\
	.name = (entry_name), .drives = ARRAY_BUS_MEMORY,		\
	.node_local = true,						\
	.reads = ITEM(driven) | ITEM(FLIP0) | ITEM(FLIP1) |		\
	    MODE_READS(pmode),						\
	.writes = ITEM(loaded) | ITEM(ALU_SUM) | ITEM(COND) |		\
	    ITEM(CS_LATCH)

#define ROUTE_ENTRY(entry_name, half)					\
	.name = (entry_name), .use = ARRAY_PART_USE_OBSERVABLE,		\
	.part = CM2_ARRAY_PART_ROUTER, .stops = STOP(PART_UNMODELED),	\
	.errors = ARRAY_ERROR_MEMORY_CHECKS,				\
	.drives = (half) | ARRAY_BUS_CHECK, .may_drive = ARRAY_BUS_GLOBAL, \
	.node_local = true, .value_parts = ROUTER_VALUES,		\
	.reads = MEMORY_LOAD_READS(true) | ITEM(GLOBAL_ENABLE)

/* RUG-NEWS and RUG-CUBE load from memory by their own definitions. */
#define RUG_LOAD_ENTRY(entry_name, pmode, loaded)			\
	.name = (entry_name), .errors = ARRAY_ERROR_MEMORY_CHECKS,	\
	.node_local = true,						\
	.reads = MEMORY_LOAD_READS(pmode),				\
	.writes = (loaded) | ITEM(CS_LATCH)

static const array_action_t opcode_table[VARIANT_COUNT * 2] = {
	NO_PMODE(VARIANT_NOP, .name = "nop", .node_local = true),
	[OPCODE_INDEX(VARIANT_LOADA, false)] = {
		LOADA_ENTRY("loada", false, false)
	},
	[OPCODE_INDEX(VARIANT_LOADA, true)] = {
		LOADA_ENTRY("loada pmode", true, false)
	},
	[OPCODE_INDEX(VARIANT_LOADA_BSEL, false)] = {
		LOADA_ENTRY("loada bsel", false, true)
	},
	[OPCODE_INDEX(VARIANT_LOADA_BSEL, true)] = {
		LOADA_ENTRY("loada bsel pmode", true, true)
	},
	[OPCODE_INDEX(VARIANT_LOADB, false)] = {
		LOADB_ENTRY("loadb", false)
	},
	[OPCODE_INDEX(VARIANT_LOADB, true)] = {
		LOADB_ENTRY("loadb pmode", true)
	},
	[OPCODE_INDEX(VARIANT_STORE, false)] = {
		STORE_ENTRY("store", false)
	},
	[OPCODE_INDEX(VARIANT_STORE, true)] = {
		STORE_ENTRY("store pmode", true)
	},
	/*
	 * READ: every chip latches CS; the selected chip checks the row in
	 * Parity-p's mode, raising its errors, and drives the corrected word
	 * onto its section's instruction bus [BETA pp. 8, 21, 29]. The entry
	 * declares that read for every section of the cycle, whatever each
	 * section selects, so what the cycle does to memory follows from its
	 * fields alone.
	 */
	NO_PMODE(VARIANT_READ, .name = "read", .may_drive = ARRAY_BUS_INSTR,
	    .reads_bus = true,
	    .errors = ARRAY_ERROR_MEMORY_CHECKS, .node_local = true,
	    .reads = MEMORY_LOAD_READS(false),
	    .writes = ITEM(CS_LATCH)),
	/*
	 * LOADI: A from INSTR, C from memory, ALU-SUM with 0xF0, COND with
	 * the chip's selection, the CS latch.
	 */
	NO_PMODE(VARIANT_LOADI, .name = "loadi",
	    .errors = ARRAY_ERROR_MEMORY_CHECKS, .node_local = true,
	    .reads = MEMORY_LOAD_READS(false),
	    .writes = ITEM(A) | ITEM(C) | ITEM(ALU_SUM) | ITEM(COND) |
	    ITEM(CS_LATCH)),
	/*
	 * ROUTE, in parity mode: the chips drive the half of the data lanes
	 * odd does not name with the router's output, pins 0-7 with odd 1
	 * and pins 8-15 with odd 0, their check lanes with P of the resolved
	 * data lanes, and their global pins with the router's
	 * message-present term where Global-Enable lets them; the router
	 * loads the other half. The chips check the buffer word's stored
	 * check bit 0 (design-router.md 6.14, 6.15).
	 */
	[OPCODE_INDEX(VARIANT_ROUTE, false)] = { ROUTE_ENTRY("route odd 0",
	    ARRAY_BUS_HI) },
	[OPCODE_INDEX(VARIANT_ROUTE, true)] = { ROUTE_ENTRY("route odd 1",
	    ARRAY_BUS_LO) },
	[OPCODE_INDEX(VARIANT_RUG_W_C, false)] = {
		RUG_WRITE_ENTRY("rug-w-c", false, C, A)
	},
	[OPCODE_INDEX(VARIANT_RUG_W_C, true)] = {
		RUG_WRITE_ENTRY("rug-w-c pmode", true, C, A)
	},
	[OPCODE_INDEX(VARIANT_RUG_R_C, false)] = {
		RUG_READ_ENTRY("rug-r-c", false, A, C)
	},
	[OPCODE_INDEX(VARIANT_RUG_R_C, true)] = {
		RUG_READ_ENTRY("rug-r-c pmode", true, A, C)
	},
	[OPCODE_INDEX(VARIANT_RUG_W_A, false)] = {
		RUG_WRITE_ENTRY("rug-w-a", false, A, C)
	},
	[OPCODE_INDEX(VARIANT_RUG_W_A, true)] = {
		RUG_WRITE_ENTRY("rug-w-a pmode", true, A, C)
	},
	[OPCODE_INDEX(VARIANT_RUG_R_A, false)] = {
		RUG_READ_ENTRY("rug-r-a", false, C, A)
	},
	[OPCODE_INDEX(VARIANT_RUG_R_A, true)] = {
		RUG_READ_ENTRY("rug-r-a pmode", true, C, A)
	},
	/* RUG operation 4 is reserved [BETA p. 10]. */
	[OPCODE_INDEX(VARIANT_RUG_RESERVED_4, false)] = {
		.name = "rug op 4", .decode_stop = ARRAY_STOP_RESERVED_RUG_OP,
		.stops = STOP(RESERVED_RUG_OP),
	},
	[OPCODE_INDEX(VARIANT_RUG_RESERVED_4, true)] = {
		.name = "rug op 4 pmode",
		.decode_stop = ARRAY_STOP_RESERVED_RUG_OP,
		.stops = STOP(RESERVED_RUG_OP),
	},
	[OPCODE_INDEX(VARIANT_RUG_NEWS, false)] = {
		RUG_LOAD_ENTRY("rug-news", false, ITEM(R) | ITEM(CUBE_IN))
	},
	[OPCODE_INDEX(VARIANT_RUG_NEWS, true)] = {
		RUG_LOAD_ENTRY("rug-news pmode", true,
		    ITEM(R) | ITEM(CUBE_IN))
	},
	/*
	 * RUG operation 6 is reserved [BETA p. 10]; the model latches CS
	 * and does nothing else (inference rug-reserved-no-op).
	 */
	[OPCODE_INDEX(VARIANT_RUG_RESERVED_6, false)] = {
		.name = "rug op 6", .node_local = true,
		.writes = ITEM(CS_LATCH),
	},
	[OPCODE_INDEX(VARIANT_RUG_RESERVED_6, true)] = {
		.name = "rug op 6 pmode", .node_local = true,
		.writes = ITEM(CS_LATCH),
	},
	[OPCODE_INDEX(VARIANT_RUG_CUBE, false)] = {
		RUG_LOAD_ENTRY("rug-cube", false, ITEM(CUBE_IN))
	},
	[OPCODE_INDEX(VARIANT_RUG_CUBE, true)] = {
		RUG_LOAD_ENTRY("rug-cube pmode", true, ITEM(CUBE_IN))
	},
};

_Static_assert(CM2_NITEMS(opcode_table) == VARIANT_COUNT * 2,
    "the opcode table covers every variant with and without PMODE");

/*
 * The RUG register table, indexed by register * 2 + R/W for the four
 * register cycles. A router register's write changes only the router's
 * state, which the router's own action makes; its read loads the
 * router's value into the chips (design-router.md 6.16). The chip
 * registers follow the RUG map in rug.c.
 */
#define RUG_REG_INDEX(reg, read)	((reg) * 2 + ((read) ? 1 : 0))

#define ROUTER_REGISTER(reg)						\
	[RUG_REG_INDEX(reg, false)] = {					\
		.name = "rug write router register",			\
		.use = ARRAY_PART_USE_INTERNAL,				\
		.part = CM2_ARRAY_PART_ROUTER, .node_local = true,	\
	},								\
	[RUG_REG_INDEX(reg, true)] = {					\
		.name = "rug read router register",			\
		.node_local = true, .value_parts = ROUTER_VALUES,	\
	}

#define ERROR_REGISTER_ITEMS						\
	(ITEM(SIGNAL_ALL_ERRORS) | ITEM(ERROR_ENABLE) |			\
	    ITEM(GLOBAL_ENABLE) | ITEM(LED_ENABLE) | ITEM(SYNDROME) |	\
	    ITEM(ERROR_CODE))

#define STATUS_REGISTER_ITEMS						\
	(ITEM(PARITY_P) | ITEM(PIN_TEST_P) | ITEM(IO_LATCH) |		\
	    ITEM(GLOBAL_LATCH))

#define CUBE_CONTROL_ITEMS						\
	(ITEM(WDR) | ITEM(WDS) | ITEM(CUBE_SEL_XOR))

static const array_action_t rug_reg_table[RUG_REG_COUNT * 2] = {
	ROUTER_REGISTER(0),
	/* REQUEST is the chips' flag-6 plane (design-router.md 5.2). */
	[RUG_REG_INDEX(RUG_REG_REQUEST, false)] = {
		.name = "rug write request", .node_local = true,
		.writes = ITEM(FLAG6),
	},
	[RUG_REG_INDEX(RUG_REG_REQUEST, true)] = {
		.name = "rug read request", .node_local = true,
		.reads = ITEM(FLAG6),
	},
	ROUTER_REGISTER(2),
	ROUTER_REGISTER(3), ROUTER_REGISTER(4), ROUTER_REGISTER(5),
	ROUTER_REGISTER(6), ROUTER_REGISTER(7), ROUTER_REGISTER(8),
	ROUTER_REGISTER(9), ROUTER_REGISTER(10), ROUTER_REGISTER(11),
	ROUTER_REGISTER(12), ROUTER_REGISTER(13), ROUTER_REGISTER(14),
	ROUTER_REGISTER(15), ROUTER_REGISTER(16),
	[RUG_REG_INDEX(RUG_REG_FLIP0, false)] = {
		.name = "rug write flip0", .node_local = true,
		.writes = ITEM(FLIP0),
	},
	[RUG_REG_INDEX(RUG_REG_FLIP0, true)] = {
		.name = "rug read flip0", .node_local = true,
		.reads = ITEM(FLIP0),
	},
	[RUG_REG_INDEX(RUG_REG_FLIP1, false)] = {
		.name = "rug write flip1", .node_local = true,
		.writes = ITEM(FLIP1),
	},
	[RUG_REG_INDEX(RUG_REG_FLIP1, true)] = {
		.name = "rug read flip1", .node_local = true,
		.reads = ITEM(FLIP1),
	},
	[RUG_REG_INDEX(RUG_REG_ERROR, false)] = {
		.name = "rug write error", .node_local = true,
		.writes = ERROR_REGISTER_ITEMS,
	},
	[RUG_REG_INDEX(RUG_REG_ERROR, true)] = {
		.name = "rug read error", .node_local = true,
		.reads = ERROR_REGISTER_ITEMS,
	},
	ROUTER_REGISTER(20),
	/* Setting pin-test-p stops: no source describes the mode. */
	[RUG_REG_INDEX(RUG_REG_STATUS, false)] = {
		.name = "rug write status", .stops = STOP(PIN_TEST),
		.node_local = true, .writes = STATUS_REGISTER_ITEMS,
	},
	/*
	 * The cs field reads the chip's selection; the CS latch is read only
	 * to tell whether the two readings of the field differ.
	 */
	[RUG_REG_INDEX(RUG_REG_STATUS, true)] = {
		.name = "rug read status", .node_local = true,
		.reads = STATUS_REGISTER_ITEMS | ITEM(CS_LATCH),
	},
	[RUG_REG_INDEX(RUG_REG_CUBE_CONTROL, false)] = {
		.name = "rug write cube-control", .node_local = true,
		.writes = CUBE_CONTROL_ITEMS,
	},
	[RUG_REG_INDEX(RUG_REG_CUBE_CONTROL, true)] = {
		.name = "rug read cube-control", .node_local = true,
		.reads = CUBE_CONTROL_ITEMS,
	},
	ROUTER_REGISTER(23), ROUTER_REGISTER(24), ROUTER_REGISTER(25),
	/*
	 * Cube-out reads the router's wire output on a chip whose WDS is 19
	 * (inference cube-out-register); no source says what it holds under
	 * any other WDS, which stops on the reading chip.
	 */
	[RUG_REG_INDEX(RUG_REG_CUBE_OUT, false)] = {
		.name = "rug write cube-out", .node_local = true,
	},
	[RUG_REG_INDEX(RUG_REG_CUBE_OUT, true)] = {
		.name = "rug read cube-out",
		.stops = STOP(UNKNOWN_RUG_READ),
		.node_local = true, .value_parts = ROUTER_VALUES,
		.reads = ITEM(WDS),
	},
	[RUG_REG_INDEX(RUG_REG_CUBE_IN, false)] = {
		.name = "rug write cube-in", .node_local = true,
	},
	[RUG_REG_INDEX(RUG_REG_CUBE_IN, true)] = {
		.name = "rug read cube-in", .node_local = true,
		.reads = ITEM(CUBE_IN),
	},
	ROUTER_REGISTER(28),
	[RUG_REG_INDEX(RUG_REG_SPREAD, false)] = {
		.name = "rug write spread", .node_local = true,
	},
	[RUG_REG_INDEX(RUG_REG_SPREAD, true)] = {
		.name = "rug read spread", .node_local = true,
		.reads = ITEM(GLOBAL_LATCH),
	},
	[RUG_REG_INDEX(RUG_REG_ILLEGAL, false)] = {
		.name = "rug write illegal-30", .node_local = true,
		.errors = ERROR(ILLEGAL_RUG), .reads = ERROR_PIN_READS,
	},
	[RUG_REG_INDEX(RUG_REG_ILLEGAL, true)] = {
		.name = "rug read illegal-30", .node_local = true,
		.errors = ERROR(ILLEGAL_RUG), .reads = ERROR_PIN_READS,
	},
	[RUG_REG_INDEX(RUG_REG_SINK, false)] = {
		.name = "rug write sink", .node_local = true,
	},
	[RUG_REG_INDEX(RUG_REG_SINK, true)] = {
		.name = "rug read sink", .node_local = true,
	},
};

_Static_assert(CM2_NITEMS(rug_reg_table) == RUG_REG_COUNT * 2,
    "the RUG register table covers the 5-bit REG field both ways");

/*
 * The flag a LOADA reads into F or a LOADB into COND. A read of flag 4
 * or 5 is undefined: BETA reserves them [BETA p. 5], and TMC's 1991 chip
 * test, which writes them, never reads them (research survey 61). Flag
 * 6 is the router's value from REQUEST; flag 7 reads 0.
 */
#define FLAG_READ(n)							\
	[n] = { .name = "read flag " #n, .node_local = true,		\
	    .reads = ITEM(FLAG##n) }
#define FLAG_WRITE(n)							\
	[n] = { .name = "write flag " #n, .node_local = true,		\
	    .writes = ITEM(FLAG##n) }

static const array_action_t flag_read_table[8] = {
	FLAG_READ(0), FLAG_READ(1), FLAG_READ(2), FLAG_READ(3),
	[4] = { .name = "read flag 4",
	    .decode_stop = ARRAY_STOP_RESERVED_FLAG,
	    .stops = STOP(RESERVED_FLAG) },
	[5] = { .name = "read flag 5",
	    .decode_stop = ARRAY_STOP_RESERVED_FLAG,
	    .stops = STOP(RESERVED_FLAG) },
	[6] = { .name = "read flag 6",
	    .node_local = true, .value_parts = ROUTER_VALUES,
	    .reads = ITEM(FLAG6) },
	[7] = { .name = "read flag 7", .node_local = true },
};

/*
 * The flag a STORE writes where COND; flag 6 is REQUEST, loaded from R
 * in every processor (inference request-write); flag 7 ignores writes
 * [BETA p. 5]. Flags 4 and 5 are not writable and the effect of a write
 * is undefined [BETA p. 5]; a write of either changes nothing, as a
 * write of flag 7 does (inference reserved-flag-write, which
 * array_store_writes_reserved_flag() marks).
 */
static const array_action_t flag_write_table[8] = {
	FLAG_WRITE(0), FLAG_WRITE(1), FLAG_WRITE(2), FLAG_WRITE(3),
	[4] = { .name = "write flag 4", .node_local = true },
	[5] = { .name = "write flag 5", .node_local = true },
	[6] = { .name = "write flag 6", .node_local = true,
	    .reads = ITEM(R), .writes = ITEM(FLAG6) },
	[7] = { .name = "write flag 7", .node_local = true },
};

/*
 * WE-CNTL: 0 writes nothing, 1 both halves, 2 the half the odd flip-flop
 * picks (inference partial-write), 3 is undefined (companion 3.11).
 */
static const array_action_t write_table[4] = {
	[0] = { .name = "no write", .node_local = true },
	[1] = { .name = "write both halves", .node_local = true,
	    .writes = ITEM(MEMORY) },
	[2] = { .name = "write one half", .node_local = true,
	    .writes = ITEM(MEMORY) },
	[3] = { .name = "we-cntl 3",
	    .decode_stop = ARRAY_STOP_RESERVED_WRITE_ENABLE,
	    .stops = STOP(RESERVED_WRITE_ENABLE) },
};

/*
 * The cube table, indexed by CUBE-CNTL * 2 + whether the opcode loads
 * cube-in itself (ROUTE, RUG-NEWS, RUG-CUBE). Each nonzero code has the
 * group of chips it calls even, the group it calls odd, or both send,
 * latch or both (companion 3.11; cube_codes[] below).
 * A sending chip drives its cube pins by its WDS, a latching chip loads
 * cube-in by its WDR [BETA pp. 23-24]: the entries declare the stops of
 * reserved WDS and WDR values and of WDR 28, and under WDS 19 the
 * router's wire output, which an unmodeled router stops on the sending
 * chip. LATCHR in a cycle that loads cube-in itself is undefined
 * [BETA p. 7].
 *
 * The group a code calls even is the even-parity group, the chips whose
 * physical chip address has an even number of 1s, and the group it calls
 * odd is the odd-parity group (inference cube-chip-parity, design-array
 * 6.9). These cube groups are not a node's even and odd chips, which go
 * by index.
 *
 * A code under which some chips latch loads them from the wires the
 * cube-wire part resolves: an observable use of the part, which joins
 * chips and so is not node-local, and which stops a chip that latches a
 * wire both ends drive. A code under which chips only send changes what
 * the wires carry and nothing else: an internal use, node-local. The
 * chips of a section send only when a section of its partition group
 * latches (array_cycle_t.cube_sends, design-router.md 6.1), so the entries
 * declare the cube pins in may_drive.
 */
#define CUBE_SEND_STOPS		STOP(RESERVED_CUBE_SELECT)
#define CUBE_LATCH_STOPS						\
	(STOP(RESERVED_CUBE_SELECT) | STOP(ECC5_LATCH) |		\
	    STOP(PART_UNMODELED) | STOP(CUBE_WIRE_CONFLICT))
#define CUBE_LATCH_READS						\
	(ITEM(WDR) | ITEM(CUBE_SELECT) | ITEM(IO_LATCH) | ITEM(EDGE))
#define CUBE_SEND_READS		(ITEM(WDS) | ITEM(CUBE_SELECT) | ITEM(R))

#define EVEN	ARRAY_CUBE_GROUP_EVEN
#define ODD	ARRAY_CUBE_GROUP_ODD

/*
 * The CUBE-CNTL codes [companion 3.11]: each code's name and the cube
 * groups it sends from and latches into, the one list both tables below
 * are built from.
 */
#define CUBE_CODES(X)							\
	X(0, "no cube control", 0, 0)					\
	X(1, "sendr even", EVEN, 0)					\
	X(2, "sendr even latchr odd", EVEN, ODD)			\
	X(3, "sendr odd latchr even", ODD, EVEN)			\
	X(4, "sendr odd", ODD, 0)					\
	X(5, "sendr even latchr even", EVEN, EVEN)			\
	X(6, "sendr odd latchr odd", ODD, ODD)				\
	X(7, "latchr both", 0, EVEN | ODD)

/*
 * A code's entry in a cycle that does not load cube-in: the uses,
 * stops, drives and items the code's sending and latching declare.
 */
#define CUBE_ENTRY(entry_name, sends, latches)				\
	{ .name = (entry_name),						\
	    .use = (latches) != 0 ? ARRAY_PART_USE_OBSERVABLE :		\
	    (sends) != 0 ? ARRAY_PART_USE_INTERNAL : ARRAY_PART_USE_NONE, \
	    .part = CM2_ARRAY_PART_CUBE_WIRES,				\
	    .stops = ((latches) != 0 ? CUBE_LATCH_STOPS : 0) |		\
	    ((sends) != 0 ? CUBE_SEND_STOPS : 0),			\
	    .may_drive = (sends) != 0 ? ARRAY_BUS_CUBE : 0,		\
	    .node_local = (latches) == 0,				\
	    .value_parts = (sends) != 0 ? ROUTER_VALUES : 0,		\
	    .reads = ((latches) != 0 ? CUBE_LATCH_READS : 0) |		\
	    ((sends) != 0 ? CUBE_SEND_READS : 0),			\
	    .writes = (latches) != 0 ? ITEM(CUBE_IN) : 0 }

/*
 * In a cycle that loads cube-in itself, a code that latches is undefined
 * and stops at decode [BETA p. 7]; any other acts as it does elsewhere.
 */
#define CUBE_LOADING_ENTRY(entry_name, sends, latches)			\
	{ .name = (entry_name),						\
	    .use = (latches) != 0 ? ARRAY_PART_USE_OBSERVABLE :		\
	    (sends) != 0 ? ARRAY_PART_USE_INTERNAL : ARRAY_PART_USE_NONE, \
	    .part = CM2_ARRAY_PART_CUBE_WIRES,				\
	    .decode_stop = (latches) != 0 ? ARRAY_STOP_LATCHR_CONFLICT :	\
	    ARRAY_STOP_NONE,						\
	    .stops = (latches) != 0 ? STOP(LATCHR_CONFLICT) :		\
	    (sends) != 0 ? CUBE_SEND_STOPS : 0,				\
	    .may_drive = (latches) == 0 && (sends) != 0 ? ARRAY_BUS_CUBE : 0, \
	    .node_local = (latches) == 0,				\
	    .value_parts = (latches) == 0 && (sends) != 0 ?		\
	    ROUTER_VALUES : 0,						\
	    .reads = (latches) == 0 && (sends) != 0 ? CUBE_SEND_READS : 0 }

#define CUBE_TABLE_ENTRIES(code, entry_name, sends, latches)		\
	[(code) * 2] = CUBE_ENTRY(entry_name, sends, latches),		\
	[(code) * 2 + 1] = CUBE_LOADING_ENTRY(entry_name, sends, latches),
#define CUBE_CODE_GROUPS(code, entry_name, sends, latches)		\
	[(code)] = { (sends), (latches) },

static const array_action_t cube_table[8 * 2] = {
	CUBE_CODES(CUBE_TABLE_ENTRIES)
};

/* The cube groups each CUBE-CNTL code sends from and latches into. */
typedef struct cube_code {
	uint8_t		sends;
	uint8_t		latches;
} cube_code_t;

static const cube_code_t cube_codes[8] = {
	CUBE_CODES(CUBE_CODE_GROUPS)
};

#undef EVEN
#undef ODD

_Static_assert(CM2_NITEMS(cube_table) == 16,
    "the cube table covers the 3-bit CUBE-CNTL field");

/*
 * A send-only code in a section whose partition group does not latch:
 * its chips drive nothing and run none of their drive's checks, as on
 * the machine the group would be alone (design-router.md 6.1, invariant
 * R6), so the section's cycle declares nothing for it and costs nothing.
 */
static const array_action_t cube_unheard = {
	.name = "cube send unheard", .node_local = true,
};

/*
 * The CM-PARITY-ERROR code of ENC-FLD-A raises the instruction-parity
 * error on every chip of the section in every cycle but NOP and READ
 * [BETA pp. 7, 21; companion 3.9].
 */
typedef enum force_class {
	FORCE_NONE,
	FORCE_RAISED,
	FORCE_UNCHECKED,		/* NOP and READ check no parity */
	FORCE_CLASS_COUNT
} force_class_t;

static const array_action_t force_table[FORCE_CLASS_COUNT] = {
	[FORCE_NONE] = { .name = "no forced parity error",
	    .node_local = true },
	[FORCE_RAISED] = { .name = "forced parity error",
	    .errors = ERROR(INSTRUCTION_PARITY), .node_local = true,
	    .reads = ERROR_PIN_READS },
	[FORCE_UNCHECKED] = { .name = "forced parity error, unchecked",
	    .node_local = true },
};

/*
 * The I/O table, indexed by IO-CNTL [companion 3.11]. READ-BLOCK, codes 3
 * and 5, loads every chip's I/O line in each clocked section with the
 * I/O system's value for it, the level the board drives there or
 * released; WRITE-BLOCK, codes 4 and 6, releases every line, since in a
 * write each chip drives its own pin, the global pin that is also its
 * I/O pin, and the board takes the levels [BETA pp. 7-9; manual 11.1]
 * (inference io-block-lines). Every other code leaves the lines and has
 * no entry, so the cycles of the chips alone carry none. Neither entry
 * drives a bus, and with the I/O system absent the read entry's value is
 * 0, released.
 */
enum { IO_LINES_READ, IO_LINES_WRITE, IO_LINES_COUNT };

static const array_action_t io_lines[IO_LINES_COUNT] = {
	[IO_LINES_READ] = { .name = "read-block lines", .node_local = true,
	    .value_parts = VALUE_PART(CM2_ARRAY_PART_IO),
	    .io_load = ARRAY_IO_LOAD_VALUE },
	[IO_LINES_WRITE] = { .name = "write-block lines", .node_local = true,
	    .io_load = ARRAY_IO_LOAD_RELEASE },
};

/* IO-CNTL-SF's width in bits (bundle_fields.c). */
#define IO_CNTL_BITS		3

/*
 * Sized by its entries, the last the reserved code 7, which the I/O
 * system stops at decode, so that the assertion below checks them against
 * the field's width.
 */
static const array_action_t *const io_table[] = {
	[3] = &io_lines[IO_LINES_READ], [4] = &io_lines[IO_LINES_WRITE],
	[5] = &io_lines[IO_LINES_READ], [6] = &io_lines[IO_LINES_WRITE],
	[7] = NULL,
};

_Static_assert(CM2_NITEMS(io_table) == 1u << IO_CNTL_BITS,
    "the I/O table covers the 3-bit IO-CNTL field");

/*
 * The front-panel lights' one action, under ENC-FLD-A's LATCH-LED
 * [DEF5 pp. 8, 12; companion 3.9]: it loads the lights' items, drives
 * nothing, raises no stop and no error, and is node-local in its own
 * section. It declares no reads: the Global-latch, Led-Enable and global
 * term that the chips' global drive passes to the lights are observations
 * outside the chips' declared reads, so a strobe adds nothing to the
 * run's inference record.
 */
static const array_action_t lights_action = {
	.name = "latch-led", .node_local = true, .loads_lights = true,
};

/*
 * The select table, indexed by what a section's selection addresses in
 * the cycle: no board, or a board in a READ or a LOADI. No entry reads or
 * writes memory: a selected chip's READ is the opcode entry's. A board
 * register's effect beyond the board is not known, so both board uses
 * are observable and not node-local, and the matrix-board part raises
 * part-unmodeled for a register its model does not cover.
 */
typedef enum select_class {
	SELECT_NO_BOARD,
	SELECT_BOARD_READ,
	SELECT_BOARD_LOADI,
	SELECT_CLASS_COUNT
} select_class_t;

static const array_action_t select_table[SELECT_CLASS_COUNT] = {
	[SELECT_NO_BOARD] = { .name = "no board addressed",
	    .node_local = true },
	[SELECT_BOARD_READ] = { .name = "read board register",
	    .use = ARRAY_PART_USE_OBSERVABLE,
	    .part = CM2_ARRAY_PART_MATRIX_BOARD,
	    .stops = STOP(PART_UNMODELED), .may_drive = ARRAY_BUS_INSTR },
	[SELECT_BOARD_LOADI] = { .name = "loadi board register",
	    .use = ARRAY_PART_USE_OBSERVABLE,
	    .part = CM2_ARRAY_PART_MATRIX_BOARD,
	    .stops = STOP(PART_UNMODELED) },
};

/*
 * What an unmodeled part does with a record that uses its own fields: it
 * stops at decode. One declaration per part.
 */
#define UNMODELED_PART(p, entry_name)					\
	[p] = { .name = (entry_name), .use = ARRAY_PART_USE_OBSERVABLE,	\
	    .part = (p), .decode_stop = ARRAY_STOP_PART_UNMODELED,	\
	    .stops = STOP(PART_UNMODELED) }

static const array_action_t unmodeled_part_actions[CM2_ARRAY_PART_COUNT] = {
	UNMODELED_PART(CM2_ARRAY_PART_ROUTER, "router fields"),
	UNMODELED_PART(CM2_ARRAY_PART_CUBE_WIRES, "cube-wire fields"),
	UNMODELED_PART(CM2_ARRAY_PART_SPRINT, "sprint fields"),
	UNMODELED_PART(CM2_ARRAY_PART_MATRIX_BOARD, "matrix-parity-error"),
	UNMODELED_PART(CM2_ARRAY_PART_DIRECT_PATH, "cm-rw"),
	UNMODELED_PART(CM2_ARRAY_PART_IO, "io-cntl"),
};

const array_decode_table_t array_decode_tables[] = {
	{ "opcode", opcode_table, CM2_NITEMS(opcode_table) },
	{ "rug register", rug_reg_table, CM2_NITEMS(rug_reg_table) },
	{ "flag read", flag_read_table, CM2_NITEMS(flag_read_table) },
	{ "flag write", flag_write_table, CM2_NITEMS(flag_write_table) },
	{ "write", write_table, CM2_NITEMS(write_table) },
	{ "cube", cube_table, CM2_NITEMS(cube_table) },
	{ "force", force_table, CM2_NITEMS(force_table) },
	{ "io", io_lines, CM2_NITEMS(io_lines) },
	{ "lights", &lights_action, 1 },
	{ "select", select_table, CM2_NITEMS(select_table) },
	{ "unmodeled part", unmodeled_part_actions,
	    CM2_NITEMS(unmodeled_part_actions) },
};

const size_t array_decode_table_count = CM2_NITEMS(array_decode_tables);

const array_stop_reason_info_t array_stop_reasons[ARRAY_STOP_REASON_COUNT] = {
	[ARRAY_STOP_NONE] = { "none", "no stop", "" },
#define S(name, value, text, description, source)			\
	[ARRAY_STOP_##name] = { text, description, source },
	ARRAY_STOPS(S)
#undef S
};

/* The groups of memory lanes, each of which the lane rule judges alone. */
static const array_bus_t lane_groups[] = {
	ARRAY_BUS_LO, ARRAY_BUS_HI, ARRAY_BUS_CHECK,
};

/* How many of a section's drivers declare each of lane_groups[]. */
typedef struct lane_counts {
	uint8_t	declaring[CM2_NITEMS(lane_groups)];	/* drive or may */
	uint8_t	driven_always[CM2_NITEMS(lane_groups)];	/* always drive */
} lane_counts_t;

static void	add_action_parts(array_cycle_t *cycle,
		    const array_action_t *action);
static void	count_lane_driver(lane_counts_t *counts, uint8_t declares,
		    uint8_t drives);
static void	section_parts(array_cycle_t *cycle, uint32_t s);
static uint8_t	latching_groups(const cm2_bundle_t *records);
static void	admit_one_pass(const cm2_array_params_t *params,
		    array_bundle_t *bundle, bool latching);
static void	decode_cycle(const cm2_array_params_t *params,
		    const cm2_cycle_fields_t *fields, bool sends_heard,
		    array_cycle_t *cycle, array_stop_t *stop);
static bool	reaches_memory(const array_action_t *action);
static bool	others_reach_cycle_row(const array_cycle_t *cycle, int own);
static void	cycle_decode_stop(const cm2_array_params_t *params,
		    const array_cycle_t *cycle, array_stop_t *stop);
static opcode_variant_t	opcode_variant(const array_cycle_t *cycle);
static void	decode_instr(array_cycle_t *cycle, uint16_t instr);
static uint32_t	group_first_section(uint8_t group);
static void	decode_parts(const cm2_array_params_t *params,
		    const cm2_cycle_fields_t *fields, array_cycle_t *cycle);
static array_rug_op_t	instr_rug_op(uint16_t instr);
static bool	writes_error_register(const array_cycle_t *cycle);
static void	offer_stop(array_stop_t *best, array_stop_reason_t reason,
		    uint32_t action_rank, const array_action_t *action);
static void	note_bus_reader(array_cycle_t *cycle,
		    const array_action_t *action, uint32_t rank,
		    bool reads_instr);
static void	offer_bus_read_conflict(const array_cycle_t *cycle,
		    array_stop_t *best);
static uint32_t	part_rank(cm2_array_part_t part);
static bool	cycle_idle(const array_cycle_t *cycle);
static bool	part_code_kept(const cm2_array_t *array,
		    const array_cycle_t *cycle, uint32_t s,
		    bool lanes_may_fail_check);
static bool	action_inert(const array_action_t *action);
static bool	settle_only_inert(const array_action_t *action);

/*
 * The processor boards' wiring of the twenty MADDR lines to the DRAM
 * address inputs: lines 0-7, 16 and 18 to the column address A0-A9,
 * lines 8-15, 17 and 19 to the row address A0-A9. No board drawing has
 * been found; the wiring is the one under which the sequencer's
 * rearrangement of an address under the 1-Mbit code and SPRINT's RAS/CAS
 * register under its 1M setting reach the same pin with every address
 * bit, an inference rated strong (manual 5.3). A memory uses the low
 * address inputs its parts have, A0-A7, A0-A8 or A0-A9 for 65,536,
 * 262,144 or 1,048,576 bits per processor, which are lines 0-15, 0-17
 * and 0-19: a memory of 2^m bits decodes lines 0 to m - 1.
 */
const array_dram_pin_t array_board_wiring[ARRAY_MADDR_LINES] = {
	[0] = { false, 0 }, [1] = { false, 1 }, [2] = { false, 2 },
	[3] = { false, 3 }, [4] = { false, 4 }, [5] = { false, 5 },
	[6] = { false, 6 }, [7] = { false, 7 },
	[8] = { true, 0 }, [9] = { true, 1 }, [10] = { true, 2 },
	[11] = { true, 3 }, [12] = { true, 4 }, [13] = { true, 5 },
	[14] = { true, 6 }, [15] = { true, 7 },
	[16] = { false, 8 }, [17] = { true, 8 },
	[18] = { false, 9 }, [19] = { true, 9 },
};

/*
 * MADDR's lines carry the address as the memory-size code placed it, and
 * a memory of 2^m bits decodes lines 0 to m - 1 and ignores the others
 * (see array_board_wiring), so its row is the lines masked to its size.
 * The lines above the size are reported, since a result that uses the row
 * rests on their being ignored.
 */
uint32_t
memory_row_index(uint32_t memory_bits, uint32_t lines, bool *aliased)
{
	uint32_t row_mask = memory_bits - 1;

	*aliased = (lines & ~row_mask) != 0;
	return (lines & row_mask);
}

/*
 * SPRINT's RAS/CAS register from an address p under its memory-size
 * setting: the column in bits 9:0 and the row in bits 19:10 hold p under
 * the 1M setting, and p with bits 18:10 replaced by p17:9 under 256K and
 * by p16:8 under 64K [ARC61 tape 2, cm-optional
 * diagnostics/sprint/f6100/indirect-address-tests.sbin4, static analysis;
 * manual 5.3]. Setting 3, which the sources call reserved, forms nothing.
 */
bool
memory_sprint_ras_cas(uint32_t setting, uint32_t address, uint32_t *ras_cas)
{
	uint32_t low_bit, row_bits;

	/* Register bits 18:10 come from p16:8, p17:9 or p18:10. */
	switch ((array_sprint_memory_t)setting) {
	case ARRAY_SPRINT_MEMORY_64K:
		low_bit = 8;
		break;
	case ARRAY_SPRINT_MEMORY_256K:
		low_bit = 9;
		break;
	case ARRAY_SPRINT_MEMORY_1M:
		low_bit = 10;
		break;
	default:
		return (false);
	}
	row_bits = (address >> low_bit) & 0x1ffU;
	*ras_cas = (address & 0x803ffU) | (row_bits << 10);
	return (true);
}

/*
 * The MADDR lines a SPRINT chip's RAS/CAS value reaches. SPRINT's address
 * output j drives DRAM address input j, an inference of the boards'
 * wiring, so RAS/CAS bit j of the column and bit 10 + j of the row go to
 * the line array_board_wiring wires to that input.
 */
uint32_t
memory_ras_cas_lines(uint32_t ras_cas)
{
	uint32_t lines = 0;

	for (uint32_t line = 0; line < ARRAY_MADDR_LINES; line++) {
		const array_dram_pin_t *pin = &array_board_wiring[line];
		uint32_t bit = pin->row ? 10U + pin->input : pin->input;

		lines |= ((ras_cas >> bit) & 1U) << line;
	}
	return (lines);
}

/* The MADDR lines a SPRINT chip's indirect address reaches. */
bool
memory_sprint_lines(uint32_t setting, uint32_t address, uint32_t *lines)
{
	uint32_t ras_cas;

	if (!memory_sprint_ras_cas(setting, address, &ras_cas))
		return (false);
	*lines = memory_ras_cas_lines(ras_cas);
	return (true);
}

/*
 * A section's chip-select value reaches only that section's chips and
 * boards [SEQSCH sheets 33, 36]. With bit 12 clear, bits 11:0 select the
 * chip of the section with that physical address, the partition's first
 * chip plus its index (inference chip-select-decode); with bit 12 set,
 * bits 11:5 name a board, the 32 chips from 32 times that number, which
 * a READ or LOADI addresses at register bits 4:0 (manual 5.8). Chips and
 * boards are indexed from the partition's first chip, as everything the
 * array keeps is. Any other value selects nothing in the section
 * (inference chip-select-unmatched), however it is made: the 1991 slice
 * reads take all ones from every other section [ARC61 tape 2,
 * cm-optional cmis/uc/f6101/mi-read-write.lisp].
 * How the boards decode the lines is not known, so this flat function is
 * the one place the reading lives.
 */
array_selection_t
selected_chip(const cm2_array_params_t *params, uint32_t section,
    uint16_t chip_select)
{
	array_selection_t selection = { .kind = ARRAY_SELECT_NONE };
	uint32_t chips_per_section = params->processors / 16 /
	    params->sections;
	uint32_t section_first = params->first_chip +
	    section * chips_per_section;
	uint32_t section_end = section_first + chips_per_section;

	if ((chip_select & 0x1000) == 0) {
		uint32_t address = chip_select & 0xfffU;

		if (address >= section_first && address < section_end) {
			selection.kind = ARRAY_SELECT_CHIP;
			selection.index = address - params->first_chip;
		}
	} else {
		uint32_t board = (chip_select >> 5) & 0x7fU;
		uint32_t board_first = board * 32;

		/*
		 * first_chip is a multiple of 32 and sections of a machine
		 * with several are whole blocks, so a board lies within one
		 * section; a one-section machine smaller than a board holds
		 * one partial board.
		 */
		if (board_first >= section_first && board_first < section_end) {
			selection.kind = ARRAY_SELECT_BOARD;
			selection.index = board - params->first_chip / 32;
			selection.first_chip = board_first - params->first_chip;
			selection.board_reg = (uint8_t)(chip_select & 0x1fU);
		}
	}
	return (selection);
}

void
array_decode(const cm2_array_params_t *params,
    const cm2_cycle_fields_t *fields, array_cycle_t *cycle,
    array_stop_t *stop)
{
	decode_cycle(params, fields, true, cycle, stop);
}

/*
 * The decode of one section's cycle fields. sends_heard: whether a
 * section of the section's partition group latches, so that a send-only
 * code's chips send (design-router.md 6.1); a code that latches is
 * always heard, by its own group.
 */
static void
decode_cycle(const cm2_array_params_t *params,
    const cm2_cycle_fields_t *fields, bool sends_heard, array_cycle_t *cycle,
    array_stop_t *stop)
{
	force_class_t force;

	bzero(cycle, sizeof(*cycle));
	cycle->op = (array_op_t)fields->cm_op;
	decode_instr(cycle, fields->instr);

	/* WE LO when the odd flip-flop is 1, WE HI when it is 0. */
	switch (fields->we_cntl) {
	case 1:
		cycle->write.lo = true;
		cycle->write.hi = true;
		break;
	case 2:
		cycle->write.lo = fields->odd;
		cycle->write.hi = !fields->odd;
		break;
	default:
		break;
	}
	cycle->parity_bad = fields->enc_a == ENC_A_CM_PARITY_ERROR;

	cycle->actions[ARRAY_TABLE_OPCODE] =
	    &opcode_table[OPCODE_INDEX(opcode_variant(cycle),
	    cycle->op == ARRAY_OP_ROUTE ? cycle->u.route.odd : cycle->pmode)];
	if (cycle->op == ARRAY_OP_RUG && cycle->u.rug.op <= ARRAY_RUG_R_A) {
		bool read = (cycle->u.rug.op & 1) != 0;

		cycle->actions[ARRAY_TABLE_RUG_REG] =
		    &rug_reg_table[RUG_REG_INDEX(cycle->u.rug.reg, read)];
	}
	if (cycle->op == ARRAY_OP_LOADA)
		cycle->actions[ARRAY_TABLE_FLAG_READ] =
		    &flag_read_table[cycle->u.loada.flagr];
	if (cycle->op == ARRAY_OP_LOADB)
		cycle->actions[ARRAY_TABLE_FLAG_READ] =
		    &flag_read_table[cycle->u.loadb.cond];
	if (cycle->op == ARRAY_OP_STORE)
		cycle->actions[ARRAY_TABLE_FLAG_WRITE] =
		    &flag_write_table[cycle->u.store.flagw];
	cycle->actions[ARRAY_TABLE_WRITE] = &write_table[fields->we_cntl];
	cycle->actions[ARRAY_TABLE_CUBE] = &cube_table[fields->cube_cntl * 2 +
	    (array_fields_load_cube_in(fields) ? 1 : 0)];
	cycle->cube_cntl = (uint8_t)fields->cube_cntl;
	cycle->cube_sends = cube_codes[fields->cube_cntl].sends;
	cycle->cube_latches = cube_codes[fields->cube_cntl].latches;
	if (!sends_heard && cycle->cube_latches == 0 && cycle->cube_sends != 0) {
		cycle->actions[ARRAY_TABLE_CUBE] = &cube_unheard;
		cycle->cube_sends = 0;
	}
	if (!cycle->parity_bad)
		force = FORCE_NONE;
	else if (cycle->op == ARRAY_OP_NOP || cycle->op == ARRAY_OP_READ)
		force = FORCE_UNCHECKED;
	else
		force = FORCE_RAISED;
	cycle->actions[ARRAY_TABLE_FORCE] = &force_table[force];
	cycle->actions[ARRAY_TABLE_IO] = io_table[fields->io_cntl];
	if (fields->enc_a == ENC_A_LATCH_LED)
		cycle->lights = &lights_action;

	cycle->owners = bundle_fields_owners(fields);
	cycle->router_action = array_router_action(fields);
	decode_parts(params, fields, cycle);

	/*
	 * The actions in rank order: the tables' entries, then each acting
	 * part's. The chips read INSTR where their opcode's row of the INSTR
	 * table reads a bit, a part's action where it declares reads_instr.
	 */
	cycle->bus_reader_rank = ARRAY_NO_ACTION_RANK;
	for (int t = 0; t < ARRAY_TABLE_COUNT; t++) {
		if (cycle->actions[t] == NULL)
			continue;
		cycle->reads |= cycle->actions[t]->reads;
		cycle->writes |= cycle->actions[t]->writes;
		add_action_parts(cycle, cycle->actions[t]);
		note_bus_reader(cycle, cycle->actions[t], (uint32_t)t,
		    t == ARRAY_TABLE_OPCODE && instr_read_bits(cycle->op) != 0);
	}
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		if (params->part_state[p] == CM2_ARRAY_PART_MODELED)
			cycle->modeled_parts |= (uint8_t)(1U << p);
		if (!cycle->parts.slot[p].acts)
			continue;
		note_bus_reader(cycle, &cycle->parts.slot[p].action,
		    part_rank((cm2_array_part_t)p),
		    cycle->parts.slot[p].action.reads_instr);
		cycle->reads |= cycle->parts.slot[p].action.reads;
		cycle->writes |= cycle->parts.slot[p].action.writes;
		cycle->hook_parts |= (uint8_t)(1U << p);
		if (cycle->parts.slot[p].action.node_rows)
			cycle->node_rows_parts |= (uint8_t)(1U << p);
		if (!cycle->parts.slot[p].action.settle_only)
			cycle->field_parts |= (uint8_t)(1U << p);
		add_action_parts(cycle, &cycle->parts.slot[p].action);
	}
	cycle->hook_parts &= cycle->modeled_parts;
	cycle->field_parts &= cycle->modeled_parts;
	cycle->value_parts &= cycle->modeled_parts;

	/*
	 * A RUG write of register 19 loads both enables of the error pin in
	 * the cycle whose errors the pin carries, and the pin reads them as
	 * the cycle leaves them [BETA pp. 14, 21-22]: such a cycle reads the
	 * values it writes, never what the enables held before it.
	 */
	if (writes_error_register(cycle))
		cycle->reads &= ~ERROR_PIN_READS;

	/*
	 * The marked values the cycle uses (design-array 5.2): MADDR where an
	 * entry or an acting part reads or writes memory; the odd flip-flop
	 * where WE-CNTL 2's single enable follows it or ROUTE forms INSTR<15>
	 * from it; the ALU byte where the opcode's row of the INSTR table
	 * reads any of bits 11:4.
	 */
	if (((cycle->reads | cycle->writes) & ITEM(MEMORY)) != 0)
		cycle->uses |= CM2_PROVENANCE_MADDR;
	if (fields->we_cntl == 2 || cycle->op == ARRAY_OP_ROUTE)
		cycle->uses |= CM2_PROVENANCE_ODD;
	if ((instr_read_bits(cycle->op) & ALU_BYTE_BITS) != 0)
		cycle->uses |= CM2_PROVENANCE_ALU_BYTE;

	/*
	 * The row carries MADDR only in a cycle that reaches memory there, so
	 * a cycle without a recorded use of MADDR leaves the row at 0, its
	 * idle value. A part's memory access at its per-node rows counts as a
	 * use of MADDR (design-array.md 5.2), but nothing reaches the cycle's
	 * row then: the memory port takes the rows the part's rows hook
	 * gives, which record their own aliases, and cycle_decode_stop()
	 * stops any other action that would reach the cycle's row beside them.
	 */
	if ((cycle->uses & CM2_PROVENANCE_MADDR) != 0 &&
	    cycle->node_rows_parts == 0)
		cycle->maddr_row = memory_row_index(params->memory_bits,
		    fields->maddr, &cycle->row_aliased);

	cycle_decode_stop(params, cycle, stop);
}

void
array_select(const cm2_array_params_t *params, uint32_t s,
    uint16_t chip_select, array_cycle_t *cycle, array_stop_t *stop)
{
	array_selection_t *selection = &cycle->selection[s];
	select_class_t class = SELECT_NO_BOARD;
	const array_action_t *entry;

	*selection = selected_chip(params, s, chip_select);
	if (selection->kind == ARRAY_SELECT_BOARD) {
		if (cycle->op == ARRAY_OP_READ)
			class = SELECT_BOARD_READ;
		else if (cycle->op == ARRAY_OP_LOADI)
			class = SELECT_BOARD_LOADI;
	}
	entry = &select_table[class];
	selection->entry = entry;

	bzero(stop, sizeof(*stop));
	stop->reason = ARRAY_STOP_NONE;
	stop->chip = CM2_ARRAY_NO_CHIP;
	stop->action_rank = ARRAY_NO_ACTION_RANK;
	if (entry->use == ARRAY_PART_USE_OBSERVABLE &&
	    params->part_state[entry->part] == CM2_ARRAY_PART_UNMODELED)
		offer_stop(stop, ARRAY_STOP_PART_UNMODELED,
		    ARRAY_TABLE_COUNT, entry);
	section_parts(cycle, s);
}

/*
 * The parts an action names: the part its use names, whose hooks the
 * step calls, and the parts whose values it reads.
 */
static void
add_action_parts(array_cycle_t *cycle, const array_action_t *action)
{
	if (action->use != ARRAY_PART_USE_NONE) {
		cycle->hook_parts |= (uint8_t)(1U << action->part);
		if (!action->settle_only)
			cycle->field_parts |= (uint8_t)(1U << action->part);
	}
	cycle->value_parts |= action->value_parts;
}

/*
 * The section's part masks (array_selection_t): the cycle's, from its
 * table entries and acting slots (a slot that only settles adds its part
 * to the hooks but not to the fields consumed), with its select entry's,
 * which names a part only under READ and LOADI, restricted to the modeled
 * parts. An unmodeled part never counts, since its observable use stops
 * at decode and its internal one is skipped; nor does an absent one,
 * whose fields act on nothing.
 */
static void
section_parts(array_cycle_t *cycle, uint32_t s)
{
	array_selection_t *selection = &cycle->selection[s];
	const array_action_t *entry = selection->entry;
	uint8_t hooks = cycle->hook_parts, values = cycle->value_parts;
	uint8_t fields = cycle->field_parts;

	if (entry->use != ARRAY_PART_USE_NONE) {
		hooks |= (uint8_t)(1U << entry->part);
		fields |= (uint8_t)(1U << entry->part);
	}
	values |= entry->value_parts;
	selection->hook_parts = hooks & cycle->modeled_parts;
	selection->used_parts = (hooks | values) & cycle->modeled_parts;
	selection->field_parts = (fields | values) & cycle->modeled_parts;
}

uint32_t
array_action_rank(const array_cycle_t *cycle, uint32_t section,
    const array_action_t *action)
{
	if (action == NULL)
		return (ARRAY_NO_ACTION_RANK);
	for (uint32_t rank = 0; rank < ARRAY_ACTION_RANKS; rank++) {
		if (array_section_action(cycle, section, rank) == action)
			return (rank);
	}
	return (ARRAY_NO_ACTION_RANK);
}

/*
 * The actions of a section in rank order: its cycle's entries in table
 * order, its select entry, then each acting part's declaration in part
 * order. NULL where the rank holds no action.
 */
const array_action_t *
array_section_action(const array_cycle_t *cycle, uint32_t section,
    uint32_t rank)
{
	if (rank < ARRAY_TABLE_COUNT)
		return (cycle->actions[rank]);
	if (rank == ARRAY_TABLE_COUNT)
		return (cycle->selection[section].entry);
	if (rank < ARRAY_ACTION_RANKS) {
		const array_part_cycle_t *slot =
		    &cycle->parts.slot[rank - ARRAY_TABLE_COUNT - 1];

		return (slot->acts ? &slot->action : NULL);
	}
	return (NULL);
}

/*
 * The chips' actions in a section, rank by rank: the entries of its cycle
 * and its select entry when that involves no part. NULL where the rank
 * holds none of theirs.
 */
const array_action_t *
array_chips_action(const array_cycle_t *cycle, uint32_t section,
    uint32_t rank)
{
	const array_action_t *action;

	if (rank >= ARRAY_CHIPS_RANKS)
		return (NULL);
	action = array_section_action(cycle, section, rank);
	if (rank == ARRAY_TABLE_COUNT && action != NULL &&
	    action->use != ARRAY_PART_USE_NONE)
		return (NULL);
	return (action);
}

/*
 * What the chips' actions in a section declare, rank by rank
 * (array_chips_action()): the one reading of their declarations, which
 * both the step's declares_bus() and the one-pass admission use. The
 * cube pins are not among the buses the one-pass step's chips' pass
 * folds: both steps drive and resolve them through step_bus(), which
 * calls a cube send's value hook, so a cube entry that reads the
 * router's values does not set folded_drive_reads_values.
 */
array_chips_declared_t
array_chips_declared(const array_cycle_t *cycle, uint32_t section)
{
	array_chips_declared_t declared = { 0 };

	for (uint32_t rank = 0; rank < ARRAY_CHIPS_RANKS; rank++) {
		const array_action_t *action = array_chips_action(cycle,
		    section, rank);
		unsigned int buses;

		if (action == NULL)
			continue;
		buses = action->drives | action->may_drive;
		declared.buses |= buses;
		if ((buses & ~(unsigned int)ARRAY_BUS_CUBE) != 0 &&
		    action->value_parts != 0)
			declared.folded_drive_reads_values = true;
	}
	return (declared);
}

/*
 * Whether the chips' actions in a section declare one of the buses, in
 * drives or may_drive: the test both the step's declares_bus() and the
 * one-pass admission (admit_one_pass()) ask of the chips.
 */
bool
array_chips_declare_bus(const array_cycle_t *cycle, uint32_t section,
    unsigned int buses)
{
	return ((array_chips_declared(cycle, section).buses & buses) != 0);
}

bool
array_stop_precedes(const array_stop_t *a, const array_stop_t *b)
{
	if (a->reason == ARRAY_STOP_NONE)
		return (false);
	if (b->reason == ARRAY_STOP_NONE)
		return (true);
	if (a->chip != b->chip)
		return (a->chip < b->chip);
	if (a->reason != b->reason)
		return (a->reason < b->reason);
	if (a->action_rank != b->action_rank)
		return (a->action_rank < b->action_rank);
	return (a->inference < b->inference);
}

/*
 * The lane rule can stop a section when a written group of memory lanes
 * has no driver that declares it in drives, or when two or more drivers
 * declare it at all. The drivers are the chips, whose declaration is the
 * union of their actions (array_chips_action()), and each acting part, the
 * matrix board through the section's select entry among them.
 */
bool
array_lane_rule_open(const cm2_array_params_t *params,
    const array_cycle_t *cycle, uint32_t s, array_bus_t bus)
{
	return ((array_lane_rules_open(params, cycle, s) & bus) != 0);
}

/*
 * The lane rule of each group of memory lanes at once, in one pass over
 * the section's drivers: the ARRAY_BUS_MEMORY bits whose rule is open.
 * Each driver is counted into every group it declares, and each group is
 * then judged on its own counts: open when the cycle writes it and no
 * driver always drives it, or when two drivers or more declare it. The
 * instruction bus, the cube pins and the global lines have no stop of
 * their own, so their bits are never set.
 */
uint8_t
array_lane_rules_open(const cm2_array_params_t *params,
    const array_cycle_t *cycle, uint32_t s)
{
	const array_action_t *entry = cycle->selection[s].entry;
	lane_counts_t counts = { .declaring = { 0 } };
	uint8_t chips_drives = 0, chips_any = 0;
	uint8_t written = 0, open = 0;

	if (cycle->write.lo)
		written |= ARRAY_BUS_LO | ARRAY_BUS_CHECK;
	if (cycle->write.hi)
		written |= ARRAY_BUS_HI | ARRAY_BUS_CHECK;

	/* The chips are one driver: the union of their actions. */
	for (uint32_t rank = 0; rank < ARRAY_CHIPS_RANKS; rank++) {
		const array_action_t *action = array_chips_action(cycle, s,
		    rank);

		if (action == NULL)
			continue;
		chips_drives |= action->drives;
		chips_any |= action->drives | action->may_drive;
	}
	count_lane_driver(&counts, chips_any, chips_drives);

	if (entry != NULL && entry->use != ARRAY_PART_USE_NONE &&
	    params->part_state[entry->part] == CM2_ARRAY_PART_MODELED)
		count_lane_driver(&counts, entry->drives | entry->may_drive,
		    entry->drives);

	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const array_action_t *action = &cycle->parts.slot[p].action;

		if (cycle->parts.slot[p].acts)
			count_lane_driver(&counts,
			    action->drives | action->may_drive, action->drives);
	}

	for (size_t i = 0; i < CM2_NITEMS(lane_groups); i++) {
		bool written_undriven = (written & lane_groups[i]) != 0 &&
		    counts.driven_always[i] == 0;

		if (written_undriven || counts.declaring[i] >= 2)
			open |= (uint8_t)lane_groups[i];
	}
	return (open);
}

/*
 * Count one driver into each group of memory lanes: declares is every
 * bus it may drive, drives every bus it always drives.
 */
static void
count_lane_driver(lane_counts_t *counts, uint8_t declares, uint8_t drives)
{
	for (size_t i = 0; i < CM2_NITEMS(lane_groups); i++) {
		if ((declares & lane_groups[i]) != 0)
			counts->declaring[i]++;
		if ((drives & lane_groups[i]) != 0)
			counts->driven_always[i]++;
	}
}

/*
 * Whether a section's cycle acts on the chips and the memory port alone,
 * the two owners whose work the step functions do (design-array.md
 * section 6.14): no owner whose hooks the step calls is involved. A part
 * counts when the section uses it (array_selection_t.used_parts), its
 * values included, since reading them needs the part. A built-in other
 * than the chips and the memory port, the front-panel lights or a
 * sequencer code, counts whenever a field or code it owns acts
 * (cycle->owners.others), since the step calls its hooks on every such
 * bundle. The test names the owners it
 * admits, so an owner added later is refused without an edit here.
 * Fusion and the audits use it, since a loop over words cannot run
 * another owner's receive between two bundles and a quiet repeat runs no
 * receive at all; the one-pass step, which runs one bundle, admits by
 * array_chips_alone() instead.
 */
bool
array_cycle_chips_only(const array_cycle_t *cycle, uint32_t s)
{
	return (!cycle->owners.others && cycle->selection[s].used_parts == 0);
}

/*
 * The one predicate for which sections sample their instruction bus,
 * from the readers the decode noted (note_bus_reader()).
 */
bool
array_cycle_reads_bus(const array_cycle_t *cycle)
{
	return (cycle->bus_reader != NULL);
}

/*
 * Whether a cycle is a STORE that writes flag 4 or 5, which the flag
 * write table makes a write of nothing; each engine records the inference
 * reserved-flag-write for such a cycle.
 */
bool
array_store_writes_reserved_flag(const array_cycle_t *cycle)
{
	return (cycle->op == ARRAY_OP_STORE &&
	    (cycle->u.store.flagw == 4 || cycle->u.store.flagw == 5));
}

array_bus_t
array_route_output_half(const array_cycle_t *cycle)
{
	if (cycle->op != ARRAY_OP_ROUTE)
		cm2_fatal("the output half of a cycle that is no ROUTE");
	return (cycle->u.route.odd ? ARRAY_BUS_LO : ARRAY_BUS_HI);
}

/*
 * A write may leave a deviating word unless every lane it writes, both
 * halves and the check lanes, is driven by drivers whose check lanes carry
 * E of their data: a part whose action declares ecc_check_lanes, whatever
 * the chips' mode, or the chips in ECC mode. A part that may drive the
 * lanes otherwise makes any write suspect.
 *
 * The first part on the memory lanes decides: a lane two drivers drive
 * stops the bundle as bus-conflict, and a written lane none drives as
 * floating-write (resolve_memory()), so a bundle that commits a full
 * write that part drives whole has every written lane from it alone,
 * whatever any other part or the chips declare.
 */
bool
array_write_may_deviate(const array_cycle_t *cycle, bool parity)
{
	uint8_t chips_drives = 0;

	if (!cycle->write.lo && !cycle->write.hi)
		return (false);
	/* A half-word write stores the check bits of the whole bus. */
	if (!cycle->write.lo || !cycle->write.hi)
		return (true);
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const array_part_cycle_t *slot = &cycle->parts.slot[p];

		if (!slot->acts || ((slot->action.drives |
		    slot->action.may_drive) & ARRAY_BUS_MEMORY) == 0)
			continue;
		return (!(slot->action.ecc_check_lanes &&
		    (slot->action.drives & ARRAY_BUS_MEMORY) ==
		    ARRAY_BUS_MEMORY));
	}
	if (parity)
		return (true);
	for (int t = 0; t < ARRAY_TABLE_COUNT; t++) {
		if (cycle->actions[t] != NULL)
			chips_drives |= cycle->actions[t]->drives;
	}
	return ((chips_drives & ARRAY_BUS_MEMORY) != ARRAY_BUS_MEMORY);
}

/*
 * Decode a bundle at issue. Only the sections in the bundle's clocked mask
 * take part, and the records of the others are not read: clocked sections
 * whose cycle fields agree, and whose partition groups agree in whether
 * they latch, share one decoded cycle, decoded once; each clocked
 * section's chip select then becomes its selection. The bundle's
 * decode-time stop is the least of the lowest clocked section that has
 * one; the marks are derived over every clocked section's actions against
 * the mark summary, before the bundle's own writes are counted into it.
 * The caller has checked the mask (array_clocked_valid()).
 *
 * The latching groups come from the records alone into a local, stored
 * in the bundle only at the end, since a reused bundle still holds its
 * previous record's latching until then and the decode never reads it.
 * Once every clocked section has its selection, admit_one_pass() decides
 * the one-pass step's facts.
 */
void
array_decode_bundle(cm2_array_t *array, const cm2_bundle_t *records,
    uint64_t cycle_number, array_bundle_t *bundle)
{
	const cm2_array_params_t *params = &array->params;
	array_stop_t cycle_stops[CM2_ARRAY_MAX_SECTIONS];
	bool cycle_heard[CM2_ARRAY_MAX_SECTIONS];
	uint8_t latching = latching_groups(records);
	bool records_differ = false;
	uint32_t first_clocked;

	bundle->cycle = cycle_number;
	bundle->clocked = records->clocked;
	bundle->ncycles = 0;
	bundle->added_status_write = false;
	bundle->added_deviating_write = false;
	bundle->added_arming = 0;
	bcopy(records, &bundle->records, sizeof(bundle->records));
	bzero(&bundle->decode_stop, sizeof(bundle->decode_stop));
	bundle->decode_stop.reason = ARRAY_STOP_NONE;
	bundle->decode_stop.chip = CM2_ARRAY_NO_CHIP;
	bundle->decode_stop.action_rank = ARRAY_NO_ACTION_RANK;
	bundle->decode_stop.cycle = cycle_number;

	/* Group the clocked sections whose cycle fields agree, in order. */
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		bundle->cycle_of[s] = ARRAY_NO_CYCLE;
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		const cm2_cycle_fields_t *fields = &records->section[s].fields;
		bool heard = (latching >> (records->group[s] &
		    (CM2_ARRAY_MAX_SECTIONS - 1)) & 1) != 0;
		uint8_t found = bundle->ncycles;

		for (uint8_t c = 0; c < bundle->ncycles; c++) {
			uint32_t first =
			    group_first_section(bundle->cycles[c].group);

			if (cycle_heard[c] == heard &&
			    cm2_cycle_fields_equal(fields,
			    &records->section[first].fields)) {
				found = c;
				break;
			}
		}
		if (found == bundle->ncycles) {
			decode_cycle(params, fields, heard,
			    &bundle->cycles[found], &cycle_stops[found]);
			bundle->cycles[found].cycle = cycle_number;
			cycle_heard[found] = heard;
			bundle->ncycles++;
		}
		bundle->cycles[found].group |= (uint8_t)(1U << s);
		bundle->cycle_of[s] = found;
	}
	/*
	 * The records differ when two clocked sections' cycle fields do;
	 * sections whose fields agree may still decode to two cycles, one
	 * heard and one not, and those records agree.
	 */
	first_clocked = group_first_section(bundle->clocked);
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		if (!cm2_cycle_fields_equal(&records->section[s].fields,
		    &records->section[first_clocked].fields))
			records_differ = true;
	}

	/* Each clocked section's selection, and its decode-time stops. */
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		array_cycle_t *cycle;
		array_stop_t section_stop;
		array_stop_t select_stop;

		cycle = &bundle->cycles[bundle->cycle_of[s]];
		section_stop = cycle_stops[bundle->cycle_of[s]];

		array_select(params, s, records->section[s].chip_select,
		    cycle, &select_stop);
		if (array_stop_precedes(&select_stop, &section_stop))
			section_stop = select_stop;

		/*
		 * The agreeing-records rule: a part that models only sections
		 * whose records agree stops, in a bundle whose records differ,
		 * at every action of its that is not node-local.
		 */
		if (records_differ) {
			for (uint32_t rank = 0; rank < ARRAY_ACTION_RANKS;
			    rank++) {
				const array_action_t *action =
				    array_section_action(cycle, s, rank);

				if (action == NULL || action->node_local ||
				    action->use == ARRAY_PART_USE_NONE)
					continue;
				if (params->part_state[action->part] !=
				    CM2_ARRAY_PART_MODELED ||
				    params->part_ops[action->part]->reach !=
				    CM2_ARRAY_REACH_AGREEING_RECORDS)
					continue;
				offer_stop(&section_stop,
				    ARRAY_STOP_PART_UNMODELED, rank, action);
			}
		}
		if (section_stop.reason != ARRAY_STOP_NONE &&
		    bundle->decode_stop.reason == ARRAY_STOP_NONE) {
			bundle->decode_stop = section_stop;
			bundle->decode_stop.cycle = cycle_number;
		}
	}

	admit_one_pass(params, bundle, latching != 0);
	bundle->latching = latching != 0;
	array_bundle_marks(array, bundle);
}

/*
 * The one-pass step's facts of a decoded bundle whose clocked sections
 * all have their selections: chips_alone, whether the packed engine may
 * take it; cube_bus, whether the cube pins run; and lanes_read, whether
 * the lanes are filled before them.
 *
 * - Every clocked section passes array_chips_alone().
 * - The cube bus runs where the bundle latches, so the cube-wire part
 *   resolves the pins, or where some clocked section's chips declare the
 *   cube pins (array_chips_declare_bus()). The one pass then runs them
 *   through step_bus() as the step bus by bus does, so latching refuses
 *   nothing.
 * - Where some clocked section's part may read the lanes
 *   (array_parts_read_lanes()) or its chips' cube send may
 *   (array_cube_send_reads_lanes()), no clocked section drives or writes
 *   one (array_lanes_undriven()), so every lane the one pass fills before
 *   the cube pins and the receives carries what the step bus by bus
 *   resolves. The condition is the bundle's because a part's reach can
 *   cross sections.
 *
 * With chips_alone clear nothing reads cube_bus or lanes_read, which may
 * then be left partial.
 */
static void
admit_one_pass(const cm2_array_params_t *params, array_bundle_t *bundle,
    bool latching)
{
	bundle->chips_alone = true;
	bundle->cube_bus = latching;
	bundle->lanes_read = false;
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		const array_cycle_t *cycle = array_bundle_cycle(bundle, s);

		if (!array_chips_alone(params, cycle, s)) {
			bundle->chips_alone = false;
			return;
		}
		if (array_chips_declare_bus(cycle, s, ARRAY_BUS_CUBE))
			bundle->cube_bus = true;
		if (array_parts_read_lanes(cycle, s) ||
		    array_cube_send_reads_lanes(cycle, s))
			bundle->lanes_read = true;
	}
	if (!bundle->lanes_read)
		return;
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		if (!array_lanes_undriven(params, array_bundle_cycle(bundle, s),
		    s))
			bundle->chips_alone = false;
	}
}

/*
 * The partition groups some clocked section of which latches, bit g for
 * group g, from the records alone (design-router.md 6.1): a section
 * latches when its CUBE-CNTL code latches. The groups are canonical
 * (bundle_acceptable()), so each is below CM2_ARRAY_MAX_SECTIONS; the
 * mask keeps the shift defined whatever a caller passes.
 */
_Static_assert((CM2_ARRAY_MAX_SECTIONS & (CM2_ARRAY_MAX_SECTIONS - 1)) == 0,
    "a group masks to a section by the section count less one");

static uint8_t
latching_groups(const cm2_bundle_t *records)
{
	uint8_t latching = 0;

	ARRAY_FOREACH_CLOCKED(s, records->clocked) {
		if (cube_codes[records->section[s].fields.cube_cntl].latches !=
		    0)
			latching |= (uint8_t)(1U << (records->group[s] &
			    (CM2_ARRAY_MAX_SECTIONS - 1)));
	}
	return (latching);
}

/*
 * The marks: may_stop, may_raise_error, node locality and idleness, over
 * the actions of every clocked section, the entries its cycle selects,
 * its select entry and each acting part's declaration. The memory checks
 * count where the chips load memory and the word may fail its check; a
 * part's own error output counts where its issue hook keeps the part code
 * for the section, from the same test of the lanes. Idleness is judged
 * once per decoded cycle rather than once per clocked section, which is
 * equal because cycle_idle() reads only the cycle and never a section's
 * select entry (selection[s]): the bundle's cycles are those its clocked
 * sections execute, each decoded for at least one of them.
 */
void
array_bundle_marks(const cm2_array_t *array, array_bundle_t *bundle)
{
	const cm2_array_params_t *params = &array->params;
	const array_mark_summary_t *summary = &array->marks;
	array_marks_t marks = {
		.may_stop = bundle->decode_stop.reason != ARRAY_STOP_NONE ||
		    params->strict,
		.may_raise_error = false,
		.node_local = true,
		.idle = true,
	};

	for (uint8_t c = 0; c < bundle->ncycles; c++) {
		if (!cycle_idle(&bundle->cycles[c]))
			marks.idle = false;
	}

	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		const array_cycle_t *cycle;
		bool parity_possible;
		bool row_may_deviate;
		bool lanes_may_fail_check;
		bool part_drives_lanes = false;
		bool loads_memory = false;

		cycle = array_bundle_cycle(bundle, s);
		parity_possible = cycle->pmode ||
		    cycle->op == ARRAY_OP_ROUTE || summary->parity_chips != 0 ||
		    summary->queued_status_writes != 0;
		/*
		 * A part's per-node rows are known only in the step, so every
		 * row may be the one its cycle reaches.
		 */
		row_may_deviate = summary->queued_deviating_writes != 0;
		if (cycle->node_rows_parts != 0)
			row_may_deviate |= array->engine_ops->
			    any_row_may_deviate(array->engine);
		else
			row_may_deviate |= array->engine_ops->row_may_deviate(
			    array->engine, array_cycle_row(cycle));

		for (uint32_t rank = 0; rank < ARRAY_ACTION_RANKS; rank++) {
			const array_action_t *action =
			    array_section_action(cycle, s, rank);

			if (action == NULL)
				continue;
			if (rank > ARRAY_TABLE_COUNT && ((action->drives |
			    action->may_drive) & ARRAY_BUS_MEMORY) != 0)
				part_drives_lanes = true;
			if (array_action_stops(params, action) != 0)
				marks.may_stop = true;
			if ((action->errors & ~(ARRAY_ERROR_MEMORY_CHECKS |
			    ARRAY_ERROR_BIT(ARRAY_ERROR_PART))) != 0)
				marks.may_raise_error = true;
			/*
			 * The memory checks are codes of the chips that load
			 * the lanes: a part's load counts only where its action
			 * declares one; its own checks raise the part code.
			 */
			if ((action->reads & ITEM(MEMORY)) != 0 &&
			    (rank < ARRAY_CHIPS_RANKS ||
			    (action->errors & ARRAY_ERROR_MEMORY_CHECKS) != 0))
				loads_memory = true;
			if (!action->node_local)
				marks.node_local = false;
		}
		lanes_may_fail_check = parity_possible || row_may_deviate ||
		    part_drives_lanes;
		if (loads_memory && lanes_may_fail_check)
			marks.may_raise_error = true;
		if (part_code_kept(array, cycle, s, lanes_may_fail_check))
			marks.may_raise_error = true;
		if (array_lane_rules_open(params, cycle, s) != 0)
			marks.may_stop = true;
	}
	bundle->marks = marks;
}

/*
 * Whether some acting part keeps its declared part code in section s:
 * what its issue hook returns from the part's committed state and the
 * section's facts, or the declaration itself for a part without one.
 */
static bool
part_code_kept(const cm2_array_t *array, const array_cycle_t *cycle,
    uint32_t s, bool lanes_may_fail_check)
{
	const cm2_array_params_t *params = &array->params;
	const uint8_t part_code = ARRAY_ERROR_BIT(ARRAY_ERROR_PART);

	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const array_part_cycle_t *slot = &cycle->parts.slot[p];
		array_issue_facts_t facts = {
			.lanes_may_fail_check = lanes_may_fail_check,
			.queued_arming = array->marks.queued_arming[p] != 0,
		};
		uint8_t kept;

		if (!slot->acts || (slot->action.errors & part_code) == 0)
			continue;
		kept = slot->action.errors;
		if (params->part_state[p] == CM2_ARRAY_PART_MODELED &&
		    params->part_ops[p]->issue != NULL)
			kept = params->part_ops[p]->issue(params->part_self[p],
			    slot, s, &facts) & slot->action.errors;
		if ((kept & part_code) != 0)
			return (true);
	}
	return (false);
}

/*
 * Whether a decoded cycle is idle: its opcode is NOP and none of the
 * actions it selects, the tables', the front-panel lights' or a part's,
 * declares a stop, an error, a bus, a part use or an item it loads. A
 * section's select entry acts only under READ and LOADI, so a NOP's is
 * always inert and the test needs no chip select.
 */
static bool
cycle_idle(const array_cycle_t *cycle)
{
	if (cycle->op != ARRAY_OP_NOP)
		return (false);
	for (int t = 0; t < ARRAY_TABLE_COUNT; t++) {
		if (!action_inert(cycle->actions[t]))
			return (false);
	}
	if (!action_inert(cycle->lights))
		return (false);
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const array_part_cycle_t *slot = &cycle->parts.slot[p];

		if (slot->acts && !action_inert(&slot->action))
			return (false);
	}
	return (true);
}

/*
 * The stops an action may raise on a machine: those it declares, and
 * part-unmodeled when it reads a value of an unmodeled part, which
 * array_step_part_value() raises on the reading chip. Deriving the stop
 * keeps a machine whose parts are modeled from counting it, so the
 * reads cost no drain there.
 */
uint32_t
array_action_stops(const cm2_array_params_t *params,
    const array_action_t *action)
{
	uint32_t stops = action->stops;

	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		if ((action->value_parts >> p & 1) != 0 &&
		    params->part_state[p] == CM2_ARRAY_PART_UNMODELED)
			stops |= ARRAY_STOP_BIT(ARRAY_STOP_PART_UNMODELED);
	}
	return (stops);
}

/* An action that declares nothing a bundle could change; NULL is one. */
static bool
action_inert(const array_action_t *action)
{
	return (action == NULL || (action->stops == 0 &&
	    action->errors == 0 && action->drives == 0 &&
	    action->may_drive == 0 && action->use == ARRAY_PART_USE_NONE &&
	    action->value_parts == 0 && action->writes == 0 &&
	    !action->loads_lights &&
	    action->io_load == ARRAY_IO_LOAD_NONE));
}

/*
 * Decode the record's cycle fields as issue does, with the array's
 * parameters and nothing dynamic, and apply the cycle's idle test.
 */
bool
cm2_array_record_idle(const cm2_array_t *array,
    const cm2_section_record_t *record)
{
	array_cycle_t cycle;
	array_stop_t stop;

	if (!cm2_section_record_canonical(record))
		cm2_fatal("the idle test of a record that is not canonical");
	array_decode(&array->params, &record->fields, &cycle, &stop);
	return (cycle_idle(&cycle));
}

/*
 * The items a section's actions read and load: its cycle's, its select
 * entry's.
 */
void
array_section_actions(const array_cycle_t *cycle, uint32_t s,
    uint64_t *reads, uint64_t *writes)
{
	const array_action_t *entry = cycle->selection[s].entry;

	*reads = cycle->reads;
	*writes = cycle->writes;
	if (entry != NULL) {
		*reads |= entry->reads;
		*writes |= entry->writes;
	}
}

/*
 * The cycle's own decode-time stop: an entry for a field value with no
 * defined meaning, an observable use of an unmodeled part, or a break of
 * the bus-read rule. The least by reason, then by the action's rank.
 */
static void
cycle_decode_stop(const cm2_array_params_t *params,
    const array_cycle_t *cycle, array_stop_t *stop)
{
	bzero(stop, sizeof(*stop));
	stop->reason = ARRAY_STOP_NONE;
	stop->chip = CM2_ARRAY_NO_CHIP;
	stop->action_rank = ARRAY_NO_ACTION_RANK;

	for (int t = 0; t < ARRAY_TABLE_COUNT; t++) {
		const array_action_t *action = cycle->actions[t];

		if (action == NULL)
			continue;
		if (action->decode_stop != ARRAY_STOP_NONE)
			offer_stop(stop, action->decode_stop, (uint32_t)t,
			    action);
		if (action->use == ARRAY_PART_USE_OBSERVABLE &&
		    params->part_state[action->part] ==
		    CM2_ARRAY_PART_UNMODELED)
			offer_stop(stop, ARRAY_STOP_PART_UNMODELED,
			    (uint32_t)t, action);
	}
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const array_part_cycle_t *slot = &cycle->parts.slot[p];

		if (slot->acts && slot->action.decode_stop != ARRAY_STOP_NONE)
			offer_stop(stop, slot->action.decode_stop,
			    part_rank((cm2_array_part_t)p), &slot->action);
		/*
		 * The memory port takes one address per node in a cycle. A
		 * part that reaches memory at its own per-node rows, as
		 * SPRINT's ISOP does, leaves no row for another action that
		 * loads from memory or drives the lanes at the cycle's row, so
		 * the pair stops, naming the part's action (design-array.md
		 * 7.2). The write enable stores the resolved lanes at the
		 * part's rows, so it is no such action.
		 */
		if (slot->acts && slot->action.node_rows &&
		    others_reach_cycle_row(cycle, p))
			offer_stop(stop, ARRAY_STOP_PART_UNMODELED,
			    part_rank((cm2_array_part_t)p), &slot->action);
	}
	offer_bus_read_conflict(cycle, stop);
}

/*
 * The bus-read rule. In a cycle with an action that declares reads_bus,
 * the section's sequencer releases its instruction bus, which then
 * carries a chip's, a board's or nothing's word instead of INSTR. An
 * action that takes a value from INSTR would read a word the bus does
 * not carry, and a second bus read would share the bus, so either beside
 * a bus read is the stop bus-read-conflict. Readership comes from
 * declarations alone, never from a list of operations.
 *
 * note_bus_reader() sees each action once, in rank order: the first that
 * reads the bus is the cycle's bus reader, and the first other that
 * reads the bus or INSTR, before or after it, is bus_other. The select
 * entries declare neither, which a unit test holds them to, so the rule
 * needs no section and runs on the cycle.
 */
static void
note_bus_reader(array_cycle_t *cycle, const array_action_t *action,
    uint32_t rank, bool reads_instr)
{
	if (action->reads_bus && cycle->bus_reader == NULL) {
		cycle->bus_reader = action;
		cycle->bus_reader_rank = rank;
	} else if ((action->reads_bus || reads_instr) &&
	    cycle->bus_other == NULL) {
		cycle->bus_other = action;
	}
}

/*
 * The stop names the bus reader as its action, at the reader's rank,
 * and the other action in its detail.
 */
static void
offer_bus_read_conflict(const array_cycle_t *cycle, array_stop_t *best)
{
	array_stop_t offered;

	if (cycle->bus_reader == NULL || cycle->bus_other == NULL)
		return;
	offered = (array_stop_t){
		.reason = ARRAY_STOP_BUS_READ_CONFLICT,
		.chip = CM2_ARRAY_NO_CHIP,
		.action_rank = cycle->bus_reader_rank,
		.action_name = cycle->bus_reader->name,
		.detail = cycle->bus_other->name,
		.part = cycle->bus_reader->part,
		.inference = CM2_INFERENCE_NONE,
	};
	if (array_stop_precedes(&offered, best))
		*best = offered;
}

/* Whether an action loads from memory or drives the memory lanes. */
static bool
reaches_memory(const array_action_t *action)
{
	return ((action->reads & ITEM(MEMORY)) != 0 ||
	    ((action->drives | action->may_drive) & ARRAY_BUS_MEMORY) != 0);
}

/*
 * Whether an action of the cycle other than part own's reaches memory,
 * which it would do at the cycle's row: any chips' entry and any other
 * acting part. The write entries declare only what they write, so the
 * write enable, which stores the resolved lanes at the part's rows,
 * reaches nothing here.
 */
static bool
others_reach_cycle_row(const array_cycle_t *cycle, int own)
{
	for (int t = 0; t < ARRAY_TABLE_COUNT; t++) {
		const array_action_t *action = cycle->actions[t];

		if (action != NULL && reaches_memory(action))
			return (true);
	}
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const array_part_cycle_t *slot = &cycle->parts.slot[p];

		if (p != own && slot->acts && reaches_memory(&slot->action))
			return (true);
	}
	return (false);
}

/*
 * The lowest section of a group of sections that share a decoded cycle,
 * whose record stands for the group's cycle fields. A group is never
 * empty: the section that opens it is its first member.
 */
static uint32_t
group_first_section(uint8_t group)
{
	uint32_t first = 0;

	while (first < CM2_ARRAY_MAX_SECTIONS && (group & (1U << first)) == 0)
		first++;
	if (first == CM2_ARRAY_MAX_SECTIONS)
		cm2_fatal("an empty group of sections");
	return (first);
}

static opcode_variant_t
opcode_variant(const array_cycle_t *cycle)
{
	switch (cycle->op) {
	case ARRAY_OP_NOP:
		return (VARIANT_NOP);
	case ARRAY_OP_LOADA:
		return (cycle->u.loada.bsel ? VARIANT_LOADA_BSEL :
		    VARIANT_LOADA);
	case ARRAY_OP_LOADB:
		return (VARIANT_LOADB);
	case ARRAY_OP_STORE:
		return (VARIANT_STORE);
	case ARRAY_OP_READ:
		return (VARIANT_READ);
	case ARRAY_OP_LOADI:
		return (VARIANT_LOADI);
	case ARRAY_OP_ROUTE:
		return (VARIANT_ROUTE);
	case ARRAY_OP_RUG:
		return ((opcode_variant_t)((int)VARIANT_RUG_W_C +
		    (int)cycle->u.rug.op));
	case ARRAY_OP_COUNT:
		break;
	}
	cm2_fatal("opcode %d out of range", (int)cycle->op);
}

/* The INSTR fields of the cycle's opcode, through instr_fields[] only. */
static void
decode_instr(array_cycle_t *cycle, uint16_t instr)
{
	cycle->mbz_set = instr & instr_mbz_mask[cycle->op];
	switch (cycle->op) {
	case ARRAY_OP_LOADA:
		cycle->u.loada.flagr = (uint8_t)instr_get(instr,
		    INSTR_LOADA_FLAGR);
		cycle->u.loada.bsel = instr_get(instr, INSTR_LOADA_BSEL) != 0;
		cycle->u.loada.aluc = (uint8_t)instr_get(instr,
		    INSTR_LOADA_ALUC);
		cycle->pmode = instr_get(instr, INSTR_LOADA_PMODE) != 0;
		break;
	case ARRAY_OP_LOADB:
		cycle->u.loadb.cond = (uint8_t)instr_get(instr,
		    INSTR_LOADB_COND);
		cycle->u.loadb.inv = instr_get(instr, INSTR_LOADB_INV) != 0;
		cycle->u.loadb.alus = (uint8_t)instr_get(instr,
		    INSTR_LOADB_ALUS);
		cycle->pmode = instr_get(instr, INSTR_LOADB_PMODE) != 0;
		break;
	case ARRAY_OP_STORE:
		cycle->u.store.flagw = (uint8_t)instr_get(instr,
		    INSTR_STORE_FLAGW);
		cycle->u.store.edge = instr_get(instr, INSTR_STORE_EDGE) != 0;
		cycle->u.store.cube = (uint8_t)instr_get(instr,
		    INSTR_STORE_CUBE);
		cycle->pmode = instr_get(instr, INSTR_STORE_PMODE) != 0;
		break;
	case ARRAY_OP_LOADI:
		cycle->u.loadi_data = instr_get(instr, INSTR_LOADI_DATA);
		break;
	case ARRAY_OP_ROUTE:
		cycle->u.route.cycle = (uint8_t)instr_get(instr,
		    INSTR_ROUTE_CYCLE);
		cycle->u.route.check = (uint8_t)instr_get(instr,
		    INSTR_ROUTE_CHECK);
		cycle->u.route.xor_bits = (uint8_t)instr_get(instr,
		    INSTR_ROUTE_XOR);
		cycle->u.route.snarf = (uint8_t)instr_get(instr,
		    INSTR_ROUTE_SNARF);
		cycle->u.route.odd = instr_get(instr, INSTR_ROUTE_ODD) != 0;
		break;
	case ARRAY_OP_RUG:
		cycle->u.rug.op = instr_rug_op(instr);
		cycle->u.rug.reg = (uint8_t)instr_get(instr, INSTR_RUG_REG);
		cycle->pmode = instr_get(instr, INSTR_RUG_PMODE) != 0;
		break;
	case ARRAY_OP_NOP:
	case ARRAY_OP_READ:
		break;			/* no chip reads the bits */
	case ARRAY_OP_COUNT:
		cm2_fatal("opcode %d out of range", (int)cycle->op);
	}
}

/*
 * Whether a settle-only action declares nothing but an internal use of its
 * part: no stop, error, bus, read, write, value or output, so the slot can
 * change no canonical value and consume no field.
 */
static bool
settle_only_inert(const array_action_t *action)
{
	return (action->use == ARRAY_PART_USE_INTERNAL &&
	    action->decode_stop == ARRAY_STOP_NONE && action->stops == 0 &&
	    action->errors == 0 && action->drives == 0 &&
	    action->may_drive == 0 && action->reads == 0 &&
	    action->writes == 0 && action->value_parts == 0 &&
	    !action->ecc_check_lanes && !action->arms && !action->late_global);
}

/*
 * Each part's slot, which decode_cycle() has zeroed. A modeled part with
 * a decode hook decodes the cycle fields itself; one without, which
 * reads no field, never acts in its slot. An unmodeled part acts, and
 * stops at decode, exactly when the record uses a field or code it owns;
 * an absent part's fields act on nothing. A slot that declares errors
 * also reads the error-pin enables.
 */
static void
decode_parts(const cm2_array_params_t *params,
    const cm2_cycle_fields_t *fields, array_cycle_t *cycle)
{
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		array_part_cycle_t *slot = &cycle->parts.slot[p];

		switch (params->part_state[p]) {
		case CM2_ARRAY_PART_MODELED:
			if (params->part_ops[p]->decode == NULL)
				continue;
			params->part_ops[p]->decode(params->part_config[p],
			    fields, slot);
			break;
		case CM2_ARRAY_PART_UNMODELED:
			if ((cycle->owners.parts >> p & 1) == 0)
				continue;
			slot->acts = true;
			slot->action = unmodeled_part_actions[p];
			break;
		case CM2_ARRAY_PART_ABSENT:
			continue;
		}
		if (!slot->acts) {
			bzero(slot, sizeof(*slot));
			continue;
		}
		if (slot->action.node_rows &&
		    (params->part_state[p] != CM2_ARRAY_PART_MODELED ||
		    params->part_ops[p]->rows == NULL))
			cm2_fatal("part %s: action %s declares node_rows "
			    "without a rows hook", cm2_array_part_name(
			    (cm2_array_part_t)p), slot->action.name);
		if (slot->action.settle_only && !settle_only_inert(&slot->action))
			cm2_fatal("part %s: settle-only action %s declares more "
			    "than an internal use", cm2_array_part_name(
			    (cm2_array_part_t)p), slot->action.name);
		/*
		 * The provenance recorders take a part's reads of INSTR from
		 * bundle_fields.c's list, and the bus-read rule from the
		 * declaration, so the two must agree: a part that declares
		 * reads_instr is one the list names as a reader of instr.
		 */
		if (slot->action.reads_instr &&
		    !bundle_field_lists_part(BUNDLE_FIELD_INSTR,
		    (cm2_array_part_t)p))
			cm2_fatal("part %s: action %s declares "
			    "reads_instr, but bundle_fields.c does not list "
			    "the part as a reader of instr",
			    cm2_array_part_name((cm2_array_part_t)p),
			    slot->action.name);
		/*
		 * An error code a part raises on a chip reaches the chip's error
		 * pin, which reads the enables, as every table entry that
		 * declares an error does. The part code passes no chip enable.
		 */
		if ((slot->action.errors &
		    ~ARRAY_ERROR_BIT(ARRAY_ERROR_PART)) != 0)
			slot->action.reads |= ERROR_PIN_READS;
	}
}

/* A RUG cycle's operation: R/W + 2 A/C + 4 NEWS. */
static array_rug_op_t
instr_rug_op(uint16_t instr)
{
	return ((array_rug_op_t)(instr_get(instr, INSTR_RUG_RW) |
	    instr_get(instr, INSTR_RUG_AC) << 1 |
	    instr_get(instr, INSTR_RUG_NEWS) << 2));
}

/*
 * Whether a record's cycle loads cube-in itself: ROUTE, RUG-NEWS and
 * RUG-CUBE, the cycles in which a latching code is undefined and stops
 * at decode [BETA p. 7]. The cube table's index and the differential
 * generator, which keeps its latching codes off these cycles, both ask
 * it.
 */
bool
array_fields_load_cube_in(const cm2_cycle_fields_t *fields)
{
	array_rug_op_t rug_op;

	if (fields->cm_op == ARRAY_OP_ROUTE)
		return (true);
	if (fields->cm_op != ARRAY_OP_RUG)
		return (false);
	rug_op = instr_rug_op(fields->instr);
	return (rug_op == ARRAY_RUG_NEWS || rug_op == ARRAY_RUG_CUBE);
}

/*
 * The cube groups a CUBE-CNTL code sends from and latches into
 * (ARRAY_CUBE_GROUP_EVEN, ARRAY_CUBE_GROUP_ODD), from the one code
 * table, for the differential generator's legal draws. Only the code's
 * three bits are read.
 */
uint8_t
array_cube_code_sends(uint32_t code)
{
	return (cube_codes[code & 7].sends);
}

uint8_t
array_cube_code_latches(uint32_t code)
{
	return (cube_codes[code & 7].latches);
}

static bool
writes_error_register(const array_cycle_t *cycle)
{
	return (cycle->op == ARRAY_OP_RUG &&
	    (cycle->u.rug.op == ARRAY_RUG_W_A ||
	    cycle->u.rug.op == ARRAY_RUG_W_C) &&
	    cycle->u.rug.reg == RUG_REG_ERROR);
}

/* Keep in *best the least of it and the offered stop, all naming no chip. */
static void
offer_stop(array_stop_t *best, array_stop_reason_t reason,
    uint32_t action_rank, const array_action_t *action)
{
	array_stop_t offered = {
		.reason = reason,
		.chip = CM2_ARRAY_NO_CHIP,
		.action_rank = action_rank,
		.action_name = action->name,
		.part = action->part,
		.inference = CM2_INFERENCE_NONE,
	};

	if (array_stop_precedes(&offered, best))
		*best = offered;
}

/* A part's declaration ranks after the cycle's entries and the select entry. */
static uint32_t
part_rank(cm2_array_part_t part)
{
	return (ARRAY_TABLE_COUNT + 1 + (uint32_t)part);
}

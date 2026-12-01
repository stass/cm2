/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The array side: the processor chips and their memory, with the parts
 * that plug into them (the router, the cube wires, SPRINT, the FPUs, the
 * matrix boards, the direct path, the I/O system).
 *
 * The array changes state only through cycle bundles. cm2_array_issue()
 * decodes a bundle and queues it as the bundle of the next cycle; queued
 * bundles execute, one step each, in issue order, when something observes
 * the array. cm2_array_observe() is the one draining accessor: it executes
 * every bundle issued before a cycle and returns a view of the array as a
 * microword executing in that cycle sees it. Every other read takes a
 * view, or, as cm2_array_inferences() does, refuses unless nothing is
 * queued, so no observation depends on how far the issuer ran ahead.
 *
 * Each bundle either takes effect, or raises a modeled stop and changes
 * nothing; every gap in the sources is a modeled stop or a registered
 * inference (<cm2/inference.h>) recorded when a result depends on it.
 *
 * Every function that can fail returns a cm2_status_t and fills an
 * optional cm2_error_t.
 */

#ifndef CM2_ARRAY_H
#define CM2_ARRAY_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include <cm2/budget.h>
#include <cm2/bundle.h>
#include <cm2/cdefs.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

CM2_BEGIN_DECLS

typedef struct cm2_array cm2_array_t;		/* opaque */

/* The parts of the array side other than the chips and their memory. */
typedef enum cm2_array_part {
	CM2_ARRAY_PART_ROUTER,		/* the router (design-router.md) */
	CM2_ARRAY_PART_CUBE_WIRES,	/* the hypercube wires */
	CM2_ARRAY_PART_SPRINT,		/* SPRINT and its node's FPU */
	CM2_ARRAY_PART_MATRIX_BOARD,	/* the processor boards' registers */
	CM2_ARRAY_PART_DIRECT_PATH,	/* CM-RW */
	CM2_ARRAY_PART_IO,
	CM2_ARRAY_PART_COUNT
} cm2_array_part_t;

/* How a part is present. */
typedef enum cm2_array_part_state {
	CM2_ARRAY_PART_ABSENT,		/* the machine has none */
	CM2_ARRAY_PART_UNMODELED,	/* present; a bundle using it stops */
	CM2_ARRAY_PART_MODELED		/* present, with hooks */
} cm2_array_part_state_t;

/*
 * A modeled part's hooks. The type is internal to libcm2: parts are cm2
 * code, written against the array's step interface.
 */
typedef struct cm2_array_part_ops cm2_array_part_ops_t;

/* The parameters of an array; see cm2_array_create(). */
typedef struct cm2_array_params {
	uint32_t		 processors;	/* 32..65,536, multiple of 32 */
	uint32_t		 memory_bits;	/* 64..2^20, power of two */
	uint32_t		 sections;	/* 1..4, equal */
	uint32_t		 first_chip;	/* chip 0's physical address */
	const cm2_chip_kind_t	*chip_kinds;	/* one per chip */
	cm2_fastpath_set_t	 fastpaths;
	uint32_t		 shards;	/* 0: the default */
	bool			 strict;	/* exercised inferences stop */
	cm2_budget_t		*budget;	/* charged at creation */
	cm2_array_part_state_t	 part_state[CM2_ARRAY_PART_COUNT];
	const cm2_array_part_ops_t *part_ops[CM2_ARRAY_PART_COUNT];
	const void		*part_config[CM2_ARRAY_PART_COUNT];
	void			*part_self[CM2_ARRAY_PART_COUNT];
} cm2_array_params_t;

/* The limits cm2_array_create() checks. */
#define CM2_ARRAY_MIN_PROCESSORS	32
#define CM2_ARRAY_MAX_PROCESSORS	65536
#define CM2_ARRAY_MIN_MEMORY_BITS	64
#define CM2_ARRAY_MAX_MEMORY_BITS	(UINT32_C(1) << 20)
#define CM2_ARRAY_MAX_SECTION_PROCESSORS 16384
#define CM2_ARRAY_PHYSICAL_CHIPS	4096	/* chip-select bits 11:0 */
#define CM2_ARRAY_QUEUE_BUNDLES		4096
/*
 * The longest period a repeat or a quiet repeat takes, in bundles: the
 * one limit of the sequencer's loop summaries, the array's repeats and
 * the cost model's period advance.
 */
#define CM2_ARRAY_PERIOD_MAX		32

typedef enum cm2_array_run {
	CM2_ARRAY_RUNNING,
	CM2_ARRAY_STOPPED,	/* a modeled stop; see the stop record */
	CM2_ARRAY_FAILED	/* a host failure or internal error */
} cm2_array_run_t;

/*
 * What the array tells the issuer about a bundle. A bundle is idle when
 * every decoded cycle of it is: its opcode is NOP and none of the actions
 * it selects, the chips' or a part's, declares a stop, an error, a bus, a
 * part use or an item it loads. On a quiescent array an idle bundle
 * changes nothing but the cycle count, which is what lets a run of idle
 * bundles be skipped (cm2_array_repeat()). A bundle a stopped array
 * discards is not decoded and is not idle.
 */
typedef struct cm2_array_issued {
	cm2_array_run_t	run;			/* after the call */
	bool		may_stop;		/* can raise a modeled stop */
	bool		may_raise_error;	/* can assert an error line */
	bool		idle;			/* all its cycles are idle */
} cm2_array_issued_t;

/*
 * The sense outputs a microword samples, and the halt sample the
 * sequencer takes of a section whose core stops running: bit h set when
 * any of the section's last three clocked bundles asserted CM ERR of half
 * h, the lines its error latch would take in the section's next three
 * clocked cycles. A nonzero halt sample records halted-section-unclocked.
 */
typedef enum cm2_array_output {
	CM2_ARRAY_OUTPUT_GLOBAL,	/* bit h: the global line of half h */
	CM2_ARRAY_OUTPUT_READ_DATA,	/* the read-data register */
	CM2_ARRAY_OUTPUT_ERROR,		/* bit h: CM ERR of half h */
	CM2_ARRAY_OUTPUT_HALT		/* bit h: half h's CM ERR pending */
} cm2_array_output_t;

/*
 * The latencies of the sense outputs: a sample in cycle M sees the global
 * lines of bundle M-2, the word of the latest READ issued at or before
 * M-2, and the error lines of bundle M-3.
 */
#define CM2_ARRAY_GLOBAL_LATENCY	2
#define CM2_ARRAY_READ_LATENCY		2
#define CM2_ARRAY_ERROR_LATENCY		3
/* The cycle that observes after everything issued. */
#define CM2_ARRAY_NOW			UINT64_MAX

/* A stop record or an error that names no single chip. */
#define CM2_ARRAY_NO_CHIP		UINT32_MAX

/*
 * A view: the caller's handle on the array as a microword executing in one
 * cycle sees it. cm2_array_observe() fills it and the caller holds it by
 * value; it is valid until the next call that issues, observes or
 * restores, or executes a queued bundle (a call refused after draining
 * the queue included).
 */
typedef struct cm2_array_view {
	cm2_array_t	*array;
	uint64_t	 cycle;		/* the cycle it shows */
	uint64_t	 generation;	/* the observe that filled it */
} cm2_array_view_t;

/*
 * The kinds of state element. Each kind has a table of fields, named by
 * the enumerations below, with names, the indices the kind uses and
 * widths; cm2_array_field_info() describes them.
 *
 * The canonical state is visited, and so written and restored, kind by
 * kind in this order, which must let a fresh machine take a whole state
 * restored in it. Restore checks one element against another in one case:
 * a section's count of clocked bundles may not exceed the cycle count.
 * The counters therefore come first; the converse check, of a cycle count
 * below a section's count, never fires on a fresh machine, whose counts
 * are 0. A restore check added between elements must keep this order
 * sufficient.
 */
typedef enum cm2_array_item_kind {
	CM2_ARRAY_ITEM_COUNTER,		/* the cycle count; the path counters */
	CM2_ARRAY_ITEM_MEMORY,		/* chip, row: data, check */
	CM2_ARRAY_ITEM_PLANE,		/* chip: a latch or flag plane */
	CM2_ARRAY_ITEM_CHIP,		/* chip: a per-chip element */
	CM2_ARRAY_ITEM_SECTION,		/* section: latches, source fields */
	CM2_ARRAY_ITEM_WRITTEN,		/* section, and row for memory */
	CM2_ARRAY_ITEM_PIPELINE,	/* section, entry: outputs or RDATA */
	CM2_ARRAY_ITEM_KIND_COUNT
} cm2_array_item_kind_t;

typedef enum cm2_array_memory_field {
	CM2_ARRAY_MEMORY_DATA,		/* the 16 data bits of a chip */
	CM2_ARRAY_MEMORY_CHECK,		/* its 6 check bits, as stored */
	CM2_ARRAY_MEMORY_FIELD_COUNT
} cm2_array_memory_field_t;

/* Per-processor planes; bit p of a chip's value is its processor p. */
typedef enum cm2_array_plane {
	CM2_ARRAY_PLANE_A,
	CM2_ARRAY_PLANE_B,
	CM2_ARRAY_PLANE_C,
	CM2_ARRAY_PLANE_F,		/* the flag latch LOADA loads */
	CM2_ARRAY_PLANE_COND,		/* the condition latch */
	CM2_ARRAY_PLANE_R,
	CM2_ARRAY_PLANE_CUBE_IN,
	CM2_ARRAY_PLANE_FLAG0,		/* carry */
	CM2_ARRAY_PLANE_FLAG1,		/* context */
	CM2_ARRAY_PLANE_FLAG2,		/* test */
	CM2_ARRAY_PLANE_FLAG3,		/* overflow */
	CM2_ARRAY_PLANE_FLAG6,		/* the router's REQUEST */
	CM2_ARRAY_PLANE_COUNT
} cm2_array_plane_t;

/*
 * Per-chip elements: the chip's latches, its RUG register fields, its
 * pending error, its serial number (read-only, from its kind), the
 * source field of its I/O latch and its I/O line (0 released, 1 low, 2
 * high; 3 is no line state), which the chips' engine keeps; then the
 * chip's front-panel light, which the array's built-in lights keep: its
 * latch and the cycles it was lit before its section's last strobe,
 * observation-only fields.
 */
typedef enum cm2_array_chip_field {
	CM2_ARRAY_CHIP_CS_LATCH,
	CM2_ARRAY_CHIP_IO_LATCH,
	CM2_ARRAY_CHIP_GLOBAL_LATCH,
	CM2_ARRAY_CHIP_CUBE_SELECT,
	CM2_ARRAY_CHIP_FLIP0,
	CM2_ARRAY_CHIP_FLIP1,
	CM2_ARRAY_CHIP_SIGNAL_ALL_ERRORS,
	CM2_ARRAY_CHIP_ERROR_ENABLE,
	CM2_ARRAY_CHIP_GLOBAL_ENABLE,
	CM2_ARRAY_CHIP_LED_ENABLE,
	CM2_ARRAY_CHIP_SYNDROME,
	CM2_ARRAY_CHIP_ERROR_CODE,	/* bit n: error code n */
	CM2_ARRAY_CHIP_PARITY_P,
	CM2_ARRAY_CHIP_PIN_TEST_P,
	CM2_ARRAY_CHIP_WDR,
	CM2_ARRAY_CHIP_WDS,
	CM2_ARRAY_CHIP_CUBE_SEL_XOR,
	CM2_ARRAY_CHIP_PENDING_CODES,
	CM2_ARRAY_CHIP_PENDING_SYNDROME,
	CM2_ARRAY_CHIP_PENDING_SUPPRESS,
	CM2_ARRAY_CHIP_SERIAL_NUMBER,
	CM2_ARRAY_CHIP_IO_FROM_PIN,
	CM2_ARRAY_CHIP_IO_LINE,
	CM2_ARRAY_CHIP_ENGINE_FIELD_COUNT,	/* the engine's, before here */
	CM2_ARRAY_CHIP_LIGHT_LATCH = CM2_ARRAY_CHIP_ENGINE_FIELD_COUNT,
	CM2_ARRAY_CHIP_LIGHT_LIT_BEFORE,
	CM2_ARRAY_CHIP_FIELD_COUNT
} cm2_array_chip_field_t;

/*
 * Section-wide latches, one value per section, and their source fields;
 * then the cycle of the section's last front-panel strobe, an
 * observation-only field of the built-in lights.
 */
typedef enum cm2_array_section_field {
	CM2_ARRAY_SECTION_ALU_SUM,
	CM2_ARRAY_SECTION_ALU_CARRY,
	CM2_ARRAY_SECTION_EDGE,
	CM2_ARRAY_SECTION_ALU_SUM_SOURCE,	/* cm2_array_alu_sum_source_t */
	CM2_ARRAY_SECTION_COND_SOURCE,		/* cm2_array_cond_source_t */
	CM2_ARRAY_SECTION_ROUTER_PENDING,	/* CM2_ARRAY_ROUTER_PENDING_* */
	CM2_ARRAY_SECTION_LIGHT_LATCHED_AT,
	CM2_ARRAY_SECTION_FIELD_COUNT
} cm2_array_section_field_t;

/* What last loaded ALU-SUM in a section. */
typedef enum cm2_array_alu_sum_source {
	CM2_ARRAY_ALU_SUM_OTHER,
	CM2_ARRAY_ALU_SUM_RUG_READ
} cm2_array_alu_sum_source_t;

/*
 * What last loaded COND in a section: a LOADI's with its selection's
 * outcome, and whether the LOADI's own word loaded the chip select (the
 * section's provenance marked it), a RUG read, or another cycle.
 */
typedef enum cm2_array_cond_source {
	CM2_ARRAY_COND_OTHER,
	CM2_ARRAY_COND_RUG_READ,
	CM2_ARRAY_COND_LOADI_SELECTED,	/* selection named a chip or board */
	CM2_ARRAY_COND_LOADI_UNMATCHED,	/* it named nothing in the section */
	CM2_ARRAY_COND_LOADI_SELECTED_SAME_WORD,
	CM2_ARRAY_COND_LOADI_UNMATCHED_SAME_WORD
} cm2_array_cond_source_t;

/*
 * A section's router-pending field: the LOADA and STORE effects on the
 * router since its last action, which the router's view applies
 * (design-router.md 5.2, 6.5). The CUBE bits are the last STORE's and
 * are set only with the STORE bit.
 */
#define CM2_ARRAY_ROUTER_PENDING_LOADA		0x01
#define CM2_ARRAY_ROUTER_PENDING_STORE		0x02
#define CM2_ARRAY_ROUTER_PENDING_CUBE_SHIFT	2
#define CM2_ARRAY_ROUTER_PENDING_CUBE_MASK	0x3c

/*
 * The items a section's written bits cover: whether every element of the
 * item in the section has been loaded since power-up. Memory has one bit
 * per row. The same enumeration numbers the items an action reads and
 * loads.
 */
typedef enum cm2_array_written {
	CM2_ARRAY_WRITTEN_MEMORY,
	CM2_ARRAY_WRITTEN_A,
	CM2_ARRAY_WRITTEN_B,
	CM2_ARRAY_WRITTEN_C,
	CM2_ARRAY_WRITTEN_F,
	CM2_ARRAY_WRITTEN_COND,
	CM2_ARRAY_WRITTEN_R,
	CM2_ARRAY_WRITTEN_CUBE_IN,
	CM2_ARRAY_WRITTEN_FLAG0,
	CM2_ARRAY_WRITTEN_FLAG1,
	CM2_ARRAY_WRITTEN_FLAG2,
	CM2_ARRAY_WRITTEN_FLAG3,
	CM2_ARRAY_WRITTEN_FLAG6,
	CM2_ARRAY_WRITTEN_ALU_SUM,
	CM2_ARRAY_WRITTEN_ALU_CARRY,
	CM2_ARRAY_WRITTEN_EDGE,
	CM2_ARRAY_WRITTEN_CS_LATCH,
	CM2_ARRAY_WRITTEN_IO_LATCH,
	CM2_ARRAY_WRITTEN_GLOBAL_LATCH,
	CM2_ARRAY_WRITTEN_CUBE_SELECT,
	CM2_ARRAY_WRITTEN_FLIP0,
	CM2_ARRAY_WRITTEN_FLIP1,
	CM2_ARRAY_WRITTEN_SIGNAL_ALL_ERRORS,
	CM2_ARRAY_WRITTEN_ERROR_ENABLE,
	CM2_ARRAY_WRITTEN_GLOBAL_ENABLE,
	CM2_ARRAY_WRITTEN_LED_ENABLE,
	CM2_ARRAY_WRITTEN_SYNDROME,
	CM2_ARRAY_WRITTEN_ERROR_CODE,
	CM2_ARRAY_WRITTEN_PARITY_P,
	CM2_ARRAY_WRITTEN_PIN_TEST_P,
	CM2_ARRAY_WRITTEN_WDR,
	CM2_ARRAY_WRITTEN_WDS,
	CM2_ARRAY_WRITTEN_CUBE_SEL_XOR,
	CM2_ARRAY_WRITTEN_COUNT
} cm2_array_written_t;

/*
 * A section's sense pipeline: entries 0-2 hold the outputs of the last
 * three bundles that clocked it (its k-th such bundle, from 0, in entry k
 * mod 3), entry 3 its read-data register, entry 4 the count of the
 * bundles that clocked it. A section outside a bundle's mask does not
 * step, so its pipeline and count advance with its own bundles only. Each
 * is restored and read as one value, the first two packed. A section is
 * clocked at most once per bundle, so its count never exceeds the cycle
 * count: restore refuses a count above the cycle count and a cycle count
 * below any section's count, so the count shares the cycle count's range,
 * below 2^63, on every path.
 */
typedef enum cm2_array_pipeline_field {
	CM2_ARRAY_PIPELINE_OUTPUTS,	/* entries 0-2 */
	CM2_ARRAY_PIPELINE_RDATA,	/* entry 3 */
	CM2_ARRAY_PIPELINE_CLOCKED,	/* entry 4 */
	CM2_ARRAY_PIPELINE_FIELD_COUNT
} cm2_array_pipeline_field_t;

#define CM2_ARRAY_PIPELINE_RDATA_ENTRY		3
#define CM2_ARRAY_PIPELINE_CLOCKED_ENTRY	4

/* Whether a bundle read in a section, and whether anything drove the bus. */
typedef enum cm2_array_read {
	CM2_ARRAY_READ_NONE,		/* not a READ */
	CM2_ARRAY_READ_DRIVEN,		/* a chip or board drove the bus */
	CM2_ARRAY_READ_UNDRIVEN		/* nothing did: the bus reads 0xFFFF */
} cm2_array_read_t;

/*
 * The packing of a pipeline entry: global lines in bits 1:0, error lines
 * in 3:2, the global cycle flag in bit 4, the read kind in 6:5, the read
 * word in 22:7 and the late global lines, a part's global output, in
 * 24:23. The read-data register packs its word in bits 15:0 and its
 * undriven flag in bit 16.
 */
#define CM2_ARRAY_OUTPUTS_PACK(global, error, global_cycle, read, data,	\
	    late_global)						\
	((uint64_t)(global) | ((uint64_t)(error) << 2) |		\
	    ((uint64_t)(global_cycle) << 4) | ((uint64_t)(read) << 5) |	\
	    ((uint64_t)(data) << 7) | ((uint64_t)(late_global) << 23))
#define CM2_ARRAY_OUTPUTS_GLOBAL(value)		((value) & 0x3)
#define CM2_ARRAY_OUTPUTS_ERROR(value)		(((value) >> 2) & 0x3)
#define CM2_ARRAY_OUTPUTS_GLOBAL_CYCLE(value)	(((value) >> 4) & 0x1)
#define CM2_ARRAY_OUTPUTS_READ(value)		(((value) >> 5) & 0x3)
#define CM2_ARRAY_OUTPUTS_DATA(value)		(((value) >> 7) & 0xffff)
#define CM2_ARRAY_OUTPUTS_LATE_GLOBAL(value)	(((value) >> 23) & 0x3)
#define CM2_ARRAY_RDATA_PACK(data, undriven)				\
	((uint64_t)(data) | ((uint64_t)(undriven) << 16))

/* The cycle count, which is canonical state, and the path counters. */
typedef enum cm2_array_counter {
	CM2_ARRAY_COUNTER_CYCLE,
	CM2_ARRAY_COUNTER_SERIAL_BUNDLES,
	CM2_ARRAY_COUNTER_PARALLEL_BUNDLES,
	CM2_ARRAY_COUNTER_FUSED_BUNDLES,
	CM2_ARRAY_COUNTER_RUNS,
	CM2_ARRAY_COUNTER_PAGES_COMMITTED,
	CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES,
	CM2_ARRAY_COUNTER_DRAINS,	/* drains that executed a bundle */
	/* Cycles the idle and the quiet repeat advanced past unstepped. */
	CM2_ARRAY_COUNTER_SKIPPED_CYCLES,
	CM2_ARRAY_COUNTER_COUNT
} cm2_array_counter_t;

/* The largest cycle count; cm2_array_repeat() and restore keep below it. */
#define CM2_ARRAY_CYCLE_LIMIT		(UINT64_C(1) << 63)

/* One element: its kind, its field and the indices its kind uses. */
typedef struct cm2_array_item {
	cm2_array_item_kind_t	kind;
	uint32_t		field;	/* index into the kind's table */
	uint32_t		chip;
	uint32_t		row;
	uint32_t		section;
	uint32_t		entry;	/* recent[entry], or 3 for RDATA */
} cm2_array_item_t;

/* The indices an item kind uses, as bits of cm2_array_field_info_t.uses. */
#define CM2_ARRAY_USES_CHIP		0x01
#define CM2_ARRAY_USES_ROW		0x02
#define CM2_ARRAY_USES_SECTION		0x04
#define CM2_ARRAY_USES_ENTRY		0x08

/* A field of an item kind, as the shared item table describes it. */
typedef struct cm2_array_field_info {
	const char	*name;		/* as programs and traces write it */
	uint8_t		 width;		/* bits; restore refuses wider values */
	uint8_t		 uses;		/* CM2_ARRAY_USES_* */
	bool		 read_only;
	bool		 canonical;	/* part of the canonical state */
	/*
	 * State that no sense output, register, cost or stop reads, so that
	 * no result depends on it: the front-panel lights'. cm2_array_read()
	 * and the step's item reads refuse it; cm2_array_read_observation()
	 * serves it.
	 */
	bool		 observation_only;
} cm2_array_field_info_t;

/*
 * The name of an item kind, as test programs write it ("machine" for
 * CM2_ARRAY_ITEM_SECTION).
 */
const char	*cm2_array_item_kind_name(cm2_array_item_kind_t kind);

/* The number of fields of a kind, and one field's description. */
uint32_t	cm2_array_field_count(cm2_array_item_kind_t kind);
const cm2_array_field_info_t *cm2_array_field_info(
		    cm2_array_item_kind_t kind, uint32_t field);

/*
 * A modeled stop, as the array records it. Every string is static.
 * reason_value identifies the reason as its name does. Values start at 1;
 * a reason keeps its value in every build and no value is reused, so a
 * machine can place the value in its own stop code and recordings made
 * by different builds stay comparable. Of two stops that name the same
 * chip, the array keeps the one with the smaller value.
 */
typedef struct cm2_array_stop_info {
	uint64_t	 cycle;		/* the stopping bundle or sample */
	uint32_t	 reason_value;	/* the reason's value; never 0 */
	const char	*reason;	/* the stop reason's name */
	const char	*description;	/* its one-line description */
	uint32_t	 chip;		/* raising chip, or CM2_ARRAY_NO_CHIP */
	const char	*action;	/* the action that raised it, or NULL */
	const char	*detail;	/* bus-read-conflict's other action */
	const char	*part;		/* part-unmodeled's part, or NULL */
	cm2_inference_t	 inference;	/* for strict-inference; else NONE */
} cm2_array_stop_info_t;

/*
 * The number of fields of cm2_array_stop_info_t: keep this count in step
 * with the fields above. The test runner, which compares and hashes every
 * field, asserts at build time that it reads this many.
 */
#define CM2_ARRAY_STOP_INFO_FIELDS	9

/* The name of a part, such as "router". */
const char	*cm2_array_part_name(cm2_array_part_t part);

/*
 * Create an array in the power-up state at cycle 0. Validates every
 * parameter: the ranges above; equal sections of whole nodes, at most
 * 16,384 processors each and of whole 1,024-processor blocks when there
 * are two or more; first_chip a multiple of 32 with first_chip plus the
 * chip count at most 4,096; one kind per chip; part states against hooks
 * (a modeled part needs its hooks, the others have none). Charges the
 * budget for all host memory the array will use, in full. Fails with
 * CM2_ERR_INVALID, CM2_ERR_UNSUPPORTED, CM2_ERR_BUDGET or CM2_ERR_NOMEM,
 * leaving nothing allocated and the budget unchanged. The array keeps
 * pointers to the budget, the chip kinds and the parts' state, which must
 * outlive it. It holds the machine's inference record itself, empty at
 * creation, and lets it be read only through cm2_array_inferences().
 *
 * Destroying an array with a trace sink attached detaches the sink first,
 * as cm2_array_trace_detach() does, ignoring its status, so the trace
 * holds every bundle that executes before the destroy, through the first
 * stop or failure; bundles queued behind a stop are discarded unexecuted,
 * as in lockstep.
 */
cm2_status_t	cm2_array_create(const cm2_array_params_t *params,
		    cm2_array_t **arrayp, cm2_error_t *error);
void		cm2_array_destroy(cm2_array_t *array);

/* The parameters the array was created with. */
const cm2_array_params_t *cm2_array_parameters(const cm2_array_t *array);

/*
 * The chips in each section, the processors / 16 / sections the array
 * computed at creation, by which it places chip c in section c divided
 * by this count (chips numbered from first_chip).
 */
uint32_t	cm2_array_section_chips(const cm2_array_t *array);

/* Whether the array runs, has stopped or has failed. */
cm2_array_run_t	cm2_array_run_state(const cm2_array_t *array);

/*
 * The cycle the next issued bundle takes. While the array runs it is the
 * cycle count restored plus the bundles issued since, repeats included:
 * it depends only on what was issued, never on how far the queue has
 * executed, so reading it executes nothing. A stop discards the stopping
 * bundle and every bundle queued after it, and the next cycle returns to
 * the stopping bundle's.
 */
uint64_t	cm2_array_next_cycle(const cm2_array_t *array);

/*
 * Whether bundles issued are still queued, not yet executed: whether the
 * next drain executes anything. Reading it executes nothing, so an
 * engine pair can tell, before it observes, that the run-ahead path
 * left work queued where the pair looks.
 */
bool		cm2_array_has_queued(const cm2_array_t *array);

/*
 * Whether one section record is idle: every cycle it decodes to has
 * opcode NOP and no action it selects, the chips' or a part's, declares
 * a stop, an error, a bus, a part use or an item it loads. The one idle
 * test: an issued bundle is idle exactly when every record it clocks is.
 * It reads only the array's parameters, never dynamic state or chip
 * select, so it may be asked of a stopped or failed array. A record that
 * is not canonical is a bug in the caller and stops through cm2_fatal().
 */
bool		cm2_array_record_idle(const cm2_array_t *array,
		    const cm2_section_record_t *record);

/*
 * Decode a bundle and queue it as the bundle of the next cycle; a full
 * queue is drained first. On a stopped array the bundle is discarded and
 * issued->run says so. Fails with CM2_ERR_INVALID for a bundle whose
 * clocked mask does not name one to all of the machine's sections (a
 * zeroed bundle names none), whose groups are not canonical
 * (cm2_bundle_groups_canonical()), whose clocked records are not
 * canonical, for one that would take the cycle count to
 * CM2_ARRAY_CYCLE_LIMIT, or on a failed array, and with CM2_ERR_NOMEM
 * or CM2_ERR_INTERNAL from a drain, after which the array has failed.
 */
cm2_status_t	cm2_array_issue(cm2_array_t *array,
		    const cm2_bundle_t *bundle, cm2_array_issued_t *issued,
		    cm2_error_t *error);

/*
 * Issue count copies of a period: the period bundles bundles[0] to
 * bundles[period - 1], in order, count times. period is 1 to
 * CM2_ARRAY_PERIOD_MAX; a period of 1 repeats one bundle. issued holds
 * the marks of every bundle issued, idle only when every bundle of the
 * period is idle and the array discarded none (as cm2_array_issue()
 * reports a discarded bundle), and the run state after the call.
 *
 * Copies of an idle period have executed when the call returns, whatever
 * the fast paths, and issued->run is the state after them, a stop among
 * them included. The array is drained before each bundle of the first
 * copies. With the fast path array-idle-skip on, once the drained array
 * is quiescent at the start of a copy (within three bundles of an array
 * whose parts are idle) that copy executes through the ordinary step and
 * the cycle count advances past the remaining copies in constant time;
 * otherwise, and while an audit window is open, which must see every
 * bundle it covers, the copies execute one by one.
 *
 * Copies of a period with an active bundle are issued as
 * cm2_array_issue() issues them: queued, with issued->run reporting the
 * stops already executed, and every cycle of the repeat observable.
 *
 * Fails with CM2_ERR_INVALID, issuing nothing, for a period out of range,
 * a bundle cm2_array_issue() refuses as invalid, or a count that would take
 * the cycle count past CM2_ARRAY_CYCLE_LIMIT - 1; with CM2_ERR_INTERNAL,
 * issuing nothing, for a period whose bundles do not all clock the same
 * sections, which no producer issues; and as cm2_array_issue() fails.
 */
cm2_status_t	cm2_array_repeat(cm2_array_t *array,
		    const cm2_bundle_t *bundles, uint32_t period,
		    uint64_t count, cm2_array_issued_t *issued,
		    cm2_error_t *error);

/*
 * A section's sense pipeline in time order: the packed outputs of its
 * last three clocked bundles, oldest first, and its packed read-data
 * register. A sample reads the pipeline only relative to its count of
 * clocked bundles, so the form is everything the pipeline gives every
 * later sample. All members are uint64_t, so the struct has no padding
 * and two forms compare member by member.
 */
typedef struct cm2_array_pipeline_form {
	uint64_t	 outputs[3];	/* entry (clocked + i) mod 3 */
	uint64_t	 rdata;		/* entry 3: RDATA, undriven flag */
} cm2_array_pipeline_form_t;

/*
 * The form of a section's five PIPELINE values, values[e] the value of
 * its item of entry e as the item table reads it (entries 0 to 2 the
 * packed outputs, CM2_ARRAY_PIPELINE_RDATA_ENTRY the read-data register,
 * CM2_ARRAY_PIPELINE_CLOCKED_ENTRY the count): outputs[i] is
 * values[(clocked + i) mod 3] and rdata is values[3]. The one definition
 * of a pipeline's order in time, which the audit and the engine pairs'
 * check of audited windows both use. Pure; it accepts any values.
 */
void		cm2_array_pipeline_form(
		    const uint64_t values[CM2_ARRAY_PIPELINE_CLOCKED_ENTRY + 1],
		    cm2_array_pipeline_form_t *form);

/*
 * The audit, the row match and the quiet repeat: the array's half of the
 * sequencer's active skipping.
 *
 * An audit watches one window of bundles, from cm2_array_audit_begin() to
 * cm2_array_audit_end(), and says whether it was quiet: every cycle of
 * every bundle passed the owner test (the chips and the memory port are
 * the only owners that act, so no part acts and no strobe latches the
 * lights); no commit changed an element of the canonical state but the
 * counters and the sense pipelines; each section's pipeline ended with
 * the form it began with; no bundle stopped; and no trace sink was
 * attached. Each kind of element is compared where it is installed, as
 * the window's bundles commit, so a window that changes an element and
 * changes it back is not quiet.
 *
 * A quiet window is kept, at most CM2_ARRAY_PERIOD_MAX bundles, and
 * named by a token. The token stays valid while the array is in the state
 * the window left: running, no trace sink attached, no bundle issued, no
 * element restored and no other audit begun since. Copies of the
 * window's bundles that differ only in their MADDR lines repeat it when
 * the row match accepts each copy's rows, and cm2_array_quiet_repeat()
 * then applies them by advancing the counters, with the result issuing
 * them would give.
 */

/*
 * The name of a kept quiet window: which audit it was, so that no later
 * window, even one of no bundles ending at the same cycle, takes its
 * name, and the state it left.
 */
typedef struct cm2_array_quiet_token {
	uint64_t	 window;	/* the audit's serial, from 1 */
	uint64_t	 end_cycle;	/* the next cycle to issue at its end */
	uint64_t	 restores;	/* the array's restore count then */
} cm2_array_quiet_token_t;

/* What an audit found. */
typedef struct cm2_array_audit {
	bool			 quiet;	/* every condition held */
	uint64_t		 first_cycle; /* the window's first bundle */
	uint32_t		 bundles; /* bundles executed in the window */
	const char		*refusal; /* static: the condition that
					     failed, or NULL when quiet */
	cm2_array_quiet_token_t	 token;	/* with quiet: the kept window */
} cm2_array_audit_t;

/*
 * Drain the queue, discard any kept window, close any open window, and
 * open one at the next cycle to issue, taking each section's pipeline
 * form. Fails as a drain fails, with CM2_ERR_NOMEM or CM2_ERR_INTERNAL,
 * after which the array has failed, and with CM2_ERR_INVALID on a
 * stopped or failed array, opening nothing.
 */
cm2_status_t	cm2_array_audit_begin(cm2_array_t *array,
		    cm2_error_t *error);

/*
 * The static name of the first condition the open window has failed
 * among the bundles it has executed: "owner", "changed: <kind>" (memory,
 * plane, chip, section or written), "stopped", "trace-sink" or
 * "too-long", a window having closed itself at its
 * CM2_ARRAY_PERIOD_MAX + 1st bundle; "no-window" when no window is open,
 * as after a restore closed it; NULL while the window has failed none.
 * The pipelines are compared only at the end, so "pipeline" never
 * appears here. Pure: it executes nothing.
 */
const char	*cm2_array_audit_refusal(const cm2_array_t *array);

/*
 * Drain the queue, close the open window and fill *audit: quiet when
 * every condition held, the window's first cycle and its bundles, the
 * refusal, one of cm2_array_audit_refusal()'s or "pipeline", and for a
 * quiet window the token that names it. A quiet window is kept until the
 * next cm2_array_audit_begin() or the quiet repeat that consumes it.
 * Fails only as a drain fails, with CM2_ERR_NOMEM or CM2_ERR_INTERNAL,
 * after which the array has failed and no window is kept.
 */
cm2_status_t	cm2_array_audit_end(cm2_array_t *array,
		    cm2_array_audit_t *audit, cm2_error_t *error);

/*
 * Whether the window token names is still kept and repeatable: the array
 * runs, no trace sink is attached, the next cycle to issue is
 * token->end_cycle and no restore has written an element since. Pure.
 */
bool		cm2_array_quiet_valid(const cm2_array_t *array,
		    const cm2_array_quiet_token_t *token);

/*
 * The row match: whether a copy of the kept window's bundle slot whose
 * record in section differs from the window's only in its MADDR lines,
 * lines, executes as the window's bundle did. A cycle that addresses
 * memory matches when the lines are reduced by memory_row_index()
 * exactly when the window's were and the two rows hold the same in every
 * processor of the section: data, check bits, may-deviate bit and written
 * bit. A cycle that addresses no memory matches any lines. False when the
 * token is not valid, slot is not below the window's bundles or the
 * window's bundle does not clock section. Lines wider than the twenty
 * MADDR lines are a bug in the caller and stop through cm2_fatal(). Pure.
 */
bool		cm2_array_quiet_row_matches(const cm2_array_t *array,
		    const cm2_array_quiet_token_t *token, uint32_t slot,
		    uint32_t section, uint32_t lines);

/*
 * Apply count copies of the kept window token names, copy i with
 * lines[i][j][s] the MADDR lines of bundle j's record in section s, and
 * consume the window. It requires a valid token, a count of at least 1
 * and a cycle count that stays at or below 2^63 - 1; a call that breaks
 * one is a bug in the caller and fails with CM2_ERR_INTERNAL, issuing
 * nothing. With the fast path array-quiet-repeat on, it advances the
 * cycle count by count times the window's bundles and each section's
 * count of clocked bundles by count times the window's bundles that
 * clock it, and writes each pipeline's form back under its advanced
 * count, in constant time per section. With it off, it issues the copies
 * one by one, each copy under an audit of its own, and fails with
 * CM2_ERR_INTERNAL at the first copy whose audit is not quiet, naming the
 * copy, the bundle and the first element that changed, after which the
 * array has failed. issued->run is the run state after the call and its
 * marks are false.
 */
cm2_status_t	cm2_array_quiet_repeat(cm2_array_t *array,
		    const cm2_array_quiet_token_t *token, uint64_t count,
		    const uint32_t (*lines)[CM2_ARRAY_PERIOD_MAX]
			[CM2_ARRAY_MAX_SECTIONS],
		    cm2_array_issued_t *issued, cm2_error_t *error);

/*
 * The array's state digest, for engine pairs and tests: a 64-bit FNV-1a
 * hash of every element of the canonical state not at its power-up value,
 * memory's left out unless with_memory, and, on a stopped array, of every
 * field of the stop record. It tells two states apart and is no
 * identity; nothing persistent holds one. Memory is most of the walk, a
 * read of every row of every chip, so a pair that digests after every
 * access leaves it out and digests it at the end. The call first
 * executes every queued bundle, as cm2_array_observe() at CM2_ARRAY_NOW
 * does, and fails as that call fails.
 */
cm2_status_t	cm2_array_state_digest(cm2_array_t *array, bool with_memory,
		    uint64_t *digest, cm2_error_t *error);

/*
 * Execute every queued bundle issued before cycle (CM2_ARRAY_NOW: all of
 * them) and fill *view. cycle must lie between the next bundle to execute
 * and the next bundle to issue.
 */
cm2_status_t	cm2_array_observe(cm2_array_t *array, uint64_t cycle,
		    cm2_array_view_t *view, cm2_error_t *error);

/*
 * A microword's sample of one sense output of one section in the view's
 * cycle. Records the inferences the value rests on; in strict mode an
 * exercised inference stops the array instead. A stop at a sample leaves
 * the view current: a later sample through it still returns its value
 * and CM2_OK, and in strict mode records nothing, so the first stop and
 * the run state stand and a caller can take every sample of one observe.
 */
cm2_status_t	cm2_array_sample(cm2_array_t *array,
		    const cm2_array_view_t *view, cm2_array_output_t output,
		    uint32_t section, uint16_t *value, cm2_error_t *error);

/*
 * Inspect one element through a current view; records nothing. An
 * observation-only field fails with CM2_ERR_INVALID, naming it, so that
 * no holder of a view reads a front-panel light.
 */
cm2_status_t	cm2_array_read(const cm2_array_view_t *view,
		    const cm2_array_item_t *item, uint64_t *value,
		    cm2_error_t *error);

/*
 * As cm2_array_read(), and it serves observation-only fields too. A
 * restricted function: tests/imports.txt names the objects of libcm2
 * that may reference it, such as the test-program runner, whose expect
 * lines name the lights' items.
 */
cm2_status_t	cm2_array_read_observation(const cm2_array_view_t *view,
		    const cm2_array_item_t *item, uint64_t *value,
		    cm2_error_t *error);

/* One front-panel light at a view's cycle. */
typedef struct cm2_light_reading {
	uint64_t	lit_cycles;	/* cycles u < cycle with latch lit */
	bool		lit;		/* the latch at the cycle */
} cm2_light_reading_t;

/*
 * Read lights first to first + count - 1, by chip index in the array, at
 * the view's cycle: each light's lit cycles and its latch. Records
 * nothing. Fails with CM2_ERR_INVALID, filling nothing, for a stale view
 * or a range beyond the array's chips. The caller owns out[], of count
 * entries. A restricted function, as cm2_array_read_observation().
 */
cm2_status_t	cm2_array_read_lights(const cm2_array_view_t *view,
		    uint32_t first, uint32_t count, cm2_light_reading_t *out,
		    cm2_error_t *error);

/*
 * The stop record, through a current view. Fails with CM2_ERR_INVALID
 * when the array has not stopped.
 */
cm2_status_t	cm2_array_read_stop(const cm2_array_view_t *view,
		    cm2_array_stop_info_t *stop, cm2_error_t *error);

/*
 * Drain the queue and write one element through the function that writes
 * it in execution. Refuses, changing nothing, a value wider than the
 * element, a value the element's writer refuses (pin-test-p = 1, a
 * pipeline entry out of canonical form, a cycle count at or above
 * CM2_ARRAY_CYCLE_LIMIT), a section's count of clocked bundles above the
 * cycle count or a cycle count below any section's, a read-only element,
 * any index out of range, and every restore while the array is stopped.
 * On a machine that models a part with a settle hook (SPRINT), it also
 * refuses a section's count of clocked bundles below the count the
 * section holds: the part keeps time by it and settles only forward
 * (docs/design-array.md 7.1). Refusals fail with CM2_ERR_INVALID. Sets
 * no written bit. A restore that writes an element advances the array's
 * restore count and closes an open audit window, so no quiet window's
 * token survives it.
 */
cm2_status_t	cm2_array_restore(cm2_array_t *array,
		    const cm2_array_item_t *item, uint64_t value,
		    cm2_error_t *error);

/*
 * Drain the queue and restore one entry of the machine's inference record:
 * the inference as first exercised at cycle, through
 * cm2_inference_exercise(), which keeps the earlier of two cycles. It
 * records no use and makes no strict-mode stop. Restores of the record go
 * through the array so that a trace sink sees them. Refuses, changing
 * nothing, an inference out of range and a cycle at or above
 * CM2_ARRAY_CYCLE_LIMIT. Unlike cm2_array_restore(), it accepts a stopped
 * array, where nothing is queued, and changes neither the stop record nor
 * the run state: the record is not part of the state a stop freezes, and
 * a trace replays an entry written after its stop this way.
 */
cm2_status_t	cm2_array_restore_inference(cm2_array_t *array,
		    cm2_inference_t inference, uint64_t cycle,
		    cm2_error_t *error);

/*
 * Record one exercised inference for work outside the array's steps, such
 * as the front end's readings, as a lockstep run would:
 * - it drains the queue first, then writes the entry at the next cycle to
 *   issue through cm2_inference_exercise(), which keeps the earlier
 *   cycle, and passes it to an attached trace sink, so the entry follows
 *   every bundle issued before it;
 * - it never stops and issues nothing: the caller checks the strict
 *   switch itself before the action that rests on the entry;
 * - its callers queue no bundle that can stop ahead of it, so a stop the
 *   drain meets fails the array with CM2_ERR_INTERNAL;
 * - on a stopped array, where nothing is queued, it writes the entry and
 *   changes neither the stop record nor the run state;
 * - it makes every view stale.
 * Fails, in this order: on a failed array with CM2_ERR_INVALID; for an
 * inference out of range with CM2_ERR_INVALID, changing nothing; as its
 * drain fails (CM2_ERR_NOMEM, CM2_ERR_INTERNAL), the array failed.
 */
cm2_status_t	cm2_array_record_inference(cm2_array_t *array,
		    cm2_inference_t inference, cm2_error_t *error);

/*
 * Copy the machine's inference record, which the array owns, into
 * *record: the one way to read it. It requires an array that is running
 * or stopped with no bundle queued (cm2_array_has_queued() false), as
 * after cm2_array_observe() at CM2_ARRAY_NOW, a recording, a detach or a
 * stop, which discards what was queued. A call with a bundle queued, or
 * on a failed array, is a bug in the caller and stops the process through
 * cm2_fatal(). It executes nothing, takes constant time and leaves views
 * valid.
 */
void		cm2_array_inferences(const cm2_array_t *array,
		    cm2_inference_record_t *record);

/*
 * A trace sink. accept, when the sink has it, says whether the sink can
 * trace the array. Attaching calls it after draining the queue and
 * checking that the array is running, and before begin; it may read the
 * array but must not act on it (issue, restore, sample, record or
 * attach). It returns CM2_OK, or a refusal status with the reason set
 * through cm2_error_set() on error, and attaching then fails with that
 * status and attaches nothing. On attaching the sink receives the header
 * (begin), then one restore for each element of the canonical state that
 * differs from its power-up value, then one inference for each entry of
 * the machine's inference record. Then, each at its place in the run:
 * - bundle: each executed bundle, with its cycle and section records;
 * - repeat: the copies of an idle period cm2_array_repeat() applied
 *   without stepping them: count copies of the period's bundles from
 *   cycle, the first cycle the bundle hook did not receive;
 * - sense: after each bundle or run of skipped copies, when want_sense,
 *   the sense outputs a microword would sample in the next cycle, read
 *   without recording anything;
 * - sample: each sample cm2_array_sample() takes, with its value;
 * - restore: each restore made while attached;
 * - inference: each entry cm2_array_restore_inference() and
 *   cm2_array_record_inference() write while attached, a stopped array's
 *   included, after every bundle issued before it;
 * - stop: the stop, with the records of the bundle that stopped, or NULL
 *   for a stop strict mode makes at a sample.
 * Hooks other than begin may be NULL.
 */
typedef struct cm2_array_trace_sink {
	void	*self;
	bool	 want_sense;
	cm2_status_t (*accept)(void *self, const cm2_array_t *array,
		    cm2_error_t *error);
	void	(*begin)(void *self, const cm2_array_t *array);
	void	(*restore)(void *self, const cm2_array_item_t *item,
		    uint64_t value);
	void	(*inference)(void *self, cm2_inference_t inference,
		    uint64_t cycle);
	void	(*bundle)(void *self, uint64_t cycle, uint32_t sections,
		    const cm2_bundle_t *bundle);
	void	(*repeat)(void *self, uint64_t cycle, uint64_t count,
		    uint32_t period, uint32_t sections,
		    const cm2_bundle_t *bundles);
	void	(*sense)(void *self, uint64_t cycle, uint32_t section,
		    uint16_t global, uint16_t read_data, uint16_t error);
	void	(*sample)(void *self, uint64_t cycle, uint32_t section,
		    cm2_array_output_t output, uint16_t value);
	void	(*stop)(void *self, const cm2_array_stop_info_t *stop,
		    uint32_t sections, const cm2_bundle_t *bundle);
} cm2_array_trace_sink_t;

/*
 * A sink changes only where the queue is empty, so that every bundle
 * reaches the sink that was attached when it was issued, as in lockstep,
 * and a trace is the same however far the issuer ran ahead.
 *
 * Attach a sink; the array copies the structure. It takes one sink at a
 * time: an array with a sink attached is refused with CM2_ERR_INVALID
 * before anything executes. Then the queue drains, so the bundles issued
 * before the attachment execute untraced. Fails with CM2_ERR_INVALID on a
 * stopped array, whose trace could not show the stop, and on a sink
 * without its begin hook, and with the accept hook's status when it
 * refuses the array. Every entry of the machine's inference record is
 * written through the array, which owns it, so the sink sees each one:
 * through the bundles and samples that write it or through its inference
 * hook.
 *
 * Detach ends the attachment where the queue is empty:
 * - it executes the queued bundles with the sink still attached, through
 *   the first stop or failure, after which the rest are discarded as in
 *   lockstep, then removes the sink, whatever the drain returned;
 * - it returns CM2_OK, also when the drain meets a modeled stop, which
 *   the sink receives as its last record;
 * - it returns the drain's failure, CM2_ERR_NOMEM or CM2_ERR_INTERNAL,
 *   after which the array has failed and the trace ends where it failed;
 * - on an array that had already failed it removes the sink with nothing
 *   drained and returns CM2_ERR_INVALID, as every call on a failed array
 *   does;
 * - it drains in the same way with no sink attached, and makes every
 *   view stale.
 * No hook of the sink is called once it returns, so the sink's state must
 * last until the detach, or until cm2_array_destroy(), which detaches an
 * attached sink first; a caller that needs to know whether the end of its
 * trace failed detaches before it destroys.
 */
cm2_status_t	cm2_array_trace_attach(cm2_array_t *array,
		    const cm2_array_trace_sink_t *sink, cm2_error_t *error);
cm2_status_t	cm2_array_trace_detach(cm2_array_t *array,
		    cm2_error_t *error);

/*
 * The text trace: a sink that writes the run to stream as a test program
 * that replays it. cm2_array_text_trace() fills sink with hooks whose self
 * is trace; trace and stream must outlive the attachment, which ends at
 * the detach or at the array's destroy. With max_bytes
 * nonzero, the trace stops at the first line that takes the stream's
 * position (ftello()) past max_bytes, or at once if the position cannot
 * be told: it writes a comment saying so and sets cut. Write errors are
 * left on the stream for the caller to check. Its accept hook refuses,
 * with CM2_ERR_UNSUPPORTED, an array the engine-test machine of its
 * machine line would not reproduce: a part the line cannot name in the
 * array's state, a part modeled by another model than the test runner's,
 * or a modeled part off its power-up state.
 */
typedef struct cm2_array_text_trace {
	FILE			*stream;
	const cm2_array_t	*array;		/* set by the begin hook */
	uint64_t		 max_bytes;	/* 0: unbounded */
	bool			 cut;		/* stopped at max_bytes */
} cm2_array_text_trace_t;

void		cm2_array_text_trace(cm2_array_text_trace_t *trace,
		    FILE *stream, bool want_sense, uint64_t max_bytes,
		    cm2_array_trace_sink_t *sink);

CM2_END_DECLS

#endif /* CM2_ARRAY_H */

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The array object and the step driver's internal interfaces, shared by
 * the files of src/array/. Nothing outside src/array/ includes this.
 *
 * Ownership of state. The chips' engine owns memory, the planes and the
 * per-chip elements; its write funnel is the only writer of memory, marks
 * the rows where it stores a deviating word, and restore goes through the
 * same writers as execution. The step driver (array.c) owns what is kept
 * per section or follows from the bundle sequence alone: the section-wide
 * latches and their source fields, the written bits, the sense pipelines,
 * the mark summary, the cycle count and the queue.
 */

#ifndef CM2_ARRAY_IMPL_H
#define CM2_ARRAY_IMPL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/error.h>
#include <cm2/inference.h>

#include "array/array_tables.h"
#include "array/array_types.h"
#include "array/part.h"
#include "core/internal.h"

/* The most bits an inference mask of a record has. */
#define ARRAY_MARK_BITS		32

/* What one bundle drove toward the sequencer of one section. */
typedef struct array_bundle_outputs {
	uint8_t			global_lines;	/* bit h: the line of half h */
	uint8_t			late_global_lines; /* bit h: a part's late
						   global (6.10) */
	uint8_t			error_lines;	/* bit h: CM ERR<h> */
	bool			global_cycle;	/* a STORE or ROUTE here */
	cm2_array_read_t	read;
	uint16_t		read_data;	/* the bus; 0 without a READ */
} array_bundle_outputs_t;

/*
 * A section's sense pipeline: the outputs of the last three bundles that
 * clocked it, the count of those bundles, and the sequencer's read-data
 * register, which holds the word of the latest READ that has left
 * recent[]. The bundle that clocked the section as its k-th, counting
 * from 0, is in recent[k mod 3]: a section outside a bundle's mask does
 * not step, so its pipeline advances with its own bundles only.
 */
typedef struct array_section_pipeline {
	array_bundle_outputs_t	recent[3];
	uint64_t		clocked;	/* bundles that clocked it */
	uint16_t		rdata;
	bool			rdata_undriven;	/* read from an undriven bus */
} array_section_pipeline_t;

/* The section-wide state the step driver keeps, one copy per section. */
typedef struct array_section_latches {
	uint8_t				alu_sum;
	uint8_t				alu_carry;
	bool				edge;
	cm2_array_alu_sum_source_t	alu_sum_source;
	cm2_array_cond_source_t		cond_source;
	uint8_t				router_pending;
} array_section_latches_t;

typedef struct array_section_state {
	array_section_latches_t	latches;
	uint64_t		written_items;	/* bit i: item i */
	uint64_t		*written_rows;	/* bit r: memory row r */
	array_section_pipeline_t pipeline;
} array_section_state_t;

/*
 * The facts behind the error mark, beside the rows the engine's write
 * funnel marks as deviating. Not canonical state: restore rebuilds them,
 * and a mark computed against them may be wider than the truth, never
 * narrower.
 */
typedef struct array_mark_summary {
	uint32_t	parity_chips;		/* chips with Parity-p set */
	uint32_t	queued_status_writes;	/* RUG writes to register 21 */
	uint32_t	queued_deviating_writes; /* writes that may deviate */
	/* Queued bundles with a part action that declares arms, by part. */
	uint32_t	queued_arming[CM2_ARRAY_PART_COUNT];
} array_mark_summary_t;

/* The drivers of a bus: the chips, then each part. */
#define ARRAY_DRIVER_CHIPS		0
#define ARRAY_DRIVER_OF_PART(part)	(1 + (int)(part))
#define ARRAY_DRIVER_COUNT		(1 + CM2_ARRAY_PART_COUNT)

/*
 * Who calls a step function: the chips, the driver, the front-panel
 * lights' receive, or a part (>= 0).
 */
#define ARRAY_CALLER_CHIPS		(-1)
#define ARRAY_CALLER_DRIVER		(-2)
#define ARRAY_CALLER_LIGHTS		(-3)

/*
 * The rank of a section's actions for precedence: its cycle's entries in
 * table order, its select entry, then each part's declaration.
 */
#define ARRAY_ACTION_RANKS	(ARRAY_TABLE_COUNT + 1 + CM2_ARRAY_PART_COUNT)

/* The ranks that can hold the chips' actions: the entries, the select entry. */
#define ARRAY_CHIPS_RANKS	(ARRAY_TABLE_COUNT + 1)

/*
 * What the chips drove on a section's lines toward its sequencer in a step
 * they take alone (array_engine_ops_t.step_alone), for the driver to
 * resolve as it resolves the drive slots.
 */
typedef struct array_alone_lines {
	uint8_t		global_lines;	/* bit h: half h's pin was driven */
	bool		instr_driven;	/* the selected chip drove the bus */
	uint16_t	instr_word;	/* what it drove */
} array_alone_lines_t;

/*
 * The chips' engine. Two engines implement the same operations on the
 * same decoded cycles: the reference engine, which is the definition, and
 * the packed engine, the fast path array-packed, defined as equal to it.
 * array_engine_for() picks one from the machine's fast paths.
 */
typedef struct array_engine_ops {
	const char	*name;
	/* The host bytes the engine allocates for these parameters. */
	uint64_t	(*host_bytes)(const cm2_array_params_t *params);
	cm2_status_t	(*create)(const cm2_array_params_t *params,
			    void **enginep, cm2_error_t *error);
	void		(*destroy)(void *engine);
	/* Start a step: the next state equals the current, no coverage. */
	void		(*begin_step)(void *engine);
	/* The chips' drives of one bus, for range, into the chips' slot. */
	void		(*drive)(void *engine, array_step_t *step,
			    array_bus_t bus, array_range_t range);
	/* The chips' next state for range; runs last in the range. */
	void		(*receive)(void *engine, array_step_t *step,
			    array_range_t range);
	/*
	 * The chips' whole step for range, in a bundle the one-pass step
	 * takes (array_bundle_t.chips_alone): no part drives a bus or gives
	 * rows in it, and the chips' declarations close the lane rule, so
	 * every memory lane carries the chips' drive where they drive it and
	 * the stored bit elsewhere. A part reads the lanes only where no
	 * clocked section drives or writes one, and then the driver has
	 * filled them before the parts' receives; the engine reads the
	 * stored row itself and never step->data or step->check. The engine
	 * computes its drives, that resolution and its receive in one pass,
	 * fills the light inputs as the chips' global drive would, and
	 * reports what it drove on the section's lines toward the sequencer
	 * in *lines. The parts' receives have run before it. Defined as equal
	 * to drive, resolve and receive bus by bus; NULL for an engine that
	 * always takes the buses one by one.
	 */
	void		(*step_alone)(void *engine, array_step_t *step,
			    array_range_t range, array_alone_lines_t *lines);
	/*
	 * The items whose every element in range this step's loads reached,
	 * ARRAY_ITEM_BIT(item) for each; range is one section.
	 */
	uint64_t	(*covered)(const void *engine, const cm2_array_t *array,
			    array_range_t range);
	/* Store the written lanes through the funnel; commit the chips. */
	void		(*commit)(void *engine, array_step_t *step);
	void		(*discard)(void *engine);
	/*
	 * The stored word of each chip first to end - 1, at the row its node
	 * reaches in cycle (array_cycle_memory_row()): data[chip] its 16
	 * data bits, check[chip] its 6 check bits, ECC_CHECK_MASK applied.
	 * first <= end <= the machine's chips, as array_range_chips() gives
	 * them; data and check have an entry for every chip of the machine,
	 * and no other entry is written. Raises, records and changes
	 * nothing.
	 */
	void		(*stored_words)(const void *engine,
			    const array_step_t *step,
			    const array_cycle_t *cycle, uint32_t first,
			    uint32_t end, uint16_t *data, uint8_t *check);
	/* An element of memory, a plane or a chip, as committed. */
	uint64_t	(*read)(const void *engine,
			    const cm2_array_item_t *item);
	/* Write one element through its writer. */
	cm2_status_t	(*restore)(void *engine,
			    const cm2_array_item_t *item, uint64_t value,
			    cm2_error_t *error);
	uint32_t	(*parity_chips)(const void *engine);
	/*
	 * Whether any chip of section s holds an error code that the
	 * section's next clocked bundle records. Quiescence asks this
	 * directly: it cannot be derived from the sense pipelines, since
	 * with Error-Enable clear a pending code drives no error line and
	 * leaves every recent[] entry zero.
	 */
	bool		(*errors_pending)(const void *engine, uint32_t s);
	/*
	 * Whether the write funnel has stored, at row, a word whose check
	 * bits are not its ECC-mode check bits.
	 */
	bool		(*row_may_deviate)(const void *engine, uint32_t row);
	/* Whether row_may_deviate() holds for some row. */
	bool		(*any_row_may_deviate)(const void *engine);
	/*
	 * Whether rows row_a and row_b hold the same for every chip of range:
	 * everything the engine keeps for a row, the stored data, the stored
	 * check bits in the engine's form and the row's may-deviate bit,
	 * read as the step reads rows. Pure; the row match's comparison.
	 */
	bool		(*rows_equal)(const void *engine,
			    const cm2_array_t *array, array_range_t range,
			    uint32_t row_a, uint32_t row_b);
	/*
	 * What a RUG read of a chip-owned register would return from the
	 * committed state, with the chip selected or not; false for a
	 * register no read returns.
	 */
	bool		(*rug_value)(const void *engine, uint32_t chip,
			    uint8_t reg, bool selected, uint16_t *value);
	/* The host pages the engine has committed, for the path counters. */
	uint64_t	(*pages_committed)(const void *engine);
} array_engine_ops_t;

extern const array_engine_ops_t	ref_engine_ops;
extern const array_engine_ops_t	packed_engine_ops;

/* The engine a machine's fast paths select. */
const array_engine_ops_t *array_engine_for(const cm2_array_params_t *params);

/*
 * What the chips give the front-panel lights for one 1,024-processor
 * block in one strobing cycle, bit i for the block's chip i, as the
 * chips' global drive writes it: the chip's term before Global-Enable
 * gates the global pin (in a STORE, some processor has condition and
 * carry both 1; in a ROUTE, the router's message-present term), and its
 * Global-latch and Led-Enable before the step. Bits beyond the machine's
 * last chip are 0.
 */
typedef struct array_light_inputs {
	uint64_t	term;
	uint64_t	global_latch;
	uint64_t	led_enable;
} array_light_inputs_t;

/* The front-panel lights' state (lights.c). */
typedef struct array_lights array_lights_t;

/*
 * The audit (audit.c). A window is open from cm2_array_audit_begin() to
 * cm2_array_audit_end(), or until its CM2_ARRAY_PERIOD_MAX + 1st bundle
 * closes it, or a restore does.
 */
typedef enum array_audit_phase {
	ARRAY_AUDIT_NONE,	/* no window: none opened, or one closed */
	ARRAY_AUDIT_OPEN,	/* every commit compares what it installs */
	ARRAY_AUDIT_OVERFLOWED	/* closed itself, too long; not ended yet */
} array_audit_phase_t;

/*
 * What the audit keeps of one bundle of the window: its records, and for
 * each section it clocks whether its cycle addresses memory and, if so,
 * the row it reached and whether memory_row_index() reduced its lines,
 * which the row match compares a copy's lines with.
 */
typedef struct array_audit_bundle {
	cm2_bundle_t	records;
	uint32_t	row[CM2_ARRAY_MAX_SECTIONS];
	bool		addresses_memory[CM2_ARRAY_MAX_SECTIONS];
	bool		row_aliased[CM2_ARRAY_MAX_SECTIONS];
	/* Each clocked section's pipeline form after the bundle. */
	cm2_array_pipeline_form_t form[CM2_ARRAY_MAX_SECTIONS];
} array_audit_bundle_t;

/*
 * The audit's state. refusal is the first condition the open window
 * failed, NULL while none; with change_noted, that refusal is
 * "changed: <kind>", and changed, before, after and changed_bundle name
 * the element, its values and the window's bundle that changed it. The
 * kept window is the last quiet one, held until the next audit begins
 * or a quiet repeat consumes it; restores counts the restores that
 * passed their item check, the one way to change state outside
 * execution, and serial the audits begun, which name the windows; the
 * token checks both. Derived state: snapshots omit it.
 */
typedef struct array_audit {
	array_audit_phase_t	 phase;
	const char		*refusal;
	bool			 change_noted;
	cm2_array_item_t	 changed;
	uint32_t		 changed_bundle;
	uint64_t		 before;
	uint64_t		 after;
	uint64_t		 first_cycle;
	uint32_t		 bundles;	/* executed in the window */
	cm2_array_pipeline_form_t start_form[CM2_ARRAY_MAX_SECTIONS];
	array_audit_bundle_t	 window[CM2_ARRAY_PERIOD_MAX];
	bool			 kept;
	uint32_t		 kept_bundles;
	cm2_array_quiet_token_t	 kept_token;
	uint64_t		 restores;
	uint64_t		 serial;	/* the audits begun */
} array_audit_t;

/*
 * The array's sealed part: the machine's inference record and the
 * attached trace sink. Only array.c defines it, so every other file that
 * sees struct cm2_array can pass the pointer but not read through it:
 * the record is read only through cm2_array_inferences(), which refuses
 * while a bundle is queued, and the sink changes only through the attach
 * and the detach, which drain the queue first.
 */
typedef struct array_sealed array_sealed_t;

/*
 * The array's side of one step. The driver fills where the current hook
 * runs (section, range, cycle, caller) before each call.
 */
struct array_step {
	cm2_array_t		*array;
	const array_bundle_t	*bundle;
	uint32_t		 section;
	array_range_t		 range;
	const array_cycle_t	*cycle;
	int			 caller;	/* ARRAY_CALLER_* or a part */
	/*
	 * While a part's value hook runs (array_step_part_value()), the
	 * chips' action the value is read through, whose node locality
	 * bounds what the part reaches; NULL otherwise.
	 */
	const array_action_t	*value_action;
	/* The current bus's drive slots, one per driver. */
	array_part_drive_t	 slots[ARRAY_DRIVER_COUNT];
	/* The buses resolved so far, as ARRAY_BUS_* bits. */
	uint8_t			 resolved;
	/* The resolved memory lanes of every chip. */
	uint16_t		*data;
	uint8_t			*check;
	/*
	 * The row each node, chips 2n and 2n + 1, reaches in a section whose
	 * cycle takes a part's per-node rows, as the part's rows hook gave
	 * it (array_step_memory_row()); unused in other sections.
	 */
	uint32_t		*node_rows;
	/* Every chip's resolved cube pins, in a latching bundle. */
	array_cube_pins_t	*cube_pins;
	/*
	 * Each block's light inputs, written by the chips' global drive in
	 * a range whose cycle includes the lights' action and zeroed for it
	 * before the drive; unused in other ranges.
	 */
	array_light_inputs_t	*light_inputs;
	/* What each section's sequencer receives from this bundle. */
	uint16_t		 instr_bus[CM2_ARRAY_MAX_SECTIONS];
	bool			 instr_driven[CM2_ARRAY_MAX_SECTIONS];
	array_bundle_outputs_t	 outputs[CM2_ARRAY_MAX_SECTIONS];
	/* The error codes raised on each chip. */
	uint8_t			*error_codes;
	/* Whether a code was raised on a chip of the section. */
	bool			 errors_raised[CM2_ARRAY_MAX_SECTIONS];
	array_stop_t		 stop;
	/*
	 * The inferences the step recorded: a flag per entry, and the
	 * entries flagged, each once, so the commit and the next step
	 * touch only those, whatever the registry's size.
	 */
	bool			 recorded[CM2_INFERENCE_COUNT];
	uint16_t		 recorded_list[CM2_INFERENCE_COUNT];
	uint32_t		 recorded_count;
	bool			 rows_phase;	/* a rows hook runs */
	bool			 failed;
	cm2_status_t		 failure_status;	/* with failed */
	char			 failure[CM2_ERROR_MESSAGE_MAX];
};

/*
 * The row of memory at which a chip's lanes resolve and its write is
 * stored in the step: the cycle's row, or in a cycle that takes a part's
 * per-node rows, the row the part's rows hook gave the chip's node. The
 * resolver and both engines' write funnels take the row from here
 * alone.
 */
uint32_t	array_step_memory_row(const array_step_t *step, uint32_t chip);

/* The same for a chip of a section whose cycle the caller holds. */
static inline uint32_t
array_cycle_memory_row(const array_step_t *step, const array_cycle_t *cycle,
    uint32_t chip)
{
	if (cycle->node_rows_parts != 0)
		return (step->node_rows[chip / 2]);
	return (cycle->maddr_row);
}

/*
 * The one row every chip of a section's cycle reaches memory at, for a
 * reader that takes the whole row at once: MADDR's row. A cycle that
 * takes a part's per-node rows has no such row, so a reader asking for
 * it there is a bug in the array, never a guest's doing, and it fails
 * loudly instead of reading the row 0 the decode leaves.
 */
static inline uint32_t
array_cycle_row(const array_cycle_t *cycle)
{
	if (cycle->node_rows_parts != 0)
		cm2_fatal("the one row of a cycle that takes per-node rows");
	return (cycle->maddr_row);
}

struct cm2_array {
	cm2_array_params_t		 params;
	uint32_t			 chips;
	uint32_t			 chips_per_section;
	const array_engine_ops_t	*engine_ops;
	void				*engine;
	/*
	 * Whether a bundle the chips take alone runs in one pass: the engine
	 * has the pass and array-chips-alone is on.
	 */
	bool				 step_alone;
	/*
	 * The modeled parts that have each hook, bit p for part p, so that
	 * the step calls a hook only for a part that has it and that the
	 * section's cycle names (array_selection_t.hook_parts).
	 */
	uint8_t				 drive_parts;
	uint8_t				 receive_parts;
	uint8_t				 commit_parts;
	uint8_t				 discard_parts;
	/*
	 * The written items of the section-wide latches, ARRAY_ITEM_BIT(item)
	 * for each item array_written_kind() gives CM2_ARRAY_ITEM_SECTION: a
	 * section has one of each, so a load of one loads it whole.
	 */
	uint64_t			 section_wide_items;
	/* A bundle is executing: no part may be settled or read now. */
	bool				 stepping;
	array_section_state_t		 section[CM2_ARRAY_MAX_SECTIONS];
	array_mark_summary_t		 marks;
	/* The queue: a ring of queue_capacity entries of queue_stride bytes. */
	uint8_t				*queue;
	size_t				 queue_stride;
	uint32_t			 queue_capacity;
	uint32_t			 queue_head;
	uint32_t			 queue_count;
	uint64_t			 next_execute;	/* the cycle count */
	uint64_t			 next_issue;
	uint64_t			 generation;
	cm2_array_run_t			 run;
	array_stop_t			 stop;
	cm2_status_t			 failure_status;
	char				 failure[CM2_ERROR_MESSAGE_MAX];
	uint64_t			 counters[CM2_ARRAY_COUNTER_COUNT];
	/* The front-panel lights, reached only through lights.c. */
	array_lights_t			*lights;
	array_step_t			 step;
	uint16_t			*drive_values;	/* backs step slots */
	/* The inference record and the trace sink, reached only in array.c. */
	array_sealed_t			*sealed;
	uint64_t			 budget_charge;
	/*
	 * The registry entry each bit of the inferred and seq_marks masks
	 * names, resolved at creation (array_resolve_mark_names()).
	 */
	cm2_inference_t			 mark_inference[BUNDLE_RECORDER_COUNT]
					    [ARRAY_MARK_BITS];
	/*
	 * The audit and the kept window, reached through audit.c; last, so
	 * that the window's records keep no member a bundle reads apart from
	 * the rest.
	 */
	array_audit_t			 audit;
};

/*
 * Advance the cycle count past cycles that a repeat accounts for without
 * stepping them, the idle repeat's and the quiet repeat's, and count them
 * in the path counter skipped-cycles. The two repeats advance the count
 * only here, so the counter holds every cycle skipped; it counts cm2's
 * work, not the machine's, and stays 0 when every copy is stepped. The
 * caller has kept the count below CM2_ARRAY_CYCLE_LIMIT.
 */
static inline void
array_skip_cycles(cm2_array_t *array, uint64_t cycles)
{
	array->next_execute += cycles;
	array->next_issue += cycles;
	array->counters[CM2_ARRAY_COUNTER_SKIPPED_CYCLES] += cycles;
}

/*
 * Whether a queued bundle clocks section s. Only a clocked section has a
 * decoded cycle.
 */
static inline bool
array_bundle_clocks(const array_bundle_t *bundle, uint32_t s)
{
	return (s < CM2_ARRAY_MAX_SECTIONS && (bundle->clocked >> s & 1) != 0);
}

/*
 * The first section at or after s that a clocked mask names, or
 * CM2_ARRAY_MAX_SECTIONS when there is none.
 */
static inline uint32_t
array_next_clocked(uint8_t clocked, uint32_t s)
{
	while (s < CM2_ARRAY_MAX_SECTIONS && (clocked >> s & 1) == 0)
		s++;
	return (s);
}

/*
 * Every section a clocked mask names, in order, as the uint32_t s the
 * loop declares: the one way to walk the sections a bundle steps, so
 * that no loop can forget to skip one it does not clock. The mask is
 * read again on each step, so it must be an expression without side
 * effects.
 */
#define ARRAY_FOREACH_CLOCKED(s, clocked)				\
	for (uint32_t s = array_next_clocked((clocked), 0);		\
	    s < CM2_ARRAY_MAX_SECTIONS;					\
	    s = array_next_clocked((clocked), s + 1))

/* The first part at or after p that a part mask names, or the count. */
static inline int
array_next_part(uint8_t parts, int p)
{
	while (p < CM2_ARRAY_PART_COUNT && (parts >> p & 1) == 0)
		p++;
	return (p);
}

/* Every part a part mask names, in part order, as the int p it declares. */
#define ARRAY_FOREACH_PART(p, parts)					\
	for (int p = array_next_part((parts), 0);			\
	    p < CM2_ARRAY_PART_COUNT;					\
	    p = array_next_part((parts), p + 1))

/*
 * The decoded cycle of a section the bundle clocks. A section outside the
 * mask has none. Every caller takes s from ARRAY_FOREACH_CLOCKED over the
 * bundle's own mask or from the step validators, which refuse a section
 * the bundle does not clock, so a miss here is a broken invariant of the
 * array itself and stops the process instead of reading another
 * section's cycle.
 */
static inline const array_cycle_t *
array_bundle_cycle(const array_bundle_t *bundle, uint32_t s)
{
	if (!array_bundle_clocks(bundle, s) ||
	    bundle->cycle_of[s] >= bundle->ncycles)
		cm2_fatal("section %u has no decoded cycle in bundle %llu",
		    s, (unsigned long long)bundle->cycle);
	return (&bundle->cycles[bundle->cycle_of[s]]);
}

/*
 * Whether section s's chip select in a queued bundle was its own word's
 * load: the record's provenance marks it. The one test of that mark, for
 * the selection's recorders and for the latches a LOADI's selection
 * loads.
 */
static inline bool
array_bundle_selection_same_word(const array_bundle_t *bundle, uint32_t s)
{
	return ((bundle->records.section[s].provenance &
	    CM2_PROVENANCE_CHIP_SELECT) != 0);
}

/*
 * Whether a mask names one to all sections of a machine of `sections`
 * sections and nothing beyond: the one test of a bundle's clocked mask.
 */
static inline bool
array_clocked_valid(uint8_t clocked, uint32_t sections)
{
	return (clocked != 0 && (clocked >> sections) == 0);
}

/*
 * Resolve the bit names of the inferred and seq_marks members of a member
 * table to registry entries, into resolved[recorder][bit]; the provenance
 * row stays CM2_INFERENCE_NONE, since its bits name values. Fails with
 * CM2_ERR_INTERNAL, naming the member and the bit, when a member is
 * missing, names other bits than bundle_recorders[] gives, or names a bit
 * the registry lacks. cm2_array_create() calls it with
 * cm2_bundle_members[].
 */
cm2_status_t	array_resolve_mark_names(const cm2_bundle_member_t *members,
		    size_t count,
		    cm2_inference_t resolved[BUNDLE_RECORDER_COUNT]
		    [ARRAY_MARK_BITS], cm2_error_t *error);

/*
 * One bit of a record's provenance: the value it marks, the field whose
 * listed readers count as using that value, and the inference recorded
 * when the section's cycle uses the value while the bit is set. Chip
 * select's bit has no field: the selection's observers record it with
 * the selection's outcome (array_record_selection()).
 */
typedef struct array_provenance_row {
	const char		*bit_name;	/* as the member names it */
	uint8_t			 bit;		/* a CM2_PROVENANCE_ bit */
	bool			 selection;	/* recorded with selection */
	bundle_field_id_t	 field;		/* unless selection */
	cm2_inference_t		 inference;
} array_provenance_row_t;

extern const array_provenance_row_t	array_provenance_rows[];
extern const size_t			array_provenance_row_count;

/* The decoder (decode.c). */

/* The MADDR lines the sequencer drives to the processor boards. */
#define ARRAY_MADDR_LINES	20

/* The DRAM address input a MADDR line is wired to. */
typedef struct array_dram_pin {
	bool		row;		/* the row address, else the column */
	uint8_t		input;		/* A0 to A9 */
} array_dram_pin_t;

/* The boards' wiring, by line: the one table of where each line goes. */
extern const array_dram_pin_t	array_board_wiring[ARRAY_MADDR_LINES];

/*
 * SPRINT's memory-size setting, a 2-bit field of its configuration
 * register; 3 is reserved.
 */
typedef enum array_sprint_memory {
	ARRAY_SPRINT_MEMORY_64K,
	ARRAY_SPRINT_MEMORY_256K,
	ARRAY_SPRINT_MEMORY_1M
} array_sprint_memory_t;

/*
 * The row of a memory of memory_bits bits per processor that MADDR lines
 * address, the one row accessor, and in *aliased whether lines above the
 * memory's size were set.
 */
uint32_t	memory_row_index(uint32_t memory_bits, uint32_t lines,
		    bool *aliased);
/*
 * The MADDR lines SPRINT's indirect address reaches under a memory-size
 * setting, for memory_row_index(); false for the reserved setting.
 */
bool		memory_sprint_lines(uint32_t setting, uint32_t address,
		    uint32_t *lines);
array_selection_t selected_chip(const cm2_array_params_t *params,
		    uint32_t section, uint16_t chip_select);
void		array_decode(const cm2_array_params_t *params,
		    const cm2_cycle_fields_t *fields, array_cycle_t *cycle,
		    array_stop_t *stop);
void		array_select(const cm2_array_params_t *params, uint32_t s,
		    uint16_t chip_select, array_cycle_t *cycle,
		    array_stop_t *stop);
void		array_decode_bundle(cm2_array_t *array,
		    const cm2_bundle_t *records, uint64_t cycle,
		    array_bundle_t *bundle);
void		array_bundle_marks(const cm2_array_t *array,
		    array_bundle_t *bundle);
/*
 * What the chips' actions in a section declare (array_chips_declared()):
 * buses, every bus one of them declares in drives or may_drive; and
 * folded_drive_reads_values, whether one of them both declares a bus the
 * one-pass step's chips' pass folds, any bus but the cube pins, and
 * reads a part's values (value_parts).
 */
typedef struct array_chips_declared {
	unsigned int	buses;
	bool		folded_drive_reads_values;
} array_chips_declared_t;

const array_action_t *array_section_action(const array_cycle_t *cycle,
		    uint32_t section, uint32_t rank);
uint32_t	array_action_rank(const array_cycle_t *cycle, uint32_t section,
		    const array_action_t *action);
const array_action_t *array_chips_action(const array_cycle_t *cycle,
		    uint32_t section, uint32_t rank);
array_chips_declared_t array_chips_declared(const array_cycle_t *cycle,
		    uint32_t section);
bool		array_chips_declare_bus(const array_cycle_t *cycle,
		    uint32_t section, unsigned int buses);
void		array_section_actions(const array_cycle_t *cycle, uint32_t s,
		    uint64_t *reads, uint64_t *writes);
bool		array_lane_rule_open(const cm2_array_params_t *params,
		    const array_cycle_t *cycle, uint32_t s, array_bus_t bus);
uint8_t		array_lane_rules_open(const cm2_array_params_t *params,
		    const array_cycle_t *cycle, uint32_t s);
bool		array_cycle_chips_only(const array_cycle_t *cycle, uint32_t s);
/*
 * Whether the cycle reads its sections' instruction buses: some action of
 * it, an entry or an acting part's, declares reads_bus. The select
 * entries declare no bus read, so the answer is every section's.
 */
bool		array_cycle_reads_bus(const array_cycle_t *cycle);
bool		array_fields_load_cube_in(const cm2_cycle_fields_t *fields);
uint8_t		array_cube_code_sends(uint32_t code);
uint8_t		array_cube_code_latches(uint32_t code);
bool		array_store_writes_reserved_flag(const array_cycle_t *cycle);
uint32_t	array_action_stops(const cm2_array_params_t *params,
		    const array_action_t *action);
bool		array_chips_alone(const cm2_array_params_t *params,
		    const array_cycle_t *cycle, uint32_t s);
bool		array_parts_read_lanes(const array_cycle_t *cycle, uint32_t s);
bool		array_lanes_undriven(const cm2_array_params_t *params,
		    const array_cycle_t *cycle, uint32_t s);
bool		array_write_may_deviate(const array_cycle_t *cycle,
		    bool parity);
bool		array_stop_precedes(const array_stop_t *a,
		    const array_stop_t *b);

typedef struct array_stop_reason_info {
	const char	*name;
	const char	*description;
	const char	*source;
} array_stop_reason_info_t;

extern const array_stop_reason_info_t
		array_stop_reasons[ARRAY_STOP_REASON_COUNT];

/* The decode tables, for the classification test. */
typedef struct array_decode_table {
	const char		*name;
	const array_action_t	*entries;
	size_t			 count;
} array_decode_table_t;

extern const array_decode_table_t	array_decode_tables[];
extern const size_t			array_decode_table_count;

/* The item table (items.c). */

/* The values an index of an item takes: first up to, not including, end. */
typedef struct array_index_range {
	uint32_t	first;
	uint32_t	end;
} array_index_range_t;

array_index_range_t	array_field_index_range(const cm2_array_t *array,
			    cm2_array_item_kind_t kind, uint32_t field,
			    uint32_t index_bit);
/*
 * The entries a field that uses the entry index holds, which no machine
 * changes: a pipeline field's. Any other field is the caller's bug.
 */
array_index_range_t	array_field_entries(cm2_array_item_kind_t kind,
			    uint32_t field);
cm2_status_t	array_item_check(const cm2_array_t *array,
		    const cm2_array_item_t *item, bool writing,
		    uint64_t value, cm2_error_t *error);
uint64_t	array_item_power_up(const cm2_array_t *array,
		    const cm2_array_item_t *item);
bool		array_field_find(cm2_array_item_kind_t kind, const char *name,
		    size_t length, uint32_t *field);
uint8_t		array_chip_serial_number(cm2_chip_kind_t kind);
cm2_array_item_kind_t	array_written_kind(cm2_array_written_t item);

/* The chips' side of the cube wires (cube_chip.c). */

/*
 * The latches a cube transfer uses, as the transfer's own cycle leaves
 * them (inference cube-transfer-post-load): R and cube-select for a
 * send; cube-select, the I/O latch with whether it holds the released
 * pin's 0, and the edge latch for a latch.
 */
typedef struct array_cube_latches {
	uint16_t	r;
	uint8_t		cube_select;
	bool		io_latch;
	bool		io_from_pin;
	bool		edge;
} array_cube_latches_t;

/*
 * A sending chip's latches before its step (array_cube_send_latches()).
 * Only a STORE reads cube_sel_xor and only a cycle that loads R reads
 * parity_mode, and an engine that checks its reads against the actions'
 * declarations leaves them 0 elsewhere.
 */
typedef struct array_cube_send_before {
	uint16_t	r;
	uint8_t		cube_select;
	uint8_t		cube_sel_xor;
	bool		parity_mode;	/* the chip's checks are parity's */
} array_cube_send_before_t;

array_cube_latches_t array_cube_send_latches(array_step_t *step,
		    uint32_t chip, uint64_t writes,
		    const array_cube_send_before_t *before);
uint8_t		array_store_cube_select(const array_cycle_t *cycle,
		    uint16_t cube_sel_xor);
bool		array_cycle_edge(const array_cycle_t *cycle, bool before);
bool		array_cube_send_reads_lanes(const array_cycle_t *cycle,
		    uint32_t s);
bool		array_cube_chip_sends(array_step_t *step, uint32_t chip);
bool		array_cube_chip_latches(array_step_t *step, uint32_t chip);
void		array_cube_send(array_step_t *step, uint32_t chip,
		    uint8_t wds, const array_cube_latches_t *latches,
		    uint64_t writes, uint16_t *value, uint16_t *driven);
uint16_t	array_cube_latch(array_step_t *step, uint32_t chip,
		    uint8_t wdr, const array_cube_latches_t *latches,
		    uint64_t writes, uint16_t *value);
void		array_cube_record_cycle(array_step_t *step);

/* The step driver (array.c). */

void		array_range_chips(const cm2_array_t *array,
		    array_range_t range, uint32_t *first, uint32_t *end);
array_range_t	array_section_range(const cm2_array_t *array,
		    uint32_t section);
uint32_t	array_chip_section(const cm2_array_t *array, uint32_t chip);
uint32_t	array_chip_half(const cm2_array_t *array, uint32_t chip);
uint32_t	array_section_lines(uint32_t chips_per_section);
uint32_t	array_step_section_latch(array_step_t *step,
		    cm2_array_section_field_t field);
array_part_drive_t *array_step_chips_drive(array_step_t *step);
void		array_step_error_pin(array_step_t *step, uint32_t chip);
/*
 * The I/O line a chip loads under the I/O table's read entry, from the
 * I/O system's value for it (array_step_part_value()); a value outside
 * array_io_line_t fails the array and reads released.
 */
array_io_line_t	array_step_io_line(array_step_t *step, uint32_t chip);
uint8_t		array_step_error_codes(const array_step_t *step,
		    uint32_t chip);
void		array_fail_host(array_step_t *step, cm2_status_t status,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
uint64_t	array_read_item(const cm2_array_t *array,
		    const cm2_array_item_t *item);
uint16_t	array_sample_value(const cm2_array_t *array,
		    cm2_array_output_t output, uint32_t section,
		    bool rests_on[CM2_INFERENCE_COUNT]);
void		array_stop_info(const array_stop_t *stop,
		    cm2_array_stop_info_t *info);
uint64_t	array_outputs_pack(const array_bundle_outputs_t *outputs);
/*
 * A chip's resolved data lanes before the check lanes resolve, for a
 * ROUTE's check drive; under the lanes' gate, which passes the chips, the
 * step driver and a part for which array_part_reads_lanes() holds.
 */
uint16_t	array_step_data_lanes(const array_step_t *step, uint32_t chip);
bool		array_part_reads_lanes(const array_cycle_t *cycle, int p);

/*
 * Every field of a stop record, as numbers and texts (digest.c): the one
 * list that both the state digest and the test runner's comparison of
 * two stops read, so neither can leave a field out.
 */
#define ARRAY_STOP_WORDS	4
#define ARRAY_STOP_TEXTS	5

typedef struct array_stop_fields {
	uint64_t	 word[ARRAY_STOP_WORDS];
	const char	*text[ARRAY_STOP_TEXTS];
} array_stop_fields_t;

array_stop_fields_t array_stop_fields(const cm2_array_stop_info_t *stop);

/*
 * Whether two arrays' modeled parts hold different schema state, through
 * each part's differs hook in part order; if so, text describes the first
 * difference (digest.c).
 */
bool		array_parts_differ(cm2_array_t *a, cm2_array_t *b,
		    char *text, size_t size);

/*
 * The front-panel lights (lights.c). Their callers are the step driver,
 * which runs the receive after every range's receives and the commit
 * with the step's, only for ranges whose cycle includes the lights'
 * action; the item reads and restores, which route the lights' fields
 * here; and cm2_array_read_lights(). No step function reaches them.
 */
uint64_t	array_lights_host_bytes(uint32_t chips);
cm2_status_t	array_lights_create(uint32_t chips, array_lights_t **lightsp,
		    cm2_error_t *error);
void		array_lights_destroy(array_lights_t *lights);
uint64_t	array_lights_lit_word(array_op_t op,
		    const array_light_inputs_t *in, uint64_t chip_mask);
void		array_lights_receive(cm2_array_t *array, array_step_t *step);
void		array_lights_commit(cm2_array_t *array, array_range_t range);
uint64_t	array_lights_read_item(const cm2_array_t *array,
		    const cm2_array_item_t *item);
void		array_lights_restore(cm2_array_t *array,
		    const cm2_array_item_t *item, uint64_t value);
void		array_lights_read_run(const cm2_array_t *array, uint64_t cycle,
		    uint32_t first, uint32_t count, cm2_light_reading_t *out);

/* Whether an item names one of the lights' fields. */
bool		array_item_is_light(const cm2_array_item_t *item);

/*
 * The audit's side of the step and of restore (audit.c). commit_step()
 * calls array_audit_bundle_begins() before the bundle's first install
 * and array_audit_bundle_ends() after its last, and every installer
 * reports through array_audit_changed() an element whose value it
 * changes while array_audit_open() holds; a stop reports itself, and a
 * restore reports itself before it writes, closing any window. Each is
 * a test of one flag while no window is open.
 */
static inline bool
array_audit_open(const cm2_array_t *array)
{
	return (array->audit.phase == ARRAY_AUDIT_OPEN);
}

/*
 * Where the audit compares each kind of the item table: not at all (the
 * counters), in its installers at each commit, or by form at the
 * window's end (the pipelines). The engine pairs' check of audited
 * windows reads the same rules.
 */
typedef enum array_audit_rule {
	ARRAY_AUDIT_NOT_COMPARED,
	ARRAY_AUDIT_AT_COMMIT,
	ARRAY_AUDIT_AT_END
} array_audit_rule_t;

array_audit_rule_t array_audit_rule(cm2_array_item_kind_t kind);
void		array_audit_bundle_begins(cm2_array_t *array,
		    const array_bundle_t *bundle);
void		array_audit_bundle_ends(cm2_array_t *array,
		    const array_bundle_t *bundle);
void		array_audit_changed(cm2_array_t *array,
		    const cm2_array_item_t *item, uint64_t before,
		    uint64_t after);
void		array_audit_stopped(cm2_array_t *array);
/*
 * Section s's pipeline form, from its PIPELINE items as the item table
 * reads them: what the audit compares at a window's end and after each
 * bundle, and what the engine pairs' check of audited windows compares.
 */
void		array_section_form(const cm2_array_t *array, uint32_t s,
		    cm2_array_pipeline_form_t *form);
void		array_audit_restoring(cm2_array_t *array);

/*
 * What audit.c needs of array.c's private machinery:
 * array_drain_issued() executes every queued bundle, as a drain to the
 * next cycle to issue; array_failure_status() refuses a call on a failed
 * array; array_set_failed() fails the array with a message;
 * array_trace_attached() says whether a trace sink is attached;
 * array_outputs_unpack() is array_outputs_pack()'s inverse on canonical
 * values.
 */
cm2_status_t	array_drain_issued(cm2_array_t *array, cm2_error_t *error);
cm2_status_t	array_failure_status(const cm2_array_t *array,
		    cm2_error_t *error);
void		array_set_failed(cm2_array_t *array, cm2_status_t status,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
bool		array_trace_attached(const cm2_array_t *array);
void		array_outputs_unpack(uint64_t value,
		    array_bundle_outputs_t *outputs);

/*
 * The step functions that serve the lights. array_step_bundle_cycle():
 * the executing bundle's cycle, below 2^63. array_step_light_inputs():
 * block's light inputs as the chips wrote them, to the lights' receive
 * alone; the block must lie in the caller's range, which the chip
 * validator checks on its first chip, and the call is refused before
 * the global lines resolve or in a cycle without the lights' action. A
 * refusal fails the array and returns NULL.
 */
uint64_t	array_step_bundle_cycle(const array_step_t *step);
const array_light_inputs_t *array_step_light_inputs(
		    const array_step_t *step, uint32_t block);

/*
 * Where the chips' global drive writes a block's light inputs: for the
 * chips only, in a cycle that includes the lights' action, for a block
 * whose first chip lies in the caller's range. A refusal fails the array
 * and returns NULL.
 */
array_light_inputs_t *array_step_chips_light_inputs(array_step_t *step,
		    uint32_t block);

/* Which elements array_canonical_state() visits. */
#define ARRAY_STATE_CHANGED_ONLY	0x1u	/* skip power-up values */
#define ARRAY_STATE_NO_MEMORY		0x2u	/* skip memory */

/*
 * A visitor of the canonical walk: one element and its value. It returns
 * whether the walk goes on, so a reader that refuses a value stops the
 * walk there instead of visiting the rest of the machine.
 */
typedef bool	array_state_visit_t(void *self, const cm2_array_item_t *item,
		    uint64_t value);

/*
 * Visit the canonical state (array.c); whether the walk visited every
 * element it selects, false when visit stopped it.
 */
bool		array_canonical_state(const cm2_array_t *array,
		    array_state_visit_t *visit, void *self, unsigned int which);

/* The number of elements array_canonical_state() visits with which 0. */
uint64_t	array_canonical_count(const cm2_array_t *array);

#endif /* CM2_ARRAY_IMPL_H */

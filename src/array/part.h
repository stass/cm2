/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The step interface: how the chips' engine and the parts take part in a
 * step, and the only ways they can affect the machine beyond their own
 * state.
 *
 * A step executes one bundle in four phases.
 * For each bus in a fixed order (the data lanes LO and HI, the check
 * lanes, the instruction bus, the cube pins, the global pins), every
 * driver whose actions declare the bus computes what it drives into its
 * own slot, reading only the state before the step and the buses resolved
 * before this one; then one function resolves the bus from every slot.
 * Then, range by range, each acting part and finally the chips compute
 * their next state from the state before the step and the resolved buses.
 * Then everything commits. Because a drive reads only buses resolved
 * before its own and every receive reads the state before the step, the
 * order in which parts are called cannot change a result.
 *
 * A hook raises a stop with array_raise(), an error code with
 * array_raise_error() and records an inference with array_record().
 * Each
 * fails the array with CM2_ERR_INTERNAL for a stop reason, error code or
 * inference out of range, or a chip outside the raising section. A stop
 * or an error must also be declared by the raising action, so nothing a
 * step can raise escapes the marks derived from those declarations.
 * array_record() has no action argument; it checks only the inference
 * and the chip.
 *
 * Two parts serve the chips beyond the buses: the cube-wire part resolves
 * the cube pins once per latching bundle, after every drive, into one
 * array_cube_pins_t per chip, which the chips read through
 * array_step_cube_pins(); and a part with a value hook supplies values the
 * chips read through array_step_part_value(), the chips' one way to take a
 * value from a part, which holds each read to the calling action's
 * declaration.
 */

#ifndef CM2_ARRAY_PART_H
#define CM2_ARRAY_PART_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/array.h>
#include <cm2/bundle.h>
#include <cm2/inference.h>

#include "array/array_types.h"
#include "core/schema.h"

/* The array's side of one step, as a hook sees it. */
typedef struct array_step array_step_t;

/* Processors per block: a range is a run of whole blocks. */
#define ARRAY_BLOCK_PROCESSORS	1024
#define ARRAY_BLOCK_CHIPS	(ARRAY_BLOCK_PROCESSORS / 16)

/* The blocks a machine of chips chips spans, the last one perhaps partial. */
static inline uint32_t
array_block_count(uint32_t chips)
{
	return ((uint32_t)(((uint64_t)chips + ARRAY_BLOCK_CHIPS - 1) /
	    ARRAY_BLOCK_CHIPS));
}

/*
 * Bit i set for each chip i of block that a machine of chips chips has;
 * block is one of its blocks.
 */
static inline uint64_t
array_block_chip_mask(uint32_t chips, uint32_t block)
{
	uint32_t present = chips - block * ARRAY_BLOCK_CHIPS;

	return (present >= ARRAY_BLOCK_CHIPS ? UINT64_MAX :
	    (UINT64_C(1) << present) - 1);
}

/*
 * A run of whole 1,024-processor blocks: one section's or one shard's.
 * In a machine smaller than a block the last block holds only the chips
 * the machine has.
 */
typedef struct array_range {
	uint32_t	first_block;
	uint32_t	end_block;		/* one past the last */
} array_range_t;

/* Whether a part's model reaches beyond its range's section. */
typedef enum cm2_array_part_reach {
	CM2_ARRAY_REACH_OWN_SECTION,		/* its range's section only */
	CM2_ARRAY_REACH_ANY_RECORDS,		/* joins any sections */
	CM2_ARRAY_REACH_AGREEING_RECORDS	/* joins agreeing sections */
} cm2_array_part_reach_t;

/*
 * What one driver drives on one bus, per chip of the machine: value[c]
 * holds the levels and driven[c] the lines the driver drives on chip c's
 * pins. The memory lanes use bits 7:0 (LO), 15:8 (HI) and 5:0 (check);
 * the cube pins bits 11:0; the global pin bit 0; the instruction bus all
 * 16 bits, at the index of the chip, or the board's first chip, that
 * drives it. A drive hook writes only the entries of the chips in its
 * range; the step clears the slot before the bus.
 */
typedef struct array_part_drive {
	uint16_t	*value;
	uint16_t	*driven;
} array_part_drive_t;

/*
 * What one chip's cube pins carry in a latching bundle, bits 11:0, as the
 * cube-wire part resolves them.
 */
typedef struct array_cube_pins {
	uint16_t	value;		/* the wire's value; 0 where undriven */
	uint16_t	driven;		/* the wire has at least one driver */
	uint16_t	conflict;	/* both ends drive */
	uint16_t	cut;		/* the far chip exists but is not joined */
} array_cube_pins_t;

/* The values the chips read from the router, then from the I/O system. */
typedef enum array_part_value {
	ARRAY_VALUE_FLAG6,		/* flag 6 as LOADA and LOADB read it */
	ARRAY_VALUE_ROUTE_BUS,		/* B under BSEL where WDS is 19 */
	ARRAY_VALUE_RUG,		/* router register arg, as read */
	ARRAY_VALUE_WIRE_OUT,		/* pins 11:0 under WDS 19 */
	ARRAY_VALUE_ROUTER_OUTPUT,	/* bits 7:0, the half ROUTE writes */
	ARRAY_VALUE_MESSAGE_PRESENT,	/* bit 0, the term in ROUTE */
	ARRAY_VALUE_IO_LINE,		/* an array_io_line_t, in READ-BLOCK */
	ARRAY_VALUE_COUNT
} array_part_value_t;

/*
 * A chip's I/O line, the io-line element, as the last block command of
 * its section left it: the level the I/O system leaves on the chip's
 * I/O pin, which a LOADA latches.
 */
typedef enum array_io_line {
	ARRAY_IO_LINE_RELEASED,	/* no board drives it; a LOADA latches 0 */
	ARRAY_IO_LINE_LOW,	/* a board drives 0 */
	ARRAY_IO_LINE_HIGH	/* a board drives 1 */
} array_io_line_t;

/*
 * What issue knows of one clocked section for a part's issue hook.
 */
typedef struct array_issue_facts {
	/*
	 * The chips' memory-check test for the section's cycle: lanes a
	 * reader loads may fail their check, because parity mode is possible
	 * on some chip, the row may hold a deviating word, or a part may
	 * drive the lanes. A part that checks the lanes it latches takes this
	 * instead of listing their drivers.
	 */
	bool	lanes_may_fail_check;
	/* A queued bundle has an action of this part that declares arms. */
	bool	queued_arming;
} array_issue_facts_t;

/*
 * A part's hooks. idle is required of every modeled part, and a part
 * with receive has commit and discard too; each of the others is NULL in
 * a part whose role does not need it: decode in a part that reads no
 * field, which then never acts in its slot. The step calls only the
 * hooks a part has, and only in a section whose cycle names the part in
 * its hook_parts (array_selection_t).
 */
struct cm2_array_part_ops {
	cm2_array_part_reach_t	reach;
	/*
	 * Decode the cycle fields of one group of agreeing sections into the
	 * part's slot: whether it acts, its decoded fields, and the action
	 * declaring what it can do. Reads only the part's configuration,
	 * never its dynamic state; chip select is not among the fields.
	 * Action names must be static strings.
	 */
	void	(*decode)(const void *config,
		    const cm2_cycle_fields_t *fields,
		    array_part_cycle_t *slot);
	/*
	 * At issue, per clocked section where the part acts: the subset of
	 * the action's declared errors the section can raise, from the
	 * part's committed state and facts. Changes nothing. NULL keeps
	 * every declared error. The error mark is derived from what it
	 * returns, and a part code raised in a bundle whose mark is clear
	 * fails the array, so a hook that narrows too far shows.
	 */
	uint8_t	(*issue)(const void *self, const array_part_cycle_t *slot,
		    uint32_t section, const array_issue_facts_t *facts);
	/*
	 * For an action that declares node_rows, before the drives: rows[j]
	 * is the row of memory node j of range reaches, counted from the
	 * range's first node, which the part forms through
	 * array_step_node_row(). The rows are the step's, the only rows the
	 * memory lanes resolve at and the write funnel stores at in the
	 * part's cycle (array_step_memory_row()). Reads the part's state
	 * before the step, which the array has settled through
	 * array_part_settled(); records through step. Required of a part
	 * whose decode can declare node_rows.
	 */
	void	(*rows)(const void *self, array_step_t *step,
		    array_range_t range, uint32_t *rows);
	/* Drive one bus for the chips in range, into the part's own slot. */
	void	(*drive)(const void *self, const array_step_t *step,
		    array_bus_t bus, array_range_t range,
		    array_part_drive_t *mine);
	/* Compute next state for range; raise and record through step. */
	void	(*receive)(void *self, array_step_t *step,
		    array_range_t range);
	void	(*commit)(void *self, array_range_t range);
	void	(*discard)(void *self);		/* after a stop */
	bool	(*idle)(const void *self);
	/*
	 * Resolve the cube pins of every chip from the chips' drive slot,
	 * once per latching bundle, after every drive and before any
	 * receive. Reads only the slot, the bundle's clocked mask and groups
	 * (array_step_section_group()) and the machine's sizes; writes one
	 * entry per chip of out.
	 */
	void	(*resolve)(const void *self, const array_step_t *step,
		    const array_part_drive_t *chips, array_cube_pins_t *out);
	/*
	 * A value the chips read from the part, for chip: a function of the
	 * part's state before the step, its section's router-pending field
	 * and the chip's state before the step. Node-local; reached only
	 * through array_step_part_value(), which names the part as the
	 * caller, so the hook records through step as the part. It raises
	 * no stop: every value a hook serves is defined in every state.
	 */
	uint16_t (*value)(const void *self, array_step_t *step,
		    array_part_value_t what, uint32_t chip, uint32_t arg);
	/*
	 * Between bundles: bring the part's representation to its canonical
	 * state, clocks[s] being section s's count of clocked bundles, for
	 * every section of the machine. Changes no canonical value, records
	 * nothing, raises nothing, allocates nothing; a second call with the
	 * same clocks does nothing. Called only by array_part_settled(). NULL
	 * for a part whose representation is canonical after every commit.
	 */
	void	(*settle)(void *self, const uint64_t *clocks);
	/*
	 * A part whose state a schema declares: its comparison with another
	 * instance of the same part, as the engine pairs take it, of parts
	 * array_part_settled() has settled.
	 */
	bool	(*differs)(const void *self, const void *other,
		    cm2_schema_difference_t *difference);
	/*
	 * The same part's saved form, for the snapshot's array root and the
	 * state digest, which hashes it. encode writes the generated encode
	 * of the part's root owner, of a part array_part_settled() has
	 * settled. restore reads one into the part fresh from its
	 * creation, clocks[s] being section s's restored count of clocked
	 * bundles, through the generated checked restore; after a refusal
	 * the part holds a partial state and the caller discards the
	 * machine. layout writes the root owner's generated layout lines,
	 * a property of the build, so it takes no part; max_bytes is the
	 * generated bound of the saved form for the part's context. All
	 * four are NULL together, for a part with no schema state.
	 */
	void	(*encode)(const void *self, const cm2_schema_writer_t *out);
	cm2_status_t (*restore)(void *self, const uint64_t *clocks,
		    const uint8_t *bytes, size_t length, cm2_error_t *error);
	void	(*layout)(const cm2_schema_writer_t *out);
	size_t	(*max_bytes)(const void *self);
};

/*
 * What a hook reads of the array, through step. The first three give the
 * range's own section and serve every part. Every function that takes a
 * chip, an item or a section, here and below, checks its bounds and then
 * the caller's reach, through the validators of array.c: a part of reach
 * own-section reads its range's section, a part acting node-locally the
 * chips of its range, and every caller raises, errs and records only in
 * its step's section; a refusal fails the array.
 *
 * A section the bundle does not clock does not step: its state reads as
 * it was (array_step_read()), but it has no cycle and no resolved bus,
 * so array_step_chip_cycle() and the lanes refuse its chips. A part
 * whose reach joins sections asks array_step_clocks_chip() first.
 *
 * array_step_read() serves only canonical state, so no step reads a
 * path counter, whose value depends on which of the packed engine's
 * steps ran a bundle; nor does it serve a part the written bits or the
 * sense pipelines, which the step driver alone keeps.
 */
const array_cycle_t	*array_step_cycle(const array_step_t *step);
const array_selection_t	*array_step_selection(const array_step_t *step);
uint32_t		 array_step_section(const array_step_t *step);
bool			 array_step_clocks_chip(const array_step_t *step,
			    uint32_t chip);
const array_cycle_t	*array_step_chip_cycle(const array_step_t *step,
			    uint32_t chip);
uint64_t		 array_step_read(const array_step_t *step,
			    const cm2_array_item_t *item);

/*
 * A chip's resolved memory lanes, data in bits 15:0 and check in bits
 * 21:16, once they resolve, in a section the bundle clocks; to a part,
 * only where its acting action in the cycle declares a memory read
 * (array_part_reads_lanes()), and the same holds for the part's value
 * hook. The lanes and their bulk form below are the only resolved buses
 * a part reads: no accessor serves a part the instruction bus or the
 * global lines, and array_step_cube_pins() serves the chips alone.
 */
uint32_t		 array_step_lanes(const array_step_t *step,
			    uint32_t chip);

/*
 * The bundles that clocked the range's section before this one: the
 * bundle's clock in that section, which a part keeps its time by.
 */
uint64_t		 array_step_section_clock(const array_step_t *step);

/*
 * The twenty MADDR lines of the range's section in this bundle, as its
 * sequencer drove them: a part whose command addresses something by
 * MADDR, as an I/O register command does, reads them here, in the step,
 * since a decode hook may not depend on them.
 */
uint32_t		 array_step_maddr(const array_step_t *step);

/*
 * The bulk form of array_step_lanes() for a part acting node-locally,
 * after the memory lanes resolve, under the same gate. For node n, the
 * j-th of range: words[j] holds the resolved data lanes of chips 2n
 * (bits 15:0) and 2n + 1 (bits 31:16), and syndromes[2j + h] the
 * resolved check lanes of chip 2n + h XOR E of its resolved data lanes,
 * whoever drove them. The range's nodes are those of its chips, in a
 * machine of one node or more.
 */
void			 array_step_node_words(const array_step_t *step,
			    array_range_t range, uint32_t *words,
			    uint8_t *syndromes);

/*
 * The row of memory a node's MADDR lines address, for a rows hook: the
 * lines through memory_row_index(), the one row accessor, recording
 * memory-address-alias for the node's even chip, node_chip, where lines
 * above the memory's size are set in a cycle that reads or writes memory,
 * since its access rests on the memory ignoring them.
 */
uint32_t		 array_step_node_row(array_step_t *step,
			    uint32_t node_chip, uint32_t lines);

/*
 * The partition group of a section the bundle clocks, as the bundle names
 * it (the lowest clocked section of the group); for a section the bundle
 * does not clock, CM2_ARRAY_MAX_SECTIONS. For the cube-wire part's
 * resolution, which joins a wire only between clocked sections of one
 * group.
 */
uint32_t		 array_step_section_group(const array_step_t *step,
			    uint32_t section);

/*
 * The range's section's router-pending field before the step: the driver
 * keeps it per section from bundle fields alone, as it keeps ALU-SUM, so
 * a node-local caller may read it.
 */
uint8_t			 array_step_router_pending(const array_step_t *step);

/*
 * The blocks of section `section` of a machine of `processors`
 * processors in `sections` sections: the array's one definition of a
 * section's range (array_section_range()), which a part sizes its own
 * storage by. A machine of several sections has sections of whole
 * blocks; a machine of one section smaller than a block holds one
 * partial block.
 */
array_range_t		 array_section_blocks(uint32_t processors,
			    uint32_t sections, uint32_t section);

/*
 * Whether cm2_array_create() accepts the parameters, without creating
 * anything (array.c); the one definition of what it accepts. A part's
 * creator checks the parameters with it before sizing itself from them.
 */
cm2_status_t		 array_validate_params(const cm2_array_params_t *params,
			    cm2_error_t *error);

/*
 * The part of array_validate_params() that reads a part's state alone:
 * whether a machine may have part in state, hooks aside. The test-program
 * parser asks it for the states a machine line names.
 */
cm2_status_t		 array_check_part_state(cm2_array_part_t part,
			    cm2_array_part_state_t state, cm2_error_t *error);

/*
 * The router's RUG registers, bit r for register r: 0, 2, 3-14 (the
 * dimension registers), 15-16 (the cell addresses), 20, 23, 24, 25 and 28.
 * The RUG map (rug.c) and the router's register table (router.c) are each
 * checked against it when they compile.
 */
#define ARRAY_ROUTER_REGISTERS						\
	(UINT32_C(1) << 0 | UINT32_C(1) << 2 |				\
	    UINT32_C(0x1fff8) /* 3-16 */ |				\
	    UINT32_C(1) << 20 | UINT32_C(1) << 23 | UINT32_C(1) << 24 | \
	    UINT32_C(1) << 25 | UINT32_C(1) << 28)

/* Whether RUG register reg, below 32, is the router's by the RUG map. */
bool			 array_rug_is_router(uint32_t reg);
/*
 * Whether cycle fields make a router action, a ROUTE or a RUG write (W-A
 * or W-C) of a router register: the one definition the router's decode and
 * the section's pending field share, whether or not the router is modeled.
 */
bool			 array_router_action(const cm2_cycle_fields_t *fields);

/*
 * SPRINT's RAS/CAS register for an address under its memory-size setting,
 * bits 8:7 of its configuration register: the one rearrangement, which the
 * array's memory_sprint_lines() wires to MADDR's lines. False for the
 * reserved setting 3.
 */
bool			 memory_sprint_ras_cas(uint32_t setting,
			    uint32_t address, uint32_t *ras_cas);

/*
 * The MADDR lines a SPRINT chip's RAS/CAS value reaches through the
 * boards' wiring (array_board_wiring), which array_step_node_row() turns
 * into a row.
 */
uint32_t		 memory_ras_cas_lines(uint32_t ras_cas);

/*
 * The half of the data lanes a ROUTE's chips drive with the router's
 * output, the half its odd bit does not name: ARRAY_BUS_LO with odd 1,
 * ARRAY_BUS_HI with odd 0.
 */
array_bus_t		 array_route_output_half(const array_cycle_t *cycle);

/*
 * The chips' one way to read a part's value: calls the part's value hook
 * for chip, a chip of the caller's section. action is the calling action,
 * which must be one of the section's actions and name the part in its
 * value_parts. With the part unmodeled it raises part-unmodeled on the
 * chip through action and returns 0.
 */
uint16_t		 array_step_part_value(array_step_t *step,
			    const array_action_t *action,
			    cm2_array_part_t part, array_part_value_t what,
			    uint32_t chip, uint32_t arg);

/*
 * The chips' entry of the resolved cube pins, in a latching bundle after
 * the pins resolved; a step function of the chips' engine.
 */
array_cube_pins_t	 array_step_cube_pins(array_step_t *step,
			    uint32_t chip);

/*
 * Raise a stop. action must be one of the raising section's actions (an
 * entry its cycle or its selection selected, or an acting part's
 * declaration) and must list reason; chip is the raising chip or
 * CM2_ARRAY_NO_CHIP. The step keeps the least stop by precedence.
 */
void	array_raise(array_step_t *step, const array_action_t *action,
	    array_stop_reason_t reason, uint32_t chip);

/*
 * Raise an error code on a chip. action must list the code, and a memory
 * check code (2, 3 or 4) and the part code also need the bundle's
 * may_raise_error mark. A chip's code enters its error codes; the part
 * code joins the error line of the chip's half directly. Returns whether
 * the code was accepted.
 */
bool	array_raise_error(array_step_t *step, const array_action_t *action,
	    array_error_code_t code, uint32_t chip);

/*
 * Assert the late global line of the half that holds chip, for an acting
 * part's action that declares late_global, in the step's section; the
 * global sample takes it three cycles later, one after the chips' global
 * lines. Anything else fails the array.
 */
void	array_part_late_global(array_step_t *step,
	    const array_action_t *action, uint32_t chip);

/*
 * Record an inference; in strict mode, raise strict-inference naming it
 * instead. chip names the chip whose state or selection exercises it, or
 * CM2_ARRAY_NO_CHIP when the decoded cycle alone decides it.
 */
void	array_record(array_step_t *step, cm2_inference_t inference,
	    uint32_t chip);

/*
 * Record what a selection's outcome rests on: chip-select-decode for a
 * chip or a board, chip-select-unmatched for nothing, and with either
 * chip-select-same-word when same_word, the section's chip select having
 * been its own word's load. The only recorder of the three, so the
 * outcome and the same-word reading go together. chip as for
 * array_record().
 */
void	array_record_selection(array_step_t *step, array_select_kind_t kind,
	    bool same_word, uint32_t chip);

/*
 * Whether the step's section's chip select was its own word's load: the
 * chip-select bit of the section's provenance, which a READ and a status
 * read pass to array_record_selection().
 */
bool	array_step_selection_same_word(const array_step_t *step);

/*
 * The funnel to a part's state between bundles: calls the part's settle
 * hook, when it has one, with every section's count of clocked bundles,
 * then gives the part's self for reading. Every reader of a part's
 * canonical state takes the part from here, so none sees a representation
 * that lags it. array_part_settled() returns NULL for a part that is not
 * modeled; called during a step, it fails the step, which the step then
 * discards instead of committing, and the array fails;
 * array_part_settled_at() is the same for a part's own readers outside the
 * array, failing with CM2_ERR_INVALID for a stale view or a part that is
 * not modeled.
 */
const void	*array_part_settled(cm2_array_t *array, cm2_array_part_t part);
cm2_status_t	 array_part_settled_at(const cm2_array_view_t *view,
		    cm2_array_part_t part, const void **selfp,
		    cm2_error_t *error);

/* Fail the array with CM2_ERR_INTERNAL: a check of the step failed. */
void	array_fail(array_step_t *step, const char *format, ...)
	    CM2_PRINTFLIKE(2, 3);

#endif /* CM2_ARRAY_PART_H */

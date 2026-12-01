/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The SPRINT part: the owning file of its state schema's private root
 * (src/sprint/state.schema), its storage, the step's hooks, the commit and
 * the settling. The words themselves run in sprint_xfer.c, decode in
 * sprint_decode.c.
 *
 * Every node's fields live in block-major arrays (sprint_nodes_t); each
 * block keeps its written bits and a copy of its section's control state,
 * equal in every block of the section. A step runs in two phases inside
 * the part: the receive reads the state before the step through a
 * read-only view and writes only effects, values per node into the effect
 * buffer, and the next control state, both kept in the range's first
 * block; commit applies them; discard drops them. The one write the
 * receive makes in place is settling, which changes no canonical value.
 *
 * The part keeps time by its section's count of clocked bundles c
 * (array_step_section_clock()). An address formed at c lands in RAS/CAS
 * at the end of c + 1; settling to c lands the address due by c - 1.
 * The canonical state between bundles c - 1 and c is the state settled
 * to c, which every reader takes from the array's funnel,
 * array_part_settled(), through the settle hook.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "array/array_types.h"
#include "array/part.h"
#include "core/internal.h"
#include "core/schema.h"
#include "fpu/fpu.h"
#include "fpu/fpu_state.h"
#include "sprint/sprint.h"
#include "sprint/sprint_impl.h"
#include "sprint/sprint_state_gen.h"

#include "sprint/sprint_state_gen.inc"

static void	reset_to_power_up(sprint_t *sprint);
static void	sizes_of(uint32_t processors, uint32_t *nodes,
		    uint32_t *blocks);
static cm2_status_t	settled_part(const cm2_array_view_t *view,
		    const sprint_t **sprintp, cm2_error_t *error);

_Static_assert(sizeof(((wtl3132_node_t *)0)->operand) /
    sizeof(uint32_t) == FPU_BANKS * FPU_OPERANDS,
    "a WTL3132 node holds every operand bank's operands");

/* The memory lanes of a chip's two halves of the data bus. */
#define LANES_LO		UINT16_C(0x00ff)
#define LANES_HI		UINT16_C(0xff00)

/* --- Sizes and indices ------------------------------------------------ */

/* The nodes of a range: those of its blocks the machine has. */
static void
range_nodes(const sprint_t *sprint, array_range_t range, uint32_t *first,
    uint32_t *end)
{
	uint32_t nodes = sprint->config_storage.nodes;
	uint64_t range_first = (uint64_t)range.first_block * SPRINT_BLOCK_NODES;
	uint64_t range_end = (uint64_t)range.end_block * SPRINT_BLOCK_NODES;

	*first = (uint32_t)(range_first < nodes ? range_first : nodes);
	*end = (uint32_t)(range_end < nodes ? range_end : nodes);
}

/* The blocks of a section, by the array's one definition. */
static array_range_t
section_range(const sprint_t *sprint, uint32_t section)
{
	const sprint_config_t *config = &sprint->config_storage;

	return (array_section_blocks(config->nodes * 32, config->sections,
	    section));
}

/* The part's storage as the files beside this one change it. */
static sprint_store_t
store_of(sprint_t *sprint)
{
	sprint_store_t store;

	store.config = &sprint->config_storage;
	store.nodes = &sprint->node_arrays;
	store.blocks = sprint->block_storage;
	store.armed = sprint->armed;
	return (store);
}

/*
 * Where each SPRINT field of the schema's node owner keeps its node
 * array, from SPRINT_NODE_ARRAYS: the offset of its pointer in
 * sprint_nodes_t and the size of one element, which sprint_create()
 * checks against the schema's field table. The FPU models' two owners
 * have none in this build.
 */
typedef struct node_array {
	bool	present;
	size_t	pointer_offset;
	size_t	element_size;
} node_array_t;

#define NODE_ARRAY(field, name, type)					\
	[SPRINT_NODE_FIELD_##field] = { true,				\
	    offsetof(sprint_nodes_t, name), sizeof(type) },
static const node_array_t node_arrays[SPRINT_NODE_FIELD_COUNT] = {
	SPRINT_NODE_ARRAYS(NODE_ARRAY)
};
#undef NODE_ARRAY

#define COUNT_ONE(field, name, type)	+ 1
enum { SPRINT_NODE_ARRAY_COUNT = 0 SPRINT_NODE_ARRAYS(COUNT_ONE) };
#undef COUNT_ONE

/*
 * The list names each field once (a repeated index does not compile) and
 * every field but the FPU models' two owners.
 */
_Static_assert(SPRINT_NODE_ARRAY_COUNT == SPRINT_NODE_FIELD_COUNT - 2,
    "SPRINT_NODE_ARRAYS names every SPRINT field of the node owner");

/*
 * The node arrays are allocated from the schema's element counts, but
 * the transfers index them by these constants, so a count the schema
 * changes must change them too.
 */
#define NODE_ELEMENTS(name)	CM2_NITEMS(((sprint_node_t *)0)->name)
_Static_assert(NODE_ELEMENTS(ptr) == SPRINT_TRANSPOSERS,
    "a node holds a pointer per transposer");
_Static_assert(NODE_ELEMENTS(rows) == SPRINT_TRANSPOSERS * SPRINT_ROWS,
    "a node holds every row of every transposer");
_Static_assert(NODE_ELEMENTS(slices) == SPRINT_SLICES,
    "a node holds every status slice");
#undef NODE_ELEMENTS

/* Where field f's node array's pointer lies in nodes. */
static void **
node_array_pointer(sprint_nodes_t *nodes, uint32_t f)
{
	return ((void **)(void *)((uint8_t *)nodes +
	    node_arrays[f].pointer_offset));
}

/* Element k of node n in field f's node array. */
static uint8_t *
node_element_mut(sprint_nodes_t *nodes, uint32_t f, uint32_t n, uint32_t k)
{
	uint8_t *array = *node_array_pointer(nodes, f);

	return (array + (size_t)sprint_at(n, sprint_node_fields[f].count, k) *
	    node_arrays[f].element_size);
}

static const uint8_t *
node_element(const sprint_nodes_t *nodes, uint32_t f, uint32_t n,
    uint32_t k)
{
	return (node_element_mut((sprint_nodes_t *)(uintptr_t)nodes, f, n,
	    k));
}

/* --- The pipeline and settling ---------------------------------------- */

/*
 * Land the range's address in flight in RAS/CAS: in every node of the
 * range RAS/CAS takes the address and its flags, with landed_flags
 * added, and the pipeline empties, and the landing loads the RAS/CAS
 * class whole in every block of the range. The caller clears the
 * control state's clock.
 */
static void
land_address(sprint_t *sprint, array_range_t range, uint8_t landed_flags)
{
	sprint_nodes_t *nodes = &sprint->node_arrays;
	uint32_t first, end;

	range_nodes(sprint, range, &first, &end);
	for (uint32_t n = first; n < end; n++) {
		nodes->ras_cas[n] = nodes->ia_addr[n];
		nodes->ras_cas_flags[n] = nodes->ia_flags[n] | landed_flags;
		nodes->ia_addr[n] = 0;
		nodes->ia_flags[n] = 0;
	}
	for (uint32_t b = range.first_block; b < range.end_block; b++)
		sprint_set_written(sprint->block_storage, b,
		    SPRINT_CLASS_RAS_CAS);
}

/*
 * The FPU model's view of a range: the range's nodes, the control state of
 * its first block, and for a receive the next control state, the load
 * list, the step and the action.
 */
static fpu_range_t
fpu_range_of(sprint_t *sprint, array_range_t range, fpu_control_t *control)
{
	fpu_range_t fr;
	uint32_t first, end;

	bzero(&fr, sizeof(fr));
	range_nodes(sprint, range, &first, &end);
	fr.config = &sprint->fpu_config;
	fr.nodes = sprint->fpu_nodes;
	fr.first = first;
	fr.count = end - first;
	fr.control = control;
	return (fr);
}

/*
 * Bring a range forward to clock c: land the address in flight if it is
 * due by c - 1, settle the FPU model to c, and set the settled clock, in
 * the range's nodes and in every block of the range together. Addresses
 * and FPU stages touch disjoint state, so their order does not matter.
 * Settling never moves the range back: a clock at or below the settled one
 * changes nothing, and the receive refuses a word whose clock lies behind
 * it. Changes no canonical value, records nothing, and does nothing the
 * second time.
 *
 * Outside a step the pipeline holds at most one address, which the
 * control state's ia_clock names (sprint_commit()), so there is no
 * order of landings to keep.
 */
static void
settle_range(sprint_t *sprint, array_range_t range, uint64_t clock)
{
	sprint_control_t control = sprint->control_storage[range.first_block];

	if (clock <= control.settled)
		return;
	if (control.ia_clock != 0 && control.ia_clock < clock) {
		land_address(sprint, range, 0);
		control.ia_clock = 0;
	}
	if (sprint->fpu_config.type != CM2_FPU_NONE) {
		fpu_range_t fr = fpu_range_of(sprint, range, &control.fpu);

		fpu_settle(&fr, clock);
	}
	control.settled = clock;
	for (uint32_t b = range.first_block; b < range.end_block; b++)
		sprint->control_storage[b] = control;
}

/* The settle hook: every section to its count of clocked bundles. */
static void
sprint_settle(void *self, const uint64_t *clocks)
{
	sprint_t *sprint = self;

	for (uint32_t s = 0; s < sprint->config_storage.sections; s++)
		settle_range(sprint, section_range(sprint, s), clocks[s]);
}

/* --- The step's hooks ------------------------------------------------- */

/*
 * Require the range, settled, to be where a word at the section clock c
 * finds it after the words before: settled to c, with no address in flight
 * or the one the word before formed, landing at the end of c. Only a
 * section clock that went back, behind work the part settled or formed,
 * can break that, and the array refuses a restore that would. Otherwise
 * fail the array, rather than build on the state, and return false.
 */
static bool
require_time_forward(const sprint_receive_t *r)
{
	if (r->control.settled == r->clock && (r->control.ia_clock == 0 ||
	    r->control.ia_clock == r->clock))
		return (true);
	array_fail(r->step, "sprint: a word at section clock %llu finds its "
	    "range settled to %llu with an address landing at %llu: the "
	    "section's clock went back", (unsigned long long)r->clock,
	    (unsigned long long)r->control.settled,
	    (unsigned long long)r->control.ia_clock);
	return (false);
}

/* Whether the word forms an address, which enters the pipeline. */
static bool
forms_address(const sprint_pending_t *pending)
{
	for (uint32_t k = 0; k < pending->count; k++) {
		if (pending->effect[k].kind == SPRINT_EFFECT_FORMED)
			return (true);
	}
	return (false);
}

/*
 * The FPU's outputs in word c, before SPRINT's operation: each node's
 * float-bus drive, if a store's word is due, and its status lines as they
 * stand at the end of c - 1, into the work's scratch. A read-only view of
 * the settled control.
 */
static void
fpu_outputs(sprint_t *sprint, sprint_receive_t *r)
{
	fpu_range_t outputs = fpu_range_of(sprint, r->range, &r->control.fpu);

	r->fpu_drives = fpu_bus_drive(&outputs, r->clock,
	    &sprint->work.fpu_drive[r->first]);
	r->fpu_lines_facts = fpu_status_lines(&outputs, r->clock,
	    &sprint->work.fpu_lines[r->first]);
}

/*
 * The FPU word in word c, after SPRINT's operation: the model latches the
 * fields, decides or issues, and writes its next control state into
 * next's, its loads into the pending load list, and its records and stops
 * through the step, on the bus word sprint_float_bus() formed and its
 * source.
 */
static void
fpu_receive_word(sprint_t *sprint, sprint_receive_t *r,
    sprint_control_t *next)
{
	fpu_range_t receive = fpu_range_of(sprint, r->range, &r->control.fpu);

	receive.next = &next->fpu;
	receive.loads = &r->pending->fpu_loads;
	receive.step = r->step;
	receive.action = r->action;
	fpu_word(&receive, &r->cycle.fp, r->clock,
	    &sprint->work.float_bus[r->first], r->float_source);
}

/*
 * The receive of word c, in five stages:
 * 1. settle the range to c: addresses due land, the FPU's results due
 *    before c apply;
 * 2. the FPU's outputs as they stand at the end of c - 1 (fpu_outputs()),
 *    which SPRINT's word reads: an FB write latches the bus the FPU
 *    drives and a capture takes its status lines;
 * 3. the float bus of word c (sprint_float_bus()): SPRINT's FB read, the
 *    FPU's drive or neither, and who drove it;
 * 4. SPRINT's word on the range's view (sprint_xfer.c), which computes
 *    the effects from the state before the step, raises the outputs and
 *    records what the results rest on;
 * 5. the next control state, with the FPU word (fpu_receive_word()),
 *    which comes after SPRINT's word because it receives the bus word
 *    stage 3 formed, so an fload takes what SPRINT's FB read drives.
 * On a machine without FPUs stages 2 and 5's FPU word do nothing: no FPU
 * drives the bus, the lines read 0 and the fields act on nothing.
 */
static void
sprint_receive(void *self, array_step_t *step, array_range_t range)
{
	sprint_t *sprint = self;
	const array_part_cycle_t *slot =
	    &array_step_cycle(step)->parts.slot[CM2_ARRAY_PART_SPRINT];
	sprint_nodes_view_t view = sprint_nodes_view(&sprint->node_arrays);
	bool fpus = sprint->fpu_config.type != CM2_FPU_NONE;
	sprint_control_t *next;
	sprint_receive_t r;
	uint8_t facts;

	bzero(&r, sizeof(r));
	r.config = &sprint->config_storage;
	r.nodes = &view;
	r.blocks = sprint->block_storage;
	r.work = &sprint->work;
	r.step = step;
	r.action = &slot->action;
	r.range = range;
	r.clock = array_step_section_clock(step);
	sprint_cycle_unpack(slot, &r.cycle);
	range_nodes(sprint, range, &r.first, &r.end);

	settle_range(sprint, range, r.clock);
	r.control = sprint->control_storage[range.first_block];
	if (!require_time_forward(&r))
		return;
	r.last_facts = r.control.last_word == r.clock && r.clock > 0 ?
	    r.control.last_facts : 0;
	r.pending = &sprint->work.pending[range.first_block];
	r.pending->valid = true;
	r.pending->count = 0;
	r.pending->fpu_loads.nloads = 0;
	if (fpus)
		fpu_outputs(sprint, &r);
	sprint_float_bus(&r);
	sprint_receive_word(&r, &facts);

	next = &r.pending->next;
	*next = r.control;
	if (fpus)
		fpu_receive_word(sprint, &r, next);
	if (r.cycle.op != SPRINT_OP_NOP) {
		next->last_word = r.clock + 1;
		next->last_facts = facts;
	}
	if (r.cycle.op == SPRINT_OP_SOP && r.cycle.u.sop.sb_write)
		next->captured = true;

	/*
	 * The pipeline after the word: the address in flight, formed by
	 * the word before, lands at the end of this one, and the address
	 * this word forms, if any, takes its place, landing at the end of
	 * the next.
	 */
	r.pending->land = r.control.ia_clock != 0 &&
	    r.control.ia_clock == r.clock;
	next->ia_clock = forms_address(r.pending) ? r.clock + 1 : 0;
}

/*
 * The rows hook, for an ISOP at clock c: each node of the range reaches
 * memory at the row its RAS/CAS value addresses through the boards' wiring
 * and the row accessor, selected or not [VAS87 p. 13]. The array settles
 * the part before the step, so RAS/CAS holds the value landed by the end
 * of c - 1.
 */
static void
sprint_rows(const void *self, array_step_t *step, array_range_t range,
    uint32_t *rows)
{
	const sprint_t *sprint = self;
	uint32_t first, end;

	range_nodes(sprint, range, &first, &end);
	for (uint32_t n = first; n < end; n++)
		rows[n - first] = array_step_node_row(step, 2 * n,
		    memory_ras_cas_lines(sprint->node_arrays.ras_cas[n]));
}

/*
 * The drive hook: bits 15:0 of each node's word to chip 2n and bits
 * 31:16 to chip 2n + 1, on the data lanes of the bus. The array derives
 * the check lanes (ecc_check_lanes), so the hook drives no check lane.
 */
static void
sprint_drive(const void *self, const array_step_t *step, array_bus_t bus,
    array_range_t range, array_part_drive_t *mine)
{
	const sprint_t *sprint = self;
	const array_part_cycle_t *slot =
	    &array_step_cycle(step)->parts.slot[CM2_ARRAY_PART_SPRINT];
	uint16_t lanes = bus == ARRAY_BUS_LO ? LANES_LO : LANES_HI;
	sprint_nodes_view_t view;
	sprint_cycle_t cycle;
	uint32_t first, end;

	if (bus != ARRAY_BUS_LO && bus != ARRAY_BUS_HI)
		return;
	sprint_cycle_unpack(slot, &cycle);
	if (!sprint_drives_lanes(&cycle))
		return;
	view = sprint_nodes_view(&sprint->node_arrays);
	range_nodes(sprint, range, &first, &end);
	for (uint32_t n = first; n < end; n++) {
		uint32_t word = sprint_drive_word(&view, &cycle, n);

		mine->value[2 * n] = (uint16_t)word;
		mine->driven[2 * n] = lanes;
		mine->value[2 * n + 1] = (uint16_t)(word >> 16);
		mine->driven[2 * n + 1] = lanes;
	}
}

/*
 * The issue hook: with sprint-narrow-marks, the part error
 * survives where it can fire. It is kept when the action or a queued
 * bundle writes the enables, or when some block of the section arms a
 * condition whose detector can fire in the cycle: a load check where the
 * word loads lanes the array says may fail their check, a VP error in an
 * ISOP, a floating-point exception in a capture on a machine with FPUs.
 */
static uint8_t
sprint_issue(const void *self, const array_part_cycle_t *slot,
    uint32_t section, const array_issue_facts_t *facts)
{
	const sprint_t *sprint = self;
	const uint8_t part_code = ARRAY_ERROR_BIT(ARRAY_ERROR_PART);
	uint8_t errors = slot->action.errors, can_fire = 0;
	array_range_t range;
	sprint_cycle_t cycle;

	if ((errors & part_code) == 0 ||
	    !cm2_fastpath_enabled(sprint->config_storage.fastpaths,
	    CM2_FASTPATH_SPRINT_NARROW_MARKS))
		return (errors);
	if (slot->action.arms || facts->queued_arming)
		return (errors);
	sprint_cycle_unpack(slot, &cycle);
	if (sprint_loads_lanes(&cycle) && facts->lanes_may_fail_check)
		can_fire |= SPRINT_ARMED_SBE | SPRINT_ARMED_DBE;
	if (cycle.op == SPRINT_OP_ISOP)
		can_fire |= SPRINT_ARMED_VP;
	if (cycle.op == SPRINT_OP_SOP && cycle.u.sop.sb_write &&
	    sprint->config_storage.fpu != CM2_FPU_NONE)
		can_fire |= SPRINT_ARMED_FE;
	range = section_range(sprint, section);
	for (uint32_t b = range.first_block; b < range.end_block; b++) {
		if ((sprint->armed[b] & can_fire) != 0)
			return (errors);
	}
	return ((uint8_t)(errors & ~part_code));
}

/* Apply one device or register effect to node n. */
static void
apply_write(const sprint_store_t *store, const sprint_effect_t *effect,
    uint32_t n, uint32_t value)
{
	sprint_nodes_t *nodes = store->nodes;
	uint32_t p;

	switch ((sprint_effect_kind_t)effect->kind) {
	case SPRINT_EFFECT_BYPASS:
		nodes->bypass[n] = value;
		return;
	case SPRINT_EFFECT_CONDITION:
		nodes->condition[n] = value;
		return;
	case SPRINT_EFFECT_ROW:
		p = sprint_pointer(nodes->ptr, n, effect->arg);
		nodes->rows[sprint_row_at(n, effect->arg, p)] = value;
		return;
	case SPRINT_EFFECT_SLICE:
		p = nodes->status_ptr[n];
		if (p < SPRINT_SLICES)
			nodes->slices[sprint_at(n, SPRINT_SLICES, p)] = value;
		return;
	case SPRINT_EFFECT_CAPTURE:
		p = nodes->status_ptr[n];
		for (uint32_t j = 0; j < SPRINT_SLICES; j++) {
			uint32_t *slice = &nodes->slices[sprint_at(n,
			    SPRINT_SLICES, j)];

			*slice = (*slice & ~(UINT32_C(1) << p)) |
			    (value >> j & 1) << p;
		}
		return;
	case SPRINT_EFFECT_STATUS:
		nodes->status[n] = value;
		return;
	case SPRINT_EFFECT_REGISTER:
		sprint_store_register(store, n, effect->arg, value);
		return;
	case SPRINT_EFFECT_POINTER:
	case SPRINT_EFFECT_FORMED:
		break;
	}
	cm2_fatal("sprint: effect %d is no write", effect->kind);
}

/* A pointer control on one pointer: post-add mod 32, post-clear. */
static uint8_t
moved(uint8_t pointer, sprint_pc_t pc)
{
	switch (pc) {
	case SPRINT_PC_POST_ADD:
		return ((uint8_t)((pointer + 1) & 0x1f));
	case SPRINT_PC_POST_CLEAR:
		return (0);
	case SPRINT_PC_NOP:
	default:
		return (pointer);
	}
}

/*
 * The commit's passes: every device and register write at the pointers
 * before the step, then the pointer moves, then the pipeline.
 */
typedef enum commit_pass {
	COMMIT_WRITES,
	COMMIT_POINTERS,
	COMMIT_PIPELINE
} commit_pass_t;

/* The pass of commit that applies an effect. */
static commit_pass_t
effect_pass(const sprint_effect_t *effect)
{
	switch ((sprint_effect_kind_t)effect->kind) {
	case SPRINT_EFFECT_BYPASS:
	case SPRINT_EFFECT_CONDITION:
	case SPRINT_EFFECT_ROW:
	case SPRINT_EFFECT_SLICE:
	case SPRINT_EFFECT_CAPTURE:
	case SPRINT_EFFECT_STATUS:
	case SPRINT_EFFECT_REGISTER:
		return (COMMIT_WRITES);
	case SPRINT_EFFECT_POINTER:
		return (COMMIT_POINTERS);
	case SPRINT_EFFECT_FORMED:
		return (COMMIT_PIPELINE);
	}
	cm2_fatal("sprint: effect %d", effect->kind);
}

/* Move node n's pointer that a pointer effect names by its control. */
static void
apply_pointer_move(sprint_nodes_t *nodes, const sprint_effect_t *effect,
    uint32_t n)
{
	uint8_t *pointer = effect->arg == SPRINT_POINTER_STATUS ?
	    &nodes->status_ptr[n] :
	    &nodes->ptr[sprint_at(n, SPRINT_TRANSPOSERS, effect->arg)];

	*pointer = moved(*pointer, (sprint_pc_t)effect->pc);
}

/*
 * The nodes an effect acts in: NULL for every node, or the work's
 * selected[] for an effect marked selected_only, which acts only where
 * an ISOP selects the node.
 */
static const bool *
acting_nodes(const sprint_t *sprint, const sprint_effect_t *effect)
{
	return (effect->selected_only ? sprint->work.selected : NULL);
}

/*
 * Whether an effect acting in the nodes `only` names (acting_nodes()) acts
 * in every node of block b, so that it loads whole every class it writes
 * there.
 */
static bool
acts_in_block(const sprint_t *sprint, const bool *only, uint32_t b)
{
	uint32_t first = b * SPRINT_BLOCK_NODES;
	uint32_t end = first + SPRINT_BLOCK_NODES;

	if (only == NULL)
		return (true);
	if (end > sprint->config_storage.nodes)
		end = sprint->config_storage.nodes;
	for (uint32_t n = first; n < end; n++) {
		if (!only[n])
			return (false);
	}
	return (true);
}

/*
 * Commit's first pass: each device and register write, its written bits
 * first, as effect_written() requires, then its value in every node it
 * acts in.
 */
static void
commit_writes(sprint_t *sprint, const sprint_pending_t *pending,
    array_range_t range, uint32_t first, uint32_t end)
{
	sprint_store_t store = store_of(sprint);

	for (uint32_t k = 0; k < pending->count; k++) {
		const sprint_effect_t *effect = &pending->effect[k];
		const bool *only = acting_nodes(sprint, effect);

		if (effect_pass(effect) != COMMIT_WRITES)
			continue;
		for (uint32_t b = range.first_block; b < range.end_block; b++) {
			if (acts_in_block(sprint, only, b))
				sprint_effect_written(&store, effect, b);
		}
		for (uint32_t n = first; n < end; n++) {
			if (only == NULL || only[n])
				apply_write(&store, effect, n,
				    *sprint_value_slot(&sprint->work, k, n));
		}
	}
}

/* Commit's second pass: each pointer control, after every write. */
static void
commit_pointer_moves(sprint_t *sprint, const sprint_pending_t *pending,
    array_range_t range, uint32_t first, uint32_t end)
{
	sprint_store_t store = store_of(sprint);

	for (uint32_t k = 0; k < pending->count; k++) {
		const sprint_effect_t *effect = &pending->effect[k];
		const bool *only = acting_nodes(sprint, effect);

		if (effect_pass(effect) != COMMIT_POINTERS)
			continue;
		for (uint32_t b = range.first_block; b < range.end_block; b++) {
			if (acts_in_block(sprint, only, b))
				sprint_effect_written(&store, effect, b);
		}
		for (uint32_t n = first; n < end; n++) {
			if (only == NULL || only[n])
				apply_pointer_move(&sprint->node_arrays, effect,
				    n);
		}
	}
}

/* Whether the word writes register reg. */
static bool
writes_register(const sprint_pending_t *pending, uint32_t reg)
{
	for (uint32_t k = 0; k < pending->count; k++) {
		if (pending->effect[k].kind == SPRINT_EFFECT_REGISTER &&
		    pending->effect[k].arg == reg)
			return (true);
	}
	return (false);
}

/*
 * Commit's last pass, the pipeline: the address due at the end of the word
 * lands, after the word's writes, so over a register-7 write, which no
 * source orders against it (inference sprint-ras-cas-order): the landed
 * address then carries SPRINT_RAS_CAS_OVER_WRITE, so a word that uses it
 * records the entry. Then the word's own address, value as the receive
 * packs it, enters the emptied pipeline in the nodes the effect acts in,
 * every node for the offset and FB reads that form addresses.
 */
static void
commit_pipeline(sprint_t *sprint, const sprint_pending_t *pending,
    array_range_t range, uint32_t first, uint32_t end)
{
	sprint_nodes_t *nodes = &sprint->node_arrays;

	if (pending->land)
		land_address(sprint, range, writes_register(pending,
		    SPRINT_REG_RAS_CAS) ? SPRINT_RAS_CAS_OVER_WRITE : 0);
	for (uint32_t k = 0; k < pending->count; k++) {
		const bool *only = acting_nodes(sprint, &pending->effect[k]);

		if (effect_pass(&pending->effect[k]) != COMMIT_PIPELINE)
			continue;
		for (uint32_t n = first; n < end; n++) {
			uint32_t value = *sprint_value_slot(&sprint->work, k,
			    n);

			if (only != NULL && !only[n])
				continue;
			nodes->ia_addr[n] = value & SPRINT_ADDRESS_MASK;
			nodes->ia_flags[n] =
			    (uint8_t)(value >> SPRINT_IA_FLAGS_SHIFT);
		}
	}
}

/*
 * Commit: apply the range's effects in the order of commit_pass_t and
 * the FPU model's loads, then install the next control state in every
 * block of the range.
 */
static void
sprint_commit(void *self, array_range_t range)
{
	sprint_t *sprint = self;
	sprint_pending_t *pending = &sprint->work.pending[range.first_block];
	uint32_t first, end;

	if (!pending->valid)
		return;
	range_nodes(sprint, range, &first, &end);
	commit_writes(sprint, pending, range, first, end);
	commit_pointer_moves(sprint, pending, range, first, end);
	commit_pipeline(sprint, pending, range, first, end);
	if (sprint->fpu_config.type != CM2_FPU_NONE) {
		fpu_range_t fr = fpu_range_of(sprint, range, &pending->next.fpu);

		fr.loads = &pending->fpu_loads;
		fpu_commit(&fr, pending->next.settled);
	}
	for (uint32_t b = range.first_block; b < range.end_block; b++)
		sprint->control_storage[b] = pending->next;
	pending->valid = false;
}

static void
sprint_discard(void *self)
{
	sprint_t *sprint = self;

	for (uint32_t b = 0; b < sprint->config_storage.blocks; b++)
		sprint->work.pending[b].valid = false;
}

/* The part changes nothing in a bundle it does not act in. */
static bool
sprint_idle(const void *self CM2_UNUSED)
{
	return (true);
}

/* --- The schema's hooks ----------------------------------------------- */

static sprint_context_t
context_of(const sprint_t *sprint, const uint64_t *clocks)
{
	const sprint_config_t *config = &sprint->config_storage;
	sprint_context_t context;

	bzero(&context, sizeof(context));
	context.version = config->version;
	context.fpu = config->fpu;
	context.nodes = config->nodes;
	context.blocks = config->blocks;
	context.sections = config->sections;
	if (clocks != NULL) {
		for (uint32_t s = 0; s < config->sections; s++)
			context.clocks[s] = clocks[s];
	}
	return (context);
}

static uint32_t
sprint_live(const sprint_context_t *context, sprint_field_t field)
{
	switch (field) {
	case SPRINT_FIELD_CONTROL:
		return (context->sections);
	case SPRINT_FIELD_BLOCK:
		return (context->blocks);
	case SPRINT_FIELD_NODE:
		return (context->nodes);
	case SPRINT_FIELD_VERSION:
	case SPRINT_FIELD_FPU:
	case SPRINT_FIELD_NODES:
	case SPRINT_FIELD_SECTIONS:
		break;
	}
	cm2_fatal("sprint_live: field %d has no live attribute", (int)field);
}

/* The configured FPU model's owner has one element, the other none. */
uint32_t
sprint_node_live(const sprint_context_t *context, sprint_node_field_t field)
{
	if (field == SPRINT_NODE_FIELD_WTL3132)
		return (context->fpu == CM2_FPU_WTL3132 ? 1 : 0);
	if (field == SPRINT_NODE_FIELD_WTL3164)
		return (context->fpu == CM2_FPU_WTL3164 ? 1 : 0);
	cm2_fatal("sprint_node_live: field %d has no live attribute",
	    (int)field);
}

/* The set hooks write only during a restore. */
static void
require_restoring(const sprint_t *sprint, const char *hook)
{
	if (!sprint->restoring)
		cm2_fatal("%s: no restore is open", hook);
}

static void
sprint_get_version(const sprint_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = (uint64_t)state->config_storage.version;
}

static void
sprint_get_fpu(const sprint_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = (uint64_t)state->config_storage.fpu;
}

static void
sprint_get_nodes(const sprint_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = state->config_storage.nodes;
}

static void
sprint_get_sections(const sprint_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = state->config_storage.sections;
}

/* A section's control is its first block's; every block holds it (I4). */
static void
sprint_get_control(const sprint_t *state, uint32_t index,
    sprint_control_t *element)
{
	*element = state->control_storage[section_range(state,
	    index).first_block];
}

static void
sprint_set_control(sprint_t *state, uint32_t index,
    const sprint_control_t *element)
{
	array_range_t range = section_range(state, index);

	require_restoring(state, "sprint_set_control");
	for (uint32_t b = range.first_block; b < range.end_block; b++)
		state->control_storage[b] = *element;
}

static void
sprint_get_block(const sprint_t *state, uint32_t index,
    sprint_block_t *element)
{
	*element = state->block_storage[index];
}

static void
sprint_set_block(sprint_t *state, uint32_t index,
    const sprint_block_t *element)
{
	require_restoring(state, "sprint_set_block");
	state->block_storage[index] = *element;
}

/*
 * Node n's element, gathered from the node arrays at block n / 32 and lane
 * n mod 32, field by field of the schema's node owner, and its configured
 * FPU owner from the model's arrays under its section's control. A machine
 * without FPUs saves no FPU owner, whose elements are zero.
 */
static void
sprint_get_node(const sprint_t *state, uint32_t index,
    sprint_node_t *element)
{
	const fpu_control_t *control =
	    &state->control_storage[index / SPRINT_BLOCK_NODES].fpu;

	bzero(element, sizeof(*element));
	for (uint32_t f = 0; f < SPRINT_NODE_FIELD_COUNT; f++) {
		const cm2_schema_field_t *field = &sprint_node_fields[f];

		if (!node_arrays[f].present)
			continue;
		for (uint32_t k = 0; k < field->count; k++)
			bcopy(node_element(&state->node_arrays, f, index, k),
			    (uint8_t *)element + field->offset +
			    (size_t)k * field->size, field->size);
	}
	switch (state->config_storage.fpu) {
	case CM2_FPU_WTL3132:
		fpu_gather_w32(control, &state->fpu_nodes, index,
		    &element->wtl3132[0]);
		break;
	case CM2_FPU_WTL3164:
		fpu_gather_w64(control, &state->fpu_nodes, index,
		    &element->wtl3164[0]);
		break;
	case CM2_FPU_NONE:
		break;
	}
}

/*
 * Scatter node n's element back, during a restore only: every field
 * into its node array, but the configuration through its one writer,
 * which keeps the block's arming summary, and the configured FPU owner
 * into the model's arrays.
 */
static void
sprint_set_node(sprint_t *state, uint32_t index,
    const sprint_node_t *element)
{
	sprint_store_t store;

	require_restoring(state, "sprint_set_node");
	for (uint32_t f = 0; f < SPRINT_NODE_FIELD_COUNT; f++) {
		const cm2_schema_field_t *field = &sprint_node_fields[f];

		if (!node_arrays[f].present || f == SPRINT_NODE_FIELD_CONFIG)
			continue;
		for (uint32_t k = 0; k < field->count; k++)
			bcopy((const uint8_t *)element + field->offset +
			    (size_t)k * field->size,
			    node_element_mut(&state->node_arrays, f, index, k),
			    field->size);
	}
	store = store_of(state);
	sprint_store_config(&store, index, element->config);
	switch (state->config_storage.fpu) {
	case CM2_FPU_WTL3132:
		fpu_scatter_w32(&state->fpu_nodes, index, &element->wtl3132[0]);
		break;
	case CM2_FPU_WTL3164:
		fpu_scatter_w64(&state->fpu_nodes, index, &element->wtl3164[0]);
		break;
	case CM2_FPU_NONE:
		break;
	}
}

/*
 * Whether a written class is transposer D's, pointer D or one of its
 * rows, which version 1 has none of.
 */
static bool
class_of_transposer_d(uint32_t class)
{
	return (class == SPRINT_CLASS_POINTER + 3 ||
	    (class >= SPRINT_CLASS_ROW + 3 * SPRINT_ROWS &&
	    class < SPRINT_CLASS_ROW + 4 * SPRINT_ROWS));
}

/*
 * No written bit beyond SPRINT's classes, and on version 1 none of
 * transposer D's, which no load there can write.
 */
cm2_status_t
sprint_block_relations_hook(const sprint_block_t *state,
    const sprint_context_t *context, cm2_error_t *error)
{
	for (uint32_t i = 0; i < CM2_NITEMS(state->written); i++) {
		for (uint32_t bit = 0; bit < 64; bit++) {
			uint32_t class = 64 * i + bit;

			if ((state->written[i] >> bit & 1) == 0)
				continue;
			if (class >= SPRINT_CLASSES)
				return (cm2_schema_refuse(error, "written", i,
				    state->written[i], "sets bits beyond "
				    "SPRINT's 157 classes"));
			if (context->version == CM2_SPRINT_VERSION_1 &&
			    class_of_transposer_d(class))
				return (cm2_schema_refuse(error, "written", i,
				    state->written[i], "names a class of "
				    "transposer D on a SPRINT without one"));
		}
	}
	return (CM2_OK);
}

/*
 * A node holds no configuration a write would have stopped on, and
 * on version 1 nothing in transposer D: neither its pointer nor a row.
 */
cm2_status_t
sprint_node_relations_hook(const sprint_node_t *state,
    const sprint_context_t *context, cm2_error_t *error)
{
	if ((state->config & (SPRINT_CONFIG_FUNCTIONAL_TEST |
	    SPRINT_CONFIG_PARAMETRIC_TEST)) != 0)
		return (cm2_schema_refuse(error, "config", CM2_SCHEMA_SCALAR,
		    state->config, "sets a test mode, which no write leaves"));
	if ((state->config & SPRINT_CONFIG_MEMORY_MASK) >>
	    SPRINT_CONFIG_MEMORY_SHIFT == SPRINT_CONFIG_MEMORY_RESERVED)
		return (cm2_schema_refuse(error, "config", CM2_SCHEMA_SCALAR,
		    state->config, "sets the reserved memory size"));
	if (context->version != CM2_SPRINT_VERSION_1)
		return (CM2_OK);
	if (state->ptr[3] != 0)
		return (cm2_schema_refuse(error, "ptr", 3, state->ptr[3],
		    "is transposer D's on a SPRINT without one"));
	for (uint32_t r = 0; r < SPRINT_ROWS; r++) {
		uint32_t i = 3 * SPRINT_ROWS + r;

		if (state->rows[i] != 0)
			return (cm2_schema_refuse(error, "rows", i,
			    state->rows[i], "is a row of transposer D on a "
			    "SPRINT without one"));
	}
	return (CM2_OK);
}

/*
 * What the elements cannot check, against each section's count of
 * clocked bundles N: its control settled to N; no address in flight, or
 * one landing at N, and every node's pipeline empty when none is; the
 * clock after the last SPRINT word at most N, and that word's facts
 * only with a last word, and none of an MB write of transposer D on
 * version 1, which has none; the FPU's control zero on a machine without
 * FPUs, checked here; and the FPU's relations (fpu_check_state()).
 */
static cm2_status_t
sprint_relations_hook(const sprint_t *state, const sprint_context_t *context,
    cm2_error_t *error)
{
	const sprint_nodes_t *nodes = &state->node_arrays;
	sprint_control_t zero;
	cm2_schema_difference_t difference;
	cm2_status_t status;

	bzero(&zero, sizeof(zero));
	for (uint32_t s = 0; s < context->sections; s++) {
		array_range_t range = section_range(state, s);
		const sprint_control_t *control =
		    &state->control_storage[range.first_block];
		uint64_t clock = context->clocks[s];
		uint32_t first, end;

		if (control->settled != clock)
			return (cm2_schema_refuse(error, "control", s,
			    control->settled, "is settled to another clock "
			    "than its section's"));
		if (control->ia_clock != 0 && control->ia_clock != clock)
			return (cm2_schema_refuse(error, "control", s,
			    control->ia_clock, "holds an address in flight "
			    "that no run leaves at its section's clock"));
		if (control->last_word > clock)
			return (cm2_schema_refuse(error, "control", s,
			    control->last_word, "names a last SPRINT word "
			    "after its section's clock"));
		if (control->last_word == 0 && control->last_facts != 0)
			return (cm2_schema_refuse(error, "control", s,
			    control->last_facts, "holds the facts of a last "
			    "SPRINT word but names no such word"));
		if (context->version == CM2_SPRINT_VERSION_1 &&
		    (control->last_facts & SPRINT_LAST_MB_TD) != 0)
			return (cm2_schema_refuse(error, "control", s,
			    control->last_facts, "names an MB write of "
			    "transposer D on a SPRINT without one"));
		if (context->fpu == CM2_FPU_NONE &&
		    fpu_control_differs(&control->fpu, &zero.fpu, context,
		    CM2_SCHEMA_SAVED, &difference))
			return (cm2_schema_refuse(error, "control", s, 0,
			    "holds FPU control on a machine without FPUs"));
		range_nodes(state, range, &first, &end);
		status = fpu_check_state(&state->fpu_config, &control->fpu,
		    &state->fpu_nodes, first, end - first, clock, error);
		if (status != CM2_OK)
			return (status);
		if (control->ia_clock != 0)
			continue;
		for (uint32_t n = first; n < end; n++) {
			if (nodes->ia_addr[n] != 0 || nodes->ia_flags[n] != 0)
				return (cm2_schema_refuse(error, "node", n,
				    nodes->ia_addr[n], "holds an address its "
				    "section has not in flight"));
		}
	}
	return (CM2_OK);
}

/* --- The state hooks of the part interface ---------------------------- */

static bool
sprint_differs_hook(const void *self, const void *other,
    cm2_schema_difference_t *difference)
{
	const sprint_t *a = self, *b = other;
	sprint_context_t context = context_of(a, NULL);

	return (sprint_differs(a, b, &context, CM2_SCHEMA_COMPARED,
	    difference));
}

static void
sprint_encode_hook(const void *self, const cm2_schema_writer_t *out)
{
	const sprint_t *sprint = self;
	sprint_context_t context = context_of(sprint, NULL);

	sprint_encode(sprint, &context, out);
}

static cm2_status_t
sprint_restore_hook(void *self, const uint64_t *clocks, const uint8_t *bytes,
    size_t length, cm2_error_t *error)
{
	return (sprint_restore(self, clocks, bytes, length, error));
}

static size_t
sprint_max_bytes_hook(const void *self)
{
	return (sprint_saved_max_bytes(self));
}

cm2_status_t
sprint_save(const cm2_array_view_t *view, const cm2_schema_writer_t *writer,
    cm2_error_t *error)
{
	const sprint_t *sprint;
	sprint_context_t context;
	cm2_status_t status;

	status = settled_part(view, &sprint, error);
	if (status != CM2_OK)
		return (status);
	context = context_of(sprint, NULL);
	sprint_encode(sprint, &context, writer);
	return (CM2_OK);
}

size_t
sprint_saved_max_bytes(const sprint_t *sprint)
{
	sprint_context_t context = context_of(sprint, NULL);

	return (sprint_max_bytes(&context));
}

cm2_status_t
sprint_restore(sprint_t *sprint, const uint64_t *clocks,
    const uint8_t *bytes, size_t length, cm2_error_t *error)
{
	sprint_context_t context = context_of(sprint, clocks);
	cm2_schema_reader_t reader;
	cm2_status_t status;
	size_t longest;

	longest = sprint_max_bytes(&context);
	if (length > longest)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: a saved "
		    "form of %zu bytes, above its longest, %zu", length,
		    longest));
	reader.bytes = bytes;
	reader.length = length;
	reader.offset = 0;
	sprint->restoring = true;
	status = sprint_parse(sprint, &context, &reader, error);
	if (status == CM2_OK && reader.offset != length)
		status = cm2_error_set(error, CM2_ERR_INVALID, "sprint: %zu "
		    "bytes left over after its saved form",
		    length - reader.offset);
	if (status == CM2_OK)
		status = sprint_relations(sprint, &context, error);
	sprint->restoring = false;
	sprint_discard(sprint);
	return (status);
}

/* --- Readers ---------------------------------------------------------- */

/* The settled part of a view, for the readers. */
static cm2_status_t
settled_part(const cm2_array_view_t *view, const sprint_t **sprintp,
    cm2_error_t *error)
{
	const void *self;
	cm2_status_t status;

	status = array_part_settled_at(view, CM2_ARRAY_PART_SPRINT, &self,
	    error);
	if (status == CM2_OK)
		*sprintp = self;
	return (status);
}

cm2_status_t
sprint_transposer(const cm2_array_view_t *view, uint32_t node, uint32_t t,
    uint32_t rows[32], uint32_t *pointer, cm2_error_t *error)
{
	const sprint_t *sprint;
	sprint_nodes_view_t nodes;
	cm2_status_t status;

	status = settled_part(view, &sprint, error);
	if (status != CM2_OK)
		return (status);
	if (node >= sprint->config_storage.nodes)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: node %u "
		    "of a machine of %u", node, sprint->config_storage.nodes));
	if (t >= sprint_transposers(sprint->config_storage.version))
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: "
		    "transposer %u of a SPRINT of %u", t,
		    sprint_transposers(sprint->config_storage.version)));
	nodes = sprint_nodes_view(&sprint->node_arrays);
	sprint_gather_rows(&nodes, node, t, rows);
	*pointer = sprint_pointer(nodes.ptr, node, t);
	return (CM2_OK);
}

cm2_status_t
sprint_node_state(const cm2_array_view_t *view, uint32_t node,
    sprint_node_t *element, cm2_error_t *error)
{
	const sprint_t *sprint;
	cm2_status_t status;

	status = settled_part(view, &sprint, error);
	if (status != CM2_OK)
		return (status);
	if (node >= sprint->config_storage.nodes)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: node %u "
		    "of a machine of %u", node, sprint->config_storage.nodes));
	sprint_get_node(sprint, node, element);
	return (CM2_OK);
}

cm2_status_t
sprint_control_state(const cm2_array_view_t *view, uint32_t section,
    sprint_control_t *element, cm2_error_t *error)
{
	const sprint_t *sprint;
	cm2_status_t status;

	status = settled_part(view, &sprint, error);
	if (status != CM2_OK)
		return (status);
	if (section >= sprint->config_storage.sections)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: section "
		    "%u of a machine of %u", section,
		    sprint->config_storage.sections));
	sprint_get_control(sprint, section, element);
	return (CM2_OK);
}

cm2_status_t
sprint_block_state(const cm2_array_view_t *view, uint32_t block,
    sprint_block_t *element, cm2_error_t *error)
{
	const sprint_t *sprint;
	cm2_status_t status;

	status = settled_part(view, &sprint, error);
	if (status != CM2_OK)
		return (status);
	if (block >= sprint->config_storage.blocks)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: block %u "
		    "of a machine of %u", block,
		    sprint->config_storage.blocks));
	sprint_get_block(sprint, block, element);
	return (CM2_OK);
}

/* --- Field paths ------------------------------------------------------ */

/*
 * The root's arrays a path starts in. The schema's root owner is private
 * and has no field table, so its three arrays are listed here, each with
 * the table of its elements' owner and the key a test program gives its
 * index under: a section's control, a block's written bits, a node.
 */
typedef struct root_array {
	const char			*name;
	const char			*key;
	sprint_field_t			 field;
	const cm2_schema_field_t	*fields;
	uint32_t			 field_count;
} root_array_t;

static const root_array_t root_arrays[] = {
	{ "control", "section", SPRINT_FIELD_CONTROL, sprint_control_fields,
	    SPRINT_CONTROL_FIELD_COUNT },
	{ "block", "block", SPRINT_FIELD_BLOCK, sprint_block_fields,
	    SPRINT_BLOCK_FIELD_COUNT },
	{ "node", "node", SPRINT_FIELD_NODE, sprint_node_fields,
	    SPRINT_NODE_FIELD_COUNT },
};

/* The most fields a path names below its root array. */
#define PATH_DEPTH_MAX		8

/*
 * A path resolved against the tables: its root array, then each field it
 * names below it, outermost first; the last is the leaf, an integer or a
 * flag. arrays counts the array fields among them, each of which takes
 * an index, and is at most SPRINT_PATH_INDICES - 1.
 */
typedef struct resolved_path {
	const root_array_t		*root;
	const cm2_schema_field_t	*step[PATH_DEPTH_MAX];
	uint32_t			 depth;
	uint32_t			 arrays;
} resolved_path_t;

/* A copy of one element of a root array. */
typedef union root_element {
	sprint_control_t	control;
	sprint_block_t		block;
	sprint_node_t		node;
} root_element_t;

/*
 * Whether a name of a path is a schema name: the same bytes, with each
 * "_" of the schema's name written "-", as test programs write every
 * name.
 */
static bool
name_is(const char *schema_name, const char *name, size_t length)
{
	size_t i;

	for (i = 0; i < length && schema_name[i] != '\0'; i++) {
		char written = schema_name[i] == '_' ? '-' : schema_name[i];

		if (name[i] != written)
			return (false);
	}
	return (i == length && schema_name[i] == '\0');
}

/* The field of a table with a name, or NULL. */
static const cm2_schema_field_t *
find_field(const cm2_schema_field_t *fields, uint32_t count, const char *name,
    size_t length)
{
	for (uint32_t f = 0; f < count; f++) {
		if (name_is(fields[f].name, name, length))
			return (&fields[f]);
	}
	return (NULL);
}

/* The root array with a name, or NULL. */
static const root_array_t *
find_root(const char *name, size_t length)
{
	for (size_t r = 0; r < CM2_NITEMS(root_arrays); r++) {
		if (name_is(root_arrays[r].name, name, length))
			return (&root_arrays[r]);
	}
	return (NULL);
}

/*
 * Resolve a path, name by name: the first names a root array, each later
 * one a field of the owner the name before it holds. The path is
 * untrusted: it is bounded before it is read, a name after a field that
 * holds no owner is refused, and the loop takes one name per step, so
 * the schema's nesting bounds the depth.
 */
static cm2_status_t
resolve_path(const char *path, size_t length, resolved_path_t *resolved,
    cm2_error_t *error)
{
	/* The owner the name before holds; none after a leaf. */
	const cm2_schema_field_t *owner_fields = NULL;
	uint32_t owner_field_count = 0;
	const cm2_schema_field_t *leaf;
	cm2_quoted_t quoted, quoted_name;
	size_t start = 0;

	bzero(resolved, sizeof(*resolved));
	if (length >= SPRINT_PATH_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: a path "
		    "of %zu bytes, longer than %d", length,
		    SPRINT_PATH_MAX - 1));
	(void)cm2_quote(&quoted, path, length);
	for (;;) {
		const char *dot = memchr(path + start, '.', length - start);
		size_t end = dot != NULL ? (size_t)(dot - path) : length;
		const char *name = path + start;
		size_t name_length = end - start;
		const cm2_schema_field_t *field;

		(void)cm2_quote(&quoted_name, name, name_length);
		if (resolved->root == NULL) {
			resolved->root = find_root(name, name_length);
			if (resolved->root == NULL)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "sprint: path %s starts with %s, not "
				    "control, block or node", quoted.text,
				    quoted_name.text));
			owner_fields = resolved->root->fields;
			owner_field_count = resolved->root->field_count;
		} else {
			if (owner_fields == NULL)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "sprint: path %s: %s follows a field that "
				    "holds no fields", quoted.text,
				    quoted_name.text));
			field = find_field(owner_fields, owner_field_count,
			    name, name_length);
			if (field == NULL)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "sprint: path %s: %s is no field of what "
				    "comes before it", quoted.text,
				    quoted_name.text));
			if (resolved->depth == PATH_DEPTH_MAX ||
			    (field->array &&
			    resolved->arrays == SPRINT_PATH_INDICES - 1))
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "sprint: path %s nests deeper than a path "
				    "holds", quoted.text));
			resolved->step[resolved->depth++] = field;
			if (field->array)
				resolved->arrays++;
			owner_fields = field->kind == CM2_SCHEMA_OWNER ?
			    field->nested : NULL;
			owner_field_count = field->kind == CM2_SCHEMA_OWNER ?
			    field->nested_count : 0;
		}
		if (dot == NULL)
			break;
		start = end + 1;
	}

	if (resolved->depth == 0)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: path %s "
		    "names an array of elements, not a field of one",
		    quoted.text));
	leaf = resolved->step[resolved->depth - 1];
	if (leaf->kind != CM2_SCHEMA_UINT && leaf->kind != CM2_SCHEMA_BOOL)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: path %s "
		    "names %s, not an integer or a flag", quoted.text,
		    leaf->kind == CM2_SCHEMA_OWNER ? "an owner" :
		    "another kind of field"));
	return (CM2_OK);
}

/*
 * The elements in use of an array field of a path: its count, or for a
 * live field the count its owner's live hook gives. Below the root, only
 * the node owner has live fields, its FPU models; a live field in any
 * other owner is a schema change this reader does not follow, which
 * test_sprint_programs.c's walk of every path reports.
 */
static uint32_t
elements_in_use(const sprint_context_t *context,
    const cm2_schema_field_t *field)
{
	if (!field->live)
		return (field->count);
	for (uint32_t f = 0; f < SPRINT_NODE_FIELD_COUNT; f++) {
		if (field == &sprint_node_fields[f])
			return (sprint_node_live(context,
			    (sprint_node_field_t)f));
	}
	cm2_fatal("sprint: live field %s outside the node owner",
	    field->name);
}

/*
 * Check a path's indices against the machine and give the leaf's byte
 * offset in its root element: indices[0] the root element's, then one
 * for each array field the path passes, below its elements in use.
 */
static cm2_status_t
leaf_offset(const sprint_context_t *context, const resolved_path_t *resolved,
    const uint32_t indices[SPRINT_PATH_INDICES], size_t *offset,
    cm2_error_t *error)
{
	uint32_t root_count = sprint_live(context, resolved->root->field);
	/* The next array field's index; resolved->arrays bounds it. */
	uint32_t next = 1;

	if (indices[0] >= root_count)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "sprint: %s %u of a machine of %u", resolved->root->key,
		    indices[0], root_count));
	*offset = 0;
	for (uint32_t d = 0; d < resolved->depth; d++) {
		const cm2_schema_field_t *field = resolved->step[d];
		uint32_t index = 0, in_use;

		if (field->array) {
			index = indices[next++];
			in_use = elements_in_use(context, field);
			if (index >= in_use)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "sprint: %s[%u] of %u elements in use",
				    field->name, index, in_use));
		}
		*offset += field->offset + (size_t)index * field->size;
	}
	return (CM2_OK);
}

static void
get_root_element(const sprint_t *sprint, sprint_field_t field,
    uint32_t index, root_element_t *element)
{
	switch (field) {
	case SPRINT_FIELD_CONTROL:
		sprint_get_control(sprint, index, &element->control);
		return;
	case SPRINT_FIELD_BLOCK:
		sprint_get_block(sprint, index, &element->block);
		return;
	case SPRINT_FIELD_NODE:
		sprint_get_node(sprint, index, &element->node);
		return;
	case SPRINT_FIELD_VERSION:
	case SPRINT_FIELD_FPU:
	case SPRINT_FIELD_NODES:
	case SPRINT_FIELD_SECTIONS:
		break;
	}
	cm2_fatal("sprint: field %d is no root array", (int)field);
}

/* Write one element of a root array back, during a restore only. */
static void
set_root_element(sprint_t *sprint, sprint_field_t field, uint32_t index,
    const root_element_t *element)
{
	switch (field) {
	case SPRINT_FIELD_CONTROL:
		sprint_set_control(sprint, index, &element->control);
		return;
	case SPRINT_FIELD_BLOCK:
		sprint_set_block(sprint, index, &element->block);
		return;
	case SPRINT_FIELD_NODE:
		sprint_set_node(sprint, index, &element->node);
		return;
	case SPRINT_FIELD_VERSION:
	case SPRINT_FIELD_FPU:
	case SPRINT_FIELD_NODES:
	case SPRINT_FIELD_SECTIONS:
		break;
	}
	cm2_fatal("sprint: field %d is no root array", (int)field);
}

/* A leaf's value at its place in an element copy, by the leaf's size. */
static uint64_t
load_leaf(const uint8_t *place, const cm2_schema_field_t *leaf)
{
	uint8_t u8;
	uint16_t u16;
	uint32_t u32;
	uint64_t u64;

	switch (leaf->size) {
	case 1:
		bcopy(place, &u8, sizeof(u8));
		return (u8);
	case 2:
		bcopy(place, &u16, sizeof(u16));
		return (u16);
	case 4:
		bcopy(place, &u32, sizeof(u32));
		return (u32);
	case 8:
		bcopy(place, &u64, sizeof(u64));
		return (u64);
	default:
		break;
	}
	cm2_fatal("sprint: field %s of %zu bytes", leaf->name, leaf->size);
}

/*
 * Store a value at a leaf's place, by the leaf's size; check_leaf_value()
 * has found that it fits, and a flag is stored as a bool.
 */
static void
store_leaf(uint8_t *place, const cm2_schema_field_t *leaf, uint64_t value)
{
	bool flag = value != 0;
	uint8_t u8 = (uint8_t)value;
	uint16_t u16 = (uint16_t)value;
	uint32_t u32 = (uint32_t)value;

	if (leaf->kind == CM2_SCHEMA_BOOL && leaf->size == sizeof(flag)) {
		bcopy(&flag, place, sizeof(flag));
		return;
	}
	switch (leaf->size) {
	case 1:
		bcopy(&u8, place, sizeof(u8));
		return;
	case 2:
		bcopy(&u16, place, sizeof(u16));
		return;
	case 4:
		bcopy(&u32, place, sizeof(u32));
		return;
	case 8:
		bcopy(&value, place, sizeof(value));
		return;
	default:
		break;
	}
	cm2_fatal("sprint: field %s of %zu bytes", leaf->name, leaf->size);
}

/*
 * Whether a value fits its leaf as the saved form holds it: a flag 0 or
 * 1; an integer within its width, its maximum and its mask. Checked
 * before the value is stored, so no bit of it is lost on the way to the
 * restore, which checks the same bounds again.
 */
static cm2_status_t
check_leaf_value(const cm2_schema_field_t *leaf, const char *path,
    uint64_t value, cm2_error_t *error)
{
	cm2_quoted_t quoted;
	bool fits;

	if (leaf->kind == CM2_SCHEMA_BOOL)
		fits = value <= 1;
	else
		fits = (leaf->width >= 64 || value >> leaf->width == 0) &&
		    value <= leaf->maximum && (value & ~leaf->mask) == 0;
	if (fits)
		return (CM2_OK);
	return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: %s = 0x%llx: "
	    "outside the field's values", cm2_quote(&quoted, path,
	    strnlen(path, SPRINT_PATH_MAX)), (unsigned long long)value));
}

cm2_status_t
sprint_path_shape(const char *path, size_t length, uint32_t processors,
    uint32_t sections, cm2_fpu_t fpu, sprint_path_shape_t *shape,
    cm2_error_t *error)
{
	resolved_path_t resolved;
	sprint_context_t context;
	cm2_quoted_t quoted;
	cm2_status_t status;
	uint32_t a = 0;

	status = resolve_path(path, length, &resolved, error);
	if (status != CM2_OK)
		return (status);
	bzero(&context, sizeof(context));
	context.fpu = fpu;
	sizes_of(processors, &context.nodes, &context.blocks);
	context.sections = sections;

	bzero(shape, sizeof(*shape));
	shape->root_key = resolved.root->key;
	shape->root_count = sprint_live(&context, resolved.root->field);
	shape->arrays = resolved.arrays;
	shape->width = resolved.step[resolved.depth - 1]->width;
	for (uint32_t d = 0; d < resolved.depth; d++) {
		const cm2_schema_field_t *field = resolved.step[d];

		if (!field->array)
			continue;
		shape->count[a] = elements_in_use(&context, field);
		if (shape->count[a] == 0)
			return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: "
			    "path %s: the machine has no %s", cm2_quote(&quoted,
			    path, length), field->name));
		a++;
	}
	return (CM2_OK);
}

cm2_status_t
sprint_read(const cm2_array_view_t *view, const char *path,
    const uint32_t indices[SPRINT_PATH_INDICES], uint64_t *value,
    cm2_error_t *error)
{
	const sprint_t *sprint;
	sprint_context_t context;
	resolved_path_t resolved;
	root_element_t element;
	cm2_status_t status;
	size_t offset;

	status = settled_part(view, &sprint, error);
	if (status != CM2_OK)
		return (status);
	context = context_of(sprint, NULL);
	status = resolve_path(path, strnlen(path, SPRINT_PATH_MAX), &resolved,
	    error);
	if (status != CM2_OK)
		return (status);
	status = leaf_offset(&context, &resolved, indices, &offset, error);
	if (status != CM2_OK)
		return (status);
	get_root_element(sprint, resolved.root->field, indices[0], &element);
	*value = load_leaf((const uint8_t *)&element + offset,
	    resolved.step[resolved.depth - 1]);
	return (CM2_OK);
}

/* A saved form being written into a buffer of its bound. */
typedef struct form_buffer {
	uint8_t	*bytes;
	size_t	 length;
	size_t	 capacity;
} form_buffer_t;

static void
form_sink(void *self, const uint8_t *bytes, size_t length)
{
	form_buffer_t *form = self;

	if (length > form->capacity - form->length)
		cm2_fatal("sprint: a saved form longer than its bound, %zu "
		    "bytes", form->capacity);
	bcopy(bytes, form->bytes + form->length, length);
	form->length += length;
}

/*
 * Set each assignment's element in the part's storage through the set
 * hooks, which a restore must have opened. The values are checked
 * against their fields, not against each other: that is the checked
 * restore's work.
 */
static cm2_status_t
store_assignments(sprint_t *sprint, const sprint_context_t *context,
    const sprint_assignment_t *assignments, size_t count, cm2_error_t *error)
{
	root_element_t element;
	resolved_path_t resolved;
	cm2_status_t status;
	size_t offset;

	for (size_t i = 0; i < count; i++) {
		const sprint_assignment_t *assignment = &assignments[i];
		const cm2_schema_field_t *leaf;

		status = resolve_path(assignment->path, strnlen(
		    assignment->path, SPRINT_PATH_MAX), &resolved, error);
		if (status != CM2_OK)
			return (status);
		status = leaf_offset(context, &resolved, assignment->indices,
		    &offset, error);
		if (status != CM2_OK)
			return (status);
		leaf = resolved.step[resolved.depth - 1];
		status = check_leaf_value(leaf, assignment->path,
		    assignment->value, error);
		if (status != CM2_OK)
			return (status);
		get_root_element(sprint, resolved.root->field,
		    assignment->indices[0], &element);
		store_leaf((uint8_t *)&element + offset, leaf,
		    assignment->value);
		set_root_element(sprint, resolved.root->field,
		    assignment->indices[0], &element);
	}
	return (CM2_OK);
}

/*
 * Write into form the saved form of the power-up state with each
 * assignment's element set. The state is built in the part's own
 * storage, inside a restore this function opens and closes, and the part
 * is back at power-up when it returns, whether or not it fails.
 */
static cm2_status_t
power_up_form(sprint_t *sprint, const sprint_context_t *context,
    const sprint_assignment_t *assignments, size_t count,
    form_buffer_t *form, cm2_error_t *error)
{
	cm2_schema_writer_t writer;
	cm2_status_t status;

	reset_to_power_up(sprint);
	sprint->restoring = true;
	status = store_assignments(sprint, context, assignments, count,
	    error);
	sprint->restoring = false;
	if (status == CM2_OK) {
		writer.sink = form_sink;
		writer.self = form;
		sprint_encode(sprint, context, &writer);
	}
	reset_to_power_up(sprint);
	return (status);
}

/*
 * Restore a part fresh from sprint_create(), in no array yet, to its
 * power-up state with each assignment of init set, through one checked
 * restore of its saved form with every clock 0. The form's buffer is
 * charged to the part's budget while it exists: this function takes the
 * charge and the buffer and gives both back on every path. A failure may
 * leave the part partly restored; the caller discards it.
 */
static cm2_status_t
restore_init(sprint_t *sprint, const sprint_init_t *init, cm2_error_t *error)
{
	const uint64_t clocks[CM2_ARRAY_MAX_SECTIONS] = { 0 };
	sprint_context_t context = context_of(sprint, clocks);
	form_buffer_t form = {
		.bytes = NULL,
		.length = 0,
		.capacity = sprint_max_bytes(&context),
	};
	cm2_status_t status;

	status = cm2_budget_charge(sprint->budget, CM2_RESOURCE_HOST_MEMORY,
	    form.capacity, error);
	if (status != CM2_OK)
		return (status);
	form.bytes = sprint_alloc(form.capacity);
	if (form.bytes == NULL) {
		cm2_budget_release(sprint->budget, CM2_RESOURCE_HOST_MEMORY,
		    form.capacity);
		return (cm2_error_set(error, CM2_ERR_NOMEM, "sprint: no memory "
		    "for a saved form of %zu bytes", form.capacity));
	}
	status = power_up_form(sprint, &context, init->assignments,
	    init->count, &form, error);
	if (status == CM2_OK)
		status = sprint_restore(sprint, clocks, form.bytes, form.length,
		    error);
	sprint_free(form.bytes);
	cm2_budget_release(sprint->budget, CM2_RESOURCE_HOST_MEMORY,
	    form.capacity);
	return (status);
}

bool
sprint_check_control(const sprint_t *sprint)
{
	sprint_context_t context = context_of(sprint, NULL);
	sprint_nodes_view_t nodes;

	for (uint32_t s = 0; s < sprint->config_storage.sections; s++) {
		array_range_t range = section_range(sprint, s);
		const sprint_control_t *first =
		    &sprint->control_storage[range.first_block];

		for (uint32_t b = range.first_block + 1; b < range.end_block;
		    b++) {
			if (sprint_control_differs(first,
			    &sprint->control_storage[b], &context,
			    CM2_SCHEMA_COMPARED, NULL))
				return (false);
		}
	}
	nodes = sprint_nodes_view(&sprint->node_arrays);
	for (uint32_t b = 0; b < sprint->config_storage.blocks; b++) {
		if (sprint->armed[b] != sprint_block_armed(
		    &sprint->config_storage, &nodes, b))
			return (false);
	}
	return (true);
}

/* --- Creation --------------------------------------------------------- */

const cm2_array_part_ops_t sprint_part_ops = {
	.reach = CM2_ARRAY_REACH_OWN_SECTION,
	.decode = sprint_decode,
	.issue = sprint_issue,
	.rows = sprint_rows,
	.drive = sprint_drive,
	.receive = sprint_receive,
	.commit = sprint_commit,
	.discard = sprint_discard,
	.idle = sprint_idle,
	.settle = sprint_settle,
	.differs = sprint_differs_hook,
	.encode = sprint_encode_hook,
	.restore = sprint_restore_hook,
	.layout = sprint_layout,
	.max_bytes = sprint_max_bytes_hook,
};

/*
 * The configuration's variant and the models this build has: what a
 * configuration holds besides the machine's sizes and fast paths.
 */
static void
variant_config(cm2_sprint_t version, cm2_fpu_t fpu, sprint_config_t *config)
{
	bzero(config, sizeof(*config));
	config->version = version;
	config->fpu = fpu;
	config->fpu_model = fpu != CM2_FPU_NONE;
	config->isop_model = true;
}

/* The nodes and the 1,024-processor blocks of a machine's processors. */
static void
sizes_of(uint32_t processors, uint32_t *nodes, uint32_t *blocks)
{
	*nodes = processors / 32;
	*blocks = (processors + ARRAY_BLOCK_PROCESSORS - 1) /
	    ARRAY_BLOCK_PROCESSORS;
}

/*
 * Whether config's sizes are a SPRINT machine's: 1 to SPRINT_MAX_NODES
 * nodes in the blocks they fill, and 1, 2 or 4 sections, each of whole
 * blocks when there are several. The array also has three-section
 * machines, which have no SPRINT.
 */
static bool
config_sizes_valid(const sprint_config_t *config)
{
	if (config->nodes < 1 || config->nodes > SPRINT_MAX_NODES ||
	    config->blocks != (config->nodes + SPRINT_BLOCK_NODES - 1) /
	    SPRINT_BLOCK_NODES)
		return (false);
	if (config->sections != 1 && config->sections != 2 &&
	    config->sections != 4)
		return (false);
	return (config->sections == 1 ||
	    (config->nodes % SPRINT_BLOCK_NODES == 0 &&
	    config->blocks % config->sections == 0));
}

/* CM2_ERR_INVALID naming config's sizes unless config_sizes_valid(). */
static cm2_status_t
check_config_sizes(const sprint_config_t *config, cm2_error_t *error)
{
	if (!config_sizes_valid(config))
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: %u "
		    "nodes in %u blocks and %u sections is no machine's",
		    config->nodes, config->blocks, config->sections));
	return (CM2_OK);
}

cm2_status_t
sprint_config_of(const cm2_array_params_t *params, cm2_sprint_t version,
    cm2_fpu_t fpu, sprint_config_t *config, cm2_error_t *error)
{
	cm2_status_t status;

	status = array_validate_params(params, error);
	if (status != CM2_OK)
		return (status);
	if ((int)version < 0 || version > CM2_SPRINT_VERSION_2)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: version "
		    "%d is not a SPRINT version", (int)version));
	if ((int)fpu < 0 || fpu > CM2_FPU_WTL3164)
		return (cm2_error_set(error, CM2_ERR_INVALID, "sprint: %d is "
		    "not an FPU type", (int)fpu));
	variant_config(version, fpu, config);
	sizes_of(params->processors, &config->nodes, &config->blocks);
	config->sections = params->sections;
	config->memory_bits = params->memory_bits;
	config->fastpaths = params->fastpaths;
	return (check_config_sizes(config, error));
}

/*
 * This build has the ISOP model and the FPU models: it refuses a
 * configuration whose FPU model does not match its FPU type.
 */
bool
sprint_config_supported(const sprint_config_t *config, cm2_error_t *error)
{
	if (config->fpu_model != (config->fpu != CM2_FPU_NONE)) {
		(void)cm2_error_set(error, CM2_ERR_UNSUPPORTED, "sprint: an FPU "
		    "model %s for a machine %s FPUs", config->fpu_model ?
		    "asked" : "missing", config->fpu_model ? "without" :
		    "with");
		return (false);
	}
	return (true);
}

cm2_status_t
sprint_machine_supported(cm2_sprint_t version, cm2_fpu_t fpu,
    uint32_t processors, uint32_t sections, cm2_error_t *error)
{
	sprint_config_t config;

	variant_config(version, fpu, &config);
	if (!sprint_config_supported(&config, error))
		return (CM2_ERR_UNSUPPORTED);
	sizes_of(processors, &config.nodes, &config.blocks);
	config.sections = sections;
	return (check_config_sizes(&config, error));
}

/* One array the part allocates: where its pointer goes and its size. */
typedef struct allocation {
	void	**pointer;
	size_t	  bytes;
} allocation_t;

#define ALLOCATION(field, count)					\
	{ (void **)&(field), (size_t)(count) * sizeof(*(field)) }

/* The arrays beside the node arrays, and all of the part's arrays. */
#define OTHER_ALLOCATIONS	14
#define ALLOCATIONS		(SPRINT_NODE_ARRAY_COUNT + OTHER_ALLOCATIONS)

/*
 * Every array of the part, for a machine of `blocks` blocks with FPUs
 * of type fpu: the node arrays over every node of its blocks, each
 * field's elements as the schema counts them, the FPU model's node
 * arrays in one allocation (none without FPUs), then the per-block facts
 * and control, and the step's scratch. Creation, power-up and
 * destruction all walk this one list.
 */
static void
allocations_of(sprint_t *sprint, cm2_fpu_t fpu, uint32_t blocks,
    allocation_t list[ALLOCATIONS])
{
	sprint_work_t *work = &sprint->work;
	size_t slots = (size_t)blocks * SPRINT_BLOCK_NODES;
	allocation_t others[] = {
		{ &sprint->fpu_storage, fpu_node_arrays_bytes(fpu, blocks) },
		ALLOCATION(sprint->control_storage, blocks),
		ALLOCATION(sprint->block_storage, blocks),
		ALLOCATION(sprint->armed, blocks),
		ALLOCATION(work->pending, blocks),
		ALLOCATION(work->values, slots * SPRINT_EFFECTS_MAX),
		ALLOCATION(work->words, slots),
		ALLOCATION(work->checks, slots),
		ALLOCATION(work->syndromes, slots * 2),
		ALLOCATION(work->selected, slots),
		ALLOCATION(work->fpu_drive, slots),
		ALLOCATION(work->fpu_lines, slots),
		ALLOCATION(work->float_bus, slots),
		ALLOCATION(work->offset_word, slots),
	};
	size_t count = 0;

	_Static_assert(CM2_NITEMS(others) == OTHER_ALLOCATIONS,
	    "OTHER_ALLOCATIONS counts the arrays beside the node arrays");
	for (uint32_t f = 0; f < SPRINT_NODE_FIELD_COUNT; f++) {
		if (!node_arrays[f].present)
			continue;
		list[count].pointer = node_array_pointer(&sprint->node_arrays,
		    f);
		list[count++].bytes = slots * sprint_node_fields[f].count *
		    node_arrays[f].element_size;
	}
	for (size_t i = 0; i < CM2_NITEMS(others); i++)
		list[count++] = others[i];
}

static void
free_arrays(sprint_t *sprint)
{
	allocation_t list[ALLOCATIONS];

	allocations_of(sprint, CM2_FPU_NONE, 0, list);
	for (size_t i = 0; i < ALLOCATIONS; i++) {
		sprint_free(*list[i].pointer);
		*list[i].pointer = NULL;
	}
	bzero(&sprint->fpu_nodes, sizeof(sprint->fpu_nodes));
}

/*
 * Every array of the part back to zero, as sprint_create() leaves it:
 * the part's power-up state, with no step's work. Whether a restore is
 * open is its opener's business.
 */
static void
reset_to_power_up(sprint_t *sprint)
{
	allocation_t list[ALLOCATIONS];

	allocations_of(sprint, sprint->config_storage.fpu,
	    sprint->config_storage.blocks, list);
	for (size_t i = 0; i < ALLOCATIONS; i++) {
		if (list[i].bytes != 0)
			bzero(*list[i].pointer, list[i].bytes);
	}
}

/*
 * Whether every node array's elements are the size of the schema's
 * elements of its field, which the gather and scatter copy: a mismatch
 * is a build that pairs the list with another schema.
 */
static bool
node_arrays_match_schema(void)
{
	for (uint32_t f = 0; f < SPRINT_NODE_FIELD_COUNT; f++) {
		bool owner = sprint_node_fields[f].kind == CM2_SCHEMA_OWNER;

		if (node_arrays[f].present == owner ||
		    (!owner && node_arrays[f].element_size !=
		    sprint_node_fields[f].size))
			return (false);
	}
	return (true);
}

cm2_status_t
sprint_create(const sprint_config_t *config, cm2_budget_t *budget,
    sprint_t **sprintp, cm2_error_t *error)
{
	allocation_t list[ALLOCATIONS];
	sprint_t *sprint;
	cm2_status_t status;
	uint64_t charge;

	*sprintp = NULL;
	if (!sprint_config_supported(config, error))
		return (CM2_ERR_UNSUPPORTED);
	status = check_config_sizes(config, error);
	if (status != CM2_OK)
		return (status);

	if (!node_arrays_match_schema())
		cm2_fatal("sprint: SPRINT_NODE_ARRAYS and the schema's node "
		    "owner disagree");

	sprint = sprint_alloc(sizeof(*sprint));
	if (sprint == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM, "sprint: no memory "
		    "for the part"));
	allocations_of(sprint, config->fpu, config->blocks, list);
	charge = sizeof(*sprint);
	for (size_t i = 0; i < ALLOCATIONS; i++)
		charge += list[i].bytes;
	status = cm2_budget_charge(budget, CM2_RESOURCE_HOST_MEMORY, charge,
	    error);
	if (status != CM2_OK) {
		sprint_free(sprint);
		return (status);
	}
	for (size_t i = 0; i < ALLOCATIONS; i++) {
		/* A machine without FPUs has no FPU node arrays. */
		if (list[i].bytes == 0)
			continue;
		*list[i].pointer = sprint_alloc(list[i].bytes);
		if (*list[i].pointer == NULL) {
			free_arrays(sprint);
			sprint_free(sprint);
			cm2_budget_release(budget, CM2_RESOURCE_HOST_MEMORY,
			    charge);
			return (cm2_error_set(error, CM2_ERR_NOMEM, "sprint: no "
			    "memory for its state of %u nodes",
			    config->nodes));
		}
	}
	if (sprint->fpu_storage != NULL)
		fpu_node_arrays_place(config->fpu, config->blocks,
		    sprint->fpu_storage, &sprint->fpu_nodes);
	sprint->fpu_config.type = config->fpu;
	sprint->fpu_config.nodes = config->nodes;
	sprint->fpu_config.host_fast = cm2_fastpath_enabled(config->fastpaths,
	    CM2_FASTPATH_FPU_HOST);
	sprint->config_storage = *config;
	sprint->budget = budget;
	sprint->charge = charge;
	*sprintp = sprint;
	return (CM2_OK);
}

void
sprint_destroy(sprint_t *sprint)
{
	if (sprint == NULL)
		return;
	free_arrays(sprint);
	cm2_budget_release(sprint->budget, CM2_RESOURCE_HOST_MEMORY,
	    sprint->charge);
	sprint_free(sprint);
}

cm2_status_t
sprint_create_initialized(const sprint_config_t *config,
    cm2_budget_t *budget, const sprint_init_t *init, sprint_t **sprintp,
    cm2_error_t *error)
{
	sprint_t *sprint;
	cm2_status_t status;

	*sprintp = NULL;
	status = sprint_create(config, budget, &sprint, error);
	if (status != CM2_OK)
		return (status);
	status = restore_init(sprint, init, error);
	if (status != CM2_OK) {
		sprint_destroy(sprint);
		return (status);
	}
	*sprintp = sprint;
	return (CM2_OK);
}

void
sprint_install(sprint_t *sprint, cm2_array_params_t *params)
{
	params->part_state[CM2_ARRAY_PART_SPRINT] = CM2_ARRAY_PART_MODELED;
	params->part_ops[CM2_ARRAY_PART_SPRINT] = &sprint_part_ops;
	params->part_config[CM2_ARRAY_PART_SPRINT] = &sprint->config_storage;
	params->part_self[CM2_ARRAY_PART_SPRINT] = sprint;
}

bool
sprint_installed(const cm2_array_params_t *params)
{
	return (params->part_state[CM2_ARRAY_PART_SPRINT] ==
	    CM2_ARRAY_PART_MODELED &&
	    params->part_ops[CM2_ARRAY_PART_SPRINT] == &sprint_part_ops);
}

bool
sprint_at_power_up(const cm2_array_params_t *params)
{
	const sprint_t *sprint = params->part_self[CM2_ARRAY_PART_SPRINT];
	sprint_context_t context = context_of(sprint, NULL);
	const sprint_config_t *config = &sprint->config_storage;
	sprint_control_t control, zero_control;
	sprint_block_t block, zero_block;
	sprint_node_t node, zero_node;

	bzero(&zero_control, sizeof(zero_control));
	bzero(&zero_block, sizeof(zero_block));
	bzero(&zero_node, sizeof(zero_node));
	for (uint32_t s = 0; s < config->sections; s++) {
		sprint_get_control(sprint, s, &control);
		control.settled = 0;
		if (sprint_control_differs(&control, &zero_control, &context,
		    CM2_SCHEMA_COMPARED, NULL))
			return (false);
	}
	for (uint32_t b = 0; b < config->blocks; b++) {
		sprint_get_block(sprint, b, &block);
		if (sprint_block_differs(&block, &zero_block, &context,
		    CM2_SCHEMA_COMPARED, NULL))
			return (false);
	}
	for (uint32_t n = 0; n < config->nodes; n++) {
		sprint_get_node(sprint, n, &node);
		if (sprint_node_differs(&node, &zero_node, &context,
		    CM2_SCHEMA_COMPARED, NULL))
			return (false);
	}
	return (true);
}

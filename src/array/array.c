/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The array side's driver: creation, the bundle queue, the step, the one
 * draining accessor and the checked accessors.
 *
 * Bundles are decoded when they are issued and queued as the bundles of
 * the next cycles. Anything that observes the array drains the queue
 * first, executing every queued bundle issued before the observed cycle,
 * one step each in issue order, so no observation depends on how far the
 * issuer ran ahead.
 *
 * A step executes one bundle in four phases. For each bus in a fixed order
 * (the data lanes LO and HI, the check lanes, the instruction bus, the
 * cube pins, the global pins), every driver whose actions declare the bus
 * computes its drive into its own slot from the state before the step and
 * the buses resolved before this one, and one resolve function per bus
 * combines the slots, checking each driver against its declarations and
 * turning a written lane without a driver or a lane with two into a
 * modeled stop. Then, section by section, each acting part and last the
 * chips compute their next state. Then the step driver records the
 * inferences it decides from what it keeps itself (power-up-zero from the
 * written bits, and the source fields' inferences). A stop or a failed
 * check anywhere discards everything the step computed, so a stopping
 * bundle changes nothing; otherwise everything commits together: memory
 * through the engine's write funnel, the chips, the parts, the
 * section-wide latches, the written bits, the sense pipelines, the mark
 * summary and the inferences the step recorded.
 *
 * Steps run on one thread and on one path in this build; the step's raise,
 * error and record functions are the only way a hook changes anything
 * beyond its own next state. Each checks that its stop reason, error code
 * or inference is in range and that the chip it names lies in the
 * section; a raised stop or error must also be declared by the raising
 * section's action.
 */

#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/inference.h>

#include "array/array_impl.h"
#include "array/array_tables.h"
#include "core/internal.h"

/* The buses in the order a step resolves them. */
static const array_bus_t bus_order[ARRAY_BUS_COUNT] = {
	ARRAY_BUS_LO, ARRAY_BUS_HI, ARRAY_BUS_CHECK, ARRAY_BUS_INSTR,
	ARRAY_BUS_CUBE, ARRAY_BUS_GLOBAL,
};

/* The pins of one bus on one chip. */
static uint16_t
bus_pins(array_bus_t bus)
{
	switch (bus) {
	case ARRAY_BUS_LO:
		return (0x00ff);
	case ARRAY_BUS_HI:
		return (0xff00);
	case ARRAY_BUS_CHECK:
		return (ECC_CHECK_MASK);
	case ARRAY_BUS_INSTR:
		return (0xffff);
	case ARRAY_BUS_CUBE:
		return (0x0fff);
	case ARRAY_BUS_GLOBAL:
		return (0x0001);
	}
	cm2_fatal("bus %d out of range", (int)bus);
}

static const char *
bus_name(array_bus_t bus)
{
	switch (bus) {
	case ARRAY_BUS_LO:
		return ("data lanes 0-7");
	case ARRAY_BUS_HI:
		return ("data lanes 8-15");
	case ARRAY_BUS_CHECK:
		return ("check lanes");
	case ARRAY_BUS_INSTR:
		return ("instruction bus");
	case ARRAY_BUS_CUBE:
		return ("cube pins");
	case ARRAY_BUS_GLOBAL:
		return ("global pin");
	}
	return ("an unknown bus");
}

/*
 * The sealed part (array_impl.h): the machine's inference record, which
 * the array owns, and the trace sink. Only this file sees the members.
 *
 * Every entry of the record is written here: by the steps and samples,
 * by cm2_array_restore_inference() and by cm2_array_record_inference(),
 * which drains the queue first. The one reader, cm2_array_inferences(),
 * refuses while any bundle is queued, since a queued bundle has entries
 * yet to write, so every read sees the record a lockstep run has.
 *
 * The sink changes only where the queue is empty: the attach drains
 * before it installs a sink and the detach drains through the sink
 * before it removes it, so every bundle reaches the sink that was
 * attached when it was issued, as in lockstep.
 */
struct array_sealed {
	cm2_inference_record_t	 record;	/* the machine's */
	bool			 traced;	/* a sink is attached */
	cm2_array_trace_sink_t	 trace;		/* valid while traced */
};

/* One walk of the canonical state: its visitor and what it skips. */
typedef struct canonical_walk {
	const cm2_array_t	*array;
	array_state_visit_t	*visit;
	void			*self;
	bool			 changed_only;	/* skip power-up values */
} canonical_walk_t;

/*
 * What one driver of one bus must do in a section: drive no line unless
 * declared, none outside pins, and all of pins on every chip when it
 * declares the bus in drives (always) or, on the instruction bus, on
 * every chip where it drives any line (whole_if_driven). A chip that
 * breaks it has one or both of the faults below.
 */
#define DRIVE_FAULT_UNDECLARED	0x1U
#define DRIVE_FAULT_PARTIAL	0x2U

typedef struct drive_rule {
	uint16_t	pins;
	bool		declared;
	bool		always;
	bool		whole_if_driven;
} drive_rule_t;

static array_bundle_t	*queue_entry(const cm2_array_t *array,
			    uint32_t position);
static void	add_issued_marks(cm2_array_issued_t *issued,
		    const cm2_array_issued_t *bundle);
static void	add_queued_marks(cm2_array_t *array, array_bundle_t *bundle);
static cm2_status_t	bundle_acceptable(const cm2_array_t *array,
			    const cm2_bundle_t *bundle, bool in_period,
			    uint64_t number, cm2_error_t *error);
static bool	always_drives(const array_cycle_t *cycle, uint32_t s,
		    int driver, array_bus_t bus);
static bool	array_quiescent(const cm2_array_t *array, uint8_t clocked);
static void	call_part_drives(cm2_array_t *array, array_step_t *step,
		    array_bus_t bus, uint32_t s);
static void	call_lights_receives(cm2_array_t *array,
		    array_step_t *step);
static void	call_part_receives(cm2_array_t *array, array_step_t *step,
		    uint32_t s);
static bool	chips_pass_computes(const cm2_array_params_t *params,
		    const array_cycle_t *cycle, uint32_t s);
static void	check_drivers(cm2_array_t *array, array_step_t *step,
		    array_bus_t bus, uint8_t declared[CM2_ARRAY_MAX_SECTIONS]);
static void	audit_latches(cm2_array_t *array, uint32_t s,
		    const array_section_latches_t *before,
		    const array_section_latches_t *after);
static void	commit_step(cm2_array_t *array, array_step_t *step,
		    bool one_pass);
static bool	declares_bus(const cm2_array_params_t *params,
		    const array_cycle_t *cycle, uint32_t s, int driver,
		    unsigned int buses);
static void	derive_check_lanes(cm2_array_t *array, array_step_t *step,
		    int part);
static void	discard_queue(cm2_array_t *array);
static void	discard_step(cm2_array_t *array, array_step_t *step);
static unsigned int	drive_faults(const drive_rule_t *rule, uint16_t lines);
static bool	drive_keeps_rule(const drive_rule_t *rule,
		    const uint16_t *driven, uint32_t first, uint32_t end);
static const char	*driver_name(int driver);
static cm2_status_t	drain(cm2_array_t *array, uint64_t before,
			    cm2_error_t *error);
static inline void execute_bundle(cm2_array_t *array,
		    array_bundle_t *bundle);
static void	clear_step_errors(const cm2_array_t *array, array_step_t *step);
static cm2_status_t	issue_copy(cm2_array_t *array,
			    const cm2_bundle_t *bundles, uint32_t period,
			    bool drain_each, cm2_array_issued_t *issued,
			    cm2_error_t *error);
static void	fail_array(cm2_array_t *array, cm2_status_t status,
		    const char *format, ...) CM2_PRINTFLIKE(3, 4);
static void	fill_clocked_lanes(cm2_array_t *array, array_step_t *step);
static void	fill_stored_lanes(cm2_array_t *array, array_step_t *step,
		    uint32_t s, array_range_t range);
static cm2_status_t	failure_status(const cm2_array_t *array,
			    cm2_error_t *error);
static bool	inference_in_registry(cm2_inference_t inference,
		    cm2_error_t *error);
static uint8_t	hooked_parts(const array_cycle_t *cycle, uint32_t s,
		    uint8_t have_hook);
static array_section_latches_t	next_latches(const array_cycle_t *cycle,
				    uint32_t s, bool chip_select_same_word,
				    const array_section_latches_t *before);
static uint8_t	next_router_pending(const array_cycle_t *cycle,
		    uint8_t pending);
static uint8_t	section_halves(const cm2_array_t *array);
static bool	outputs_canonical(const cm2_array_t *array,
		    const array_bundle_outputs_t *outputs);
static bool	period_idle(cm2_array_t *array, const cm2_bundle_t *bundles,
		    uint32_t period);
static void	pipeline_record(array_section_pipeline_t *pipeline,
		    const array_bundle_outputs_t *outputs);
static void	raise_lane_stop(array_step_t *step, array_stop_reason_t reason,
		    uint32_t chip, array_bus_t bus);
static void	record_driver_inferences(cm2_array_t *array,
		    array_step_t *step);
static void	record_mask_inferences(cm2_array_t *array, array_step_t *step,
		    uint32_t s, const array_cycle_t *cycle);
static void	record_applied_marks(const cm2_array_t *array,
		    array_step_t *step, const cm2_section_record_t *record);
static void	record_used_provenance(array_step_t *step, uint32_t s,
		    const array_cycle_t *cycle, const cm2_section_record_t *record);
static void	refused_bundle_name(bool in_period, uint64_t number,
		    char *what, size_t size);
static void	report_drive_failures(array_step_t *step,
		    const drive_rule_t *rule, int driver, array_bus_t bus,
		    uint32_t first, uint32_t end);
static uint8_t	section_uses(const array_cycle_t *cycle, uint32_t s);
static cm2_status_t	repeat_check(const cm2_array_t *array,
			    const cm2_bundle_t *bundles, uint32_t period,
			    uint64_t count, cm2_error_t *error);
static cm2_status_t	repeat_finish(cm2_array_t *array, bool idle,
			    cm2_array_issued_t *issued, cm2_error_t *error);
static void	resolve_bus(cm2_array_t *array, array_step_t *step,
		    array_bus_t bus);
static void	resolve_global(cm2_array_t *array, array_step_t *step);
static void	resolve_instr(cm2_array_t *array, array_step_t *step);
static void	resolve_memory(cm2_array_t *array, array_step_t *step,
		    array_bus_t bus,
		    const uint8_t declared[CM2_ARRAY_MAX_SECTIONS]);
static void	set_stop(array_step_t *step, const array_stop_t *offered);
static void	settle_global_lines(array_step_t *step, uint32_t s,
		    uint8_t lines);
static void	settle_instr_bus(array_step_t *step, uint32_t s,
		    unsigned int drivers, uint16_t word);
static void	step_bus(cm2_array_t *array, array_step_t *step,
		    array_bus_t bus);
static void	step_bus_by_bus(cm2_array_t *array, array_step_t *step);
static bool	step_calls_part_hook(const cm2_array_params_t *params,
		    const array_cycle_t *cycle, uint32_t s);
static void	clear_light_inputs(cm2_array_t *array, array_step_t *step);
static uint64_t	latch_field(const array_section_latches_t *latches,
		    cm2_array_section_field_t field);
static uint64_t	read_step_item(const cm2_array_t *array,
		    const cm2_array_item_t *item);
static void	step_chips_alone(cm2_array_t *array, array_step_t *step);
static cm2_status_t	skip_idle_copies(cm2_array_t *array,
			    const cm2_bundle_t *bundles, uint32_t period,
			    uint64_t copies, cm2_array_issued_t *issued,
			    cm2_error_t *error);
static void	raise_stop(array_step_t *step, const array_action_t *action,
		    array_stop_reason_t reason, uint32_t chip,
		    cm2_array_part_t part);
static void	resolve_cube(cm2_array_t *array, array_step_t *step);
static void	call_part_rows(cm2_array_t *array, array_step_t *step);
static void	settle_row_parts(cm2_array_t *array,
		    const array_bundle_t *bundle);
static bool	schema_hooks_agree(const cm2_array_part_ops_t *ops);
static bool	section_memory_row(const cm2_array_t *array,
		    const array_step_t *step, uint32_t s,
		    const array_cycle_t *cycle, uint32_t *row);
static void	set_completed_items(cm2_array_t *array,
		    const array_step_t *step, uint32_t s,
		    const array_cycle_t *cycle, uint64_t writes,
		    uint64_t covered);
static bool	memory_rows_written(const cm2_array_t *array,
		    const array_step_t *step, uint32_t s,
		    const array_cycle_t *cycle);
static void	stop_array(cm2_array_t *array, const array_stop_t *stop,
		    const array_bundle_t *bundle);
static array_bundle_t	*take_queue_head(cm2_array_t *array);
static void	take_back_queued_marks(cm2_array_t *array,
		    const array_bundle_t *bundle);
static void	trace_bundle(cm2_array_t *array,
		    const array_bundle_t *bundle);
static void	trace_sense(cm2_array_t *array);
static void	trace_inference_record(cm2_array_t *array);
static bool	view_current(const cm2_array_view_t *view,
		    cm2_error_t *error);
static bool	visit_element(const canonical_walk_t *walk,
		    const cm2_array_item_t *item);
static bool	visit_field(const canonical_walk_t *walk,
		    cm2_array_item_kind_t kind, uint32_t field);
static bool	visit_trace_restore(void *self, const cm2_array_item_t *item,
		    uint64_t value);
static void	write_inference_entry(cm2_array_t *array,
		    cm2_inference_t inference, uint64_t cycle);
static void	written_set(cm2_array_t *array, uint32_t s,
		    cm2_array_written_t item, uint32_t row, bool value);
static bool	written_get(const cm2_array_t *array, uint32_t s,
		    cm2_array_written_t item, uint32_t row);

/* The machine's nodes, two chips each; validation keeps processors % 32 0. */
static uint32_t
node_count(const cm2_array_params_t *params)
{
	return (params->processors / 32);
}

/*
 * Creation: validate, charge the budget for every byte the array will use,
 * then allocate. A failure releases what was taken and the charge.
 */
cm2_status_t
cm2_array_create(const cm2_array_params_t *params, cm2_array_t **arrayp,
    cm2_error_t *error)
{
	cm2_inference_t mark_inference[BUNDLE_RECORDER_COUNT][ARRAY_MARK_BITS];
	cm2_array_t *array;
	uint64_t row_words, charge, queue_bytes, step_bytes;
	size_t stride;
	cm2_status_t status;

	*arrayp = NULL;
	status = array_validate_params(params, error);
	if (status != CM2_OK)
		return (status);
	status = array_resolve_mark_names(cm2_bundle_members,
	    cm2_bundle_member_count, mark_inference, error);
	if (status != CM2_OK)
		return (status);

	row_words = ((uint64_t)params->memory_bits + 63) / 64;
	stride = sizeof(array_bundle_t) + params->sections *
	    sizeof(array_cycle_t);
	stride = (stride + 15) / 16 * 16;
	queue_bytes = (uint64_t)stride * (CM2_ARRAY_QUEUE_BUNDLES + 1);
	step_bytes = (uint64_t)(params->processors / 16) *
	    (2 + 1 + 1 + ARRAY_DRIVER_COUNT * 2 * sizeof(uint16_t) +
	    sizeof(array_cube_pins_t)) +
	    (uint64_t)node_count(params) * sizeof(uint32_t) +
	    (uint64_t)array_block_count(params->processors / 16) *
	    sizeof(array_light_inputs_t);
	charge = sizeof(*array) + sizeof(array_sealed_t) +
	    array_engine_for(params)->host_bytes(params) +
	    queue_bytes + step_bytes +
	    params->sections * row_words * sizeof(uint64_t) +
	    array_lights_host_bytes(params->processors / 16);
	status = cm2_budget_charge(params->budget, CM2_RESOURCE_HOST_MEMORY,
	    charge, error);
	if (status != CM2_OK)
		return (status);

	array = calloc(1, sizeof(*array));
	if (array == NULL) {
		cm2_budget_release(params->budget, CM2_RESOURCE_HOST_MEMORY,
		    charge);
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the array"));
	}
	array->params = *params;
	array->budget_charge = charge;
	bcopy(mark_inference, array->mark_inference,
	    sizeof(array->mark_inference));
	array->chips = params->processors / 16;
	array->chips_per_section = array->chips / params->sections;
	array->engine_ops = array_engine_for(params);
	array->step_alone = array->engine_ops->step_alone != NULL &&
	    cm2_fastpath_enabled(params->fastpaths,
	    CM2_FASTPATH_ARRAY_CHIPS_ALONE);
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const cm2_array_part_ops_t *ops = params->part_ops[p];
		uint8_t bit = (uint8_t)(1U << p);

		if (params->part_state[p] != CM2_ARRAY_PART_MODELED)
			continue;
		if (ops->drive != NULL)
			array->drive_parts |= bit;
		if (ops->receive != NULL)
			array->receive_parts |= bit;
		if (ops->commit != NULL)
			array->commit_parts |= bit;
		if (ops->discard != NULL)
			array->discard_parts |= bit;
	}
	for (int item = 0; item < CM2_ARRAY_WRITTEN_COUNT; item++) {
		if (array_written_kind((cm2_array_written_t)item) ==
		    CM2_ARRAY_ITEM_SECTION)
			array->section_wide_items |= ARRAY_ITEM_BIT(item);
	}
	array->queue_stride = stride;
	array->queue_capacity = CM2_ARRAY_QUEUE_BUNDLES;
	array->run = CM2_ARRAY_RUNNING;
	array->stop.reason = ARRAY_STOP_NONE;

	array->sealed = calloc(1, sizeof(*array->sealed));
	/* The extra queue entry is scratch for cm2_array_repeat(). */
	array->queue = calloc(CM2_ARRAY_QUEUE_BUNDLES + 1, stride);
	array->step.data = calloc(array->chips, sizeof(uint16_t));
	array->step.check = calloc(array->chips, 1);
	array->step.error_codes = calloc(array->chips, 1);
	array->step.node_rows = calloc(node_count(params), sizeof(uint32_t));
	array->drive_values = calloc((size_t)array->chips *
	    ARRAY_DRIVER_COUNT * 2, sizeof(uint16_t));
	array->step.cube_pins = calloc(array->chips,
	    sizeof(array_cube_pins_t));
	array->step.light_inputs = calloc(array_block_count(array->chips),
	    sizeof(array_light_inputs_t));
	status = CM2_OK;
	if (array->sealed == NULL || array->queue == NULL ||
	    array->step.data == NULL || array->step.check == NULL ||
	    array->step.error_codes == NULL || array->step.node_rows == NULL ||
	    array->drive_values == NULL || array->step.cube_pins == NULL ||
	    array->step.light_inputs == NULL)
		status = CM2_ERR_NOMEM;
	if (status == CM2_OK && array_lights_create(array->chips,
	    &array->lights, NULL) != CM2_OK)
		status = CM2_ERR_NOMEM;
	for (uint32_t s = 0; s < params->sections && status == CM2_OK; s++) {
		array->section[s].written_rows = calloc(row_words,
		    sizeof(uint64_t));
		if (array->section[s].written_rows == NULL)
			status = CM2_ERR_NOMEM;
	}
	if (status != CM2_OK) {
		cm2_array_destroy(array);
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the array's state"));
	}
	cm2_inference_record_init(&array->sealed->record);
	for (int d = 0; d < ARRAY_DRIVER_COUNT; d++) {
		array->step.slots[d].value = array->drive_values +
		    (size_t)array->chips * 2 * (size_t)d;
		array->step.slots[d].driven = array->step.slots[d].value +
		    array->chips;
	}
	array->step.array = array;

	status = array->engine_ops->create(&array->params, &array->engine,
	    error);
	if (status != CM2_OK) {
		cm2_array_destroy(array);
		return (status);
	}
	*arrayp = array;
	return (CM2_OK);
}

/*
 * The packed engine is the fast path array-packed, whose reference is the
 * reference engine: with it off, every bundle runs on the definition.
 */
const array_engine_ops_t *
array_engine_for(const cm2_array_params_t *params)
{
	if (cm2_fastpath_enabled(params->fastpaths, CM2_FASTPATH_ARRAY_PACKED))
		return (&packed_engine_ops);
	return (&ref_engine_ops);
}

/*
 * A sink still attached is detached first, before anything is torn down,
 * so its trace ends with every bundle that executes before the destroy,
 * through the first stop or failure, as a lockstep run's does.
 */
void
cm2_array_destroy(cm2_array_t *array)
{
	if (array == NULL)
		return;
	if (array->sealed != NULL && array->sealed->traced)
		(void)cm2_array_trace_detach(array, NULL);
	if (array->engine != NULL)
		array->engine_ops->destroy(array->engine);
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++)
		free(array->section[s].written_rows);
	free(array->queue);
	free(array->step.data);
	free(array->step.check);
	free(array->step.error_codes);
	free(array->step.node_rows);
	free(array->drive_values);
	free(array->step.cube_pins);
	free(array->step.light_inputs);
	array_lights_destroy(array->lights);
	free(array->sealed);
	cm2_budget_release(array->params.budget, CM2_RESOURCE_HOST_MEMORY,
	    array->budget_charge);
	free(array);
}

const cm2_array_params_t *
cm2_array_parameters(const cm2_array_t *array)
{
	return (&array->params);
}

uint32_t
cm2_array_section_chips(const cm2_array_t *array)
{
	return (array->chips_per_section);
}

cm2_array_run_t
cm2_array_run_state(const cm2_array_t *array)
{
	return (array->run);
}

/*
 * The issue count is the same whether or not queued bundles have
 * executed, so reading it needs no drain.
 */
uint64_t
cm2_array_next_cycle(const cm2_array_t *array)
{
	return (array->next_issue);
}

bool
cm2_array_has_queued(const cm2_array_t *array)
{
	return (array->queue_count != 0);
}

cm2_status_t
cm2_array_issue(cm2_array_t *array, const cm2_bundle_t *bundle,
    cm2_array_issued_t *issued, cm2_error_t *error)
{
	array_bundle_t *entry;
	cm2_status_t status;

	if (array->run == CM2_ARRAY_FAILED)
		return (failure_status(array, error));
	status = bundle_acceptable(array, bundle, false, array->next_issue,
	    error);
	if (status != CM2_OK)
		return (status);
	if (array->next_issue >= CM2_ARRAY_CYCLE_LIMIT - 1)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a bundle at cycle %llu would take the cycle count to 2^63",
		    (unsigned long long)array->next_issue));
	array->generation++;
	if (array->run == CM2_ARRAY_RUNNING &&
	    array->queue_count == array->queue_capacity) {
		status = drain(array, array->next_issue, error);
		if (status != CM2_OK)
			return (status);
	}
	if (array->run == CM2_ARRAY_STOPPED) {
		issued->run = CM2_ARRAY_STOPPED;
		issued->may_stop = false;
		issued->may_raise_error = false;
		issued->idle = false;
		return (CM2_OK);
	}

	entry = queue_entry(array, array->queue_count);
	array_decode_bundle(array, bundle, array->next_issue, entry);
	add_queued_marks(array, entry);
	array->queue_count++;
	array->next_issue++;
	issued->run = array->run;
	issued->may_stop = entry->marks.may_stop;
	issued->may_raise_error = entry->marks.may_raise_error;
	issued->idle = entry->marks.idle;
	return (CM2_OK);
}

/*
 * Whether the array is quiescent for idle bundles that clock the sections
 * of a mask: such a bundle would change nothing but the cycle count and
 * those sections' counts of clocked bundles. In each of those sections no
 * error is pending and the last three bundles drove no sense output, and
 * every modeled part says it is idle. The other sections do not step, so
 * whatever they hold stays as it is on every path.
 */
static bool
array_quiescent(const cm2_array_t *array, uint8_t clocked)
{
	const array_bundle_outputs_t idle = { 0 };

	if (array->queue_count != 0)
		return (false);
	ARRAY_FOREACH_CLOCKED(s, clocked) {
		if (array->engine_ops->errors_pending(array->engine, s))
			return (false);
		for (int k = 0; k < 3; k++) {
			if (array_outputs_pack(
			    &array->section[s].pipeline.recent[k]) !=
			    array_outputs_pack(&idle))
				return (false);
		}
	}
	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		if (array->params.part_state[p] == CM2_ARRAY_PART_MODELED &&
		    !array->params.part_ops[p]->idle(
		    array->params.part_self[p]))
			return (false);
	}
	return (true);
}

/*
 * How many copies of an idle period start with a check for quiescence.
 * Once the bundles issued are idle, an array whose parts are idle is
 * quiescent for the period's sections within three bundles: each of
 * those sections' sense pipelines holds the outputs of its last three
 * clocked bundles, every bundle of the period clocks it, and the first
 * of them records any error pending there. Three bundles take at most
 * three copies, so the check at the start of the fourth copy is the last
 * one that can newly succeed. An array still not quiescent there has a
 * part that stays busy, and its copies are issued one by one.
 */
#define REPEAT_QUIESCENCE_CHECKS	4

/*
 * Issue count copies of the period, gathering the marks of every bundle
 * issued.
 *
 * Each of the first REPEAT_QUIESCENCE_CHECKS copies of an idle period is
 * issued on a drained array, whatever the fast paths. With
 * array-idle-skip on, once the array is quiescent at the start of one of
 * them, skip_idle_copies() takes the remaining copies, defined as equal
 * to issuing them; otherwise the copies are issued one by one and drained
 * at the end. Either way the copies have executed on return, so the run
 * state returned and the cycles issued and executed do not depend on the
 * fast path.
 *
 * A period with an active bundle is issued copy by copy as
 * cm2_array_issue() issues bundles: queued, run reporting only the stops
 * already executed, and every cycle of the repeat observable.
 */
cm2_status_t
cm2_array_repeat(cm2_array_t *array, const cm2_bundle_t *bundles,
    uint32_t period, uint64_t count, cm2_array_issued_t *issued,
    cm2_error_t *error)
{
	cm2_status_t status;
	bool idle, may_skip;

	if (array->run == CM2_ARRAY_FAILED)
		return (failure_status(array, error));
	status = repeat_check(array, bundles, period, count, error);
	if (status != CM2_OK)
		return (status);

	idle = period_idle(array, bundles, period);
	may_skip = idle && !array_audit_open(array) &&
	    cm2_fastpath_enabled(array->params.fastpaths,
	    CM2_FASTPATH_ARRAY_IDLE_SKIP);
	issued->run = array->run;
	issued->may_stop = false;
	issued->may_raise_error = false;
	issued->idle = idle;

	for (uint64_t copy = 0; copy < count; copy++) {
		bool early = idle && copy < REPEAT_QUIESCENCE_CHECKS;

		if (early) {
			status = drain(array, array->next_issue, error);
			if (status != CM2_OK)
				break;
			if (may_skip && array->run == CM2_ARRAY_RUNNING &&
			    array_quiescent(array, bundles[0].clocked)) {
				status = skip_idle_copies(array, bundles,
				    period, count - copy, issued, error);
				break;
			}
		}
		status = issue_copy(array, bundles, period, early, issued,
		    error);
		if (status != CM2_OK || issued->run != CM2_ARRAY_RUNNING)
			break;
	}
	if (status == CM2_OK)
		status = repeat_finish(array, idle, issued, error);
	return (status);
}

/*
 * What a repeat accepts, checked before it issues anything: a period of 1
 * to CM2_ARRAY_PERIOD_MAX canonical bundles that all clock the same
 * sections, and a count of periods that ends at or below
 * CM2_ARRAY_CYCLE_LIMIT - 1.
 */
static cm2_status_t
repeat_check(const cm2_array_t *array, const cm2_bundle_t *bundles,
    uint32_t period, uint64_t count, cm2_error_t *error)
{
	uint64_t cycles_left = CM2_ARRAY_CYCLE_LIMIT - 1 - array->next_issue;

	if (period < 1 || period > CM2_ARRAY_PERIOD_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a repeat's period is 1 to %u bundles, not %u",
		    CM2_ARRAY_PERIOD_MAX, period));
	if (count > cycles_left / period)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "repeat of %llu periods of %u bundles would take the cycle "
		    "count to 2^63", (unsigned long long)count, period));
	for (uint32_t b = 0; b < period; b++) {
		cm2_status_t status;

		status = bundle_acceptable(array, &bundles[b], true, b, error);
		if (status != CM2_OK)
			return (status);
		if (bundles[b].clocked != bundles[0].clocked)
			return (cm2_error_set(error, CM2_ERR_INTERNAL,
			    "bundle %u of the period clocks the sections 0x%x, "
			    "bundle 0 the sections 0x%x; a period has one mask",
			    b, bundles[b].clocked, bundles[0].clocked));
	}
	return (CM2_OK);
}

/*
 * What the array accepts of a bundle, before it changes anything: a
 * clocked mask that names one to all of the machine's sections, groups
 * in canonical form for it, and a canonical record in every clocked
 * section. A bad mask, groups not in canonical form and a record wider
 * than its members are all invalid input. The records of the sections
 * outside the mask are not read. A refusal names the bundle as the one
 * at cycle number or, in_period, as bundle number of the period.
 */
static cm2_status_t
bundle_acceptable(const cm2_array_t *array, const cm2_bundle_t *bundle,
    bool in_period, uint64_t number, cm2_error_t *error)
{
	uint32_t sections = array->params.sections;
	char what[64];

	if (!array_clocked_valid(bundle->clocked, sections)) {
		refused_bundle_name(in_period, number, what, sizeof(what));
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s clocks the sections 0x%x, which is not one to all of "
		    "the machine's %u sections", what, bundle->clocked,
		    sections));
	}
	_Static_assert(CM2_ARRAY_MAX_SECTIONS == 4,
	    "a refusal names the four groups");
	if (!cm2_bundle_groups_canonical(bundle)) {
		refused_bundle_name(in_period, number, what, sizeof(what));
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s names the groups %u %u %u %u, which are not the "
		    "canonical groups of the sections 0x%x", what,
		    bundle->group[0], bundle->group[1], bundle->group[2],
		    bundle->group[3], bundle->clocked));
	}
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		if (cm2_section_record_canonical(&bundle->section[s]))
			continue;
		refused_bundle_name(in_period, number, what, sizeof(what));
		return (cm2_error_set(error, CM2_ERR_INVALID, "%s: section "
		    "%u's record has a member wider than its width", what, s));
	}
	return (CM2_OK);
}

/*
 * A refused bundle as its refusal names it. Formatted only on refusal,
 * since bundle_acceptable() runs on every bundle issued.
 */
static void
refused_bundle_name(bool in_period, uint64_t number, char *what,
    size_t size)
{
	(void)snprintf(what, size, in_period ? "bundle %llu of the period" :
	    "the bundle at cycle %llu", (unsigned long long)number);
}

/*
 * Whether every bundle of the period is idle, by its idle mark
 * (array_bundle_marks()). Each bundle decodes into the queue's scratch
 * entry, which nothing else reads.
 */
static bool
period_idle(cm2_array_t *array, const cm2_bundle_t *bundles, uint32_t period)
{
	array_bundle_t *scratch = queue_entry(array, array->queue_capacity);

	for (uint32_t b = 0; b < period; b++) {
		array_decode_bundle(array, &bundles[b], array->next_issue,
		    scratch);
		if (!scratch->marks.idle)
			return (false);
	}
	return (true);
}

/*
 * Issue one copy of the period, draining the array before each bundle
 * when drain_each, and add each bundle's marks to issued. The copy ends
 * at the first bundle after which the array is not running, a stop it
 * has executed or a bundle it discarded, with issued->run set to that
 * state.
 */
static cm2_status_t
issue_copy(cm2_array_t *array, const cm2_bundle_t *bundles, uint32_t period,
    bool drain_each, cm2_array_issued_t *issued, cm2_error_t *error)
{
	cm2_array_issued_t bundle_marks;
	cm2_status_t status;

	for (uint32_t b = 0; b < period; b++) {
		if (drain_each) {
			status = drain(array, array->next_issue, error);
			if (status != CM2_OK)
				return (status);
		}
		status = cm2_array_issue(array, &bundles[b], &bundle_marks,
		    error);
		if (status != CM2_OK)
			return (status);
		add_issued_marks(issued, &bundle_marks);
		issued->run = bundle_marks.run;
		if (bundle_marks.run != CM2_ARRAY_RUNNING)
			return (CM2_OK);
	}
	return (CM2_OK);
}

/*
 * The end of a repeat. The copies of an idle period execute before the
 * call returns, so its run state is the executed one; those of an active
 * period stay queued.
 */
static cm2_status_t
repeat_finish(cm2_array_t *array, bool idle, cm2_array_issued_t *issued,
    cm2_error_t *error)
{
	cm2_status_t status;

	if (!idle)
		return (CM2_OK);
	status = drain(array, array->next_issue, error);
	if (status != CM2_OK)
		return (status);
	issued->run = array->run;
	return (CM2_OK);
}

/*
 * The idle shortcut, on a quiescent array at the start of a copy: the
 * declarations keep each idle bundle from changing anything but the cycle
 * count, so every copy of the period executes the same steps from the
 * same state. One copy is issued as the early copies are, drained before
 * each bundle, so it records what the period's bundles record; the cycle
 * count then advances past the other copies, which a trace sink receives
 * as one repeat.
 *
 * An idle bundle's actions declare no stop, but its record can carry
 * inference marks: a NOP that marks seq-start-at-zero is idle, records
 * the inference and, in strict mode, stops. Executing the first copy in
 * full keeps those records and strict stops; the run-state checks after
 * it end the repeat there, before any copy is skipped, should that copy
 * stop. The skipped copies are the same bundles from the same state, so
 * they would record only what the first copy recorded.
 */
static cm2_status_t
skip_idle_copies(cm2_array_t *array, const cm2_bundle_t *bundles,
    uint32_t period, uint64_t copies, cm2_array_issued_t *issued,
    cm2_error_t *error)
{
	const array_sealed_t *sealed = array->sealed;
	uint64_t skipped_from, skipped_cycles;
	cm2_status_t status;

	status = issue_copy(array, bundles, period, true, issued, error);
	if (status == CM2_OK)
		status = drain(array, array->next_issue, error);
	if (status != CM2_OK)
		return (status);
	issued->run = array->run;
	if (array->run != CM2_ARRAY_RUNNING || copies == 1)
		return (CM2_OK);

	/* repeat_check() kept copies times period below the cycle limit. */
	skipped_from = array->next_issue;
	skipped_cycles = (copies - 1) * period;
	array_skip_cycles(array, skipped_cycles);
	/*
	 * Every bundle of a period clocks the same sections. Their sense
	 * pipelines need no rotation: quiescence left each of their recent[]
	 * entries zero, and an idle bundle drives no output, so every
	 * rotation of the ring is the same.
	 */
	ARRAY_FOREACH_CLOCKED(s, bundles[0].clocked)
		array->section[s].pipeline.clocked += skipped_cycles;
	array->generation++;
	if (sealed->traced && sealed->trace.repeat != NULL)
		sealed->trace.repeat(sealed->trace.self, skipped_from,
		    copies - 1, period, array->params.sections, bundles);
	trace_sense(array);
	return (CM2_OK);
}

/*
 * Add one bundle's marks to a repeat's: it may stop or raise an error if
 * any bundle may, and is idle only if every bundle issued is, a bundle a
 * stopped array discards counting as not idle.
 */
static void
add_issued_marks(cm2_array_issued_t *issued, const cm2_array_issued_t *bundle)
{
	issued->may_stop = issued->may_stop || bundle->may_stop;
	issued->may_raise_error = issued->may_raise_error ||
	    bundle->may_raise_error;
	issued->idle = issued->idle && bundle->idle;
}

cm2_status_t
cm2_array_observe(cm2_array_t *array, uint64_t cycle, cm2_array_view_t *view,
    cm2_error_t *error)
{
	cm2_status_t status;

	if (array->run == CM2_ARRAY_FAILED)
		return (failure_status(array, error));
	if (cycle == CM2_ARRAY_NOW)
		cycle = array->next_issue;
	if (cycle < array->next_execute || cycle > array->next_issue)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "cycle %llu cannot be observed: the array has executed "
		    "to cycle %llu and been issued to cycle %llu",
		    (unsigned long long)cycle,
		    (unsigned long long)array->next_execute,
		    (unsigned long long)array->next_issue));
	status = drain(array, cycle, error);
	if (status != CM2_OK)
		return (status);
	array->generation++;
	view->array = array;
	view->cycle = array->next_execute;
	view->generation = array->generation;
	return (CM2_OK);
}

/*
 * The sample a microword in the view's cycle M takes: the global lines of
 * bundle M-2, the word of the latest READ at or before M-2, the error
 * lines of bundle M-3, where bundle M-j of the section is the j-th last
 * bundle that clocked it; or the halt sample the sequencer takes there,
 * the error lines of bundles M-3 to M-1. Each inference the value rests
 * on is recorded at cycle M; in strict mode the first, in registry order,
 * stops the array. A strict sample on an array already stopped records
 * nothing and keeps the stop it finds, so of several samples of one
 * observe the first to stop the array names the stop.
 */
cm2_status_t
cm2_array_sample(cm2_array_t *array, const cm2_array_view_t *view,
    cm2_array_output_t output, uint32_t section, uint16_t *value,
    cm2_error_t *error)
{
	bool rests_on[CM2_INFERENCE_COUNT] = { false };
	array_sealed_t *sealed = array->sealed;

	if (!view_current(view, error))
		return (CM2_ERR_INVALID);
	if (view->array != array)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the view is of another array"));
	if (section >= array->params.sections)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "section %u is beyond the machine's %u sections", section,
		    array->params.sections));
	if ((int)output < 0 || output > CM2_ARRAY_OUTPUT_HALT)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "no sense output %d", (int)output));

	*value = array_sample_value(array, output, section, rests_on);
	if (sealed->traced && sealed->trace.sample != NULL)
		sealed->trace.sample(sealed->trace.self, view->cycle, section,
		    output, *value);
	for (int i = 1; i < CM2_INFERENCE_COUNT; i++) {
		if (!rests_on[i])
			continue;
		if (array->params.strict) {
			array_stop_t stop = {
				.cycle = view->cycle,
				.reason = ARRAY_STOP_STRICT_INFERENCE,
				.chip = CM2_ARRAY_NO_CHIP,
				.action_rank = ARRAY_NO_ACTION_RANK,
				.inference = (cm2_inference_t)i,
			};

			if (array->run == CM2_ARRAY_RUNNING)
				stop_array(array, &stop, NULL);
			break;
		}
		cm2_inference_exercise(&sealed->record, (cm2_inference_t)i,
		    view->cycle);
	}
	return (CM2_OK);
}

uint16_t
array_sample_value(const cm2_array_t *array, cm2_array_output_t output,
    uint32_t section, bool rests_on[CM2_INFERENCE_COUNT])
{
	const array_section_pipeline_t *pipeline =
	    &array->section[section].pipeline;
	uint32_t next_entry = (uint32_t)(pipeline->clocked % 3);
	const array_bundle_outputs_t *back[4];
	uint16_t value;

	/*
	 * back[d] is the section's bundle M-d, the d-th last bundle that
	 * clocked it; recent[] holds the last three, the next one going to
	 * recent[clocked mod 3].
	 */
	for (uint32_t d = 1; d <= 3; d++)
		back[d] = &pipeline->recent[(next_entry + 3 - d) % 3];
	back[0] = NULL;

	switch (output) {
	case CM2_ARRAY_OUTPUT_GLOBAL:
		/*
		 * The chips' lines of bundle M-2 and a part's late lines
		 * of bundle M-3, one cycle later.
		 */
		value = (uint16_t)(back[2]->global_lines |
		    back[3]->late_global_lines);
		if (!back[2]->global_cycle || back[1]->global_cycle ||
		    (back[3]->global_cycle && back[3]->global_lines != 0))
			rests_on[CM2_INFERENCE_GLOBAL_LINE_TIMING] = true;
		if (back[3]->late_global_lines != 0)
			rests_on[CM2_INFERENCE_SPRINT_OUTPUTS] = true;
		if (section_halves(array) == 0x3 &&
		    (value & 1) != ((value >> 1) & 1))
			rests_on[CM2_INFERENCE_SECTION_HALVES] = true;
		return (value);
	case CM2_ARRAY_OUTPUT_READ_DATA:
		if (back[2]->read != CM2_ARRAY_READ_NONE) {
			value = back[2]->read_data;
			if (back[2]->read == CM2_ARRAY_READ_UNDRIVEN)
				rests_on[CM2_INFERENCE_UNDRIVEN_BUS_ONES] =
				    true;
		} else if (back[3]->read != CM2_ARRAY_READ_NONE) {
			value = back[3]->read_data;
			if (back[3]->read == CM2_ARRAY_READ_UNDRIVEN)
				rests_on[CM2_INFERENCE_UNDRIVEN_BUS_ONES] =
				    true;
		} else {
			value = pipeline->rdata;
			if (pipeline->rdata_undriven)
				rests_on[CM2_INFERENCE_UNDRIVEN_BUS_ONES] =
				    true;
		}
		/*
		 * Only where bundle M-3 is a READ and M-2 is not does a
		 * latency of 3 with RDATA reloaded every cycle give the same
		 * word.
		 */
		if (!(back[3]->read != CM2_ARRAY_READ_NONE &&
		    back[2]->read == CM2_ARRAY_READ_NONE))
			rests_on[CM2_INFERENCE_READ_DATA_TIMING] = true;
		return (value);
	case CM2_ARRAY_OUTPUT_ERROR:
		value = back[3]->error_lines;
		if (back[1]->error_lines != 0 || back[2]->error_lines != 0 ||
		    back[3]->error_lines != 0)
			rests_on[CM2_INFERENCE_ERROR_SENSE_PATH] = true;
		if (section_halves(array) == 0x3 &&
		    (value & 1) != ((value >> 1) & 1))
			rests_on[CM2_INFERENCE_SECTION_HALVES] = true;
		return (value);
	case CM2_ARRAY_OUTPUT_HALT:
		/*
		 * The lines the section's error latch would take in its
		 * next three clocked cycles. Nonzero, they rest on whether
		 * an unclocked section keeps them pending.
		 */
		value = (uint16_t)(back[1]->error_lines |
		    back[2]->error_lines | back[3]->error_lines);
		if (value != 0)
			rests_on[CM2_INFERENCE_HALTED_SECTION_UNCLOCKED] =
			    true;
		return (value);
	}
	cm2_fatal("sense output %d out of range", (int)output);
}

/*
 * The one read through a view behind cm2_array_read() and
 * cm2_array_read_observation(): they differ only in whether an
 * observation-only field is served.
 */
static cm2_status_t
read_through_view(const cm2_array_view_t *view, const cm2_array_item_t *item,
    bool observation, uint64_t *value, cm2_error_t *error)
{
	const cm2_array_field_info_t *info;
	cm2_status_t status;

	if (!view_current(view, error))
		return (CM2_ERR_INVALID);
	status = array_item_check(view->array, item, false, 0, error);
	if (status != CM2_OK)
		return (status);
	info = cm2_array_field_info(item->kind, item->field);
	if (info->observation_only && !observation)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "%s %s is observation-only state, which no holder of a "
		    "view reads", cm2_array_item_kind_name(item->kind),
		    info->name));
	*value = array_read_item(view->array, item);
	return (CM2_OK);
}

cm2_status_t
cm2_array_read(const cm2_array_view_t *view, const cm2_array_item_t *item,
    uint64_t *value, cm2_error_t *error)
{
	return (read_through_view(view, item, false, value, error));
}

cm2_status_t
cm2_array_read_observation(const cm2_array_view_t *view,
    const cm2_array_item_t *item, uint64_t *value, cm2_error_t *error)
{
	return (read_through_view(view, item, true, value, error));
}

cm2_status_t
cm2_array_read_lights(const cm2_array_view_t *view, uint32_t first,
    uint32_t count, cm2_light_reading_t *out, cm2_error_t *error)
{
	if (!view_current(view, error))
		return (CM2_ERR_INVALID);
	if (first > view->array->chips || count > view->array->chips - first)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "lights %u and %u after it: the machine has %u", first,
		    count, view->array->chips));
	array_lights_read_run(view->array, view->cycle, first, count, out);
	return (CM2_OK);
}

/*
 * The one caller of a part's settle hook. Between bundles the pipeline's
 * counts are every section's clock, and settling to them brings a part
 * that keeps work in flight lazily to its canonical state; a part without
 * the hook is canonical after every commit.
 */
const void *
array_part_settled(cm2_array_t *array, cm2_array_part_t part)
{
	uint64_t clocks[CM2_ARRAY_MAX_SECTIONS] = { 0 };
	const cm2_array_part_ops_t *ops;

	if ((int)part < 0 || part >= CM2_ARRAY_PART_COUNT)
		cm2_fatal("array_part_settled: part %d out of range",
		    (int)part);
	if (array->params.part_state[part] != CM2_ARRAY_PART_MODELED)
		return (NULL);
	if (array->stepping) {
		/*
		 * Fail the step, not just the array, so the step's end
		 * discards it instead of committing it.
		 */
		array_fail(&array->step, "part %s was read during a step",
		    cm2_array_part_name(part));
		return (NULL);
	}
	ops = array->params.part_ops[part];
	if (ops->settle != NULL) {
		for (uint32_t s = 0; s < array->params.sections; s++)
			clocks[s] = array->section[s].pipeline.clocked;
		ops->settle(array->params.part_self[part], clocks);
	}
	return (array->params.part_self[part]);
}

cm2_status_t
array_part_settled_at(const cm2_array_view_t *view, cm2_array_part_t part,
    const void **selfp, cm2_error_t *error)
{
	const void *self;

	if (!view_current(view, error))
		return (CM2_ERR_INVALID);
	if ((int)part < 0 || part >= CM2_ARRAY_PART_COUNT ||
	    view->array->params.part_state[part] != CM2_ARRAY_PART_MODELED)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the machine has no modeled part %d", (int)part));
	self = array_part_settled(view->array, part);
	if (self == NULL)
		return (failure_status(view->array, error));
	*selfp = self;
	return (CM2_OK);
}

cm2_status_t
cm2_array_read_stop(const cm2_array_view_t *view,
    cm2_array_stop_info_t *stop, cm2_error_t *error)
{
	if (!view_current(view, error))
		return (CM2_ERR_INVALID);
	if (view->array->run != CM2_ARRAY_STOPPED)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the array has not stopped"));
	array_stop_info(&view->array->stop, stop);
	return (CM2_OK);
}

void
array_stop_info(const array_stop_t *stop, cm2_array_stop_info_t *info)
{
	info->cycle = stop->cycle;
	info->reason_value = (uint32_t)stop->reason;
	info->reason = array_stop_reasons[stop->reason].name;
	info->description = array_stop_reasons[stop->reason].description;
	info->chip = stop->chip;
	info->action = stop->action_name;
	info->detail = stop->detail;
	info->part = stop->reason == ARRAY_STOP_PART_UNMODELED &&
	    stop->action_name != NULL ? cm2_array_part_name(stop->part) : NULL;
	info->inference = stop->inference;
}

uint64_t
array_read_item(const cm2_array_t *array, const cm2_array_item_t *item)
{
	if (array_item_is_light(item))
		return (array_lights_read_item(array, item));
	return (read_step_item(array, item));
}

/*
 * One of the step driver's section fields, as the latches hold it: every
 * section field but the lights' last strobe cycle, which lights.c keeps.
 */
static uint64_t
latch_field(const array_section_latches_t *latches,
    cm2_array_section_field_t field)
{
	switch (field) {
	case CM2_ARRAY_SECTION_ALU_SUM:
		return (latches->alu_sum);
	case CM2_ARRAY_SECTION_ALU_CARRY:
		return (latches->alu_carry);
	case CM2_ARRAY_SECTION_EDGE:
		return (latches->edge ? 1 : 0);
	case CM2_ARRAY_SECTION_ALU_SUM_SOURCE:
		return (latches->alu_sum_source);
	case CM2_ARRAY_SECTION_COND_SOURCE:
		return (latches->cond_source);
	case CM2_ARRAY_SECTION_ROUTER_PENDING:
		return (latches->router_pending);
	case CM2_ARRAY_SECTION_LIGHT_LATCHED_AT:
	case CM2_ARRAY_SECTION_FIELD_COUNT:
		break;
	}
	cm2_fatal("section field %d is not the step driver's", (int)field);
}

/*
 * An element of the state a step function may read: any but the lights'
 * observation-only fields, which array_read_item() routes to lights.c.
 * array_step_read() calls it directly, having refused those fields, so a
 * part's read, made for every chip of a ROUTE, does not look the field up
 * twice.
 */
static uint64_t
read_step_item(const cm2_array_t *array, const cm2_array_item_t *item)
{
	const array_section_state_t *state;

	switch (item->kind) {
	case CM2_ARRAY_ITEM_MEMORY:
	case CM2_ARRAY_ITEM_PLANE:
	case CM2_ARRAY_ITEM_CHIP:
		return (array->engine_ops->read(array->engine, item));
	case CM2_ARRAY_ITEM_SECTION:
		state = &array->section[item->section];
		return (latch_field(&state->latches,
		    (cm2_array_section_field_t)item->field));
	case CM2_ARRAY_ITEM_WRITTEN:
		return (written_get(array, item->section,
		    (cm2_array_written_t)item->field, item->row) ? 1 : 0);
	case CM2_ARRAY_ITEM_PIPELINE:
		state = &array->section[item->section];
		if (item->field == CM2_ARRAY_PIPELINE_RDATA)
			return (CM2_ARRAY_RDATA_PACK(state->pipeline.rdata,
			    state->pipeline.rdata_undriven ? 1 : 0));
		if (item->field == CM2_ARRAY_PIPELINE_CLOCKED)
			return (state->pipeline.clocked);
		return (array_outputs_pack(
		    &state->pipeline.recent[item->entry]));
	case CM2_ARRAY_ITEM_COUNTER:
		if (item->field == CM2_ARRAY_COUNTER_CYCLE)
			return (array->next_execute);
		if (item->field == CM2_ARRAY_COUNTER_PAGES_COMMITTED)
			return (array->engine_ops->pages_committed(
			    array->engine));
		return (array->counters[item->field]);
	case CM2_ARRAY_ITEM_KIND_COUNT:
		break;
	}
	cm2_fatal("item kind %d field %u has no reader", (int)item->kind,
	    item->field);
}

/*
 * A part that settles holds its state settled to each section's count of
 * clocked bundles and keeps work in flight by it, so in a machine that
 * models one the count runs forward only: a restore that takes a section's
 * count below its current value is refused. A fresh machine's counts are
 * 0, so a snapshot or a trace restored into one never meets the rule.
 */
static cm2_status_t
check_clocked_forward(const cm2_array_t *array, uint32_t section,
    uint64_t value, cm2_error_t *error)
{
	uint64_t clocked = array->section[section].pipeline.clocked;

	if (value >= clocked)
		return (CM2_OK);
	for (uint32_t p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		if (array->params.part_state[p] == CM2_ARRAY_PART_MODELED &&
		    array->params.part_ops[p]->settle != NULL)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "pipeline section %u clocked: %llu is below the "
			    "count %llu, and the %s part, which settles to "
			    "the count, keeps time by it", section,
			    (unsigned long long)value,
			    (unsigned long long)clocked,
			    cm2_array_part_name((cm2_array_part_t)p)));
	}
	return (CM2_OK);
}

/*
 * Restore one element through the function that writes it in execution,
 * after executing what is queued. A refusal restores nothing; the mark
 * summary follows what was stored.
 */
cm2_status_t
cm2_array_restore(cm2_array_t *array, const cm2_array_item_t *item,
    uint64_t value, cm2_error_t *error)
{
	array_section_state_t *state;
	array_bundle_outputs_t outputs;
	cm2_status_t status;

	if (array->run == CM2_ARRAY_FAILED)
		return (failure_status(array, error));
	status = drain(array, array->next_issue, error);
	if (status != CM2_OK)
		return (status);
	if (array->run == CM2_ARRAY_STOPPED)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the array is stopped (%s at cycle %llu) and takes no "
		    "restores", array_stop_reasons[array->stop.reason].name,
		    (unsigned long long)array->stop.cycle));
	array->generation++;
	status = array_item_check(array, item, true, value, error);
	if (status != CM2_OK)
		return (status);
	/* An I/O line has three states in its two bits. */
	if (item->kind == CM2_ARRAY_ITEM_CHIP &&
	    item->field == CM2_ARRAY_CHIP_IO_LINE &&
	    value > ARRAY_IO_LINE_HIGH)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "machine chip %u io-line: %llu is not a line state",
		    item->chip, (unsigned long long)value));
	array_audit_restoring(array);
	if (array_item_is_light(item)) {
		array_lights_restore(array, item, value);
		goto restored;
	}
	switch (item->kind) {
	case CM2_ARRAY_ITEM_MEMORY:
	case CM2_ARRAY_ITEM_PLANE:
	case CM2_ARRAY_ITEM_CHIP:
		status = array->engine_ops->restore(array->engine, item, value,
		    error);
		if (status != CM2_OK)
			return (status);
		array->marks.parity_chips =
		    array->engine_ops->parity_chips(array->engine);
		break;
	case CM2_ARRAY_ITEM_SECTION:
		state = &array->section[item->section];
		switch ((cm2_array_section_field_t)item->field) {
		case CM2_ARRAY_SECTION_ALU_SUM:
			state->latches.alu_sum = (uint8_t)value;
			break;
		case CM2_ARRAY_SECTION_ALU_CARRY:
			state->latches.alu_carry = (uint8_t)value;
			break;
		case CM2_ARRAY_SECTION_EDGE:
			state->latches.edge = value != 0;
			break;
		case CM2_ARRAY_SECTION_ALU_SUM_SOURCE:
			state->latches.alu_sum_source =
			    (cm2_array_alu_sum_source_t)value;
			break;
		case CM2_ARRAY_SECTION_COND_SOURCE:
			if (value > CM2_ARRAY_COND_LOADI_UNMATCHED_SAME_WORD)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "machine section %u cond-source: %llu is "
				    "not a source", item->section,
				    (unsigned long long)value));
			state->latches.cond_source =
			    (cm2_array_cond_source_t)value;
			break;
		case CM2_ARRAY_SECTION_ROUTER_PENDING:
			if ((value & CM2_ARRAY_ROUTER_PENDING_CUBE_MASK) != 0 &&
			    (value & CM2_ARRAY_ROUTER_PENDING_STORE) == 0)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "machine section %u router-pending: 0x%llx "
				    "holds a STORE's CUBE field without the "
				    "STORE", item->section,
				    (unsigned long long)value));
			state->latches.router_pending = (uint8_t)value;
			break;
		case CM2_ARRAY_SECTION_LIGHT_LATCHED_AT:
		case CM2_ARRAY_SECTION_FIELD_COUNT:
			cm2_fatal("section field %u is not the driver's",
			    item->field);
		}
		break;
	case CM2_ARRAY_ITEM_WRITTEN:
		written_set(array, item->section,
		    (cm2_array_written_t)item->field, item->row, value != 0);
		break;
	case CM2_ARRAY_ITEM_PIPELINE:
		state = &array->section[item->section];
		if (item->field == CM2_ARRAY_PIPELINE_RDATA) {
			bool undriven = (value >> 16) != 0;

			if (undriven && (value & 0xffff) != 0xffff)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "pipeline section %u rdata: a word from an "
				    "undriven bus is 0xffff", item->section));
			state->pipeline.rdata = (uint16_t)value;
			state->pipeline.rdata_undriven = undriven;
			break;
		}
		if (item->field == CM2_ARRAY_PIPELINE_CLOCKED) {
			/*
			 * A section is clocked at most once per bundle, so its
			 * count stays at or below the cycle count, whose range
			 * it thereby shares on every path.
			 */
			if (value > array->next_execute)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "pipeline section %u clocked: %llu is "
				    "above the cycle count %llu", item->section,
				    (unsigned long long)value,
				    (unsigned long long)array->next_execute));
			status = check_clocked_forward(array, item->section,
			    value, error);
			if (status != CM2_OK)
				return (status);
			state->pipeline.clocked = value;
			break;
		}
		array_outputs_unpack(value, &outputs);
		if (!outputs_canonical(array, &outputs))
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "pipeline section %u entry %u: 0x%llx is not a "
			    "canonical entry", item->section, item->entry,
			    (unsigned long long)value));
		state->pipeline.recent[item->entry] = outputs;
		break;
	case CM2_ARRAY_ITEM_COUNTER:
		if (value >= CM2_ARRAY_CYCLE_LIMIT)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "counter cycle: 0x%llx is 2^63 or more",
			    (unsigned long long)value));
		for (uint32_t s = 0; s < array->params.sections; s++) {
			uint64_t clocked = array->section[s].pipeline.clocked;

			if (value < clocked)
				return (cm2_error_set(error, CM2_ERR_INVALID,
				    "counter cycle: %llu is below section %u's "
				    "count of clocked bundles, %llu",
				    (unsigned long long)value, s,
				    (unsigned long long)clocked));
		}
		array->next_execute = value;
		array->next_issue = value;
		break;
	case CM2_ARRAY_ITEM_KIND_COUNT:
		cm2_fatal("item kind out of range");
	}

restored:
	if (array->sealed->traced && array->sealed->trace.restore != NULL)
		array->sealed->trace.restore(array->sealed->trace.self, item,
		    value);
	return (CM2_OK);
}

/*
 * Attach a trace sink to a running array: it receives the header, then
 * the state as restore records, one per canonical element that differs
 * from its power-up value, then the inference record entry by entry, so
 * that a trace starts from everything the run's end depends on. A stopped
 * array is refused: a trace cannot show a stop that came before it.
 *
 * The queue drains before the sink is installed, so the bundles issued
 * before the attachment execute untraced, as lockstep executed them
 * before it, and the state and record the sink receives include them.
 * A second sink is refused before anything executes: the sink attached
 * when a bundle was issued is the one that must receive it.
 */
cm2_status_t
cm2_array_trace_attach(cm2_array_t *array, const cm2_array_trace_sink_t *sink,
    cm2_error_t *error)
{
	cm2_status_t status;

	if (array->run == CM2_ARRAY_FAILED)
		return (failure_status(array, error));
	if (sink->begin == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a trace sink needs its begin hook"));
	if (array->sealed->traced)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a trace sink is already attached; an array takes one at "
		    "a time"));
	status = drain(array, array->next_issue, error);
	if (status != CM2_OK)
		return (status);
	/* A trace starts from a running machine: it cannot show a past stop. */
	if (array->run == CM2_ARRAY_STOPPED)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the array is stopped (%s at cycle %llu) and takes no "
		    "trace sink", array_stop_reasons[array->stop.reason].name,
		    (unsigned long long)array->stop.cycle));
	if (sink->accept != NULL) {
		status = sink->accept(sink->self, array, error);
		if (status != CM2_OK)
			return (status);
	}
	array->generation++;
	array->sealed->trace = *sink;
	array->sealed->traced = true;
	sink->begin(sink->self, array);
	if (sink->restore != NULL)
		(void)array_canonical_state(array, visit_trace_restore,
		    &array->sealed->trace, ARRAY_STATE_CHANGED_ONLY);
	if (sink->inference != NULL)
		trace_inference_record(array);
	return (CM2_OK);
}

/* The trace sink's restore hook as a walk's visitor, which never stops. */
static bool
visit_trace_restore(void *self, const cm2_array_item_t *item, uint64_t value)
{
	const cm2_array_trace_sink_t *sink = self;

	sink->restore(sink->self, item, value);
	return (true);
}

/*
 * The machine's inference record, entry by entry in registry order: what
 * a run has rested on before a sink attached, which a replay of the
 * sink's trace must start from as it starts from the state. The attach
 * has drained the queue, and the record is read through its one reader
 * here too.
 */
static void
trace_inference_record(cm2_array_t *array)
{
	const cm2_array_trace_sink_t *sink = &array->sealed->trace;
	cm2_inference_record_t record;
	uint64_t cycle;

	cm2_array_inferences(array, &record);
	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		if (cm2_inference_exercised(&record, (cm2_inference_t)i,
		    &cycle))
			sink->inference(sink->self, (cm2_inference_t)i, cycle);
	}
}

/*
 * Restore one entry of the inference record. A stopped array takes it:
 * the record is not part of the state a stop freezes, and a trace writes
 * an entry recorded after its stop as a restore after the stop. The
 * arguments are checked before the queue drains, so a refusal executes
 * nothing and changes nothing.
 */
cm2_status_t
cm2_array_restore_inference(cm2_array_t *array, cm2_inference_t inference,
    uint64_t cycle, cm2_error_t *error)
{
	cm2_status_t status;

	if (array->run == CM2_ARRAY_FAILED)
		return (failure_status(array, error));
	if (!inference_in_registry(inference, error))
		return (CM2_ERR_INVALID);
	if (cycle >= CM2_ARRAY_CYCLE_LIMIT)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "inference %s: cycle 0x%llx is 2^63 or more",
		    cm2_inference_info(inference)->name,
		    (unsigned long long)cycle));

	status = drain(array, array->next_issue, error);
	if (status != CM2_OK)
		return (status);
	array->generation++;
	write_inference_entry(array, inference, cycle);
	return (CM2_OK);
}

/*
 * Record an inference for work outside the array's steps, at the next
 * cycle to issue, after every bundle issued before it has executed, as in
 * lockstep, so the record and a trace see the entry after those bundles'
 * own. No caller queues a bundle that can stop ahead of it, so a stop met
 * while draining is an internal error. On a stopped array nothing is
 * queued, and the entry joins the record without resuming the array.
 */
cm2_status_t
cm2_array_record_inference(cm2_array_t *array, cm2_inference_t inference,
    cm2_error_t *error)
{
	cm2_array_run_t run_before;
	cm2_status_t status;

	if (array->run == CM2_ARRAY_FAILED)
		return (failure_status(array, error));
	if (!inference_in_registry(inference, error))
		return (CM2_ERR_INVALID);

	run_before = array->run;
	status = drain(array, array->next_issue, error);
	if (status != CM2_OK)
		return (status);
	if (run_before == CM2_ARRAY_RUNNING &&
	    array->run == CM2_ARRAY_STOPPED) {
		fail_array(array, CM2_ERR_INTERNAL, "recording inference %s: "
		    "a queued bundle stopped at cycle %llu (%s), but no bundle "
		    "that can stop may be queued ahead of a recording",
		    cm2_inference_info(inference)->name,
		    (unsigned long long)array->stop.cycle,
		    array_stop_reasons[array->stop.reason].name);
		return (cm2_error_set(error, CM2_ERR_INTERNAL, "%s",
		    array->failure));
	}

	array->generation++;
	write_inference_entry(array, inference, array->next_issue);
	return (CM2_OK);
}

/* Whether an inference is one of the registry's, CM2_INFERENCE_NONE not. */
static bool
inference_in_registry(cm2_inference_t inference, cm2_error_t *error)
{
	if ((int)inference > (int)CM2_INFERENCE_NONE &&
	    inference < CM2_INFERENCE_COUNT)
		return (true);
	(void)cm2_error_set(error, CM2_ERR_INVALID,
	    "inference %d is not in the registry", (int)inference);
	return (false);
}

/*
 * Write one entry of the machine's inference record and hand it to the
 * trace sink: the one way the record changes outside a step or a sample,
 * so that a trace holds every entry and its replay ends with the same
 * record.
 */
static void
write_inference_entry(cm2_array_t *array, cm2_inference_t inference,
    uint64_t cycle)
{
	array_sealed_t *sealed = array->sealed;

	cm2_inference_exercise(&sealed->record, inference, cycle);
	if (sealed->traced && sealed->trace.inference != NULL)
		sealed->trace.inference(sealed->trace.self, inference, cycle);
}

/*
 * The one reader of the machine's inference record. A read with a bundle
 * queued would miss the entries that bundle has yet to record, which a
 * lockstep run would already hold, and a failed array's record is
 * unspecified; either is a bug in the caller, which must observe the
 * array at CM2_ARRAY_NOW first, so it stops the process rather than
 * return a record no lockstep run would give.
 */
void
cm2_array_inferences(const cm2_array_t *array, cm2_inference_record_t *record)
{
	if (array->run == CM2_ARRAY_FAILED)
		cm2_fatal("the inference record of a failed array was read "
		    "(%s: %s)", cm2_status_name(array->failure_status),
		    array->failure);
	if (array->queue_count != 0)
		cm2_fatal("the inference record was read with %u bundles "
		    "queued; the reader must observe the array at "
		    "CM2_ARRAY_NOW first", array->queue_count);
	*record = array->sealed->record;
}

/*
 * End a sink's attachment where the queue is empty: the queued bundles
 * execute with the sink still attached, through the first stop or
 * failure, after which the rest are discarded, so the sink receives each
 * bundle that lockstep would have executed before the detach, and only
 * then is it removed, whatever the drain returned. The drain runs with no sink
 * attached too, and every call makes every view stale, so what a detach
 * leaves never depends on whether a sink was there. A failed array has
 * nothing queued, and the sink is removed with nothing drained.
 */
cm2_status_t
cm2_array_trace_detach(cm2_array_t *array, cm2_error_t *error)
{
	array_sealed_t *sealed = array->sealed;
	cm2_status_t status;

	if (array->run == CM2_ARRAY_FAILED)
		status = failure_status(array, error);
	else
		status = drain(array, array->next_issue, error);
	array->generation++;
	sealed->traced = false;
	bzero(&sealed->trace, sizeof(sealed->trace));
	return (status);
}

/*
 * Call visit for every element of the canonical state. The walk holds no
 * list of its own: membership, index ranges and order all come from the
 * item tables, so a field marked canonical in a table is visited with no
 * edit here. It goes kind by kind in the order of cm2_array_item_kind_t
 * and field by field in table order, skips fields not marked canonical,
 * and visits each field's elements as visit_field() describes.
 *
 * The counter kind is first in that order, so a copy restored in walk
 * order sets the cycle count before the counts of clocked bundles that
 * restore bounds by it; the assertion below keeps it first.
 *
 * `which` selects, it does not enumerate: ARRAY_STATE_CHANGED_ONLY skips
 * elements at their power-up value, and ARRAY_STATE_NO_MEMORY skips the
 * memory kind. A visitor that returns false ends the walk at once.
 */
bool
array_canonical_state(const cm2_array_t *array, array_state_visit_t *visit,
    void *self, unsigned int which)
{
	const canonical_walk_t walk = {
		.array = array,
		.visit = visit,
		.self = self,
		.changed_only = (which & ARRAY_STATE_CHANGED_ONLY) != 0,
	};
	bool with_memory = (which & ARRAY_STATE_NO_MEMORY) == 0;

	_Static_assert(CM2_ARRAY_ITEM_COUNTER < CM2_ARRAY_ITEM_PIPELINE,
	    "the walk restores the cycle count before the counts it bounds");

	for (int k = 0; k < CM2_ARRAY_ITEM_KIND_COUNT; k++) {
		cm2_array_item_kind_t kind = (cm2_array_item_kind_t)k;
		uint32_t fields = cm2_array_field_count(kind);

		if (kind == CM2_ARRAY_ITEM_MEMORY && !with_memory)
			continue;
		for (uint32_t field = 0; field < fields; field++) {
			if (cm2_array_field_info(kind, field)->canonical &&
			    !visit_field(&walk, kind, field))
				return (false);
		}
	}
	return (true);
}

/*
 * The number of elements a whole walk visits (which 0): for each
 * canonical field, the product of its four index ranges, the ones
 * visit_field() steps through.
 */
uint64_t
array_canonical_count(const cm2_array_t *array)
{
	static const uint32_t indices[] = { CM2_ARRAY_USES_CHIP,
	    CM2_ARRAY_USES_ROW, CM2_ARRAY_USES_SECTION, CM2_ARRAY_USES_ENTRY };
	uint64_t count = 0;

	for (int k = 0; k < CM2_ARRAY_ITEM_KIND_COUNT; k++) {
		cm2_array_item_kind_t kind = (cm2_array_item_kind_t)k;
		uint32_t fields = cm2_array_field_count(kind);

		for (uint32_t field = 0; field < fields; field++) {
			uint64_t elements = 1;

			if (!cm2_array_field_info(kind, field)->canonical)
				continue;
			for (size_t i = 0; i < CM2_NITEMS(indices); i++) {
				array_index_range_t range =
				    array_field_index_range(array, kind, field,
				    indices[i]);

				elements *= range.end - range.first;
			}
			count += elements;
		}
	}
	return (count);
}

/*
 * Every element of one canonical field: each tuple of its indices, chip,
 * then row, then section, then entry, each over the range
 * array_field_index_range() gives it. array_item_check() takes its ranges
 * from the same function, so the walk visits exactly the elements whose
 * indices a read or a restore accepts. An index the field does not use has
 * the range 0 to 1.
 *
 * The item steps through the tuples like an odometer: the entry advances
 * fastest, and an index that passes the end of its range returns to its
 * first value and carries into the index before it. One step per element
 * keeps the walk cheap where it matters, in the written bits of every
 * memory row, which a differential run walks after every bundle.
 */
static bool
visit_field(const canonical_walk_t *walk, cm2_array_item_kind_t kind,
    uint32_t field)
{
	const cm2_array_t *array = walk->array;
	array_index_range_t chips = array_field_index_range(array, kind, field,
	    CM2_ARRAY_USES_CHIP);
	array_index_range_t rows = array_field_index_range(array, kind, field,
	    CM2_ARRAY_USES_ROW);
	array_index_range_t sections = array_field_index_range(array, kind,
	    field, CM2_ARRAY_USES_SECTION);
	array_index_range_t entries = array_field_index_range(array, kind,
	    field, CM2_ARRAY_USES_ENTRY);
	cm2_array_item_t item = {
		.kind = kind, .field = field, .chip = chips.first,
		.row = rows.first, .section = sections.first,
		.entry = entries.first,
	};

	/* An empty range leaves the field no element on this machine. */
	if (chips.first == chips.end || rows.first == rows.end ||
	    sections.first == sections.end || entries.first == entries.end)
		return (true);
	for (;;) {
		if (!visit_element(walk, &item))
			return (false);
		if (++item.entry < entries.end)
			continue;
		item.entry = entries.first;
		if (++item.section < sections.end)
			continue;
		item.section = sections.first;
		if (++item.row < rows.end)
			continue;
		item.row = rows.first;
		if (++item.chip < chips.end)
			continue;
		return (true);
	}
}

/*
 * One element: read it and, unless the walk skips its value, visit it;
 * whether the walk goes on.
 */
static bool
visit_element(const canonical_walk_t *walk, const cm2_array_item_t *item)
{
	uint64_t value = array_read_item(walk->array, item);

	if (walk->changed_only &&
	    value == array_item_power_up(walk->array, item))
		return (true);
	return (walk->visit(walk->self, item, value));
}

/* The inspection side of the step interface, for parts. */

const array_cycle_t *
array_step_cycle(const array_step_t *step)
{
	return (step->cycle);
}

const array_selection_t *
array_step_selection(const array_step_t *step)
{
	return (&step->cycle->selection[step->section]);
}

uint32_t
array_step_section(const array_step_t *step)
{
	return (step->section);
}

/*
 * The step functions that take a chip or a section index check it here,
 * in three validators: one for a chip, one for a section and one for the
 * whole machine. Each checks bounds first, so no index outside the
 * machine, CM2_ARRAY_NO_CHIP among them, reaches an array an accessor
 * indexes; then it applies the caller's reach (step_reach()). A refusal
 * fails the array, naming the caller and what it asked for.
 */

/*
 * What an index is for:
 * - to read state before the step, which a caller may do within its
 *   reach, in any section: a section the bundle does not clock keeps its
 *   state, so that state is defined;
 * - to read what the step itself decodes or resolves for a chip (its
 *   cycle, its memory lanes), which exists only in a section the bundle
 *   clocks: an unclocked section has no cycle and drives and resolves
 *   nothing, so a read there is refused whatever the fast paths left in
 *   the step's arrays;
 * - to act on a chip, which every caller does only in the section its
 *   step serves, always a clocked one: raise a stop or an error, record
 *   an inference, drive the chip's error pin, or read the error codes
 *   the step itself has raised, which are complete only for the section
 *   being received.
 */
typedef enum step_use {
	STEP_READ,
	STEP_READ_CLOCKED,
	STEP_ACT
} step_use_t;

/* What the step's caller may reach, by its kind, its reach and its use. */
typedef struct step_reach {
	const char	*caller;	/* for diagnostics */
	bool		 own_section;	/* only the step's section */
	bool		 own_range;	/* only the chips of the step's range */
} step_reach_t;

/*
 * The reach rules. The step driver reads everything. The chips reach
 * their own section. A part of reach CM2_ARRAY_REACH_OWN_SECTION reads
 * its range's section only, and a part whose action in the cycle is
 * node-local reads only the chips of its range, since a word beyond
 * them may belong to another range's step on a parallel path. Every
 * caller acts only in its step's section, and a node-local part only in
 * its range.
 */
static step_reach_t
step_reach(const array_step_t *step, step_use_t use)
{
	const cm2_array_t *array = step->array;
	step_reach_t reach = { .own_section = use == STEP_ACT };

	if (step->caller == ARRAY_CALLER_DRIVER) {
		reach.caller = "the step driver";
	} else if (step->caller == ARRAY_CALLER_CHIPS) {
		reach.caller = "the chips";
		reach.own_section = true;
	} else if (step->caller == ARRAY_CALLER_LIGHTS) {
		/* The lights' action is node-local in its own section. */
		reach.caller = "the front-panel lights";
		reach.own_section = true;
		reach.own_range = true;
	} else {
		const array_part_cycle_t *slot =
		    &step->cycle->parts.slot[step->caller];

		reach.caller = cm2_array_part_name(
		    (cm2_array_part_t)step->caller);
		reach.own_section = reach.own_section ||
		    array->params.part_ops[step->caller]->reach ==
		    CM2_ARRAY_REACH_OWN_SECTION;
		/*
		 * A part reached through a value read is held to the reading
		 * chips' action, and otherwise to its own slot's.
		 */
		if (step->value_action != NULL)
			reach.own_range = step->value_action->node_local;
		else
			reach.own_range = slot->acts &&
			    slot->action.node_local;
	}
	return (reach);
}

/*
 * The step a refusal fails. Accessors take the step const, since they
 * only read through it; every step is the driver's own modifiable
 * object, so the one write a refusal makes, through array_fail(), may
 * cast the qualifier away.
 */
static array_step_t *
step_to_fail(const array_step_t *step)
{
	return ((array_step_t *)(uintptr_t)step);
}

/*
 * Whether the step's caller may do what it asks on chip. The request is
 * named by a verb and an object, as in "read" "the lanes" or "raise
 * stop" "pin-test", for the refusal's message.
 */
static bool
step_may_reach_chip(const array_step_t *step, uint32_t chip, step_use_t use,
    const char *verb, const char *what)
{
	const cm2_array_t *array = step->array;
	step_reach_t reach = step_reach(step, use);
	uint32_t first, end;

	if (chip >= array->chips) {
		array_fail(step_to_fail(step), "%s asked to %s %s on chip %u, "
		    "beyond the machine's %u", reach.caller, verb, what, chip,
		    array->chips);
		return (false);
	}
	if (reach.own_section &&
	    array_chip_section(array, chip) != step->section) {
		array_fail(step_to_fail(step), "%s asked to %s %s on chip %u, "
		    "outside its own section %u", reach.caller, verb, what,
		    chip, step->section);
		return (false);
	}
	if (use == STEP_READ_CLOCKED && !array_bundle_clocks(step->bundle,
	    array_chip_section(array, chip))) {
		array_fail(step_to_fail(step), "%s asked to %s %s on chip %u, "
		    "whose section %u the bundle does not clock", reach.caller,
		    verb, what, chip, array_chip_section(array, chip));
		return (false);
	}
	if (!reach.own_range)
		return (true);
	array_range_chips(array, step->range, &first, &end);
	if (chip < first || chip >= end) {
		array_fail(step_to_fail(step), "%s acts node-locally and "
		    "asked to %s %s on chip %u, outside its range",
		    reach.caller, verb, what, chip);
		return (false);
	}
	return (true);
}

static bool
step_may_reach_section(const array_step_t *step, uint32_t section,
    step_use_t use, const char *what)
{
	step_reach_t reach = step_reach(step, use);

	if (section >= step->array->params.sections) {
		array_fail(step_to_fail(step), "%s asked for the %s of section "
		    "%u, beyond the machine's %u", reach.caller, what, section,
		    step->array->params.sections);
		return (false);
	}
	if (reach.own_section && section != step->section) {
		array_fail(step_to_fail(step), "%s asked for the %s of section "
		    "%u, not its own", reach.caller, what, section);
		return (false);
	}
	if (reach.own_range) {
		array_fail(step_to_fail(step), "%s acts node-locally and "
		    "asked for the %s of a whole section", reach.caller, what);
		return (false);
	}
	return (true);
}

/* An element of no chip and no section, such as a counter. */
static bool
step_may_reach_machine(const array_step_t *step, const char *what)
{
	step_reach_t reach = step_reach(step, STEP_READ);

	if (reach.own_section || reach.own_range) {
		array_fail(step_to_fail(step), "%s does not reach the whole "
		    "machine and asked for the %s", reach.caller, what);
		return (false);
	}
	return (true);
}

/*
 * Whether part p may read the resolved memory lanes in cycle: its slot
 * acts and its action declares a memory read. A part that acts only
 * through an entry, as the matrix board does through the select entry,
 * reads no lanes. The lanes' gate, step_may_read_lanes(), and the
 * one-pass admission both call this function, so a part that may read
 * the lanes takes the one pass only in a bundle in which no clocked
 * section drives or writes a lane, whose stored words the one pass fills
 * before the receives, and keeps the step bus by bus otherwise.
 */
bool
array_part_reads_lanes(const array_cycle_t *cycle, int p)
{
	const array_part_cycle_t *slot = &cycle->parts.slot[p];

	return (slot->acts && (slot->action.reads &
	    ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY)) != 0);
}

/*
 * The one gate of the resolved memory lanes, which every accessor that
 * serves them applies before anything else: the chips and the step
 * driver pass, and a part only where array_part_reads_lanes() holds for
 * it, so a part reads the lanes only in a cycle its declaration says it
 * does. Every other caller, the front-panel lights among them, is
 * refused. A part's value hook is gated as its part, since
 * array_step_part_value() names the part as the caller while the hook
 * runs. The test comes before the phase check, so a part that may not
 * read the lanes fails with the same text whether or not they resolved.
 * The one-pass admission asks the same function, so wherever the gate
 * passes a part on the one pass, the lanes were filled with the stored
 * words before the part received (step_chips_alone()).
 */
static bool
step_may_read_lanes(const array_step_t *step, const char *what)
{
	if (step->caller == ARRAY_CALLER_CHIPS ||
	    step->caller == ARRAY_CALLER_DRIVER)
		return (true);
	if (step->caller >= 0 && array_part_reads_lanes(step->cycle,
	    step->caller))
		return (true);
	array_fail(step_to_fail(step), "%s read %s, which only the chips and "
	    "a part whose action declares a memory read may read",
	    step_reach(step, STEP_READ).caller, what);
	return (false);
}

/*
 * Whether the bundle clocks the section of a chip within the caller's
 * reach; a refused chip fails the array and answers false.
 */
bool
array_step_clocks_chip(const array_step_t *step, uint32_t chip)
{
	if (!step_may_reach_chip(step, chip, STEP_READ, "ask",
	    "whether the bundle clocks"))
		return (false);
	return (array_bundle_clocks(step->bundle,
	    array_chip_section(step->array, chip)));
}

/*
 * The cycle of a chip's section, for parts that join sections; a part
 * that reaches its own section only gets its own. A refused chip, a chip
 * of a section the bundle does not clock among them, fails the array and
 * gets the range's cycle back, so the part runs on safely.
 */
const array_cycle_t *
array_step_chip_cycle(const array_step_t *step, uint32_t chip)
{
	if (!step_may_reach_chip(step, chip, STEP_READ_CLOCKED, "read",
	    "the cycle"))
		return (step->cycle);
	return (array_bundle_cycle(step->bundle,
	    array_chip_section(step->array, chip)));
}

/*
 * One element of the state before the step, for a part. Every index is
 * checked by array_item_check(), the element must be canonical state,
 * and it must be within the caller's reach: a per-chip element by its
 * chip, a section-wide one by its section, any other one as the whole
 * machine. A path counter, such as chips-alone-bundles, is not canonical:
 * its value depends on which of the packed engine's steps ran a bundle,
 * so no step may read it. A refused read fails the array and returns 0.
 */
uint64_t
array_step_read(const array_step_t *step, const cm2_array_item_t *item)
{
	const cm2_array_t *array = step->array;
	const cm2_array_field_info_t *info;
	const char *what = cm2_array_item_kind_name(item->kind);
	cm2_error_t error;
	bool reached;

	if (array_item_check(array, item, false, 0, &error) != CM2_OK) {
		array_fail(step_to_fail(step), "a part read: %s",
		    error.message);
		return (0);
	}
	/*
	 * The written bits and the sense pipelines follow from the bundle
	 * sequence, which the step driver alone keeps; a part's model
	 * depends on neither.
	 */
	if (step->caller >= 0 && (item->kind == CM2_ARRAY_ITEM_WRITTEN ||
	    item->kind == CM2_ARRAY_ITEM_PIPELINE)) {
		array_fail(step_to_fail(step), "part %s read %s state, which "
		    "only the step driver keeps",
		    cm2_array_part_name((cm2_array_part_t)step->caller), what);
		return (0);
	}
	info = cm2_array_field_info(item->kind, item->field);
	if (!info->canonical) {
		array_fail(step_to_fail(step), "%s read %s %s, which is not "
		    "canonical state", step_reach(step, STEP_READ).caller,
		    what, info->name);
		return (0);
	}
	/* No step function reads observation-only state, the lights'. */
	if (info->observation_only) {
		array_fail(step_to_fail(step), "%s read %s %s, which is "
		    "observation-only state", step_reach(step, STEP_READ).caller,
		    what, info->name);
		return (0);
	}
	if ((info->uses & CM2_ARRAY_USES_CHIP) != 0)
		reached = step_may_reach_chip(step, item->chip, STEP_READ,
		    "read the", what);
	else if ((info->uses & CM2_ARRAY_USES_SECTION) != 0)
		reached = step_may_reach_section(step, item->section,
		    STEP_READ, what);
	else
		reached = step_may_reach_machine(step, what);
	return (reached ? read_step_item(array, item) : 0);
}

uint64_t
array_step_bundle_cycle(const array_step_t *step)
{
	return (step->bundle->cycle);
}

/*
 * Block's light inputs, which only the lights' receive reads, after the
 * chips have written them: the caller must be the lights, the block's
 * first chip must lie in their reach, the global lines must have
 * resolved, and the section's cycle must include the lights' action.
 */
const array_light_inputs_t *
array_step_light_inputs(const array_step_t *step, uint32_t block)
{
	uint64_t first_chip = (uint64_t)block * ARRAY_BLOCK_CHIPS;

	if (step->caller != ARRAY_CALLER_LIGHTS) {
		array_fail(step_to_fail(step), "%s read the light inputs, "
		    "which only the front-panel lights read",
		    step_reach(step, STEP_READ).caller);
		return (NULL);
	}
	if (first_chip >= step->array->chips) {
		array_fail(step_to_fail(step), "the light inputs of block %u, "
		    "beyond the machine's chips", block);
		return (NULL);
	}
	if (!step_may_reach_chip(step, (uint32_t)first_chip,
	    STEP_READ_CLOCKED, "read", "the light inputs"))
		return (NULL);
	if ((step->resolved & ARRAY_BUS_GLOBAL) == 0 ||
	    step->cycle->lights == NULL) {
		array_fail(step_to_fail(step), "the light inputs of block %u "
		    "were read before the global lines resolved or in a cycle "
		    "without the lights' action", block);
		return (NULL);
	}
	return (&step->light_inputs[block]);
}

array_light_inputs_t *
array_step_chips_light_inputs(array_step_t *step, uint32_t block)
{
	uint64_t first_chip = (uint64_t)block * ARRAY_BLOCK_CHIPS;

	if (step->caller != ARRAY_CALLER_CHIPS) {
		array_fail(step, "only the chips write the light inputs");
		return (NULL);
	}
	if (first_chip >= step->array->chips) {
		array_fail(step, "the light inputs of block %u, beyond the "
		    "machine's chips", block);
		return (NULL);
	}
	if (!step_may_reach_chip(step, (uint32_t)first_chip, STEP_ACT,
	    "write", "the light inputs"))
		return (NULL);
	if (step->cycle->lights == NULL) {
		array_fail(step, "the light inputs of block %u were written in "
		    "a cycle without the lights' action", block);
		return (NULL);
	}
	return (&step->light_inputs[block]);
}

/*
 * A chip's resolved memory lanes: data in bits 15:0, check in 21:16; to
 * a part, only through the lanes' gate (step_may_read_lanes()).
 */
uint32_t
array_step_lanes(const array_step_t *step, uint32_t chip)
{
	if (!step_may_read_lanes(step, "the lanes"))
		return (0);
	if (!step_may_reach_chip(step, chip, STEP_READ_CLOCKED, "read",
	    "the lanes"))
		return (0);
	if ((step->resolved & ARRAY_BUS_MEMORY) != ARRAY_BUS_MEMORY) {
		array_fail(step_to_fail(step), "chip %u's lanes were read "
		    "before they resolved", chip);
		return (0);
	}
	return ((uint32_t)step->data[chip] | (uint32_t)step->check[chip] << 16);
}

uint32_t
array_step_node_row(array_step_t *step, uint32_t node_chip, uint32_t lines)
{
	bool aliased;
	uint32_t row;

	if (!step->rows_phase)
		cm2_fatal("array_step_node_row outside the rows hook");
	row = memory_row_index(step->array->params.memory_bits, lines,
	    &aliased);
	/*
	 * As for the cycle's row, a result rests on the alias only where the
	 * cycle reads or writes memory, the cycles that use MADDR.
	 */
	if (aliased && (step->cycle->uses & CM2_PROVENANCE_MADDR) != 0)
		array_record(step, CM2_INFERENCE_MEMORY_ADDRESS_ALIAS,
		    node_chip);
	return (row);
}

uint32_t
array_step_memory_row(const array_step_t *step, uint32_t chip)
{
	const array_cycle_t *cycle = array_bundle_cycle(step->bundle,
	    array_chip_section(step->array, chip));

	return (array_cycle_memory_row(step, cycle, chip));
}

/*
 * The bundles that clocked the step's section before this one: the
 * pipeline counts them, and the commit advances the count only after
 * every hook of the bundle has run.
 */
uint64_t
array_step_section_clock(const array_step_t *step)
{
	return (step->array->section[step->section].pipeline.clocked);
}

/*
 * The section's own MADDR lines, from the record the bundle was issued
 * with: the decoded cycle keeps only the row they address, so a part
 * reads the lines themselves here, where it acts.
 */
uint32_t
array_step_maddr(const array_step_t *step)
{
	return (step->bundle->records.section[step->section].fields.maddr);
}

/*
 * The resolved memory lanes of the nodes of range, two chips a node: the
 * caller passes the lanes' gate (step_may_read_lanes()), so a word decode
 * called readless reads nothing, and each chip passes the validator as
 * array_step_lanes() would, so a part reads only the chips its reach and
 * the bundle's clocked mask allow, and only after the check lanes
 * resolve.
 */
void
array_step_node_words(const array_step_t *step, array_range_t range,
    uint32_t *words, uint8_t *syndromes)
{
	uint32_t first, end;

	if (!step_may_read_lanes(step, "the node words"))
		return;
	array_range_chips(step->array, range, &first, &end);
	if ((step->resolved & ARRAY_BUS_MEMORY) != ARRAY_BUS_MEMORY) {
		array_fail(step_to_fail(step), "the node words of chips %u to "
		    "%u were read before the lanes resolved", first, end);
		return;
	}
	for (uint32_t chip = first; chip < end; chip++) {
		uint32_t j = (chip - first) / 2;
		uint32_t half = (chip - first) % 2;

		if (!step_may_reach_chip(step, chip, STEP_READ_CLOCKED, "read",
		    "the node words"))
			return;
		if (half == 0)
			words[j] = 0;
		words[j] |= (uint32_t)step->data[chip] << (16 * half);
		syndromes[2 * j + half] = (uint8_t)((step->check[chip] ^
		    ecc_check_bits(step->data[chip])) & ECC_CHECK_MASK);
	}
}

/*
 * A chip's resolved data lanes, before the check lanes resolve, through
 * the lanes' gate (step_may_read_lanes()).
 */
uint16_t
array_step_data_lanes(const array_step_t *step, uint32_t chip)
{
	if (!step_may_read_lanes(step, "the data lanes"))
		return (0);
	if (!step_may_reach_chip(step, chip, STEP_READ_CLOCKED, "read",
	    "the data lanes"))
		return (0);
	if ((step->resolved & (ARRAY_BUS_LO | ARRAY_BUS_HI)) !=
	    (ARRAY_BUS_LO | ARRAY_BUS_HI)) {
		array_fail(step_to_fail(step), "chip %u's data lanes were "
		    "read before they resolved", chip);
		return (0);
	}
	return (step->data[chip]);
}

uint32_t
array_step_section_group(const array_step_t *step, uint32_t section)
{
	if (!step_may_reach_section(step, section, STEP_READ,
	    "partition group"))
		return (CM2_ARRAY_MAX_SECTIONS);
	if (!array_bundle_clocks(step->bundle, section))
		return (CM2_ARRAY_MAX_SECTIONS);
	return (step->bundle->records.group[section]);
}

/*
 * The stored field is the bundle's on every path: it changes only at a
 * commit, after every receive of the step.
 */
uint8_t
array_step_router_pending(const array_step_t *step)
{
	return (step->array->section[step->section].latches.router_pending);
}

uint16_t
array_step_part_value(array_step_t *step, const array_action_t *action,
    cm2_array_part_t part, array_part_value_t what, uint32_t chip,
    uint32_t arg)
{
	const cm2_array_params_t *params = &step->array->params;
	const cm2_array_part_ops_t *ops;
	int caller = step->caller;
	uint16_t value;

	if ((int)part < 0 || part >= CM2_ARRAY_PART_COUNT ||
	    (int)what < 0 || what >= ARRAY_VALUE_COUNT) {
		array_fail(step, "part value %d of part %d out of range",
		    (int)what, (int)part);
		return (0);
	}
	if (caller != ARRAY_CALLER_CHIPS) {
		array_fail(step, "only the chips read a part's value");
		return (0);
	}
	if (!step_may_reach_chip(step, chip, STEP_ACT, "read",
	    "a part's value"))
		return (0);
	if (action == NULL || (action->value_parts >> part & 1) == 0) {
		array_fail(step, "chip %u reads a value of part %s through %s, "
		    "which does not declare it", chip,
		    cm2_array_part_name(part),
		    action != NULL ? action->name : "no action");
		return (0);
	}
	switch (params->part_state[part]) {
	case CM2_ARRAY_PART_UNMODELED:
		/* raise_stop() checks that the section selects the action. */
		raise_stop(step, action, ARRAY_STOP_PART_UNMODELED, chip, part);
		return (0);
	case CM2_ARRAY_PART_ABSENT:
		return (0);
	case CM2_ARRAY_PART_MODELED:
		break;
	}
	/*
	 * The section's actions declare the part's values: the decode's one
	 * test (array_selection_t.used_parts) stands for finding the action
	 * among them on every chip.
	 */
	ops = params->part_ops[part];
	if ((step->cycle->selection[step->section].used_parts >> part &
	    1) == 0 || ops->value == NULL) {
		array_fail(step, "chip %u reads a value of part %s, which "
		    "section %u does not use or which has no values", chip,
		    cm2_array_part_name(part), step->section);
		return (0);
	}
	/* The part reaches what the chips' action does (step_reach()). */
	step->caller = (int)part;
	step->value_action = action;
	value = ops->value(params->part_self[part], step, what, chip, arg);
	step->value_action = NULL;
	step->caller = caller;
	return (value);
}

/*
 * Both engines load a chip's I/O line through here, so a value outside
 * the line's three states fails the array before an engine stores it.
 */
array_io_line_t
array_step_io_line(array_step_t *step, uint32_t chip)
{
	const array_action_t *entry = step->cycle->actions[ARRAY_TABLE_IO];
	uint16_t line;

	line = array_step_part_value(step, entry, CM2_ARRAY_PART_IO,
	    ARRAY_VALUE_IO_LINE, chip, 0);
	if (line > ARRAY_IO_LINE_HIGH) {
		array_fail(step, "chip %u: the I/O system gives the line %u",
		    chip, line);
		return (ARRAY_IO_LINE_RELEASED);
	}
	return ((array_io_line_t)line);
}

array_cube_pins_t
array_step_cube_pins(array_step_t *step, uint32_t chip)
{
	array_cube_pins_t none = { 0 };

	if (step->caller != ARRAY_CALLER_CHIPS) {
		array_fail(step, "only the chips read the cube pins");
		return (none);
	}
	if (!step_may_reach_chip(step, chip, STEP_READ_CLOCKED, "read",
	    "the cube pins"))
		return (none);
	if (!step->bundle->latching || (step->resolved & ARRAY_BUS_CUBE) == 0) {
		array_fail(step, "chip %u's cube pins were read outside a "
		    "latching bundle or before they resolved", chip);
		return (none);
	}
	return (step->cube_pins[chip]);
}

/* The raise functions: the only way a step stops, errs or records. */

void
array_raise(array_step_t *step, const array_action_t *action,
    array_stop_reason_t reason, uint32_t chip)
{
	raise_stop(step, action, reason, chip,
	    action != NULL ? action->part : CM2_ARRAY_PART_COUNT);
}

/*
 * A stop raised through action, naming part for part-unmodeled: the
 * action's own part, or the part whose value the action read.
 */
static void
raise_stop(array_step_t *step, const array_action_t *action,
    array_stop_reason_t reason, uint32_t chip, cm2_array_part_t part)
{
	array_stop_t offered = {
		.cycle = step->bundle->cycle,
		.reason = reason,
		.chip = chip,
		.inference = CM2_INFERENCE_NONE,
	};
	uint32_t rank;

	if ((int)reason <= (int)ARRAY_STOP_NONE ||
	    reason >= ARRAY_STOP_REASON_COUNT) {
		array_fail(step, "stop reason %d out of range", (int)reason);
		return;
	}
	if (chip != CM2_ARRAY_NO_CHIP && !step_may_reach_chip(step, chip,
	    STEP_ACT, "raise stop", array_stop_reasons[reason].name))
		return;
	rank = array_action_rank(step->cycle, step->section, action);
	if (action == NULL || rank == ARRAY_NO_ACTION_RANK ||
	    (array_action_stops(&step->array->params, action) &
	    ARRAY_STOP_BIT(reason)) == 0) {
		array_fail(step, "stop %s raised by %s, which does not declare "
		    "it in section %u", array_stop_reasons[reason].name,
		    action != NULL ? action->name : "no action",
		    step->section);
		return;
	}
	offered.action_rank = rank;
	offered.action_name = action->name;
	offered.part = part;
	set_stop(step, &offered);
}

bool
array_raise_error(array_step_t *step, const array_action_t *action,
    array_error_code_t code, uint32_t chip)
{
	bool memory_check, part_code = code == ARRAY_ERROR_PART;

	if (((int)code < 0 || code >= ARRAY_ERROR_CODE_COUNT) && !part_code) {
		array_fail(step, "error code %d out of range", (int)code);
		return (false);
	}
	memory_check = (ARRAY_ERROR_BIT(code) & ARRAY_ERROR_MEMORY_CHECKS) != 0;
	if (!step_may_reach_chip(step, chip, STEP_ACT, "raise",
	    "an error code"))
		return (false);
	if (action == NULL ||
	    array_action_rank(step->cycle, step->section, action) ==
	    ARRAY_NO_ACTION_RANK || (action->errors &
	    ARRAY_ERROR_BIT(code)) == 0) {
		array_fail(step, "error code %d raised on chip %u by %s, which "
		    "does not declare it", (int)code, chip,
		    action != NULL ? action->name : "no action");
		return (false);
	}
	if (part_code && (action->use == ARRAY_PART_USE_NONE ||
	    (int)action->part != step->caller)) {
		array_fail(step, "the part code raised on chip %u by %s, which is "
		    "not the calling part's own action", chip, action->name);
		return (false);
	}
	if ((memory_check || part_code) &&
	    !step->bundle->marks.may_raise_error) {
		array_fail(step, "%s error code %d raised on chip %u in a "
		    "bundle not marked may_raise_error", part_code ? "part" :
		    "memory-check", (int)code, chip);
		return (false);
	}
	/*
	 * The part code is the part's own output, gated by its own
	 * enables: it joins the line of the chip's half in this bundle and
	 * enters no chip's error register.
	 */
	if (part_code) {
		step->outputs[step->section].error_lines |=
		    (uint8_t)(1U << array_chip_half(step->array, chip));
		return (true);
	}
	step->error_codes[chip] |= ARRAY_ERROR_BIT(code);
	step->errors_raised[array_chip_section(step->array, chip)] = true;
	return (true);
}

void
array_part_late_global(array_step_t *step, const array_action_t *action,
    uint32_t chip)
{
	if (step->caller < 0 || action == NULL ||
	    array_action_rank(step->cycle, step->section, action) ==
	    ARRAY_NO_ACTION_RANK || action->use == ARRAY_PART_USE_NONE ||
	    (int)action->part != step->caller || !action->late_global) {
		array_fail(step, "a late global asserted on chip %u by %s, "
		    "which is not the caller's own action declaring it", chip,
		    action != NULL ? action->name : "no action");
		return;
	}
	if (!step_may_reach_chip(step, chip, STEP_ACT, "assert",
	    "the late global"))
		return;
	step->outputs[step->section].late_global_lines |=
	    (uint8_t)(1U << array_chip_half(step->array, chip));
}

void
array_record(array_step_t *step, cm2_inference_t inference, uint32_t chip)
{
	if ((int)inference <= CM2_INFERENCE_NONE ||
	    inference >= CM2_INFERENCE_COUNT) {
		array_fail(step, "inference %d out of range", (int)inference);
		return;
	}
	if (chip != CM2_ARRAY_NO_CHIP && !step_may_reach_chip(step, chip,
	    STEP_ACT, "record inference", cm2_inference_info(inference)->name))
		return;
	if (step->array->params.strict) {
		array_stop_t offered = {
			.cycle = step->bundle->cycle,
			.reason = ARRAY_STOP_STRICT_INFERENCE,
			.chip = chip,
			.action_rank = ARRAY_NO_ACTION_RANK,
			.inference = inference,
		};

		set_stop(step, &offered);
		return;
	}
	if (!step->recorded[inference]) {
		step->recorded[inference] = true;
		step->recorded_list[step->recorded_count++] =
		    (uint16_t)inference;
	}
}

/*
 * The one recorder of a selection's outcome: chip-select-decode for a chip
 * or a board, chip-select-unmatched for nothing, and with it
 * chip-select-same-word when the section's chip select was its own
 * word's load, so the outcome and the same-word reading are recorded
 * together by construction.
 */
void
array_record_selection(array_step_t *step, array_select_kind_t kind,
    bool same_word, uint32_t chip)
{
	if (kind == ARRAY_SELECT_NONE)
		array_record(step, CM2_INFERENCE_CHIP_SELECT_UNMATCHED, chip);
	else
		array_record(step, CM2_INFERENCE_CHIP_SELECT_DECODE, chip);
	if (same_word)
		array_record(step, CM2_INFERENCE_CHIP_SELECT_SAME_WORD, chip);
}

bool
array_step_selection_same_word(const array_step_t *step)
{
	return (array_bundle_selection_same_word(step->bundle,
	    step->section));
}

/*
 * The provenance bits, in the order the provenance member names them, with
 * the inferences registered for each: the MADDR, the odd flip-flop and
 * the I/O select the issuing word loads, and INSTR<11:4> taken from a
 * nonzero ALU byte in LIT-32 or FP-NULL, are used by the parts listed as
 * reading maddr, odd, io_select and instr; chip select's is recorded
 * with the selection's outcome. A
 * unit test holds the rows to the member.
 */
const array_provenance_row_t array_provenance_rows[] = {
	{ "MADDR", CM2_PROVENANCE_MADDR, false, BUNDLE_FIELD_MADDR,
	    CM2_INFERENCE_MADDR_SAME_WORD },
	{ "CHIP-SELECT", CM2_PROVENANCE_CHIP_SELECT, true,
	    BUNDLE_FIELD_CHIP_SELECT, CM2_INFERENCE_CHIP_SELECT_SAME_WORD },
	{ "ODD", CM2_PROVENANCE_ODD, false, BUNDLE_FIELD_ODD,
	    CM2_INFERENCE_ODD_BEFORE_CHANGE },
	{ "ALU-BYTE", CM2_PROVENANCE_ALU_BYTE, false, BUNDLE_FIELD_INSTR,
	    CM2_INFERENCE_ALU_BYTE_EVERY_FORMAT },
	{ "IO-SELECT", CM2_PROVENANCE_IO_SELECT, false, BUNDLE_FIELD_IO_SELECT,
	    CM2_INFERENCE_IO_SELECT_SAME_WORD },
};
const size_t array_provenance_row_count = CM2_NITEMS(array_provenance_rows);

/*
 * A bit name of the member table as the registry names inferences: in
 * lowercase. False when the name does not fit the buffer, which no
 * registry name fills.
 */
static bool
mark_name_lowercase(const char *bit_name, char *name, size_t size)
{
	size_t length = strlen(bit_name);

	if (length >= size)
		return (false);
	for (size_t i = 0; i < length; i++)
		name[i] = (char)tolower((unsigned char)bit_name[i]);
	name[length] = '\0';
	return (true);
}

cm2_status_t
array_resolve_mark_names(const cm2_bundle_member_t *members, size_t count,
    cm2_inference_t resolved[BUNDLE_RECORDER_COUNT][ARRAY_MARK_BITS],
    cm2_error_t *error)
{
	for (int r = 0; r < BUNDLE_RECORDER_COUNT; r++) {
		for (int b = 0; b < ARRAY_MARK_BITS; b++)
			resolved[r][b] = CM2_INFERENCE_NONE;
	}
	for (int r = 0; r < BUNDLE_RECORDER_COUNT; r++) {
		const bundle_recorder_t *recorder = &bundle_recorders[r];
		const cm2_bundle_member_t *member = NULL;

		if (!recorder->marks_inferences)
			continue;

		for (size_t i = 0; i < count; i++) {
			if (strcmp(members[i].name, recorder->member) == 0)
				member = &members[i];
		}
		if (member == NULL || member->bits == NULL ||
		    member->nbits != recorder->nbits ||
		    member->nbits > ARRAY_MARK_BITS)
			return (cm2_error_set(error, CM2_ERR_INTERNAL,
			    "the bundle member %s does not name the %u bits "
			    "the array records", recorder->member,
			    recorder->nbits));
		for (uint32_t bit = 0; bit < member->nbits; bit++) {
			char name[64];
			cm2_inference_t inference = CM2_INFERENCE_NONE;

			if (mark_name_lowercase(member->bits[bit], name,
			    sizeof(name)))
				inference = cm2_inference_by_name(name,
				    strlen(name));
			if (inference == CM2_INFERENCE_NONE)
				return (cm2_error_set(error, CM2_ERR_INTERNAL,
				    "bit %u of the bundle member %s, %s, names "
				    "no inference of the registry", bit,
				    member->name, member->bits[bit]));
			resolved[r][bit] = inference;
		}
	}
	return (CM2_OK);
}

void
array_fail(array_step_t *step, const char *format, ...)
{
	va_list arguments;

	if (step->failed)
		return;
	step->failed = true;
	step->failure_status = CM2_ERR_INTERNAL;
	va_start(arguments, format);
	(void)vsnprintf(step->failure, sizeof(step->failure), format,
	    arguments);
	va_end(arguments);
}

/*
 * Fails the step for a host reason (an engine could not get memory it
 * needs), reported with the given status instead of an internal error.
 */
void
array_fail_host(array_step_t *step, cm2_status_t status, const char *format,
    ...)
{
	va_list arguments;

	if (step->failed)
		return;
	step->failed = true;
	step->failure_status = status;
	va_start(arguments, format);
	(void)vsnprintf(step->failure, sizeof(step->failure), format,
	    arguments);
	va_end(arguments);
}

/* The step functions only the chips' engine uses. */

uint32_t
array_step_section_latch(array_step_t *step, cm2_array_section_field_t field)
{
	const array_section_latches_t *latches =
	    &step->array->section[step->section].latches;
	cm2_array_written_t item;
	uint64_t reads, writes;

	switch (field) {
	case CM2_ARRAY_SECTION_ALU_SUM:
		item = CM2_ARRAY_WRITTEN_ALU_SUM;
		break;
	case CM2_ARRAY_SECTION_ALU_CARRY:
		item = CM2_ARRAY_WRITTEN_ALU_CARRY;
		break;
	case CM2_ARRAY_SECTION_EDGE:
		item = CM2_ARRAY_WRITTEN_EDGE;
		break;
	case CM2_ARRAY_SECTION_ALU_SUM_SOURCE:
	case CM2_ARRAY_SECTION_COND_SOURCE:
	case CM2_ARRAY_SECTION_ROUTER_PENDING:
	case CM2_ARRAY_SECTION_LIGHT_LATCHED_AT:
	case CM2_ARRAY_SECTION_FIELD_COUNT:
	default:
		array_fail(step, "the chips read section field %d", (int)field);
		return (0);
	}
	array_section_actions(step->cycle, step->section, &reads, &writes);
	if ((reads & ARRAY_ITEM_BIT(item)) == 0)
		array_fail(step, "the chips read a section-wide latch their "
		    "actions do not declare");
	if (item == CM2_ARRAY_WRITTEN_ALU_SUM)
		return (latches->alu_sum);
	if (item == CM2_ARRAY_WRITTEN_ALU_CARRY)
		return (latches->alu_carry);
	return (latches->edge ? 1 : 0);
}

array_part_drive_t *
array_step_chips_drive(array_step_t *step)
{
	return (&step->slots[ARRAY_DRIVER_CHIPS]);
}

void
array_step_error_pin(array_step_t *step, uint32_t chip)
{
	if (!step_may_reach_chip(step, chip, STEP_ACT, "drive",
	    "the error pin"))
		return;
	step->outputs[step->section].error_lines |=
	    (uint8_t)(1U << array_chip_half(step->array, chip));
}

uint8_t
array_step_error_codes(const array_step_t *step, uint32_t chip)
{
	if (!step_may_reach_chip(step, chip, STEP_ACT, "read",
	    "the error codes"))
		return (0);
	return (step->error_codes[chip]);
}

/* Ranges, sections and halves. */

void
array_range_chips(const cm2_array_t *array, array_range_t range,
    uint32_t *first, uint32_t *end)
{
	uint64_t range_first = (uint64_t)range.first_block * ARRAY_BLOCK_CHIPS;
	uint64_t range_end = (uint64_t)range.end_block * ARRAY_BLOCK_CHIPS;

	*first = (uint32_t)(range_first < array->chips ? range_first :
	    array->chips);
	*end = (uint32_t)(range_end < array->chips ? range_end : array->chips);
}

array_range_t
array_section_blocks(uint32_t processors, uint32_t sections,
    uint32_t section)
{
	uint32_t chips = processors / 16;
	uint32_t chips_per_section = chips / sections;
	array_range_t range;

	if (sections == 1) {
		range.first_block = 0;
		range.end_block = (chips + ARRAY_BLOCK_CHIPS - 1) /
		    ARRAY_BLOCK_CHIPS;
		return (range);
	}
	range.first_block = section * chips_per_section / ARRAY_BLOCK_CHIPS;
	range.end_block = (section + 1) * chips_per_section /
	    ARRAY_BLOCK_CHIPS;
	return (range);
}

/* A section is a range (array_section_blocks()). */
array_range_t
array_section_range(const cm2_array_t *array, uint32_t section)
{
	return (array_section_blocks(array->params.processors,
	    array->params.sections, section));
}

uint32_t
array_chip_section(const cm2_array_t *array, uint32_t chip)
{
	return (chip / array->chips_per_section);
}

/*
 * A section's half h holds the chips whose index within the section has
 * bit 9 equal to h, 8,192 processors each (inference section-halves).
 */
uint32_t
array_chip_half(const cm2_array_t *array, uint32_t chip)
{
	return (((chip % array->chips_per_section) >> 9) & 1U);
}

/*
 * The sense lines of a section of chips_per_section chips: one per half
 * it holds, so two for a section beyond 512 chips (inference
 * section-halves). The test-program parser takes the widths of global=
 * and error= from here.
 */
uint32_t
array_section_lines(uint32_t chips_per_section)
{
	return (chips_per_section > 512 ? 2 : 1);
}

/* The lines of the array's sections as a mask, bit h for half h. */
static uint8_t
section_halves(const cm2_array_t *array)
{
	return ((uint8_t)((1U << array_section_lines(
	    array->chips_per_section)) - 1));
}

/* The step. */

/*
 * Execute one bundle on whichever step takes it. It is always inlined
 * into its one caller, drain(): whether the compiler would inline it
 * depends on the size of the step bus by bus inlined within it, and a
 * separate function saves and restores that step's registers around
 * every bundle, which costs the one-pass step several nanoseconds
 * whenever an edit to the slow path tips the decision.
 */
static inline CM2_ALWAYS_INLINE void
execute_bundle(cm2_array_t *array, array_bundle_t *bundle)
{
	array_step_t *step = &array->step;
	bool one_pass = bundle->chips_alone && array->step_alone;

	take_back_queued_marks(array, bundle);
	if (bundle->decode_stop.reason != ARRAY_STOP_NONE) {
		stop_array(array, &bundle->decode_stop, bundle);
		return;
	}

	settle_row_parts(array, bundle);
	array->stepping = true;
	step->bundle = bundle;
	step->resolved = 0;
	step->stop.reason = ARRAY_STOP_NONE;
	step->stop.chip = CM2_ARRAY_NO_CHIP;
	step->failed = false;
	step->failure_status = CM2_ERR_INTERNAL;
	step->failure[0] = '\0';
	for (uint32_t i = 0; i < step->recorded_count; i++)
		step->recorded[step->recorded_list[i]] = false;
	step->recorded_count = 0;
	bzero(step->outputs, sizeof(step->outputs));
	clear_step_errors(array, step);
	clear_light_inputs(array, step);
	array->engine_ops->begin_step(array->engine);

	if (one_pass)
		step_chips_alone(array, step);
	else
		step_bus_by_bus(array, step);

	step->caller = ARRAY_CALLER_DRIVER;
	record_driver_inferences(array, step);
	array->stepping = false;

	if (step->failed) {
		discard_step(array, step);
		fail_array(array, step->failure_status, "cycle %llu: %s",
		    (unsigned long long)bundle->cycle, step->failure);
		return;
	}
	if (step->stop.reason != ARRAY_STOP_NONE) {
		discard_step(array, step);
		stop_array(array, &step->stop, bundle);
		return;
	}
	commit_step(array, step, one_pass);
}

/*
 * Clear the error codes the previous step raised, so that every chip's
 * code starts at zero. array_raise_error() is the one writer of a chip's
 * code, and it marks the chip's section in errors_raised, so a section
 * left unmarked holds only zero codes: only the marked sections' chips
 * are cleared, which in most steps is none.
 */
static void
clear_step_errors(const cm2_array_t *array, array_step_t *step)
{
	for (uint32_t s = 0; s < CM2_ARRAY_MAX_SECTIONS; s++) {
		uint32_t first_chip = s * array->chips_per_section;

		if (!step->errors_raised[s])
			continue;
		bzero(&step->error_codes[first_chip], array->chips_per_section);
		step->errors_raised[s] = false;
	}
}

/*
 * The drive, resolve and receive phases bus by bus: once the rows are
 * known, the memory lanes of every clocked section take the stored words
 * (fill_clocked_lanes()); each bus in the fixed order is driven and
 * resolved by step_bus(), the memory lanes by overlaying the drivers on
 * the stored words; then, section by section, each part that
 * takes part and last the chips receive; and after every range's
 * receives, the lights'.
 *
 * Besides receives, value hooks and commits, the step calls another
 * owner's hook in three places, each behind one predicate: a part's rows
 * hook behind its cycle's node_rows_parts (call_part_rows()), a part's
 * drive hook behind declares_bus() (call_part_drives(), and its slot in
 * the resolution through check_drivers()), and the cube-wire part's
 * resolve hook behind the bundle's latching (resolve_cube()). The
 * one-pass admission below negates the first two through the same
 * functions, step_calls_part_hook(). The third it does not negate: the
 * one-pass step runs the cube pins through step_bus() as this step
 * does, before any receive.
 */
static void
step_bus_by_bus(cm2_array_t *array, array_step_t *step)
{
	const array_bundle_t *bundle = step->bundle;

	call_part_rows(array, step);
	fill_clocked_lanes(array, step);
	for (int b = 0; b < ARRAY_BUS_COUNT; b++)
		step_bus(array, step, bus_order[b]);

	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		step->section = s;
		step->range = array_section_range(array, s);
		step->cycle = array_bundle_cycle(bundle, s);
		call_part_receives(array, step, s);
		step->caller = ARRAY_CALLER_CHIPS;
		array->engine_ops->receive(array->engine, step, step->range);
	}
	call_lights_receives(array, step);
}

/*
 * One bus's drive and resolution: the drive slots start cleared, every
 * driver that declares the bus in a clocked section drives it into its
 * own slot, and resolve_bus() checks the drivers and resolves the bus
 * from the slots, by the bus's own rules. The step bus by bus runs every
 * bus through it, in the order of bus_order[], so that a drive may read
 * the buses resolved before its own; the one-pass step runs the cube
 * pins through it, before any receive, in a bundle whose cube_bus is
 * set, so the cube pins have one definition on both steps.
 */
static void
step_bus(cm2_array_t *array, array_step_t *step, array_bus_t bus)
{
	const array_bundle_t *bundle = step->bundle;

	bzero(array->drive_values, (size_t)array->chips * ARRAY_DRIVER_COUNT *
	    2 * sizeof(uint16_t));
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		step->section = s;
		step->range = array_section_range(array, s);
		step->cycle = array_bundle_cycle(bundle, s);
		if (declares_bus(&array->params, step->cycle, s,
		    ARRAY_DRIVER_CHIPS, bus)) {
			step->caller = ARRAY_CALLER_CHIPS;
			array->engine_ops->drive(array->engine, step, bus,
			    step->range);
		}
		call_part_drives(array, step, bus, s);
	}
	step->caller = ARRAY_CALLER_DRIVER;
	resolve_bus(array, step, bus);
	step->resolved |= (uint8_t)bus;
}

/*
 * Whether the step bus by bus calls a part's rows or drive hook in
 * section s: a part gives per-node rows (call_part_rows()) or declares a
 * bus (call_part_drives(), check_drivers()). It asks declares_bus() only
 * of the parts whose hooks the step calls in s
 * (array_selection_t.hook_parts), the modeled parts whose slot acts or
 * which an action names. That leaves none out: declares_bus() counts
 * only a modeled part, and only through its acting slot or the select
 * entry naming it, both of which put the part in hook_parts. So a cycle
 * of the chips alone asks no part.
 */
static bool
step_calls_part_hook(const cm2_array_params_t *params,
    const array_cycle_t *cycle, uint32_t s)
{
	if (cycle->node_rows_parts != 0)
		return (true);
	ARRAY_FOREACH_PART(p, cycle->selection[s].hook_parts) {
		if (declares_bus(params, cycle, s, ARRAY_DRIVER_OF_PART(p),
		    ARRAY_BUS_ALL))
			return (true);
	}
	return (false);
}

/*
 * Whether the chips' pass computes everything section s's step needs of
 * the chips and the lanes, as far as the section decides it, given that
 * the step calls no part's rows or drive hook there:
 *
 * - no action of theirs both drives a bus the pass folds (the memory
 *   lanes, the instruction bus, the global lines) and reads a part's
 *   values, since the pass calls no value hook while it drives: a
 *   ROUTE's drives read the router. A value read under an action that
 *   drives nothing runs in the chips' receive on both steps;
 * - the lane rule is closed, so each lane carries the chips' drive where
 *   they drive it and the stored bit elsewhere.
 *
 * The cube pins are not the pass's: the one-pass step drives and
 * resolves them through step_bus(), as the step bus by bus does, before
 * any receive, so a cube send's read of the router's wire output runs in
 * the same function on both steps. The pass computes the lanes inside
 * the chips' work, after the cube pins and the parts' receives, so a
 * part or a cube send that reads them needs them resolved before: that
 * is the bundle's condition, array_parts_read_lanes(),
 * array_cube_send_reads_lanes() and array_lanes_undriven().
 */
static bool
chips_pass_computes(const cm2_array_params_t *params,
    const array_cycle_t *cycle, uint32_t s)
{
	array_chips_declared_t chips = array_chips_declared(cycle, s);

	if (chips.folded_drive_reads_values)
		return (false);
	return (array_lane_rules_open(params, cycle, s) == 0);
}

/*
 * Whether the packed engine's one-pass step may take section s's step,
 * as far as the section decides it: the step bus by bus calls no part's
 * rows or drive hook there, and the chips' pass computes the section.
 * Two facts are the bundle's, not the section's, so the caller adds
 * them: whether the cube bus runs (array_bundle_t.cube_bus), the chips
 * declaring the cube pins or the bundle latching, which the one pass
 * then runs through step_bus(); and whether a part or a cube send that
 * reads the lanes finds them carrying the stored word, since a part's
 * reach can cross sections (array_parts_read_lanes(),
 * array_cube_send_reads_lanes(), array_lanes_undriven()). The test
 * names no owner, part or action: a part or a driver added to their
 * enumerations is judged by the declarations declares_bus() already
 * reads, and every other owner's receive runs on the one pass as on the
 * step bus by bus. The result depends only on the decoded cycle, the
 * select entry and the parameters.
 */
bool
array_chips_alone(const cm2_array_params_t *params,
    const array_cycle_t *cycle, uint32_t s)
{
	return (!step_calls_part_hook(params, cycle, s) &&
	    chips_pass_computes(params, cycle, s));
}

/*
 * Whether some part whose hooks the step calls in section s may read the
 * resolved lanes there, by the lanes' own gate, array_part_reads_lanes().
 * Only hook_parts are asked: a modeled part reads the lanes only through
 * its acting slot, which puts it there, an unmodeled part's slot carries
 * a stand-in action that reads nothing, and an absent part never acts.
 */
bool
array_parts_read_lanes(const array_cycle_t *cycle, uint32_t s)
{
	ARRAY_FOREACH_PART(p, cycle->selection[s].hook_parts) {
		if (array_part_reads_lanes(cycle, p))
			return (true);
	}
	return (false);
}

/*
 * Whether section s leaves every memory lane carrying the stored word on
 * the step bus by bus. No write enable is set, so resolve_memory() raises
 * no floating-write stop; no driver declares a memory lane, so
 * check_drivers() names none and resolve_memory() overlays nothing on
 * the words fill_stored_lanes() gave and raises no conflict. Both are
 * the tests resolve_memory() acts on, asked of every driver as
 * check_drivers() asks them. In a section array_chips_alone() admits the
 * first is implied: the closed lane rule leaves no write enable on a
 * lane nothing drives. It stays so that the function states the whole
 * condition resolve_memory() acts on, whatever admits the bundle.
 */
bool
array_lanes_undriven(const cm2_array_params_t *params,
    const array_cycle_t *cycle, uint32_t s)
{
	if (cycle->write.lo || cycle->write.hi)
		return (false);
	for (int driver = 0; driver < ARRAY_DRIVER_COUNT; driver++) {
		if (declares_bus(params, cycle, s, driver, ARRAY_BUS_MEMORY))
			return (false);
	}
	return (true);
}

/*
 * The lights' receive of every range whose cycle includes their action,
 * after every range's receives, on both of the packed engine's steps. It
 * reads only the light inputs the chips gathered from the state before
 * the step, the lights' own state and the bundle's cycle, and raises and
 * records nothing, so its place among the receives changes no result; it
 * comes last because the one-pass step fills the inputs in the chips'
 * pass.
 */
static void
call_lights_receives(cm2_array_t *array, array_step_t *step)
{
	const array_bundle_t *bundle = step->bundle;

	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		if (array_bundle_cycle(bundle, s)->lights == NULL)
			continue;
		step->section = s;
		step->range = array_section_range(array, s);
		step->cycle = array_bundle_cycle(bundle, s);
		step->caller = ARRAY_CALLER_LIGHTS;
		array_lights_receive(array, step);
	}
	step->caller = ARRAY_CALLER_DRIVER;
}

/*
 * The light inputs of every range whose cycle includes the lights'
 * action start at zero, before either step, so that a cycle whose chips
 * drive no global pin (neither a STORE nor a ROUTE) gives the lights
 * zeros, never another step's inputs; the chips fill the rest, by their
 * global drive bus by bus and in their pass on the one-pass step. Other
 * ranges' inputs are neither written nor read.
 */
static void
clear_light_inputs(cm2_array_t *array, array_step_t *step)
{
	const array_bundle_t *bundle = step->bundle;

	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		array_range_t range;

		if (array_bundle_cycle(bundle, s)->lights == NULL)
			continue;
		range = array_section_range(array, s);
		bzero(&step->light_inputs[range.first_block],
		    (size_t)(range.end_block - range.first_block) *
		    sizeof(array_light_inputs_t));
	}
}

/*
 * A bundle the one-pass step takes (array_bundle_t.chips_alone): before
 * any receive, the memory lanes where something may read them early and
 * the cube pins where the cube bus runs; then in each section the parts
 * that take part receive, as on the step bus by bus; then the engine
 * computes the chips' drives of the other buses, the memory lanes they
 * resolve to and the chips' receive, the cube latch among it, in one
 * pass, and the driver settles the section's instruction bus and global
 * lines from what the chips drove on them, through the same functions
 * that settle them from the drive slots. The lights receive last.
 *
 * The step equals the step bus by bus on every bundle the decode admits
 * (admit_one_pass()):
 *
 * - The admission leaves out only the rows and drive hooks, which the
 *   step bus by bus would not call either.
 * - With lanes_read, no clocked section drives or writes a memory lane,
 *   so every lane carries the stored word: the driver fills them, as the
 *   step bus by bus does before it overlays drivers, of which there are
 *   none here, and marks them resolved.
 * - With cube_bus, step_bus() drives and resolves the cube pins as the
 *   step bus by bus does, the cube-wire part's resolve hook and a send's
 *   read of the router among it. No receive has run on either step, so
 *   nothing it reads differs, and whatever it raises or records comes
 *   before any receive on both.
 * - No other bus is resolved while a part receives, and every accessor
 *   that serves one refuses a bus that has not resolved, so a part's
 *   read of one fails the array rather than reading something the step
 *   bus by bus would give otherwise.
 */
static void
step_chips_alone(cm2_array_t *array, array_step_t *step)
{
	const array_bundle_t *bundle = step->bundle;

	if (bundle->lanes_read) {
		fill_clocked_lanes(array, step);
		step->resolved |= (uint8_t)ARRAY_BUS_MEMORY;
	}
	if (bundle->cube_bus)
		step_bus(array, step, ARRAY_BUS_CUBE);
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		array_alone_lines_t lines = { 0 };

		step->section = s;
		step->range = array_section_range(array, s);
		step->cycle = array_bundle_cycle(bundle, s);
		call_part_receives(array, step, s);
		step->caller = ARRAY_CALLER_CHIPS;
		array->engine_ops->step_alone(array->engine, step, step->range,
		    &lines);
		step->caller = ARRAY_CALLER_DRIVER;
		settle_instr_bus(step, s, lines.instr_driven ? 1 : 0,
		    lines.instr_word);
		settle_global_lines(step, s, lines.global_lines);
	}
	/*
	 * When lanes_read is clear the memory lanes never resolve into
	 * step->data and step->check here: the chips' pass reads the stored
	 * row itself, so the lanes stay unresolved and their accessors
	 * refuse them.
	 */
	step->resolved |= (uint8_t)(ARRAY_BUS_INSTR | ARRAY_BUS_GLOBAL);
	call_lights_receives(array, step);
}

/*
 * Whether a driver declares one of the buses in a section: the chips
 * through their actions (array_chips_action()), a modeled part through
 * its slot or through the section's select entry when that names it.
 */
static bool
declares_bus(const cm2_array_params_t *params, const array_cycle_t *cycle,
    uint32_t s, int driver, unsigned int buses)
{
	const array_action_t *entry = cycle->selection[s].entry;
	int part = driver - 1;

	if (driver == ARRAY_DRIVER_CHIPS)
		return (array_chips_declare_bus(cycle, s, buses));
	if (params->part_state[part] != CM2_ARRAY_PART_MODELED)
		return (false);
	if (cycle->parts.slot[part].acts &&
	    ((cycle->parts.slot[part].action.drives |
	    cycle->parts.slot[part].action.may_drive) & buses) != 0)
		return (true);
	return (entry != NULL && entry->use != ARRAY_PART_USE_NONE &&
	    (int)entry->part == part &&
	    ((entry->drives | entry->may_drive) & buses) != 0);
}

/* Whether a driver declares a bus in drives, so it must drive all of it. */
static bool
always_drives(const array_cycle_t *cycle, uint32_t s, int driver,
    array_bus_t bus)
{
	const array_action_t *entry = cycle->selection[s].entry;
	int part = driver - 1;

	if (driver == ARRAY_DRIVER_CHIPS) {
		for (uint32_t rank = 0; rank < ARRAY_CHIPS_RANKS; rank++) {
			const array_action_t *action =
			    array_chips_action(cycle, s, rank);

			if (action != NULL && (action->drives & bus) != 0)
				return (true);
		}
		return (false);
	}
	if (cycle->parts.slot[part].acts &&
	    (cycle->parts.slot[part].action.drives & bus) != 0)
		return (true);
	return (entry != NULL && (int)entry->part == part &&
	    entry->use != ARRAY_PART_USE_NONE && (entry->drives & bus) != 0);
}

/*
 * The parts that have a hook (one of the array's *_parts masks) and whose
 * hooks the step calls in a section: the one owner test for part hooks.
 */
static uint8_t
hooked_parts(const array_cycle_t *cycle, uint32_t s, uint8_t have_hook)
{
	return (cycle->selection[s].hook_parts & have_hook);
}

/*
 * Each part that declares the bus in the section drives it through its
 * hook, but for the check lanes of an action that declares
 * ecc_check_lanes, which the driver derives (derive_check_lanes()).
 */
static void
call_part_drives(cm2_array_t *array, array_step_t *step, array_bus_t bus,
    uint32_t s)
{
	ARRAY_FOREACH_PART(p, hooked_parts(step->cycle, s, array->drive_parts)) {
		const array_part_cycle_t *slot = &step->cycle->parts.slot[p];

		if (!declares_bus(&array->params, step->cycle, s,
		    ARRAY_DRIVER_OF_PART(p), bus))
			continue;
		step->caller = p;
		if (bus == ARRAY_BUS_CHECK && slot->acts &&
		    slot->action.ecc_check_lanes) {
			derive_check_lanes(array, step, p);
			continue;
		}
		array->params.part_ops[p]->drive(array->params.part_self[p],
		    step, bus, step->range,
		    &step->slots[ARRAY_DRIVER_OF_PART(p)]);
	}
}

/*
 * The check lanes of a part action that declares ecc_check_lanes: on every
 * chip of the range, E of the chip's resolved data lanes, so the part
 * never computes check bits and a whole-word store it drives leaves no
 * deviation. Such an action drives the data lanes of every chip of its
 * range, so its declaration names all the memory lanes in drives; any
 * other declaration is a broken part.
 */
static void
derive_check_lanes(cm2_array_t *array, array_step_t *step, int part)
{
	const array_action_t *action = &step->cycle->parts.slot[part].action;
	array_part_drive_t *mine = &step->slots[ARRAY_DRIVER_OF_PART(part)];
	uint32_t first, end;

	if ((action->drives & ARRAY_BUS_MEMORY) != ARRAY_BUS_MEMORY) {
		array_fail(step, "%s declares ecc_check_lanes without driving "
		    "every memory lane", action->name);
		return;
	}
	array_range_chips(array, step->range, &first, &end);
	for (uint32_t chip = first; chip < end; chip++) {
		mine->value[chip] = ecc_check_bits(step->data[chip]);
		mine->driven[chip] = ECC_CHECK_MASK;
	}
}

/*
 * Before the step, bring each part that gives per-node rows in the bundle
 * to its canonical state through the settle funnel, array_part_settled().
 * Settling changes no canonical value and does nothing the second time, so
 * the step is unchanged, but the part's rows hook then reads the state the
 * bundle starts from without re-deriving the work it keeps in flight.
 */
static void
settle_row_parts(cm2_array_t *array, const array_bundle_t *bundle)
{
	uint8_t parts = 0;

	ARRAY_FOREACH_CLOCKED(s, bundle->clocked)
		parts |= array_bundle_cycle(bundle, s)->node_rows_parts;
	ARRAY_FOREACH_PART(p, parts)
		(void)array_part_settled(array, (cm2_array_part_t)p);
}

/*
 * Before any drive, in each section whose cycle takes a part's per-node
 * rows: the rows from the part's rows hook, which the memory lanes then
 * resolve at and the write funnel stores at (array_step_memory_row()). The
 * memory port takes one address per node, so a cycle in which two parts
 * declare node_rows fails the array here; and every row is checked against
 * the memory, so a part's error cannot reach a row the engines do not
 * hold.
 */
static void
call_part_rows(cm2_array_t *array, array_step_t *step)
{
	const cm2_array_params_t *params = &array->params;

	ARRAY_FOREACH_CLOCKED(s, step->bundle->clocked) {
		const array_cycle_t *cycle = array_bundle_cycle(step->bundle,
		    s);
		uint8_t parts = cycle->node_rows_parts;
		uint32_t first, end;
		int p;

		if (parts == 0)
			continue;
		step->section = s;
		step->range = array_section_range(array, s);
		step->cycle = cycle;
		if ((parts & (parts - 1)) != 0) {
			array_fail(step, "section %u's cycle takes the "
			    "per-node rows of two parts", s);
			return;
		}
		p = array_next_part(parts, 0);
		array_range_chips(array, step->range, &first, &end);
		step->caller = p;
		step->rows_phase = true;
		params->part_ops[p]->rows(params->part_self[p], step,
		    step->range, &step->node_rows[first / 2]);
		step->rows_phase = false;
		step->caller = ARRAY_CALLER_DRIVER;
		for (uint32_t chip = first; chip < end; chip += 2) {
			uint32_t *row = &step->node_rows[chip / 2];

			if (*row < params->memory_bits)
				continue;
			array_fail(step, "the rows hook gave chip %u row %u, "
			    "beyond the memory's %u", chip, *row,
			    params->memory_bits);
			/* The failed step still resolves; keep it in bounds. */
			*row = 0;
		}
	}
}

static void
call_part_receives(cm2_array_t *array, array_step_t *step, uint32_t s)
{
	ARRAY_FOREACH_PART(p, hooked_parts(step->cycle, s,
	    array->receive_parts)) {
		step->caller = p;
		array->params.part_ops[p]->receive(array->params.part_self[p],
		    step, step->range);
	}
}

/*
 * Resolve one bus from every slot, once its drivers have been checked;
 * the check gives each section's declared drivers, the only ones the
 * memory lanes read.
 */
static void
resolve_bus(cm2_array_t *array, array_step_t *step, array_bus_t bus)
{
	uint8_t declared[CM2_ARRAY_MAX_SECTIONS];

	check_drivers(array, step, bus, declared);
	switch (bus) {
	case ARRAY_BUS_LO:
	case ARRAY_BUS_HI:
	case ARRAY_BUS_CHECK:
		resolve_memory(array, step, bus, declared);
		break;
	case ARRAY_BUS_INSTR:
		resolve_instr(array, step);
		break;
	case ARRAY_BUS_CUBE:
		resolve_cube(array, step);
		break;
	case ARRAY_BUS_GLOBAL:
		resolve_global(array, step);
		break;
	}
}

/*
 * Check every driver of one bus against its declarations in its section.
 * A driver fails the array when it drives lines it did not declare, lines
 * outside the bus, or part of a bus it must drive whole: a bus it declares
 * in drives, in every cycle, and the instruction bus, which a driver
 * drives whole or not at all, since no source describes a READ that takes
 * some lines from a driver and the rest from the pull-up. A slot that
 * keeps the rule on every chip of the section, as a working driver's
 * does, is passed in one pass; only a slot that breaks it is looked at
 * chip by chip, for the failure's message. declared[s] receives the
 * drivers that declare the bus in section s, a bit per driver: unless
 * the step has failed, no other driver drove a line of the section.
 */
static void
check_drivers(cm2_array_t *array, array_step_t *step, array_bus_t bus,
    uint8_t declared[CM2_ARRAY_MAX_SECTIONS])
{
	uint16_t pins = bus_pins(bus);

	_Static_assert(ARRAY_DRIVER_COUNT <= 8, "a driver mask is 8 bits");
	for (uint32_t s = 0; s < array->params.sections; s++) {
		bool clocked = array_bundle_clocks(step->bundle, s);
		array_range_t range = array_section_range(array, s);
		const array_cycle_t *cycle = NULL;
		uint32_t first, end;

		array_range_chips(array, range, &first, &end);
		declared[s] = 0;
		if (clocked) {
			cycle = array_bundle_cycle(step->bundle, s);
			step->section = s;
			step->cycle = cycle;
		}
		/*
		 * A section the bundle does not clock has no cycle and no
		 * driver: nothing may drive its chips' pins.
		 */
		for (int driver = 0; driver < ARRAY_DRIVER_COUNT; driver++) {
			bool declares = clocked && declares_bus(&array->params,
			    cycle, s, driver, bus);
			drive_rule_t rule = {
				.pins = pins,
				.declared = declares,
				.always = declares && always_drives(cycle, s,
				    driver, bus),
				.whole_if_driven = bus == ARRAY_BUS_INSTR,
			};

			if (declares)
				declared[s] |= (uint8_t)(1U << driver);
			if (drive_keeps_rule(&rule, step->slots[driver].driven,
			    first, end))
				continue;
			report_drive_failures(step, &rule, driver, bus, first,
			    end);
		}
	}
}

/*
 * Whether a driver's slot keeps rule on chips first to end: the faults
 * of every chip, ORed together, are none. drive_faults() inlines into a
 * loop without branches, so a working driver's slot costs one pass.
 */
static bool
drive_keeps_rule(const drive_rule_t *rule, const uint16_t *driven,
    uint32_t first, uint32_t end)
{
	unsigned int faults = 0;

	for (uint32_t chip = first; chip < end; chip++)
		faults |= drive_faults(rule, driven[chip]);
	return (faults == 0);
}

/*
 * How a chip's driven lines break rule, as DRIVE_FAULT_ bits: lines
 * driven though the driver declares nothing, or lines outside the bus
 * or short of the whole bus on a chip that must drive it whole. The
 * conditions combine with & and | rather than && and ||, so the
 * function has no branch and drive_keeps_rule()'s loop vectorizes.
 */
static unsigned int
drive_faults(const drive_rule_t *rule, uint16_t lines)
{
	unsigned int any = lines != 0;
	unsigned int outside = (lines & ~rule->pins) != 0;
	unsigned int lacking = (~lines & rule->pins) != 0;
	unsigned int whole = (unsigned int)rule->always |
	    ((unsigned int)rule->whole_if_driven & any);
	unsigned int undeclared = any & (unsigned int)!rule->declared;
	unsigned int partial = outside | (whole & lacking);

	return ((undeclared * DRIVE_FAULT_UNDECLARED) |
	    (partial * DRIVE_FAULT_PARTIAL));
}

/* Fail the step for each fault of driver on chips first to end. */
static void
report_drive_failures(array_step_t *step, const drive_rule_t *rule,
    int driver, array_bus_t bus, uint32_t first, uint32_t end)
{
	for (uint32_t chip = first; chip < end; chip++) {
		unsigned int faults = drive_faults(rule,
		    step->slots[driver].driven[chip]);

		if ((faults & DRIVE_FAULT_UNDECLARED) != 0)
			array_fail(step, "%s drives the %s of chip %u without "
			    "declaring it", driver_name(driver), bus_name(bus),
			    chip);
		if ((faults & DRIVE_FAULT_PARTIAL) != 0)
			array_fail(step, "%s leaves the %s of chip %u partly "
			    "undriven", driver_name(driver), bus_name(bus),
			    chip);
	}
}

/* A driver as a failure names it: the chips, or a part by its name. */
static const char *
driver_name(int driver)
{
	if (driver == ARRAY_DRIVER_CHIPS)
		return ("the chips");
	return (cm2_array_part_name((cm2_array_part_t)(driver - 1)));
}

/*
 * The memory lanes of every clocked section, filled with the stored
 * words (fill_stored_lanes()): the one fill both steps make, the step
 * bus by bus before it overlays the drivers and the one pass before
 * the first receive of a bundle whose lanes_read is set.
 */
static void
fill_clocked_lanes(cm2_array_t *array, array_step_t *step)
{
	ARRAY_FOREACH_CLOCKED(s, step->bundle->clocked)
		fill_stored_lanes(array, step, s, array_section_range(array,
		    s));
}

/*
 * Write the stored word of every chip of range, which lies inside the
 * clocked section s, at the row its node reaches, into step->data and
 * step->check: the lanes as the memory drives them. resolve_memory()
 * overlays the drivers on them; where none drives, they are the
 * resolved lanes. The chips are array_range_chips()'s, so a machine
 * with a partial block writes no entry past its last chip. The fill
 * reads memory and nothing else: it raises, records and fails nothing.
 */
static void
fill_stored_lanes(cm2_array_t *array, array_step_t *step, uint32_t s,
    array_range_t range)
{
	uint32_t first, end;

	array_range_chips(array, range, &first, &end);
	array->engine_ops->stored_words(array->engine, step,
	    array_bundle_cycle(step->bundle, s), first, end, step->data,
	    step->check);
}

/*
 * The memory lanes of one group, chip by chip, over the stored words
 * fill_stored_lanes() wrote: a lane with two or more drivers is
 * bus-conflict; a lane a write enable selects that nothing drives is
 * floating-write; a driven lane takes its driver's level, and an
 * undriven one keeps the stored bit, since the memory drives every lane
 * it does not write. Only the drivers declared[s] names are read:
 * check_drivers(), which filled it, has failed the step if any other
 * drove a line, and a failed step is discarded whatever it resolved.
 */
static void
resolve_memory(cm2_array_t *array, array_step_t *step, array_bus_t bus,
    const uint8_t declared[CM2_ARRAY_MAX_SECTIONS])
{
	uint16_t pins = bus_pins(bus);

	ARRAY_FOREACH_CLOCKED(s, step->bundle->clocked) {
		const array_cycle_t *cycle = array_bundle_cycle(step->bundle,
		    s);
		uint8_t drivers = declared[s];
		bool written = bus == ARRAY_BUS_LO ? cycle->write.lo :
		    bus == ARRAY_BUS_HI ? cycle->write.hi :
		    cycle->write.lo || cycle->write.hi;
		uint32_t first, end;

		/* With no driver and no write every lane keeps its fill. */
		if (drivers == 0 && !written)
			continue;
		step->section = s;
		step->cycle = cycle;
		array_range_chips(array, array_section_range(array, s),
		    &first, &end);
		for (uint32_t chip = first; chip < end; chip++) {
			uint16_t driven = 0, levels = 0;

			for (int d = 0; d < ARRAY_DRIVER_COUNT; d++) {
				uint16_t mine;

				if ((drivers >> d & 1) == 0)
					continue;
				mine = step->slots[d].driven[chip] & pins;
				if ((driven & mine) != 0)
					raise_lane_stop(step,
					    ARRAY_STOP_BUS_CONFLICT, chip, bus);
				driven |= mine;
				levels |= step->slots[d].value[chip] & mine;
			}
			if (written && driven != pins)
				raise_lane_stop(step, ARRAY_STOP_FLOATING_WRITE,
				    chip, bus);
			if (bus == ARRAY_BUS_CHECK)
				step->check[chip] = (uint8_t)(
				    (step->check[chip] & ~driven) | levels);
			else
				step->data[chip] = (uint16_t)(
				    (step->data[chip] & ~driven) | levels);
		}
	}
}

/*
 * The cube pins resolve once per latching bundle, through the cube-wire
 * part, from the chips' drive slot: the chips are the pins' only drivers.
 * A bundle without a latching section resolves nothing, and its chips
 * drove nothing (array_cycle_t.cube_sends). A latching code stops at
 * decode while the part is unmodeled, so a latching bundle reaches the
 * step only with the part modeled.
 */
static void
resolve_cube(cm2_array_t *array, array_step_t *step)
{
	const cm2_array_params_t *params = &array->params;
	const int cube = CM2_ARRAY_PART_CUBE_WIRES;

	if (!step->bundle->latching)
		return;
	if (params->part_state[cube] != CM2_ARRAY_PART_MODELED ||
	    params->part_ops[cube]->resolve == NULL) {
		array_fail(step, "a latching bundle reached the step without "
		    "a cube-wire part that resolves the pins");
		return;
	}
	step->caller = cube;
	params->part_ops[cube]->resolve(params->part_self[cube], step,
	    &step->slots[ARRAY_DRIVER_CHIPS], step->cube_pins);
	step->caller = ARRAY_CALLER_DRIVER;
}

/*
 * Each section's instruction bus in a bus read carries the word of the
 * chip its selection names, the register of the matrix board it
 * addresses, or the readback register of the I/O board its I/O select
 * names; a section whose bus nothing drives reads 0xFFFF (inference
 * undriven-bus-ones, recorded where a sample takes the word). The
 * selection, the I/O select and the bus-read rule admit one driver per
 * section, and check_drivers() made each driver drive the whole bus or
 * none of it. This only gathers the drivers; settle_instr_bus() holds
 * the rule.
 */
static void
resolve_instr(cm2_array_t *array, array_step_t *step)
{
	ARRAY_FOREACH_CLOCKED(s, step->bundle->clocked) {
		array_range_t range = array_section_range(array, s);
		const array_cycle_t *cycle;
		unsigned int drivers = 0;
		uint16_t word = 0;
		uint32_t first, end;

		cycle = array_bundle_cycle(step->bundle, s);
		step->section = s;
		step->cycle = cycle;
		if (array_cycle_reads_bus(cycle)) {
			array_range_chips(array, range, &first, &end);
			for (int d = 0; d < ARRAY_DRIVER_COUNT; d++) {
				for (uint32_t chip = first; chip < end;
				    chip++) {
					if (step->slots[d].driven[chip] == 0)
						continue;
					drivers++;
					word = step->slots[d].value[chip];
				}
			}
		}
		settle_instr_bus(step, s, drivers, word);
	}
}

/*
 * Settles section s's instruction bus from the number of whole-bus
 * drivers it had and the word the last of them drove, on both of the
 * packed engine's steps. Only a section whose cycle reads the bus, a
 * READ or a register read of the I/O system (array_cycle_reads_bus()),
 * samples it; with no driver the pull-ups make it all ones.
 */
static void
settle_instr_bus(array_step_t *step, uint32_t s, unsigned int drivers,
    uint16_t word)
{
	step->instr_bus[s] = 0;
	step->instr_driven[s] = false;
	if (!array_cycle_reads_bus(step->cycle))
		return;
	if (drivers > 1)
		array_fail(step, "section %u's instruction bus has %u "
		    "drivers", s, drivers);
	if (drivers == 0)
		word = 0xffff;
	step->instr_bus[s] = word;
	step->instr_driven[s] = drivers != 0;
	step->outputs[s].read = drivers != 0 ? CM2_ARRAY_READ_DRIVEN :
	    CM2_ARRAY_READ_UNDRIVEN;
	step->outputs[s].read_data = word;
}

/*
 * Each section half's global line is the OR of its chips' global pins,
 * which share it through a pull-up (manual 7.6); only a STORE or a ROUTE
 * drives it [BETA pp. 8-9, 29].
 */
static void
resolve_global(cm2_array_t *array, array_step_t *step)
{
	ARRAY_FOREACH_CLOCKED(s, step->bundle->clocked) {
		array_range_t range = array_section_range(array, s);
		uint8_t lines = 0;
		uint32_t first, end;

		step->section = s;
		step->cycle = array_bundle_cycle(step->bundle, s);
		array_range_chips(array, range, &first, &end);
		for (int d = 0; d < ARRAY_DRIVER_COUNT; d++) {
			for (uint32_t chip = first; chip < end; chip++) {
				if ((step->slots[d].driven[chip] &
				    step->slots[d].value[chip] & 1) != 0)
					lines |= (uint8_t)(1U <<
					    array_chip_half(array, chip));
			}
		}
		settle_global_lines(step, s, lines);
	}
}

/*
 * Settles section s's global lines from the halves whose line a chip
 * pulled (bit h for half h).
 */
static void
settle_global_lines(array_step_t *step, uint32_t s, uint8_t lines)
{
	step->outputs[s].global_cycle = step->cycle->op == ARRAY_OP_STORE ||
	    step->cycle->op == ARRAY_OP_ROUTE;
	if (lines != 0 && !step->outputs[s].global_cycle)
		array_fail(step, "section %u's global line was driven "
		    "outside STORE and ROUTE", s);
	step->outputs[s].global_lines = lines;
}

/*
 * The lane stops have no action: the lane rule raises them, and accepts
 * them only where the section's declared drivers leave the rule open.
 */
static void
raise_lane_stop(array_step_t *step, array_stop_reason_t reason, uint32_t chip,
    array_bus_t bus)
{
	array_stop_t offered = {
		.cycle = step->bundle->cycle,
		.reason = reason,
		.chip = chip,
		.action_rank = ARRAY_NO_ACTION_RANK,
		.inference = CM2_INFERENCE_NONE,
	};

	if (!array_lane_rule_open(&step->array->params, step->cycle,
	    step->section, bus)) {
		array_fail(step, "stop %s on the %s of chip %u, which the "
		    "declared drivers rule out",
		    array_stop_reasons[reason].name, bus_name(bus), chip);
		return;
	}
	set_stop(step, &offered);
}

static void
set_stop(array_step_t *step, const array_stop_t *offered)
{
	if (array_stop_precedes(offered, &step->stop))
		step->stop = *offered;
}

/*
 * The one row a section's cycle reaches memory at in every chip, for its
 * written bit: the cycle's row, or the per-node rows a part's rows hook
 * gave when they are all one row. Per-node rows that differ reach no row
 * in every chip, so they complete none: false, *row untouched.
 */
static bool
section_memory_row(const cm2_array_t *array, const array_step_t *step,
    uint32_t s, const array_cycle_t *cycle, uint32_t *row)
{
	uint32_t first, end, common;

	if (cycle->node_rows_parts == 0) {
		*row = array_cycle_row(cycle);
		return (true);
	}
	array_range_chips(array, array_section_range(array, s), &first, &end);
	common = array_cycle_memory_row(step, cycle, first);
	for (uint32_t chip = first; chip < end; chip += 2) {
		if (array_cycle_memory_row(step, cycle, chip) != common)
			return (false);
	}
	*row = common;
	return (true);
}

/*
 * Whether every row a section's cycle reads memory at is written in the
 * section: the cycle's row, or each node's own row in a cycle that takes
 * a part's per-node rows.
 */
static bool
memory_rows_written(const cm2_array_t *array, const array_step_t *step,
    uint32_t s, const array_cycle_t *cycle)
{
	uint32_t first, end;

	if (cycle->node_rows_parts == 0)
		return (written_get(array, s, CM2_ARRAY_WRITTEN_MEMORY,
		    array_cycle_row(cycle)));
	array_range_chips(array, array_section_range(array, s), &first, &end);
	for (uint32_t chip = first; chip < end; chip += 2) {
		if (!written_get(array, s, CM2_ARRAY_WRITTEN_MEMORY,
		    array_cycle_memory_row(step, cycle, chip)))
			return (false);
	}
	return (true);
}

/*
 * The inferences the driver decides from what it keeps, for each clocked
 * section in order: power-up-zero when the section's actions read an item
 * whose written bit is clear; the source fields' inferences when the
 * cycle reads ALU-SUM or COND that a RUG read or a LOADI loaded; and the
 * inferences the section's record marks (record_mask_inferences()).
 */
static void
record_driver_inferences(cm2_array_t *array, array_step_t *step)
{
	const uint64_t memory = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);

	ARRAY_FOREACH_CLOCKED(s, step->bundle->clocked) {
		const array_section_state_t *state = &array->section[s];
		const array_cycle_t *cycle;
		uint64_t reads, writes, unwritten;

		cycle = array_bundle_cycle(step->bundle, s);
		step->section = s;
		step->cycle = cycle;
		record_mask_inferences(array, step, s, cycle);

		array_section_actions(cycle, s, &reads, &writes);
		unwritten = reads & ~state->written_items & ~memory;
		if ((reads & memory) != 0 &&
		    !memory_rows_written(array, step, s, cycle))
			unwritten |= memory;
		if (unwritten != 0)
			array_record(step, CM2_INFERENCE_POWER_UP_ZERO,
			    CM2_ARRAY_NO_CHIP);

		if ((reads & ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_ALU_SUM)) != 0 &&
		    state->latches.alu_sum_source == CM2_ARRAY_ALU_SUM_RUG_READ)
			array_record(step, CM2_INFERENCE_RUG_READ_SIDE_EFFECTS,
			    CM2_ARRAY_NO_CHIP);
		if ((reads & ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_COND)) == 0)
			continue;
		switch (state->latches.cond_source) {
		case CM2_ARRAY_COND_RUG_READ:
			array_record(step, CM2_INFERENCE_RUG_READ_SIDE_EFFECTS,
			    CM2_ARRAY_NO_CHIP);
			break;
		case CM2_ARRAY_COND_LOADI_SELECTED:
		case CM2_ARRAY_COND_LOADI_SELECTED_SAME_WORD:
			array_record_selection(step, ARRAY_SELECT_CHIP,
			    state->latches.cond_source ==
			    CM2_ARRAY_COND_LOADI_SELECTED_SAME_WORD,
			    CM2_ARRAY_NO_CHIP);
			break;
		case CM2_ARRAY_COND_LOADI_UNMATCHED:
		case CM2_ARRAY_COND_LOADI_UNMATCHED_SAME_WORD:
			array_record_selection(step, ARRAY_SELECT_NONE,
			    state->latches.cond_source ==
			    CM2_ARRAY_COND_LOADI_UNMATCHED_SAME_WORD,
			    CM2_ARRAY_NO_CHIP);
			break;
		case CM2_ARRAY_COND_OTHER:
			break;
		}
	}
}

/*
 * The inferences a section's record marks, which the array records as the
 * executor of the bundle, so that a bundle a stop discards records
 * nothing however far its producer ran ahead: the marks the record
 * applies whenever set, then the provenance of the values the cycle uses.
 */
static void
record_mask_inferences(cm2_array_t *array, array_step_t *step, uint32_t s,
    const array_cycle_t *cycle)
{
	const cm2_section_record_t *record = &step->bundle->records.section[s];

	/* Most records mark nothing; they cost one test per step. */
	if ((record->provenance | record->inferred | record->seq_marks) == 0)
		return;
	record_applied_marks(array, step, record);
	record_used_provenance(step, s, cycle, record);
}

/*
 * Every set bit of a recorder member that marks inferences (inferred and
 * seq_marks), as the registry entry its name resolved to at creation, in
 * whatever cycle the bundle executes.
 */
static void
record_applied_marks(const cm2_array_t *array, array_step_t *step,
    const cm2_section_record_t *record)
{
	for (int r = 0; r < BUNDLE_RECORDER_COUNT; r++) {
		uint32_t mask;

		if (!bundle_recorders[r].marks_inferences)
			continue;
		mask = bundle_recorder_get(record, (bundle_recorder_id_t)r);
		for (uint32_t bit = 0; mask != 0; bit++, mask >>= 1) {
			if ((mask & 1) != 0)
				array_record(step, array->mark_inference[r][bit],
				    CM2_ARRAY_NO_CHIP);
		}
	}
}

/*
 * Each provenance bit whose value the section's cycle uses
 * (section_uses()), as its row's inference. Chip select's bit is not
 * among them: the selection's observers record it with the selection's
 * outcome (array_record_selection()).
 */
static void
record_used_provenance(array_step_t *step, uint32_t s,
    const array_cycle_t *cycle, const cm2_section_record_t *record)
{
	uint32_t provenance = bundle_recorder_get(record,
	    BUNDLE_RECORDER_PROVENANCE);
	uint8_t uses;

	if (provenance == 0)
		return;
	uses = section_uses(cycle, s);
	for (size_t r = 0; r < array_provenance_row_count; r++) {
		const array_provenance_row_t *row = &array_provenance_rows[r];

		if (!row->selection && (provenance & row->bit) != 0 &&
		    (uses & row->bit) != 0)
			array_record(step, row->inference, CM2_ARRAY_NO_CHIP);
	}
}

/*
 * The marked values a section's cycle uses: the decode's uses, which
 * follow from the cycle's declarations, with the value of every
 * provenance row whose field bundle_fields.c lists for a part whose
 * fields the section consumes (array_selection_t.field_parts). A part
 * listed as reading a field counts as using it in every cycle whose
 * fields it acts on, so the rule can add a record no result depends on,
 * but never miss one; a part that only settles consumes none.
 */
static uint8_t
section_uses(const array_cycle_t *cycle, uint32_t s)
{
	uint8_t uses = cycle->uses;

	ARRAY_FOREACH_PART(p, cycle->selection[s].field_parts) {
		for (size_t r = 0; r < array_provenance_row_count; r++) {
			const array_provenance_row_t *row =
			    &array_provenance_rows[r];

			if (!row->selection &&
			    bundle_field_lists_part(row->field,
			    (cm2_array_part_t)p))
				uses |= row->bit;
		}
	}
	return (uses);
}

/*
 * The section-wide latches after a cycle: they load only from bundle
 * fields and constants [BETA pp. 6-9]. LOADA loads ALU-CARRY from ALUC,
 * LOADB ALU-SUM from ALUS, STORE the edge latch from EDGE, and LOADI,
 * RUG-R-A and RUG-R-C load ALU-SUM with 0xF0, under which the sum is A.
 * The source fields record what loaded ALU-SUM and COND, for the
 * inferences a later reader of them rests on: a LOADI's COND with its
 * selection's outcome and whether the LOADI's own word loaded the chip
 * select (chip_select_same_word, its section's provenance).
 */
static array_section_latches_t
next_latches(const array_cycle_t *cycle, uint32_t s,
    bool chip_select_same_word, const array_section_latches_t *before)
{
	array_section_latches_t after = *before;
	bool unmatched;

	switch (cycle->op) {
	case ARRAY_OP_LOADA:
		after.alu_carry = cycle->u.loada.aluc;
		break;
	case ARRAY_OP_LOADB:
		after.alu_sum = cycle->u.loadb.alus;
		after.alu_sum_source = CM2_ARRAY_ALU_SUM_OTHER;
		after.cond_source = CM2_ARRAY_COND_OTHER;
		break;
	case ARRAY_OP_STORE:
		/* The edge latch, below. */
		break;
	case ARRAY_OP_LOADI:
		after.alu_sum = 0xf0;
		after.alu_sum_source = CM2_ARRAY_ALU_SUM_OTHER;
		unmatched = cycle->selection[s].kind == ARRAY_SELECT_NONE;
		if (chip_select_same_word)
			after.cond_source = unmatched ?
			    CM2_ARRAY_COND_LOADI_UNMATCHED_SAME_WORD :
			    CM2_ARRAY_COND_LOADI_SELECTED_SAME_WORD;
		else
			after.cond_source = unmatched ?
			    CM2_ARRAY_COND_LOADI_UNMATCHED :
			    CM2_ARRAY_COND_LOADI_SELECTED;
		break;
	case ARRAY_OP_RUG:
		if (cycle->u.rug.op == ARRAY_RUG_R_A ||
		    cycle->u.rug.op == ARRAY_RUG_R_C) {
			after.alu_sum = 0xf0;
			after.alu_sum_source = CM2_ARRAY_ALU_SUM_RUG_READ;
			after.cond_source = CM2_ARRAY_COND_RUG_READ;
		}
		break;
	case ARRAY_OP_NOP:
	case ARRAY_OP_READ:
	case ARRAY_OP_ROUTE:
		break;
	case ARRAY_OP_COUNT:
		cm2_fatal("opcode out of range");
	}
	after.edge = array_cycle_edge(cycle, before->edge);
	after.router_pending = next_router_pending(cycle,
	    before->router_pending);
	return (after);
}

/*
 * The router-pending field after a cycle: a router action, a ROUTE or a
 * RUG write of a router register, has applied the pending effects to the
 * router's state and clears it; a LOADA adds its effect, and a STORE adds
 * its own and replaces the last STORE's CUBE field with its own; every
 * other cycle leaves it. The field is a function of the bundle sequence
 * alone, whether or not the router is modeled.
 */
static uint8_t
next_router_pending(const array_cycle_t *cycle, uint8_t pending)
{
	if (cycle->router_action)
		return (0);
	if (cycle->op == ARRAY_OP_LOADA)
		return ((uint8_t)(pending | CM2_ARRAY_ROUTER_PENDING_LOADA));
	if (cycle->op == ARRAY_OP_STORE)
		return ((uint8_t)((pending & CM2_ARRAY_ROUTER_PENDING_LOADA) |
		    CM2_ARRAY_ROUTER_PENDING_STORE |
		    cycle->u.store.cube << CM2_ARRAY_ROUTER_PENDING_CUBE_SHIFT));
	return (pending);
}

/*
 * Commit everything the step computed, in one place: memory and the
 * chips, the parts, then per clocked section the latches, the written
 * bits the step's coverage completes, the bundle's sense outputs and the
 * mark summary, then the inferences the step recorded, and last the path
 * counters, so that a bundle that stops or fails counts on no path. A
 * section the bundle does not clock keeps all of it. one_pass: the engine
 * took the step in one pass (step_chips_alone()).
 */
static void
commit_step(cm2_array_t *array, array_step_t *step, bool one_pass)
{
	const array_bundle_t *bundle = step->bundle;

	if (array_audit_open(array))
		array_audit_bundle_begins(array, bundle);
	array->engine_ops->commit(array->engine, step);
	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		array_range_t range = array_section_range(array, s);
		const array_cycle_t *cycle;

		cycle = array_bundle_cycle(bundle, s);
		ARRAY_FOREACH_PART(p, hooked_parts(cycle, s,
		    array->commit_parts))
			array->params.part_ops[p]->commit(
			    array->params.part_self[p], range);
		if (cycle->lights != NULL)
			array_lights_commit(array, range);
	}

	ARRAY_FOREACH_CLOCKED(s, bundle->clocked) {
		array_section_state_t *state = &array->section[s];
		array_range_t range = array_section_range(array, s);
		array_section_latches_t latches;
		const array_cycle_t *cycle;
		uint64_t reads, writes, covered;

		cycle = array_bundle_cycle(bundle, s);
		latches = next_latches(cycle, s,
		    array_bundle_selection_same_word(bundle, s),
		    &state->latches);
		if (array_audit_open(array))
			audit_latches(array, s, &state->latches, &latches);
		state->latches = latches;

		array_section_actions(cycle, s, &reads, &writes);
		covered = array->engine_ops->covered(array->engine, array,
		    range);
		set_completed_items(array, step, s, cycle, writes, covered);

		pipeline_record(&state->pipeline, &step->outputs[s]);
	}
	if (array_audit_open(array))
		array_audit_bundle_ends(array, bundle);
	array->marks.parity_chips =
	    array->engine_ops->parity_chips(array->engine);

	for (uint32_t i = 0; i < step->recorded_count; i++)
		cm2_inference_exercise(&array->sealed->record,
		    (cm2_inference_t)step->recorded_list[i], bundle->cycle);
	array->next_execute++;
	array->counters[CM2_ARRAY_COUNTER_SERIAL_BUNDLES]++;
	if (one_pass)
		array->counters[CM2_ARRAY_COUNTER_CHIPS_ALONE_BUNDLES]++;
	trace_bundle(array, bundle);
}

/*
 * Set section s's written bits of the items its step completed: of the
 * items in its actions' writes, those the engine's coverage holds, and
 * the section-wide latches, which a load always loads whole. Memory's bit
 * is its one row's, when section_memory_row() finds one. Every other
 * item's bit is set only where it is clear, since written_set() would
 * leave a set bit as it is and report no change to an audit. An audit
 * window notes only the first change, so the items are visited in
 * ascending order, memory first, which fixes the change a refusal names.
 */
static void
set_completed_items(cm2_array_t *array, const array_step_t *step,
    uint32_t s, const array_cycle_t *cycle, uint64_t writes,
    uint64_t covered)
{
	const uint64_t memory = ARRAY_ITEM_BIT(CM2_ARRAY_WRITTEN_MEMORY);
	uint64_t completed, newly_written;
	uint32_t row = 0;

	completed = writes & (covered | array->section_wide_items);
	if ((completed & memory) != 0 &&
	    section_memory_row(array, step, s, cycle, &row))
		written_set(array, s, CM2_ARRAY_WRITTEN_MEMORY, row, true);

	newly_written = completed & ~memory & ~array->section[s].written_items;
	for (uint64_t left = newly_written; left != 0; left &= left - 1)
		written_set(array, s,
		    (cm2_array_written_t)__builtin_ctzll(left), 0, true);
}

/*
 * The audit's comparison of a section's latches: each section field the
 * item table declares, but the lights' observation-only one, which only
 * the lights' commit changes.
 */
static void
audit_latches(cm2_array_t *array, uint32_t s,
    const array_section_latches_t *before,
    const array_section_latches_t *after)
{
	for (int field = 0; field < CM2_ARRAY_SECTION_FIELD_COUNT; field++) {
		cm2_array_item_t item = {
			.kind = CM2_ARRAY_ITEM_SECTION,
			.field = (uint32_t)field,
			.section = s,
		};
		uint64_t was, now;

		if (array_item_is_light(&item))
			continue;
		was = latch_field(before, (cm2_array_section_field_t)field);
		now = latch_field(after, (cm2_array_section_field_t)field);
		if (was != now) {
			array_audit_changed(array, &item, was, now);
			return;
		}
	}
}

static void
discard_step(cm2_array_t *array, array_step_t *step)
{
	array->engine_ops->discard(array->engine);
	ARRAY_FOREACH_CLOCKED(s, step->bundle->clocked) {
		const array_cycle_t *cycle;

		cycle = array_bundle_cycle(step->bundle, s);
		ARRAY_FOREACH_PART(p, hooked_parts(cycle, s,
		    array->discard_parts))
			array->params.part_ops[p]->discard(
			    array->params.part_self[p]);
	}
}

/* A trace sink sees each executed bundle, then what the next cycle samples. */
static void
trace_bundle(cm2_array_t *array, const array_bundle_t *bundle)
{
	const array_sealed_t *sealed = array->sealed;

	if (!sealed->traced)
		return;
	if (sealed->trace.bundle != NULL)
		sealed->trace.bundle(sealed->trace.self, bundle->cycle,
		    array->params.sections, &bundle->records);
	trace_sense(array);
}

/*
 * The sense outputs a microword would sample in the next cycle, for a sink
 * that wants them; read without recording anything.
 */
static void
trace_sense(cm2_array_t *array)
{
	const array_sealed_t *sealed = array->sealed;
	bool rests_on[CM2_INFERENCE_COUNT];

	if (!sealed->traced || !sealed->trace.want_sense ||
	    sealed->trace.sense == NULL)
		return;
	for (uint32_t s = 0; s < array->params.sections; s++) {
		uint16_t global, read_data, error_lines;

		global = array_sample_value(array, CM2_ARRAY_OUTPUT_GLOBAL, s,
		    rests_on);
		read_data = array_sample_value(array,
		    CM2_ARRAY_OUTPUT_READ_DATA, s, rests_on);
		error_lines = array_sample_value(array, CM2_ARRAY_OUTPUT_ERROR,
		    s, rests_on);
		sealed->trace.sense(sealed->trace.self, array->next_execute,
		    s, global, read_data, error_lines);
	}
}

/*
 * A modeled stop: the array stays as it was after the previous bundle,
 * and every bundle queued after the stopping one is discarded. bundle is
 * the stopping bundle, or NULL for a stop at a sample.
 */
static void
stop_array(cm2_array_t *array, const array_stop_t *stop,
    const array_bundle_t *bundle)
{
	const array_sealed_t *sealed = array->sealed;
	cm2_array_stop_info_t info;

	array->stop = *stop;
	array->run = CM2_ARRAY_STOPPED;
	array_audit_stopped(array);
	discard_queue(array);
	if (sealed->traced && sealed->trace.stop != NULL) {
		array_stop_info(stop, &info);
		sealed->trace.stop(sealed->trace.self, &info,
		    array->params.sections,
		    bundle != NULL ? &bundle->records : NULL);
	}
}

static void
fail_array(cm2_array_t *array, cm2_status_t status, const char *format, ...)
{
	va_list arguments;

	array->run = CM2_ARRAY_FAILED;
	array->failure_status = status;
	va_start(arguments, format);
	(void)vsnprintf(array->failure, sizeof(array->failure), format,
	    arguments);
	va_end(arguments);
	discard_queue(array);
}

static cm2_status_t
failure_status(const cm2_array_t *array, cm2_error_t *error)
{
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "the array has failed (%s: %s) and accepts nothing but destroy",
	    cm2_status_name(array->failure_status), array->failure));
}

/*
 * Execute every queued bundle issued before cycle `before`. Each one
 * changes the state views read, so it makes every view stale, whatever
 * the call that drains goes on to do. A drain that executes a bundle is
 * counted, for the run-ahead depth the sequencer's benchmark reports.
 */
static cm2_status_t
drain(cm2_array_t *array, uint64_t before, cm2_error_t *error)
{
	bool counted = false;

	while (array->run == CM2_ARRAY_RUNNING && array->queue_count != 0) {
		array_bundle_t *bundle;

		if (queue_entry(array, 0)->cycle >= before)
			break;
		if (!counted) {
			array->counters[CM2_ARRAY_COUNTER_DRAINS]++;
			counted = true;
		}
		bundle = take_queue_head(array);
		array->generation++;
		execute_bundle(array, bundle);
	}
	if (array->run == CM2_ARRAY_FAILED)
		return (cm2_error_set(error, array->failure_status, "%s",
		    array->failure));
	return (CM2_OK);
}

cm2_status_t
array_drain_issued(cm2_array_t *array, cm2_error_t *error)
{
	return (drain(array, array->next_issue, error));
}

cm2_status_t
array_failure_status(const cm2_array_t *array, cm2_error_t *error)
{
	return (failure_status(array, error));
}

void
array_set_failed(cm2_array_t *array, cm2_status_t status,
    const char *format, ...)
{
	char message[CM2_ERROR_MESSAGE_MAX];
	va_list arguments;

	va_start(arguments, format);
	(void)vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);
	fail_array(array, status, "%s", message);
}

bool
array_trace_attached(const cm2_array_t *array)
{
	return (array->sealed->traced);
}

static void
discard_queue(cm2_array_t *array)
{
	while (array->queue_count != 0)
		take_back_queued_marks(array, take_queue_head(array));
	array->next_issue = array->next_execute;
}

/*
 * Remove the bundle at the queue's head and return it, for the drain and
 * the discard alike; its entry is not reused before the next issue.
 */
static array_bundle_t *
take_queue_head(cm2_array_t *array)
{
	array_bundle_t *bundle = queue_entry(array, 0);

	array->queue_head = (array->queue_head + 1) % array->queue_capacity;
	array->queue_count--;
	return (bundle);
}

/* Position queue_capacity is the scratch entry, outside the ring. */
static array_bundle_t *
queue_entry(const cm2_array_t *array, uint32_t position)
{
	size_t index = position == array->queue_capacity ? position :
	    (array->queue_head + position) % array->queue_capacity;

	return ((array_bundle_t *)(void *)(array->queue +
	    index * array->queue_stride));
}

/*
 * What a queued bundle may add to the mark summary before it executes: a
 * RUG write of register 21 can set Parity-p, a write that may deviate can
 * leave a deviating word at a row not known until then, and a part action
 * that declares arms can change what the part's issue hook reads. The
 * bundle keeps what it added and takes exactly that back.
 */
static void
add_queued_marks(cm2_array_t *array, array_bundle_t *bundle)
{
	bool parity_possible = array->marks.parity_chips != 0 ||
	    array->marks.queued_status_writes != 0;

	for (uint8_t c = 0; c < bundle->ncycles; c++) {
		const array_cycle_t *cycle = &bundle->cycles[c];

		if (cycle->op == ARRAY_OP_RUG &&
		    (cycle->u.rug.op == ARRAY_RUG_W_A ||
		    cycle->u.rug.op == ARRAY_RUG_W_C) &&
		    cycle->u.rug.reg == RUG_REG_STATUS)
			bundle->added_status_write = true;
		if (array_write_may_deviate(cycle, parity_possible ||
		    cycle->pmode || cycle->op == ARRAY_OP_ROUTE))
			bundle->added_deviating_write = true;
		for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
			if (cycle->parts.slot[p].acts &&
			    cycle->parts.slot[p].action.arms)
				bundle->added_arming |= (uint8_t)(1U << p);
		}
	}
	if (bundle->added_status_write)
		array->marks.queued_status_writes++;
	if (bundle->added_deviating_write)
		array->marks.queued_deviating_writes++;
	ARRAY_FOREACH_PART(p, bundle->added_arming)
		array->marks.queued_arming[p]++;
}

static void
take_back_queued_marks(cm2_array_t *array, const array_bundle_t *bundle)
{
	if (bundle->added_status_write)
		array->marks.queued_status_writes--;
	if (bundle->added_deviating_write)
		array->marks.queued_deviating_writes--;
	ARRAY_FOREACH_PART(p, bundle->added_arming)
		array->marks.queued_arming[p]--;
}

/*
 * Record the outputs of a bundle that clocked the section, as its next
 * clocked bundle: the READ word leaving recent[] moves into the read-data
 * register, which keeps it until the next READ's word replaces it
 * (inference read-data-timing), and the count advances.
 */
static void
pipeline_record(array_section_pipeline_t *pipeline,
    const array_bundle_outputs_t *outputs)
{
	array_bundle_outputs_t *leaving = &pipeline->recent[pipeline->clocked %
	    3];

	if (leaving->read != CM2_ARRAY_READ_NONE) {
		pipeline->rdata = leaving->read_data;
		pipeline->rdata_undriven =
		    leaving->read == CM2_ARRAY_READ_UNDRIVEN;
	}
	*leaving = *outputs;
	pipeline->clocked++;
}

/*
 * A pipeline entry in canonical form: lines only of the section's halves,
 * global lines only in a STORE or ROUTE, a read word of 0 without a READ
 * and 0xFFFF from an undriven bus. The late global lines, a part's, are
 * not tied to the chips' opcode. Execution produces only such entries,
 * and restore refuses any other.
 */
static bool
outputs_canonical(const cm2_array_t *array,
    const array_bundle_outputs_t *outputs)
{
	uint8_t halves = section_halves(array);

	if ((outputs->global_lines & ~halves) != 0 ||
	    (outputs->late_global_lines & ~halves) != 0 ||
	    (outputs->error_lines & ~halves) != 0)
		return (false);
	if (outputs->global_lines != 0 && !outputs->global_cycle)
		return (false);
	switch (outputs->read) {
	case CM2_ARRAY_READ_NONE:
		return (outputs->read_data == 0);
	case CM2_ARRAY_READ_DRIVEN:
		return (true);
	case CM2_ARRAY_READ_UNDRIVEN:
		return (outputs->read_data == 0xffff);
	}
	return (false);
}

uint64_t
array_outputs_pack(const array_bundle_outputs_t *outputs)
{
	return (CM2_ARRAY_OUTPUTS_PACK(outputs->global_lines,
	    outputs->error_lines, outputs->global_cycle ? 1 : 0,
	    outputs->read, outputs->read_data, outputs->late_global_lines));
}

void
array_outputs_unpack(uint64_t value, array_bundle_outputs_t *outputs)
{
	outputs->global_lines = (uint8_t)CM2_ARRAY_OUTPUTS_GLOBAL(value);
	outputs->error_lines = (uint8_t)CM2_ARRAY_OUTPUTS_ERROR(value);
	outputs->global_cycle = CM2_ARRAY_OUTPUTS_GLOBAL_CYCLE(value) != 0;
	outputs->read = (cm2_array_read_t)CM2_ARRAY_OUTPUTS_READ(value);
	outputs->read_data = (uint16_t)CM2_ARRAY_OUTPUTS_DATA(value);
	outputs->late_global_lines =
	    (uint8_t)CM2_ARRAY_OUTPUTS_LATE_GLOBAL(value);
}

static bool
written_get(const cm2_array_t *array, uint32_t s, cm2_array_written_t item,
    uint32_t row)
{
	const array_section_state_t *state = &array->section[s];

	if (item == CM2_ARRAY_WRITTEN_MEMORY)
		return ((state->written_rows[row / 64] >> (row % 64) & 1) != 0);
	return ((state->written_items & ARRAY_ITEM_BIT(item)) != 0);
}

/*
 * The one writer of written bits. While an audit window is open it
 * compares the bit it writes with the bit it replaces.
 */
static void
written_set(cm2_array_t *array, uint32_t s, cm2_array_written_t item,
    uint32_t row, bool value)
{
	array_section_state_t *state = &array->section[s];

	if (array_audit_open(array) &&
	    written_get(array, s, item, row) != value) {
		cm2_array_item_t changed = {
			.kind = CM2_ARRAY_ITEM_WRITTEN,
			.field = (uint32_t)item,
			.section = s,
			.row = item == CM2_ARRAY_WRITTEN_MEMORY ? row : 0,
		};

		array_audit_changed(array, &changed, value ? 0 : 1,
		    value ? 1 : 0);
	}

	if (item == CM2_ARRAY_WRITTEN_MEMORY) {
		uint64_t bit = UINT64_C(1) << (row % 64);

		if (value)
			state->written_rows[row / 64] |= bit;
		else
			state->written_rows[row / 64] &= ~bit;
		return;
	}
	if (value)
		state->written_items |= ARRAY_ITEM_BIT(item);
	else
		state->written_items &= ~ARRAY_ITEM_BIT(item);
}

static bool
view_current(const cm2_array_view_t *view, cm2_error_t *error)
{
	if (view->array == NULL || view->generation !=
	    view->array->generation) {
		(void)cm2_error_set(error, CM2_ERR_INVALID,
		    "the view is stale: the array was issued to, executed, "
		    "observed or restored since it was filled");
		return (false);
	}
	if (view->array->run == CM2_ARRAY_FAILED) {
		(void)failure_status(view->array, error);
		return (false);
	}
	return (true);
}

/*
 * Whether a part has all five schema hooks, its state declared by a
 * schema, or none of them: a snapshot, a digest and an engine pair each
 * take a part's state through some of them, so a part with only some
 * would reach one consumer and not another.
 */
static bool
schema_hooks_agree(const cm2_array_part_ops_t *ops)
{
	bool declared = ops->encode != NULL;

	return ((ops->differs != NULL) == declared &&
	    (ops->restore != NULL) == declared &&
	    (ops->layout != NULL) == declared &&
	    (ops->max_bytes != NULL) == declared);
}

/*
 * The parameters cm2_array_create() accepts. The router, the cube wires,
 * the matrix boards and the direct path are part of every processor board
 * and cannot be absent; the I/O system is absent in every supported
 * configuration and has no model. A modeled part has at least its decode
 * and idle hooks, the cube-wire part, alone, its resolve hook, and every
 * schema hook or none.
 */
cm2_status_t
array_validate_params(const cm2_array_params_t *params, cm2_error_t *error)
{
	uint32_t chips, section_processors, blocks;

	if (params->processors < CM2_ARRAY_MIN_PROCESSORS ||
	    params->processors > CM2_ARRAY_MAX_PROCESSORS ||
	    params->processors % 32 != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "processors: %u is not a multiple of 32 from 32 to 65536",
		    params->processors));
	if (params->memory_bits < CM2_ARRAY_MIN_MEMORY_BITS ||
	    params->memory_bits > CM2_ARRAY_MAX_MEMORY_BITS ||
	    (params->memory_bits & (params->memory_bits - 1)) != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "memory bits: %u is not a power of two from 64 to 2^20",
		    params->memory_bits));
	if (params->sections < 1 || params->sections > CM2_ARRAY_MAX_SECTIONS ||
	    params->processors % params->sections != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "sections: %u does not divide %u processors into 1 to 4 "
		    "equal sections", params->sections, params->processors));
	section_processors = params->processors / params->sections;
	if (section_processors % 32 != 0 ||
	    section_processors > CM2_ARRAY_MAX_SECTION_PROCESSORS)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "sections: %u processors per section is not a whole number "
		    "of nodes of at most 16384", section_processors));
	if (params->sections > 1 &&
	    section_processors % ARRAY_BLOCK_PROCESSORS != 0)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "sections: %u processors per section is not a whole number "
		    "of 1024-processor blocks", section_processors));
	chips = params->processors / 16;
	if (params->first_chip % 32 != 0 ||
	    params->first_chip > CM2_ARRAY_PHYSICAL_CHIPS - chips)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "first chip: %u is not a multiple of 32 leaving room for "
		    "%u chips below 4096", params->first_chip, chips));
	blocks = (params->processors + ARRAY_BLOCK_PROCESSORS - 1) /
	    ARRAY_BLOCK_PROCESSORS;
	if (params->shards > 64 || params->shards > blocks)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "shards: %u is more than 64 or than the machine's %u "
		    "1024-processor blocks", params->shards, blocks));
	if (params->chip_kinds == NULL || params->budget == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the chip kinds and the budget are required"));
	for (uint32_t chip = 0; chip < chips; chip++) {
		if ((int)params->chip_kinds[chip] < 0 ||
		    params->chip_kinds[chip] > CM2_CHIP_STUD)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "chip %u: kind %d is not a chip kind", chip,
			    (int)params->chip_kinds[chip]));
		if (params->chip_kinds[chip] != params->chip_kinds[0])
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "chip kinds: chip %u has kind %d and chip 0 kind "
			    "%d, but a machine has one chip kind", chip,
			    (int)params->chip_kinds[chip],
			    (int)params->chip_kinds[0]));
	}

	for (int p = 0; p < CM2_ARRAY_PART_COUNT; p++) {
		const cm2_array_part_ops_t *ops = params->part_ops[p];
		const char *name = cm2_array_part_name((cm2_array_part_t)p);
		cm2_array_part_state_t state = params->part_state[p];
		cm2_status_t status;

		status = array_check_part_state((cm2_array_part_t)p, state,
		    error);
		if (status != CM2_OK)
			return (status);
		if (state == CM2_ARRAY_PART_MODELED && (ops == NULL ||
		    ops->idle == NULL))
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "part %s: a modeled part needs its idle hook",
			    name));
		if (state == CM2_ARRAY_PART_MODELED && ops->receive != NULL &&
		    (ops->commit == NULL || ops->discard == NULL))
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "part %s: a part that receives needs its commit "
			    "and discard hooks", name));
		if (state == CM2_ARRAY_PART_MODELED &&
		    (ops->resolve != NULL) != (p == CM2_ARRAY_PART_CUBE_WIRES))
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "part %s: only the cube-wire part resolves the cube "
			    "pins, and it must", name));
		if (state == CM2_ARRAY_PART_MODELED && !schema_hooks_agree(ops))
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "part %s: a part has every schema hook or none",
			    name));
		if (state != CM2_ARRAY_PART_MODELED && ops != NULL)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "part %s: only a modeled part has hooks", name));
	}
	return (CM2_OK);
}

/*
 * The checks of a part's state alone: a value of the enumeration; present
 * for the parts every machine has, the router, the cube wires, the matrix
 * board and the direct path; and never unmodeled for the I/O system,
 * which every build models: a machine built from a configuration has it
 * modeled, and an engine-test machine has it modeled or absent.
 */
cm2_status_t
array_check_part_state(cm2_array_part_t part, cm2_array_part_state_t state,
    cm2_error_t *error)
{
	const char *name = cm2_array_part_name(part);

	if (state != CM2_ARRAY_PART_ABSENT &&
	    state != CM2_ARRAY_PART_UNMODELED &&
	    state != CM2_ARRAY_PART_MODELED)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "part %s: state %d is not a part state", name, (int)state));
	if (state == CM2_ARRAY_PART_ABSENT &&
	    (part == CM2_ARRAY_PART_ROUTER ||
	    part == CM2_ARRAY_PART_CUBE_WIRES ||
	    part == CM2_ARRAY_PART_MATRIX_BOARD ||
	    part == CM2_ARRAY_PART_DIRECT_PATH))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "part %s: every machine has one", name));
	if (part == CM2_ARRAY_PART_IO && state == CM2_ARRAY_PART_UNMODELED)
		return (cm2_error_set(error, CM2_ERR_UNSUPPORTED,
		    "part io: every build models the I/O system"));
	return (CM2_OK);
}

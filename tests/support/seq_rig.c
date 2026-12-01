/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer's rig (see seq_rig.h).
 */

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

#include "core/timing_impl.h"
#include "core/warning.h"
#include "net/net.h"
#include "seq/seq.h"
#include "seq/seq_units.h"
#include "support/seq_form.h"
#include "support/seq_rig.h"

#define SECTION_PROCESSORS	SEQ_RIG_SECTION_PROCESSORS
#define MEMORY_BITS		64	/* the least the array takes */
#define CHIP_PROCESSORS		SEQ_RIG_CHIP_PROCESSORS

static void	observe_core_slot(void *self, uint32_t core,
		    const seq_samples_t *samples, const seq_delta_t *delta,
		    const seq_effects_t *fx);
static cm2_status_t create_array(seq_rig_t *rig,
		    const seq_rig_params_t *params, cm2_error_t *error);
static cm2_status_t array_create(uint32_t sections, uint32_t memory_bits,
		    cm2_fastpath_set_t fastpaths, bool strict,
		    cm2_budget_t *budget, net_parts_t *net,
		    cm2_chip_kind_t **kinds, cm2_array_t **array,
		    cm2_error_t *error);
static cm2_status_t attach_trace(seq_rig_t *rig, cm2_error_t *error);
static void	require_ok(cm2_status_t status, const cm2_error_t *error,
		    const char *caller);
static bool	identified_equal(const seq_identified_t *a,
		    const seq_identified_t *b);

cm2_status_t
seq_rig_create(seq_rig_t *rig, const seq_rig_params_t *params,
    cm2_error_t *error)
{
	cm2_budget_limits_t limits;
	seq_params_t seq_params;
	cm2_status_t status;

	bzero(rig, sizeof(*rig));
	rig->cores = params->cores;
	bzero(&limits, sizeof(limits));
	limits.limit[CM2_RESOURCE_HOST_MEMORY] = CM2_BUDGET_UNLIMITED;
	limits.limit[CM2_RESOURCE_MICROCYCLES] = params->microcycles;
	cm2_budget_init(&rig->budget, &limits);
	cm2_warning_log_init(&rig->warnings);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++)
		rig->route.group[x] = (uint8_t)(1u << x);
	for (uint32_t h = 0; h < CM2_NEXUS_HOSTS; h++)
		rig->route.read_source[h] = -1;

	status = cm2_timing_init(&rig->timing, SEQ_RIG_COST_MODEL,
	    SEQ_RIG_CLOCK_HZ, params->cores, &rig->profile, error);
	if (status != CM2_OK)
		return (status);
	status = create_array(rig, params, error);
	if (status != CM2_OK) {
		seq_rig_destroy(rig);
		return (status);
	}

	bzero(&seq_params, sizeof(seq_params));
	seq_params.fastpaths = params->fastpaths;
	seq_params.warnings = &rig->warnings;
	seq_params.cores = params->cores;
	seq_params.scratch_words = SEQ_RIG_SCRATCH_WORDS;
	seq_params.clock_hz = SEQ_RIG_CLOCK_HZ;
	seq_params.layout = CM2_LAYOUT_PRIMARY;
	seq_params.section_chips = cm2_array_section_chips(rig->array);
	seq_params.strict = params->strict;
	status = seq_create(&seq_params, &rig->budget, &rig->seq, error);
	if (status != CM2_OK) {
		seq_rig_destroy(rig);
		return (status);
	}

	rig->observer.self = rig;
	rig->observer.core_slot = observe_core_slot;
	rig->env.array = rig->array;
	rig->env.timing = &rig->timing;
	rig->env.profile = rig->profile;
	rig->env.route = &rig->route;
	rig->env.budget = &rig->budget;
	rig->env.observer = &rig->observer;

	if (params->trace) {
		status = attach_trace(rig, error);
		if (status != CM2_OK) {
			seq_rig_destroy(rig);
			return (status);
		}
	}
	return (CM2_OK);
}

void
seq_rig_destroy(seq_rig_t *rig)
{
	if (rig->array != NULL && rig->trace_stream != NULL)
		(void)cm2_array_trace_detach(rig->array, NULL);
	if (rig->trace_stream != NULL)
		(void)fclose(rig->trace_stream);
	free(rig->trace_text);
	seq_form_free(rig->form);
	seq_destroy(rig->seq, &rig->budget);
	rig->form = NULL;
	cm2_array_destroy(rig->array);
	net_release(&rig->net);
	free(rig->kinds);
	rig->trace_stream = NULL;
	rig->trace_text = NULL;
	rig->seq = NULL;
	rig->array = NULL;
	rig->kinds = NULL;
}

static cm2_status_t
create_array(seq_rig_t *rig, const seq_rig_params_t *params,
    cm2_error_t *error)
{
	return (array_create(params->cores, params->memory_bits != 0 ?
	    params->memory_bits : MEMORY_BITS, params->fastpaths,
	    params->strict || params->array_strict, &rig->budget,
	    params->router ? &rig->net : NULL, &rig->kinds, &rig->array,
	    error));
}

/*
 * The sequencer tests' array: plain chips, and the matrix boards and the
 * direct path present without a model, so a bundle that uses one stops;
 * the router and the cube wires are modeled with net, unmodeled without.
 * Unlike the array tests' engine-test machine it leaves the matrix
 * boards unmodeled: no sequencer test addresses a board.
 */
cm2_status_t
seq_rig_array_create(uint32_t sections, cm2_fastpath_set_t fastpaths,
    bool strict, cm2_budget_t *budget, net_parts_t *net,
    cm2_chip_kind_t **kinds, cm2_array_t **array, cm2_error_t *error)
{
	return (array_create(sections, MEMORY_BITS, fastpaths, strict, budget,
	    net, kinds, array, error));
}

/* seq_rig_array_create() with memory_bits of memory per processor. */
static cm2_status_t
array_create(uint32_t sections, uint32_t memory_bits,
    cm2_fastpath_set_t fastpaths, bool strict, cm2_budget_t *budget,
    net_parts_t *net, cm2_chip_kind_t **kinds, cm2_array_t **array,
    cm2_error_t *error)
{
	cm2_array_params_t array_params;
	cm2_status_t status;
	uint32_t processors = sections * SECTION_PROCESSORS;
	uint32_t chips = processors / CHIP_PROCESSORS;

	*array = NULL;
	*kinds = calloc(chips, sizeof(**kinds));
	if (*kinds == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for the test machine's chip kinds"));
	for (uint32_t c = 0; c < chips; c++)
		(*kinds)[c] = CM2_CHIP_BETA;

	bzero(&array_params, sizeof(array_params));
	array_params.processors = processors;
	array_params.memory_bits = memory_bits;
	array_params.sections = sections;
	array_params.chip_kinds = *kinds;
	array_params.fastpaths = fastpaths;
	array_params.strict = strict;
	array_params.budget = budget;
	array_params.part_state[CM2_ARRAY_PART_ROUTER] =
	    CM2_ARRAY_PART_UNMODELED;
	array_params.part_state[CM2_ARRAY_PART_CUBE_WIRES] =
	    CM2_ARRAY_PART_UNMODELED;
	array_params.part_state[CM2_ARRAY_PART_MATRIX_BOARD] =
	    CM2_ARRAY_PART_UNMODELED;
	array_params.part_state[CM2_ARRAY_PART_DIRECT_PATH] =
	    CM2_ARRAY_PART_UNMODELED;
	if (net != NULL) {
		status = net_install(&array_params, net, error);
		if (status != CM2_OK)
			return (status);
	}
	status = cm2_array_create(&array_params, array, error);
	if (status != CM2_OK && net != NULL)
		net_release(net);
	return (status);
}

/* The text trace into a memory stream, without sense lines. */
static cm2_status_t
attach_trace(seq_rig_t *rig, cm2_error_t *error)
{
	cm2_array_trace_sink_t sink;

	rig->trace_stream = open_memstream(&rig->trace_text, &rig->trace_size);
	if (rig->trace_stream == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "no memory for the rig's trace"));
	cm2_array_text_trace(&rig->trace, rig->trace_stream, false, 0, &sink);
	return (cm2_array_trace_attach(rig->array, &sink, error));
}

/* Keep what each core of a committed slot received and produced. */
static void
observe_core_slot(void *self, uint32_t core, const seq_samples_t *samples,
    const seq_delta_t *delta, const seq_effects_t *fx)
{
	seq_rig_t *rig = self;

	rig->last[core].samples = *samples;
	rig->last[core].delta = *delta;
	rig->last[core].fx = *fx;
	rig->last_cores |= (uint8_t)(1u << core);
}

cm2_status_t
seq_rig_slot(seq_rig_t *rig, seq_slot_result_t *result, cm2_error_t *error)
{
	rig->last_cores = 0;
	return (seq_slot(rig->seq, &rig->env, result, error));
}

cm2_status_t
seq_rig_run(seq_rig_t *rig, uint64_t limit_tick, seq_rig_end_t *end,
    seq_slot_result_t *result, cm2_error_t *error)
{
	cm2_status_t status;

	bzero(result, sizeof(*result));
	for (;;) {
		if (seq_running_mask(rig->seq) == 0) {
			cm2_timing_idle_until(rig->profile, &rig->timing,
			    limit_tick);
			*end = SEQ_RIG_HALTED;
			return (CM2_OK);
		}
		if (rig->timing.next_start_tick >= limit_tick) {
			*end = SEQ_RIG_REACHED;
			return (CM2_OK);
		}
		status = seq_rig_slot(rig, result, error);
		if (status != CM2_OK)
			return (status);
		if (result->outcome == SEQ_STOPPED) {
			*end = SEQ_RIG_STOPPED;
			return (CM2_OK);
		}
	}
}

/* A refusal the rig's caller did not expect is a bug in the test. */
static void
require_ok(cm2_status_t status, const cm2_error_t *error, const char *caller)
{
	if (status != CM2_OK) {
		fprintf(stderr, "%s: %s\n", caller, error->message);
		abort();
	}
}

void
seq_rig_restore_open(seq_rig_t *rig)
{
	if (rig->form != NULL) {
		fprintf(stderr, "seq_rig_restore_open: a restore is open\n");
		abort();
	}
	rig->form = seq_form_take(rig->seq);
}

void
seq_rig_restore_core(seq_rig_t *rig, uint32_t core,
    const seq_core_t *registers)
{
	rig->form->core[core] = *registers;
}

bool
seq_rig_restore_close(seq_rig_t *rig)
{
	bool stopped;
	seq_t *fresh;

	fresh = seq_form_restore(rig->form, rig->seq, &rig->budget, &rig->env,
	    &stopped);
	seq_destroy(rig->seq, &rig->budget);
	rig->seq = fresh;
	seq_form_free(rig->form);
	rig->form = NULL;
	return (stopped);
}

void
seq_rig_put(seq_rig_t *rig, uint32_t core, uint16_t address,
    const cm2_microword_t *raw)
{
	seq_rig_restore_open(rig);
	seq_form_put(rig->form, core, address, raw);
	(void)seq_rig_restore_close(rig);
}

void
seq_rig_set_core(seq_rig_t *rig, uint32_t core, const seq_core_t *registers)
{
	seq_rig_restore_open(rig);
	seq_rig_restore_core(rig, core, registers);
	(void)seq_rig_restore_close(rig);
}

bool
seq_rig_host_write(seq_rig_t *rig, uint8_t members,
    const seq_core_t registers[CM2_ARRAY_MAX_SECTIONS])
{
	cm2_error_t error = { 0 };
	seq_host_batch_t batch;
	seq_host_done_t done;
	bool stopped;

	bzero(&batch, sizeof(batch));
	batch.kind = CM2_SEQ_WRITE;
	batch.cores = members;
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++)
		batch.registers[x] = registers[x];
	require_ok(seq_rig_host_batch(rig, &batch, &done, &stopped, &error),
	    &error, "seq_rig_host_write");
	return (stopped);
}

/* A batch operation is entered as the entry point that calls it is. */
cm2_status_t
seq_rig_host_batch(seq_rig_t *rig, const seq_host_batch_t *batch,
    seq_host_done_t *done, bool *stopped, cm2_error_t *error)
{
	cm2_status_t status;

	status = seq_enter(rig->seq, SEQ_ENTRY_RUN, error);
	if (status != CM2_OK)
		return (status);
	status = seq_host_batch(rig->seq, &rig->env, batch, done, stopped,
	    error);
	return (seq_leave(rig->seq, status, error));
}

bool
seq_rig_exercised(const seq_rig_t *rig, cm2_inference_t inference,
    uint64_t *cycle)
{
	cm2_inference_record_t record;

	cm2_array_inferences(rig->array, &record);
	return (cm2_inference_exercised(&record, inference, cycle));
}

/*
 * Two identifications, member by member: the struct's padding is not
 * written by the assignment that stores one.
 */
static bool
identified_equal(const seq_identified_t *a, const seq_identified_t *b)
{
	return (a->verdict == b->verdict &&
	    a->identity.entry == b->identity.entry &&
	    a->identity.dispatch_cycle == b->identity.dispatch_cycle &&
	    memcmp(a->digest.bytes, b->digest.bytes,
	    sizeof(a->digest.bytes)) == 0);
}

bool
seq_rig_observed_differ(const seq_rig_t *a, const seq_rig_t *b,
    uint32_t *core)
{
	for (uint32_t x = 0; x < a->cores; x++) {
		const seq_observed_t *in_a = seq_core_observed(a->seq, x);
		const seq_observed_t *in_b = seq_core_observed(b->seq, x);

		if (in_a->ififo_words != in_b->ififo_words ||
		    in_a->ofifo_words != in_b->ofifo_words ||
		    in_a->macros != in_b->macros ||
		    in_a->macros_kept != in_b->macros_kept ||
		    memcmp(in_a->macro_code, in_b->macro_code,
		    sizeof(in_a->macro_code)) != 0 ||
		    !identified_equal(&in_a->identified, &in_b->identified)) {
			*core = x;
			return (true);
		}
	}
	return (false);
}

const char *
seq_rig_trace(seq_rig_t *rig)
{
	if (rig->trace_stream == NULL)
		return ("");
	(void)fflush(rig->trace_stream);
	return (rig->trace_text != NULL ? rig->trace_text : "");
}

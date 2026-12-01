/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The machine-level engine pairs (see machine_pairs.h).
 */

#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/array.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>
#include <cm2/inspect.h>
#include <cm2/machine.h>
#include <cm2/timing.h>

#include "core/inspect_impl.h"
#include "core/internal.h"
#include "core/machine_impl.h"
#include "frontend/frontend.h"
#include "frontend/standin.h"
#include "support/machine_drive.h"
#include "support/machine_pairs.h"
#include "support/observer_pair.h"

/* What one step did on one machine of the fast-path pair. */
typedef struct native_result {
	cm2_status_t		status;
	cm2_machine_reply_t	reply;
	cm2_machine_run_t	run;
	uint64_t		ran;
} native_result_t;

/*
 * One run of the posting pair: a machine and the stream it was given,
 * whose quantum the snapshot pairs' funnel_step() keeps to.
 */
typedef struct posting_run {
	cm2_machine_t	*m;
	fe_funnel_t	*funnel;
	uint64_t	 quantum_ns;
} posting_run_t;

static const char	*differ(char *why, size_t size, const char *format,
			    ...) CM2_PRINTFLIKE(3, 4);
static cm2_machine_t	*create(const machine_pair_script_t *script,
			    cm2_fastpath_set_t fastpaths, bool begun,
			    fe_funnel_t **funnel);
static const char	*start_native_run(const machine_pair_script_t *script,
			    cm2_fastpath_set_t fastpaths, const char *name,
			    cm2_machine_t **m, char *why, size_t size);
static const char	*begin_posting_run(posting_run_t *run,
			    const char *name, const fe_stream_t *stream,
			    const machine_pair_script_t *script, char *why,
			    size_t size);
static cm2_status_t	bring_up(machine_drive_write_t *write, void *self,
			    const machine_pair_script_t *script,
			    cm2_error_t *error);
static void		tally_end(cm2_machine_t *m, machine_pair_tally_t *tally);
static uint32_t		sequencers_of(const machine_pair_script_t *script);
static const char	*compare_machines(cm2_machine_t *a, cm2_machine_t *b,
			    bool with_memory, size_t step, char *why,
			    size_t size);
static const char	*counted_statistics_differ(cm2_machine_t *a,
			    cm2_machine_t *b, size_t step, char *why,
			    size_t size);
static const char	*feeds_differ(const cm2_machine_t *a,
			    const cm2_machine_t *b, size_t step, char *why,
			    size_t size);
static bool		stops_equal(const cm2_machine_stop_t *a,
			    const cm2_machine_stop_t *b);
static void		native_step(cm2_machine_t *m,
			    const machine_pair_step_t *step,
			    native_result_t *result);
static bool		native_results_equal(const native_result_t *a,
			    const native_result_t *b);
static fe_access_t	access_at(const fe_funnel_t *funnel,
			    const machine_pair_step_t *step);
static const char	*post_against_stand_in(posting_run_t *a,
			    posting_run_t *b, const machine_pair_step_t *step,
			    size_t index, machine_pair_tally_t *tally,
			    char *why, size_t size);
static const char	*answer_both(posting_run_t *a, posting_run_t *b,
			    const machine_pair_step_t *step, size_t index,
			    machine_pair_tally_t *tally, char *why,
			    size_t size);
static const char	*same_end(const posting_run_t *a,
			    const posting_run_t *b, size_t index, char *why,
			    size_t size);
static bool		replies_equal(const fe_reply_t *a, const fe_reply_t *b);
static uint64_t		input_words(const cm2_machine_t *m);
static int		open_recording(posting_run_t *run, char *path,
			    size_t size);
static const char	*replay_recording(const machine_pair_script_t *script,
			    cm2_fastpath_set_t fastpaths, const char *path,
			    bool posting_stop, char *why, size_t size);
static const char	*replay_observed(const machine_pair_script_t *script,
			    cm2_fastpath_set_t fastpaths, const char *path,
			    cm2_status_t plain_status,
			    const fe_divergence_t *plain_divergence,
			    cm2_machine_t **observed, char *why, size_t size);
static const char	*replay_once(const machine_pair_script_t *script,
			    cm2_fastpath_set_t fastpaths, const char *path,
			    observer_rig_t *rig, cm2_machine_t **m,
			    cm2_status_t *status, fe_divergence_t *divergence,
			    char *why, size_t size);

/* The front end the posting pair's recording names. */
#define PAIR_FRONT_END	"cm2 machine pairs"

const char *
machine_pair_run(const machine_pair_script_t *script, cm2_fastpath_set_t a,
    cm2_fastpath_set_t b, machine_pair_tally_t *tally, char *why,
    size_t size)
{
	cm2_machine_t *ma = NULL, *mb = NULL;
	native_result_t ra, rb;
	const char *difference;

	bzero(tally, sizeof(*tally));
	difference = start_native_run(script, a, "A", &ma, why, size);
	if (difference != NULL)
		goto out;
	difference = start_native_run(script, b, "B", &mb, why, size);
	if (difference != NULL)
		goto out;
	difference = compare_machines(ma, mb, false, 0, why, size);
	for (size_t i = 0; i < script->count && difference == NULL; i++) {
		native_step(ma, &script->steps[i], &ra);
		native_step(mb, &script->steps[i], &rb);
		if (!native_results_equal(&ra, &rb)) {
			difference = differ(why, size, "step %zu: status %d "
			    "and %d, completion %llu and %llu, value 0x%08x "
			    "and 0x%08x, bus %u and %u, run %d and %d, ran "
			    "%llu and %llu", i, (int)ra.status, (int)rb.status,
			    (unsigned long long)ra.reply.completion_ns,
			    (unsigned long long)rb.reply.completion_ns,
			    ra.reply.value, rb.reply.value, ra.reply.bus,
			    rb.reply.bus, (int)ra.run, (int)rb.run,
			    (unsigned long long)ra.ran,
			    (unsigned long long)rb.ran);
			break;
		}
		/* Asked before the comparison's drain executes them. */
		if (cm2_array_has_queued(machine_array(ma)))
			tally->queued_compares_a++;
		if (cm2_array_has_queued(machine_array(mb)))
			tally->queued_compares_b++;
		difference = compare_machines(ma, mb, false, i + 1, why,
		    size);
	}
	if (difference == NULL && script->memory_at_end)
		difference = compare_machines(ma, mb, true, script->count,
		    why, size);
	tally->skipped = machine_periods_skipped(ma);
	tally->active_skipped = machine_active_periods_skipped(ma);
	tally_end(ma, tally);
out:
	cm2_machine_destroy(ma);
	cm2_machine_destroy(mb);
	return (difference);
}

const char *
machine_posting_pair_run(const machine_pair_script_t *script,
    cm2_fastpath_set_t fastpaths, machine_pair_tally_t *tally, char *why,
    size_t size)
{
	const fe_stream_t stream = { .start_ns = 0, .quantum_ns = 0,
	    .bus_timeout_ns = 0, .route = FE_ROUTE_NATIVE_API,
	    .posting = true };
	posting_run_t a = { 0 }, b = { 0 };
	const char *difference;
	char path[PATH_MAX] = "";

	bzero(tally, sizeof(*tally));
	a.m = create(script, fastpaths, false, &a.funnel);
	if (a.m == NULL) {
		difference = differ(why, size, "run A's machine was not "
		    "built");
		goto out;
	}
	b.m = create(script, fastpaths, false, &b.funnel);
	if (b.m == NULL) {
		difference = differ(why, size, "run B's machine was not "
		    "built");
		goto out;
	}
	if (open_recording(&a, path, sizeof(path)) != 0) {
		difference = differ(why, size, "run A's recording did not "
		    "start");
		goto out;
	}
	difference = begin_posting_run(&a, "A", &stream, script, why, size);
	if (difference != NULL)
		goto out;
	difference = begin_posting_run(&b, "B", &stream, script, why, size);
	if (difference != NULL)
		goto out;
	difference = compare_machines(a.m, b.m, false, 0, why, size);

	for (size_t i = 0; i < script->count && difference == NULL &&
	    !tally->posting_stop; i++) {
		const machine_pair_step_t *step = &script->steps[i];

		if (step->kind == MACHINE_PAIR_PUSH &&
		    fe_ended(a.funnel) == NULL && fe_credit(a.funnel) > 0)
			difference = post_against_stand_in(&a, &b, step, i,
			    tally, why, size);
		else
			difference = answer_both(&a, &b, step, i, tally, why,
			    size);
		if (difference == NULL && !tally->posting_stop)
			difference = compare_machines(a.m, b.m, false, i + 1,
			    why, size);
	}
	if (difference == NULL && !tally->posting_stop &&
	    script->memory_at_end)
		difference = compare_machines(a.m, b.m, true, script->count,
		    why, size);

	tally_end(a.m, tally);

	/* An unended run A ends at its last completion, writing END. */
	if (fe_ended(a.funnel) == NULL)
		fe_end(a.funnel, FE_END_EXIT, fe_last_completion(a.funnel));
	if (difference == NULL)
		difference = replay_recording(script, fastpaths, path,
		    tally->posting_stop, why, size);
out:
	cm2_machine_destroy(a.m);
	cm2_machine_destroy(b.m);
	if (path[0] != '\0')
		(void)unlink(path);
	return (difference);
}

static const char *
differ(char *why, size_t size, const char *format, ...)
{
	va_list arguments;

	va_start(arguments, format);
	(void)vsnprintf(why, size, format, arguments);
	va_end(arguments);
	return (why);
}

/* A machine for the script, begun on the native stream or unbegun. */
static cm2_machine_t *
create(const machine_pair_script_t *script, cm2_fastpath_set_t fastpaths,
    bool begun, fe_funnel_t **funnel)
{
	cm2_machine_params_t params;
	cm2_config_t config;
	cm2_machine_t *m;
	cm2_error_t error;

	if (script->partition != NULL)
		machine_drive_partition_config(&config, script->partition);
	else
		machine_drive_config(&config);
	machine_drive_params(&params, fastpaths, script->microcycles);
	if (script->trace_bytes != 0)
		params.limits.limit[CM2_RESOURCE_TRACE_BYTES] =
		    script->trace_bytes;
	if (begun)
		return (cm2_machine_create(&config, &params, &m, &error) ==
		    CM2_OK ? m : NULL);
	return (machine_create_unbegun(&config, &params, &m, funnel,
	    &error) == CM2_OK ? m : NULL);
}

/*
 * Run name's machine for the native pair: built on the native stream
 * under fastpaths and brought up. NULL, or why it failed.
 */
static const char *
start_native_run(const machine_pair_script_t *script,
    cm2_fastpath_set_t fastpaths, const char *name, cm2_machine_t **m,
    char *why, size_t size)
{
	cm2_error_t error;

	*m = create(script, fastpaths, true, NULL);
	if (*m == NULL)
		return (differ(why, size, "run %s's machine was not built",
		    name));
	if (bring_up(machine_drive_native_write, *m, script, &error) !=
	    CM2_OK)
		return (differ(why, size, "run %s's bring-up failed: %s",
		    name, error.message));
	return (NULL);
}

/*
 * Begin run name's stream on its funnel and bring its machine up through
 * the funnel. NULL, or why it failed.
 */
static const char *
begin_posting_run(posting_run_t *run, const char *name,
    const fe_stream_t *stream, const machine_pair_script_t *script,
    char *why, size_t size)
{
	fe_reply_t reply;
	cm2_error_t error;

	if (fe_begin(run->funnel, stream, &reply, &error) != CM2_OK)
		return (differ(why, size, "run %s's stream did not begin: %s",
		    name, error.message));
	if (bring_up(machine_drive_funnel_write, run->funnel, script,
	    &error) != CM2_OK)
		return (differ(why, size, "run %s's bring-up failed: %s",
		    name, error.message));
	return (NULL);
}

/* The machine's sequencers: the script's partition's, or one. */
static uint32_t
sequencers_of(const machine_pair_script_t *script)
{
	return (script->partition != NULL ? script->partition->sequencers :
	    1);
}

/*
 * The script's bring-up through write, which self takes; a boot takes
 * the machine itself, so it runs only where self is one.
 */
static cm2_status_t
bring_up(machine_drive_write_t *write, void *self,
    const machine_pair_script_t *script, cm2_error_t *error)
{
	cm2_boot_options_t boot = { .image_path = script->boot_image };
	cm2_seq_identity_t booted;

	switch (script->bring_up) {
	case MACHINE_PAIR_BOOT:
		if (write != machine_drive_native_write)
			cm2_fatal("a booted script runs through the native API "
			    "only");
		return (cm2_machine_boot(self, &boot, &booted, error));
	case MACHINE_PAIR_SHARED:
		return (machine_drive_bring_up(write, self, script->program,
		    error));
	case MACHINE_PAIR_EACH:
		return (machine_drive_bring_up_each(write, self,
		    sequencers_of(script), script->program, error));
	case MACHINE_PAIR_APART:
		return (machine_drive_bring_up_apart(write, self,
		    sequencers_of(script), script->program, error));
	}
	cm2_fatal("bring-up %d out of range", (int)script->bring_up);
}

/*
 * How run A, m, ended: in a stop or not, the stop's code, and the
 * macroinstructions its cores started.
 */
static void
tally_end(cm2_machine_t *m, machine_pair_tally_t *tally)
{
	uint16_t codes[CM2_SEQ_MACROS_RECENT];
	cm2_machine_stop_t stop;
	cm2_error_t error;
	uint64_t count;
	uint32_t kept;

	tally->stopped = cm2_machine_stop(m, &stop, &error) == CM2_OK;
	tally->stop_code = tally->stopped ? cm2_machine_stop_code(&stop) : 0;
	tally->macros = 0;
	for (uint32_t x = 0; x < machine_config(m)->sequencers; x++) {
		cm2_machine_seq_macros(m, x, &count, codes, &kept);
		tally->macros += count;
	}
}

/*
 * What every pair compares after a step, all of it saved state: the time,
 * the stop record, the inference record through a draining observer and
 * the microcycles drawn.
 */
const char *
machine_pair_compare_saved(cm2_machine_t *a, cm2_machine_t *b, size_t step,
    char *why, size_t size)
{
	cm2_inference_record_t record_a, record_b;
	cm2_machine_stop_t stop_a, stop_b;
	cm2_status_t status_a, status_b;
	cm2_error_t error;
	uint64_t cycle_a, cycle_b;
	bool has_a, has_b;

	if (cm2_machine_now_ns(a) != cm2_machine_now_ns(b))
		return (differ(why, size, "after step %zu: times %llu and %llu",
		    step, (unsigned long long)cm2_machine_now_ns(a),
		    (unsigned long long)cm2_machine_now_ns(b)));

	status_a = cm2_machine_stop(a, &stop_a, &error);
	status_b = cm2_machine_stop(b, &stop_b, &error);
	if (status_a != status_b ||
	    (status_a == CM2_OK && !stops_equal(&stop_a, &stop_b)))
		return (differ(why, size, "after step %zu: the stop records "
		    "differ: %s / %s", step,
		    status_a == CM2_OK ? stop_a.explanation.message : "none",
		    status_b == CM2_OK ? stop_b.explanation.message : "none"));

	if (machine_inferences(a, &record_a, &error) != CM2_OK ||
	    machine_inferences(b, &record_b, &error) != CM2_OK)
		return (differ(why, size, "after step %zu: a drain failed: %s",
		    step, error.message));
	for (int i = CM2_INFERENCE_NONE + 1; i < CM2_INFERENCE_COUNT; i++) {
		has_a = cm2_inference_exercised(&record_a, (cm2_inference_t)i,
		    &cycle_a);
		has_b = cm2_inference_exercised(&record_b, (cm2_inference_t)i,
		    &cycle_b);
		if (has_a != has_b || (has_a && cycle_a != cycle_b))
			return (differ(why, size, "after step %zu: the records "
			    "differ at %s", step,
			    cm2_inference_info((cm2_inference_t)i)->name));
	}

	if (machine_microcycles(a) != machine_microcycles(b))
		return (differ(why, size, "after step %zu: %llu and %llu "
		    "microcycles drawn", step,
		    (unsigned long long)machine_microcycles(a),
		    (unsigned long long)machine_microcycles(b)));
	return (NULL);
}

/*
 * Everything the fast-path and posting pairs compare after a step: the
 * saved state of machine_pair_compare_saved(), the warning log's count,
 * the compared set, saved and transient fields alike, of every root
 * the state digest covers (machine_compared_differs()), the statistics
 * counted by cm2 (counted_statistics_differ()) and each core's newest
 * macroinstructions (feeds_differ()).
 */
static const char *
compare_machines(cm2_machine_t *a, cm2_machine_t *b, bool with_memory,
    size_t step, char *why, size_t size)
{
	const char *difference, *root;
	cm2_error_t error;

	difference = machine_pair_compare_saved(a, b, step, why, size);
	if (difference != NULL)
		return (difference);
	if (cm2_machine_warning_count(a) != cm2_machine_warning_count(b))
		return (differ(why, size, "after step %zu: %llu and %llu "
		    "warnings", step,
		    (unsigned long long)cm2_machine_warning_count(a),
		    (unsigned long long)cm2_machine_warning_count(b)));
	if (machine_compared_differs(a, b, with_memory, &root, &error) !=
	    CM2_OK)
		return (differ(why, size, "after step %zu: a comparison "
		    "failed: %s", step, error.message));
	if (root != NULL)
		return (differ(why, size, "after step %zu: the machines' %s "
		    "roots differ, memory %s", step, root, with_memory ?
		    "compared" : "not compared"));
	difference = counted_statistics_differ(a, b, step, why, size);
	if (difference != NULL)
		return (difference);
	return (feeds_differ(a, b, step, why, size));
}

/*
 * The statistics counted by cm2, which no state comparison reaches: a
 * sample of each machine through the inspection handle, every value of
 * an entry of origin counted compared, each sequencer's of an entry
 * scoped per sequencer. A sample drains the machine first, which is a
 * no-op here: machine_pair_compare_saved() has drained both.
 */
static const char *
counted_statistics_differ(cm2_machine_t *a, cm2_machine_t *b, size_t step,
    char *why, size_t size)
{
	cm2_stat_info_t rows[CM2_STAT_ENTRIES_MAX];
	uint64_t values_a[CM2_STAT_VALUES_MAX], values_b[CM2_STAT_VALUES_MAX];
	cm2_inspection_t inspection_a, inspection_b;
	cm2_stats_at_t at;
	cm2_error_t error;
	uint32_t sequencers = machine_config(a)->sequencers;
	uint32_t entries, count = cm2_inspect_stat_values(sequencers);
	uint32_t next = 0;

	cm2_inspection_init(&inspection_a, a);
	cm2_inspection_init(&inspection_b, b);
	if (cm2_inspect_stats(&inspection_a, values_a, count, &at, &error) !=
	    CM2_OK || cm2_inspect_stats(&inspection_b, values_b, count, &at,
	    &error) != CM2_OK)
		return (differ(why, size, "after step %zu: a statistics "
		    "sample failed: %s", step, error.message));
	cm2_inspect_catalogue(rows, &entries);
	for (uint32_t i = 0; i < entries; i++) {
		/* The row's values start at first, one per reading. */
		uint32_t first = next;
		uint32_t readings = rows[i].per_sequencer ? sequencers : 1;

		next += readings;
		if (rows[i].origin != CM2_STAT_ORIGIN_COUNTED)
			continue;
		for (uint32_t x = 0; x < readings; x++) {
			if (values_a[first + x] == values_b[first + x])
				continue;
			return (differ(why, size, "after step %zu: %s of "
			    "sequencer %u counts %llu and %llu", step,
			    rows[i].name, x,
			    (unsigned long long)values_a[first + x],
			    (unsigned long long)values_b[first + x]));
		}
	}
	return (NULL);
}

/*
 * Each core's newest macroinstructions, which the catalogue's count does
 * not show: the codes the ring keeps, newest first, compared one by one.
 */
static const char *
feeds_differ(const cm2_machine_t *a, const cm2_machine_t *b, size_t step,
    char *why, size_t size)
{
	uint16_t codes_a[CM2_SEQ_MACROS_RECENT], codes_b[CM2_SEQ_MACROS_RECENT];
	uint64_t count_a, count_b;
	uint32_t kept_a, kept_b;

	for (uint32_t x = 0; x < machine_config(a)->sequencers; x++) {
		cm2_machine_seq_macros(a, x, &count_a, codes_a, &kept_a);
		cm2_machine_seq_macros(b, x, &count_b, codes_b, &kept_b);
		if (count_a != count_b || kept_a != kept_b ||
		    memcmp(codes_a, codes_b, kept_a * sizeof(codes_a[0])) != 0)
			return (differ(why, size, "after step %zu: sequencer "
			    "%u's feeds differ: %llu counted and %u kept, %llu "
			    "and %u", step, x, (unsigned long long)count_a,
			    kept_a, (unsigned long long)count_b, kept_b));
	}
	return (NULL);
}

/* Two stop records, field by field, the explanation's text included. */
static bool
stops_equal(const cm2_machine_stop_t *a, const cm2_machine_stop_t *b)
{
	return (cm2_machine_stop_code(a) == cm2_machine_stop_code(b) &&
	    a->cycle == b->cycle && a->time_ns == b->time_ns &&
	    a->explanation.status == b->explanation.status &&
	    strcmp(a->explanation.message, b->explanation.message) == 0);
}

static void
native_step(cm2_machine_t *m, const machine_pair_step_t *step,
    native_result_t *result)
{
	cm2_error_t error;

	bzero(result, sizeof(*result));
	switch (step->kind) {
	case MACHINE_PAIR_READ:
		result->status = cm2_machine_read(m, 0, step->offset,
		    &result->reply, &error);
		break;
	case MACHINE_PAIR_WRITE:
		result->status = cm2_machine_write(m, 0, step->offset,
		    step->value, &result->reply, &error);
		break;
	case MACHINE_PAIR_PUSH:
		result->status = cm2_machine_write(m, 0, MACHINE_DRIVE_FIFO,
		    step->value, &result->reply, &error);
		break;
	case MACHINE_PAIR_RUN:
		result->status = cm2_machine_run(m, step->amount, &result->run,
		    &error);
		break;
	case MACHINE_PAIR_STEP:
		result->status = cm2_machine_step(m, step->amount,
		    &result->ran, &result->run, &error);
		break;
	}
}

void
machine_pair_step(cm2_machine_t *m, const machine_pair_step_t *step)
{
	native_result_t result;

	native_step(m, step, &result);
}

static bool
native_results_equal(const native_result_t *a, const native_result_t *b)
{
	return (a->status == b->status &&
	    a->reply.completion_ns == b->reply.completion_ns &&
	    a->reply.value == b->reply.value && a->reply.bus == b->reply.bus &&
	    a->reply.run == b->reply.run && a->run == b->run &&
	    a->ran == b->ran);
}

/*
 * A push run A posts within its credit, and the stand-in for it in run
 * B, which must complete at the stamp with FE_OK and deliver its word
 * into the input chips, unless both runs stopped alike on the way to
 * the stamp. Both machines have run to the stamp, where run
 * A's input chips, summed over the cores, hold the words B's must: with
 * the posted word in each recipient when the post was accepted, and
 * without it after a posting stop, which
 * sets the tally's posting_stop and where the stand-in must have failed
 * one of the three.
 */
static const char *
post_against_stand_in(posting_run_t *a, posting_run_t *b,
    const machine_pair_step_t *step, size_t index,
    machine_pair_tally_t *tally, char *why, size_t size)
{
	fe_access_t access = access_at(a->funnel, step);
	const fe_end_info_t *end;
	fe_reply_t ra, rb;
	bool completed, stopped;
	uint64_t words_a, words_b;

	access.posted = true;
	tally->posts++;
	(void)fe_access(a->funnel, &access, &ra);
	(void)fe_access_standing_in(b->funnel, &access, &rb);
	completed = rb.status == FE_OK && rb.completion_ns == access.stamp_ns;
	words_a = input_words(a->m);
	words_b = input_words(b->m);

	end = fe_ended(a->funnel);
	stopped = end != NULL && end->why == FE_END_STOP &&
	    end->stop_code == FE_STOP_POSTING;
	if (stopped) {
		tally->posting_stop = true;
		if (completed && words_b > words_a)
			return (differ(why, size, "step %zu: run A's posting "
			    "stop where the stand-in delivered", index));
		return (NULL);
	}
	if (end != NULL)
		return (same_end(a, b, index, why, size));
	if (ra.status != FE_OK || ra.completion_ns != access.stamp_ns ||
	    !completed || words_b != words_a)
		return (differ(why, size, "step %zu: the post %s, the "
		    "stand-in has status %d at %llu for a stamp of %llu; "
		    "%llu and %llu input words", index, ra.status == FE_OK ?
		    "completed" : "failed", (int)rb.status,
		    (unsigned long long)rb.completion_ns,
		    (unsigned long long)access.stamp_ns,
		    (unsigned long long)words_a,
		    (unsigned long long)words_b));
	return (NULL);
}

/* Two runs that ended at one request must have ended alike. */
static const char *
same_end(const posting_run_t *a, const posting_run_t *b, size_t index,
    char *why, size_t size)
{
	const fe_end_info_t *end_a = fe_ended(a->funnel);
	const fe_end_info_t *end_b = fe_ended(b->funnel);

	if (end_b == NULL || end_a->why != end_b->why ||
	    end_a->stop_code != end_b->stop_code)
		return (differ(why, size, "step %zu: run A ended (%d, "
		    "0x%08x) where run B %s", index, (int)end_a->why,
		    end_a->stop_code, end_b == NULL ? "went on" :
		    "ended otherwise"));
	return (NULL);
}

/*
 * Any other step, the same in both runs: a run or a slot step as a
 * yield, and a read, write or push beyond the credit as a synchronous
 * access. The replies must be equal.
 */
static const char *
answer_both(posting_run_t *a, posting_run_t *b,
    const machine_pair_step_t *step, size_t index,
    machine_pair_tally_t *tally, char *why, size_t size)
{
	fe_access_t access;
	fe_reply_t ra, rb;
	uint64_t until;

	if (step->kind == MACHINE_PAIR_RUN || step->kind == MACHINE_PAIR_STEP) {
		until = fe_last_completion(a->funnel) +
		    (step->kind == MACHINE_PAIR_RUN ? step->amount :
		    step->amount * MACHINE_PAIR_STEP_NS);
		(void)fe_yield(a->funnel, until, false, false, &ra);
		(void)fe_yield(b->funnel, until, false, false, &rb);
	} else {
		if (step->kind == MACHINE_PAIR_PUSH &&
		    fe_ended(a->funnel) == NULL)
			tally->unposted++;
		access = access_at(a->funnel, step);
		(void)fe_access(a->funnel, &access, &ra);
		(void)fe_access(b->funnel, &access, &rb);
	}
	if (!replies_equal(&ra, &rb))
		return (differ(why, size, "step %zu: replies status %d and "
		    "%d, completion %llu and %llu, data 0x%08x and 0x%08x, "
		    "credit %u and %u, levels 0x%02x and 0x%02x", index,
		    (int)ra.status, (int)rb.status,
		    (unsigned long long)ra.completion_ns,
		    (unsigned long long)rb.completion_ns, ra.data, rb.data,
		    ra.credit, rb.credit, ra.irq_levels, rb.irq_levels));
	return (NULL);
}

/*
 * The access a read, write or push step makes, amount ns after the
 * stream's last completion.
 */
static fe_access_t
access_at(const fe_funnel_t *funnel, const machine_pair_step_t *step)
{
	fe_access_t access;

	bzero(&access, sizeof(access));
	access.stamp_ns = fe_last_completion(funnel) + step->amount;
	access.kind = step->kind == MACHINE_PAIR_READ ? FE_READ : FE_WRITE;
	access.offset = step->kind == MACHINE_PAIR_PUSH ? MACHINE_DRIVE_FIFO :
	    step->offset;
	access.data = step->kind == MACHINE_PAIR_READ ? 0 : step->value;
	access.width = 4;
	return (access);
}

static bool
replies_equal(const fe_reply_t *a, const fe_reply_t *b)
{
	return (a->completion_ns == b->completion_ns &&
	    a->status == b->status && a->data == b->data &&
	    a->credit == b->credit && a->irq_levels == b->irq_levels &&
	    a->pause == b->pause);
}

/*
 * The words in every core's input chips, so that a push counts once in
 * each member of the write group it reached, whichever cores those are.
 */
static uint64_t
input_words(const cm2_machine_t *m)
{
	uint64_t words = 0;

	for (uint32_t core = 0; core < CM2_MACHINE_SEQUENCERS_MAX; core++) {
		cm2_error_t error;
		uint64_t count;

		/* The first core the machine lacks ends the cores. */
		if (cm2_machine_seq_read(m, core, "ififo-count", 0, &count,
		    &error) != CM2_OK)
			break;
		words += count;
	}
	return (words);
}

/* Record run's stream into a new temporary file named in path. */
static int
open_recording(posting_run_t *run, char *path, size_t size)
{
	const char *dir = getenv("TMPDIR");
	cm2_error_t error;
	int fd;

	if (dir == NULL || dir[0] == '\0')
		dir = "/tmp";
	if ((size_t)snprintf(path, size, "%s/cm2-pair-XXXXXX", dir) >= size) {
		path[0] = '\0';
		return (-1);
	}
	fd = mkstemp(path);
	if (fd < 0) {
		path[0] = '\0';
		return (-1);
	}
	return (machine_drive_record(run->m, run->funnel, fd, PAIR_FRONT_END,
	    &error) == CM2_OK ? 0 : -1);
}

/*
 * Replay run A's recording synchronously on a fresh machine: it must agree
 * throughout, unless run A ended in its posting stop, whose END a
 * synchronous replay cannot reproduce. Then the observer pair: the same
 * replay on another machine with the panel's observer
 * (support/observer_pair.h) must end alike and leave the same machine,
 * its memory compared where the script compares memory at the end.
 */
static const char *
replay_recording(const machine_pair_script_t *script,
    cm2_fastpath_set_t fastpaths, const char *path, bool posting_stop,
    char *why, size_t size)
{
	cm2_machine_t *plain = NULL, *observed = NULL;
	fe_divergence_t divergence;
	const char *difference;
	cm2_status_t status;

	difference = replay_once(script, fastpaths, path, NULL, &plain,
	    &status, &divergence, why, size);
	if (difference == NULL && posting_stop && status == CM2_OK)
		difference = differ(why, size, "a synchronous replay "
		    "reproduced the posting stop");
	if (difference == NULL && !posting_stop && status != CM2_OK)
		difference = differ(why, size, "the synchronous replay "
		    "diverged: %s", divergence.error.message);
	if (difference == NULL)
		difference = replay_observed(script, fastpaths, path, status,
		    &divergence, &observed, why, size);
	if (difference == NULL)
		difference = compare_machines(plain, observed,
		    script->memory_at_end, script->count, why, size);
	cm2_machine_destroy(plain);
	cm2_machine_destroy(observed);
	return (difference);
}

/*
 * The replay under the observer pair's observer, which must end with the
 * plain replay's status and, when that is a failure, the same kind of
 * failure at the same record.
 */
static const char *
replay_observed(const machine_pair_script_t *script,
    cm2_fastpath_set_t fastpaths, const char *path,
    cm2_status_t plain_status, const fe_divergence_t *plain_divergence,
    cm2_machine_t **observed, char *why, size_t size)
{
	observer_rig_t rig = { .viewer = -1 };
	fe_divergence_t divergence;
	const char *difference;
	cm2_status_t status;

	difference = replay_once(script, fastpaths, path, &rig, observed,
	    &status, &divergence, why, size);
	observer_rig_close(&rig);
	if (difference == NULL && status != plain_status)
		difference = differ(why, size, "the replay with an observer "
		    "returned %d, without one %d: %s", (int)status,
		    (int)plain_status, divergence.error.message);
	if (difference == NULL && status != CM2_OK &&
	    (divergence.failure != plain_divergence->failure ||
	    divergence.record != plain_divergence->record))
		difference = differ(why, size, "the replay with an observer "
		    "failed with kind %d at record %llu, without one kind %d "
		    "at record %llu", (int)divergence.failure,
		    (unsigned long long)divergence.record,
		    (int)plain_divergence->failure,
		    (unsigned long long)plain_divergence->record);
	if (difference == NULL && (rig.replies == 0 || rig.ends != 1))
		difference = differ(why, size, "the replay called the "
		    "observer after %llu replies and ended it %llu times",
		    (unsigned long long)rig.replies,
		    (unsigned long long)rig.ends);
	return (difference);
}

/*
 * One synchronous replay of path on a machine it builds, which *m keeps
 * for the caller, with rig's observer when rig is not NULL; *status and
 * *divergence are fe_replay()'s.
 */
static const char *
replay_once(const machine_pair_script_t *script,
    cm2_fastpath_set_t fastpaths, const char *path, observer_rig_t *rig,
    cm2_machine_t **m, cm2_status_t *status, fe_divergence_t *divergence,
    char *why, size_t size)
{
	fe_funnel_t *funnel;
	cm2_error_t error;

	*m = create(script, fastpaths, false, &funnel);
	if (*m == NULL)
		return (differ(why, size, "the replay's machine was not "
		    "built"));
	if (rig != NULL && observer_rig_open(rig, *m, UINT64_C(0x0b5e7e7),
	    &error) != CM2_OK)
		return (differ(why, size, "the observer did not open: %s",
		    error.message));
	*status = machine_drive_replay_into(*m, funnel, path,
	    rig != NULL ? &rig->observer : NULL, divergence);
	return (NULL);
}

/* The snapshot-continue pairs. */

/* The restore parameters every machine of the script is built with. */
static void
restore_params(const machine_pair_script_t *script,
    cm2_fastpath_set_t fastpaths, cm2_machine_restore_params_t *params)
{
	cm2_machine_params_t built;

	machine_drive_params(&built, fastpaths, script->microcycles);
	if (script->trace_bytes != 0)
		built.limits.limit[CM2_RESOURCE_TRACE_BYTES] =
		    script->trace_bytes;
	bzero(params, sizeof(*params));
	params->limits = built.limits;
	params->fastpaths = fastpaths;
	params->febi_eeprom = built.febi_eeprom;
}

/*
 * A new temporary file, its name in path, open for reading and writing;
 * -1, with path empty, on failure.
 */
static int
temp_file(char *path, size_t size, const char *prefix)
{
	const char *dir = getenv("TMPDIR");
	int fd;

	if (dir == NULL || dir[0] == '\0')
		dir = "/tmp";
	if ((size_t)snprintf(path, size, "%s/%s-XXXXXX", dir, prefix) >=
	    size) {
		path[0] = '\0';
		return (-1);
	}
	fd = mkstemp(path);
	if (fd < 0)
		path[0] = '\0';
	return (fd);
}

/* Save m on route to a temporary file and remove it, keeping the digest. */
static cm2_status_t
snapshot_digest(cm2_machine_t *m, fe_route_t route,
    cm2_sha256_digest_t *digest, cm2_error_t *error)
{
	char path[PATH_MAX];
	cm2_status_t status;
	int fd;

	fd = temp_file(path, sizeof(path), "cm2-snap");
	if (fd < 0)
		return (cm2_error_set(error, CM2_ERR_IO, "no temporary file"));
	(void)unlink(path);
	status = machine_snapshot_write(m, route, fd, digest, error);
	(void)close(fd);
	return (status);
}

/*
 * The end of a snapshot pair: two machines that have not stopped save to
 * equal snapshots; two that have, which no snapshot holds, agree in what
 * a snapshot saves.
 */
const char *
machine_pair_same_snapshot(cm2_machine_t *a, cm2_machine_t *r,
    fe_route_t route, char *why, size_t size)
{
	cm2_sha256_digest_t digest_a, digest_r;
	cm2_machine_stop_t stop;
	cm2_status_t status_a, status_r;
	cm2_error_t error;
	const char *root;

	if (cm2_machine_stop(a, &stop, &error) == CM2_OK) {
		if (machine_saved_differs(a, r, &root, &error) != CM2_OK)
			return (differ(why, size, "at the end: a drain "
			    "failed: %s", error.message));
		if (root != NULL)
			return (differ(why, size, "at the end: the stopped "
			    "runs differ in the %s root", root));
		return (NULL);
	}
	status_a = snapshot_digest(a, route, &digest_a, &error);
	status_r = status_a == CM2_OK ? snapshot_digest(r, route, &digest_r,
	    &error) : status_a;
	if (status_a != CM2_OK || status_r != CM2_OK)
		return (differ(why, size, "at the end: a save failed: %s",
		    error.message));
	if (bcmp(&digest_a, &digest_r, sizeof(digest_a)) != 0)
		return (differ(why, size, "at the end: the snapshots differ"));
	return (NULL);
}

/*
 * Restore the snapshot at fd's offset 0 into *machinep, checking that the
 * restore reports the save's digest: through cm2_machine_restore(), whose
 * native stream has begun, when native, and otherwise through
 * machine_snapshot_read() on route, whose stream the caller begins.
 */
static const char *
restore_checked(int fd, bool native, fe_route_t route,
    const machine_pair_script_t *script, cm2_fastpath_set_t fastpaths,
    const cm2_sha256_digest_t *saved, cm2_machine_t **machinep, char *why,
    size_t size)
{
	cm2_machine_restore_params_t params;
	cm2_sha256_digest_t read;
	cm2_status_t status;
	cm2_error_t error;

	*machinep = NULL;
	if (lseek(fd, 0, SEEK_SET) != 0)
		return (differ(why, size, "the snapshot does not seek"));
	restore_params(script, fastpaths, &params);
	if (native)
		status = cm2_machine_restore(fd, NULL, &params, machinep,
		    &read, &error);
	else
		status = machine_snapshot_read(fd, route, NULL, &params,
		    machinep, &read, &error);
	if (status != CM2_OK)
		return (differ(why, size, "the restore failed: %s",
		    error.message));
	if (bcmp(&read, saved, sizeof(read)) != 0)
		return (differ(why, size, "the restore read other bytes than "
		    "the save wrote"));
	return (NULL);
}

/*
 * A restored machine whose stream has begun saves to the same bytes on
 * route: what shows that the restore set every saved field as the save
 * found it.
 */
const char *
machine_pair_saves_alike(cm2_machine_t *m, fe_route_t route,
    const cm2_sha256_digest_t *saved, char *why, size_t size)
{
	cm2_sha256_digest_t again;
	cm2_error_t error;

	if (snapshot_digest(m, route, &again, &error) != CM2_OK)
		return (differ(why, size, "the restored machine does not save: "
		    "%s", error.message));
	if (bcmp(&again, saved, sizeof(again)) != 0)
		return (differ(why, size, "the restored machine saves to other "
		    "bytes"));
	return (NULL);
}

const char *
machine_snapshot_pair_run(const machine_pair_script_t *script,
    cm2_fastpath_set_t fastpaths, size_t save_at, machine_pair_tally_t *tally,
    char *why, size_t size)
{
	cm2_machine_t *ma, *mc, *mr = NULL;
	native_result_t ra, rc, rr;
	const char *difference = NULL;
	cm2_sha256_digest_t saved;
	char path[PATH_MAX];
	cm2_error_t error;
	size_t i;
	int fd = -1;

	bzero(tally, sizeof(*tally));
	ma = create(script, fastpaths, true, NULL);
	mc = create(script, fastpaths, true, NULL);
	if (ma == NULL || mc == NULL) {
		difference = differ(why, size, "a machine was not built");
		goto out;
	}
	if (bring_up(machine_drive_native_write, ma, script, &error) !=
	    CM2_OK ||
	    bring_up(machine_drive_native_write, mc, script, &error) !=
	    CM2_OK) {
		difference = differ(why, size, "the bring-up failed: %s",
		    error.message);
		goto out;
	}
	for (i = 0; i < script->count && difference == NULL; i++) {
		if (i == save_at && fe_ended(machine_funnel(ma)) == NULL) {
			fd = temp_file(path, sizeof(path), "cm2-snap");
			if (fd < 0) {
				difference = differ(why, size, "no temporary "
				    "file");
				break;
			}
			(void)unlink(path);
			if (cm2_machine_save(ma, fd, &saved, &error) != CM2_OK) {
				difference = differ(why, size, "the save after "
				    "step %zu failed: %s", i, error.message);
				break;
			}
			difference = restore_checked(fd, true,
			    FE_ROUTE_NATIVE_API, script, fastpaths, &saved,
			    &mr, why, size);
			if (difference == NULL)
				difference = machine_pair_saves_alike(mr,
				    FE_ROUTE_NATIVE_API, &saved, why, size);
			if (difference != NULL)
				break;
			tally->saved = true;
			tally->saved_after = i;
		}
		native_step(ma, &script->steps[i], &ra);
		native_step(mc, &script->steps[i], &rc);
		if (mr != NULL)
			native_step(mr, &script->steps[i], &rr);
		if (!native_results_equal(&ra, &rc))
			difference = differ(why, size, "step %zu: the unsaved "
			    "run's result differs", i);
		else if (mr != NULL && !native_results_equal(&ra, &rr))
			difference = differ(why, size, "step %zu: the restored "
			    "run's result differs: status %d and %d, "
			    "completion %llu and %llu, value 0x%08x and "
			    "0x%08x, run %d and %d, ran %llu and %llu", i,
			    (int)ra.status, (int)rr.status,
			    (unsigned long long)ra.reply.completion_ns,
			    (unsigned long long)rr.reply.completion_ns,
			    ra.reply.value, rr.reply.value, (int)ra.run,
			    (int)rr.run, (unsigned long long)ra.ran,
			    (unsigned long long)rr.ran);
		if (difference == NULL)
			difference = compare_machines(ma, mc, false, i + 1, why,
			    size);
		if (difference == NULL && mr != NULL)
			difference = machine_pair_compare_saved(ma, mr, i + 1,
			    why, size);
	}
	if (difference == NULL && mr != NULL)
		difference = machine_pair_same_snapshot(ma, mr,
		    FE_ROUTE_NATIVE_API, why, size);
	tally_end(ma, tally);
out:
	if (fd >= 0)
		(void)close(fd);
	cm2_machine_destroy(ma);
	cm2_machine_destroy(mc);
	cm2_machine_destroy(mr);
	return (difference);
}

/*
 * One step of a funnel-driven run: a push the credit allows is posted,
 * any other access is synchronous, and a run or a step is a yield, as in
 * the posting pair's run A. On a stream with a quantum rule, as a
 * full-system front end's, every yield is one quantum after the last
 * reply, so a run or a step is as many yields as cover its time, at
 * least one; and an access is stamped no later than one quantum after
 * the last reply.
 */
static void
funnel_step(posting_run_t *run, const machine_pair_step_t *step,
    machine_pair_tally_t *tally, fe_reply_t *reply)
{
	uint64_t run_ns, yields, latest_ns;
	fe_access_t access;

	if (step->kind == MACHINE_PAIR_RUN || step->kind == MACHINE_PAIR_STEP) {
		run_ns = step->kind == MACHINE_PAIR_RUN ? step->amount :
		    step->amount * MACHINE_PAIR_STEP_NS;
		if (run->quantum_ns == 0) {
			(void)fe_yield(run->funnel,
			    fe_last_completion(run->funnel) + run_ns, false,
			    false, reply);
			return;
		}
		/* The quanta that cover run_ns, rounded up, and at least one. */
		yields = run_ns == 0 ? 1 : (run_ns - 1) / run->quantum_ns + 1;
		for (uint64_t k = 0; k < yields; k++) {
			(void)fe_yield(run->funnel, fe_last_reply(run->funnel) +
			    run->quantum_ns, false, false, reply);
			if (fe_ended(run->funnel) != NULL)
				break;
		}
		return;
	}
	access = access_at(run->funnel, step);
	if (run->quantum_ns != 0) {
		latest_ns = fe_last_reply(run->funnel) + run->quantum_ns;
		if (access.stamp_ns > latest_ns)
			access.stamp_ns = latest_ns;
	}
	access.posted = step->kind == MACHINE_PAIR_PUSH &&
	    fe_ended(run->funnel) == NULL && fe_credit(run->funnel) > 0;
	if (access.posted && tally != NULL)
		tally->posts++;
	(void)fe_access(run->funnel, &access, reply);
	if (reply->status == FE_TIMEOUT && tally != NULL)
		tally->timeouts++;
}

/*
 * Replay the recording at recording_path, which starts from the snapshot
 * of route at snapshot_path, synchronously on a machine restored from
 * that snapshot.
 */
static const char *
replay_from_snapshot(const machine_pair_script_t *script,
    cm2_fastpath_set_t fastpaths, fe_route_t route,
    const char *snapshot_path, const char *recording_path, char *why,
    size_t size)
{
	cm2_machine_restore_params_t params;
	fe_divergence_t divergence;
	cm2_machine_t *m;
	cm2_status_t status;
	cm2_error_t error;
	int fd;

	fd = open(snapshot_path, O_RDONLY);
	if (fd < 0)
		return (differ(why, size, "the snapshot does not open"));
	restore_params(script, fastpaths, &params);
	status = machine_snapshot_read(fd, route, NULL, &params, &m, NULL,
	    &error);
	(void)close(fd);
	if (status != CM2_OK)
		return (differ(why, size, "the replay's restore failed: %s",
		    error.message));
	status = machine_drive_replay_into(m, machine_funnel(m),
	    recording_path, NULL, &divergence);
	cm2_machine_destroy(m);
	if (status != CM2_OK)
		return (differ(why, size, "the replay from the snapshot "
		    "diverged: %s", divergence.error.message));
	return (NULL);
}

const char *
machine_snapshot_posting_run(const machine_pair_script_t *script,
    cm2_fastpath_set_t fastpaths, bool full_system, size_t save_at,
    machine_pair_tally_t *tally, char (*keep_paths)[PATH_MAX], char *why,
    size_t size)
{
	const fe_stream_t stream = { .start_ns = 0,
	    .quantum_ns = full_system ? MACHINE_PAIR_QUANTUM_NS : 0,
	    .bus_timeout_ns = full_system ? MACHINE_PAIR_BUS_TIMEOUT_NS : 0,
	    .route = full_system ? FE_ROUTE_FULL_SYSTEM : FE_ROUTE_NATIVE_API,
	    .posting = true };
	cm2_fastpath_set_t restored_fastpaths = cm2_fastpath_set_without(
	    fastpaths, CM2_FASTPATH_FE_POSTING);
	posting_run_t a = { 0 }, r = { 0 };
	char snapshot_path[PATH_MAX] = "", recording_path[PATH_MAX] = "";
	const char *difference = NULL;
	cm2_sha256_digest_t saved;
	cm2_status_t status;
	fe_reply_t ra, rr;
	cm2_error_t error;
	size_t i;
	int fd = -1;

	bzero(tally, sizeof(*tally));
	a.quantum_ns = stream.quantum_ns;
	r.quantum_ns = stream.quantum_ns;
	a.m = create(script, fastpaths, false, &a.funnel);
	if (a.m == NULL) {
		difference = differ(why, size, "a machine was not built");
		goto out;
	}
	if (fe_begin(a.funnel, &stream, &ra, &error) != CM2_OK ||
	    bring_up(machine_drive_funnel_write, a.funnel, script,
	    &error) != CM2_OK) {
		difference = differ(why, size, "the bring-up failed: %s",
		    error.message);
		goto out;
	}

	/* Run A alone up to the first rest point at or after save_at. */
	for (i = 0; i < script->count; i++) {
		if (i >= save_at && fe_ended(a.funnel) == NULL &&
		    fe_check_rest(a.funnel, stream.route, NULL) == CM2_OK)
			break;
		funnel_step(&a, &script->steps[i], tally, &ra);
	}
	if (i == script->count || fe_ended(a.funnel) != NULL)
		goto out;
	fd = temp_file(snapshot_path, sizeof(snapshot_path), "cm2-snap");
	if (fd < 0) {
		difference = differ(why, size, "no temporary file");
		goto out;
	}
	status = machine_snapshot_write(a.m, stream.route, fd, &saved, &error);
	if (status != CM2_OK) {
		difference = differ(why, size, "the save after step %zu "
		    "failed: %s", i, error.message);
		goto out;
	}
	difference = restore_checked(fd, false, stream.route, script,
	    restored_fastpaths, &saved, &r.m, why, size);
	if (difference != NULL)
		goto out;
	r.funnel = machine_funnel(r.m);
	if (open_recording(&r, recording_path, sizeof(recording_path)) != 0 ||
	    fe_begin_restored(r.funnel, &error) != CM2_OK) {
		difference = differ(why, size, "the restored run's recording "
		    "did not begin");
		goto out;
	}
	difference = machine_pair_saves_alike(r.m, stream.route, &saved, why,
	    size);
	if (difference != NULL)
		goto out;
	tally->saved = true;
	tally->saved_after = i;

	for (; i < script->count && difference == NULL; i++) {
		funnel_step(&a, &script->steps[i], tally, &ra);
		funnel_step(&r, &script->steps[i], NULL, &rr);
		if (!replies_equal(&ra, &rr))
			difference = differ(why, size, "step %zu: replies "
			    "status %d and %d, completion %llu and %llu, data "
			    "0x%08x and 0x%08x, credit %u and %u", i,
			    (int)ra.status, (int)rr.status,
			    (unsigned long long)ra.completion_ns,
			    (unsigned long long)rr.completion_ns, ra.data,
			    rr.data, ra.credit, rr.credit);
		else
			difference = machine_pair_compare_saved(a.m, r.m,
			    i + 1, why, size);
	}
	if (difference == NULL && fe_ended(a.funnel) == NULL &&
	    fe_check_rest(a.funnel, stream.route, NULL) == CM2_OK)
		difference = machine_pair_same_snapshot(a.m, r.m,
		    stream.route, why, size);

	/* An unended run R ends at its last completion, writing END. */
	if (fe_ended(r.funnel) == NULL)
		fe_end(r.funnel, FE_END_EXIT, fe_last_completion(r.funnel));
	if (difference == NULL)
		difference = replay_from_snapshot(script, restored_fastpaths,
		    stream.route, snapshot_path, recording_path, why, size);
out:
	if (fd >= 0)
		(void)close(fd);
	cm2_machine_destroy(a.m);
	cm2_machine_destroy(r.m);
	if (keep_paths != NULL && difference == NULL) {
		(void)strlcpy(keep_paths[0], snapshot_path, PATH_MAX);
		(void)strlcpy(keep_paths[1], recording_path, PATH_MAX);
	} else {
		if (snapshot_path[0] != '\0')
			(void)unlink(snapshot_path);
		if (recording_path[0] != '\0')
			(void)unlink(recording_path);
	}
	return (difference);
}

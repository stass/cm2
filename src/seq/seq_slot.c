/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The slot around the computation: seq_slot(), which runs one slot of
 * every running core, and seq_own_idle(), the diagnostic-mode question
 * its first phase asks of the array.
 *
 * A slot has four phases, and none starts before the previous one has
 * finished for every core, so the order in which the cores are visited
 * cannot change what any of them computes:
 *
 * 1. Inputs. A running core whose store was written since it was last
 *    identified is identified first, so a warning, or under the strict
 *    switch the stop unknown-control-store, does not depend on the
 *    budget. The budget must then have a microcycle left for the slot,
 *    or the slot stops with budget. Each core's word is fetched, the
 *    samples it needs found, and, in diagnostic mode, whether the word
 *    sends the array anything by itself.
 * 2. Compute. The decision pass computes every running core with its
 *    samples absent. A stop in any record, or a group whose members' FIFO
 *    lines would differ after the slot (gang-skew), ends the slot at its
 *    start. Otherwise the sampling pass observes the array once, makes
 *    the error inspections, takes the samples, and computes each core
 *    that sampled again. No stop and no FIFO line depends on a sample, so
 *    the samples, which the array records, are taken only once the slot
 *    is sure to commit; the second computation checks that.
 * 3. Effects. The bundle of every executing core's record goes to the
 *    array, its may_raise_error mark into each executing core's error
 *    marks, the slot to the cost model, the slot's events into each
 *    executing core's performance monitor, and its microcycle to the
 *    budget, which phase 1 found available. The memories change only in
 *    phase 4, inside the slot's batch.
 * 4. Commit. seq_slot_batch() runs the slot's batch: every executing
 *    core commits, then the stop transition, the drain the may_stop
 *    bound or lockstep asks for, and the halt samples.
 *
 * A slot that stops at its start (phases 1 and 2) has taken no sample,
 * issued no bundle, taken no time and committed nothing; the array is
 * drained through the bundles issued before it, so a trace shows the
 * stop after all of them.
 *
 * The error latch. Every slot a core executes latches its section's
 * error lines: those of the section's third-last bundle. Whether any of
 * the section's last three bundles asserted a line is a fact of the
 * issued bundles, and the array marks each bundle that can assert one
 * may_raise_error. The scheduler keeps each section's last three marks
 * (seq_error_marks()) and takes one of three courses: with no mark set
 * the slot latches zero and makes no array call; with a mark set it
 * inspects the three bundles through cm2_array_read(), which records
 * nothing, and finding no line pending latches zero and clears the
 * marks; with a line pending it takes the error sample, which records
 * error-sense-path, and latches the sampled lines. The array computes
 * its marks against what is queued, so they can differ between run-ahead
 * and lockstep; they decide only whether to inspect, while a sample is
 * taken exactly when a line is pending, so both paths take the same
 * samples.
 *
 * Run-ahead. With seq-run-ahead on, the array executes queued bundles
 * only when something observes it: a sample, an inspection, the drain of
 * a bundle marked may_stop at the end of its own slot, a halt sample.
 * With it off, the reference, every slot drains its bundle at that same
 * point, after its commit, so a stop the array raises leaves every core
 * where lockstep leaves it either way. A slot the skipper logs under the
 * array's audit drains its bundle there too, so that the audit has seen
 * it when the skipper watches the slot.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/sha256.h>

#include "core/internal.h"
#include "core/timing_impl.h"
#include "core/warning.h"
#include "seq/microword.h"
#include "seq/microword_form_gen.h"
#include "seq/seq.h"
#include "seq/seq_known.h"
#include "seq/seq_skip.h"
#include "seq/seq_units.h"

/* One running core's part of a slot. */
typedef struct slot_core {
	/* What it executes, taken before the commit replaces its registers. */
	uint32_t		 address;	/* 18-bit; 0: the reset word */
	bool			 reset_word;
	seq_memories_view_t	 mem;
	microword_t		 decoded;	/* a fetch's decode, if needed */
	const microword_t	*word;		/* the word at next_address */
	bool			 own_idle;	/* seq_own_idle() of it */
	uint32_t		 needed;	/* SEQ_SAMPLE_ bits it needs */
	seq_samples_t		 samples;	/* what the sampling pass took */
	seq_delta_t		 delta;
	seq_effects_t		 fx;
} slot_core_t;

/*
 * One slot's working state, from its inputs to its commit. Every pass
 * over the cores stops at cores, the machine's sequencers, so core[]
 * entries from cores on are never read or written; core is last, and
 * begin_slot() clears the members before it and the machine's entries.
 */
typedef struct slot {
	seq_t			*seq;
	const seq_env_t		*env;
	seq_environment_view_t	 view;		/* the slot environment */
	uint64_t		 cycle;		/* the bundle's issue cycle */
	uint64_t		 start_tick;
	uint64_t		 end_tick;	/* once timed */
	uint32_t		 cores;		/* seq_core_count() */
	uint8_t			 running;	/* the cores that execute */
	cm2_bundle_t		 bundle;	/* once issued */
	bool			 idle;		/* the array found it idle */
	bool			 may_raise_error; /* the array's mark of it */
	slot_core_t		 core[CM2_ARRAY_MAX_SECTIONS];
} slot_t;

_Static_assert(offsetof(slot_t, core) + sizeof(((slot_t *)0)->core) ==
    sizeof(slot_t), "begin_slot() clears every member but core[] whole");

static cm2_status_t run_slot(seq_t *seq, const seq_env_t *env,
		    seq_slot_result_t *result, cm2_error_t *error);
static cm2_status_t check_slot_allowed(const seq_t *seq, const seq_env_t *env,
		    cm2_error_t *error);
static void	begin_slot(slot_t *slot, seq_t *seq, const seq_env_t *env);
static bool	is_running(const slot_t *slot, uint32_t core);
static uint8_t	lowest_section(uint8_t mask);
static uint32_t	executing_address(const seq_core_t *core);
static bool	stop_raised(const slot_t *slot);
static void	raise_scheduler_stop(slot_t *slot,
		    cm2_seq_stop_reason_t reason, uint32_t core,
		    const cm2_seq_skew_t *skew, const char *format, ...)
		    CM2_PRINTFLIKE(5, 6);
static void	raise_computed_stop(slot_t *slot, uint32_t core);
static cm2_status_t identify_stores(slot_t *slot, cm2_error_t *error);
static void	describe_store(char *text, size_t size, uint32_t core,
		    const cm2_sha256_digest_t *digest,
		    seq_known_verdict_t verdict,
		    const seq_known_identity_t *identity, cm2_layout_t layout);
static void	check_microcycle_left(slot_t *slot);
static void	fetch_words(slot_t *slot);
static void	decide(slot_t *slot);
static void	check_groups_in_step(slot_t *slot);
static void	state_after(const slot_t *slot, uint32_t core,
		    seq_group_state_t *state);
static cm2_status_t take_samples(slot_t *slot, cm2_error_t *error);
static cm2_status_t take_core_samples(slot_t *slot,
		    const cm2_array_view_t *view, uint32_t x,
		    cm2_error_t *error);
static cm2_status_t error_line_pending(const cm2_array_view_t *view,
		    uint32_t section, bool *pending, cm2_error_t *error);
static bool	array_runs(const slot_t *slot);
static cm2_status_t compute_with_samples(slot_t *slot, cm2_error_t *error);
static cm2_status_t apply_effects(slot_t *slot, bool *may_stop,
		    cm2_error_t *error);
static cm2_status_t commit_slot(slot_t *slot, bool may_stop,
		    bool *array_stopped, cm2_error_t *error);
static cm2_status_t stop_at_start(slot_t *slot, seq_slot_result_t *result,
		    cm2_error_t *error);
static void	report_stop_at_start(const slot_t *slot,
		    seq_slot_result_t *result);
static void	report_committed(const slot_t *slot, bool array_stopped,
		    seq_slot_result_t *result);
static cm2_status_t watch_for_loops(const slot_t *slot,
		    seq_slot_result_t *result, cm2_error_t *error);

/*
 * A slot is an entry point: it passes the entry funnel, so a slot on a
 * failed sequencer, inside another entry point or while a restore is
 * open is refused before it issues anything, and a slot that fails
 * fails the sequencer.
 */
cm2_status_t
seq_slot(seq_t *seq, const seq_env_t *env, seq_slot_result_t *result,
    cm2_error_t *error)
{
	cm2_status_t status;

	bzero(result, sizeof(*result));
	status = seq_enter(seq, SEQ_ENTRY_RUN, error);
	if (status != CM2_OK)
		return (status);
	status = run_slot(seq, env, result, error);
	return (seq_leave(seq, status, error));
}

static cm2_status_t
run_slot(seq_t *seq, const seq_env_t *env, seq_slot_result_t *result,
    cm2_error_t *error)
{
	slot_t slot;
	cm2_status_t status;
	bool may_stop, array_stopped;

	bzero(result, sizeof(*result));
	status = check_slot_allowed(seq, env, error);
	if (status != CM2_OK)
		return (status);
	if (seq_running_mask(seq) == 0) {
		result->outcome = SEQ_HALTED;
		return (CM2_OK);
	}
	begin_slot(&slot, seq, env);

	/* Phase 1: inputs. */
	status = identify_stores(&slot, error);
	if (status != CM2_OK)
		return (status);
	if (!stop_raised(&slot))
		check_microcycle_left(&slot);
	if (stop_raised(&slot))
		return (stop_at_start(&slot, result, error));
	fetch_words(&slot);

	/* Phase 2: compute, first without samples, then with them. */
	decide(&slot);
	if (!stop_raised(&slot))
		check_groups_in_step(&slot);
	if (stop_raised(&slot))
		return (stop_at_start(&slot, result, error));
	status = take_samples(&slot, error);
	if (status != CM2_OK)
		return (status);
	if (!array_runs(&slot)) {
		report_stop_at_start(&slot, result);
		return (CM2_OK);
	}
	status = compute_with_samples(&slot, error);
	if (status != CM2_OK)
		return (status);

	/* Phase 3: effects. */
	status = apply_effects(&slot, &may_stop, error);
	if (status != CM2_OK)
		return (status);

	/* Phase 4: commit. */
	status = commit_slot(&slot, may_stop, &array_stopped, error);
	if (status != CM2_OK)
		return (status);
	report_committed(&slot, array_stopped, result);
	if (array_stopped)
		return (CM2_OK);
	return (watch_for_loops(&slot, result, error));
}

/*
 * A slot runs on a machine that has not stopped; seq_enter() has made
 * sure no batch is open, which phase 4's open would find only after the
 * slot had issued its bundle and taken its time.
 */
static cm2_status_t
check_slot_allowed(const seq_t *seq, const seq_env_t *env, cm2_error_t *error)
{
	if (seq_stop_record(seq) != NULL)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a slot after the sequencer stopped the run (%s)",
		    cm2_seq_stop_name(seq_stop_record(seq)->reason)));
	if (cm2_array_run_state(env->array) != CM2_ARRAY_RUNNING)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a slot after the array stopped or failed"));
	return (CM2_OK);
}

/*
 * The slot is named by the cycle its bundle will take and by its start
 * tick, both known before anything executes; the environment is the
 * committed state every core of the slot reads. The clear is partial:
 * every member before core[] and the machine's cores entries of it, the
 * only entries a pass over the cores reaches; the entries after them
 * keep whatever the stack held and are never read.
 */
static void
begin_slot(slot_t *slot, seq_t *seq, const seq_env_t *env)
{
	uint32_t cores = seq_core_count(seq);

	if (cores > CM2_ARRAY_MAX_SECTIONS)
		cm2_fatal("%u sequencers exceed the slot's entries",
		    (unsigned int)cores);
	bzero(slot, offsetof(slot_t, core));
	bzero(slot->core, cores * sizeof(slot->core[0]));
	slot->seq = seq;
	slot->env = env;
	slot->cores = cores;
	slot->cycle = cm2_array_next_cycle(env->array);
	slot->start_tick = env->timing->next_start_tick;
	slot->end_tick = slot->start_tick;
	slot->running = seq_running_mask(seq);
	seq_environment_view(seq, env->timing->pending, env->route,
	    &slot->view);
}

static bool
is_running(const slot_t *slot, uint32_t core)
{
	return ((slot->running & (1u << core)) != 0);
}

/*
 * The lowest section a nonempty mask names. A running core's group mask
 * holds its own bit, so its intersection with the running mask is never
 * empty.
 */
static uint8_t
lowest_section(uint8_t mask)
{
	uint8_t s = 0;

	if (mask == 0)
		cm2_fatal("the lowest section of an empty mask");
	while ((mask >> s & 1) == 0)
		s++;
	return (s);
}

/*
 * The 18-bit micro-address of the word core executes next: 0 for the
 * reset word, which a core with reset_word_next executes in place of the
 * word at next_address.
 */
static uint32_t
executing_address(const seq_core_t *core)
{
	if (core->reset_word_next)
		return (0);
	return (seq_next_micro_address(core));
}

/* The raw word core executes next: the reset word is all zero. */
static cm2_microword_t
executing_word(const seq_t *seq, uint32_t core)
{
	const seq_core_t *registers = seq_core(seq, core);
	const cm2_microword_t reset_word = { .word = { 0 } };
	seq_memories_view_t mem;

	if (registers->reset_word_next)
		return (reset_word);
	seq_memories_view(seq, core, &mem);
	return (mem.raw[registers->next_address]);
}

/*
 * Whether phase 1 or 2 raised a stop. check_slot_allowed() refused a
 * slot on a sequencer that had stopped, so a stop record is this slot's.
 */
static bool
stop_raised(const slot_t *slot)
{
	return (seq_stop_record(slot->seq) != NULL);
}

/*
 * Raise a stop the scheduler finds at the slot's start: the core it
 * names, its executing address and raw word, the slot's cycle, a
 * gang-skew's skew (NULL for any other stop) and a one-line message.
 */
static void
raise_scheduler_stop(slot_t *slot, cm2_seq_stop_reason_t reason,
    uint32_t core, const cm2_seq_skew_t *skew, const char *format, ...)
{
	char text[CM2_MICROWORD_TEXT_MAX];
	cm2_seq_stop_t stop;
	va_list ap;

	bzero(&stop, sizeof(stop));
	stop.word = executing_word(slot->seq, core);
	stop.cycle = slot->cycle;
	stop.address = executing_address(seq_core(slot->seq, core));
	stop.core = core;
	stop.host = -1;
	stop.reason = reason;
	if (skew != NULL)
		stop.skew = *skew;
	va_start(ap, format);
	(void)vsnprintf(text, sizeof(text), format, ap);
	va_end(ap);
	seq_stop_raise(slot->seq, &stop, text);
}

/*
 * Raise the stop core's decision pass computed, with the slot's cycle,
 * which the computation does not know. The decision pass formats no
 * message, so the pure computation runs again on the same inputs with a
 * text sink, and the helper that raised the stop writes its message
 * there; a rerun that does not raise the same stop is a bug in the
 * computation. The stops compare as bytes, so every field, present or
 * future, takes part: raise_stop() zeroes the effects record before it
 * fills the stop in, padding included.
 */
static void
raise_computed_stop(slot_t *slot, uint32_t core)
{
	const seq_samples_t absent = { .taken = 0 };
	const slot_core_t *c = &slot->core[core];
	char text[CM2_MICROWORD_TEXT_MAX];
	seq_delta_t rerun_delta;
	seq_effects_t rerun_fx;
	cm2_seq_stop_t stop;

	seq_compute_stop(&slot->view, core, &c->mem, c->word, c->own_idle,
	    &absent, &rerun_delta, &rerun_fx, text, sizeof(text));
	if (rerun_fx.kinds != SEQ_FX_STOP ||
	    bcmp(&rerun_fx.stop, &c->fx.stop, sizeof(rerun_fx.stop)) != 0)
		cm2_fatal("sequencer %u's %s stop is not raised again by the "
		    "same inputs", (unsigned int)core,
		    cm2_seq_stop_name(c->fx.stop.reason));
	stop = c->fx.stop;
	stop.cycle = slot->cycle;
	seq_stop_raise(slot->seq, &stop, text);
}

/*
 * Identify every running core's store written since its last
 * identification, before it executes a word of it. A store the table
 * knows in the configured layout runs on silently; any other draws a
 * warning, which the log does not add again while it repeats the core's
 * last digest, or under the strict switch stops the slot, leaving the
 * store unidentified. An identified store keeps what was found, the
 * silent and the warned outcomes alike, as the core's last
 * identification, which observers read without hashing.
 */
static cm2_status_t
identify_stores(slot_t *slot, cm2_error_t *error)
{
	const seq_params_t *params = seq_params_of(slot->seq);
	const seq_known_entry_t *table;
	seq_identified_t found;
	char text[CM2_WARNING_TEXT];
	cm2_status_t status;
	size_t entries;

	table = seq_known_table(&entries);
	for (uint32_t x = 0; x < slot->cores; x++) {
		const seq_store_t *store = seq_core_store(slot->seq, x);

		if (!is_running(slot, x) || !seq_store_dirty(store))
			continue;
		status = seq_store_digest(store, params->fastpaths,
		    &found.digest, error);
		if (status != CM2_OK)
			return (status);
		found.verdict = seq_known_identify(table, entries,
		    &found.digest, params->layout, &found.identity);
		if (found.verdict != SEQ_KNOWN_MATCH) {
			describe_store(text, sizeof(text), x, &found.digest,
			    found.verdict, &found.identity, params->layout);
			if (params->strict) {
				raise_scheduler_stop(slot,
				    CM2_SEQ_STOP_UNKNOWN_CONTROL_STORE, x, NULL,
				    "%s", text);
				return (CM2_OK);
			}
			(void)cm2_warning_log_add_store(params->warnings,
			    slot->cycle, x, &found.digest, text);
		}
		seq_core_store_identified(slot->seq, x, &found);
	}
	return (CM2_OK);
}

/*
 * The one-line warning about a store: the core and the digest, and for
 * a known image of the other layout, both layouts. Nothing else from the
 * guest reaches it.
 */
static void
describe_store(char *text, size_t size, uint32_t core,
    const cm2_sha256_digest_t *digest, seq_known_verdict_t verdict,
    const seq_known_identity_t *identity, cm2_layout_t layout)
{
	char hex[CM2_SHA256_HEX_SIZE];

	cm2_sha256_format_hex(digest, hex);
	switch (verdict) {
	case SEQ_KNOWN_OTHER_LAYOUT:
		(void)snprintf(text, size, "sequencer %u store %s: a known "
		    "image's %s layout; the configured FPUs take %s",
		    (unsigned int)core, hex,
		    cm2_layout_name(identity->entry->layout),
		    cm2_layout_name(layout));
		return;
	case SEQ_KNOWN_UNKNOWN:
		(void)snprintf(text, size, "sequencer %u store %s: not in the "
		    "known-contents table", (unsigned int)core, hex);
		return;
	case SEQ_KNOWN_MATCH:
		break;
	}
	cm2_fatal("a known store has no warning");
}

/*
 * Every slot draws one microcycle from the machine's limit. It is
 * charged in phase 3; checking here, before anything is computed, lets
 * the slot that finds none stop at its start.
 */
static void
check_microcycle_left(slot_t *slot)
{
	cm2_budget_t *budget = slot->env->budget;
	uint32_t lowest = 0;

	if (cm2_budget_available(budget, CM2_RESOURCE_MICROCYCLES) != 0)
		return;
	while (!is_running(slot, lowest))
		lowest++;
	raise_scheduler_stop(slot, CM2_SEQ_STOP_BUDGET, lowest, NULL, "the "
	    "microcycle limit of %llu is reached", (unsigned long long)
	    budget->limit[CM2_RESOURCE_MICROCYCLES]);
}

/*
 * Each running core's executing address and word, and the samples it
 * needs. The address is kept here because the view's cores are the
 * committed registers, which the commit replaces.
 */
static void
fetch_words(slot_t *slot)
{
	cm2_fastpath_set_t fastpaths = seq_params_of(slot->seq)->fastpaths;

	for (uint32_t x = 0; x < slot->cores; x++) {
		const seq_core_t *registers = seq_core(slot->seq, x);
		slot_core_t *c = &slot->core[x];

		if (!is_running(slot, x))
			continue;
		c->address = executing_address(registers);
		c->reset_word = registers->reset_word_next;
		seq_memories_view(slot->seq, x, &c->mem);
		c->word = seq_fetch(&c->mem, registers->next_address, fastpaths,
		    &c->decoded);
		c->own_idle = seq_own_idle(slot->env->array, registers, c->word);
		c->needed = seq_samples_needed(&slot->view, x, c->word);
	}
}

/*
 * The word's own record holds what the word itself sends and none of
 * the datapath's values (MADDR, and the Y bus merged into INSTR and the
 * FPU instruction), which reach the array only through an action that
 * reads them; the array's one idle test judges it.
 */
bool
seq_own_idle(const cm2_array_t *array, const seq_core_t *core,
    const microword_t *w)
{
	static const microword_datapath_t no_datapath;
	cm2_section_record_t own_record;
	cm2_timing_record_t own_timing;

	if ((core->ucsr0_written & SEQ_UCSR0_DIAGNOSTIC) == 0 ||
	    core->reset_word_next)
		return (true);
	microword_form(w, &no_datapath, &own_record, &own_timing);
	return (cm2_array_record_idle(array, &own_record));
}

/*
 * The decision pass: every running core computes with its samples
 * absent. The slot ends with the stop of the lowest-numbered core that
 * raises one.
 */
static void
decide(slot_t *slot)
{
	const seq_samples_t absent = { .taken = 0 };

	for (uint32_t x = 0; x < slot->cores; x++) {
		slot_core_t *c = &slot->core[x];

		if (!is_running(slot, x))
			continue;
		seq_compute(&slot->view, x, &c->mem, c->word, c->own_idle,
		    &absent, &c->delta, &c->fx);
		if ((c->fx.kinds & SEQ_FX_STOP) == 0 || stop_raised(slot))
			continue;
		raise_computed_stop(slot, x);
	}
}

/*
 * Every group with an executing member must stay in step: each member's
 * group state after the slot (its FIFO lines and whether it holds a
 * pending output word) agrees with its lowest member's. Each group is
 * checked once, from its lowest member; a group of one is in step.
 */
static void
check_groups_in_step(slot_t *slot)
{
	const cm2_nexus_route_t *route = slot->env->route;
	uint32_t cores = slot->cores;
	seq_group_state_t first, other;
	cm2_seq_skew_t skew;

	for (uint32_t x = 0; x < cores; x++) {
		uint8_t group = route->group[x];

		if ((group & ((1u << x) - 1)) != 0 || (group & slot->running) == 0)
			continue;
		state_after(slot, x, &first);
		for (uint32_t m = x + 1; m < cores; m++) {
			if ((group & (1u << m)) == 0)
				continue;
			state_after(slot, m, &other);
			if (seq_group_states_in_step(&first, &other, &skew))
				continue;
			skew.cores = group;
			skew.first = (uint8_t)x;
			skew.other = (uint8_t)m;
			raise_scheduler_stop(slot, CM2_SEQ_STOP_GANG_SKEW, x,
			    &skew, "sequencers 0x%x fall out of step: %s is %u "
			    "on sequencer %u and %u on sequencer %u",
			    (unsigned int)group, skew.line,
			    (unsigned int)skew.first_value, (unsigned int)x,
			    (unsigned int)skew.other_value, (unsigned int)m);
			return;
		}
	}
}

/*
 * A core's group state after the slot: from its delta and record for a
 * core that executes, from its committed registers and lines for one
 * that does not.
 */
static void
state_after(const slot_t *slot, uint32_t core, seq_group_state_t *state)
{
	const slot_core_t *c = &slot->core[core];
	cm2_seq_lines_t lines;

	if (is_running(slot, core)) {
		seq_group_state_form(&c->delta.next, &c->fx.lines, state);
		return;
	}
	cm2_seq_lines(slot->seq, core, &lines);
	seq_group_state_form(seq_core(slot->seq, core), &lines, state);
}

/*
 * The sampling pass's samples: one observation of the array at the
 * slot's cycle if any running core needs a sample or an inspection, then
 * each core's samples in ascending order. A strict-mode stop the array
 * raises at a sample ends the pass; the caller finds the array stopped.
 */
static cm2_status_t
take_samples(slot_t *slot, cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;
	bool sampling = false;

	for (uint32_t x = 0; x < slot->cores; x++) {
		if (is_running(slot, x) && (slot->core[x].needed != 0 ||
		    seq_error_marks(slot->seq, x) != 0))
			sampling = true;
	}
	if (!sampling)
		return (CM2_OK);

	status = cm2_array_observe(slot->env->array, slot->cycle, &view,
	    error);
	if (status != CM2_OK)
		return (status);
	for (uint32_t x = 0; x < slot->cores; x++) {
		if (!is_running(slot, x))
			continue;
		status = take_core_samples(slot, &view, x, error);
		if (status != CM2_OK || !array_runs(slot))
			return (status);
	}
	return (CM2_OK);
}

/*
 * One core's samples: its section's error lines, by the course its
 * marks and an inspection choose, then the read data and the group's
 * global lines its word needs. Each sample is checked for a strict-mode
 * stop before the next is taken.
 */
static cm2_status_t
take_core_samples(slot_t *slot, const cm2_array_view_t *view, uint32_t x,
    cm2_error_t *error)
{
	cm2_array_t *array = slot->env->array;
	slot_core_t *c = &slot->core[x];
	seq_samples_t *samples = &c->samples;
	cm2_status_t status;
	uint16_t value;
	uint8_t members;
	bool pending;

	if (seq_error_marks(slot->seq, x) != 0) {
		status = error_line_pending(view, x, &pending, error);
		if (status != CM2_OK)
			return (status);
		if (!pending) {
			seq_error_marks_clear(slot->seq, x);
		} else {
			status = cm2_array_sample(array, view,
			    CM2_ARRAY_OUTPUT_ERROR, x, &value, error);
			if (status != CM2_OK || !array_runs(slot))
				return (status);
			samples->taken |= SEQ_SAMPLE_ERRORS;
			samples->cm_errors = (uint8_t)value;
		}
	}

	if ((c->needed & SEQ_SAMPLE_READ_DATA) != 0) {
		status = cm2_array_sample(array, view,
		    CM2_ARRAY_OUTPUT_READ_DATA, x, &value, error);
		if (status != CM2_OK || !array_runs(slot))
			return (status);
		samples->taken |= SEQ_SAMPLE_READ_DATA;
		samples->read_data = value;
	}

	if ((c->needed & SEQ_SAMPLE_GLOBAL) != 0) {
		members = seq_global_sample_cores(&slot->view, x);
		for (uint32_t m = 0; m < CM2_ARRAY_MAX_SECTIONS; m++) {
			if ((members & (1u << m)) == 0)
				continue;
			status = cm2_array_sample(array, view,
			    CM2_ARRAY_OUTPUT_GLOBAL, m, &value, error);
			if (status != CM2_OK || !array_runs(slot))
				return (status);
			samples->global_lines[m] = (uint8_t)value;
		}
		samples->taken |= SEQ_SAMPLE_GLOBAL;
	}
	return (CM2_OK);
}

/*
 * The error inspection: whether any of the section's last three bundles
 * asserted an error line, read from its sense pipeline without
 * recording anything.
 */
static cm2_status_t
error_line_pending(const cm2_array_view_t *view, uint32_t section,
    bool *pending, cm2_error_t *error)
{
	cm2_array_item_t item;
	cm2_status_t status;
	uint64_t outputs;

	*pending = false;
	bzero(&item, sizeof(item));
	item.kind = CM2_ARRAY_ITEM_PIPELINE;
	item.field = CM2_ARRAY_PIPELINE_OUTPUTS;
	item.section = section;
	for (uint32_t entry = 0; entry < CM2_ARRAY_ERROR_LATENCY; entry++) {
		item.entry = entry;
		status = cm2_array_read(view, &item, &outputs, error);
		if (status != CM2_OK)
			return (status);
		if (CM2_ARRAY_OUTPUTS_ERROR(outputs) != 0)
			*pending = true;
	}
	return (CM2_OK);
}

static bool
array_runs(const slot_t *slot)
{
	return (cm2_array_run_state(slot->env->array) == CM2_ARRAY_RUNNING);
}

/*
 * Each core that took a sample computes again with it, into a fresh
 * delta and record that replace its decision pass's. A sample reaches
 * only data paths, the error latches and the marks, so a second
 * computation that stops, or leaves another group state than the one
 * the in-step check passed, is a word whose verdict came to depend on a
 * sample: a bug, reported before anything commits.
 */
static cm2_status_t
compute_with_samples(slot_t *slot, cm2_error_t *error)
{
	seq_group_state_t decided, sampled;
	cm2_seq_skew_t skew;

	for (uint32_t x = 0; x < slot->cores; x++) {
		slot_core_t *c = &slot->core[x];
		cm2_microword_t raw;

		if (!is_running(slot, x) || c->samples.taken == 0)
			continue;
		state_after(slot, x, &decided);
		seq_compute(&slot->view, x, &c->mem, c->word, c->own_idle,
		    &c->samples, &c->delta, &c->fx);
		state_after(slot, x, &sampled);
		if ((c->fx.kinds & SEQ_FX_STOP) == 0 &&
		    seq_group_states_in_step(&decided, &sampled, &skew))
			continue;
		raw = executing_word(slot->seq, x);
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a sample changed sequencer %u's verdict at 0x%05x (word "
		    "%08x %08x %08x %08x)", (unsigned int)x,
		    (unsigned int)c->address, (unsigned int)raw.word[3],
		    (unsigned int)raw.word[2], (unsigned int)raw.word[1],
		    (unsigned int)raw.word[0]));
	}
	return (CM2_OK);
}

/*
 * The effects: the bundle, with every executing core's section record
 * and every other section's zero, clocking exactly the executing cores'
 * sections, each in the group R0's route joins it into, named by the
 * group's lowest executing section (design-router.md 5.1); its
 * may_raise_error mark becomes the newest error mark of
 * each of them. Then the slot's time from their timing records, its
 * events into each executing core's performance monitor unless its word
 * loaded or cleared the count, and its microcycle.
 */
static cm2_status_t
apply_effects(slot_t *slot, bool *may_stop, cm2_error_t *error)
{
	cm2_timing_record_t records[CM2_ARRAY_MAX_SECTIONS];
	const seq_env_t *env = slot->env;
	cm2_bundle_t *bundle = &slot->bundle;
	cm2_array_issued_t issued;
	cm2_timing_slot_t timed;
	cm2_status_t status;

	bzero(bundle, sizeof(*bundle));
	bzero(records, sizeof(records));
	bundle->clocked = slot->running;
	for (uint32_t x = 0; x < slot->cores; x++) {
		if (!is_running(slot, x))
			continue;
		bundle->section[x] = slot->core[x].fx.record;
		bundle->group[x] = lowest_section(env->route->group[x] &
		    slot->running);
		records[x] = slot->core[x].fx.timing;
	}

	status = cm2_array_issue(env->array, bundle, &issued, error);
	if (status != CM2_OK)
		return (status);
	/*
	 * Only a bundle marked may_stop can stop, and each was drained at
	 * the end of its own slot, so an issue that drains a full queue
	 * meets no stop.
	 */
	if (issued.run != CM2_ARRAY_RUNNING)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "the array stopped while queued bundles drained at cycle "
		    "%llu", (unsigned long long)slot->cycle));
	seq_error_marks_shift(slot->seq, bundle->clocked,
	    issued.may_raise_error);
	slot->idle = issued.idle;
	slot->may_raise_error = issued.may_raise_error;

	cm2_timing_slot(env->profile, env->timing, slot->running, records,
	    &timed);
	if (timed.start_tick != slot->start_tick)
		cm2_fatal("the slot timed from tick %llu began at tick %llu",
		    (unsigned long long)timed.start_tick,
		    (unsigned long long)slot->start_tick);
	slot->end_tick = timed.end_tick;
	for (uint32_t x = 0; x < slot->cores; x++) {
		seq_delta_t *delta = &slot->core[x].delta;

		if (!is_running(slot, x) || delta->pm_replaced)
			continue;
		delta->next.pm_count = seq_pm_advance(seq_core(slot->seq, x),
		    &timed.events, x);
	}

	status = cm2_budget_charge(env->budget, CM2_RESOURCE_MICROCYCLES, 1,
	    error);
	if (status != CM2_OK)
		cm2_fatal("the microcycle phase 1 found left could not be "
		    "charged");
	*may_stop = issued.may_stop;
	return (CM2_OK);
}

/*
 * The commit: the slot's batch, keyed by its start tick, commits every
 * executing core's record and delta and ends, draining the array through
 * the bundle when it is marked may_stop, while the skipper logs under
 * the array's audit, or always in lockstep. A test's observer sees each
 * core's slot first.
 */
static cm2_status_t
commit_slot(slot_t *slot, bool may_stop, bool *array_stopped,
    cm2_error_t *error)
{
	const seq_slot_observer_t *observer = slot->env->observer;
	cm2_fastpath_set_t fastpaths = seq_params_of(slot->seq)->fastpaths;
	seq_slot_commit_t commits[CM2_ARRAY_MAX_SECTIONS];
	bool drain;

	bzero(commits, sizeof(commits));
	for (uint32_t x = 0; x < slot->cores; x++) {
		const slot_core_t *c = &slot->core[x];

		if (!is_running(slot, x))
			continue;
		if (observer != NULL)
			observer->core_slot(observer->self, x, &c->samples,
			    &c->delta, &c->fx);
		commits[x].delta = &c->delta;
		commits[x].fx = &c->fx;
	}
	drain = may_stop || seq_skip_auditing(slot->seq) ||
	    !cm2_fastpath_enabled(fastpaths, CM2_FASTPATH_SEQ_RUN_AHEAD);
	return (seq_slot_batch(slot->seq, slot->env, slot->start_tick,
	    slot->running, commits, drain, array_stopped, error));
}

/*
 * End a slot at its start after the stop it raised: the array drained
 * through every bundle issued before the slot, none of which can stop.
 */
static cm2_status_t
stop_at_start(slot_t *slot, seq_slot_result_t *result, cm2_error_t *error)
{
	cm2_array_view_t view;
	cm2_status_t status;

	status = cm2_array_observe(slot->env->array, CM2_ARRAY_NOW, &view,
	    error);
	if (status != CM2_OK)
		return (status);
	if (!array_runs(slot))
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "the array stopped while queued bundles drained before "
		    "cycle %llu", (unsigned long long)slot->cycle));
	report_stop_at_start(slot, result);
	return (CM2_OK);
}

static void
report_stop_at_start(const slot_t *slot, seq_slot_result_t *result)
{
	result->outcome = SEQ_STOPPED;
	result->cycle = slot->cycle;
	result->start_tick = slot->start_tick;
	result->end_tick = slot->start_tick;
}

static void
report_committed(const slot_t *slot, bool array_stopped,
    seq_slot_result_t *result)
{
	result->outcome = array_stopped ? SEQ_STOPPED : SEQ_RAN;
	result->cycle = slot->cycle;
	result->start_tick = slot->start_tick;
	result->end_tick = slot->end_tick;
	result->executed = slot->running;
	for (uint32_t x = 0; x < slot->cores; x++) {
		const slot_core_t *c = &slot->core[x];

		if (!is_running(slot, x))
			continue;
		if (c->reset_word)
			result->reset_word |= (uint8_t)(1u << x);
		result->address[x] = c->address;
		if ((c->fx.kinds & SEQ_FX_LINES) != 0)
			result->lines_changed = true;
	}
}

/*
 * With seq-idle-skip or seq-active-skip on, the skipper watches every
 * slot that committed without stopping: what it issued, and where each
 * executing core was and goes next. Its failure is an audit's drain.
 */
static cm2_status_t
watch_for_loops(const slot_t *slot, seq_slot_result_t *result,
    cm2_error_t *error)
{
	cm2_fastpath_set_t fastpaths = seq_params_of(slot->seq)->fastpaths;
	seq_skip_slot_t watched;

	if (!cm2_fastpath_enabled(fastpaths, CM2_FASTPATH_SEQ_IDLE_SKIP) &&
	    !cm2_fastpath_enabled(fastpaths, CM2_FASTPATH_SEQ_ACTIVE_SKIP))
		return (CM2_OK);
	bzero(&watched, sizeof(watched));
	watched.cycle = slot->cycle;
	watched.start_tick = slot->start_tick;
	watched.end_tick = slot->end_tick;
	watched.bundle = &slot->bundle;
	watched.executed = slot->running;
	watched.idle = slot->idle;
	watched.may_raise_error = slot->may_raise_error;
	for (uint32_t x = 0; x < slot->cores; x++) {
		const slot_core_t *c = &slot->core[x];

		if (!is_running(slot, x))
			continue;
		watched.address[x] = c->address;
		watched.next_address[x] = executing_address(seq_core(slot->seq,
		    x));
		watched.effects[x] = &c->fx;
		watched.samples[x] = &c->samples;
	}
	return (seq_skip_watch(slot->seq, slot->env, &watched, result,
	    error));
}

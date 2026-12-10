/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Idle skipping: the skipper's phases (watching, logging, summarized;
 * seq_skip.h), the comparison of the slot environment, and the
 * application of an idle summary. The log also serves active skipping,
 * whose summaries seq_skip_active.c makes and applies.
 *
 * Why a summary applies. A summary is made at the end of an observed
 * period whose environment returned to the one captured at its head,
 * but for one counting register per core and the monitors' counts. Each
 * later stepped slot either follows the log with no effect but its
 * bundle, which keeps the summary, or ends it; a host operation, which
 * advances the host generation, ends it too. So at the head every memory
 * is as the observed period read it. Following the log is not enough
 * for the registers, though: a test whose two outcomes reach the same
 * next address can change outcome and act differently (a CJS pushes only
 * on one). So before a skip the environment is compared with the head's
 * once more, the counting registers and monitor counts exempt, and a
 * summary whose tested count read 0 never applies: the periods after
 * such a period read results other than 0, an outcome it never ran.
 * Then every period the count allows executes as the observed one did,
 * and each counting register holds the result the last period's test
 * read, from which seq_skip_repeats() computes how many further periods
 * repeat. A summary kept across a slot off its log could meet memories
 * that outer code changed, which no comparison of the environment sees.
 *
 * Cores out of phase. Sequencers in groups of their own run their loops
 * at phases of their own, so a head is named when any running core
 * branches back, every other core's head being its next address, and a
 * core's counting word may then be its period's last.
 * Such a core starts each period with the status its counting word
 * latched, which the environment compares; seq_skip_status_repeats()
 * bounds the skip so that every skipped result keeps that status, and
 * before the skip the first and last skipped counts, run through the
 * ALU itself, must latch it (last_count_repeats()).
 *
 * Why a skipped period equals a stepped one. A slot reads only the
 * environment, the memories and its samples. The environment repeats but
 * for the counting registers and the monitors' counts; the read sets show
 * that no word but the counting word reads a counting register, and that
 * the counting word's result reaches only the register and the status
 * the next word tests for zero; no word uses the monitor, and no slot of
 * the period samples. So every repeated period executes the same words,
 * issues the same idle bundles and takes the same time, until the test
 * first reads another result. The effects go through functions defined
 * as equal to stepping: the cost model's period advance, the array's
 * periodic repeat and seq_pm_advance().
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>

#include "core/internal.h"
#include "core/timing_impl.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_skip.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"

/* The lifetime rules that end a summary, as the slot result names them. */
static const char ENDED_EFFECT[] =
    "a stepped slot had an effect besides its bundle";
static const char ENDED_OFF_LOG[] = "a stepped slot left the log";
static const char ENDED_HOST[] = "the host generation changed";
static const char ENDED_STEPPED[] = "a slot was stepped";

/* The eligibility clauses that refuse a period, as the result names them. */
static const char REFUSED_EFFECT[] =
    "effects: a slot had an effect besides its bundle, or an active bundle";
static const char REFUSED_ACTIVE_EFFECT[] =
    "effects: a slot had an effect besides its bundle and samples";
static const char REFUSED_ERROR_SAMPLE[] =
    "effects: a slot took an error sample";
static const char REFUSED_LENGTH[] =
    "effects: no return to the head within the longest period";
static const char REFUSED_HOST[] =
    "environment: a host operation took place during the log";
static const char REFUSED_CORES[] =
    "environment: the running cores changed during the log";
static const char REFUSED_ENVIRONMENT[] =
    "environment: a member besides the counting register and the "
    "monitor's count changed";
static const char REFUSED_TWO_REGISTERS[] =
    "counting register: two registers of one core changed";
static const char REFUSED_STEP[] =
    "counting register: it changed by more than one";
static const char REFUSED_READERS[] =
    "counting register: not exactly one word reads it";
static const char REFUSED_FORM[] =
    "counting register: its reader is not in the counting form";
static const char REFUSED_STATUS[] =
    "counting register: the next word tests a status besides zero";
static const char REFUSED_MONITOR[] =
    "performance monitor: a word of the period uses it";

static const char *keep_summary(seq_t *seq, const seq_env_t *env,
		    seq_skipper_t *skipper, const seq_skip_slot_t *slot);
static cm2_status_t log_slot(seq_t *seq, const seq_env_t *env,
		    seq_skipper_t *skipper, const seq_skip_slot_t *slot,
		    seq_slot_result_t *result, cm2_error_t *error);
static const char *log_refusal(const seq_t *seq,
		    const seq_skipper_t *skipper, const seq_skip_slot_t *slot);
static const char *idle_refusal(const seq_skipper_t *skipper,
		    const seq_skip_slot_t *slot);
static const char *active_refusal(const seq_env_t *env,
		    const seq_skipper_t *skipper, const seq_skip_slot_t *slot);
static cm2_status_t narrow_candidacy(const seq_env_t *env,
		    seq_skipper_t *skipper, const seq_skip_slot_t *slot,
		    const char **refused, cm2_error_t *error);
static cm2_status_t close_audit(const seq_env_t *env, seq_skipper_t *skipper,
		    cm2_array_audit_t *audit, cm2_error_t *error);
static cm2_status_t summarize_period(seq_t *seq, const seq_env_t *env,
		    seq_skipper_t *skipper, const char **refused,
		    cm2_error_t *error);
static bool	active_skipping(const seq_t *seq);
static bool	period_ended(const seq_skipper_t *skipper,
		    const seq_skip_slot_t *slot);
static const char *summarize(seq_t *seq, const seq_env_t *env,
		    seq_skipper_t *skipper);
static const char *find_counters(const seq_skipper_t *skipper,
		    const seq_environment_view_t *view,
		    seq_counter_t counter[CM2_ARRAY_MAX_SECTIONS]);
static void	counter_exemptions(uint8_t cores,
		    const seq_counter_t counter[CM2_ARRAY_MAX_SECTIONS],
		    seq_core_exempt_t exempt[CM2_ARRAY_MAX_SECTIONS]);
static const char *check_counting_word(seq_t *seq,
		    const seq_skipper_t *skipper, uint32_t core,
		    seq_counter_t *counter);
static cm2_status_t watch_for_head(seq_t *seq, const seq_env_t *env,
		    seq_skipper_t *skipper, const seq_skip_slot_t *slot,
		    cm2_error_t *error);
static bool	some_core_loops_back(const seq_skip_slot_t *slot);
static bool	every_core_loops_back(const seq_skip_slot_t *slot);
static bool	loops_back(const seq_skip_slot_t *slot, uint32_t x);
static seq_skip_backoff_t *backoff_find(seq_skipper_t *skipper);
static void	backoff_succeed(seq_skipper_t *skipper);
static cm2_status_t apply_summary(seq_t *seq, const seq_env_t *env,
		    uint64_t limit_tick, seq_skip_result_t *result,
		    cm2_error_t *error);
static bool	still_repeats(const seq_skipper_t *skipper,
		    const seq_environment_view_t *view);
static uint64_t	periods_allowed(seq_t *seq, const seq_env_t *env,
		    const seq_skipper_t *skipper);
static uint64_t	least(uint64_t a, uint64_t b);
static void	advanced_registers(seq_t *seq, const seq_skipper_t *skipper,
		    uint64_t periods, const cm2_timing_events_t *events,
		    seq_core_t registers[CM2_ARRAY_MAX_SECTIONS]);
static uint64_t	last_count_repeats(seq_t *seq, const seq_skipper_t *skipper,
		    uint32_t x);
static bool	count_keeps_status(seq_t *seq, const microword_t *w,
		    const seq_counter_t *counter, const seq_core_t *core,
		    uint64_t k);

/* Whether core is among the cores of mask cores. */
bool
seq_skip_covers(uint8_t cores, uint32_t core)
{
	return ((cores & (1u << core)) != 0);
}

static bool
active_skipping(const seq_t *seq)
{
	return (cm2_fastpath_enabled(seq_params_of(seq)->fastpaths,
	    CM2_FASTPATH_SEQ_ACTIVE_SKIP));
}

cm2_status_t
seq_skip_watch(seq_t *seq, const seq_env_t *env, const seq_skip_slot_t *slot,
    seq_slot_result_t *result, cm2_error_t *error)
{
	seq_skipper_t *skipper = seq_skipper(seq);

	switch (skipper->phase) {
	case SEQ_SKIP_SUMMARIZED:
		result->summary_ended = keep_summary(seq, env, skipper, slot);
		if (result->summary_ended == NULL)
			return (CM2_OK);
		skipper->phase = SEQ_SKIP_WATCHING;
		break;
	case SEQ_SKIP_ACTIVE:
		/* An active summary lives until the next stepped slot. */
		result->summary_ended = ENDED_STEPPED;
		skipper->phase = SEQ_SKIP_WATCHING;
		break;
	case SEQ_SKIP_LOGGING:
		/* A slot that ends a log names no head of its own. */
		return (log_slot(seq, env, skipper, slot, result, error));
	case SEQ_SKIP_WATCHING:
		break;
	default:
		cm2_fatal("skipper phase %d out of range", (int)skipper->phase);
	}
	return (watch_for_head(seq, env, skipper, slot, error));
}

bool
seq_skip_auditing(seq_t *seq)
{
	const seq_skipper_t *skipper = seq_skipper(seq);

	return (skipper->phase == SEQ_SKIP_LOGGING && skipper->auditing);
}

/*
 * Keep the summary across a stepped slot that follows its log with no
 * effect but its bundle, advancing the position; otherwise return the
 * lifetime rule that ends it. A host operation since the head ends it
 * as well, whatever the slot did.
 */
static const char *
keep_summary(seq_t *seq, const seq_env_t *env, seq_skipper_t *skipper,
    const seq_skip_slot_t *slot)
{
	seq_summary_t *summary = &skipper->summary;
	seq_environment_view_t view;

	seq_environment_view(seq, env->timing->pending, env->route, &view);
	if (*view.host_generation != skipper->host_generation)
		return (ENDED_HOST);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (seq_skip_covers(slot->executed, x) &&
		    (slot->effects[x]->kinds & ~SEQ_FX_IDLE_SKIPPABLE) != 0)
			return (ENDED_EFFECT);
	}
	if (slot->executed != skipper->cores)
		return (ENDED_OFF_LOG);

	summary->position = (uint8_t)((summary->position + 1) %
	    summary->period);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (seq_skip_covers(skipper->cores, x) &&
		    slot->next_address[x] !=
		    summary->address[summary->position][x])
			return (ENDED_OFF_LOG);
	}
	return (NULL);
}

/*
 * Log one slot of the period after the head. The log fails on a host
 * operation since the head or a change of the running cores
 * (log_refusal()), on a slot that leaves it a candidate for neither
 * kind of summary (narrow_candidacy()), and when the longest period
 * passes without every core back at its head; a period that ends is
 * summarized or refused (summarize_period()). A failure or refusal
 * closes the audit, backs the head off and returns the skipper to
 * watching, with the clause in the result.
 */
static cm2_status_t
log_slot(seq_t *seq, const seq_env_t *env, seq_skipper_t *skipper,
    const seq_skip_slot_t *slot, seq_slot_result_t *result,
    cm2_error_t *error)
{
	seq_summary_t *summary = &skipper->summary;
	const char *refused = log_refusal(seq, skipper, slot);
	uint32_t j = summary->period;
	cm2_array_audit_t audit;
	cm2_status_t status;

	if (refused == NULL) {
		status = narrow_candidacy(env, skipper, slot, &refused, error);
		if (status != CM2_OK)
			return (status);
	}
	if (refused == NULL) {
		summary->bundles[j] = *slot->bundle;
		for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
			if (!seq_skip_covers(skipper->cores, x))
				continue;
			summary->timing[j][x] = slot->effects[x]->timing;
			summary->address[j][x] = slot->address[x];
		}
		if (j == 0) {
			skipper->log_cycle = slot->cycle;
			skipper->log_tick = slot->start_tick;
		}
		if (skipper->auditing)
			seq_skip_active_log(seq, env, slot, j);
		summary->period = (uint8_t)(j + 1);
		if (period_ended(skipper, slot)) {
			status = summarize_period(seq, env, skipper, &refused,
			    error);
			if (status != CM2_OK)
				return (status);
		} else if (summary->period < CM2_ARRAY_PERIOD_MAX) {
			return (CM2_OK);
		} else {
			refused = REFUSED_LENGTH;
		}
	}
	status = close_audit(env, skipper, &audit, error);
	if (status != CM2_OK)
		return (status);

	if (refused == NULL) {
		backoff_succeed(skipper);
		result->summary_made = true;
		return (CM2_OK);
	}
	seq_skip_backoff_fail(skipper);
	skipper->phase = SEQ_SKIP_WATCHING;
	result->period_refused = refused;
	return (CM2_OK);
}

/*
 * Why a logged slot fails the log whatever summary it is a candidate
 * for, or NULL: a host operation since the head, or a change of the
 * running cores.
 */
static const char *
log_refusal(const seq_t *seq, const seq_skipper_t *skipper,
    const seq_skip_slot_t *slot)
{
	if (seq_host_generation(seq) != skipper->host_generation)
		return (REFUSED_HOST);
	if (slot->executed != skipper->cores)
		return (REFUSED_CORES);
	return (NULL);
}

/*
 * Why a logged slot leaves the log no candidate for an idle summary, or
 * NULL: an effect besides its bundle, or an active bundle.
 */
static const char *
idle_refusal(const seq_skipper_t *skipper, const seq_skip_slot_t *slot)
{
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (seq_skip_covers(skipper->cores, x) &&
		    (slot->effects[x]->kinds & ~SEQ_FX_IDLE_SKIPPABLE) != 0)
			return (REFUSED_EFFECT);
	}
	if (!slot->idle)
		return (REFUSED_EFFECT);
	return (NULL);
}

/*
 * Why a logged slot leaves the log no candidate for an active summary,
 * or NULL: an effect besides its bundle and samples, an error sample, or
 * the array's audit, which has seen the slot's bundle, since the slot
 * drained it, refusing the window.
 */
static const char *
active_refusal(const seq_env_t *env, const seq_skipper_t *skipper,
    const seq_skip_slot_t *slot)
{
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (!seq_skip_covers(skipper->cores, x))
			continue;
		if ((slot->effects[x]->kinds & ~SEQ_FX_ACTIVE_SKIPPABLE) != 0)
			return (REFUSED_ACTIVE_EFFECT);
		if ((slot->samples[x]->taken & SEQ_SAMPLE_ERRORS) != 0)
			return (REFUSED_ERROR_SAMPLE);
	}
	return (cm2_array_audit_refusal(env->array));
}

/*
 * A log is a candidate for an idle summary while log_idle holds and for
 * an active summary while auditing does; seq_skip_open_log() makes it a
 * candidate for at least one kind. Drop each candidacy the
 * slot refuses; dropping the active one closes the audit, so the rest of
 * an idle log drains no bundle for it, and keeps its clause. A slot that
 * leaves the log a candidate for neither sets *refused to the active
 * candidacy's clause when the log was one, the broader summary's, and
 * else to the idle one's.
 */
static cm2_status_t
narrow_candidacy(const seq_env_t *env, seq_skipper_t *skipper,
    const seq_skip_slot_t *slot, const char **refused, cm2_error_t *error)
{
	const char *idle = skipper->log_idle ? idle_refusal(skipper, slot) :
	    NULL;
	const char *active = skipper->auditing ?
	    active_refusal(env, skipper, slot) : NULL;
	cm2_array_audit_t audit;
	cm2_status_t status;

	if (idle != NULL)
		skipper->log_idle = false;
	if (active != NULL) {
		skipper->active_refused = active;
		status = close_audit(env, skipper, &audit, error);
		if (status != CM2_OK)
			return (status);
	}
	if (!skipper->log_idle && !skipper->auditing)
		*refused = skipper->active_refused != NULL ?
		    skipper->active_refused : idle;
	return (CM2_OK);
}

/*
 * Close the audit if the log holds it open, its result in *audit; the
 * log is then no candidate for an active summary. A log without an open
 * audit leaves *audit untouched.
 */
static cm2_status_t
close_audit(const seq_env_t *env, seq_skipper_t *skipper,
    cm2_array_audit_t *audit, cm2_error_t *error)
{
	if (!skipper->auditing)
		return (CM2_OK);
	skipper->auditing = false;
	return (cm2_array_audit_end(env->array, audit, error));
}

/*
 * The logged period ended at the head. It becomes an idle summary when
 * the log is still a candidate for one and summarize() accepts it, or
 * else an active summary when the log is still a candidate for one and
 * seq_skip_active_summarize() accepts it; the audit closes either way.
 * *refused is set to NULL with the skipper's phase the summary's, or
 * else, as narrow_candidacy() names a log's refusal, to the active
 * candidacy's clause when the log was one and to the idle one's
 * otherwise.
 */
static cm2_status_t
summarize_period(seq_t *seq, const seq_env_t *env, seq_skipper_t *skipper,
    const char **refused, cm2_error_t *error)
{
	bool active_candidate = skipper->auditing;
	cm2_array_audit_t audit;
	cm2_status_t status;

	status = close_audit(env, skipper, &audit, error);
	if (status != CM2_OK)
		return (status);
	if (!skipper->log_idle && !active_candidate)
		cm2_fatal("a logged period ended a candidate for no summary");

	if (skipper->log_idle) {
		*refused = summarize(seq, env, skipper);
		if (*refused == NULL) {
			skipper->phase = SEQ_SKIP_SUMMARIZED;
			return (CM2_OK);
		}
	}
	if (!active_candidate) {
		if (skipper->active_refused != NULL)
			*refused = skipper->active_refused;
		return (CM2_OK);
	}
	return (seq_skip_active_summarize(seq, env, skipper, &audit, refused,
	    error));
}

/* Every core the period runs is about to execute its head again. */
static bool
period_ended(const seq_skipper_t *skipper, const seq_skip_slot_t *slot)
{
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (seq_skip_covers(skipper->cores, x) &&
		    slot->next_address[x] != skipper->head[x])
			return (false);
	}
	return (true);
}

/*
 * Decide whether the logged period repeats, in the order of the
 * eligibility clauses (the effects were checked while logging): the
 * environment returned to the head's, but for at most one register per
 * core and the monitors' counts; each such register is a counter of one
 * counting word; no word uses the monitor. Returns the refusing clause,
 * or NULL after completing the summary at position 0.
 */
static const char *
summarize(seq_t *seq, const seq_env_t *env, seq_skipper_t *skipper)
{
	seq_counter_t counter[CM2_ARRAY_MAX_SECTIONS];
	seq_core_exempt_t exempt[CM2_ARRAY_MAX_SECTIONS];
	seq_environment_view_t view;
	const char *refused;

	seq_environment_view(seq, env->timing->pending, env->route, &view);
	refused = find_counters(skipper, &view, counter);
	if (refused != NULL)
		return (refused);
	counter_exemptions(skipper->cores, counter, exempt);
	if (seq_environment_matches(&skipper->head_environment, &view,
	    exempt) != NULL)
		return (REFUSED_ENVIRONMENT);

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (!seq_skip_covers(skipper->cores, x) ||
		    counter[x].count == SEQ_COUNT_NONE)
			continue;
		refused = check_counting_word(seq, skipper, x, &counter[x]);
		if (refused != NULL)
			return (refused);
	}
	if (seq_skip_period_uses_monitor(seq, skipper))
		return (REFUSED_MONITOR);

	bcopy(counter, skipper->summary.counter, sizeof(counter));
	skipper->summary.position = 0;
	return (NULL);
}

/*
 * Each running core's counting register: the one register of its 2901
 * file that differs from the head's, if any, which must have changed by
 * one, up or down, and whether the result the period computed was 0.
 * Returns a refusing clause, or NULL.
 */
static const char *
find_counters(const seq_skipper_t *skipper, const seq_environment_view_t *view,
    seq_counter_t counter[CM2_ARRAY_MAX_SECTIONS])
{
	const seq_environment_t *head = &skipper->head_environment;
	uint32_t before, after;
	int changed;

	bzero(counter, CM2_ARRAY_MAX_SECTIONS * sizeof(*counter));
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (!seq_skip_covers(skipper->cores, x))
			continue;
		changed = -1;
		for (int r = 0; r < SEQ_REGISTERS; r++) {
			if (head->core[x].reg[r] == view->core[x].reg[r])
				continue;
			if (changed >= 0)
				return (REFUSED_TWO_REGISTERS);
			changed = r;
		}
		if (changed < 0)
			continue;

		before = head->core[x].reg[changed];
		after = view->core[x].reg[changed];
		if (after == before + 1)
			counter[x].count = SEQ_COUNT_UP;
		else if (after == before - 1)
			counter[x].count = SEQ_COUNT_DOWN;
		else
			return (REFUSED_STEP);
		counter[x].reg = (uint8_t)changed;
		counter[x].read_zero = after == 0;
	}
	return (NULL);
}

/*
 * What the environment's comparison leaves out, the same at the end of
 * the observed period and at each head re-check: each running core's
 * counting register, if it has one, and its monitor's count; nothing
 * of a core that does not run.
 */
static void
counter_exemptions(uint8_t cores,
    const seq_counter_t counter[CM2_ARRAY_MAX_SECTIONS],
    seq_core_exempt_t exempt[CM2_ARRAY_MAX_SECTIONS])
{
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		exempt[x].reg = -1;
		exempt[x].pm_count = seq_skip_covers(cores, x);
		if (seq_skip_covers(cores, x) &&
		    counter[x].count != SEQ_COUNT_NONE)
			exempt[x].reg = counter[x].reg;
	}
}

/*
 * The counting register c of core may be read by one word u of the
 * period alone, which counts it in the counting form, and whose next
 * word, the period's first when u is its last, reads the status only
 * through the zero test, if at all. Every other word latches its own
 * status, so only the zero test after u sees the counting result, which
 * is what bounds the periods. When u is the period's last, the status
 * the period starts with is u's, and the counter is marked last so that
 * the skip keeps that status (seq_skip_status_repeats()).
 */
static const char *
check_counting_word(seq_t *seq, const seq_skipper_t *skipper, uint32_t core,
    seq_counter_t *counter)
{
	const seq_summary_t *summary = &skipper->summary;
	const microword_t *w;
	microword_reads_t reads;
	microword_t scratch;
	uint32_t readers = 0, u = 0;

	for (uint32_t j = 0; j < summary->period; j++) {
		w = seq_skip_period_word(seq, skipper, j, core, &scratch);
		microword_reads(w, &reads);
		if ((reads.registers & (UINT64_C(1) << counter->reg)) == 0)
			continue;
		readers++;
		u = j;
	}
	if (readers != 1)
		return (REFUSED_READERS);
	w = seq_skip_period_word(seq, skipper, u, core, &scratch);
	if (!seq_skip_counting_word(w, counter->reg, counter->count))
		return (REFUSED_FORM);
	counter->last = u + 1 == summary->period;

	w = seq_skip_period_word(seq, skipper, (u + 1) % summary->period, core,
	    &scratch);
	microword_reads(w, &reads);
	if (reads.status && w->br_cntl != MICROWORD_BR_CNTL_ADDR_ZERO)
		return (REFUSED_STATUS);
	counter->tested = reads.status;
	return (NULL);
}

/*
 * The decoded word core executes in the period's slot j. The memories
 * are as the period read them, since every slot of it had no effect but
 * its bundle and no host operation took place, and no slot of an
 * eligible period runs the reset word, which changes reset_word_next.
 */
const microword_t *
seq_skip_period_word(seq_t *seq, const seq_skipper_t *skipper, uint32_t slot,
    uint32_t core, microword_t *scratch)
{
	seq_memories_view_t mem;
	uint16_t address;

	/* UA<17:16>, the bank bits, select no word (design 6.4). */
	address = (uint16_t)skipper->summary.address[slot][core];
	seq_memories_view(seq, core, &mem);
	return (seq_fetch(&mem, address, seq_params_of(seq)->fastpaths,
	    scratch));
}

/* Whether a word of the period, in any core, uses the monitor. */
bool
seq_skip_period_uses_monitor(seq_t *seq, const seq_skipper_t *skipper)
{
	const microword_t *w;
	microword_reads_t reads;
	microword_t scratch;

	for (uint32_t j = 0; j < skipper->summary.period; j++) {
		for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
			if (!seq_skip_covers(skipper->cores, x))
				continue;
			w = seq_skip_period_word(seq, skipper, j, x,
			    &scratch);
			microword_reads(w, &reads);
			if (reads.perf_monitor)
				return (true);
		}
	}
	return (false);
}

/*
 * A slot that branches back in any running core names a candidate head:
 * every running core's next address. Requiring every running core would
 * name no head while cores of groups of their own wait out of phase.
 * all_branched_back records whether every running core did, which an
 * active candidacy requires (seq_skip_open_log()). Unless the head is
 * in back-off, logging begins with the next slot.
 */
static cm2_status_t
watch_for_head(seq_t *seq, const seq_env_t *env, seq_skipper_t *skipper,
    const seq_skip_slot_t *slot, cm2_error_t *error)
{
	seq_skip_backoff_t *backoff;

	if (!some_core_loops_back(slot))
		return (CM2_OK);
	skipper->cores = slot->executed;
	skipper->all_branched_back = every_core_loops_back(slot);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++)
		skipper->head[x] = seq_skip_covers(slot->executed, x) ?
		    slot->next_address[x] : 0;
	backoff = backoff_find(skipper);
	if (backoff != NULL && backoff->wait > 0) {
		backoff->wait--;
		return (CM2_OK);
	}
	return (seq_skip_open_log(seq, env, skipper, error));
}

/*
 * Capture the environment at the head and log from the next slot, a
 * candidate for an idle summary with seq-idle-skip on and for an active
 * one with seq-active-skip on at a head named where every running core
 * branched back; at any other head the skipper keeps watching, so no log
 * is a candidate for nothing. An active log drains the queue run-ahead
 * fills, at its audit's begin and at every slot it logs (commit_slot()),
 * and cores of groups that run programs of their own would open one at
 * nearly every branch back. For an active candidate the array's audit
 * opens here, so that the window's first bundle is the one the first
 * logged slot issues.
 */
cm2_status_t
seq_skip_open_log(seq_t *seq, const seq_env_t *env, seq_skipper_t *skipper,
    cm2_error_t *error)
{
	seq_environment_view_t view;
	cm2_status_t status;
	bool idle, active;

	idle = cm2_fastpath_enabled(seq_params_of(seq)->fastpaths,
	    CM2_FASTPATH_SEQ_IDLE_SKIP);
	active = active_skipping(seq) && skipper->all_branched_back;
	if (!idle && !active)
		return (CM2_OK);
	seq_environment_view(seq, env->timing->pending, env->route, &view);
	seq_environment_capture(&view, &skipper->head_environment);
	skipper->host_generation = *view.host_generation;
	bzero(&skipper->summary, sizeof(skipper->summary));
	skipper->log_idle = idle;
	skipper->auditing = false;
	skipper->active_refused = NULL;
	skipper->phase = SEQ_SKIP_LOGGING;
	if (!active)
		return (CM2_OK);
	status = cm2_array_audit_begin(env->array, error);
	if (status != CM2_OK)
		return (status);
	skipper->auditing = true;
	return (CM2_OK);
}

/* Some executing core loops back. */
static bool
some_core_loops_back(const seq_skip_slot_t *slot)
{
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (seq_skip_covers(slot->executed, x) && loops_back(slot, x))
			return (true);
	}
	return (false);
}

/* Every executing core loops back. */
static bool
every_core_loops_back(const seq_skip_slot_t *slot)
{
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (seq_skip_covers(slot->executed, x) && !loops_back(slot, x))
			return (false);
	}
	return (true);
}

/* Executing core x's next address is at or below the one it ran. */
static bool
loops_back(const seq_skip_slot_t *slot, uint32_t x)
{
	return (slot->next_address[x] <= slot->address[x]);
}

/* The back-off entry of the skipper's head, or NULL. */
static seq_skip_backoff_t *
backoff_find(seq_skipper_t *skipper)
{
	seq_skip_backoff_t *entry;

	for (uint32_t i = 0; i < SEQ_SKIP_BACKOFF_HEADS; i++) {
		entry = &skipper->backoff[i];
		if (entry->cores == skipper->cores &&
		    bcmp(entry->head, skipper->head, sizeof(entry->head)) == 0)
			return (entry);
	}
	return (NULL);
}

/*
 * The head failed again: it waits 2^b loop-backs, b its consecutive
 * failures up to the limit. A head not yet remembered replaces the
 * oldest entry, which is forgotten.
 */
void
seq_skip_backoff_fail(seq_skipper_t *skipper)
{
	seq_skip_backoff_t *entry = backoff_find(skipper);

	if (entry == NULL) {
		entry = &skipper->backoff[skipper->backoff_oldest];
		skipper->backoff_oldest = (uint8_t)((skipper->backoff_oldest +
		    1) % SEQ_SKIP_BACKOFF_HEADS);
		bzero(entry, sizeof(*entry));
		entry->cores = skipper->cores;
		bcopy(skipper->head, entry->head, sizeof(entry->head));
	}
	if (entry->failures < SEQ_SKIP_BACKOFF_LIMIT)
		entry->failures++;
	entry->wait = UINT32_C(1) << entry->failures;
}

/* A summary made at the head resets its count of failures. */
static void
backoff_succeed(seq_skipper_t *skipper)
{
	seq_skip_backoff_t *entry = backoff_find(skipper);

	if (entry == NULL)
		return;
	entry->failures = 0;
	entry->wait = 0;
}

/*
 * The environment's comparison, one function per type of its list, each
 * named for its type so that a member of a new type has no comparison
 * until one is written. Each returns name, the member's, when the two
 * differ. Only a core's comparison has exemptions.
 */
static const char *
differs_seq_core_t(const seq_core_t *a, const seq_core_t *b,
    const seq_core_exempt_t *exempt, const char *name)
{
	return (seq_core_differs_exempt(a, b, exempt, NULL) ? name : NULL);
}

/*
 * A timing record and a route are compared as their bytes, which is
 * exact while every member is a byte: such a struct has alignment 1 and
 * so no padding, and its bools hold 0 or 1. A wider member fails the
 * build here rather than going uncompared.
 */
_Static_assert(_Alignof(cm2_timing_record_t) == 1,
    "cm2_timing_record_t has byte members only");
_Static_assert(_Alignof(cm2_nexus_route_t) == 1,
    "cm2_nexus_route_t has byte members only");

static const char *
differs_cm2_timing_record_t(const cm2_timing_record_t *a,
    const cm2_timing_record_t *b, const seq_core_exempt_t *exempt CM2_UNUSED,
    const char *name)
{
	return (bcmp(a, b, sizeof(*a)) != 0 ? name : NULL);
}

static const char *
differs_cm2_nexus_route_t(const cm2_nexus_route_t *a,
    const cm2_nexus_route_t *b, const seq_core_exempt_t *exempt CM2_UNUSED,
    const char *name)
{
	return (bcmp(a, b, sizeof(*a)) != 0 ? name : NULL);
}

static const char *
differs_uint64_t(const uint64_t *a, const uint64_t *b,
    const seq_core_exempt_t *exempt CM2_UNUSED, const char *name)
{
	return (*a != *b ? name : NULL);
}

void
seq_environment_capture(const seq_environment_view_t *view,
    seq_environment_t *environment)
{
#define CAPTURE_SCALAR(type, member)					\
	environment->member = *view->member;
#define CAPTURE_ARRAY(type, member, n)					\
	for (uint32_t i = 0; i < (n); i++)				\
		environment->member[i] = view->member[i];
	SEQ_SLOT_ENVIRONMENT(CAPTURE_SCALAR, CAPTURE_ARRAY)
#undef CAPTURE_ARRAY
#undef CAPTURE_SCALAR
}

const char *
seq_environment_matches(const seq_environment_t *before,
    const seq_environment_view_t *after,
    const seq_core_exempt_t exempt[CM2_ARRAY_MAX_SECTIONS])
{
	const char *differs;

#define MATCH_SCALAR(type, member)					\
	differs = differs_##type(&before->member, after->member, NULL,	\
	    #member);							\
	if (differs != NULL)						\
		return (differs);
#define MATCH_ARRAY(type, member, n)					\
	_Static_assert((n) <= CM2_ARRAY_MAX_SECTIONS,			\
	    "one exemption per element");				\
	for (uint32_t i = 0; i < (n); i++) {				\
		differs = differs_##type(&before->member[i],		\
		    &after->member[i], &exempt[i], #member);		\
		if (differs != NULL)					\
			return (differs);				\
	}
	SEQ_SLOT_ENVIRONMENT(MATCH_SCALAR, MATCH_ARRAY)
#undef MATCH_ARRAY
#undef MATCH_SCALAR
	return (NULL);
}

/*
 * The schema's comparison of the compared set, on a copy of b that takes
 * a's values of what exempt leaves out (design-state-schema.md 6.4). It
 * reads no parameter, which the assertion keeps true.
 */
_Static_assert(SEQ_CORE_CONTEXT_FREE, "seq_core's comparison reads no "
    "parameter");

bool
seq_core_differs_exempt(const seq_core_t *a, const seq_core_t *b,
    const seq_core_exempt_t *exempt, cm2_schema_difference_t *difference)
{
	seq_core_t copy = *b;

	if (exempt != NULL && exempt->reg >= 0) {
		if (exempt->reg >= SEQ_REGISTERS)
			cm2_fatal("register %d exempted of a file of %d",
			    exempt->reg, SEQ_REGISTERS);
		copy.reg[exempt->reg] = a->reg[exempt->reg];
	}
	if (exempt != NULL && exempt->pm_count)
		copy.pm_count = a->pm_count;
	return (seq_core_differs(a, &copy, NULL, CM2_SCHEMA_COMPARED,
	    difference));
}

/*
 * c1 is the result the last period's test read. The k-th further period
 * reads c1 + k * delta modulo 2^32 and repeats the observed one, which
 * read a result other than 0, while that is not 0: the first to exit is
 * k = -c1 * delta, at least 1, and the periods before it repeat. With c1
 * 0 the last period read 0 along the log, the outcome the observed one
 * did not take, and nothing repeats.
 */
uint64_t
seq_skip_repeats(seq_count_t count, uint32_t c1)
{
	uint32_t first_exit;

	if (c1 == 0)
		return (0);
	switch (count) {
	case SEQ_COUNT_UP:
		first_exit = UINT32_C(0) - c1;
		break;
	case SEQ_COUNT_DOWN:
		first_exit = c1;
		break;
	case SEQ_COUNT_NONE:
	default:
		cm2_fatal("the repeats of a counter that does not count");
	}
	return ((uint64_t)first_exit - 1);
}

uint64_t
seq_skip_status_repeats(seq_count_t count, uint32_t c1)
{
	const uint32_t sign = UINT32_C(0x80000000);

	if (c1 == 0)
		return (0);
	switch (count) {
	case SEQ_COUNT_UP:
		/* Up to 2^31 - 1 below the sign bit, else up to 2^32 - 1. */
		return (c1 < sign ? (uint64_t)(sign - 1 - c1) :
		    (uint64_t)(UINT32_MAX - c1));
	case SEQ_COUNT_DOWN:
		/*
		 * Down to 2^31 at or above the sign bit, else down to 1; none
		 * from 2^32 - 1, whose count from 0 alone cleared the carry.
		 */
		if (c1 == UINT32_MAX)
			return (0);
		return (c1 >= sign ? (uint64_t)(c1 - sign) :
		    (uint64_t)(c1 - 1));
	case SEQ_COUNT_NONE:
	default:
		cm2_fatal("the status repeats of a counter that does not "
		    "count");
	}
}

/*
 * An entry point (seq_enter()): any failure of the body fails the
 * sequencer for good, so a skip applied part way is never built on.
 */
cm2_status_t
seq_skip_apply(seq_t *seq, const seq_env_t *env, uint64_t limit_tick,
    seq_skip_result_t *result, cm2_error_t *error)
{
	cm2_status_t status;

	bzero(result, sizeof(*result));
	status = seq_enter(seq, SEQ_ENTRY_RUN, error);
	if (status != CM2_OK)
		return (status);
	if (seq_skipper(seq)->phase == SEQ_SKIP_ACTIVE)
		status = seq_skip_active_apply(seq, env, limit_tick, result,
		    error);
	else
		status = apply_summary(seq, env, limit_tick, result, error);
	return (seq_leave(seq, status, error));
}

/*
 * Apply the summary at its head: time up to the allowed periods through
 * the cost model's period advance, which may allow fewer, or none, before
 * limit_tick; draw their microcycles; issue their bundles through the
 * array's periodic repeat; shift the error marks as stepped slots would,
 * with the clear marks of idle bundles; and install the counting
 * registers and monitor counts in the skip's batch, keyed by the start
 * of the first slot skipped.
 */
static cm2_status_t
apply_summary(seq_t *seq, const seq_env_t *env, uint64_t limit_tick,
    seq_skip_result_t *result, cm2_error_t *error)
{
	seq_skipper_t *skipper = seq_skipper(seq);
	const seq_summary_t *summary = &skipper->summary;
	seq_core_t registers[CM2_ARRAY_MAX_SECTIONS];
	cm2_timing_events_t events;
	cm2_array_issued_t issued;
	seq_environment_view_t view;
	cm2_status_t status;
	uint64_t allowed, applied, first_start, slots;

	if (seq_stop_record(seq) != NULL ||
	    cm2_array_run_state(env->array) != CM2_ARRAY_RUNNING)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a skip after the run stopped"));
	seq_environment_view(seq, env->timing->pending, env->route, &view);
	if (skipper->phase != SEQ_SKIP_SUMMARIZED || summary->position != 0 ||
	    *view.host_generation != skipper->host_generation ||
	    !still_repeats(skipper, &view))
		return (CM2_OK);
	allowed = periods_allowed(seq, env, skipper);
	if (allowed == 0)
		return (CM2_OK);

	first_start = env->timing->next_start_tick;
	applied = cm2_timing_advance_periods(env->profile,
	    seq_params_of(seq)->clock_hz, env->timing, skipper->cores,
	    summary->timing, summary->period, allowed, limit_tick, &events);
	if (applied == 0)
		return (CM2_OK);
	slots = applied * summary->period;
	status = cm2_budget_charge(env->budget, CM2_RESOURCE_MICROCYCLES, slots,
	    error);
	if (status != CM2_OK)
		cm2_fatal("the microcycles of %llu skipped slots could not be "
		    "charged", (unsigned long long)slots);

	status = cm2_array_repeat(env->array, summary->bundles,
	    summary->period, applied, &issued, error);
	if (status != CM2_OK)
		return (status);
	/*
	 * may_stop is not checked: strict mode marks every bundle may_stop,
	 * idle ones included, though an idle bundle declares no stop. A stop
	 * would leave the array not running.
	 */
	if (issued.run != CM2_ARRAY_RUNNING || !issued.idle ||
	    issued.may_raise_error)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a skipped period's bundles were not idle at cycle %llu",
		    (unsigned long long)cm2_array_next_cycle(env->array)));
	/*
	 * Every issuer of a bundle shifts the error marks of the sections it
	 * clocks. At a head the running cores' marks are clear already: each
	 * slot of the observed period inspected and found no line, or had no
	 * mark, and idle bundles are unmarked. So these shifts change no
	 * value; they keep the rule. Three clear marks leave none, so no
	 * more shifts are needed.
	 */
	for (uint64_t i = 0; i < slots && i < CM2_ARRAY_ERROR_LATENCY; i++)
		seq_error_marks_shift(seq, skipper->cores, false);

	advanced_registers(seq, skipper, applied, &events, registers);
	status = seq_skip_batch(seq, env, first_start, skipper->cores,
	    registers, error);
	if (status != CM2_OK)
		return (status);
	result->periods = applied;
	result->slots = slots;
	return (CM2_OK);
}

/*
 * The head re-check: whether the periods the count allows repeat the
 * observed one. The environment must be the head's but for the counting
 * registers and the monitors' counts, and no tested count may have read
 * 0 in the observed period. The lifetime keeps the addresses, the
 * effects and the host generation as the log holds them, but a stepped
 * period can follow the log while acting differently, when a test whose
 * two outcomes reach the same next address changes outcome (a CJS that
 * pushes only while the count is not zero); comparing the environment
 * again catches what such a period changed. A period whose tested count
 * read 0 shows nothing about the next ones: they read c1 + k * delta,
 * which is not 0 for any k below 2^32, the outcome it never ran.
 */
static bool
still_repeats(const seq_skipper_t *skipper, const seq_environment_view_t *view)
{
	const seq_counter_t *counter = skipper->summary.counter;
	seq_core_exempt_t exempt[CM2_ARRAY_MAX_SECTIONS];

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (seq_skip_covers(skipper->cores, x) &&
		    counter[x].count != SEQ_COUNT_NONE && counter[x].tested &&
		    counter[x].read_zero)
			return (false);
	}
	counter_exemptions(skipper->cores, counter, exempt);
	return (seq_environment_matches(&skipper->head_environment, view,
	    exempt) == NULL);
}

/*
 * The periods that may be skipped: the least K_c of the tested counters,
 * the least K_last of the counters whose counting word ends the period,
 * tested or not (last_count_repeats()), since the status their last
 * result latches outlives the skip; and no more than the microcycles
 * left before the budget's limit and the cycles left before the array's
 * limit allow, so that a skip never passes the slot at which stepping
 * would stop or fail.
 */
static uint64_t
periods_allowed(seq_t *seq, const seq_env_t *env, const seq_skipper_t *skipper)
{
	const seq_summary_t *summary = &skipper->summary;
	const seq_counter_t *counter;
	uint64_t allowed = UINT64_MAX, cycles_left, microcycles_left;

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		counter = &summary->counter[x];
		if (!seq_skip_covers(skipper->cores, x))
			continue;
		if (counter->tested)
			allowed = least(allowed, seq_skip_repeats(
			    counter->count, seq_core(seq, x)->reg[counter->reg]));
		if (counter->last)
			allowed = least(allowed,
			    last_count_repeats(seq, skipper, x));
	}
	microcycles_left = cm2_budget_available(env->budget,
	    CM2_RESOURCE_MICROCYCLES);
	allowed = least(allowed, microcycles_left / summary->period);
	cycles_left = CM2_ARRAY_CYCLE_LIMIT - 1 -
	    cm2_array_next_cycle(env->array);
	allowed = least(allowed, cycles_left / summary->period);
	return (allowed);
}

/*
 * The end-point check below decides every status bit of the counting
 * form only because each is either independent of the counted value
 * (ram0, ram31, ram_ends_valid, carry_from_logic: the form neither
 * shifts nor runs a logic function) or changes at most once along the
 * counts seq_skip_status_repeats() allows (zero, negative, carry). A
 * new status field must be judged against that before this count is
 * raised.
 */
_Static_assert(SEQ_ALU_STATUS_FIELD_COUNT == 7,
    "each status field is judged for last_count_repeats()");

/*
 * K_last for core x, whose counting word ends the period: the periods
 * seq_skip_status_repeats() allows from the register's value c1, if the
 * first and the last of their counts, computed through the ALU itself,
 * yield their results and latch the status the core holds, the head's
 * (still_repeats()), else none. Each status bit is constant along the
 * counts or changes at most once (the assertion above), so the two end
 * points decide every count between them. Checked before the skip
 * changes anything, a mismatch is a refusal.
 */
static uint64_t
last_count_repeats(seq_t *seq, const seq_skipper_t *skipper, uint32_t x)
{
	const seq_counter_t *counter = &skipper->summary.counter[x];
	const seq_core_t *core = seq_core(seq, x);
	const microword_t *w;
	microword_t scratch;
	uint64_t repeats;

	repeats = seq_skip_status_repeats(counter->count,
	    core->reg[counter->reg]);
	if (repeats == 0)
		return (0);
	w = seq_skip_period_word(seq, skipper,
	    (uint32_t)skipper->summary.period - 1, x, &scratch);
	if (!count_keeps_status(seq, w, counter, core, 1) ||
	    !count_keeps_status(seq, w, counter, core, repeats))
		return (0);
	return (repeats);
}

/*
 * Whether the k-th further count of core's counter (k >= 1) by its
 * counting word w, run through the ALU from the register's value after
 * k - 1 counts, yields c1 + k * delta and latches the status the core
 * holds now, in the compared schema.
 */
static bool
count_keeps_status(seq_t *seq, const microword_t *w,
    const seq_counter_t *counter, const seq_core_t *core, uint64_t k)
{
	uint32_t before_steps = (uint32_t)(k - 1);	/* modulo 2^32 */
	uint32_t steps = (uint32_t)k;			/* modulo 2^32 */
	seq_alu_out_t out;
	seq_core_t before;
	uint32_t expected;

	before = *core;
	if (counter->count == SEQ_COUNT_UP) {
		before.reg[counter->reg] += before_steps;
		expected = core->reg[counter->reg] + steps;
	} else {
		before.reg[counter->reg] -= before_steps;
		expected = core->reg[counter->reg] - steps;
	}
	seq_alu(w, &before, 0, &out);
	return (out.reg_value == expected &&
	    !seq_alu_status_differs(&out.status, &core->status,
	    seq_params_of(seq), CM2_SCHEMA_COMPARED, NULL));
}

/*
 * Each covered core after the skipped periods: its counting register
 * advanced by the periods, modulo 2^32, and its monitor's count by
 * seq_pm_advance() over their events, which over slots of one mode with
 * no one-slot count sums what stepping sums slot by slot.
 */
static void
advanced_registers(seq_t *seq, const seq_skipper_t *skipper, uint64_t periods,
    const cm2_timing_events_t *events,
    seq_core_t registers[CM2_ARRAY_MAX_SECTIONS])
{
	const seq_counter_t *counter;
	uint32_t steps = (uint32_t)periods;	/* modulo 2^32 */

	bzero(registers, CM2_ARRAY_MAX_SECTIONS * sizeof(*registers));
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (!seq_skip_covers(skipper->cores, x))
			continue;
		counter = &skipper->summary.counter[x];
		registers[x] = *seq_core(seq, x);
		if (counter->count == SEQ_COUNT_UP)
			registers[x].reg[counter->reg] += steps;
		else if (counter->count == SEQ_COUNT_DOWN)
			registers[x].reg[counter->reg] -= steps;
		registers[x].pm_count = seq_pm_advance(seq_core(seq, x), events,
		    x);
	}
}

static uint64_t
least(uint64_t a, uint64_t b)
{
	return (a < b ? a : b);
}

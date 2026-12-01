/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Active skipping: further periods of a loop whose bundles are active
 * but leave the array as they find it, applied without stepping them,
 * with the results stepping gives. It is the fast path seq-active-skip,
 * whose reference is stepping every slot.
 *
 * The skipper's log (seq_skip.c) runs one period under the array's
 * audit. A period becomes an active summary when its slots had no effect
 * but their bundles and samples, none an error sample; the environment
 * after it equals the head's but for at most one register of each core's
 * register file, the core's varying register, and the monitors' counts;
 * no word uses the monitor; and the audit found its bundles quiet.
 *
 * Each further period is then evaluated slot by slot from the log. A
 * slot in which some core's word reads that core's varying register, or
 * some core's MADDR lines differ from the observed ones, is computed
 * again by seq_compute(), the reference computation, in the logged
 * environment with the current varying registers and lines written in,
 * and everything it produces must equal what the observed slot produced
 * but the varying register, the lines and its record's lines; a record
 * whose lines differ must reach a row the array's row match accepts.
 * Every other slot reads what the observed slot read and so computes
 * what it computed: a slot's computation reads only the environment, the
 * memories and its samples; the memories hold still while the summary
 * lives, the samples are the observed ones because every earlier bundle
 * is an observed bundle or a matched copy, and the environment differs
 * only in members such a slot does not read. A slot writes the register
 * file only at microword_written_register(), which the microword
 * generator requires its read set to hold, so a slot taken from the log
 * leaves every varying register as it found it.
 *
 * The periods that pass are applied as idle skipping applies its
 * periods: their time through the cost model's period advance, their
 * bundles through the array's quiet repeat, their monitor counts through
 * seq_pm_advance(), the varying registers through the skip's batch.
 *
 * A summary is applied only in the advance in which its log ended, only
 * while the host generation is the log's and only while the array's
 * token for the audited window is valid; it ends at its application or
 * at the next stepped slot. Every application that applies a period
 * opens a log at the head at once, so the next summary is made from the
 * period that follows.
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

/* The eligibility clauses that refuse a period, as the result names them. */
static const char REFUSED_TWO_REGISTERS[] =
    "environment: two registers of one core changed";
static const char REFUSED_ENVIRONMENT[] =
    "environment: a member besides the varying register and the "
    "monitor's count changed";
static const char REFUSED_MONITOR[] =
    "performance monitor: a word of the period uses it";

/* The checks an application makes, as the result names them. */
static const char REFUSED_ADVANCE[] =
    "advance: the summary was made in another advance";
static const char REFUSED_HOST[] =
    "host: a host operation took place since the log";
static const char REFUSED_TOKEN[] =
    "array: the audited window's token is not valid";

/* The comparisons of the evaluation, as the result names them. */
static const char REFUSED_SAMPLES[] =
    "evaluation: a computed slot needs other samples";
static const char REFUSED_CORE[] =
    "evaluation: a computed slot leaves its core otherwise";
static const char REFUSED_EFFECTS[] =
    "evaluation: a computed slot has other effects";
static const char REFUSED_ROW[] =
    "evaluation: a record's row does not match the observed one";
static const char REFUSED_END_LINES[] =
    "evaluation: the period ends with other MADDR lines";

/*
 * What the evaluation carries from period to period: each covered core's
 * varying register value and MADDR lines, the head's committed values at
 * first; the slots of the current period computed again; and why and
 * where a period failed.
 */
typedef struct evaluation {
	uint32_t	value[CM2_ARRAY_MAX_SECTIONS];
	uint32_t	lines[CM2_ARRAY_MAX_SECTIONS];
	uint32_t	computed;
	const char	*refused;
	uint32_t	refused_slot;
} evaluation_t;

static const char *find_varying(const seq_skipper_t *skipper,
		    const seq_environment_view_t *view,
		    int8_t reg[CM2_ARRAY_MAX_SECTIONS]);
static void	note_readers(seq_t *seq, const seq_skipper_t *skipper,
		    seq_active_t *active);
static uint64_t	periods_to_evaluate(const seq_env_t *env,
		    const seq_skipper_t *skipper, const seq_active_t *active,
		    uint64_t limit_tick);
static bool	evaluate_period(seq_t *seq, const seq_env_t *env,
		    seq_skipper_t *skipper, seq_active_t *active, uint64_t i,
		    evaluation_t *state);
static bool	slot_computed(const seq_skipper_t *skipper,
		    const seq_active_t *active, uint32_t j,
		    const evaluation_t *state);
static bool	compute_slot(seq_t *seq, const seq_env_t *env,
		    const seq_skipper_t *skipper, seq_active_t *active,
		    uint64_t i, uint32_t j, evaluation_t *state);
static cm2_status_t install_periods(seq_t *seq, const seq_env_t *env,
		    const seq_skipper_t *skipper, const seq_active_t *active,
		    uint64_t periods, uint64_t first_start,
		    const cm2_timing_events_t *events, cm2_error_t *error);
static void	end_summary(seq_skipper_t *skipper, seq_skip_result_t *result,
		    const char *refused);

bool
seq_effects_equal_but_lines(const seq_effects_t *a, const seq_effects_t *b)
{
	cm2_section_record_t record = a->record;

	/* The MADDR lines are exempt: the row match judges them. */
	record.fields.maddr = b->record.fields.maddr;
	return (a->kinds == b->kinds &&
	    cm2_section_record_equal(&record, &b->record) &&
	    cm2_timing_record_equal(&a->timing, &b->timing) &&
	    seq_lines_equal(&a->lines, &b->lines));
}

/*
 * Keep what the evaluation reads of logged slot j: the environment the
 * slot's commit left, each covered core's effects record and samples,
 * and the bundle's may_raise_error mark.
 */
void
seq_skip_active_log(seq_t *seq, const seq_env_t *env,
    const seq_skip_slot_t *slot, uint32_t j)
{
	seq_active_slot_t *logged = &seq_skip_active(seq)->slot[j];
	seq_environment_view_t view;

	seq_environment_view(seq, env->timing->pending, env->route, &view);
	seq_environment_capture(&view, &logged->after);
	bzero(logged->effects, sizeof(logged->effects));
	bzero(logged->samples, sizeof(logged->samples));
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (!seq_skip_covers(slot->executed, x))
			continue;
		logged->effects[x] = *slot->effects[x];
		logged->samples[x] = *slot->samples[x];
	}
	logged->may_raise_error = slot->may_raise_error;
}

/*
 * The eligibility of an active summary, in the order of its clauses (the
 * effects, and the audit's refusals at each commit, were checked while
 * logging): the environment returned to the head's but for one varying
 * register per core and the monitors' counts; no word uses the monitor;
 * the audit's comparisons at the window's end found it quiet. The audit
 * opened where the log started and closed where it ended, so a window
 * that does not cover the log's slots is a bug.
 */
cm2_status_t
seq_skip_active_summarize(seq_t *seq, const seq_env_t *env,
    seq_skipper_t *skipper, const cm2_array_audit_t *audit,
    const char **refused, cm2_error_t *error)
{
	seq_active_t *active = seq_skip_active(seq);
	uint32_t p = skipper->summary.period;
	seq_core_exempt_t exempt[CM2_ARRAY_MAX_SECTIONS];
	seq_environment_view_t view;
	int8_t reg[CM2_ARRAY_MAX_SECTIONS];

	*refused = NULL;
	if (audit->first_cycle != skipper->log_cycle || audit->bundles != p)
		return (cm2_error_set(error, CM2_ERR_INTERNAL, "the audited "
		    "window of %u bundles from cycle %llu does not cover the "
		    "logged period of %u slots from cycle %llu", audit->bundles,
		    (unsigned long long)audit->first_cycle, p,
		    (unsigned long long)skipper->log_cycle));

	seq_environment_view(seq, env->timing->pending, env->route, &view);
	*refused = find_varying(skipper, &view, reg);
	if (*refused != NULL)
		return (CM2_OK);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		exempt[x].reg = reg[x];
		exempt[x].pm_count = seq_skip_covers(skipper->cores, x);
	}
	if (seq_environment_matches(&skipper->head_environment, &view,
	    exempt) != NULL) {
		*refused = REFUSED_ENVIRONMENT;
		return (CM2_OK);
	}
	if (seq_skip_period_uses_monitor(seq, skipper)) {
		*refused = REFUSED_MONITOR;
		return (CM2_OK);
	}
	if (!audit->quiet) {
		*refused = audit->refusal;
		return (CM2_OK);
	}

	/* The observed lines before each slot pick the slots computed. */
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		active->reg[x] = reg[x];
		active->maddr[0][x] =
		    skipper->head_environment.core[x].maddr_lines;
		for (uint32_t j = 0; j < p; j++)
			active->maddr[j + 1][x] =
			    active->slot[j].after.core[x].maddr_lines;
	}
	note_readers(seq, skipper, active);
	active->period_ticks = env->timing->next_start_tick -
	    skipper->log_tick;
	active->host_generation = *view.host_generation;
	active->advance = env->advance;
	active->token = audit->token;
	skipper->summary.position = 0;
	skipper->phase = SEQ_SKIP_ACTIVE;
	return (CM2_OK);
}

/*
 * Each covered core's varying register: the one register of its file
 * that differs from the head's, of any amount, or -1 for none.
 */
static const char *
find_varying(const seq_skipper_t *skipper, const seq_environment_view_t *view,
    int8_t reg[CM2_ARRAY_MAX_SECTIONS])
{
	const seq_environment_t *head = &skipper->head_environment;

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		reg[x] = -1;
		if (!seq_skip_covers(skipper->cores, x))
			continue;
		for (int r = 0; r < SEQ_REGISTERS; r++) {
			if (head->core[x].reg[r] == view->core[x].reg[r])
				continue;
			if (reg[x] >= 0)
				return (REFUSED_TWO_REGISTERS);
			reg[x] = (int8_t)r;
		}
	}
	return (NULL);
}

/* reads[j] bit x: core x's word in slot j reads its varying register. */
static void
note_readers(seq_t *seq, const seq_skipper_t *skipper, seq_active_t *active)
{
	const microword_t *w;
	microword_reads_t reads;
	microword_t scratch;

	for (uint32_t j = 0; j < skipper->summary.period; j++) {
		active->reads[j] = 0;
		for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
			if (!seq_skip_covers(skipper->cores, x) ||
			    active->reg[x] < 0)
				continue;
			w = seq_skip_period_word(seq, skipper, j, x, &scratch);
			microword_reads(w, &reads);
			if ((reads.registers >> active->reg[x] & 1) != 0)
				active->reads[j] |= UINT32_C(1) << x;
		}
	}
}

/*
 * Apply the active summary at the head: check that it is the current
 * advance's, that no host operation took place and that the array's
 * token is valid; evaluate up to the periods the budget, the cycle
 * limit, the chunk and the time allow; time those that passed through
 * the cost model, which may take fewer; and apply them. Any refusal
 * before the cost model advances changes nothing.
 */
cm2_status_t
seq_skip_active_apply(seq_t *seq, const seq_env_t *env, uint64_t limit_tick,
    seq_skip_result_t *result, cm2_error_t *error)
{
	seq_skipper_t *skipper = seq_skipper(seq);
	seq_active_t *active = seq_skip_active(seq);
	uint32_t p = skipper->summary.period;
	uint32_t computed[SEQ_ACTIVE_CHUNK];
	cm2_timing_events_t events;
	evaluation_t state;
	uint64_t bound, passed, applied, first_start;
	cm2_status_t status;

	result->active = true;
	if (seq_stop_record(seq) != NULL ||
	    cm2_array_run_state(env->array) != CM2_ARRAY_RUNNING)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a skip after the run stopped"));
	if (active->advance != env->advance) {
		end_summary(skipper, result, REFUSED_ADVANCE);
		return (CM2_OK);
	}
	if (seq_host_generation(seq) != active->host_generation) {
		end_summary(skipper, result, REFUSED_HOST);
		return (CM2_OK);
	}
	if (!cm2_array_quiet_valid(env->array, &active->token)) {
		end_summary(skipper, result, REFUSED_TOKEN);
		return (CM2_OK);
	}
	first_start = env->timing->next_start_tick;
	if (limit_tick <= first_start)
		return (CM2_OK);

	bzero(&state, sizeof(state));
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (!seq_skip_covers(skipper->cores, x))
			continue;
		if (active->reg[x] >= 0)
			state.value[x] = seq_core(seq, x)->reg[active->reg[x]];
		state.lines[x] = seq_core(seq, x)->maddr_lines;
	}
	bound = periods_to_evaluate(env, skipper, active, limit_tick);
	for (passed = 0; passed < bound; passed++) {
		if (!evaluate_period(seq, env, skipper, active, passed, &state))
			break;
		computed[passed] = state.computed;
	}
	if (passed == 0) {
		end_summary(skipper, result, state.refused);
		result->refused_slot = state.refused_slot;
		if (state.refused != NULL)
			seq_skip_backoff_fail(skipper);
		return (CM2_OK);
	}

	applied = cm2_timing_advance_periods(env->profile,
	    seq_params_of(seq)->clock_hz, env->timing, skipper->cores,
	    (const cm2_timing_record_t (*)[CM2_ARRAY_MAX_SECTIONS])
	    skipper->summary.timing, p, passed, limit_tick, &events);
	if (applied == 0) {
		end_summary(skipper, result, NULL);
		return (CM2_OK);
	}
	status = install_periods(seq, env, skipper, active, applied,
	    first_start, &events, error);
	if (status != CM2_OK)
		return (status);
	result->periods = applied;
	result->slots = applied * p;
	for (uint64_t i = 0; i < applied; i++)
		result->computed += computed[i];
	if (applied == passed && passed < bound) {
		result->refused = state.refused;
		result->refused_slot = state.refused_slot;
	}
	skipper->phase = SEQ_SKIP_WATCHING;
	return (seq_skip_open_log(seq, env, skipper, error));
}

/*
 * The periods to evaluate: no more than the microcycles left and the
 * array's cycles left allow, so that a skip never passes the slot at
 * which stepping would stop or fail; no more than SEQ_ACTIVE_CHUNK; and
 * about as many as the time to limit_tick holds, rounded up, and one
 * more, since the cost model takes only those that begin before it.
 */
static uint64_t
periods_to_evaluate(const seq_env_t *env, const seq_skipper_t *skipper,
    const seq_active_t *active, uint64_t limit_tick)
{
	uint64_t p = skipper->summary.period;
	uint64_t span = limit_tick - env->timing->next_start_tick;
	uint64_t bound = SEQ_ACTIVE_CHUNK, by_time;

	if (active->period_ticks == 0)
		cm2_fatal("an observed period of no ticks");
	by_time = span / active->period_ticks;
	if (by_time < SEQ_ACTIVE_CHUNK)
		by_time += (span % active->period_ticks != 0 ? 1 : 0) + 1;
	if (by_time < bound)
		bound = by_time;
	if (cm2_budget_available(env->budget, CM2_RESOURCE_MICROCYCLES) / p <
	    bound)
		bound = cm2_budget_available(env->budget,
		    CM2_RESOURCE_MICROCYCLES) / p;
	if ((CM2_ARRAY_CYCLE_LIMIT - 1 - cm2_array_next_cycle(env->array)) / p <
	    bound)
		bound = (CM2_ARRAY_CYCLE_LIMIT - 1 -
		    cm2_array_next_cycle(env->array)) / p;
	return (bound);
}

/*
 * Evaluate further period i from the log, slot by slot: a slot that no
 * core's varying register or lines reach is the observed slot; any other
 * is computed again (compute_slot()). The period repeats when every slot
 * passed and every core ends with the lines it had at the head; its
 * varying registers and record lines are kept for the application.
 */
static bool
evaluate_period(seq_t *seq, const seq_env_t *env, seq_skipper_t *skipper,
    seq_active_t *active, uint64_t i, evaluation_t *state)
{
	uint32_t p = skipper->summary.period;

	state->computed = 0;
	for (uint32_t j = 0; j < p; j++) {
		if (slot_computed(skipper, active, j, state)) {
			state->computed++;
			if (!compute_slot(seq, env, skipper, active, i, j,
			    state))
				return (false);
			continue;
		}
		for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
			if (!seq_skip_covers(skipper->cores, x))
				continue;
			state->lines[x] = active->maddr[j + 1][x];
			active->lines[i][j][x] =
			    active->slot[j].effects[x].record.fields.maddr;
		}
	}
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (!seq_skip_covers(skipper->cores, x))
			continue;
		if (state->lines[x] != active->maddr[0][x]) {
			state->refused = REFUSED_END_LINES;
			state->refused_slot = p - 1;
			return (false);
		}
		active->value[i][x] = state->value[x];
	}
	return (true);
}

/*
 * Whether slot j is computed again: some covered core's word in it reads
 * that core's varying register, or some covered core's current lines
 * differ from the lines it had before the observed slot.
 */
static bool
slot_computed(const seq_skipper_t *skipper, const seq_active_t *active,
    uint32_t j, const evaluation_t *state)
{
	if (active->reads[j] != 0)
		return (true);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (seq_skip_covers(skipper->cores, x) &&
		    state->lines[x] != active->maddr[j][x])
			return (true);
	}
	return (false);
}

/*
 * Compute slot j of period i again, in every covered core. The logged
 * environment before the slot, with the current varying registers and
 * lines written into the working copy of its cores, is the one stepping
 * would present. Each core must need the observed samples there; the core its
 * delta leaves must equal the one the observed slot left but for the
 * varying register, the lines and the monitor's count; its effects must
 * be the observed ones but for the record's lines; and a record whose
 * lines differ must reach a row the array's row match accepts. The log
 * is read, never written.
 */
static bool
compute_slot(seq_t *seq, const seq_env_t *env, const seq_skipper_t *skipper,
    seq_active_t *active, uint64_t i, uint32_t j, evaluation_t *state)
{
	const seq_environment_t *before = j == 0 ?
	    &skipper->head_environment : &active->slot[j - 1].after;
	const seq_active_slot_t *observed = &active->slot[j];
	const seq_core_exempt_t monitor_exempt = { .reg = -1,
	    .pm_count = true };
	cm2_fastpath_set_t fastpaths = seq_params_of(seq)->fastpaths;
	seq_core_t *cores = active->working;
	seq_environment_view_t view = {
		.core = cores,
		.pending = before->pending,
		.route = &before->route,
		.host_generation = &before->host_generation,
	};

	bcopy(before->core, cores, seq_params_of(seq)->cores *
	    sizeof(cores[0]));
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (!seq_skip_covers(skipper->cores, x))
			continue;
		if (active->reg[x] >= 0)
			cores[x].reg[active->reg[x]] = state->value[x];
		cores[x].maddr_lines = state->lines[x];
	}
	state->refused_slot = j;
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		uint32_t observed_lines =
		    observed->effects[x].record.fields.maddr;
		seq_memories_view_t mem;
		const microword_t *w;
		microword_t scratch;
		seq_core_t expected;
		seq_delta_t delta;
		seq_effects_t fx;
		bool own_idle;

		if (!seq_skip_covers(skipper->cores, x))
			continue;
		seq_memories_view(seq, x, &mem);
		w = seq_fetch(&mem, (uint16_t)skipper->summary.address[j][x],
		    fastpaths, &scratch);
		if (seq_samples_needed(&view, x, w) !=
		    observed->samples[x].taken) {
			state->refused = REFUSED_SAMPLES;
			return (false);
		}
		own_idle = seq_own_idle(env->array, &cores[x], w);
		seq_compute(&view, x, &mem, w, own_idle, &observed->samples[x],
		    &delta, &fx);

		expected = observed->after.core[x];
		if (active->reg[x] >= 0)
			expected.reg[active->reg[x]] =
			    delta.next.reg[active->reg[x]];
		expected.maddr_lines = delta.next.maddr_lines;
		if (seq_core_differs_exempt(&expected, &delta.next,
		    &monitor_exempt, NULL)) {
			state->refused = REFUSED_CORE;
			return (false);
		}
		if (!seq_effects_equal_but_lines(&fx, &observed->effects[x])) {
			state->refused = REFUSED_EFFECTS;
			return (false);
		}
		if (fx.record.fields.maddr != observed_lines &&
		    !cm2_array_quiet_row_matches(env->array, &active->token, j,
		    x, fx.record.fields.maddr)) {
			state->refused = REFUSED_ROW;
			return (false);
		}
		active->lines[i][j][x] = fx.record.fields.maddr;
		if (active->reg[x] >= 0)
			state->value[x] = delta.next.reg[active->reg[x]];
		state->lines[x] = delta.next.maddr_lines;
	}
	return (true);
}

/*
 * Apply periods passed periods: draw their microcycles; give their
 * bundles to the array's quiet repeat, each period's record lines with
 * it; enter into the covered sections' error marks the logged marks of
 * the last three bundles applied, oldest first, as their issue would;
 * and install each covered core's varying register at its value after
 * the last period and its monitor count advanced over the events, keyed
 * by the first skipped slot's start. The cost model has advanced, so a
 * failure here fails the sequencer.
 */
static cm2_status_t
install_periods(seq_t *seq, const seq_env_t *env,
    const seq_skipper_t *skipper, const seq_active_t *active,
    uint64_t periods, uint64_t first_start, const cm2_timing_events_t *events,
    cm2_error_t *error)
{
	uint32_t p = skipper->summary.period;
	uint64_t slots = periods * p;
	seq_core_t registers[CM2_ARRAY_MAX_SECTIONS];
	cm2_array_issued_t issued;
	cm2_status_t status;

	status = cm2_budget_charge(env->budget, CM2_RESOURCE_MICROCYCLES, slots,
	    error);
	if (status != CM2_OK)
		cm2_fatal("the microcycles of %llu skipped slots could not be "
		    "charged", (unsigned long long)slots);
	status = cm2_array_quiet_repeat(env->array, &active->token, periods,
	    (const uint32_t (*)[CM2_ARRAY_PERIOD_MAX][CM2_ARRAY_MAX_SECTIONS])
	    active->lines, &issued, error);
	if (status != CM2_OK)
		return (status);
	if (issued.run != CM2_ARRAY_RUNNING)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "a quiet repeat left the array not running at cycle %llu",
		    (unsigned long long)cm2_array_next_cycle(env->array)));

	for (uint64_t b = slots - (slots < CM2_ARRAY_ERROR_LATENCY ? slots :
	    CM2_ARRAY_ERROR_LATENCY); b < slots; b++)
		seq_error_marks_shift(seq, skipper->cores,
		    active->slot[b % p].may_raise_error);

	bzero(registers, sizeof(registers));
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if (!seq_skip_covers(skipper->cores, x))
			continue;
		registers[x] = *seq_core(seq, x);
		if (active->reg[x] >= 0)
			registers[x].reg[active->reg[x]] =
			    active->value[periods - 1][x];
		registers[x].pm_count = seq_pm_advance(seq_core(seq, x), events,
		    x);
	}
	return (seq_skip_batch(seq, env, first_start, skipper->cores,
	    registers, error));
}

/* The summary ends, applied or refused; the skipper watches again. */
static void
end_summary(seq_skipper_t *skipper, seq_skip_result_t *result,
    const char *refused)
{
	skipper->phase = SEQ_SKIP_WATCHING;
	result->refused = refused;
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Loops for the idle-skipping tests (see seq_loops.h).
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

#include "array/array_impl.h"
#include "core/schema.h"
#include "core/timing_impl.h"
#include "core/timing_state_gen.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_skip.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/seq_fixture.h"
#include "support/seq_form.h"
#include "support/seq_loops.h"
#include "support/seq_rig.h"

#define FIELD		SEQ_LOOPS_FIELD
#define DIGEST_SEED	UINT64_C(0xcbf29ce484222325)	/* FNV-1a's basis */
#define DIGEST_PRIME	UINT64_C(0x100000001b3)

/* The random program's layout: the loop, its exit and the outer code. */
#define LOOP_HEAD	0x100
#define LOOP_EXIT	0x180
#define OUTER		0x200
/* The registers the random loops count in. */
#define COUNTING_REG	37
#define SECOND_REG	38
/* The quiet loop's longest run of passes and the row its STORE writes. */
#define QUIET_PASSES_MAX	2000
#define QUIET_FIXED_ROW		0x173

static void	observe_core_slot(void *self, uint32_t core,
		    const seq_samples_t *samples, const seq_delta_t *delta,
		    const seq_effects_t *fx);
static void	fold(uint64_t *digest, const void *bytes, size_t size);
static void	fold_samples(uint64_t *digest, const seq_samples_t *samples);
static void	fold_core(uint64_t *digest, const seq_core_t *core);
static void	fold_sink(void *self, const uint8_t *bytes, size_t length);
static void	fold_effects(uint64_t *digest, const seq_effects_t *fx);
static void	fold_stop(uint64_t *digest, const cm2_seq_stop_t *stop);
static void	tally_seen(seq_loops_tally_t *tally, const char *note,
		    uint32_t slot);
static void	tally_slot(seq_loops_tally_t *tally,
		    const seq_slot_result_t *result);
static void	require_ok(cm2_status_t status, const cm2_error_t *error,
		    const char *caller);
static uint64_t	array_digest(const cm2_array_t *array);
static bool	digest_element(void *self, const cm2_array_item_t *item,
		    uint64_t value);
static const char *sequencer_differs(const seq_rig_t *a, const seq_rig_t *b);

void
seq_loops_word(cm2_microword_t *raw, const seq_field_value_t *fields,
    size_t count)
{
	seq_field_value_t all[4 + SEQ_LOOPS_FIELDS_MAX] = {
		FIELD(SEQ_I, MICROWORD_SEQ_I_CONT),
		FIELD(BOUND_CHK, MICROWORD_BOUND_CHK_NO_BOUNDS),
		FIELD(LIT_VERT, MICROWORD_LIT_VERT_NA),
		FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	};

	if (count > SEQ_LOOPS_FIELDS_MAX) {
		fprintf(stderr, "seq_loops_word: %zu fields\n", count);
		abort();
	}
	memcpy(all + 4, fields, count * sizeof(*fields));
	seq_word_build(raw, all, 4 + count);
}

void
seq_loops_put(seq_loops_program_t *program, uint32_t core, uint16_t address,
    const seq_field_value_t *fields, size_t count)
{
	seq_loops_word_t *word;

	if (program->count == SEQ_LOOPS_PROGRAM_WORDS) {
		fprintf(stderr, "seq_loops_put: the program is full\n");
		abort();
	}
	word = &program->words[program->count];
	seq_loops_word(&word->raw, fields, count);
	word->address = address;
	word->core = (uint8_t)core;
	program->count++;
}

seq_core_t *
seq_loops_start(seq_loops_program_t *program, uint32_t core, uint16_t address)
{
	seq_core_t *registers = &program->registers[core];

	bzero(registers, sizeof(*registers));
	registers->ucsr0_written = SEQ_UCSR0_RUN;
	registers->next_address = address;
	registers->slots_running = 3;
	program->started |= (uint8_t)(1u << core);
	return (registers);
}

cm2_status_t
seq_loops_open(seq_loops_run_t *run, const seq_rig_params_t *params,
    cm2_error_t *error)
{
	cm2_status_t status;

	bzero(run, sizeof(*run));
	status = seq_rig_create(&run->rig, params, error);
	if (status != CM2_OK)
		return (status);
	run->observer.self = run;
	run->observer.core_slot = observe_core_slot;
	run->rig.env.observer = &run->observer;
	run->tally.digest = DIGEST_SEED;
	return (CM2_OK);
}

void
seq_loops_close(seq_loops_run_t *run)
{
	seq_rig_destroy(&run->rig);
}

void
seq_loops_install(seq_loops_run_t *run, const seq_loops_program_t *program)
{
	seq_rig_t *rig = &run->rig;

	seq_rig_restore_open(rig);
	for (uint32_t x = 0; x < rig->cores; x++) {
		if ((program->started & (1u << x)) != 0)
			seq_rig_restore_core(rig, x, &program->registers[x]);
	}
	for (size_t i = 0; i < program->count; i++) {
		const seq_loops_word_t *word = &program->words[i];

		seq_form_put(rig->form, word->core, word->address, &word->raw);
	}
	(void)seq_rig_restore_close(rig);
}

/*
 * Feed the rig's own observer, then fold into the digest every core's
 * slot that had an effect besides its bundle and samples or took an
 * error sample, stamped with the slot's end: the slots no skip crosses.
 */
static void
observe_core_slot(void *self, uint32_t core, const seq_samples_t *samples,
    const seq_delta_t *delta, const seq_effects_t *fx)
{
	seq_loops_run_t *run = self;
	uint64_t *digest = &run->tally.digest;

	run->rig.observer.core_slot(run->rig.observer.self, core, samples,
	    delta, fx);
	if ((fx->kinds & ~(SEQ_FX_BUNDLE | SEQ_FX_SAMPLE)) == 0 &&
	    (samples->taken & SEQ_SAMPLE_ERRORS) == 0)
		return;
	fold(digest, &core, sizeof(core));
	fold(digest, &run->rig.timing.next_start_tick,
	    sizeof(run->rig.timing.next_start_tick));
	fold_samples(digest, samples);
	fold_core(digest, &delta->next);
	fold(digest, &delta->pm_replaced, sizeof(delta->pm_replaced));
	fold_effects(digest, fx);
}

/*
 * The structs fold member by member, never their padding, which struct
 * assignment need not keep zero.
 */
static void
fold_samples(uint64_t *digest, const seq_samples_t *samples)
{
	fold(digest, &samples->taken, sizeof(samples->taken));
	fold(digest, &samples->read_data, sizeof(samples->read_data));
	fold(digest, &samples->cm_errors, sizeof(samples->cm_errors));
	fold(digest, samples->global_lines, sizeof(samples->global_lines));
}

/* The registers' saved form, which reads no parameter. */
_Static_assert(SEQ_CORE_CONTEXT_FREE, "seq_core's encoding reads no "
    "parameter");

static void
fold_core(uint64_t *digest, const seq_core_t *core)
{
	cm2_schema_writer_t writer = { .sink = fold_sink, .self = digest };

	seq_core_encode(core, NULL, &writer);
}

static void
fold_sink(void *self, const uint8_t *bytes, size_t length)
{
	fold(self, bytes, length);
}

/*
 * The effects record's members. The section record, which formation
 * writes member by member into zeroed storage, folds as its bytes; the
 * stop, present only with SEQ_FX_STOP, by its members, its skew's line
 * by name.
 */
static void
fold_effects(uint64_t *digest, const seq_effects_t *fx)
{
	fold(digest, &fx->kinds, sizeof(fx->kinds));
	fold(digest, &fx->record, sizeof(fx->record));
	fold(digest, &fx->timing, sizeof(fx->timing));
#define FOLD_LINE(type, name)						\
	fold(digest, &fx->lines.name, sizeof(fx->lines.name));		\
	fold(digest, &fx->lines.prov.name, sizeof(fx->lines.prov.name));
	CM2_SEQ_FIFO_LINES(FOLD_LINE)
#undef FOLD_LINE
	fold(digest, &fx->lines.exception, sizeof(fx->lines.exception));
	fold(digest, &fx->lines.prov.exception,
	    sizeof(fx->lines.prov.exception));
	fold(digest, &fx->ofifo_word, sizeof(fx->ofifo_word));
	fold(digest, &fx->ofifo_parity_ok, sizeof(fx->ofifo_parity_ok));
	fold(digest, &fx->ofifo_quarter, sizeof(fx->ofifo_quarter));
	fold(digest, &fx->scratch_address, sizeof(fx->scratch_address));
	fold(digest, &fx->scratch_word.data, sizeof(fx->scratch_word.data));
	fold(digest, &fx->scratch_word.parity_ok,
	    sizeof(fx->scratch_word.parity_ok));
	if ((fx->kinds & SEQ_FX_STOP) != 0)
		fold_stop(digest, &fx->stop);
}

static void
fold_stop(uint64_t *digest, const cm2_seq_stop_t *stop)
{
	const cm2_seq_skew_t *skew = &stop->skew;

	fold(digest, stop->word.word, sizeof(stop->word.word));
	fold(digest, &skew->cores, sizeof(skew->cores));
	fold(digest, &skew->first, sizeof(skew->first));
	fold(digest, &skew->other, sizeof(skew->other));
	if (skew->line != NULL)
		fold(digest, skew->line, strlen(skew->line));
	fold(digest, &skew->first_value, sizeof(skew->first_value));
	fold(digest, &skew->other_value, sizeof(skew->other_value));
	fold(digest, &stop->cycle, sizeof(stop->cycle));
	fold(digest, &stop->address, sizeof(stop->address));
	fold(digest, &stop->core, sizeof(stop->core));
	fold(digest, &stop->host, sizeof(stop->host));
	fold(digest, &stop->reason, sizeof(stop->reason));
}

/* FNV-1a over size bytes. */
static void
fold(uint64_t *digest, const void *bytes, size_t size)
{
	const unsigned char *byte = bytes;

	for (size_t i = 0; i < size; i++)
		*digest = (*digest ^ byte[i]) * DIGEST_PRIME;
}

cm2_status_t
seq_loops_advance(seq_loops_run_t *run, uint64_t limit_tick,
    seq_rig_end_t *end, cm2_error_t *error)
{
	seq_rig_t *rig = &run->rig;
	seq_slot_result_t result;
	cm2_status_t status;
	uint64_t periods;

	if (seq_failure(rig->seq) != NULL)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "the sequencer has failed: %s",
		    seq_failure(rig->seq)->message));
	rig->env.advance++;
	for (;;) {
		if (seq_stop_record(rig->seq) != NULL ||
		    cm2_array_run_state(rig->array) != CM2_ARRAY_RUNNING) {
			*end = SEQ_RIG_STOPPED;
			return (CM2_OK);
		}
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

		status = seq_loops_skip(run, limit_tick, &periods, error);
		if (status != CM2_OK)
			return (status);
		if (periods > 0)
			continue;

		status = seq_loops_step(run, &result, error);
		if (status != CM2_OK)
			return (status);
		if (result.outcome == SEQ_STOPPED) {
			*end = SEQ_RIG_STOPPED;
			return (CM2_OK);
		}
	}
}

cm2_status_t
seq_loops_skip(seq_loops_run_t *run, uint64_t limit_tick, uint64_t *periods,
    cm2_error_t *error)
{
	seq_rig_t *rig = &run->rig;
	seq_skip_result_t skipped;
	cm2_status_t status;
	uint64_t used_before;

	used_before = cm2_budget_used(&rig->budget, CM2_RESOURCE_MICROCYCLES);
	status = seq_skip_apply(rig->seq, &rig->env, limit_tick, &skipped,
	    error);
	*periods = skipped.periods;
	if (status != CM2_OK)
		return (status);
	if (skipped.refused != NULL) {
		run->tally.applications_refused++;
		run->tally.last_application_refused = skipped.refused;
		run->tally.last_refused_slot = skipped.refused_slot;
		tally_seen(&run->tally, skipped.refused, skipped.refused_slot);
	}
	if (*periods == 0)
		return (CM2_OK);
	run->tally.skips++;
	run->tally.periods += *periods;
	if (skipped.active) {
		run->tally.active_periods += *periods;
		run->tally.computed += skipped.computed;
	}
	run->tally.skipped_slots += cm2_budget_used(&rig->budget,
	    CM2_RESOURCE_MICROCYCLES) - used_before;
	return (CM2_OK);
}

cm2_status_t
seq_loops_step(seq_loops_run_t *run, seq_slot_result_t *result,
    cm2_error_t *error)
{
	cm2_status_t status;

	status = seq_rig_slot(&run->rig, result, error);
	if (status != CM2_OK)
		return (status);
	run->last = *result;
	tally_slot(&run->tally, result);
	return (CM2_OK);
}

static void
tally_slot(seq_loops_tally_t *tally, const seq_slot_result_t *result)
{
	if (result->executed != 0)
		tally->slots++;
	if (result->summary_made)
		tally->made++;
	if (result->summary_ended != NULL) {
		tally->ended++;
		tally->last_ended = result->summary_ended;
	}
	if (result->period_refused != NULL) {
		tally->refused++;
		tally->last_refused = result->period_refused;
		tally_seen(tally, result->period_refused, 0);
	}
}

/* Keep note among the tally's refusals unless it is there or they are full. */
static void
tally_seen(seq_loops_tally_t *tally, const char *note, uint32_t slot)
{
	for (uint32_t i = 0; i < tally->seen_count; i++) {
		if (strcmp(tally->seen[i].note, note) == 0)
			return;
	}
	if (tally->seen_count == SEQ_LOOPS_SEEN_MAX)
		return;
	tally->seen[tally->seen_count].note = note;
	tally->seen[tally->seen_count].slot = slot;
	tally->seen_count++;
}

const seq_loops_seen_t *
seq_loops_seen(const seq_loops_tally_t *tally, const char *prefix)
{
	for (uint32_t i = 0; i < tally->seen_count; i++) {
		if (strncmp(tally->seen[i].note, prefix, strlen(prefix)) == 0)
			return (&tally->seen[i]);
	}
	return (NULL);
}

void
seq_loops_host_write(seq_loops_run_t *run, uint32_t core,
    void (*set)(seq_core_t *registers, uint64_t value), uint64_t value)
{
	seq_core_t registers[CM2_ARRAY_MAX_SECTIONS];

	bzero(registers, sizeof(registers));
	registers[core] = *seq_core(run->rig.seq, core);
	set(&registers[core], value);
	(void)seq_rig_host_write(&run->rig, (uint8_t)(1u << core), registers);
}

cm2_seq_outcome_t
seq_loops_host_push(seq_loops_run_t *run, uint32_t core, uint32_t data)
{
	seq_host_batch_t batch;
	seq_host_done_t done;
	cm2_error_t error = { 0 };
	bool stopped;

	bzero(&batch, sizeof(batch));
	batch.kind = CM2_SEQ_PUSH;
	batch.cores = (uint8_t)(1u << core);
	batch.word.data = data;
	batch.word.parity_ok = true;
	require_ok(seq_rig_host_batch(&run->rig, &batch, &done, &stopped,
	    &error), &error, "seq_loops_host_push");
	return (done.outcome);
}

/* A refusal the caller did not expect is a bug in the test. */
static void
require_ok(cm2_status_t status, const cm2_error_t *error, const char *caller)
{
	if (status != CM2_OK) {
		fprintf(stderr, "%s: %s\n", caller, error->message);
		abort();
	}
}

const char *
seq_loops_differ(seq_loops_run_t *skipping, seq_loops_run_t *stepping)
{
	seq_rig_t *a = &skipping->rig, *b = &stepping->rig;
	cm2_inference_record_t record_a, record_b;
	cm2_array_view_t view;
	cm2_error_t error = { 0 };
	const char *differs;

	require_ok(cm2_array_observe(a->array, CM2_ARRAY_NOW, &view, &error),
	    &error, "seq_loops_differ");
	require_ok(cm2_array_observe(b->array, CM2_ARRAY_NOW, &view, &error),
	    &error, "seq_loops_differ");

	if ((seq_failure(a->seq) == NULL) != (seq_failure(b->seq) == NULL))
		return ("whether the sequencers have failed");
	differs = sequencer_differs(a, b);
	if (differs != NULL)
		return (differs);
	if (cm2_timing_state_differs(&a->timing, &b->timing, NULL,
	    CM2_SCHEMA_COMPARED, NULL))
		return ("the cost models' states");
	if (memcmp(&a->budget, &b->budget, sizeof(a->budget)) != 0)
		return ("the budgets");
	if (cm2_array_next_cycle(a->array) != cm2_array_next_cycle(b->array))
		return ("the arrays' cycle counts");
	if (cm2_array_run_state(a->array) != cm2_array_run_state(b->array))
		return ("the arrays' run states");
	if (array_digest(a->array) != array_digest(b->array))
		return ("the arrays' canonical states");
	cm2_array_inferences(a->array, &record_a);
	cm2_array_inferences(b->array, &record_b);
	if (memcmp(&record_a, &record_b, sizeof(record_a)) != 0)
		return ("the inference records");
	if (cm2_warning_log_count(&a->warnings) !=
	    cm2_warning_log_count(&b->warnings))
		return ("the warning logs");
	if (skipping->tally.digest != stepping->tally.digest)
		return ("the slots no skip may cross");
	if (stepping->tally.skips != 0 ||
	    skipping->tally.slots + skipping->tally.skipped_slots !=
	    stepping->tally.slots)
		return ("the slots run");
	return (NULL);
}

/*
 * The sequencers' compared sets: their saved fields, their transient
 * ones and their stop records.
 */
static const char *
sequencer_differs(const seq_rig_t *a, const seq_rig_t *b)
{
	uint32_t core;

	if (seq_state_differs(a->seq, b->seq, CM2_SCHEMA_COMPARED, NULL))
		return ("the sequencers' compared sets");
	if (seq_rig_observed_differ(a, b, &core))
		return ("the sequencers' observed records");
	return (NULL);
}

static uint64_t
array_digest(const cm2_array_t *array)
{
	uint64_t digest = DIGEST_SEED;

	array_canonical_state(array, digest_element, &digest, 0);
	return (digest);
}

static bool
digest_element(void *self, const cm2_array_item_t *item, uint64_t value)
{
	uint64_t words[7] = { (uint64_t)item->kind, item->field, item->chip,
	    item->row, item->section, item->entry, value };

	fold(self, words, sizeof(words));
	return (true);
}

/* The random program. */

static bool
one_in(uint64_t *rng, uint32_t n)
{
	return (seq_fixture_random(rng) % n == 0);
}

static uint32_t
below(uint64_t *rng, uint32_t n)
{
	return ((uint32_t)(seq_fixture_random(rng) % n));
}

/*
 * A count to load: mostly small, so that loops exit within a test's
 * limits, sometimes 0, 1 or one off 2^32, sometimes anything.
 */
static uint32_t
random_count(uint64_t *rng)
{
	static const uint32_t edges[] = { 0, 1, 2, UINT32_MAX, UINT32_MAX - 1 };

	if (one_in(rng, 4))
		return (edges[below(rng, CM2_NITEMS(edges))]);
	if (one_in(rng, 8))
		return ((uint32_t)seq_fixture_random(rng));
	return (below(rng, 400));
}

/* A defined CLK-CNTL code, mostly 4 ticks. */
static uint32_t
random_clock(uint64_t *rng)
{
	static const uint32_t codes[] = {
		MICROWORD_CLK_CNTL_4_TICK, MICROWORD_CLK_CNTL_5_TICK,
		MICROWORD_CLK_CNTL_6_TICK, MICROWORD_CLK_CNTL_7_TICK,
		MICROWORD_CLK_CNTL_8_TICK, MICROWORD_CLK_CNTL_12_TICK,
	};

	if (one_in(rng, 2))
		return (MICROWORD_CLK_CNTL_4_TICK);
	return (codes[below(rng, CM2_NITEMS(codes))]);
}

/* A loop word's timing fields, at random. */
static size_t
timing_fields(uint64_t *rng, seq_field_value_t *fields)
{
	size_t n = 0;

	fields[n++] = (seq_field_value_t)FIELD(CLK_CNTL, random_clock(rng));
	fields[n++] = (seq_field_value_t)FIELD(SYNC_CNTL, below(rng, 2));
	fields[n++] = (seq_field_value_t)FIELD(REF_CNTL, one_in(rng, 4));
	return (n);
}

/*
 * What a loop word that does not count does besides its timing and its
 * control: usually nothing, rarely something that makes the period
 * ineligible (counting a second register, a one-slot monitor count) or
 * may (loading the scratch RAM's address counter from the shift
 * register, which changes the counter only when the register does).
 * The 2910's counter counting is test_environment_members' case.
 */
static size_t
body_fields(uint64_t *rng, seq_field_value_t *fields)
{
	size_t n = 0;

	if (one_in(rng, 16)) {
		fields[n++] = (seq_field_value_t)FIELD(DP_SOURCE,
		    MICROWORD_DP_SOURCE_ZB);
		fields[n++] = (seq_field_value_t)FIELD(DP_ALU,
		    MICROWORD_DP_ALU_ADD);
		fields[n++] = (seq_field_value_t)FIELD(DP_CN, 1);
		fields[n++] = (seq_field_value_t)FIELD(DP_B, SECOND_REG);
		fields[n++] = (seq_field_value_t)FIELD(DP_DESTINATION,
		    MICROWORD_DP_DESTINATION_RAMF);
	} else if (one_in(rng, 16)) {
		fields[n++] = (seq_field_value_t)FIELD(YBUS_SRC_SEL,
		    MICROWORD_YBUS_SRC_SEL_BYPASS);
		fields[n++] = (seq_field_value_t)FIELD(DBUS_SRC_SEL,
		    MICROWORD_DBUS_SRC_SEL_SR);
		fields[n++] = (seq_field_value_t)FIELD(YBUS_DEST_SEL,
		    MICROWORD_YBUS_DEST_SEL_COUNTER);
	} else if (one_in(rng, 32)) {
		fields[n++] = (seq_field_value_t)FIELD(PERF_MON,
		    MICROWORD_PERF_MON_INCREMENT_COUNTER);
	}
	return (n);
}

/* The counting word's datapath: COUNTING_REG up or down by one. */
static size_t
counting_fields(bool up, seq_field_value_t *fields)
{
	size_t n = 0;

	fields[n++] = (seq_field_value_t)FIELD(DP_SOURCE,
	    MICROWORD_DP_SOURCE_ZB);
	fields[n++] = (seq_field_value_t)FIELD(DP_ALU, up ?
	    MICROWORD_DP_ALU_ADD : MICROWORD_DP_ALU_SUBR);
	fields[n++] = (seq_field_value_t)FIELD(DP_CN, up);
	fields[n++] = (seq_field_value_t)FIELD(DP_B, COUNTING_REG);
	fields[n++] = (seq_field_value_t)FIELD(DP_DESTINATION,
	    MICROWORD_DP_DESTINATION_RAMF);
	return (n);
}

static void
put_fields(seq_loops_program_t *program, uint32_t core, uint32_t address,
    const seq_field_value_t *fields, size_t n)
{
	seq_loops_put(program, core, (uint16_t)address, fields, n);
}

/*
 * The loop at LOOP_HEAD: length words, the counting word at position u
 * when the loop counts, the zero test in the word after it, and the last
 * word's branch back to the head. The test leaves the loop for LOOP_EXIT
 * on the result its sense names, or, in the last word, branches back on
 * the other; a loop without a counter loops unconditionally, or while
 * the input FIFO's holding register is empty.
 */
static void
random_loop(uint64_t *rng, uint32_t core, seq_loops_program_t *program)
{
	seq_field_value_t fields[SEQ_LOOPS_FIELDS_MAX];
	uint32_t length = 1 + below(rng, CM2_ARRAY_PERIOD_MAX);
	uint32_t u = 0, sense = below(rng, 2);
	bool counts = !one_in(rng, 4), up = one_in(rng, 2);
	size_t n;

	if (counts && length == 1)
		length = 2;
	if (counts)
		u = one_in(rng, 16) ? length - 1 : below(rng, length - 1);
	for (uint32_t j = 0; j < length; j++) {
		uint32_t address = LOOP_HEAD + j;
		bool last = j + 1 == length;

		n = timing_fields(rng, fields);
		if (counts && j == u)
			n += counting_fields(up, fields + n);
		else
			n += body_fields(rng, fields + n);
		if (counts && j == u + 1 && !last) {
			/* Leave on the result the sense names. */
			fields[n++] = (seq_field_value_t)FIELD(SEQ_I,
			    MICROWORD_SEQ_I_CJP);
			fields[n++] = (seq_field_value_t)FIELD(BR_CNTL,
			    MICROWORD_BR_CNTL_ADDR_ZERO);
			fields[n++] = (seq_field_value_t)FIELD(INVT_BR, sense);
			fields[n++] = (seq_field_value_t)FIELD(NA_SF,
			    LOOP_EXIT);
		} else if (last && counts && j == u + 1) {
			/* Branch back on the other result. */
			fields[n++] = (seq_field_value_t)FIELD(SEQ_I,
			    MICROWORD_SEQ_I_CJP);
			fields[n++] = (seq_field_value_t)FIELD(BR_CNTL,
			    MICROWORD_BR_CNTL_ADDR_ZERO);
			fields[n++] = (seq_field_value_t)FIELD(INVT_BR,
			    1 - sense);
			fields[n++] = (seq_field_value_t)FIELD(NA_SF,
			    LOOP_HEAD);
		} else if (last && !counts && one_in(rng, 2)) {
			/* Loop while the holding register is empty. */
			fields[n++] = (seq_field_value_t)FIELD(SEQ_I,
			    MICROWORD_SEQ_I_CJP);
			fields[n++] = (seq_field_value_t)FIELD(BR_CNTL,
			    MICROWORD_BR_CNTL_IFOR);
			fields[n++] = (seq_field_value_t)FIELD(INVT_BR, 1);
			fields[n++] = (seq_field_value_t)FIELD(NA_SF,
			    LOOP_HEAD);
		} else if (last) {
			fields[n++] = (seq_field_value_t)FIELD(SEQ_I,
			    MICROWORD_SEQ_I_CJP);
			fields[n++] = (seq_field_value_t)FIELD(INVT_BR, 1);
			fields[n++] = (seq_field_value_t)FIELD(NA_SF,
			    LOOP_HEAD);
		}
		put_fields(program, core, address, fields, n);
	}
	/* A loop that falls out of its last word reaches the exit too. */
	SEQ_LOOPS_PUT(program, core, (uint16_t)(LOOP_HEAD + length),
	    SEQ_LOOPS_JUMP(LOOP_EXIT));
}

/*
 * Outer code at address: change the count, perhaps enter or leave the
 * monitor's sticky mode, issue a READ (a marked bundle), push an output
 * word or write the scratch RAM, pop the input FIFO, and jump to target.
 */
static void
random_outer(uint64_t *rng, uint32_t core, uint32_t address, uint32_t target,
    seq_loops_program_t *program)
{
	static const uint32_t monitor_codes[] = {
		MICROWORD_PERF_MON_STICKY_COUNT_REAL_TIME,
		MICROWORD_PERF_MON_STICKY_INCREMENT_COUNTER,
		MICROWORD_PERF_MON_STICKY_COUNT_PAGE_FAULTS,
		MICROWORD_PERF_MON_STICKY_COUNT_REFRESH,
		MICROWORD_PERF_MON_CLEAR_STICKY_MODE,
	};

	if (one_in(rng, 4))
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    SEQ_LOOPS_COUNT_UP(COUNTING_REG));
	else
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    SEQ_LOOPS_LOAD(COUNTING_REG, random_count(rng)));
	if (one_in(rng, 3))
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    FIELD(PERF_MON, monitor_codes[below(rng,
		    CM2_NITEMS(monitor_codes))]));
	if (one_in(rng, 4))
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_SR),
		    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO));
	if (one_in(rng, 4))
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_SR),
		    FIELD(SRAM_W, MICROWORD_SRAM_W_WRITE));
	if (one_in(rng, 3))
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO));
	if (one_in(rng, 2))
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_READ),
		    SEQ_LOOPS_JUMP(target));
	else
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    SEQ_LOOPS_JUMP(target));
}

void
seq_loops_random_program(uint64_t *rng, uint32_t core,
    seq_loops_program_t *program)
{
	seq_core_t *registers;

	random_loop(rng, core, program);
	/* The exit changes the count and enters the loop or the outer code. */
	random_outer(rng, core, LOOP_EXIT, one_in(rng, 2) ? LOOP_HEAD : OUTER,
	    program);
	random_outer(rng, core, OUTER, LOOP_HEAD, program);
	registers = seq_loops_start(program, core, OUTER);
	registers->reg[COUNTING_REG] = random_count(rng);
	registers->pm_mode = (seq_pm_mode_t)below(rng, SEQ_PM_REFRESHES + 1);
}

/* The quiet program. */

/*
 * The quiet loop's comparison: the address register reg EXOR bound,
 * written nowhere, so that the status is zero when they are equal.
 */
static size_t
compare_fields(uint32_t reg, uint32_t bound, seq_field_value_t *fields)
{
	size_t n = 0;

	fields[n++] = (seq_field_value_t)FIELD(LIT_VERT,
	    MICROWORD_LIT_VERT_LIT_32);
	fields[n++] = (seq_field_value_t)FIELD(LIT, bound);
	fields[n++] = (seq_field_value_t)FIELD(DBUS_SRC_SEL,
	    MICROWORD_DBUS_SRC_SEL_LIT);
	fields[n++] = (seq_field_value_t)FIELD(DP_SOURCE,
	    MICROWORD_DP_SOURCE_DA);
	fields[n++] = (seq_field_value_t)FIELD(DP_ALU, MICROWORD_DP_ALU_EXOR);
	fields[n++] = (seq_field_value_t)FIELD(DP_A, reg);
	fields[n++] = (seq_field_value_t)FIELD(DP_DESTINATION,
	    MICROWORD_DP_DESTINATION_NOP);
	return (n);
}

uint32_t
seq_loops_quiet_program(uint64_t *rng, uint32_t core,
    seq_loops_program_t *program)
{
	static const uint32_t address_regs[] = { 37, 39, 40, 45 };
	uint32_t reg = address_regs[below(rng, CM2_NITEMS(address_regs))];
	uint32_t first = below(rng, 0x1000);
	uint32_t passes = 1 + below(rng, QUIET_PASSES_MAX);
	bool up = !one_in(rng, 4);
	uint32_t bound = up ? first + passes : first - passes;
	uint32_t address = LOOP_HEAD, idle = below(rng, 4);
	seq_field_value_t fields[SEQ_LOOPS_FIELDS_MAX];
	seq_core_t *registers;
	size_t n;

	if (up)
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    SEQ_LOOPS_COUNT_UP(reg));
	else
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    SEQ_LOOPS_COUNT_DOWN(reg));
	n = compare_fields(reg, bound, fields);
	put_fields(program, core, address++, fields, n);
	SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
	    SEQ_LOOPS_BRANCH(MICROWORD_BR_CNTL_ADDR_ZERO, 0, LOOP_EXIT));
	/* The LOADB loads MADDR with the register's lines. */
	SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
	    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_ZA),
	    FIELD(DP_ALU, MICROWORD_DP_ALU_OR), FIELD(DP_A, reg),
	    FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR),
	    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADB));
	if (!one_in(rng, 4))
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADA));
	if (one_in(rng, 4))
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_LOADI));
	for (uint32_t j = 0; j < idle; j++) {
		n = timing_fields(rng, fields);
		put_fields(program, core, address++, fields, n);
	}
	if (!one_in(rng, 4)) {
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_20),
		    FIELD(LIT_20_SF, QUIET_FIXED_ROW),
		    FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
		    FIELD(DP_SOURCE, MICROWORD_DP_SOURCE_DZ),
		    FIELD(DP_ALU, MICROWORD_DP_ALU_ADD),
		    FIELD(LD_MADDR, MICROWORD_LD_MADDR_MADDR));
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    FIELD(CM_OP_SF, MICROWORD_CM_OP_SF_STORE), FIELD(FLAG, 7),
		    FIELD(WE_CNTL, MICROWORD_WE_CNTL_HI_LO),
		    FIELD(CLK_CNTL, MICROWORD_CLK_CNTL_7_TICK));
	}
	if (!one_in(rng, 3))
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_SAVE_GLOBAL),
		    SEQ_LOOPS_JUMP(LOOP_HEAD));
	else
		SEQ_LOOPS_PUT(program, core, (uint16_t)address++,
		    SEQ_LOOPS_JUMP(LOOP_HEAD));
	/* The exit reloads the register and enters the loop again. */
	SEQ_LOOPS_PUT(program, core, LOOP_EXIT, SEQ_LOOPS_LOAD(reg, first));
	SEQ_LOOPS_PUT(program, core, LOOP_EXIT + 1, SEQ_LOOPS_JUMP(LOOP_HEAD));
	registers = seq_loops_start(program, core, LOOP_HEAD);
	registers->reg[reg] = first;
	return (reg);
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The FEBI test rig of support/febi_rig.h.
 *
 * The rig's epoch, which stamps samples and preparations, is derived from
 * the two things that change committed sequencer state: host commits
 * (and R0 changes) advance generation, and slots advance next_slot. A
 * preparation made before either moved is stale.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>
#include <cm2/inference.h>

#include "core/schema.h"
#include "core/timing_impl.h"
#include "febi/febi.h"
#include "febi/febi_state_gen.h"
#include "seq/seq_port.h"
#include "support/febi_rig.h"

/* The sequencer state the lines are formed from. */
typedef struct rig_lines {
	uint32_t	input_count;
	bool		output_nonempty;
	bool		exception;
} rig_lines_t;

/* A saved form being written into a buffer of FEBI_RIG_SAVED_BYTES. */
typedef struct rig_form {
	uint8_t	*bytes;
	size_t	 length;
} rig_form_t;

static cm2_status_t	rig_advance(void *machine, uint64_t stamp_ns,
			    bool *stopped, cm2_error_t *error);
static cm2_status_t	rig_commit(void *seq,
			    const cm2_seq_prepared_t *prepared,
			    cm2_seq_committed_t *committed,
			    cm2_error_t *error);
static void		rig_form_sink(void *self, const uint8_t *bytes,
			    size_t length);
static void		rig_host_lines(const void *seq,
			    const cm2_nexus_route_t *route, uint32_t host,
			    cm2_seq_lines_t *lines);
static uint64_t		rig_next_change(const void *seq,
			    const cm2_seq_prepared_t *prepared);
static void		rig_prepare(const void *seq,
			    const cm2_nexus_route_t *route,
			    const cm2_seq_op_t *op,
			    const cm2_seq_samples_t *samples,
			    cm2_seq_prepared_t *prepared);
static cm2_status_t	rig_record_inference(void *machine,
			    cm2_inference_t inference, cm2_error_t *error);
static cm2_status_t	rig_route_changed(void *seq, cm2_error_t *error);
static bool		rig_route_in_step(const void *seq,
			    const cm2_nexus_route_t *route,
			    cm2_seq_skew_t *skew);
static cm2_status_t	rig_sample(void *seq, const cm2_nexus_route_t *route,
			    const cm2_seq_op_t *op,
			    cm2_seq_samples_t *samples, cm2_error_t *error);
static void		add_slot(febi_rig_t *rig, const febi_rig_slot_t *slot);
static uint64_t		epoch(const febi_rig_t *rig);
static rig_lines_t	current_lines(const febi_rig_t *rig);
static bool		lines_equal(const rig_lines_t *a,
			    const rig_lines_t *b);
static void		run_slot(febi_rig_t *rig, const febi_rig_slot_t *slot);

const cm2_seq_port_ops_t febi_rig_seq_ops = {
	.sample = rig_sample,
	.prepare = rig_prepare,
	.commit = rig_commit,
	.host_lines = rig_host_lines,
	.route_in_step = rig_route_in_step,
	.route_changed = rig_route_changed,
	.next_change = rig_next_change,
};

const febi_machine_ops_t febi_rig_machine_ops = {
	.advance = rig_advance,
	.record_inference = rig_record_inference,
};

void
febi_rig_default_params(febi_rig_params_t *params,
    cm2_fastpath_set_t fastpaths)
{
	bzero(params, sizeof(*params));
	params->eeprom = NULL;
	params->lines_prov = 0;
	params->reply_prov = 0;
	params->parity_prov = 0;
	params->stop_at_ns = UINT64_MAX;
	params->input_capacity = 512;
	params->ready_room = 256;
	params->fastpaths = fastpaths;
}

cm2_status_t
febi_rig_init(febi_rig_t *rig, const febi_rig_params_t *params,
    cm2_error_t *error)
{
	febi_params_t febi_params;
	cm2_status_t status;
	size_t longest;

	bzero(rig, sizeof(*rig));
	rig->params = *params;
	if (params->input_capacity > FEBI_RIG_FIFO_WORDS)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "rig capacity above %d", FEBI_RIG_FIFO_WORDS));
	cm2_inference_record_init(&rig->record);

	bzero(&febi_params, sizeof(febi_params));
	febi_params.seq_ops = &febi_rig_seq_ops;
	febi_params.seq = rig;
	febi_params.machine_ops = &febi_rig_machine_ops;
	febi_params.machine = rig;
	febi_params.profile = cm2_timing_profile_lookup(1);
	febi_params.eeprom = params->eeprom;
	febi_params.fastpaths = params->fastpaths;
	febi_params.clock_hz = FEBI_RIG_CLOCK_HZ;
	febi_params.sequencers = 1;
	febi_params.host = 0;
	febi_params.strict = params->strict;
	status = febi_create(&febi_params, &rig->febi, error);
	if (status != CM2_OK)
		return (status);

	longest = febi_saved_max_bytes(rig->febi);
	if (longest > FEBI_RIG_SAVED_BYTES) {
		febi_free(rig->febi);
		rig->febi = NULL;
		return (cm2_error_set(error, CM2_ERR_INTERNAL, "a FEBI saved "
		    "form of up to %zu bytes, above FEBI_RIG_SAVED_BYTES, %d",
		    longest, FEBI_RIG_SAVED_BYTES));
	}
	return (CM2_OK);
}

void
febi_rig_fini(febi_rig_t *rig)
{
	febi_free(rig->febi);
	rig->febi = NULL;
}

void
febi_rig_consume_at(febi_rig_t *rig, uint64_t tick, uint32_t count)
{
	febi_rig_slot_t slot = { .start_tick = tick,
	    .action = FEBI_RIG_CONSUME, .count = count };

	add_slot(rig, &slot);
}

void
febi_rig_produce_at(febi_rig_t *rig, uint64_t tick, uint32_t data,
    bool parity_ok)
{
	febi_rig_slot_t slot = { .start_tick = tick,
	    .action = FEBI_RIG_PRODUCE,
	    .word = { .data = data, .parity_ok = parity_ok } };

	add_slot(rig, &slot);
}

void
febi_rig_exception_at(febi_rig_t *rig, uint64_t tick, bool flag)
{
	febi_rig_slot_t slot = { .start_tick = tick,
	    .action = FEBI_RIG_EXCEPTION, .flag = flag };

	add_slot(rig, &slot);
}

void
febi_rig_halt_at(febi_rig_t *rig, uint64_t tick)
{
	febi_rig_slot_t slot = { .start_tick = tick,
	    .action = FEBI_RIG_HALT };

	add_slot(rig, &slot);
}

void
febi_rig_fill_input(febi_rig_t *rig, uint32_t words)
{
	for (uint32_t i = 0; i < words &&
	    rig->input_count < rig->params.input_capacity; i++) {
		uint32_t at = (rig->input_first + rig->input_count) %
		    FEBI_RIG_FIFO_WORDS;

		rig->input[at].data = 0xf111u + i;
		rig->input[at].parity_ok = true;
		rig->input_count++;
	}
}

void
febi_rig_fill_output(febi_rig_t *rig, uint32_t data, bool parity_ok)
{
	uint32_t at = (rig->output_first + rig->output_count) %
	    FEBI_RIG_FIFO_WORDS;

	if (rig->output_count == FEBI_RIG_FIFO_WORDS)
		abort();
	rig->output[at].data = data;
	rig->output[at].parity_ok = parity_ok;
	rig->output_count++;
}

cm2_status_t
febi_rig_clone(febi_rig_t *copy, const febi_rig_t *original,
    cm2_error_t *error)
{
	uint8_t saved[FEBI_RIG_SAVED_BYTES];
	cm2_status_t status;
	size_t length;
	febi_t *own;

	status = febi_rig_init(copy, &original->params, error);
	if (status != CM2_OK)
		return (status);
	own = copy->febi;
	*copy = *original;
	copy->febi = own;
	length = febi_save(original->febi, saved, sizeof(saved));
	/*
	 * The original's sequencers were in step under the route it
	 * committed, since an R0 write that skewed them was refused, so the
	 * copy's are too while the restore checks that route; the skew
	 * returns for the copy's later R0 writes.
	 */
	copy->params.skew = false;
	status = febi_restore(own, saved, length, original->now_ns, error);
	copy->params.skew = original->params.skew;
	if (status != CM2_OK)
		febi_rig_fini(copy);
	return (status);
}

static void
rig_form_sink(void *self, const uint8_t *bytes, size_t length)
{
	rig_form_t *form = self;

	if (length > FEBI_RIG_SAVED_BYTES - form->length)
		abort();
	bcopy(bytes, form->bytes + form->length, length);
	form->length += length;
}

size_t
febi_rig_encode(const febi_rig_t *rig, const febi_state_t *state,
    uint8_t bytes[FEBI_RIG_SAVED_BYTES])
{
	rig_form_t form = { .bytes = bytes, .length = 0 };
	cm2_schema_writer_t writer = { .sink = rig_form_sink, .self = &form };
	febi_context_t context;

	febi_context(rig->febi, 0, &context);
	febi_state_encode(state, &context, &writer);
	return (form.length);
}

bool
febi_rig_state_equal(const febi_rig_t *rig, const febi_state_t *a,
    const febi_state_t *b)
{
	febi_context_t context;

	febi_context(rig->febi, 0, &context);
	return (!febi_state_differs(a, b, &context, CM2_SCHEMA_COMPARED,
	    NULL));
}

static bool
fifo_equal(const cm2_seq_word_t *a, uint32_t a_first,
    const cm2_seq_word_t *b, uint32_t b_first, uint32_t count)
{
	for (uint32_t i = 0; i < count; i++) {
		const cm2_seq_word_t *wa = &a[(a_first + i) %
		    FEBI_RIG_FIFO_WORDS];
		const cm2_seq_word_t *wb = &b[(b_first + i) %
		    FEBI_RIG_FIFO_WORDS];

		if (wa->data != wb->data || wa->parity_ok != wb->parity_ok)
			return (false);
	}
	return (true);
}

/* The scripts, slot by slot and member by member. */
static bool
slots_equal(const febi_rig_t *a, const febi_rig_t *b)
{
	for (size_t i = 0; i < a->slot_count; i++) {
		const febi_rig_slot_t *sa = &a->slots[i], *sb = &b->slots[i];

		if (sa->start_tick != sb->start_tick ||
		    sa->action != sb->action || sa->count != sb->count ||
		    sa->flag != sb->flag || sa->word.data != sb->word.data ||
		    sa->word.parity_ok != sb->word.parity_ok)
			return (false);
	}
	return (true);
}

/* The parameters, member by member. */
static bool
params_equal(const febi_rig_params_t *a, const febi_rig_params_t *b)
{
	return (a->eeprom == b->eeprom &&
	    a->lines_prov == b->lines_prov &&
	    a->reply_prov == b->reply_prov &&
	    a->parity_prov == b->parity_prov &&
	    cm2_fastpath_set_equal(a->fastpaths, b->fastpaths) &&
	    a->stop_at_ns == b->stop_at_ns &&
	    a->input_capacity == b->input_capacity &&
	    a->ready_room == b->ready_room &&
	    a->bad_read_parity == b->bad_read_parity &&
	    a->stop_register_writes == b->stop_register_writes &&
	    a->in_reset == b->in_reset && a->halt_stop == b->halt_stop &&
	    a->push_claims_stop == b->push_claims_stop &&
	    a->force_outcome == b->force_outcome &&
	    a->forced_outcome == b->forced_outcome && a->skew == b->skew &&
	    a->wrong_outcomes == b->wrong_outcomes &&
	    a->next_change_behind == b->next_change_behind &&
	    a->strict == b->strict);
}

bool
febi_rig_equal(const febi_rig_t *a, const febi_rig_t *b)
{
	febi_state_t state_a, state_b;

	febi_state(a->febi, &state_a);
	febi_state(b->febi, &state_b);
	return (febi_rig_state_equal(a, &state_a, &state_b) &&
	    params_equal(&a->params, &b->params) &&
	    a->input_count == b->input_count &&
	    a->output_count == b->output_count &&
	    fifo_equal(a->input, a->input_first, b->input, b->input_first,
	    a->input_count) &&
	    fifo_equal(a->output, a->output_first, b->output, b->output_first,
	    a->output_count) &&
	    bcmp(a->registers, b->registers, sizeof(a->registers)) == 0 &&
	    a->uccsd_reads == b->uccsd_reads &&
	    a->pushes == b->pushes && a->generation == b->generation &&
	    a->now_ns == b->now_ns && a->stop_recorded == b->stop_recorded &&
	    (!a->stop_recorded || a->recorded_stop == b->recorded_stop) &&
	    a->slot_count == b->slot_count &&
	    slots_equal(a, b) &&
	    bcmp(a->record.first_cycle, b->record.first_cycle,
	    sizeof(a->record.first_cycle)) == 0 &&
	    a->pops == b->pops &&
	    a->register_writes == b->register_writes &&
	    a->exception == b->exception && a->halted == b->halted &&
	    a->next_slot == b->next_slot && a->records == b->records &&
	    a->log_count == b->log_count &&
	    bcmp(a->log, b->log, a->log_count * sizeof(a->log[0])) == 0);
}

bool
febi_rig_cycle(febi_rig_t *rig, uint64_t stamp_ns, uint32_t offset,
    uint8_t width, bool write, uint32_t data, const uint64_t *deadline_ns,
    fe_cycle_result_t *result, febi_stop_t *stop)
{
	fe_cycle_t cycle;

	bzero(&cycle, sizeof(cycle));
	cycle.stamp_ns = stamp_ns;
	cycle.offset = offset;
	cycle.width = width;
	cycle.write = write;
	cycle.data = data;
	cycle.has_deadline = deadline_ns != NULL;
	cycle.deadline_ns = deadline_ns != NULL ? *deadline_ns : 0;
	bzero(result, sizeof(*result));
	return (febi_cycle(rig->febi, &cycle, result, stop));
}

uint32_t
febi_rig_credit(febi_rig_t *rig)
{
	febi_stop_t stop;
	uint32_t credit;

	if (!febi_credit(rig->febi, &credit, &stop)) {
		fprintf(stderr, "febi rig: the credit failed: %s\n",
		    stop.error.message);
		abort();
	}
	return (credit);
}

bool
febi_rig_recorded(const febi_rig_t *rig, cm2_inference_t inference)
{
	return (cm2_inference_exercised(&rig->record, inference, NULL));
}

void
febi_rig_clear_record(febi_rig_t *rig)
{
	cm2_inference_record_init(&rig->record);
	rig->log_count = 0;
	rig->records = 0;
}

uint64_t
febi_rig_tick_ns(uint64_t tick)
{
	uint64_t ns;

	if (cm2_time_ns_ceil(tick, FEBI_RIG_CLOCK_HZ, &ns, NULL) != CM2_OK)
		abort();
	return (ns);
}

uint64_t
febi_rig_first_tick(uint64_t stamp_ns)
{
	uint64_t tick;

	if (cm2_time_tick_ceil(stamp_ns, FEBI_RIG_CLOCK_HZ, &tick, NULL) !=
	    CM2_OK)
		abort();
	return (tick);
}

/*
 * The access cut of stamp_ns: each slot that starts before the stamp's
 * first tick runs, after the FEBI events due by its start (an event at E
 * is due by a slot at s when E's first tick is at or before s); then the
 * events due by the stamp itself. The FEBI samples after each slot that
 * changes the lines.
 */
static cm2_status_t
rig_advance(void *machine, uint64_t stamp_ns, bool *stopped,
    cm2_error_t *error)
{
	febi_rig_t *rig = machine;
	uint32_t slots_run = 0;
	uint64_t cut_tick;

	*stopped = false;
	if (stamp_ns >= rig->params.stop_at_ns) {
		*stopped = true;
		return (CM2_OK);
	}
	if (cm2_time_tick_ceil(stamp_ns, FEBI_RIG_CLOCK_HZ, &cut_tick,
	    error) != CM2_OK)
		return (CM2_ERR_INTERNAL);

	while (!rig->halted && rig->next_slot < rig->slot_count &&
	    rig->slots[rig->next_slot].start_tick < cut_tick) {
		const febi_rig_slot_t *slot = &rig->slots[rig->next_slot];
		rig_lines_t before, after;

		while (febi_next_event_ns(rig->febi) != UINT64_MAX &&
		    febi_rig_first_tick(febi_next_event_ns(rig->febi)) <=
		    slot->start_tick)
			febi_run_event(rig->febi);
		before = current_lines(rig);
		run_slot(rig, slot);
		rig->next_slot++;
		slots_run++;
		after = current_lines(rig);
		if (!lines_equal(&before, &after)) {
			rig->febi_samples++;
			febi_sample(rig->febi);
		}
	}
	while (febi_next_event_ns(rig->febi) <= stamp_ns)
		febi_run_event(rig->febi);
	if (stamp_ns > rig->now_ns)
		rig->now_ns = stamp_ns;
	if (slots_run > rig->most_slots_per_advance)
		rig->most_slots_per_advance = slots_run;
	return (CM2_OK);
}

static cm2_status_t
rig_record_inference(void *machine, cm2_inference_t inference,
    cm2_error_t *error)
{
	febi_rig_t *rig = machine;

	if ((int)inference <= (int)CM2_INFERENCE_NONE ||
	    inference >= CM2_INFERENCE_COUNT)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "inference %d", (int)inference));
	cm2_inference_exercise(&rig->record, inference, rig->records);
	if (rig->log_count < FEBI_RIG_LOG_ENTRIES)
		rig->log[rig->log_count++] = inference;
	rig->records++;
	return (CM2_OK);
}

static cm2_status_t
rig_sample(void *seq, const cm2_nexus_route_t *route CM2_UNUSED,
    const cm2_seq_op_t *op CM2_UNUSED, cm2_seq_samples_t *samples,
    cm2_error_t *error CM2_UNUSED)
{
	febi_rig_t *rig = seq;

	rig->samples++;
	bzero(samples, sizeof(*samples));
	samples->epoch = epoch(rig);
	return (CM2_OK);
}

/*
 * Writes go to the host's write group and reads come from its read
 * source; with no target the operation is unacknowledged. A push stops
 * in reset and is dropped when full; an empty pop waits. Only an
 * accepted read names its source, the rig's one sequencer.
 */
static void
rig_prepare(const void *seq, const cm2_nexus_route_t *route,
    const cm2_seq_op_t *op, const cm2_seq_samples_t *samples,
    cm2_seq_prepared_t *prepared)
{
	const febi_rig_t *rig = seq;
	bool writes = op->kind == CM2_SEQ_PUSH || op->kind == CM2_SEQ_WRITE;

	if (samples->epoch != epoch(rig)) {
		fprintf(stderr, "febi rig: preparation with stale samples\n");
		abort();
	}
	bzero(prepared, sizeof(*prepared));
	prepared->op = *op;
	prepared->epoch = epoch(rig);
	prepared->prov.reply = rig->params.reply_prov;
	prepared->prov.parity = rig->params.parity_prov;
	prepared->source = -1;
	if (rig->params.force_outcome) {
		prepared->outcome =
		    (cm2_seq_outcome_t)rig->params.forced_outcome;
		return;
	}
	if (writes && route->write_group[op->host] == 0) {
		prepared->outcome = CM2_SEQ_NO_TARGET;
		return;
	}
	if (!writes && route->read_source[op->host] < 0) {
		prepared->outcome = CM2_SEQ_NO_TARGET;
		return;
	}
	prepared->cores = writes ? route->write_group[op->host] :
	    route->group[route->read_source[op->host]];

	switch (op->kind) {
	case CM2_SEQ_PUSH:
		if (rig->params.wrong_outcomes) {
			prepared->outcome = CM2_SEQ_WAIT;
			return;
		}
		if (rig->params.in_reset) {
			prepared->outcome = CM2_SEQ_STOP;
			prepared->stop = CM2_SEQ_STOP_PUSH_IN_RESET;
			return;
		}
		prepared->outcome = rig->input_count <
		    rig->params.input_capacity ? CM2_SEQ_ACCEPTED :
		    CM2_SEQ_DROPPED;
		return;
	case CM2_SEQ_POP:
		if (rig->params.wrong_outcomes) {
			prepared->outcome = CM2_SEQ_DROPPED;
			return;
		}
		if (rig->output_count == 0) {
			prepared->outcome = CM2_SEQ_WAIT;
			return;
		}
		prepared->outcome = CM2_SEQ_ACCEPTED;
		prepared->source = route->read_source[op->host];
		prepared->reply = rig->output[rig->output_first];
		return;
	case CM2_SEQ_READ:
		prepared->outcome = CM2_SEQ_ACCEPTED;
		prepared->source = route->read_source[op->host];
		prepared->reply.data = rig->registers[op->reg];
		prepared->reply.parity_ok = !rig->params.bad_read_parity;
		return;
	case CM2_SEQ_WRITE:
		if (rig->params.stop_register_writes &&
		    (op->reg == CM2_SEQ_REG_UCCSA || op->reg == CM2_SEQ_REG_UCCSD)) {
			prepared->outcome = CM2_SEQ_STOP;
			prepared->stop = CM2_SEQ_STOP_REGISTER_MODE_3;
			return;
		}
		prepared->outcome = CM2_SEQ_ACCEPTED;
		return;
	case CM2_SEQ_OP_KIND_COUNT:
		break;
	}
	abort();
}

static cm2_status_t
rig_commit(void *seq, const cm2_seq_prepared_t *prepared,
    cm2_seq_committed_t *committed, cm2_error_t *error)
{
	febi_rig_t *rig = seq;
	rig_lines_t before, after;
	bool commit_stops = false;
	uint32_t at;

	if (prepared->epoch != epoch(rig))
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "stale or repeated preparation"));
	if (prepared->outcome == CM2_SEQ_STOP) {
		rig->stop_recorded = true;
		rig->recorded_stop = prepared->stop;
		rig->generation++;
		committed->stopped = true;
		return (CM2_OK);
	}
	if (prepared->outcome != CM2_SEQ_ACCEPTED)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "commit of a preparation that is neither accepted nor "
		    "a stop"));

	before = current_lines(rig);
	switch (prepared->op.kind) {
	case CM2_SEQ_PUSH:
		at = (rig->input_first + rig->input_count) %
		    FEBI_RIG_FIFO_WORDS;
		rig->input[at] = prepared->op.word;
		rig->input_count++;
		rig->pushes++;
		commit_stops = rig->params.push_claims_stop;
		break;
	case CM2_SEQ_POP:
		rig->output_first = (rig->output_first + 1) %
		    FEBI_RIG_FIFO_WORDS;
		rig->output_count--;
		rig->pops++;
		break;
	case CM2_SEQ_READ:
		if (prepared->op.reg == CM2_SEQ_REG_UCCSD)
			rig->uccsd_reads++;
		break;
	case CM2_SEQ_WRITE:
		rig->registers[prepared->op.reg] = prepared->op.word.data;
		rig->register_writes++;
		commit_stops = rig->params.halt_stop;
		if (prepared->op.reg == CM2_SEQ_REG_UCSR0 &&
		    (prepared->op.word.data & FEBI_RIG_UCSR0_RESET) != 0) {
			rig->input_count = 0;
			rig->output_count = 0;
		}
		break;
	case CM2_SEQ_OP_KIND_COUNT:
		abort();
	}
	rig->generation++;
	after = current_lines(rig);
	committed->lines_changed = !lines_equal(&before, &after);
	committed->stopped = commit_stops;
	return (CM2_OK);
}

/*
 * The lines the FEBI reads: the input side's capacity, empty and ready
 * lines and the exception from the host's write group, the output side's
 * ready line from its read source, the values of an absent target
 * without one. The other lines, which the FEBI does not read, follow
 * from the counts. Every value carries the test's lines_prov.
 */
static void
rig_host_lines(const void *seq, const cm2_nexus_route_t *route,
    uint32_t host, cm2_seq_lines_t *lines)
{
	const febi_rig_t *rig = seq;
	uint32_t room = rig->params.input_capacity - rig->input_count;
	uint32_t prov = rig->params.lines_prov;

	bzero(lines, sizeof(*lines));
#define RIG_LINE_PROV(type, name)	lines->prov.name = prov;
	CM2_SEQ_FIFO_LINES(RIG_LINE_PROV)
#undef RIG_LINE_PROV
	lines->prov.exception = prov;
	lines->ififo_empty = true;
	lines->ofifo_empty = true;
	if (route->write_group[host] != 0) {
		lines->ififo_capacity = (uint16_t)room;
		lines->ififo_empty = rig->input_count == 0;
		lines->ififo_ready = room >= rig->params.ready_room;
		lines->ififo_full = room == 0;
		lines->exception = rig->exception;
	}
	if (route->read_source[host] >= 0) {
		lines->ofifo_words = (uint16_t)rig->output_count;
		lines->ofifo_empty = rig->output_count == 0;
		lines->ofifo_ready = rig->output_count > 0;
	}
}

static bool
rig_route_in_step(const void *seq, const cm2_nexus_route_t *route CM2_UNUSED,
    cm2_seq_skew_t *skew)
{
	const febi_rig_t *rig = seq;

	if (!rig->params.skew)
		return (true);
	bzero(skew, sizeof(*skew));
	skew->line = "ififo_empty";
	skew->first_value = 1;
	skew->other_value = 0;
	skew->cores = 1;
	return (false);
}

static cm2_status_t
rig_route_changed(void *seq, cm2_error_t *error CM2_UNUSED)
{
	febi_rig_t *rig = seq;

	rig->generation++;
	return (CM2_OK);
}

static uint64_t
rig_next_change(const void *seq,
    const cm2_seq_prepared_t *prepared CM2_UNUSED)
{
	const febi_rig_t *rig = seq;

	if (rig->params.next_change_behind)
		return (febi_rig_first_tick(rig->now_ns) - 1);
	if (rig->halted || rig->next_slot >= rig->slot_count)
		return (UINT64_MAX);
	return (rig->slots[rig->next_slot].start_tick);
}

static void
add_slot(febi_rig_t *rig, const febi_rig_slot_t *slot)
{
	if (rig->slot_count == FEBI_RIG_MAX_SLOTS || (rig->slot_count > 0 &&
	    rig->slots[rig->slot_count - 1].start_tick >= slot->start_tick)) {
		fprintf(stderr, "febi rig: slot at tick %llu out of order\n",
		    (unsigned long long)slot->start_tick);
		abort();
	}
	rig->slots[rig->slot_count++] = *slot;
}

static uint64_t
epoch(const febi_rig_t *rig)
{
	return (rig->generation << 32 | rig->next_slot);
}

/* Every line follows from these, whatever the route. */
static rig_lines_t
current_lines(const febi_rig_t *rig)
{
	rig_lines_t lines = {
		.input_count = rig->input_count,
		.output_nonempty = rig->output_count > 0,
		.exception = rig->exception,
	};

	return (lines);
}

static bool
lines_equal(const rig_lines_t *a, const rig_lines_t *b)
{
	return (a->input_count == b->input_count &&
	    a->output_nonempty == b->output_nonempty &&
	    a->exception == b->exception);
}

static void
run_slot(febi_rig_t *rig, const febi_rig_slot_t *slot)
{
	uint32_t at;

	switch (slot->action) {
	case FEBI_RIG_CONSUME:
		for (uint32_t i = 0; i < slot->count && rig->input_count > 0;
		    i++) {
			rig->input_first = (rig->input_first + 1) %
			    FEBI_RIG_FIFO_WORDS;
			rig->input_count--;
		}
		return;
	case FEBI_RIG_PRODUCE:
		if (rig->output_count == FEBI_RIG_FIFO_WORDS)
			abort();
		at = (rig->output_first + rig->output_count) %
		    FEBI_RIG_FIFO_WORDS;
		rig->output[at] = slot->word;
		rig->output_count++;
		return;
	case FEBI_RIG_EXCEPTION:
		rig->exception = slot->flag;
		return;
	case FEBI_RIG_HALT:
		rig->halted = true;
		return;
	}
	abort();
}

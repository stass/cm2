/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer fixture (see seq_fixture.h).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/budget.h>
#include <cm2/error.h>

#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/schema_random.h"
#include "support/seq_fixture.h"
#include "support/seq_form.h"
#include "support/seq_rig.h"

cm2_status_t
seq_fixture_init(seq_fixture_t *f, uint32_t cores,
    cm2_fastpath_set_t fastpaths, cm2_error_t *error)
{
	cm2_budget_limits_t limits;
	seq_params_t params;
	cm2_status_t status;

	bzero(f, sizeof(*f));
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		limits.limit[r] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&f->budget, &limits);
	cm2_warning_log_init(&f->warnings);

	status = cm2_timing_init(&f->timing, SEQ_RIG_COST_MODEL,
	    SEQ_FIXTURE_CLOCK_HZ, cores, &f->profile, error);
	if (status != CM2_OK)
		return (status);
	status = seq_rig_array_create(cores, fastpaths, false, &f->budget,
	    NULL, &f->kinds, &f->array, error);
	if (status != CM2_OK) {
		seq_fixture_fini(f);
		return (status);
	}

	bzero(&params, sizeof(params));
	params.fastpaths = fastpaths;
	params.warnings = &f->warnings;
	params.cores = cores;
	params.scratch_words = SEQ_FIXTURE_SCRATCH_WORDS;
	params.clock_hz = SEQ_FIXTURE_CLOCK_HZ;
	params.layout = CM2_LAYOUT_PRIMARY;
	params.section_chips = cm2_array_section_chips(f->array);
	status = seq_create(&params, &f->budget, &f->seq, error);
	if (status != CM2_OK) {
		seq_fixture_fini(f);
		return (status);
	}

	f->cores = cores;
	f->fastpaths = fastpaths;
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++)
		f->route.group[x] = (uint8_t)(1u << x);
	for (uint32_t h = 0; h < CM2_NEXUS_HOSTS; h++)
		f->route.read_source[h] = -1;
	f->events.slots = 1;
	seq_environment_view(f->seq, f->timing.pending, &f->route, &f->env);
	f->machine.array = f->array;
	f->machine.timing = &f->timing;
	f->machine.profile = f->profile;
	f->machine.route = &f->route;
	f->machine.budget = &f->budget;
	return (CM2_OK);
}

void
seq_fixture_fini(seq_fixture_t *f)
{
	seq_form_free(f->form);
	seq_destroy(f->seq, &f->budget);
	cm2_array_destroy(f->array);
	free(f->kinds);
	f->form = NULL;
	f->seq = NULL;
	f->array = NULL;
	f->kinds = NULL;
}

void
seq_word_build(cm2_microword_t *raw, const seq_field_value_t *fields,
    size_t nfields)
{
	bzero(raw, sizeof(*raw));
	for (size_t i = 0; i < nfields; i++) {
		if (!microword_field_set(raw, fields[i].field,
		    fields[i].value)) {
			fprintf(stderr, "seq_word_build: field %s cannot hold "
			    "0x%x\n", microword_fields[fields[i].field].name,
			    (unsigned int)fields[i].value);
			abort();
		}
	}
	microword_set_parity(raw);
}

/* A refusal the fixture's caller did not expect is a bug in the test. */
static void
require_ok(cm2_status_t status, const cm2_error_t *error, const char *caller)
{
	if (status != CM2_OK) {
		fprintf(stderr, "%s: %s\n", caller, error->message);
		abort();
	}
}

void
seq_fixture_restore_open(seq_fixture_t *f)
{
	if (f->form != NULL) {
		fprintf(stderr, "seq_fixture_restore_open: a restore is open\n");
		abort();
	}
	f->form = seq_form_take(f->seq);
}

void
seq_fixture_restore_core(seq_fixture_t *f, uint32_t core,
    const seq_core_t *registers)
{
	f->form->core[core] = *registers;
}

uint8_t
seq_fixture_restore_close(seq_fixture_t *f)
{
	uint8_t all = (uint8_t)((1u << f->cores) - 1);
	bool stopped;
	seq_t *fresh;

	fresh = seq_form_restore(f->form, f->seq, &f->budget, &f->machine,
	    &stopped);
	seq_destroy(f->seq, &f->budget);
	f->seq = fresh;
	seq_environment_view(f->seq, f->timing.pending, &f->route, &f->env);
	seq_form_free(f->form);
	f->form = NULL;
	return (all & (uint8_t)~seq_running_mask(f->seq));
}

void
seq_fixture_put(seq_fixture_t *f, uint32_t core, uint16_t address,
    const seq_field_value_t *fields, size_t nfields)
{
	cm2_microword_t raw;

	seq_word_build(&raw, fields, nfields);
	seq_fixture_put_raw(f, core, address, &raw);
}

void
seq_fixture_put_raw(seq_fixture_t *f, uint32_t core, uint16_t address,
    const cm2_microword_t *raw)
{
	seq_fixture_restore_open(f);
	seq_form_put(f->form, core, address, raw);
	(void)seq_fixture_restore_close(f);
}

seq_core_t
seq_fixture_core(const seq_fixture_t *f, uint32_t core)
{
	return (*seq_core(f->seq, core));
}

seq_memories_view_t
seq_fixture_memories(const seq_fixture_t *f, uint32_t core)
{
	seq_memories_view_t view;

	seq_memories_view(f->seq, core, &view);
	return (view);
}

uint32_t
seq_fixture_ififo_count(const seq_fixture_t *f, uint32_t core)
{
	seq_memories_view_t view;

	seq_memories_view(f->seq, core, &view);
	return (seq_fifo_count(view.ififo));
}

uint32_t
seq_fixture_ofifo_count(const seq_fixture_t *f, uint32_t core)
{
	seq_memories_view_t view;

	seq_memories_view(f->seq, core, &view);
	return (seq_ofifo_count(view.ofifo));
}

uint8_t
seq_fixture_set_core(seq_fixture_t *f, uint32_t core,
    const seq_core_t *registers)
{
	seq_fixture_restore_open(f);
	seq_fixture_restore_core(f, core, registers);
	return (seq_fixture_restore_close(f));
}

uint8_t
seq_fixture_host(seq_fixture_t *f, const seq_host_batch_t *batch,
    seq_host_done_t *done)
{
	uint8_t running = seq_running_mask(f->seq);
	cm2_error_t error = { 0 };
	bool stopped;

	require_ok(seq_fixture_host_batch(f, batch, done, &stopped, &error),
	    &error, "seq_fixture_host");
	return (running & (uint8_t)~seq_running_mask(f->seq));
}

/*
 * The batch operations, each entered through seq_enter() and left
 * through seq_leave() as the entry point that calls it is.
 */
cm2_status_t
seq_fixture_host_batch(seq_fixture_t *f, const seq_host_batch_t *batch,
    seq_host_done_t *done, bool *stopped, cm2_error_t *error)
{
	cm2_status_t status;

	status = seq_enter(f->seq, SEQ_ENTRY_RUN, error);
	if (status != CM2_OK)
		return (status);
	status = seq_host_batch(f->seq, &f->machine, batch, done, stopped,
	    error);
	return (seq_leave(f->seq, status, error));
}

cm2_status_t
seq_fixture_slot_batch(seq_fixture_t *f, uint64_t start_tick,
    uint8_t executed, const seq_slot_commit_t commits[CM2_ARRAY_MAX_SECTIONS],
    bool *stopped, cm2_error_t *error)
{
	cm2_status_t status;

	status = seq_enter(f->seq, SEQ_ENTRY_RUN, error);
	if (status != CM2_OK)
		return (status);
	status = seq_slot_batch(f->seq, &f->machine, start_tick, executed,
	    commits, false, stopped, error);
	return (seq_leave(f->seq, status, error));
}

cm2_status_t
seq_fixture_skip_batch(seq_fixture_t *f, uint64_t key, uint8_t cores,
    const seq_core_t registers[CM2_ARRAY_MAX_SECTIONS], cm2_error_t *error)
{
	cm2_status_t status;

	status = seq_enter(f->seq, SEQ_ENTRY_RUN, error);
	if (status != CM2_OK)
		return (status);
	status = seq_skip_batch(f->seq, &f->machine, key, cores, registers,
	    error);
	return (seq_leave(f->seq, status, error));
}

uint8_t
seq_fixture_host_write(seq_fixture_t *f, uint32_t core,
    const seq_core_t *registers)
{
	seq_host_batch_t batch;
	seq_host_done_t done;

	bzero(&batch, sizeof(batch));
	batch.kind = CM2_SEQ_WRITE;
	batch.cores = (uint8_t)(1u << core);
	batch.registers[core] = *registers;
	return (seq_fixture_host(f, &batch, &done));
}

void
seq_fixture_run_at(seq_fixture_t *f, uint32_t core, uint16_t address)
{
	seq_core_t registers = seq_fixture_core(f, core);

	registers.ucsr0_written |= SEQ_UCSR0_RUN;
	registers.ucsr0_written &= ~SEQ_UCSR0_RESET;
	registers.reset_word_next = false;
	registers.next_address = address;
	(void)seq_fixture_set_core(f, core, &registers);
}

bool
seq_fixture_push(seq_fixture_t *f, uint32_t core, uint32_t data,
    bool parity_ok)
{
	seq_host_batch_t batch;
	seq_host_done_t done;

	bzero(&batch, sizeof(batch));
	batch.kind = CM2_SEQ_PUSH;
	batch.cores = (uint8_t)(1u << core);
	batch.word.data = data;
	batch.word.parity_ok = parity_ok;
	(void)seq_fixture_host(f, &batch, &done);
	return (done.outcome == CM2_SEQ_ACCEPTED);
}

bool
seq_fixture_pop(seq_fixture_t *f, uint32_t core, cm2_seq_word_t *word)
{
	seq_host_batch_t batch;
	seq_host_done_t done;

	bzero(&batch, sizeof(batch));
	batch.kind = CM2_SEQ_POP;
	batch.cores = (uint8_t)(1u << core);
	batch.source = (int8_t)core;
	(void)seq_fixture_host(f, &batch, &done);
	*word = done.word;
	return (done.popped);
}

void
seq_fixture_fill(seq_fixture_t *f, uint32_t core, seq_fifo_which_t which,
    uint32_t count, uint32_t first_data)
{
	cm2_seq_word_t word = { .parity_ok = true };

	seq_fixture_restore_open(f);
	for (uint32_t i = 0; i < count; i++) {
		word.data = first_data + i;
		if (!seq_form_push(f->form, core, which, &word)) {
			fprintf(stderr, "seq_fixture_fill: sequencer %u's FIFO "
			    "is full\n", (unsigned int)core);
			abort();
		}
	}
	(void)seq_fixture_restore_close(f);
}

void
seq_fixture_scratch_write(seq_fixture_t *f, uint32_t core,
    uint32_t address, uint32_t data, bool parity_ok)
{
	seq_scratch_word_t word = { .data = data, .parity_ok = parity_ok };

	if (core >= f->cores || address >= SEQ_FIXTURE_SCRATCH_WORDS) {
		fprintf(stderr, "seq_fixture_scratch_write: no word 0x%x of "
		    "sequencer %u\n", (unsigned int)address,
		    (unsigned int)core);
		abort();
	}
	seq_fixture_restore_open(f);
	f->form->scratch[core][address] = word;
	(void)seq_fixture_restore_close(f);
}

void
seq_fixture_fifo_copy(const seq_fifo_t *fifo, seq_fifo_copy_t *copy)
{
	bzero(copy, sizeof(*copy));
	copy->count = seq_fifo_count(fifo);
	for (uint32_t i = 0; i < copy->count; i++)
		(void)seq_fifo_peek(fifo, i, &copy->word[i]);
}

bool
seq_fixture_fifo_same(const seq_fifo_t *fifo, const seq_fifo_copy_t *copy)
{
	cm2_seq_word_t word;

	if (seq_fifo_count(fifo) != copy->count)
		return (false);
	for (uint32_t i = 0; i < copy->count; i++) {
		if (!seq_fifo_peek(fifo, i, &word) ||
		    word.data != copy->word[i].data ||
		    word.parity_ok != copy->word[i].parity_ok)
			return (false);
	}
	return (true);
}

void
seq_fixture_ofifo_copy(const seq_ofifo_t *fifo, seq_ofifo_copy_t *copy)
{
	bzero(copy, sizeof(*copy));
	copy->count = seq_ofifo_count(fifo);
	for (uint32_t i = 0; i < copy->count; i++)
		(void)seq_ofifo_peek(fifo, i, &copy->word[i]);
}

bool
seq_fixture_ofifo_same(const seq_ofifo_t *fifo, const seq_ofifo_copy_t *copy)
{
	seq_ofifo_word_t word;

	if (seq_ofifo_count(fifo) != copy->count)
		return (false);
	for (uint32_t i = 0; i < copy->count; i++) {
		if (!seq_ofifo_peek(fifo, i, &word) ||
		    word.data != copy->word[i].data ||
		    word.parity_ok != copy->word[i].parity_ok ||
		    word.quarter != copy->word[i].quarter)
			return (false);
	}
	return (true);
}

/*
 * The message of core's stop into result->stop_text: core's decision
 * again, with a text sink, which must give the same outputs.
 */
static void
explain_stop(const seq_fixture_t *f, uint32_t core,
    const seq_memories_view_t *mem, const microword_t *const *word,
    const bool *own_idle, seq_fixture_slot_t *result)
{
	const seq_samples_t none = { .taken = 0 };
	seq_delta_t delta;
	seq_effects_t fx;

	seq_compute_stop(&f->env, core, &mem[core], word[core],
	    own_idle[core], &none, &delta, &fx, result->stop_text,
	    sizeof(result->stop_text));
	if (memcmp(&delta, &result->delta[core], sizeof(delta)) != 0 ||
	    memcmp(&fx, &result->fx[core], sizeof(fx)) != 0) {
		fprintf(stderr, "seq_fixture_slot: sequencer %u's stop "
		    "differs with its message\n", (unsigned int)core);
		abort();
	}
}

/*
 * The decision pass for every running core, then the sampling pass for
 * the cores that sample, then the monitor counts and the slot's batch,
 * seq_slot_batch(), with no drain. A slot that stops reruns the lowest
 * stopping core's decision through seq_compute_stop() for the stop's
 * message, as the scheduler does, and aborts unless the rerun's outputs
 * are byte-identical to the first run's. The sampling pass must leave the
 * decision pass's stop and FIFO lines (a sampled error may change the
 * exception line); a difference would be a sample that changed a slot's
 * verdict, which the scheduler reports as an internal error and the
 * fixture aborts on.
 */
bool
seq_fixture_slot(seq_fixture_t *f, const seq_samples_t *samples,
    seq_fixture_slot_t *result)
{
	const seq_samples_t none = { .taken = 0 };
	microword_t scratch[CM2_ARRAY_MAX_SECTIONS];
	const microword_t *word[CM2_ARRAY_MAX_SECTIONS];
	seq_memories_view_t mem[CM2_ARRAY_MAX_SECTIONS];
	seq_core_t before[CM2_ARRAY_MAX_SECTIONS];
	seq_slot_commit_t commits[CM2_ARRAY_MAX_SECTIONS];
	bool own_idle[CM2_ARRAY_MAX_SECTIONS];
	cm2_error_t error = { 0 };
	bool stopped;

	bzero(result, sizeof(*result));
	bzero(commits, sizeof(commits));
	result->stopped_core = -1;

	for (uint32_t x = 0; x < f->cores; x++) {
		const seq_core_t *core = seq_core(f->seq, x);

		if (!seq_core_running(core))
			continue;
		before[x] = *core;
		seq_memories_view(f->seq, x, &mem[x]);
		word[x] = seq_fetch(&mem[x], core->next_address, f->fastpaths,
		    &scratch[x]);
		result->needed[x] = seq_samples_needed(&f->env, x, word[x]);
		own_idle[x] = seq_own_idle(f->array, core, word[x]);
		seq_compute(&f->env, x, &mem[x], word[x], own_idle[x], &none,
		    &result->delta[x], &result->fx[x]);
		result->executed |= (uint8_t)(1u << x);
		if ((result->fx[x].kinds & SEQ_FX_STOP) != 0 &&
		    result->stopped_core < 0)
			result->stopped_core = (int)x;
	}
	if (result->stopped_core >= 0) {
		explain_stop(f, (uint32_t)result->stopped_core, mem,
		    word, own_idle, result);
		return (false);
	}
	if (result->executed == 0)
		return (false);

	for (uint32_t x = 0; x < f->cores && samples != NULL; x++) {
		seq_samples_t taken;
		seq_group_state_t decided, sampled;
		cm2_seq_skew_t skew;

		if ((result->executed & (1u << x)) == 0)
			continue;
		taken = samples[x];
		taken.taken &= result->needed[x] | SEQ_SAMPLE_ERRORS;
		if (taken.taken == 0)
			continue;
		seq_group_state_form(&result->delta[x].next,
		    &result->fx[x].lines, &decided);
		seq_compute(&f->env, x, &mem[x], word[x], own_idle[x], &taken,
		    &result->delta[x], &result->fx[x]);
		seq_group_state_form(&result->delta[x].next,
		    &result->fx[x].lines, &sampled);
		if ((result->fx[x].kinds & SEQ_FX_STOP) != 0 ||
		    !seq_group_states_in_step(&decided, &sampled, &skew)) {
			fprintf(stderr, "seq_fixture_slot: a sample changed "
			    "sequencer %u's verdict\n", (unsigned int)x);
			abort();
		}
	}

	for (uint32_t x = 0; x < f->cores; x++) {
		seq_delta_t *delta = &result->delta[x];

		if ((result->executed & (1u << x)) == 0)
			continue;
		if (!delta->pm_replaced)
			delta->next.pm_count = seq_pm_advance(&before[x],
			    &f->events, x);
		commits[x].delta = delta;
		commits[x].fx = &result->fx[x];
	}
	require_ok(seq_fixture_slot_batch(f, f->tick, result->executed,
	    commits, &stopped, &error), &error, "seq_fixture_slot");
	result->halt_samples = result->executed &
	    (uint8_t)~seq_running_mask(f->seq);
	f->tick++;
	result->committed = true;
	return (true);
}

uint64_t
seq_fixture_random(uint64_t *rng)
{
	uint64_t x = *rng;

	x ^= x << 13;
	x ^= x >> 7;
	x ^= x << 17;
	*rng = x;
	return (x);
}

/* One in n. */
static bool
one_in(uint64_t *rng, uint32_t n)
{
	return (seq_fixture_random(rng) % n == 0);
}

static uint64_t
random_bits(uint64_t *rng, uint32_t width)
{
	uint64_t value = seq_fixture_random(rng);

	return (width >= 64 ? value : value & ((UINT64_C(1) << width) - 1));
}

/*
 * A status an ALU result leaves: F zero, negative or positive, a carry
 * of either source, and shift ends defined only after a shift.
 */
static void
random_alu_status(uint64_t *rng, seq_alu_status_t *value)
{
	bzero(value, sizeof(*value));
	switch (seq_fixture_random(rng) % 3) {
	case 0:
		value->zero = true;
		break;
	case 1:
		value->negative = true;
		break;
	default:
		break;
	}
	value->carry = one_in(rng, 2);
	value->carry_from_logic = one_in(rng, 2);
	if (one_in(rng, 2)) {
		value->ram_ends_valid = true;
		value->ram0 = one_in(rng, 2);
		value->ram31 = one_in(rng, 2);
	}
}

/*
 * The trap registers, one variant at a time: the reset word pending,
 * which allows no trap; no trap pending; a pending error or forced trap
 * with its image's address; or a pending host trap, which saves none.
 */
static void
random_trap_state(uint64_t *rng, seq_core_t *core)
{
	static const uint8_t host_vectors[] = { 4, 5, 6, 7 };

	core->trap_pending = false;
	core->trap_vector = 0;
	core->trap_address = 0;
	core->reset_word_next = one_in(rng, 16);
	if (core->reset_word_next) {
		core->trap_enable = false;
		return;
	}
	switch (seq_fixture_random(rng) % 4) {
	case 0:
		core->trap_pending = true;
		core->trap_vector = SEQ_TRAP_VECTOR_ERROR;
		core->trap_address = (uint32_t)random_bits(rng, 18);
		break;
	case 1:
		core->trap_pending = true;
		core->trap_vector = SEQ_TRAP_VECTOR_FORCED;
		core->trap_address = (uint32_t)random_bits(rng, 18);
		break;
	case 2:
		core->trap_pending = true;
		core->trap_vector = host_vectors[seq_fixture_random(rng) %
		    CM2_NITEMS(host_vectors)];
		break;
	default:
		break;
	}
}

/*
 * UCSR0's written bits and the run state: the free bits at random, then
 * one run-state variant (running; halted; in RESET; held at a
 * breakpoint) and one error variant (latches as they fell, or RESET
 * ERROR with every latch clear).
 */
static void
random_control_state(uint64_t *rng, bool running, seq_core_t *core)
{
	uint32_t free_bits = SEQ_UCSR0_WRITTEN_BITS & ~(SEQ_UCSR0_RUN |
	    SEQ_UCSR0_RESET | SEQ_UCSR0_DIAGNOSTIC | SEQ_UCSR0_RESET_ERROR);

	core->ucsr0_written = (uint32_t)seq_fixture_random(rng) & free_bits;
	core->ucsr1_latched = (uint32_t)seq_fixture_random(rng) &
	    SEQ_UCSR1_LATCHES;
	if (one_in(rng, 8)) {
		core->ucsr0_written |= SEQ_UCSR0_RESET_ERROR;
		core->ucsr1_latched = 0;
	}
	core->host_trap = one_in(rng, 2) ? 0 : (uint8_t)(SEQ_TRAP_VECTOR_HOST +
	    seq_fixture_random(rng) % 4);

	core->breakpoint_held = false;
	core->slots_running = 0;
	if (running) {
		core->ucsr0_written |= SEQ_UCSR0_RUN;
		if (one_in(rng, 64))
			core->ucsr0_written |= SEQ_UCSR0_DIAGNOSTIC;
		core->slots_running = (uint8_t)(seq_fixture_random(rng) % 4);
		return;
	}
	switch (seq_fixture_random(rng) % 3) {
	case 0:
		break;
	case 1:
		core->ucsr0_written |= SEQ_UCSR0_RUN | SEQ_UCSR0_RESET;
		break;
	default:
		core->ucsr0_written |= SEQ_UCSR0_RUN;
		core->breakpoint_held = true;
		break;
	}
}

/*
 * A legal core: the schema's field table gives every register a value
 * within its bounds; then each group of registers that a relation or a
 * check hook ties together is assigned whole from one of the states a
 * run produces, and a core under RESET takes its reset image. The
 * pending output word is left clear: it needs full output chips, which
 * the caller decides. The result is checked, so a relation no group
 * covers fails here.
 */
void
seq_fixture_random_core(uint64_t *rng, uint32_t scratch_words, bool running,
    seq_core_t *core)
{
	schema_rng_t walk_rng = { .state = seq_fixture_random(rng) };
	const schema_walk_t walk = { .rng = &walk_rng,
	    .draw = SCHEMA_DRAW_RANDOM };
	seq_params_t params = { .cores = 1, .scratch_words = scratch_words };
	cm2_error_t error = { 0 };

	bzero(core, sizeof(*core));
	schema_random(&walk, seq_core_fields, SEQ_CORE_FIELD_COUNT, core);
	random_alu_status(rng, &core->status);
	core->scratch_counter = (uint16_t)(seq_fixture_random(rng) %
	    scratch_words);
	random_trap_state(rng, core);
	random_control_state(rng, running, core);
	core->ofifo_pending = 0;
	core->ofifo_pending_valid = false;
	core->ofifo_pending_parity_ok = false;
	core->ofifo_pending_quarter = 0;
	if ((core->ucsr0_written & SEQ_UCSR0_RESET) != 0) {
		seq_core_t image;

		seq_reset_image(core, &image);
		*core = image;
	}

	if (seq_core_check(core, &params, &error) != CM2_OK) {
		fprintf(stderr, "seq_fixture_random_core: %s\n",
		    error.message);
		abort();
	}
}

void
seq_fixture_random_word(uint64_t *rng, cm2_microword_t *raw)
{
	for (int k = 0; k < 4; k++)
		raw->word[k] = (uint32_t)seq_fixture_random(rng);
	for (int id = 0; id < MICROWORD_FIELD_COUNT; id++) {
		const microword_field_info_t *info = &microword_fields[id];
		uint32_t value;

		if (!one_in(rng, 16) && info->kind == MICROWORD_KIND_ENUM &&
		    info->ncodes > 0) {
			value = info->codes[seq_fixture_random(rng) %
			    info->ncodes].value;
			(void)microword_field_set(raw, (microword_field_id_t)id,
			    value);
		}
		if (!one_in(rng, 16) && info->kind == MICROWORD_KIND_SPARE)
			(void)microword_field_set(raw, (microword_field_id_t)id,
			    0);
	}
	(void)microword_field_set(raw, MICROWORD_FIELD_BREAKPOINT,
	    one_in(rng, 32) ? 1 : 0);
	if (!one_in(rng, 32))
		microword_set_parity(raw);
}

/* A FIFO count: empty, full, near the half-full threshold, or any. */
static uint32_t
random_fifo_count(uint64_t *rng)
{
	static const uint32_t edges[] = { 0, 1, 255, 256, 257, 511, 512 };

	if (one_in(rng, 2))
		return (edges[seq_fixture_random(rng) % CM2_NITEMS(edges)]);
	return ((uint32_t)(seq_fixture_random(rng) % (SEQ_FIFO_DEPTH + 1)));
}

/* A form's input FIFO, replaced by count random words. */
static void
random_fifo(uint64_t *rng, seq_fifo_copy_t *fifo, uint32_t count)
{
	bzero(fifo, sizeof(*fifo));
	fifo->count = count;
	for (uint32_t i = 0; i < count; i++) {
		fifo->word[i].data = (uint32_t)seq_fixture_random(rng);
		fifo->word[i].parity_ok = !one_in(rng, 16);
	}
}

/* A form's output FIFO, replaced by count random words and tags. */
static void
random_ofifo(uint64_t *rng, seq_ofifo_copy_t *fifo, uint32_t count)
{
	bzero(fifo, sizeof(*fifo));
	fifo->count = count;
	for (uint32_t i = 0; i < count; i++) {
		fifo->word[i].data = (uint32_t)seq_fixture_random(rng);
		fifo->word[i].parity_ok = !one_in(rng, 16);
		fifo->word[i].quarter = (uint8_t)(seq_fixture_random(rng) & 3);
	}
}

/*
 * Whether a core can hold a pending output word beside output chips of
 * ofifo_count words, as a run leaves it: a word becomes pending only
 * when a push finds the chips full, the push leaves no half held, and a
 * reset clears it.
 */
static bool
can_hold_pending_word(const seq_core_t *core, uint32_t ofifo_count)
{
	return (ofifo_count == SEQ_FIFO_DEPTH &&
	    core->ofifo_held == SEQ_OFIFO_HELD_NONE &&
	    (core->ucsr0_written & SEQ_UCSR0_RESET) == 0);
}

/* A core under RESET has empty FIFOs, as a reset leaves them. */
void
seq_fixture_random_form(seq_form_t *form, uint32_t core, uint64_t *rng)
{
	seq_core_t *registers = &form->core[core];
	cm2_microword_t raw;
	uint32_t ififo_count, ofifo_count;
	bool in_reset;

	seq_fixture_random_core(rng, form->scratch_words, !one_in(rng, 4),
	    registers);
	in_reset = (registers->ucsr0_written & SEQ_UCSR0_RESET) != 0;
	ififo_count = in_reset ? 0 : random_fifo_count(rng);
	ofifo_count = in_reset ? 0 : random_fifo_count(rng);
	if (can_hold_pending_word(registers, ofifo_count) && one_in(rng, 2)) {
		registers->ofifo_pending = (uint32_t)seq_fixture_random(rng);
		registers->ofifo_pending_valid = true;
		registers->ofifo_pending_parity_ok = !one_in(rng, 16);
		registers->ofifo_pending_quarter =
		    (uint8_t)(seq_fixture_random(rng) & 3);
	}
	random_fifo(rng, &form->ififo[core], ififo_count);
	random_ofifo(rng, &form->ofifo[core], ofifo_count);
	for (uint32_t i = 0; i < form->scratch_words; i++) {
		form->scratch[core][i].data = (uint32_t)seq_fixture_random(rng);
		form->scratch[core][i].parity_ok = !one_in(rng, 64);
	}
	for (uint32_t i = 0; i < 16; i++) {
		seq_fixture_random_word(rng, &raw);
		seq_form_put(form, core,
		    (uint16_t)(registers->next_address + i), &raw);
	}
}

void
seq_fixture_randomize(seq_fixture_t *f, uint64_t *rng)
{
	seq_fixture_restore_open(f);
	for (uint32_t x = 0; x < f->cores; x++)
		seq_fixture_random_form(f->form, x, rng);
	(void)seq_fixture_restore_close(f);
}

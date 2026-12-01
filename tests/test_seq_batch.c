/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The commit batches, through the batch operations that alone open
 * them: seq_slot_batch(), seq_host_batch(), seq_skip_batch(), each
 * entered through the entry funnel as its entry point enters it, and
 * seq_restore_state(). Each runs its batch whole and returns with none
 * open, a refusal after its open included. What a caller can still
 * misuse is refused with CM2_ERR_INTERNAL, changes nothing and fails the
 * sequencer, so each misuse runs on a machine of its own: a restore of a
 * sequencer an entry point has entered, and batches whose keys or masks
 * are wrong. The relations beyond the registers close the file: at a
 * restore's end they are bad input, at a host operation's end a bug that
 * stops the process. The sequencer's creation, its budget refusal and
 * its destruction come last. tests/test_seq_state.c covers the saved
 * form and the restore's parse.
 */

#include <sys/types.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/budget.h>

#include "core/warning.h"
#include "harness.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/seq_fixture.h"
#include "support/seq_rig.h"
#include "support/seq_form.h"

#define FIELD(name, value)	{ MICROWORD_FIELD_##name, (value) }
/* A word of the given fields over CONT, NO-BOUNDS and LIT-VERT NA. */
#define PUT(f, core, addr, ...)						\
	put_word((f), (core), (addr),					\
	    (const seq_field_value_t[]){ __VA_ARGS__ },			\
	    sizeof((const seq_field_value_t[]){ __VA_ARGS__ }) /	\
	    sizeof(seq_field_value_t))
#define JUMP(target)							\
	FIELD(SEQ_I, MICROWORD_SEQ_I_CJP), FIELD(INVT_BR, 1),		\
	FIELD(NA_SF, (target))
#define MAX_FIELDS	16

static void
put_word(seq_fixture_t *f, uint32_t core, uint16_t addr,
    const seq_field_value_t *fields, size_t n)
{
	seq_field_value_t all[MAX_FIELDS] = {
		FIELD(SEQ_I, MICROWORD_SEQ_I_CONT),
		FIELD(BOUND_CHK, MICROWORD_BOUND_CHK_NO_BOUNDS),
		FIELD(LIT_VERT, MICROWORD_LIT_VERT_NA),
		FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	};
	size_t defaults = 4;

	if (n > MAX_FIELDS - defaults)
		abort();
	memcpy(all + defaults, fields, n * sizeof(*fields));
	seq_fixture_put(f, core, addr, all, defaults + n);
}

static bool
open_fixture(test_context_t *context, seq_fixture_t *f, uint32_t cores)
{
	cm2_error_t error = { 0 };

	return (TEST_REQUIRE_STATUS(context, seq_fixture_init(f, cores,
	    context->fastpaths, &error), CM2_OK, &error));
}

static seq_core_t
core_of(const seq_fixture_t *f, uint32_t core)
{
	return (seq_fixture_core(f, core));
}

/* By value: a seq_core_t has padding, whose bytes no assignment defines. */
static bool
same_core(const seq_fixture_t *f, uint32_t core, const seq_core_t *c)
{
	return (!seq_core_differs(c, seq_core(f->seq, core), NULL,
	    CM2_SCHEMA_COMPARED, NULL));
}

/* Core c held in reset, RUN set: its reset image, as a reset leaves it. */
static seq_core_t
held_in_reset(const seq_core_t *c)
{
	seq_core_t written = *c, image;

	written.ucsr0_written |= SEQ_UCSR0_RUN | SEQ_UCSR0_RESET;
	written.slots_running = 0;
	seq_reset_image(&written, &image);
	return (image);
}

/* Core x's slot computed from committed state with no sample. */
static void
compute_core(seq_fixture_t *f, uint32_t x, seq_delta_t *delta,
    seq_effects_t *fx)
{
	const seq_samples_t none = { .taken = 0 };
	const seq_core_t *core = seq_core(f->seq, x);
	seq_memories_view_t mem = seq_fixture_memories(f, x);
	microword_t scratch;
	const microword_t *w;

	w = seq_fetch(&mem, core->next_address, f->fastpaths, &scratch);
	seq_compute(&f->env, x, &mem, w, seq_own_idle(f->array, core, w),
	    &none, delta, fx);
}

/*
 * A host operation of kind on members, every other member zero; a POP's
 * source is its lowest member.
 */
static seq_host_batch_t
host_op(cm2_seq_op_kind_t kind, uint8_t members)
{
	seq_host_batch_t batch;

	bzero(&batch, sizeof(batch));
	batch.kind = kind;
	batch.cores = members;
	batch.source = members == 0 ? -1 : (int8_t)(ffs(members) - 1);
	return (batch);
}

/* What a case of test_restore_needs_fresh runs before its restore. */
typedef enum used_by {
	USED_BY_HOST,		/* a host operation that changes nothing */
	USED_BY_SLOT,		/* a slot, which finds no core running */
	USED_BY_SKIP,		/* a skip's batch that covers no core */
	USED_BY_RESTORE		/* a finished restore */
} used_by_t;

/*
 * Restore f's machine from its own saved form, as a fixture restore
 * would but into f->seq itself; the restore's status.
 */
static cm2_status_t
restore_own_form(seq_fixture_t *f, cm2_error_t *error)
{
	seq_form_bytes_t saved = { 0 };
	cm2_status_t status;
	seq_form_t *form;
	bool stopped;

	form = seq_form_take(f->seq);
	seq_form_encode(form, &saved);
	status = seq_restore_state(f->seq, &f->machine, saved.bytes,
	    saved.length, &stopped, error);
	seq_form_bytes_free(&saved);
	seq_form_free(form);
	return (status);
}

/* Enter f's fresh machine once, as used names. */
static void
use_machine(test_context_t *context, seq_fixture_t *f, used_by_t used)
{
	seq_core_t registers[CM2_ARRAY_MAX_SECTIONS];
	seq_host_batch_t batch = host_op(CM2_SEQ_WRITE, 0);
	cm2_error_t error = { 0 };
	seq_slot_result_t result;
	seq_host_done_t done;
	bool stopped;

	bzero(registers, sizeof(registers));
	switch (used) {
	case USED_BY_HOST:
		TEST_CHECK_STATUS(context, seq_fixture_host_batch(f, &batch,
		    &done, &stopped, &error), CM2_OK, &error);
		return;
	case USED_BY_SLOT:
		TEST_CHECK_STATUS(context, seq_slot(f->seq, &f->machine,
		    &result, &error), CM2_OK, &error);
		TEST_CHECK(context, result.outcome == SEQ_HALTED,
		    "the slot found no core running");
		return;
	case USED_BY_SKIP:
		TEST_CHECK_STATUS(context, seq_fixture_skip_batch(f, 1, 0,
		    registers, &error), CM2_OK, &error);
		return;
	case USED_BY_RESTORE:
		TEST_CHECK_STATUS(context, restore_own_form(f, &error), CM2_OK,
		    &error);
		return;
	}
	abort();
}

/*
 * A restore takes a sequencer fresh from seq_create(). Once any entry
 * point has entered it, even one that changed nothing (a slot that found
 * no core running, a host operation without members, a skip covering no
 * core) or a finished restore, seq_restore_state() fails with
 * CM2_ERR_INTERNAL, opens no batch and leaves the sequencer failed.
 */
static void
test_restore_needs_fresh(test_context_t *context)
{
	static const struct {
		const char	*name;
		used_by_t	 used;
	} cases[] = {
		{ "a host operation", USED_BY_HOST },
		{ "a slot", USED_BY_SLOT },
		{ "a skip", USED_BY_SKIP },
		{ "a finished restore", USED_BY_RESTORE },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_error_t error = { 0 };
		seq_fixture_t f;

		if (!open_fixture(context, &f, 1))
			return;
		use_machine(context, &f, cases[i].used);
		TEST_CHECK(context, seq_failure(f.seq) == NULL, "%s failed the "
		    "sequencer", cases[i].name);
		TEST_CHECK_STATUS(context, restore_own_form(&f, &error),
		    CM2_ERR_INTERNAL, &error);
		TEST_CHECK(context, strstr(error.message, "has run since its "
		    "creation") != NULL && seq_failure(f.seq) != NULL &&
		    !seq_batch_is_open(f.seq), "after %s: %s", cases[i].name,
		    error.message);
		seq_fixture_fini(&f);
	}
}

/*
 * A slot's batch: a slot that holds a core ends with the held core's
 * halt sample, and the host write that releases it follows; two cores
 * commit in one batch; a batch whose executed mask is not the running
 * mask is refused at its open, changing nothing. None stays open.
 */
static void
test_slot_batch(test_context_t *context)
{
	seq_slot_commit_t commits[CM2_ARRAY_MAX_SECTIONS];
	seq_delta_t delta;
	seq_effects_t fx;
	cm2_error_t error = { 0 };
	seq_fixture_slot_t slot;
	seq_fixture_t f;
	seq_core_t c, released;
	uint8_t stopped_cores;
	bool committed, stopped;

	if (!open_fixture(context, &f, 2))
		return;
	PUT(&f, 0, 0x2ff, FIELD(SEQ_I, MICROWORD_SEQ_I_CONT));
	PUT(&f, 0, 0x300, FIELD(BREAKPOINT, 1), JUMP(0x300));
	seq_fixture_run_at(&f, 0, 0x2ff);
	committed = seq_fixture_slot(&f, NULL, &slot);
	TEST_CHECK(context, committed && core_of(&f, 0).breakpoint_held &&
	    slot.halt_samples == 0x1 && !seq_batch_is_open(f.seq), "the hold's "
	    "batch ends with the held core's halt sample: 0x%x",
	    slot.halt_samples);
	released = core_of(&f, 0);
	released.breakpoint_held = false;
	released.breakpoint_released = true;
	stopped_cores = seq_fixture_host_write(&f, 0, &released);
	TEST_CHECK(context, stopped_cores == 0 &&
	    !core_of(&f, 0).breakpoint_held, "then the release commits");

	PUT(&f, 0, 100, JUMP(100));
	PUT(&f, 1, 100, JUMP(100));
	seq_fixture_run_at(&f, 0, 100);
	seq_fixture_run_at(&f, 1, 100);
	committed = seq_fixture_slot(&f, NULL, &slot);
	TEST_CHECK(context, committed && slot.executed == 0x3 &&
	    core_of(&f, 0).slots_running != 0 &&
	    core_of(&f, 1).slots_running != 0 && !seq_batch_is_open(f.seq),
	    "both cores commit in one batch");

	compute_core(&f, 0, &delta, &fx);
	bzero(commits, sizeof(commits));
	commits[0].delta = &delta;
	commits[0].fx = &fx;
	c = core_of(&f, 0);
	TEST_CHECK_STATUS(context, seq_fixture_slot_batch(&f, f.tick, 0x1,
	    commits, &stopped, &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, strstr(error.message, "while 0x3 run") != NULL &&
	    same_core(&f, 0, &c) && !seq_batch_is_open(f.seq) &&
	    seq_failure(f.seq) != NULL, "a batch without core 1 is refused "
	    "at its open and fails the sequencer: %s", error.message);
	seq_fixture_fini(&f);
}

/*
 * A host operation's batch: one identity, every member once. A group
 * pop pops both members and reports its source's word, the lowest
 * member's or another's; a pop naming a source outside its group is
 * refused before its batch opens; a pop of empty chips pops nothing; a
 * write stores a fourth UCCSD write's word and never writes
 * slots_running; a STOP has no member and still takes a generation; a
 * write refused for a register out of range changes nothing, leaves no
 * batch open and fails the sequencer.
 */
static void
test_host_batch(test_context_t *context)
{
	seq_host_batch_t batch;
	seq_host_done_t done;
	seq_fixture_slot_t slot;
	cm2_error_t error = { 0 };
	seq_fixture_t f;
	seq_core_t c;
	uint64_t generation;
	uint8_t kept;
	bool stopped;

	if (!open_fixture(context, &f, 2))
		return;
	seq_fixture_fill(&f, 0, SEQ_FIFO_OUTPUT, 2, 0x10);
	seq_fixture_fill(&f, 1, SEQ_FIFO_OUTPUT, 2, 0x20);

	generation = *f.env.host_generation;
	batch = host_op(CM2_SEQ_POP, 0x3);
	(void)seq_fixture_host(&f, &batch, &done);
	TEST_CHECK(context, done.popped && done.word.data == 0x10 &&
	    seq_fixture_ofifo_count(&f, 0) == 1 &&
	    seq_fixture_ofifo_count(&f, 1) == 1 &&
	    *f.env.host_generation == generation + 1, "a group pop: both "
	    "members, one generation, member 0's word");
	batch.source = 1;
	(void)seq_fixture_host(&f, &batch, &done);
	TEST_CHECK(context, done.popped && done.word.data == 0x21 &&
	    seq_fixture_ofifo_count(&f, 0) == 0 &&
	    seq_fixture_ofifo_count(&f, 1) == 0, "a group pop sourced by "
	    "member 1 reports member 1's word: 0x%x",
	    (unsigned int)done.word.data);
	seq_fixture_fill(&f, 0, SEQ_FIFO_OUTPUT, 1, 0x12);

	batch = host_op(CM2_SEQ_POP, 0x1);
	(void)seq_fixture_host(&f, &batch, &done);
	(void)seq_fixture_host(&f, &batch, &done);
	TEST_CHECK(context, !done.popped && done.word.data == 0 &&
	    !done.word.parity_ok && seq_fixture_ofifo_count(&f, 0) == 0,
	    "empty chips: nothing popped, the word 0: 0x%x",
	    (unsigned int)done.word.data);

	c = core_of(&f, 0);
	c.reg2 = 0x12;
	seq_core_store_identified(f.seq, 0, &(seq_identified_t){ 0 });
	batch = host_op(CM2_SEQ_WRITE, 0x1);
	batch.registers[0] = c;
	batch.stores = 0x1;
	seq_word_build(&batch.store[0].raw, NULL, 0);
	batch.store[0].raw.word[0] = 0x1234;
	batch.store[0].address = 0x40;
	(void)seq_fixture_host(&f, &batch, &done);
	TEST_CHECK(context, core_of(&f, 0).reg2 == 0x12 &&
	    seq_fixture_memories(&f, 0).raw[0x40].word[0] == 0x1234 &&
	    seq_store_dirty(seq_core_store(f.seq, 0)) &&
	    core_of(&f, 1).reg2 == 0, "the write lands on member 0 with its "
	    "store word, which marks the store dirty");

	generation = *f.env.host_generation;
	batch = host_op(CM2_SEQ_WRITE, 0);
	(void)seq_fixture_host(&f, &batch, &done);
	TEST_CHECK(context, *f.env.host_generation == generation + 1 &&
	    !seq_batch_is_open(f.seq), "an operation without members takes "
	    "a generation");

	PUT(&f, 1, 100, JUMP(100));
	seq_fixture_run_at(&f, 1, 100);
	(void)seq_fixture_slot(&f, NULL, &slot);
	c = core_of(&f, 1);
	kept = c.slots_running;
	c.slots_running = kept == 3 ? 1 : 3;
	(void)seq_fixture_host_write(&f, 1, &c);
	TEST_CHECK(context, core_of(&f, 1).slots_running == kept, "a host "
	    "write keeps slots_running %u: %u", kept,
	    core_of(&f, 1).slots_running);

	c = core_of(&f, 0);
	c.stack_depth = SEQ_STACK_DEPTH + 1;
	batch = host_op(CM2_SEQ_WRITE, 0x1);
	batch.registers[0] = c;
	TEST_CHECK_STATUS(context, seq_fixture_host_batch(&f, &batch, &done,
	    &stopped, &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, strstr(error.message, "stack_depth") != NULL &&
	    core_of(&f, 0).stack_depth == 0 && !seq_batch_is_open(f.seq) &&
	    seq_failure(f.seq) != NULL, "the register is named, nothing "
	    "changed, no batch left open, the sequencer failed: %s",
	    error.message);
	seq_fixture_fini(&f);

	if (!open_fixture(context, &f, 2))
		return;
	generation = *f.env.host_generation;
	batch = host_op(CM2_SEQ_POP, 0x1);
	batch.source = 1;
	TEST_CHECK_STATUS(context, seq_fixture_host_batch(&f, &batch, &done,
	    &stopped, &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, strstr(error.message, "outside them") != NULL &&
	    *f.env.host_generation == generation &&
	    !seq_batch_is_open(f.seq), "a pop sourced outside its group: %s",
	    error.message);
	seq_fixture_fini(&f);
}

/*
 * A group write of UCSR0 that clears RUN on two running members is one
 * operation: one host generation, one end, which finds both stopped and
 * sets both counts of slots to 0.
 */
static void
test_group_run_clear(test_context_t *context)
{
	seq_host_batch_t batch = host_op(CM2_SEQ_WRITE, 0x3);
	seq_fixture_slot_t slot;
	seq_host_done_t done;
	seq_fixture_t f;
	uint64_t generation;
	uint8_t stopped;

	if (!open_fixture(context, &f, 2))
		return;
	PUT(&f, 0, 100, JUMP(100));
	PUT(&f, 1, 100, JUMP(100));
	seq_fixture_run_at(&f, 0, 100);
	seq_fixture_run_at(&f, 1, 100);
	(void)seq_fixture_slot(&f, NULL, &slot);
	TEST_REQUIRE(context, seq_running_mask(f.seq) == 0x3 &&
	    core_of(&f, 0).slots_running != 0 &&
	    core_of(&f, 1).slots_running != 0, "both run and count slots");
	generation = *f.env.host_generation;
	for (uint32_t x = 0; x < 2; x++) {
		batch.registers[x] = core_of(&f, x);
		batch.registers[x].ucsr0_written &= ~SEQ_UCSR0_RUN;
	}
	stopped = seq_fixture_host(&f, &batch, &done);
	TEST_CHECK(context, stopped == 0x3 && core_of(&f, 0).slots_running ==
	    0 && core_of(&f, 1).slots_running == 0, "one end stops both: "
	    "0x%x", stopped);
	TEST_CHECK(context, *f.env.host_generation == generation + 1,
	    "one host generation");
	seq_fixture_fini(&f);
}

/*
 * A host push lands only when seq_ififo_push_outcome() accepts it: the
 * chips take it, a push to 512 words is dropped, and a push while RESET
 * is set is the stop push-in-reset, leaving the chips empty.
 */
static void
test_host_push(test_context_t *context)
{
	seq_host_batch_t batch = host_op(CM2_SEQ_PUSH, 0x1);
	seq_host_done_t done;
	seq_fixture_t f;
	seq_core_t c;
	bool accepted;

	if (!open_fixture(context, &f, 1))
		return;
	accepted = seq_fixture_push(&f, 0, 5, true);
	TEST_CHECK(context, accepted && seq_fixture_ififo_count(&f, 0) == 1,
	    "a push is accepted");
	seq_fixture_fill(&f, 0, SEQ_FIFO_INPUT, SEQ_FIFO_DEPTH - 1, 6);
	accepted = seq_fixture_push(&f, 0, 5, true);
	TEST_CHECK(context, !accepted &&
	    seq_ififo_push_outcome(f.seq, 0) == CM2_SEQ_DROPPED &&
	    seq_fixture_ififo_count(&f, 0) == SEQ_FIFO_DEPTH,
	    "a push to 512 words is dropped");
	seq_fixture_fini(&f);

	if (!open_fixture(context, &f, 1))
		return;
	c = core_of(&f, 0);
	c = held_in_reset(&c);
	(void)seq_fixture_set_core(&f, 0, &c);
	batch.word.data = 5;
	batch.word.parity_ok = true;
	(void)seq_fixture_host(&f, &batch, &done);
	TEST_CHECK(context, done.outcome == CM2_SEQ_STOP &&
	    seq_fixture_ififo_count(&f, 0) == 0, "a push in reset is the stop "
	    "push-in-reset");
	seq_fixture_fini(&f);
}

/*
 * A write that sets RESET returns the pending timing record of its
 * member's section to the reset word's, and leaves another section's.
 */
static void
test_host_reset_timing(test_context_t *context)
{
	const cm2_timing_record_t slot_record = {
		.clk_cntl = 5, .ref_cntl = true, .sync_cntl = true,
		.new_page = true,
	};
	cm2_timing_record_t pending;
	seq_fixture_t f;
	seq_core_t c;

	if (!open_fixture(context, &f, 2))
		return;
	f.timing.pending[0] = slot_record;
	f.timing.pending[1] = slot_record;
	c = core_of(&f, 0);
	c.ucsr0_written |= SEQ_UCSR0_RESET;
	(void)seq_fixture_host_write(&f, 0, &c);
	pending = f.timing.pending[0];
	TEST_CHECK(context, pending.clk_cntl == 0 && !pending.ref_cntl &&
	    !pending.sync_cntl && !pending.new_page, "the reset member's "
	    "section has the reset word's record pending");
	pending = f.timing.pending[1];
	TEST_CHECK(context, pending.clk_cntl == 5 && pending.ref_cntl &&
	    pending.sync_cntl && pending.new_page, "the other section keeps "
	    "its record");
	seq_fixture_fini(&f);
}

/*
 * A skip's batch installs each covered core's 2901 register file and
 * monitor count, and nothing else of what it is handed. A skip covering
 * a core that does not run is refused at its open, and a count out of
 * range after it, the batch discarded; each, on a machine of its own,
 * changes nothing and fails the sequencer.
 */
static void
test_skip_batch(test_context_t *context)
{
	static const struct {
		const char	*name;
		uint8_t		 cores;
		uint64_t	 pm_count;
		const char	*refusal;
	} refusals[] = {
		{ "a skip covering a halted core", 0x3, 77, "while 0x1 run" },
		{ "a count out of range", 0x1, UINT64_C(1) << 40, "pm_count" },
	};
	seq_core_t registers[CM2_ARRAY_MAX_SECTIONS];
	cm2_error_t error = { 0 };
	seq_fixture_t f;
	seq_core_t c, before;

	if (!open_fixture(context, &f, 2))
		return;
	PUT(&f, 0, 100, JUMP(100));
	seq_fixture_run_at(&f, 0, 100);
	before = core_of(&f, 0);
	bzero(registers, sizeof(registers));
	registers[0] = before;
	registers[0].reg[3] = 0x120000;
	registers[0].pm_count = 77;
	registers[0].q = 0xdead;
	registers[0].next_address = 5;
	TEST_CHECK_STATUS(context, seq_fixture_skip_batch(&f, 9, 0x1,
	    registers, &error), CM2_OK, &error);
	c = core_of(&f, 0);
	TEST_CHECK(context, c.reg[3] == 0x120000 && c.pm_count == 77 &&
	    c.q == before.q && c.next_address == before.next_address &&
	    !seq_batch_is_open(f.seq), "the register file and the count "
	    "land, nothing else");
	seq_fixture_fini(&f);

	for (size_t i = 0; i < CM2_NITEMS(refusals); i++) {
		if (!open_fixture(context, &f, 2))
			return;
		PUT(&f, 0, 100, JUMP(100));
		seq_fixture_run_at(&f, 0, 100);
		before = core_of(&f, 0);
		bzero(registers, sizeof(registers));
		registers[0] = before;
		registers[0].pm_count = refusals[i].pm_count;
		TEST_CHECK_STATUS(context, seq_fixture_skip_batch(&f, 10,
		    refusals[i].cores, registers, &error), CM2_ERR_INTERNAL,
		    &error);
		TEST_CHECK(context, strstr(error.message, refusals[i].refusal) !=
		    NULL && same_core(&f, 0, &before) &&
		    !seq_batch_is_open(f.seq) && seq_failure(f.seq) != NULL,
		    "%s: %s", refusals[i].name, error.message);
		seq_fixture_fini(&f);
	}
}

/* A pending output word beside the output chips, as a test plants it. */
static void
pend_output_word(seq_core_t *c)
{
	c->ofifo_pending = 0x5150;
	c->ofifo_pending_valid = true;
	c->ofifo_pending_parity_ok = true;
	c->ofifo_held = SEQ_OFIFO_HELD_NONE;
}

/*
 * The end of a restore checks each core's registers against its chips
 * and its section's pending timing record: a pending output word beside
 * output chips holding fewer than 512 words is refused, since a word
 * becomes pending only at full chips; so are words in either FIFO of a
 * core under RESET, which a reset empties, a core under RESET off its
 * reset image, and a core under RESET whose section has another record
 * than the reset word's pending. A refusal fails the restore and
 * discards its batch; each case starts from a fresh machine.
 */
static void
test_restore_memory_relations(test_context_t *context)
{
	static const struct {
		const char	*name;
		bool		 reset;		/* the core held in reset */
		bool		 pending;	/* a pending output word */
		uint32_t	 ififo, ofifo;	/* words in the chips */
		uint8_t		 pipe_op;
		cm2_timing_record_t record;	/* the section's pending one */
		const char	*refusal;	/* NULL: the restore ends */
	} cases[] = {
		{ .name = "511 words beside a pending word", .pending = true,
		    .ofifo = 511, .refusal = "ofifo_pending_valid" },
		{ .name = "512 words beside a pending word", .pending = true,
		    .ofifo = 512 },
		{ .name = "input words under RESET", .reset = true,
		    .ififo = 1, .refusal = "input chips" },
		{ .name = "output words under RESET", .reset = true,
		    .ofifo = 1, .refusal = "output chips" },
		{ .name = "RESET off its reset image", .reset = true,
		    .pipe_op = 1, .refusal = "core[0].pipe_op" },
		{ .name = "RESET beside a pending CLK-CNTL code",
		    .reset = true, .record = { .clk_cntl = 3 },
		    .refusal = "pending timing record" },
		{ .name = "RESET beside a pending REF-CNTL",
		    .reset = true, .record = { .ref_cntl = true },
		    .refusal = "pending timing record" },
		{ .name = "RESET beside a pending SYNC-CNTL",
		    .reset = true, .record = { .sync_cntl = true },
		    .refusal = "pending timing record" },
		{ .name = "RESET beside a pending NEW PAGE",
		    .reset = true, .record = { .new_page = true },
		    .refusal = "pending timing record" },
		{ .name = "another pending record without RESET",
		    .record = { .clk_cntl = 3 } },
		{ .name = "the reset image with empty chips", .reset = true },
	};
	cm2_seq_word_t word = { .data = 7, .parity_ok = true };

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		seq_form_bytes_t saved = { 0 };
		cm2_error_t error = { 0 };
		cm2_status_t status;
		seq_form_t *form;
		seq_fixture_t f;
		seq_core_t c;
		bool stopped;

		if (!open_fixture(context, &f, 1))
			return;
		c = core_of(&f, 0);
		if (cases[i].reset)
			c = held_in_reset(&c);
		if (cases[i].pending)
			pend_output_word(&c);
		c.pipe_op = cases[i].pipe_op;
		f.timing.pending[0] = cases[i].record;
		form = seq_form_take(f.seq);
		form->core[0] = c;
		for (uint32_t n = 0; n < cases[i].ififo; n++)
			(void)seq_form_push(form, 0, SEQ_FIFO_INPUT, &word);
		for (uint32_t n = 0; n < cases[i].ofifo; n++)
			(void)seq_form_push(form, 0, SEQ_FIFO_OUTPUT, &word);
		seq_form_encode(form, &saved);
		status = seq_restore_state(f.seq, &f.machine, saved.bytes,
		    saved.length, &stopped, &error);
		seq_form_bytes_free(&saved);
		seq_form_free(form);
		if (cases[i].refusal == NULL) {
			TEST_CHECK(context, status == CM2_OK, "%s: refused: %s",
			    cases[i].name, error.message);
		} else {
			TEST_CHECK(context, status == CM2_ERR_INVALID &&
			    strstr(error.message, cases[i].refusal) != NULL,
			    "%s: not refused for %s: %s", cases[i].name,
			    cases[i].refusal, error.message);
		}
		TEST_CHECK(context, !seq_batch_is_open(f.seq), "%s: the "
		    "restore left its batch open", cases[i].name);
		seq_fixture_fini(&f);
	}
}

/* A host write of registers to one core of a fixture. */
typedef struct host_write {
	seq_fixture_t		*fixture;
	uint32_t		 core;
	const seq_core_t	*registers;
} host_write_t;

static void
write_core(void *argument)
{
	const host_write_t *write = argument;

	(void)seq_fixture_host_write(write->fixture, write->core,
	    write->registers);
}

/*
 * How a host write of registers to core alone ends, in a child: the end
 * of a host batch asserts the relations beyond the registers, so a write
 * that breaks one aborts, and one that keeps them returns.
 */
static test_child_end_t
host_write_in_child(seq_fixture_t *f, uint32_t core,
    const seq_core_t *registers)
{
	host_write_t write = { f, core, registers };

	return (test_run_child(write_core, &write));
}

/*
 * The relations hold at the end of a host operation too: a write that
 * leaves a pending output word beside output chips with room stops the
 * process there, while the same write beside full chips ends. A host
 * write with RESET set installs the reset image of what it writes and
 * empties both FIFOs, so it keeps the RESET relations itself, even when
 * RESET was already set.
 */
static void
test_host_memory_relations(test_context_t *context)
{
	seq_memories_view_t mem;
	seq_fixture_t f;
	seq_core_t c;

	if (!open_fixture(context, &f, 1))
		return;
	c = core_of(&f, 0);
	pend_output_word(&c);
	TEST_CHECK(context, host_write_in_child(&f, 0, &c) ==
	    TEST_CHILD_ABORTED, "a pending word beside empty output chips did "
	    "not stop");
	seq_fixture_fill(&f, 0, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH, 0);
	TEST_CHECK(context, host_write_in_child(&f, 0, &c) ==
	    TEST_CHILD_RETURNED, "a pending word beside full output chips did "
	    "not end");
	seq_fixture_fini(&f);

	if (!open_fixture(context, &f, 1))
		return;
	seq_fixture_fill(&f, 0, SEQ_FIFO_INPUT, 3, 3);
	seq_fixture_fill(&f, 0, SEQ_FIFO_OUTPUT, 3, 3);
	c = core_of(&f, 0);
	c.ucsr0_written |= SEQ_UCSR0_RUN | SEQ_UCSR0_RESET;
	c.pipe_op = 5;
	c.trap_enable = true;
	c.reset_word_next = false;
	(void)seq_fixture_host_write(&f, 0, &c);
	c = core_of(&f, 0);
	mem = seq_fixture_memories(&f, 0);
	TEST_CHECK(context, c.pipe_op == 0 && !c.trap_enable &&
	    c.reset_word_next && seq_fifo_count(mem.ififo) == 0 &&
	    seq_ofifo_count(mem.ofifo) == 0, "a write that sets RESET leaves "
	    "the reset image and empty chips");
	c.pipe_op = 6;
	c.breakpoint_held = true;
	(void)seq_fixture_host_write(&f, 0, &c);
	TEST_CHECK(context, core_of(&f, 0).pipe_op == 0 &&
	    !core_of(&f, 0).breakpoint_held, "a write while RESET stays set "
	    "installs the image again (seq-reset-effects)");
	seq_fixture_fini(&f);
}

static seq_params_t
small_params(cm2_warning_log_t *warnings, cm2_fastpath_set_t fastpaths)
{
	seq_params_t params;

	bzero(&params, sizeof(params));
	params.fastpaths = fastpaths;
	params.warnings = warnings;
	params.cores = 2;
	params.scratch_words = SEQ_FIXTURE_SCRATCH_WORDS;
	params.clock_hz = SEQ_FIXTURE_CLOCK_HZ;
	params.layout = CM2_LAYOUT_PRIMARY;
	params.section_chips = SEQ_RIG_SECTION_CHIPS;
	return (params);
}

/*
 * Creation charges the budget before it allocates: a limit one byte
 * short of the charge is refused with CM2_ERR_BUDGET, nothing charged;
 * the exact charge creates, and destruction returns it.
 */
static void
test_create_and_destroy(test_context_t *context)
{
	cm2_budget_limits_t limits;
	cm2_warning_log_t warnings;
	seq_params_t params;
	cm2_budget_t budget;
	cm2_error_t error = { 0 };
	uint64_t charge;
	seq_t *seq;

	cm2_warning_log_init(&warnings);
	params = small_params(&warnings, context->fastpaths);
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++)
		limits.limit[r] = CM2_BUDGET_UNLIMITED;
	cm2_budget_init(&budget, &limits);
	if (!TEST_REQUIRE_STATUS(context, seq_create(&params, &budget, &seq,
	    &error), CM2_OK, &error))
		return;
	charge = budget.used[CM2_RESOURCE_HOST_MEMORY];
	TEST_CHECK(context, charge > 0, "creation charges host memory");
	seq_destroy(seq, &budget);
	TEST_CHECK(context, budget.used[CM2_RESOURCE_HOST_MEMORY] == 0,
	    "destruction returns the charge");

	limits.limit[CM2_RESOURCE_HOST_MEMORY] = charge - 1;
	cm2_budget_init(&budget, &limits);
	seq = NULL;
	TEST_CHECK_STATUS(context, seq_create(&params, &budget, &seq, &error),
	    CM2_ERR_BUDGET, &error);
	TEST_CHECK(context, seq == NULL &&
	    budget.used[CM2_RESOURCE_HOST_MEMORY] == 0, "a refused charge "
	    "allocates and charges nothing");

	limits.limit[CM2_RESOURCE_HOST_MEMORY] = charge;
	cm2_budget_init(&budget, &limits);
	if (TEST_REQUIRE_STATUS(context, seq_create(&params, &budget, &seq,
	    &error), CM2_OK, &error))
		seq_destroy(seq, &budget);
}

static const test_case_t cases[] = {
	TEST_CASE(test_restore_needs_fresh),
	TEST_CASE(test_slot_batch),
	TEST_CASE(test_host_batch),
	TEST_CASE(test_group_run_clear),
	TEST_CASE(test_host_push),
	TEST_CASE(test_host_reset_timing),
	TEST_CASE(test_skip_batch),
	TEST_CASE(test_restore_memory_relations),
	TEST_CASE(test_host_memory_relations),
	TEST_CASE(test_create_and_destroy),
};

int
main(void)
{
	return (test_main("seq_batch", cases, CM2_NITEMS(cases)));
}

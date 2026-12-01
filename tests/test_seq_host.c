/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The sequencer's host interface (design-sequencer.md 7.2, 11.2, 11.3):
 * the outcome rule and every pair of it a planted state reaches;
 * preparation changing nothing over random states and routes; the
 * derived epoch; operations on groups; the in-step check and the
 * commit's refusal of a group out of step; the host's
 * side of the FIFOs and FIFO delivery through host operations; each
 * register's rules and provenance; the samples; and the entry funnel's
 * sticky failure as the host interface meets it.
 *
 * Every machine is the sequencer's rig (tests/support/seq_rig.h), whose
 * slots run through the real scheduler, so a slot moves the timing
 * state's next start as in a machine; host operations go through
 * tests/support/seq_rig_host.h.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/bundle_gen.h>
#include <cm2/microcode.h>

#include "harness.h"
#include "seq/microword.h"
#include "seq/seq.h"
#include "seq/seq_state_gen.h"
#include "seq/seq_units.h"
#include "support/seq_fixture.h"
#include "support/seq_form.h"
#include "support/seq_rig.h"
#include "support/seq_rig_host.h"

#define FIELD(name, value)	{ MICROWORD_FIELD_##name, (value) }
/*
 * Put a word whose fields are the arguments at addr of core, in a
 * restore of its own. Every word starts as CONT, NO-BOUNDS, LIT-VERT NA
 * and DP-DESTINATION NOP, a word that changes nothing but the next
 * address; the arguments override.
 */
#define PUT(rig, core, addr, ...)					\
	put_word((rig), (core), (addr),					\
	    (const seq_field_value_t[]){ __VA_ARGS__ },			\
	    sizeof((const seq_field_value_t[]){ __VA_ARGS__ }) /	\
	    sizeof(seq_field_value_t))
/* An unconditional jump: CJP with condition 0 inverted. */
#define JUMP(target)							\
	FIELD(SEQ_I, MICROWORD_SEQ_I_CJP), FIELD(INVT_BR, 1),		\
	FIELD(NA_SF, (target))
#define MAX_FIELDS	16

/*
 * Where the tests plant the two-word copy loop of IF-TO-OF-FOREVER
 * (companion 4.5): a synthetic address, apart from every other word they
 * plant; the loop's behavior does not depend on it.
 */
#define COPY_LOOP	UINT32_C(0x3000)

/* Every outcome as a bit, for the outcome rule's table. */
#define OUT_A	(1u << CM2_SEQ_ACCEPTED)
#define OUT_D	(1u << CM2_SEQ_DROPPED)
#define OUT_W	(1u << CM2_SEQ_WAIT)
#define OUT_S	(1u << CM2_SEQ_STOP)
#define OUT_N	(1u << CM2_SEQ_NO_TARGET)
#define OUTCOMES	5

static void
put_word(seq_rig_t *rig, uint32_t core, uint16_t addr,
    const seq_field_value_t *fields, size_t n)
{
	seq_field_value_t all[MAX_FIELDS] = {
		FIELD(SEQ_I, MICROWORD_SEQ_I_CONT),
		FIELD(BOUND_CHK, MICROWORD_BOUND_CHK_NO_BOUNDS),
		FIELD(LIT_VERT, MICROWORD_LIT_VERT_NA),
		FIELD(DP_DESTINATION, MICROWORD_DP_DESTINATION_NOP),
	};
	size_t defaults = 4;
	cm2_microword_t raw;

	if (n > MAX_FIELDS - defaults)
		abort();
	memcpy(all + defaults, fields, n * sizeof(*fields));
	seq_word_build(&raw, all, defaults + n);
	seq_rig_put(rig, core, addr, &raw);
}

/* A rig of the case's fast paths, without a microcycle limit. */
static bool
open_rig(test_context_t *context, seq_rig_t *rig, uint32_t cores,
    bool strict)
{
	seq_rig_params_t params = {
		.fastpaths = context->fastpaths,
		.cores = cores,
		.microcycles = CM2_BUDGET_UNLIMITED,
		.strict = strict,
	};
	cm2_error_t error = { 0 };

	return (TEST_REQUIRE_STATUS(context, seq_rig_create(rig, &params,
	    &error), CM2_OK, &error));
}

static seq_core_t
core_of(const seq_rig_t *rig, uint32_t core)
{
	return (*seq_core(rig->seq, core));
}

/* Install registers as core's, in a restore of its own. */
static void
set_core(seq_rig_t *rig, uint32_t core, const seq_core_t *registers)
{
	seq_rig_set_core(rig, core, registers);
}

/* Start core at addr with no reset word pending, in a restore. */
static void
run_at(seq_rig_t *rig, uint32_t core, uint16_t addr)
{
	seq_core_t c = core_of(rig, core);

	c.ucsr0_written |= SEQ_UCSR0_RUN;
	c.ucsr0_written &= ~SEQ_UCSR0_RESET;
	c.reset_word_next = false;
	c.next_address = addr;
	set_core(rig, core, &c);
}

/* The message of the stop the rig's sequencer raised, or "" for none. */
static const char *
raised_message(const seq_rig_t *rig)
{
	const char *text = seq_stop_text(rig->seq);

	return (text != NULL ? text : "");
}

/* Put core in reset, as a write setting RESET leaves it, in a restore. */
static void
reset_core(seq_rig_t *rig, uint32_t core)
{
	seq_core_t c = core_of(rig, core), image;

	c.ucsr0_written |= SEQ_UCSR0_RESET;
	seq_reset_image(&c, &image);
	set_core(rig, core, &image);
}

/* Set core's register mode, UCSR0 bits 14:13, in a restore. */
static void
set_mode(seq_rig_t *rig, uint32_t core, uint32_t mode)
{
	seq_core_t c = core_of(rig, core);

	c.ucsr0_written &= ~(UINT32_C(3) << SEQ_UCSR0_REGISTER_MODE_SHIFT);
	c.ucsr0_written |= mode << SEQ_UCSR0_REGISTER_MODE_SHIFT;
	set_core(rig, core, &c);
}

/*
 * Append count words with good parity, data first_data, first_data + 1
 * and so on, to one of core's FIFOs, in a restore of their own.
 */
static void
fill(seq_rig_t *rig, uint32_t core, seq_fifo_which_t which, uint32_t count,
    uint32_t first_data)
{
	cm2_seq_word_t word = { .parity_ok = true };

	seq_rig_restore_open(rig);
	for (uint32_t i = 0; i < count; i++) {
		word.data = first_data + i;
		if (!seq_form_push(rig->form, core, which, &word)) {
			fprintf(stderr, "fill: sequencer %u's FIFO is full\n",
			    (unsigned int)core);
			abort();
		}
	}
	(void)seq_rig_restore_close(rig);
}

static uint32_t
fifo_count(const seq_rig_t *rig, uint32_t core, seq_fifo_which_t which)
{
	seq_memories_view_t mem;

	seq_memories_view(rig->seq, core, &mem);
	if (which == SEQ_FIFO_INPUT)
		return (seq_fifo_count(mem.ififo));
	return (seq_ofifo_count(mem.ofifo));
}

/* A FIFO's word offset places after the oldest; 0 past its words. */
static cm2_seq_word_t
fifo_word(const seq_rig_t *rig, uint32_t core, seq_fifo_which_t which,
    uint32_t offset)
{
	cm2_seq_word_t word = { 0 };
	seq_ofifo_word_t output;
	seq_memories_view_t mem;

	seq_memories_view(rig->seq, core, &mem);
	if (which == SEQ_FIFO_INPUT) {
		(void)seq_fifo_peek(mem.ififo, offset, &word);
		return (word);
	}
	if (seq_ofifo_peek(mem.ofifo, offset, &output)) {
		word.data = output.data;
		word.parity_ok = output.parity_ok;
	}
	return (word);
}

/* The quarter tag of core's oldest output word; core's chips hold one. */
static uint8_t
output_tag(const seq_rig_t *rig, uint32_t core)
{
	seq_ofifo_word_t oldest;
	seq_memories_view_t mem;

	seq_memories_view(rig->seq, core, &mem);
	if (!seq_ofifo_peek(mem.ofifo, 0, &oldest))
		abort();
	return (oldest.quarter);
}

/* Prepare host's operation at the rig's cut. */
static cm2_seq_prepared_t
prepare(const seq_rig_t *rig, uint32_t host, cm2_seq_op_kind_t kind,
    cm2_seq_reg_t reg, uint32_t data)
{
	cm2_seq_op_t op = seq_host_op(host, kind, reg, data);
	cm2_seq_prepared_t prepared;

	seq_host_prepare(rig->seq, &rig->env, &op, &prepared);
	return (prepared);
}

static cm2_status_t
commit(seq_rig_t *rig, const cm2_seq_prepared_t *prepared,
    cm2_seq_committed_t *committed, cm2_error_t *error)
{
	return (cm2_seq_commit(rig->seq, &rig->env, prepared, committed,
	    error));
}

/* Prepare and commit host's operation, which must succeed. */
static bool
host_op(test_context_t *context, seq_rig_t *rig, uint32_t host,
    cm2_seq_op_kind_t kind, cm2_seq_reg_t reg, uint32_t data,
    cm2_seq_prepared_t *prepared, cm2_seq_committed_t *committed)
{
	cm2_error_t error = { 0 };

	*prepared = prepare(rig, host, kind, reg, data);
	return (TEST_REQUIRE_STATUS(context, commit(rig, prepared, committed,
	    &error), CM2_OK, &error));
}

/* A host register read's reply data, committed. */
static uint32_t
read_reg(test_context_t *context, seq_rig_t *rig, uint32_t host,
    cm2_seq_reg_t reg)
{
	cm2_seq_prepared_t p;
	cm2_seq_committed_t c;

	(void)host_op(context, rig, host, CM2_SEQ_READ, reg, 0, &p, &c);
	return (p.reply.data);
}

static uint64_t
digest(const seq_rig_t *rig)
{
	return (seq_host_state_digest(rig->seq, &rig->env));
}

/* Host 0 writes W = writers and reads source, by the direct bit or not. */
static void
join(seq_rig_t *rig, uint32_t host, uint8_t writers, int8_t source,
    bool direct)
{
	seq_host_route(&rig->route, host, writers, source, direct);
}

/* Host 0 reaches core 0 alone, which it reads by the direct bit. */
static void
attach_one(seq_rig_t *rig)
{
	join(rig, 0, 0x1, 0, true);
}

/* Whether two cores' registers are equal, by the schema's comparison. */
static bool
same_core(const seq_core_t *a, const seq_core_t *b)
{
	return (!seq_core_differs(a, b, NULL, CM2_SCHEMA_COMPARED, NULL));
}

/* A writer that counts the bytes it is given. */
static void
count_sink(void *self, const uint8_t *bytes, size_t length)
{
	size_t *count = self;

	(void)bytes;
	*count += length;
}

/*
 * No saved form holds a stop record, so seq_save() of the rig's stopped
 * sequencer is refused, naming the stop, and writes nothing.
 */
static void
check_save_refused(test_context_t *context, const seq_rig_t *rig,
    const char *stop)
{
	size_t written = 0;
	cm2_schema_writer_t writer = { .sink = count_sink, .self = &written };
	cm2_error_t error = { 0 };

	TEST_CHECK_STATUS(context, seq_save(rig->seq, &writer, &error),
	    CM2_ERR_INVALID, &error);
	TEST_CHECK(context, strstr(error.message, stop) != NULL &&
	    written == 0, "the save of a sequencer stopped by %s: %s, %zu "
	    "bytes written", stop, error.message, written);
}

/* Whether the rig's array has recorded no inference. */
static bool
nothing_recorded(const seq_rig_t *rig)
{
	cm2_inference_record_t record;

	cm2_array_inferences(rig->array, &record);
	return (cm2_inference_record_empty(&record));
}

static bool
failed_with(const seq_rig_t *rig, const char *text)
{
	const cm2_error_t *failure = seq_failure(rig->seq);

	return (failure != NULL && strstr(failure->message, text) != NULL);
}

static const char *const kind_names[] = { "PUSH", "POP", "READ", "WRITE" };
static const char *const reg_names[] = { "UCSR0", "UCSR1", "UCCSA", "UCCSD" };

/*
 * The outcome rule, cm2_seq_outcome_allowed(), against the table of
 * design-sequencer.md 7.2: any operation ACCEPTED or NO_TARGET, only a
 * PUSH DROPPED, only a POP WAIT, and only a PUSH or a READ or WRITE of
 * UCCSA or UCCSD STOP; a PUSH's and a POP's register plays no part.
 */
static const struct {
	cm2_seq_op_kind_t	kind;
	cm2_seq_reg_t		reg;
	uint32_t		admitted;
} outcome_table[] = {
	{ CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, OUT_A | OUT_D | OUT_S | OUT_N },
	{ CM2_SEQ_PUSH, CM2_SEQ_REG_UCCSD, OUT_A | OUT_D | OUT_S | OUT_N },
	{ CM2_SEQ_POP, CM2_SEQ_REG_UCSR0, OUT_A | OUT_W | OUT_N },
	{ CM2_SEQ_POP, CM2_SEQ_REG_UCCSA, OUT_A | OUT_W | OUT_N },
	{ CM2_SEQ_READ, CM2_SEQ_REG_UCSR0, OUT_A | OUT_N },
	{ CM2_SEQ_READ, CM2_SEQ_REG_UCSR1, OUT_A | OUT_N },
	{ CM2_SEQ_READ, CM2_SEQ_REG_UCCSA, OUT_A | OUT_S | OUT_N },
	{ CM2_SEQ_READ, CM2_SEQ_REG_UCCSD, OUT_A | OUT_S | OUT_N },
	{ CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0, OUT_A | OUT_N },
	{ CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSA, OUT_A | OUT_S | OUT_N },
	{ CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSD, OUT_A | OUT_S | OUT_N },
};

static void
test_outcome_rule(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(outcome_table); i++) {
		cm2_seq_op_t op = seq_host_op(0, outcome_table[i].kind,
		    outcome_table[i].reg, 0);

		for (uint32_t o = 0; o < OUTCOMES; o++) {
			bool expected = (outcome_table[i].admitted &
			    (1u << o)) != 0;

			TEST_CHECK(context, cm2_seq_outcome_allowed(&op,
			    (cm2_seq_outcome_t)o) == expected, "%s %s, "
			    "outcome %u: expected %d", kind_names[op.kind],
			    reg_names[op.reg], (unsigned int)o, expected);
		}
	}
}

/*
 * Make a fresh rig of one core give op the outcome: host 0 reaches core
 * 0 unless the outcome is NO_TARGET; a pop finds a word for ACCEPTED;
 * full input chips drop a push; a push stops in reset, a UCCSA access
 * under register mode 3, a UCCSD access while the core runs.
 */
static void
plant(seq_rig_t *rig, const cm2_seq_op_t *op, cm2_seq_outcome_t outcome)
{
	if (outcome != CM2_SEQ_NO_TARGET)
		attach_one(rig);
	switch (outcome) {
	case CM2_SEQ_ACCEPTED:
		if (op->kind == CM2_SEQ_POP)
			fill(rig, 0, SEQ_FIFO_OUTPUT, 1, 7);
		return;
	case CM2_SEQ_DROPPED:
		fill(rig, 0, SEQ_FIFO_INPUT, SEQ_FIFO_DEPTH, 1);
		return;
	case CM2_SEQ_STOP:
		if (op->kind == CM2_SEQ_PUSH) {
			reset_core(rig, 0);
		} else if (op->reg == CM2_SEQ_REG_UCCSA) {
			set_mode(rig, 0, SEQ_REGISTER_MODE_UNKNOWN);
		} else {
			PUT(rig, 0, 0x100, JUMP(0x100));
			run_at(rig, 0, 0x100);
		}
		return;
	case CM2_SEQ_WAIT:
	case CM2_SEQ_NO_TARGET:
		return;
	}
	abort();
}

/*
 * Planted states reach every pair the rule admits, so the rule and the
 * preparation cannot drift apart: each preparation's outcome is the
 * planted one, and the rule admits it. Only an accepted POP or READ
 * names an answering member: a POP that waits, a READ that stops, an
 * operation without a target and every PUSH and WRITE name none.
 */
static void
test_outcomes_reached(test_context_t *context)
{
	for (size_t i = 0; i < CM2_NITEMS(outcome_table); i++) {
		cm2_seq_op_t op = seq_host_op(0, outcome_table[i].kind,
		    outcome_table[i].reg, 0);

		for (uint32_t o = 0; o < OUTCOMES; o++) {
			cm2_seq_prepared_t prepared;
			seq_rig_t rig;
			bool answers;

			if ((outcome_table[i].admitted & (1u << o)) == 0)
				continue;
			if (!open_rig(context, &rig, 1, false))
				return;
			plant(&rig, &op, (cm2_seq_outcome_t)o);
			seq_host_prepare(rig.seq, &rig.env, &op, &prepared);
			TEST_CHECK(context, prepared.outcome ==
			    (cm2_seq_outcome_t)o && cm2_seq_outcome_allowed(&op,
			    prepared.outcome), "%s %s: planted outcome %u, "
			    "prepared %u", kind_names[op.kind],
			    reg_names[op.reg], (unsigned int)o,
			    (unsigned int)prepared.outcome);
			answers = o == CM2_SEQ_ACCEPTED &&
			    (op.kind == CM2_SEQ_POP || op.kind == CM2_SEQ_READ);
			TEST_CHECK(context, prepared.source == (answers ? 0 : -1),
			    "%s %s, outcome %u: answering member %d",
			    kind_names[op.kind], reg_names[op.reg],
			    (unsigned int)o, (int)prepared.source);
			seq_rig_destroy(&rig);
		}
	}
}

/*
 * A random route over cores: a random partition into groups; for each
 * host no target, a write group alone, a write group read through its
 * lowest member without the direct bit, or a write group or none with
 * a direct read of any core.
 */
static void
random_route(cm2_nexus_route_t *route, uint32_t cores, uint64_t *rng)
{
	uint32_t id[CM2_ARRAY_MAX_SECTIONS];
	uint8_t group;

	bzero(route, sizeof(*route));
	for (uint32_t x = 0; x < cores; x++)
		id[x] = (uint32_t)(seq_fixture_random(rng) % (x + 1));
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		route->group[x] = (uint8_t)(1u << x);
		if (x >= cores)
			continue;
		group = 0;
		for (uint32_t m = 0; m < cores; m++) {
			if (id[m] == id[x])
				group |= (uint8_t)(1u << m);
		}
		route->group[x] = group;
	}
	for (uint32_t h = 0; h < CM2_NEXUS_HOSTS; h++) {
		uint32_t core = (uint32_t)(seq_fixture_random(rng) % cores);

		route->read_source[h] = -1;
		switch (seq_fixture_random(rng) % 4) {
		case 0:
			break;
		case 1:
			route->write_group[h] = route->group[core];
			break;
		case 2:
			route->write_group[h] = route->group[core];
			route->read_source[h] =
			    (int8_t)(ffs(route->group[core]) - 1);
			break;
		default:
			if (seq_fixture_random(rng) % 2 == 0)
				route->write_group[h] = route->group[core];
			route->read_source[h] =
			    (int8_t)(seq_fixture_random(rng) % cores);
			route->direct[h] = true;
			break;
		}
	}
}

/* Every core random, in one restore of a fresh sequencer. */
static void
randomize(seq_rig_t *rig, uint64_t *rng)
{
	seq_rig_restore_open(rig);
	for (uint32_t x = 0; x < rig->cores; x++)
		seq_fixture_random_form(rig->form, x, rng);
	(void)seq_rig_restore_close(rig);
}

/*
 * The cores the route gives op: W(u) for a PUSH or WRITE, the group of
 * r(u) for a POP or READ.
 */
static uint8_t
expected_cores(const cm2_nexus_route_t *route, const cm2_seq_op_t *op)
{
	int8_t r = route->read_source[op->host];

	if (op->kind == CM2_SEQ_PUSH || op->kind == CM2_SEQ_WRITE)
		return (route->write_group[op->host]);
	if (r < 0)
		return (0);
	return (route->group[r]);
}

/*
 * The member that answers op with outcome on rig, -1 for none: an
 * accepted read's alone. With the direct bit, or for a register read, it
 * is r(u); a POP without it answers from the member its group's lowest
 * member's oldest output tag names, or the lowest member when that tag
 * names a sequencer outside the group.
 */
static int8_t
expected_source(const seq_rig_t *rig, const cm2_seq_op_t *op,
    cm2_seq_outcome_t outcome)
{
	uint8_t cores = expected_cores(&rig->route, op);
	uint32_t lowest = (uint32_t)ffs(cores) - 1;
	uint8_t tag;

	if (outcome != CM2_SEQ_ACCEPTED ||
	    (op->kind != CM2_SEQ_POP && op->kind != CM2_SEQ_READ))
		return (-1);
	if (op->kind == CM2_SEQ_READ || rig->route.direct[op->host])
		return (rig->route.read_source[op->host]);
	tag = output_tag(rig, lowest);
	return ((int8_t)((cores & (1u << tag)) != 0 ? tag : lowest));
}

/*
 * Prepare op as host prepares it on rig, with random data and parity;
 * check that it reaches the cores the route gives, is NO_TARGET exactly
 * when there are none, and ends in an outcome the rule admits.
 */
static void
check_random_preparation(test_context_t *context, const seq_rig_t *rig,
    uint32_t host, cm2_seq_op_kind_t kind, cm2_seq_reg_t reg, uint64_t *rng)
{
	cm2_seq_op_t op = seq_host_op(host, kind, reg,
	    (uint32_t)seq_fixture_random(rng));
	cm2_seq_prepared_t p;
	uint8_t cores;

	op.word.parity_ok = seq_fixture_random(rng) % 2 == 0;
	seq_host_prepare(rig->seq, &rig->env, &op, &p);
	cores = expected_cores(&rig->route, &op);
	TEST_CHECK(context, p.cores == cores &&
	    p.source == expected_source(rig, &op, p.outcome) &&
	    (p.outcome == CM2_SEQ_NO_TARGET) == (cores == 0) &&
	    cm2_seq_outcome_allowed(&op, p.outcome),
	    "host %u %s %s: cores 0x%x source %d outcome %u",
	    (unsigned int)host, kind_names[kind], reg_names[reg],
	    (unsigned int)p.cores, (int)p.source, (unsigned int)p.outcome);
}

/*
 * Preparation changes nothing: over random states and random routes,
 * every operation of the outcome table from every host leaves the state
 * digest as it was (check_random_preparation() checks each one).
 */
static void
test_prepare_pure(test_context_t *context)
{
	uint64_t rng = 0x3c6ef372fe94f82b;

	for (int trial = 0; trial < 6; trial++) {
		uint32_t cores = trial % 3 == 0 ? 2 : 4;
		uint64_t before;
		seq_rig_t rig;

		if (!open_rig(context, &rig, cores, false))
			return;
		randomize(&rig, &rng);
		random_route(&rig.route, cores, &rng);
		before = digest(&rig);
		for (uint32_t host = 0; host < CM2_NEXUS_HOSTS; host++) {
			for (size_t i = 0; i < CM2_NITEMS(outcome_table); i++)
				check_random_preparation(context, &rig, host,
				    outcome_table[i].kind, outcome_table[i].reg,
				    &rng);
		}
		TEST_CHECK(context, digest(&rig) == before, "trial %d: a "
		    "preparation changed the state", trial);
		seq_rig_destroy(&rig);
	}
}

/* What runs between an epoch case's preparation and its commit. */
typedef enum epoch_event {
	EPOCH_SLOT,		/* a slot */
	EPOCH_HALTED_TIME,	/* halted time passes, as a skip moves it */
	EPOCH_OTHER_HOST,	/* another host's commit */
	EPOCH_R0,		/* an R0 commit */
	EPOCH_SECOND,		/* the same preparation, committed */
	EPOCH_COPY		/* a copy of it, committed */
} epoch_event_t;

static void
run_epoch_event(test_context_t *context, seq_rig_t *rig, epoch_event_t event,
    const cm2_seq_prepared_t *prepared)
{
	cm2_seq_prepared_t copy = *prepared, other;
	cm2_seq_committed_t committed;
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	seq_rig_end_t end;

	switch (event) {
	case EPOCH_SLOT:
		TEST_CHECK_STATUS(context, seq_rig_slot(rig, &result, &error),
		    CM2_OK, &error);
		TEST_CHECK(context, result.outcome == SEQ_RAN, "the slot ran");
		return;
	case EPOCH_HALTED_TIME:
		TEST_CHECK_STATUS(context, seq_rig_run(rig,
		    rig->timing.next_start_tick + 64, &end, &result, &error),
		    CM2_OK, &error);
		return;
	case EPOCH_OTHER_HOST:
		(void)host_op(context, rig, 1, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
		    SEQ_UCSR0_MASK_IO, &other, &committed);
		return;
	case EPOCH_R0:
		TEST_CHECK_STATUS(context, cm2_seq_route_changed(rig->seq,
		    &error), CM2_OK, &error);
		return;
	case EPOCH_SECOND:
		TEST_CHECK_STATUS(context, commit(rig, prepared, &committed,
		    &error), CM2_OK, &error);
		return;
	case EPOCH_COPY:
		TEST_CHECK_STATUS(context, commit(rig, &copy, &committed,
		    &error), CM2_OK, &error);
		return;
	}
	abort();
}

/*
 * The derived epoch: a push prepared before a slot, halted time, another
 * host's commit or an R0 commit, or committed a second time or after a
 * copy of it was, fails with CM2_ERR_INTERNAL at its commit, changes
 * nothing, and fails the sequencer.
 */
static void
test_epoch_stale(test_context_t *context)
{
	static const struct {
		const char	*name;
		epoch_event_t	 event;
	} cases[] = {
		{ "after a slot", EPOCH_SLOT },
		{ "after halted time", EPOCH_HALTED_TIME },
		{ "after another host's commit", EPOCH_OTHER_HOST },
		{ "after an R0 commit", EPOCH_R0 },
		{ "a second commit", EPOCH_SECOND },
		{ "after a copy's commit", EPOCH_COPY },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_seq_committed_t committed;
		cm2_seq_prepared_t prepared;
		cm2_error_t error = { 0 };
		seq_rig_t rig;
		uint64_t before;

		if (!open_rig(context, &rig, 2, false))
			return;
		attach_one(&rig);
		join(&rig, 1, 0x2, 1, true);
		if (cases[i].event == EPOCH_SLOT) {
			PUT(&rig, 1, 0x100, JUMP(0x100));
			run_at(&rig, 1, 0x100);
		}
		prepared = prepare(&rig, 0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0,
		    0x1234);
		run_epoch_event(context, &rig, cases[i].event, &prepared);
		before = digest(&rig);
		TEST_CHECK_STATUS(context, commit(&rig, &prepared, &committed,
		    &error), CM2_ERR_INTERNAL, &error);
		TEST_CHECK(context, strstr(error.message, "epoch") != NULL &&
		    digest(&rig) == before && failed_with(&rig, "epoch") &&
		    !committed.stopped && !committed.lines_changed,
		    "%s: %s", cases[i].name, error.message);
		seq_rig_destroy(&rig);
	}
}

/*
 * A DROPPED, WAIT or NO_TARGET preparation has no commit: committing one
 * fails with CM2_ERR_INTERNAL and changes nothing.
 */
static void
test_epoch_no_commit(test_context_t *context)
{
	static const struct {
		const char		*name;
		cm2_seq_op_kind_t	 kind;
		cm2_seq_outcome_t	 outcome;
		uint32_t		 host;
	} cases[] = {
		{ "DROPPED", CM2_SEQ_PUSH, CM2_SEQ_DROPPED, 0 },
		{ "WAIT", CM2_SEQ_POP, CM2_SEQ_WAIT, 0 },
		{ "NO_TARGET", CM2_SEQ_PUSH, CM2_SEQ_NO_TARGET, 2 },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_seq_committed_t committed;
		cm2_seq_prepared_t prepared;
		cm2_error_t error = { 0 };
		seq_rig_t rig;
		uint64_t before;

		if (!open_rig(context, &rig, 1, false))
			return;
		attach_one(&rig);
		if (cases[i].outcome == CM2_SEQ_DROPPED)
			fill(&rig, 0, SEQ_FIFO_INPUT, SEQ_FIFO_DEPTH, 1);
		prepared = prepare(&rig, cases[i].host, cases[i].kind,
		    CM2_SEQ_REG_UCSR0, 5);
		TEST_CHECK(context, prepared.outcome == cases[i].outcome,
		    "%s: prepared %u", cases[i].name,
		    (unsigned int)prepared.outcome);
		before = digest(&rig);
		TEST_CHECK_STATUS(context, commit(&rig, &prepared, &committed,
		    &error), CM2_ERR_INTERNAL, &error);
		TEST_CHECK(context, strstr(error.message, cases[i].name) !=
		    NULL && digest(&rig) == before && seq_failure(rig.seq) !=
		    NULL, "%s: %s", cases[i].name, error.message);
		seq_rig_destroy(&rig);
	}
}

/*
 * A preparation committed at once succeeds, on a group of one and on a
 * gang of four, every member taking the word; its commit advances the
 * host generation once and reports the lines changed.
 */
static void
test_epoch_immediate(test_context_t *context)
{
	static const uint32_t machines[] = { 1, 4 };

	for (size_t i = 0; i < CM2_NITEMS(machines); i++) {
		uint8_t all = (uint8_t)((1u << machines[i]) - 1);
		cm2_seq_committed_t committed;
		cm2_seq_prepared_t prepared;
		uint64_t generation;
		seq_rig_t rig;
		bool every = true;

		if (!open_rig(context, &rig, machines[i], false))
			return;
		join(&rig, 0, all, 0, false);
		generation = seq_host_generation(rig.seq);
		if (!host_op(context, &rig, 0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0,
		    0xfeed, &prepared, &committed)) {
			seq_rig_destroy(&rig);
			return;
		}
		for (uint32_t x = 0; x < machines[i]; x++)
			every = every && fifo_count(&rig, x, SEQ_FIFO_INPUT) == 1 &&
			    fifo_word(&rig, x, SEQ_FIFO_INPUT, 0).data == 0xfeed;
		TEST_CHECK(context, every && prepared.cores == all &&
		    committed.lines_changed && !committed.stopped &&
		    seq_host_generation(rig.seq) == generation + 1,
		    "%u cores: the push reaches every member once",
		    (unsigned int)machines[i]);
		seq_rig_destroy(&rig);
	}
}

/*
 * A commit refuses a group that is not in step before the operation
 * (design-partitions.md 4, M6), which only a test's route can form:
 * the shape step runs once, on the lowest member's group state, so the
 * commit first compares every member's group state with the lowest's
 * (design-state-schema.md 6.6). Each case joins two cores whose FIFO
 * counts differ in a way the operation would hide or act on unevenly:
 * a reset that would empty the differing output chips into step; a push
 * the lowest member accepts and member 1, full, would drop; and a push
 * on output counts that differ, which every member would accept. The
 * refusal names the line that differs and fails the sequencer, which
 * then refuses the next commit.
 */
static void
test_commit_out_of_step(test_context_t *context)
{
	static const struct {
		const char		*name;
		uint32_t		 ififo[2], ofifo[2];
		cm2_seq_op_kind_t	 kind;
		uint32_t		 data;
		const char		*line;
	} cases[] = {
		{ "a reset over output counts 3 and 0", { 0, 0 }, { 3, 0 },
		    CM2_SEQ_WRITE, SEQ_UCSR0_RESET, "ofifo_words" },
		{ "a push over input counts 511 and 512", { 511, 512 },
		    { 0, 0 }, CM2_SEQ_PUSH, 0x77, "ififo_capacity" },
		{ "a push over output counts 3 and 0", { 0, 0 }, { 3, 0 },
		    CM2_SEQ_PUSH, 0x77, "ofifo_words" },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_seq_committed_t committed;
		cm2_seq_prepared_t prepared, again;
		cm2_error_t error = { 0 };
		cm2_status_t status;
		seq_rig_t rig;

		if (!open_rig(context, &rig, 2, false))
			return;
		for (uint32_t x = 0; x < 2; x++) {
			fill(&rig, x, SEQ_FIFO_INPUT, cases[i].ififo[x], 0x10);
			fill(&rig, x, SEQ_FIFO_OUTPUT, cases[i].ofifo[x],
			    0x40);
		}
		join(&rig, 0, 0x3, 0, false);
		prepared = prepare(&rig, 0, cases[i].kind, CM2_SEQ_REG_UCSR0,
		    cases[i].data);
		TEST_CHECK(context, prepared.outcome == CM2_SEQ_ACCEPTED,
		    "%s: prepared ACCEPTED from member 0's group state",
		    cases[i].name);
		status = commit(&rig, &prepared, &committed, &error);
		TEST_CHECK(context, status == CM2_ERR_INTERNAL &&
		    strstr(error.message, "not in step before") != NULL &&
		    strstr(error.message, cases[i].line) != NULL,
		    "%s: the commit does not refuse the group on %s: %s (%s)",
		    cases[i].name, cases[i].line, cm2_status_name(status),
		    error.message);
		TEST_CHECK(context, seq_failure(rig.seq) != NULL,
		    "%s: the refusal does not fail the sequencer",
		    cases[i].name);
		again = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR0, 0);
		cm2_error_clear(&error);
		TEST_CHECK(context, commit(&rig, &again, &committed, &error) ==
		    CM2_ERR_INTERNAL && strstr(error.message, "has failed") !=
		    NULL, "%s: the next commit is not refused: %s",
		    cases[i].name, error.message);
		seq_rig_destroy(&rig);
	}
}

/*
 * A push, a register write and a reset reach every member of the write
 * group and no other core. The reset returns the pending timing records
 * of the reset cores' sections, and only those, to the reset word's,
 * empties both FIFOs of each member, and carries RESET.
 */
static void
test_groups_write(test_context_t *context)
{
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	seq_core_t untouched[CM2_ARRAY_MAX_SECTIONS];
	seq_rig_t rig;
	bool reset_ok;

	if (!open_rig(context, &rig, 4, false))
		return;
	fill(&rig, 0, SEQ_FIFO_OUTPUT, 3, 0x40);
	fill(&rig, 1, SEQ_FIFO_OUTPUT, 3, 0x40);
	join(&rig, 0, 0x3, 0, false);

	(void)host_op(context, &rig, 0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, 0x77,
	    &prepared, &committed);
	TEST_CHECK(context, fifo_count(&rig, 0, SEQ_FIFO_INPUT) == 1 &&
	    fifo_count(&rig, 1, SEQ_FIFO_INPUT) == 1 &&
	    fifo_count(&rig, 2, SEQ_FIFO_INPUT) == 0 &&
	    fifo_count(&rig, 3, SEQ_FIFO_INPUT) == 0,
	    "the push reaches cores 0 and 1 only");

	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    SEQ_UCSR0_MASK_SEQ | SEQ_UCSR0_MASK_CM, &prepared, &committed);
	TEST_CHECK(context, core_of(&rig, 0).ucsr0_written ==
	    (SEQ_UCSR0_MASK_SEQ | SEQ_UCSR0_MASK_CM) &&
	    core_of(&rig, 1).ucsr0_written == core_of(&rig, 0).ucsr0_written &&
	    core_of(&rig, 2).ucsr0_written == 0 &&
	    core_of(&rig, 3).ucsr0_written == 0,
	    "the write reaches cores 0 and 1 only");

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		rig.timing.pending[x].ref_cntl = true;
		untouched[x] = core_of(&rig, x);
	}
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    SEQ_UCSR0_RESET, &prepared, &committed);
	reset_ok = true;
	for (uint32_t x = 0; x < 2; x++) {
		seq_core_t image;

		seq_reset_image(&untouched[x], &image);
		image.ucsr0_written = SEQ_UCSR0_RESET;
		reset_ok = reset_ok && same_core(&image, seq_core(rig.seq, x)) &&
		    fifo_count(&rig, x, SEQ_FIFO_INPUT) == 0 &&
		    fifo_count(&rig, x, SEQ_FIFO_OUTPUT) == 0 &&
		    cm2_timing_reset_word_pending(&rig.timing, x);
	}
	TEST_CHECK(context, reset_ok && (prepared.prov.reply &
	    CM2_SEQ_PROV_RESET) != 0, "the reset leaves cores 0 and 1 in "
	    "their reset image, FIFOs empty, the reset word's record pending");
	TEST_CHECK(context, !cm2_timing_reset_word_pending(&rig.timing, 2) &&
	    !cm2_timing_reset_word_pending(&rig.timing, 3) &&
	    same_core(&untouched[2], seq_core(rig.seq, 2)) &&
	    same_core(&untouched[3], seq_core(rig.seq, 3)),
	    "cores 2 and 3 and their sections' records are untouched");
	seq_rig_destroy(&rig);
}

/*
 * A pop removes a word from every member of the source's group and
 * returns the source's, also when a direct read names core 1 of the gang
 * {0, 1} and the heads differ; it carries GANG_READ and, read by the
 * direct bit, no ARBITRATION. An arbitrated pop of words tagged 0 takes
 * the lowest member, with ARBITRATION when the members' replies differ;
 * equal register replies carry none.
 */
static void
test_groups_read(test_context_t *context)
{
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	cm2_seq_lines_t lines;
	seq_core_t c;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 2, false))
		return;
	fill(&rig, 0, SEQ_FIFO_OUTPUT, 2, 0xa0);
	fill(&rig, 1, SEQ_FIFO_OUTPUT, 2, 0xb0);
	join(&rig, 0, 0x3, 1, true);
	cm2_seq_host_lines(rig.seq, &rig.route, 0, &lines);
	TEST_CHECK(context, lines.ofifo_words == 2 && lines.ofifo_ready,
	    "the host's output side is core 1's");
	(void)host_op(context, &rig, 0, CM2_SEQ_POP, CM2_SEQ_REG_UCSR0, 0,
	    &prepared, &committed);
	TEST_CHECK(context, prepared.source == 1 && prepared.cores == 0x3 &&
	    !prepared.arbitrated && prepared.reply.data == 0xb0 &&
	    prepared.reply.parity_ok && prepared.prov.reply ==
	    CM2_SEQ_PROV_GANG_READ && prepared.prov.parity == 0,
	    "a direct read of core 1 returns its head 0x%x, prov 0x%x",
	    (unsigned int)prepared.reply.data,
	    (unsigned int)prepared.prov.reply);
	TEST_CHECK(context, fifo_count(&rig, 0, SEQ_FIFO_OUTPUT) == 1 &&
	    fifo_count(&rig, 1, SEQ_FIFO_OUTPUT) == 1 &&
	    fifo_word(&rig, 0, SEQ_FIFO_OUTPUT, 0).data == 0xa1 &&
	    fifo_word(&rig, 1, SEQ_FIFO_OUTPUT, 0).data == 0xb1 &&
	    committed.lines_changed, "the pop removes both heads");

	join(&rig, 0, 0x3, 0, false);
	prepared = prepare(&rig, 0, CM2_SEQ_POP, CM2_SEQ_REG_UCSR0, 0);
	TEST_CHECK(context, prepared.arbitrated && prepared.reply.data ==
	    0xa1 && (prepared.prov.reply & CM2_SEQ_PROV_ARBITRATION) != 0,
	    "an arbitrated pop takes the lowest member, heads differing");
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR1, 0);
	TEST_CHECK(context, (prepared.prov.reply & (CM2_SEQ_PROV_ARBITRATION |
	    CM2_SEQ_PROV_GROUP_ERROR)) == 0, "equal replies carry no "
	    "ARBITRATION");

	c = core_of(&rig, 1);
	c.ucsr1_latched = SEQ_UCSR1_STACK_FULL;
	set_core(&rig, 1, &c);
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR1, 0);
	TEST_CHECK(context, (prepared.reply.data & SEQ_UCSR1_STACK_FULL) == 0 &&
	    (prepared.reply.data & SEQ_UCSR1_NEXUS_COMPOSITE) != 0 &&
	    (prepared.prov.reply & (CM2_SEQ_PROV_ARBITRATION |
	    CM2_SEQ_PROV_GROUP_ERROR)) == (CM2_SEQ_PROV_ARBITRATION |
	    CM2_SEQ_PROV_GROUP_ERROR), "an arbitrated UCSR1 read takes core "
	    "0's latches, bit 31 the group's: 0x%08x prov 0x%x",
	    (unsigned int)prepared.reply.data,
	    (unsigned int)prepared.prov.reply);
	seq_rig_destroy(&rig);
}

/*
 * Plant one output word in each of the rig's cores, data 0xc0 + x unless
 * same_data makes every word 0xc0, with core x's tag tags[x].
 */
static void
plant_tagged(seq_rig_t *rig, const uint8_t tags[CM2_ARRAY_MAX_SECTIONS],
    bool same_data)
{
	seq_ofifo_word_t word = { .parity_ok = true };

	seq_rig_restore_open(rig);
	for (uint32_t x = 0; x < rig->cores; x++) {
		word.data = same_data ? 0xc0 : 0xc0 + x;
		word.quarter = tags[x];
		if (!seq_form_push_output(rig->form, x, &word))
			abort();
	}
	(void)seq_rig_restore_close(rig);
}

/*
 * Host 0's POP of a group, prepared, answers from member, returning
 * data; it is arbitrated unless read by the direct bit, and carries
 * ARBITRATION when arbitration says.
 */
static void
check_pop_answer(test_context_t *context, const seq_rig_t *rig,
    int8_t member, uint32_t data, bool direct, bool arbitration,
    const char *what)
{
	cm2_seq_prepared_t p = prepare(rig, 0, CM2_SEQ_POP, CM2_SEQ_REG_UCSR0,
	    0);

	TEST_CHECK(context, p.outcome == CM2_SEQ_ACCEPTED &&
	    p.source == member && p.reply.data == data &&
	    p.arbitrated == !direct && ((p.prov.reply &
	    CM2_SEQ_PROV_ARBITRATION) != 0) == arbitration, "%s: answered by "
	    "%d with 0x%x, arbitrated %d, prov 0x%x", what, (int)p.source,
	    (unsigned int)p.reply.data, p.arbitrated,
	    (unsigned int)p.prov.reply);
}

/*
 * The member that answers a POP of a gang. With the direct bit, the
 * sequencer the read port names, whatever the tags. Without it, the
 * member whose section the lowest member's oldest tag names: each of the
 * four tags in a gang of four; in a gang of two, a tag naming a
 * sequencer outside it leaves the lowest member to answer; where the
 * members' tags differ, the lowest member's decides; a group of one
 * answers itself. A register read without the direct bit answers from
 * the lowest member whatever the tags (reading nexus-read-arbitration).
 */
static void
test_pop_answering_member(test_context_t *context)
{
	static const char *const tag_cases[] = {
		"tag 0 in a gang of four", "tag 1 in a gang of four",
		"tag 2 in a gang of four", "tag 3 in a gang of four",
	};
	uint8_t tags[CM2_ARRAY_MAX_SECTIONS] = { 1, 1, 1, 1 };
	cm2_seq_prepared_t p;
	seq_core_t c;
	seq_rig_t rig;

	for (uint8_t t = 0; t < 4; t++) {
		if (!open_rig(context, &rig, 4, false))
			return;
		memset(tags, t, sizeof(tags));
		plant_tagged(&rig, tags, false);
		join(&rig, 0, 0xf, 0, false);
		check_pop_answer(context, &rig, (int8_t)t, 0xc0 + t, false,
		    true, tag_cases[t]);
		join(&rig, 0, 0xf, 2, true);
		check_pop_answer(context, &rig, 2, 0xc2, true, false,
		    "a direct read of core 2");
		seq_rig_destroy(&rig);
	}

	if (!open_rig(context, &rig, 4, false))
		return;
	memset(tags, 3, sizeof(tags));
	plant_tagged(&rig, tags, false);
	join(&rig, 0, 0x3, 0, false);
	check_pop_answer(context, &rig, 0, 0xc0, false, true,
	    "tag 3 in the gang {0, 1}");
	join(&rig, 0, 0xc, 2, false);
	check_pop_answer(context, &rig, 3, 0xc3, false, true,
	    "tag 3 in the gang {2, 3}");
	join(&rig, 0, 0x4, 2, false);
	check_pop_answer(context, &rig, 2, 0xc2, false, false,
	    "tag 3 in the group {2}");
	seq_rig_destroy(&rig);

	if (!open_rig(context, &rig, 4, false))
		return;
	tags[0] = 2;
	tags[1] = tags[2] = tags[3] = 1;
	plant_tagged(&rig, tags, false);
	join(&rig, 0, 0xf, 0, false);
	check_pop_answer(context, &rig, 2, 0xc2, false, true,
	    "core 0's tag 2 among tags 1");
	seq_rig_destroy(&rig);

	if (!open_rig(context, &rig, 4, false))
		return;
	memset(tags, 3, sizeof(tags));
	plant_tagged(&rig, tags, true);
	join(&rig, 0, 0xf, 0, false);
	check_pop_answer(context, &rig, 3, 0xc0, false, false,
	    "tag 3 over equal words");
	c = core_of(&rig, 3);
	c.ucsr1_latched = SEQ_UCSR1_STACK_FULL;
	set_core(&rig, 3, &c);
	p = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR1, 0);
	TEST_CHECK(context, p.outcome == CM2_SEQ_ACCEPTED && p.source == 0 &&
	    p.arbitrated && (p.reply.data & SEQ_UCSR1_STACK_FULL) == 0 &&
	    (p.prov.reply & CM2_SEQ_PROV_ARBITRATION) != 0, "a register "
	    "read answers from core 0 whatever the tags: source %d, 0x%08x",
	    (int)p.source, (unsigned int)p.reply.data);
	seq_rig_destroy(&rig);
}

/*
 * A group in mixed run states refuses a UCCSD access with
 * control-store-busy naming the lowest running member; the stop's commit
 * changes no core and records the host. cm2_seq_next_change() is the
 * next start while a member runs and UINT64_MAX while none does.
 */
static void
test_groups_mixed(test_context_t *context)
{
	seq_core_t before[CM2_ARRAY_MAX_SECTIONS];
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	const cm2_seq_stop_t *stop;
	cm2_error_t error = { 0 };
	seq_rig_t rig;
	bool same = true;

	if (!open_rig(context, &rig, 4, false))
		return;
	join(&rig, 0, 0xf, 0, false);
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCCSD, 0);
	TEST_CHECK(context, cm2_seq_next_change(rig.seq, &prepared,
	    &rig.timing) == UINT64_MAX, "a halted group never changes alone");

	PUT(&rig, 2, 0x100, JUMP(0x100));
	PUT(&rig, 3, 0x100, JUMP(0x100));
	run_at(&rig, 2, 0x100);
	run_at(&rig, 3, 0x100);
	for (uint32_t x = 0; x < 4; x++)
		before[x] = core_of(&rig, x);
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCCSD, 0);
	TEST_CHECK(context, prepared.outcome == CM2_SEQ_STOP &&
	    prepared.stop == CM2_SEQ_STOP_CONTROL_STORE_BUSY &&
	    prepared.prov.reply == 0 && cm2_seq_next_change(rig.seq,
	    &prepared, &rig.timing) == rig.timing.next_start_tick,
	    "a UCCSD read of a group with running members stops");
	TEST_CHECK_STATUS(context, commit(&rig, &prepared, &committed,
	    &error), CM2_OK, &error);
	stop = seq_stop_record(rig.seq);
	for (uint32_t x = 0; x < 4; x++)
		same = same && same_core(&before[x], seq_core(rig.seq, x));
	TEST_CHECK(context, committed.stopped && stop != NULL &&
	    stop->reason == CM2_SEQ_STOP_CONTROL_STORE_BUSY && stop->core == 2 &&
	    stop->host == 0 && stop->address == 0x100 && same,
	    "the stop names core 2 and host 0 and changes no core");
	TEST_CHECK(context, strcmp(raised_message(&rig), "host 0: READ UCCSD")
	    == 0, "the message is \"%s\"", raised_message(&rig));

	prepared = prepare(&rig, 0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, 1);
	TEST_CHECK_STATUS(context, commit(&rig, &prepared, &committed,
	    &error), CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, strstr(error.message, "stopped the run") != NULL,
	    "a run the sequencer stopped takes no host operation: %s",
	    error.message);
	seq_rig_destroy(&rig);
}

/*
 * The in-step check over the committed FIFO lines of every group of a
 * route: groups of one are always in step; a group whose input counts
 * differ is named, with the first line that differs and both values;
 * of two groups out of step, the lowest is named.
 */
static void
test_route_in_step(test_context_t *context)
{
	cm2_nexus_route_t route;
	cm2_seq_skew_t skew;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 4, false))
		return;
	fill(&rig, 1, SEQ_FIFO_INPUT, 1, 9);
	fill(&rig, 3, SEQ_FIFO_OUTPUT, 2, 9);
	route = rig.route;
	TEST_CHECK(context, cm2_seq_route_in_step(rig.seq, &route, &skew),
	    "groups of one are in step");

	seq_host_route(&route, 0, 0x5, 0, false);
	TEST_CHECK(context, cm2_seq_route_in_step(rig.seq, &route, &skew),
	    "{0, 2}, both empty, is in step");

	seq_host_route(&route, 0, 0x3, 0, false);
	seq_host_route(&route, 1, 0xc, 2, false);
	TEST_CHECK(context, !cm2_seq_route_in_step(rig.seq, &route, &skew) &&
	    skew.cores == 0x3 && skew.first == 0 && skew.other == 1 &&
	    strcmp(skew.line, "ififo_capacity") == 0 &&
	    skew.first_value == 512 && skew.other_value == 511,
	    "{0, 1} out of step on its input: %s %u/%u", skew.line,
	    (unsigned int)skew.first_value, (unsigned int)skew.other_value);

	fill(&rig, 0, SEQ_FIFO_INPUT, 1, 9);
	TEST_CHECK(context, !cm2_seq_route_in_step(rig.seq, &route, &skew) &&
	    skew.cores == 0xc && skew.first == 2 && skew.other == 3 &&
	    strcmp(skew.line, "ofifo_words") == 0 && skew.first_value == 0 &&
	    skew.other_value == 2, "{2, 3} out of step on its output: %s",
	    skew.line);
	seq_rig_destroy(&rig);
}

/*
 * Put one word into core's output FIFO at 0x100 (to the pending word,
 * with the chips full). The literal carries the word, so the word has no
 * jump and execution goes on at 0x101.
 */
static void
put_ofifo_push(seq_rig_t *rig, uint32_t core, uint32_t data)
{
	PUT(rig, core, 0x100, FIELD(DBUS_SRC_SEL, MICROWORD_DBUS_SRC_SEL_LIT),
	    FIELD(LIT_VERT, MICROWORD_LIT_VERT_LIT_32), FIELD(LIT, data),
	    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
	    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO));
}

/*
 * Whether a member holds a pending output word counts toward a group
 * being in step, though the FIFO lines do not show it, and its value does
 * not (design-partitions.md 1.3, 6.2): a slot that leaves one member of
 * a group with a pending word and another without stops with gang-skew
 * at its start, committing nothing, whether the member without it
 * executes or is halted; a slot that leaves both with pending words of
 * different values commits.
 */
static void
test_slot_pending_skew(test_context_t *context)
{
	seq_core_t before[2];
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	const cm2_seq_stop_t *stop;
	uint64_t start_tick;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 2, false))
		return;
	join(&rig, 0, 0x3, 0, false);
	fill(&rig, 0, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH, 1);
	fill(&rig, 1, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH, 1);
	put_ofifo_push(&rig, 0, 0x55);
	PUT(&rig, 1, 0x100, JUMP(0x100));
	run_at(&rig, 0, 0x100);
	run_at(&rig, 1, 0x100);
	before[0] = core_of(&rig, 0);
	before[1] = core_of(&rig, 1);
	start_tick = rig.timing.next_start_tick;
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	stop = seq_stop_record(rig.seq);
	TEST_CHECK(context, result.outcome == SEQ_STOPPED &&
	    result.executed == 0 && stop != NULL &&
	    stop->reason == CM2_SEQ_STOP_GANG_SKEW && stop->skew.cores == 0x3 &&
	    stop->skew.first == 0 && stop->skew.other == 1 &&
	    stop->skew.line != NULL &&
	    strcmp(stop->skew.line, "ofifo_pending_valid") == 0 &&
	    stop->skew.first_value == 1 && stop->skew.other_value == 0,
	    "a pending word on one member is gang-skew at the slot's start: "
	    "%s", stop != NULL && stop->skew.line != NULL ? stop->skew.line :
	    "(none)");
	TEST_CHECK(context, same_core(&before[0], seq_core(rig.seq, 0)) &&
	    same_core(&before[1], seq_core(rig.seq, 1)) &&
	    rig.timing.next_start_tick == start_tick, "nothing commits");
	check_save_refused(context, &rig, "gang-skew");
	seq_rig_destroy(&rig);

	if (!open_rig(context, &rig, 2, false))
		return;
	join(&rig, 0, 0x3, 0, false);
	fill(&rig, 0, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH, 1);
	fill(&rig, 1, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH, 1);
	put_ofifo_push(&rig, 0, 0x55);
	put_ofifo_push(&rig, 1, 0xaa);
	run_at(&rig, 0, 0x100);
	run_at(&rig, 1, 0x100);
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	TEST_CHECK(context, result.outcome != SEQ_STOPPED &&
	    result.executed == 0x3 && seq_stop_record(rig.seq) == NULL &&
	    seq_core(rig.seq, 0)->ofifo_pending == 0x55 &&
	    seq_core(rig.seq, 1)->ofifo_pending == 0xaa &&
	    seq_core(rig.seq, 0)->ofifo_pending_valid &&
	    seq_core(rig.seq, 1)->ofifo_pending_valid, "pending words of "
	    "different values keep the group in step");
	seq_rig_destroy(&rig);

	/* A halted member holds the pending word; the running one does not. */
	if (!open_rig(context, &rig, 2, false))
		return;
	join(&rig, 0, 0x3, 0, false);
	fill(&rig, 0, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH, 1);
	fill(&rig, 1, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH, 1);
	PUT(&rig, 0, 0x100, JUMP(0x100));
	run_at(&rig, 0, 0x100);
	before[1] = core_of(&rig, 1);
	before[1].ofifo_pending = 0x55;
	before[1].ofifo_pending_valid = true;
	before[1].ofifo_pending_parity_ok = true;
	set_core(&rig, 1, &before[1]);
	before[0] = core_of(&rig, 0);
	start_tick = rig.timing.next_start_tick;
	if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_OK, &error))
		goto out;
	stop = seq_stop_record(rig.seq);
	TEST_CHECK(context, result.outcome == SEQ_STOPPED &&
	    result.executed == 0 && stop != NULL &&
	    stop->reason == CM2_SEQ_STOP_GANG_SKEW &&
	    stop->skew.line != NULL &&
	    strcmp(stop->skew.line, "ofifo_pending_valid") == 0 &&
	    stop->skew.first_value == 0 && stop->skew.other_value == 1 &&
	    same_core(&before[0], seq_core(rig.seq, 0)) &&
	    same_core(&before[1], seq_core(rig.seq, 1)) &&
	    rig.timing.next_start_tick == start_tick, "a halted member's "
	    "pending word is gang-skew too, and nothing commits");
out:
	seq_rig_destroy(&rig);
}

/*
 * The R0 check's half of the rule: a route that would join a core
 * holding a pending output word with one that holds none is out of step,
 * naming the pending word, and the check leaves the route and the
 * machine as they were; two pending words of different values are in
 * step.
 */
static void
test_route_pending_skew(test_context_t *context)
{
	cm2_nexus_route_t route, route_before;
	cm2_seq_skew_t skew;
	seq_core_t c;
	uint64_t state_before;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 2, false))
		return;
	fill(&rig, 0, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH, 1);
	fill(&rig, 1, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH, 1);
	c = core_of(&rig, 0);
	c.ofifo_pending = 0x55;
	c.ofifo_pending_valid = true;
	c.ofifo_pending_parity_ok = true;
	set_core(&rig, 0, &c);

	route = rig.route;
	seq_host_route(&route, 0, 0x3, 0, false);
	route_before = route;
	state_before = digest(&rig);
	TEST_CHECK(context, !cm2_seq_route_in_step(rig.seq, &route, &skew) &&
	    skew.cores == 0x3 && skew.first == 0 && skew.other == 1 &&
	    skew.line != NULL &&
	    strcmp(skew.line, "ofifo_pending_valid") == 0 &&
	    skew.first_value == 1 && skew.other_value == 0,
	    "joining a pending word with none is out of step: %s",
	    skew.line != NULL ? skew.line : "(none)");
	TEST_CHECK(context, memcmp(&route, &route_before,
	    sizeof(route)) == 0 && digest(&rig) == state_before,
	    "the check changes neither the route nor the machine");

	c = core_of(&rig, 1);
	c.ofifo_pending = 0xaa;
	c.ofifo_pending_valid = true;
	c.ofifo_pending_parity_ok = true;
	set_core(&rig, 1, &c);
	TEST_CHECK(context, cm2_seq_route_in_step(rig.seq, &route, &skew),
	    "pending words of different values are in step");
	seq_rig_destroy(&rig);
}

/* UCSR0 bits 16 to 21 of a halted core after count words pushed. */
static uint32_t
expected_fifo_bits(uint32_t count)
{
	uint32_t bits = SEQ_UCSR0_OFIFO_EMPTY;

	if (count == SEQ_FIFO_DEPTH)
		bits |= SEQ_UCSR0_IFIFO_FULL;
	if (count > SEQ_FIFO_DEPTH / 2)
		bits |= SEQ_UCSR0_IFIFO_HALF;
	if (count == 0)
		bits |= SEQ_UCSR0_IFIFO_EMPTY;
	return (bits);
}

/*
 * The host's side of the input FIFO: 513 pushes to a core that pops
 * nothing, the 513th DROPPED, with the capacity counting down; UCSR0
 * bits 16-21 after 1, 2, 257, 258, 512 and 513 pushes, as TMC's 1991
 * test expects (research survey 31); a push with a false parity flag
 * keeps it.
 */
static void
test_host_fifo_fill(test_context_t *context)
{
	const uint32_t fifo_bits = UINT32_C(0x3f) << 16;
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	cm2_seq_lines_t lines;
	cm2_seq_op_t op;
	seq_rig_t rig;
	uint32_t ucsr0, accepted = 0;

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	for (uint32_t n = 1; n <= SEQ_FIFO_DEPTH + 1; n++) {
		cm2_error_t error = { 0 };

		op = seq_host_op(0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, n);
		op.word.parity_ok = n != 3;
		seq_host_prepare(rig.seq, &rig.env, &op, &prepared);
		if (prepared.outcome == CM2_SEQ_ACCEPTED &&
		    commit(&rig, &prepared, &committed, &error) == CM2_OK)
			accepted++;
		if (n == 1 || n == 2 || n == 257 || n == 258 ||
		    n == SEQ_FIFO_DEPTH || n == SEQ_FIFO_DEPTH + 1) {
			ucsr0 = read_reg(context, &rig, 0, CM2_SEQ_REG_UCSR0);
			TEST_CHECK(context, (ucsr0 & fifo_bits) ==
			    expected_fifo_bits(accepted), "after %u pushes "
			    "UCSR0 bits 21:16 are 0x%x", (unsigned int)n,
			    (unsigned int)((ucsr0 & fifo_bits) >> 16));
		}
	}
	cm2_seq_host_lines(rig.seq, &rig.route, 0, &lines);
	TEST_CHECK(context, accepted == SEQ_FIFO_DEPTH &&
	    prepared.outcome == CM2_SEQ_DROPPED && lines.ififo_capacity == 0 &&
	    lines.ififo_full && fifo_count(&rig, 0, SEQ_FIFO_INPUT) ==
	    SEQ_FIFO_DEPTH, "512 accepted, the 513th dropped");
	TEST_CHECK(context, !fifo_word(&rig, 0, SEQ_FIFO_INPUT, 2).parity_ok &&
	    fifo_word(&rig, 0, SEQ_FIFO_INPUT, 3).parity_ok,
	    "the pushed parity flag is kept");
	seq_rig_destroy(&rig);
}

/*
 * A UCSR0 write setting RESET empties both FIFOs and marks the holding
 * register empty, keeping its word for the D bus; the capacity is 0 in
 * reset; a push then stops with push-in-reset and changes no FIFO.
 */
static void
test_host_fifo_reset(test_context_t *context)
{
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	const cm2_seq_stop_t *stop;
	cm2_error_t error = { 0 };
	cm2_seq_lines_t lines;
	seq_core_t c;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	fill(&rig, 0, SEQ_FIFO_INPUT, 3, 1);
	fill(&rig, 0, SEQ_FIFO_OUTPUT, 2, 1);
	c = core_of(&rig, 0);
	c.ififo_head = 0x5555;
	c.ififo_head_full = true;
	c.ififo_head_parity_ok = true;
	set_core(&rig, 0, &c);

	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    SEQ_UCSR0_RESET, &prepared, &committed);
	c = core_of(&rig, 0);
	cm2_seq_host_lines(rig.seq, &rig.route, 0, &lines);
	TEST_CHECK(context, fifo_count(&rig, 0, SEQ_FIFO_INPUT) == 0 &&
	    fifo_count(&rig, 0, SEQ_FIFO_OUTPUT) == 0 && !c.ififo_head_full &&
	    c.ififo_head == 0x5555 && lines.ififo_capacity == 0 &&
	    lines.ififo_empty && lines.ofifo_empty && committed.lines_changed,
	    "the reset empties both FIFOs and keeps the holding word");

	prepared = prepare(&rig, 0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, 9);
	TEST_CHECK(context, prepared.outcome == CM2_SEQ_STOP &&
	    prepared.stop == CM2_SEQ_STOP_PUSH_IN_RESET, "a push in reset "
	    "stops");
	TEST_CHECK_STATUS(context, commit(&rig, &prepared, &committed,
	    &error), CM2_OK, &error);
	stop = seq_stop_record(rig.seq);
	TEST_CHECK(context, committed.stopped && stop != NULL &&
	    stop->reason == CM2_SEQ_STOP_PUSH_IN_RESET && stop->core == 0 &&
	    stop->host == 0 && fifo_count(&rig, 0, SEQ_FIFO_INPUT) == 0,
	    "push-in-reset records the stop and pushes nothing");
	TEST_CHECK(context, strcmp(raised_message(&rig), "host 0: PUSH") == 0,
	    "the message is \"%s\"", raised_message(&rig));
	seq_rig_destroy(&rig);
}

/*
 * A host pop of full output chips with a word pending moves the pending
 * word into the place it freed, behind every other word; the count
 * stays 512, so the lines do not change.
 */
static void
test_host_fifo_pending(test_context_t *context)
{
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	seq_core_t c;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	fill(&rig, 0, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH, 1);
	c = core_of(&rig, 0);
	c.ofifo_pending = 0xdead;
	c.ofifo_pending_valid = true;
	c.ofifo_pending_parity_ok = true;
	set_core(&rig, 0, &c);

	(void)host_op(context, &rig, 0, CM2_SEQ_POP, CM2_SEQ_REG_UCSR0, 0,
	    &prepared, &committed);
	c = core_of(&rig, 0);
	TEST_CHECK(context, prepared.reply.data == 1 &&
	    fifo_count(&rig, 0, SEQ_FIFO_OUTPUT) == SEQ_FIFO_DEPTH &&
	    fifo_word(&rig, 0, SEQ_FIFO_OUTPUT, 0).data == 2 &&
	    fifo_word(&rig, 0, SEQ_FIFO_OUTPUT, SEQ_FIFO_DEPTH - 1).data ==
	    0xdead && !c.ofifo_pending_valid && c.ofifo_pending == 0 &&
	    !committed.lines_changed, "the pending word moves in behind the "
	    "rest");
	seq_rig_destroy(&rig);
}

/* A core's state for a shape step's case (test_shape_steps()). */
typedef struct shape_case {
	uint32_t	ififo;		/* words in the input chips */
	uint32_t	ofifo;		/* words in the output chips */
	bool		pending;	/* a pending output word, at 512 */
	bool		reset;		/* RESET set, the FIFOs empty */
	bool		running;	/* RUN set, out of reset */
} shape_case_t;

/* The committed group state of the rig's core 0. */
static seq_group_state_t
group_state_of(const seq_rig_t *rig)
{
	seq_group_state_t state;
	cm2_seq_lines_t lines;

	cm2_seq_lines(rig->seq, 0, &lines);
	seq_group_state_form(seq_core(rig->seq, 0), &lines, &state);
	return (state);
}

/* Install the case's registers and FIFOs on core 0, in one restore. */
static void
plant_shape_case(seq_rig_t *rig, const seq_core_t *base,
    const shape_case_t *sc)
{
	cm2_seq_word_t word = { .parity_ok = true };
	seq_core_t c = *base;

	seq_rig_restore_open(rig);
	if (sc->reset) {
		c.ucsr0_written |= SEQ_UCSR0_RESET;
		seq_reset_image(&c, &rig->form->core[0]);
	} else {
		c.ucsr0_written &= ~(SEQ_UCSR0_RESET | SEQ_UCSR0_RUN);
		if (sc->running)
			c.ucsr0_written |= SEQ_UCSR0_RUN;
		c.reset_word_next = false;
		c.next_address = 0;
		c.ofifo_pending = sc->pending ? 0xbeef : 0;
		c.ofifo_pending_valid = sc->pending;
		c.ofifo_pending_parity_ok = sc->pending;
		rig->form->core[0] = c;
	}
	rig->form->ififo[0].count = 0;
	rig->form->ofifo[0].count = 0;
	for (uint32_t i = 0; i < sc->ififo; i++) {
		word.data = i;
		(void)seq_form_push(rig->form, 0, SEQ_FIFO_INPUT, &word);
	}
	for (uint32_t i = 0; i < sc->ofifo; i++) {
		word.data = 0x1000 + i;
		(void)seq_form_push(rig->form, 0, SEQ_FIFO_OUTPUT, &word);
	}
	(void)seq_rig_restore_close(rig);
}

/*
 * One operation on one planted core: the shape step's outcome is one the
 * outcome rule allows and the one the preparation gives, unless the guard
 * step stops it, and an accepted commit leaves the group state the shape
 * step predicted; any other outcome leaves it as it was.
 */
static void
check_shape_case(test_context_t *context, seq_rig_t *rig,
    const shape_case_t *sc, cm2_seq_op_kind_t kind, cm2_seq_reg_t reg,
    uint32_t data)
{
	cm2_seq_op_t op = seq_host_op(0, kind, reg, data);
	seq_group_state_t before, predicted, after;
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	cm2_error_t error = { 0 };
	cm2_seq_outcome_t outcome;
	cm2_seq_skew_t skew = { 0 };
	char what[96];

	(void)snprintf(what, sizeof(what), "kind %u reg %u data 0x%x on "
	    "ififo %u ofifo %u pending %d reset %d running %d",
	    (unsigned int)kind, (unsigned int)reg, (unsigned int)data,
	    (unsigned int)sc->ififo, (unsigned int)sc->ofifo, sc->pending,
	    sc->reset, sc->running);
	before = group_state_of(rig);
	seq_host_shape(&op, &before, &predicted, &outcome);
	TEST_CHECK(context, cm2_seq_outcome_allowed(&op, outcome),
	    "%s: the shape step's outcome is one the rule allows", what);

	prepared = prepare(rig, 0, kind, reg, data);
	if (prepared.outcome == CM2_SEQ_STOP) {
		TEST_CHECK(context, (kind == CM2_SEQ_PUSH && sc->reset &&
		    prepared.stop == CM2_SEQ_STOP_PUSH_IN_RESET) ||
		    (reg == CM2_SEQ_REG_UCCSA && sc->running &&
		    prepared.stop == CM2_SEQ_STOP_CONTROL_STORE_BUSY),
		    "%s: only a push into a core in reset and a UCCSA write "
		    "while running stop", what);
		return;
	}
	TEST_CHECK(context, prepared.outcome == outcome,
	    "%s: prepared %u, the shape step gives %u", what,
	    (unsigned int)prepared.outcome, (unsigned int)outcome);
	if (prepared.outcome == CM2_SEQ_ACCEPTED &&
	    !TEST_REQUIRE_STATUS(context, commit(rig, &prepared, &committed,
	    &error), CM2_OK, &error))
		return;
	after = group_state_of(rig);
	TEST_CHECK(context, seq_group_states_in_step(&after, &predicted,
	    &skew), "%s: the commit leaves %s %u, the shape step predicted %u",
	    what, skew.line != NULL ? skew.line : "",
	    (unsigned int)skew.first_value, (unsigned int)skew.other_value);
	if (prepared.outcome != CM2_SEQ_ACCEPTED)
		TEST_CHECK(context, seq_group_states_in_step(&before,
		    &predicted, &skew), "%s: an outcome without a commit "
		    "predicts no change", what);
}

/*
 * The shape steps (design-state-schema.md 6.6, 11.4): every kind on a
 * single core whose chips are empty, half full and full, with and without
 * a pending word, in and out of reset, running and halted. The host
 * commit checks each prediction itself and fails the sequencer when one
 * differs; this test checks the outcome too, and that the comparison
 * names each member of the group state.
 */
#define SHAPE_COUNTS	3
static void
test_shape_steps(test_context_t *context)
{
	static const uint32_t counts[SHAPE_COUNTS] = {
		0, SEQ_FIFO_HALF + 1, SEQ_FIFO_DEPTH
	};
	shape_case_t cases[2 * SHAPE_COUNTS * (SHAPE_COUNTS + 1) + 1];
	size_t ncases = 0;
	seq_group_state_t state, other;
	cm2_seq_skew_t skew;
	seq_core_t base;
	seq_rig_t rig;
	uint32_t written;

	for (uint32_t r = 0; r < 2; r++) {
		for (uint32_t i = 0; i < SHAPE_COUNTS; i++) {
			for (uint32_t o = 0; o <= SHAPE_COUNTS; o++) {
				cases[ncases++] = (shape_case_t){
					.ififo = counts[i],
					.ofifo = o < SHAPE_COUNTS ? counts[o] :
					    SEQ_FIFO_DEPTH,
					.pending = o == SHAPE_COUNTS,
					.running = r == 1,
				};
			}
		}
	}
	cases[ncases++] = (shape_case_t){ .reset = true };

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	base = core_of(&rig, 0);
	for (size_t n = 0; n < ncases; n++) {
		const shape_case_t *sc = &cases[n];

		plant_shape_case(&rig, &base, sc);
		written = core_of(&rig, 0).ucsr0_written;
		check_shape_case(context, &rig, sc, CM2_SEQ_PUSH,
		    CM2_SEQ_REG_UCSR0, 0x77);
		plant_shape_case(&rig, &base, sc);
		check_shape_case(context, &rig, sc, CM2_SEQ_POP,
		    CM2_SEQ_REG_UCSR0, 0);
		plant_shape_case(&rig, &base, sc);
		check_shape_case(context, &rig, sc, CM2_SEQ_READ,
		    CM2_SEQ_REG_UCSR1, 0);
		plant_shape_case(&rig, &base, sc);
		check_shape_case(context, &rig, sc, CM2_SEQ_WRITE,
		    CM2_SEQ_REG_UCCSA, 0x10);
		plant_shape_case(&rig, &base, sc);
		check_shape_case(context, &rig, sc, CM2_SEQ_WRITE,
		    CM2_SEQ_REG_UCSR0, written | SEQ_UCSR0_RESET);
		plant_shape_case(&rig, &base, sc);
		check_shape_case(context, &rig, sc, CM2_SEQ_WRITE,
		    CM2_SEQ_REG_UCSR0, written & ~SEQ_UCSR0_RESET);
	}
	TEST_CHECK(context, seq_failure(rig.seq) == NULL,
	    "no prediction check failed the sequencer");

	/* A state differing in each member alone is named by that member. */
	plant_shape_case(&rig, &base, &cases[0]);
	state = group_state_of(&rig);
#define NAMED(type, name)						\
	other = state;							\
	other.name = (type)(state.name ^ 1u);				\
	TEST_CHECK(context, !seq_group_states_in_step(&state, &other,	\
	    &skew) && strcmp(skew.line, #name) == 0 &&			\
	    skew.first_value == (uint32_t)state.name &&			\
	    skew.other_value == (uint32_t)other.name,			\
	    "a difference in " #name " alone is named");
	CM2_SEQ_FIFO_LINES(NAMED)
	SEQ_GROUP_CORE_FIELDS(NAMED)
#undef NAMED
	seq_rig_destroy(&rig);
}

/*
 * The host state digest covers the control store's dirty flag, so the
 * tests' "nothing changed" checks would see a refused operation that set
 * it: a machine whose store is identified digests apart from the same
 * machine with its store dirty.
 */
static void
test_digest_dirty_flag(test_context_t *context)
{
	cm2_microword_t raw = { .word = { 1, 2, 3, 4 } };
	uint64_t dirty, clean;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false))
		return;
	seq_rig_put(&rig, 0, 5, &raw);
	if (!TEST_REQUIRE(context, seq_store_dirty(seq_core_store(rig.seq,
	    0)), "a store written is not dirty")) {
		seq_rig_destroy(&rig);
		return;
	}
	dirty = seq_host_state_digest(rig.seq, &rig.env);
	seq_core_store_identified(rig.seq, 0, &(seq_identified_t){ 0 });
	clean = seq_host_state_digest(rig.seq, &rig.env);
	TEST_CHECK(context, dirty != clean, "the host state digest leaves out "
	    "the store's dirty flag");
	seq_rig_destroy(&rig);
}

#define DELIVERY_STEPS	3000
#define DELIVERY_TRIALS	12

/*
 * One delivery run's reference: the words the input FIFO accepted that
 * no reset has discarded, in order, and those the host popped.
 */
typedef struct delivery {
	cm2_seq_word_t	accepted[DELIVERY_STEPS];
	cm2_seq_word_t	popped[DELIVERY_STEPS];
	size_t		naccepted;
	size_t		npopped;
	uint32_t	next_data;
	uint32_t	resets;
} delivery_t;

/*
 * Whether the words popped and the words still held, in the order they
 * will reach the host (the output chips', the pending word, the holding
 * register's and the input chips'), are exactly the accepted ones, data
 * end to end and the pushed parity on the input side; the copy loop
 * pushes each word to the output with good parity.
 */
static bool
held_in_order(const seq_rig_t *rig, const delivery_t *d)
{
	static cm2_seq_word_t held[2 * DELIVERY_STEPS];
	const seq_core_t *c = seq_core(rig->seq, 0);
	seq_memories_view_t mem;
	cm2_seq_word_t word;
	size_t n = 0, output_side;

	seq_memories_view(rig->seq, 0, &mem);
	for (size_t i = 0; i < d->npopped; i++)
		held[n++] = d->popped[i];
	for (uint32_t i = 0; i < seq_ofifo_count(mem.ofifo); i++)
		held[n++] = fifo_word(rig, 0, SEQ_FIFO_OUTPUT, i);
	if (c->ofifo_pending_valid) {
		held[n].data = c->ofifo_pending;
		held[n++].parity_ok = c->ofifo_pending_parity_ok;
	}
	output_side = n;
	if (c->ififo_head_full) {
		held[n].data = c->ififo_head;
		held[n++].parity_ok = c->ififo_head_parity_ok;
	}
	for (uint32_t i = 0; seq_fifo_peek(mem.ififo, i, &word); i++)
		held[n++] = word;
	if (n != d->naccepted)
		return (false);
	for (size_t i = 0; i < n; i++) {
		bool parity_ok = i < output_side || d->accepted[i].parity_ok;

		if (held[i].data != d->accepted[i].data ||
		    held[i].parity_ok != parity_ok)
			return (false);
	}
	return (true);
}

/*
 * One step's host traffic, all of it through prepared operations: a
 * push of the next word half the time, recorded when ACCEPTED; a pop one
 * time in pop_odds * 3, recorded when ACCEPTED; and, with resets set,
 * rarely a reset and a restart, after which only the words popped remain
 * accepted.
 */
static void
delivery_traffic(test_context_t *context, seq_rig_t *rig, uint64_t *rng,
    uint64_t pop_odds, bool resets, delivery_t *d)
{
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t p;
	cm2_error_t error = { 0 };
	cm2_seq_op_t op;

	if (seq_fixture_random(rng) % 2 == 0) {
		op = seq_host_op(0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0,
		    d->next_data++);
		op.word.parity_ok = seq_fixture_random(rng) % 8 != 0;
		seq_host_prepare(rig->seq, &rig->env, &op, &p);
		if (p.outcome == CM2_SEQ_ACCEPTED && TEST_REQUIRE_STATUS(context,
		    commit(rig, &p, &committed, &error), CM2_OK, &error))
			d->accepted[d->naccepted++] = op.word;
		else
			TEST_CHECK(context, p.outcome == CM2_SEQ_DROPPED &&
			    fifo_count(rig, 0, SEQ_FIFO_INPUT) ==
			    SEQ_FIFO_DEPTH, "a push refused below full chips");
	}
	if (seq_fixture_random(rng) % (pop_odds * 3) == 0) {
		p = prepare(rig, 0, CM2_SEQ_POP, CM2_SEQ_REG_UCSR0, 0);
		if (p.outcome == CM2_SEQ_ACCEPTED && TEST_REQUIRE_STATUS(context,
		    commit(rig, &p, &committed, &error), CM2_OK, &error))
			d->popped[d->npopped++] = p.reply;
	}
	if (resets && seq_fixture_random(rng) % 400 == 0) {
		(void)host_op(context, rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
		    SEQ_UCSR0_RUN | SEQ_UCSR0_RESET, &p, &committed);
		(void)host_op(context, rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
		    SEQ_UCSR0_RUN, &p, &committed);
		bcopy(d->popped, d->accepted, d->npopped * sizeof(d->popped[0]));
		d->naccepted = d->npopped;
		d->resets++;
	}
}

/*
 * FIFO delivery (S9) through the host interface: random interleavings
 * of prepared host pushes, pops and resets with the copy loop of
 * IF-TO-OF-FOREVER run by the scheduler, against a reference queue of
 * the words accepted and not discarded by a reset, which every other
 * trial makes. After every step the words popped and held are exactly
 * those, in order. A run whose host pops too slowly ends in
 * ofifo-overrun, and others do not.
 */
static void
test_fifo_delivery(test_context_t *context)
{
	static delivery_t d;
	uint64_t rng = 0x13198a2e03707344;
	uint32_t resets = 0;
	int overruns = 0;

	for (int trial = 0; trial < DELIVERY_TRIALS; trial++) {
		uint64_t pop_odds = 1 + seq_fixture_random(&rng) % 6;
		seq_rig_t rig;

		if (!open_rig(context, &rig, 1, false))
			return;
		bzero(&d, sizeof(d));
		d.next_data = 1;
		attach_one(&rig);
		PUT(&rig, 0, 0, JUMP(COPY_LOOP));
		PUT(&rig, 0, COPY_LOOP, FIELD(SEQ_I, MICROWORD_SEQ_I_CJP),
		    FIELD(INVT_BR, 1), FIELD(BR_CNTL, MICROWORD_BR_CNTL_IFOR),
		    FIELD(NA_SF, COPY_LOOP));
		PUT(&rig, 0, COPY_LOOP + 1, FIELD(DBUS_SRC_SEL,
		    MICROWORD_DBUS_SRC_SEL_IFIFO),
		    FIELD(YBUS_SRC_SEL, MICROWORD_YBUS_SRC_SEL_BYPASS),
		    FIELD(YBUS_DEST_SEL, MICROWORD_YBUS_DEST_SEL_OFIFO),
		    FIELD(ENC_FLD_A, MICROWORD_ENC_FLD_A_POP_IFIFO),
		    JUMP(COPY_LOOP));
		run_at(&rig, 0, COPY_LOOP);

		for (int step = 0; step < DELIVERY_STEPS; step++) {
			seq_slot_result_t result;
			cm2_error_t error = { 0 };
			const cm2_seq_stop_t *stop;
			bool in_order;

			delivery_traffic(context, &rig, &rng, pop_odds,
			    trial % 2 == 0, &d);
			if (!TEST_REQUIRE_STATUS(context, seq_rig_slot(&rig,
			    &result, &error), CM2_OK, &error))
				break;
			stop = seq_stop_record(rig.seq);
			if (result.outcome == SEQ_STOPPED) {
				TEST_CHECK(context, stop != NULL &&
				    stop->reason == CM2_SEQ_STOP_OFIFO_OVERRUN,
				    "trial %d: the run ends in ofifo-overrun",
				    trial);
				overruns++;
			}
			in_order = held_in_order(&rig, &d);
			TEST_CHECK(context, in_order, "trial %d step %d: the "
			    "words held are not the %zu accepted, in order",
			    trial, step, d.naccepted);
			if (result.outcome == SEQ_STOPPED || !in_order)
				break;
		}
		resets += d.resets;
		seq_rig_destroy(&rig);
	}
	TEST_CHECK(context, overruns > 0 && overruns < DELIVERY_TRIALS,
	    "some runs and not all end in ofifo-overrun: %d", overruns);
	TEST_CHECK(context, resets > 0, "no run reset its FIFOs");
}

/*
 * UCSR0's rules: the written bits read back, CONTINUE and the trap
 * request write only; a request of 4 to 7 becomes the host's request
 * and any other value leaves none; RESET ERROR clears the latches; a
 * read carries HOST_VALUE and NEXUS, READ_PARITY for its parity flag,
 * which is good, and IFIFO_EMPTY exactly when the chips are empty and
 * the holding register full; it returns bit 15, the I/O ready line, set
 * and carries IO_READY, which names io-ready-always.
 */
static void
test_ucsr0_rules(test_context_t *context)
{
	const uint32_t written = SEQ_UCSR0_DIAGNOSTIC | SEQ_UCSR0_MASK_SEQ |
	    SEQ_UCSR0_MASK_CM | SEQ_UCSR0_MASK_IO | SEQ_UCSR0_TRAP_IMAGE |
	    (UINT32_C(2) << SEQ_UCSR0_REGISTER_MODE_SHIFT) |
	    SEQ_UCSR0_HOST_TS_LOOP | SEQ_UCSR0_HOST_TS_SUSPEND;
	const uint32_t write_only = SEQ_UCSR0_CONTINUE |
	    (UINT32_C(7) << SEQ_UCSR0_TRAP_REQUEST_SHIFT);
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	seq_core_t c;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    written | (UINT32_C(6) << SEQ_UCSR0_TRAP_REQUEST_SHIFT) |
	    SEQ_UCSR0_CONTINUE, &prepared, &committed);
	TEST_CHECK(context, core_of(&rig, 0).host_trap == 6 &&
	    core_of(&rig, 0).ucsr0_written == written && prepared.prov.reply ==
	    0 && prepared.prov.parity == 0, "the write stores its bits and "
	    "trap request 6");
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR0, 0);
	TEST_CHECK(context, (prepared.reply.data & SEQ_UCSR0_WRITTEN_BITS) ==
	    written && (prepared.reply.data & write_only) == 0 &&
	    (prepared.reply.data & SEQ_UCSR0_IO_READY) != 0 &&
	    (prepared.prov.reply & CM2_SEQ_PROV_IO_READY) != 0 &&
	    prepared.reply.parity_ok && prepared.prov.parity ==
	    CM2_SEQ_PROV_READ_PARITY && (prepared.prov.reply &
	    (CM2_SEQ_PROV_HOST_VALUE | CM2_SEQ_PROV_NEXUS)) ==
	    (CM2_SEQ_PROV_HOST_VALUE | CM2_SEQ_PROV_NEXUS) &&
	    (prepared.prov.reply & CM2_SEQ_PROV_IFIFO_EMPTY) == 0,
	    "the read returns the written bits: 0x%08x prov 0x%x",
	    (unsigned int)prepared.reply.data,
	    (unsigned int)prepared.prov.reply);

	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    UINT32_C(2) << SEQ_UCSR0_TRAP_REQUEST_SHIFT, &prepared,
	    &committed);
	TEST_CHECK(context, core_of(&rig, 0).host_trap == 0,
	    "a request of 2 leaves none");

	c = core_of(&rig, 0);
	c.ucsr1_latched = SEQ_UCSR1_STACK_FULL | SEQ_UCSR1_CM_LOWER;
	c.ififo_head = 3;
	c.ififo_head_full = true;
	set_core(&rig, 0, &c);
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR0, 0);
	TEST_CHECK(context, (prepared.prov.reply & CM2_SEQ_PROV_IFIFO_EMPTY) !=
	    0 && (prepared.reply.data & SEQ_UCSR0_NEXUS_IFIFO_EMPTY) != 0,
	    "empty chips behind a full holding register carry IFIFO_EMPTY");
	fill(&rig, 0, SEQ_FIFO_INPUT, 1, 4);
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR0, 0);
	TEST_CHECK(context, (prepared.prov.reply & CM2_SEQ_PROV_IFIFO_EMPTY) ==
	    0, "chips holding a word carry no IFIFO_EMPTY");

	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    SEQ_UCSR0_RESET_ERROR, &prepared, &committed);
	TEST_CHECK(context, core_of(&rig, 0).ucsr1_latched == 0,
	    "RESET ERROR clears the latches");
	seq_rig_destroy(&rig);
}

/*
 * UCSR0 bit 26, the returned global: a member sending its shift register
 * gives SR bit 0 and takes no sample; one sending its section's lines is
 * sampled at the read's cut, with GLOBAL. HALTED_SECTION is set exactly
 * when the members not running decide the bit: their outputs' OR 1 and
 * the running members' 0 (design-partitions.md 6.3).
 */
static void
test_ucsr0_global(test_context_t *context)
{
	static const struct {
		uint8_t	running_lines;	/* core 0's sampled lines */
		uint8_t	halted_lines;	/* core 1's */
		bool	bit;
		bool	halted_section;
	} cases[] = {
		{ 0, 1, true, true },
		{ 0, 0, false, false },
		{ 2, 1, true, false },
		{ 1, 0, true, false },
	};
	cm2_seq_samples_t samples;
	cm2_seq_prepared_t prepared;
	cm2_error_t error = { 0 };
	cm2_seq_op_t op;
	seq_core_t c;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 2, false))
		return;
	attach_one(&rig);
	c = core_of(&rig, 0);
	c.global_from_sr = true;
	c.sr = 1;
	set_core(&rig, 0, &c);
	op = seq_host_op(0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR0, 0);
	TEST_CHECK_STATUS(context, cm2_seq_sample(rig.seq, &rig.env,
	    &rig.route, &op, &samples, &error), CM2_OK, &error);
	cm2_seq_prepare(rig.seq, &rig.route, &rig.timing, &op, &samples,
	    &prepared);
	TEST_CHECK(context, samples.taken == 0 && (prepared.reply.data &
	    SEQ_UCSR0_RECEIVED_GLOBAL) != 0 && (prepared.prov.reply &
	    CM2_SEQ_PROV_GLOBAL) == 0, "from the shift register: no sample, "
	    "bit 26 set");

	PUT(&rig, 0, 0x100, JUMP(0x100));
	run_at(&rig, 0, 0x100);
	c = core_of(&rig, 0);
	c.global_from_sr = false;
	set_core(&rig, 0, &c);
	join(&rig, 0, 0x3, 0, false);
	TEST_CHECK_STATUS(context, cm2_seq_sample(rig.seq, &rig.env,
	    &rig.route, &op, &samples, &error), CM2_OK, &error);
	cm2_seq_prepare(rig.seq, &rig.route, &rig.timing, &op, &samples,
	    &prepared);
	TEST_CHECK(context, samples.taken == 0x3 && (prepared.prov.reply &
	    CM2_SEQ_PROV_GLOBAL) != 0 && seq_rig_exercised(&rig,
	    CM2_INFERENCE_GLOBAL_LINE_TIMING, NULL),
	    "from the array: both sections sampled, GLOBAL");

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_seq_samples_t planted = samples;

		planted.global_lines[0] = cases[i].running_lines;
		planted.global_lines[1] = cases[i].halted_lines;
		cm2_seq_prepare(rig.seq, &rig.route, &rig.timing, &op, &planted,
		    &prepared);
		TEST_CHECK(context, ((prepared.reply.data &
		    SEQ_UCSR0_RECEIVED_GLOBAL) != 0) == cases[i].bit &&
		    ((prepared.prov.reply & CM2_SEQ_PROV_HALTED_SECTION) != 0) ==
		    cases[i].halted_section, "case %zu: bit 26 %d, "
		    "HALTED_SECTION %d", i, cases[i].bit,
		    cases[i].halted_section);
	}
	seq_rig_destroy(&rig);
}

/*
 * UCSR1: the latches, bit 0 the core's composite error and bit 31 NEXUS
 * ERROR over the source's group, the reserved bits 1, with HOST_VALUE and
 * the composite error's EXCEPTION; GROUP_ERROR when the members' errors
 * differ, as read from the member without one.
 */
static void
test_ucsr1_rules(test_context_t *context)
{
	cm2_seq_prepared_t prepared;
	seq_core_t c;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 2, false))
		return;
	attach_one(&rig);
	c = core_of(&rig, 0);
	c.ucsr1_latched = SEQ_UCSR1_STACK_FULL;
	c.ififo_head_full = true;
	set_core(&rig, 0, &c);
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR1, 0);
	TEST_CHECK(context, prepared.reply.data == (SEQ_UCSR1_STACK_FULL |
	    SEQ_UCSR1_COMPOSITE | SEQ_UCSR1_IFOR | SEQ_UCSR1_RESERVED |
	    SEQ_UCSR1_NEXUS_COMPOSITE) && prepared.prov.reply ==
	    (CM2_SEQ_PROV_HOST_VALUE | CM2_SEQ_PROV_EXCEPTION) &&
	    prepared.prov.parity == CM2_SEQ_PROV_READ_PARITY,
	    "a group of one: 0x%08x prov 0x%x",
	    (unsigned int)prepared.reply.data,
	    (unsigned int)prepared.prov.reply);

	join(&rig, 0, 0x3, 1, true);
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR1, 0);
	TEST_CHECK(context, (prepared.reply.data & SEQ_UCSR1_COMPOSITE) == 0 &&
	    (prepared.reply.data & SEQ_UCSR1_NEXUS_COMPOSITE) != 0 &&
	    (prepared.prov.reply & CM2_SEQ_PROV_GROUP_ERROR) != 0 &&
	    (prepared.prov.reply & CM2_SEQ_PROV_ARBITRATION) == 0,
	    "core 1 of {0, 1}: bit 31 from core 0's error, GROUP_ERROR");
	seq_rig_destroy(&rig);
}

/*
 * UCCSA in register mode 0: a write takes the 18-bit host address and
 * returns the UCCSD cursor to 0; a read gives the host address while the
 * core is halted, held or in reset, the bank bits and next address with
 * HOST_VALUE while it runs, and the saved address with UCSR0 bit 9. A
 * write while running stops with control-store-busy, changing nothing.
 */
static void
test_uccsa_rules(test_context_t *context)
{
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	uint64_t before;
	seq_core_t c;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	c = core_of(&rig, 0);
	c.uccsd_cursor = 2;
	c.saved_address = 0x2abcd;
	set_core(&rig, 0, &c);
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSA,
	    UINT32_MAX, &prepared, &committed);
	TEST_CHECK(context, core_of(&rig, 0).uccsa == 0x3ffff &&
	    core_of(&rig, 0).uccsd_cursor == 0, "the write takes 18 bits and "
	    "resets the cursor");
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCCSA, 0);
	TEST_CHECK(context, prepared.reply.data == 0x3ffff &&
	    prepared.prov.reply == 0, "halted: the host address");

	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    SEQ_UCSR0_TRAP_IMAGE, &prepared, &committed);
	TEST_CHECK(context, read_reg(context, &rig, 0, CM2_SEQ_REG_UCCSA) ==
	    0x2abcd, "UCSR0 bit 9: the saved address");
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0, 0,
	    &prepared, &committed);
	c = core_of(&rig, 0);
	c.ucsr0_written = SEQ_UCSR0_RUN;
	c.reset_word_next = false;
	c.breakpoint_held = true;
	set_core(&rig, 0, &c);
	TEST_CHECK(context, read_reg(context, &rig, 0, CM2_SEQ_REG_UCCSA) ==
	    0x3ffff, "held: the host address");
	c = core_of(&rig, 0);
	c.breakpoint_held = false;
	set_core(&rig, 0, &c);
	reset_core(&rig, 0);
	TEST_CHECK(context, read_reg(context, &rig, 0, CM2_SEQ_REG_UCCSA) ==
	    0x3ffff, "in reset: the host address");
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0, 0,
	    &prepared, &committed);

	PUT(&rig, 0, 0x123, JUMP(0x123));
	c = core_of(&rig, 0);
	c.bank = 2;
	set_core(&rig, 0, &c);
	run_at(&rig, 0, 0x123);
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCCSA, 0);
	TEST_CHECK(context, prepared.outcome == CM2_SEQ_ACCEPTED &&
	    prepared.reply.data == 0x20123 && prepared.prov.reply ==
	    CM2_SEQ_PROV_HOST_VALUE, "running: the bank and next address "
	    "0x%x", (unsigned int)prepared.reply.data);
	before = digest(&rig);
	prepared = prepare(&rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSA, 5);
	TEST_CHECK(context, prepared.outcome == CM2_SEQ_STOP &&
	    prepared.stop == CM2_SEQ_STOP_CONTROL_STORE_BUSY &&
	    digest(&rig) == before, "a write while running stops");
	seq_rig_destroy(&rig);
}

/*
 * UCCSD: four writes assemble a microword, word cursor at a time, and
 * the fourth stores it at the host address, whose bank bits the store
 * ignores; four reads return its words in order and the cursor wraps;
 * with UCSR0 bit 9 the reads return the saved word. Every access carries
 * UCCSD_ORDER; a read on a group of two carries GANG_READ.
 */
static void
test_uccsd_rules(test_context_t *context)
{
	static const uint32_t words[4] = {
		0x11111111, 0x22222222, 0x33333333, 0x44444444
	};
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	seq_memories_view_t mem;
	seq_core_t c;
	seq_rig_t rig;
	bool in_order = true;

	if (!open_rig(context, &rig, 2, false))
		return;
	join(&rig, 0, 0x3, 0, false);
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSA,
	    0x10005, &prepared, &committed);
	for (uint32_t i = 0; i < 4; i++) {
		(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSD,
		    words[i], &prepared, &committed);
		in_order = in_order && prepared.prov.reply ==
		    CM2_SEQ_PROV_UCCSD_ORDER;
	}
	for (uint32_t x = 0; x < 2; x++) {
		seq_memories_view(rig.seq, x, &mem);
		in_order = in_order && memcmp(mem.raw[5].word, words,
		    sizeof(words)) == 0 && core_of(&rig, x).uccsd_cursor == 0;
	}
	TEST_CHECK(context, in_order, "the fourth write stores the word at 5 "
	    "on both members");

	for (uint32_t i = 0; i < 5; i++) {
		cm2_error_t error = { 0 };

		prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCCSD, 0);
		TEST_CHECK_STATUS(context, commit(&rig, &prepared, &committed,
		    &error), CM2_OK, &error);
		TEST_CHECK(context, prepared.reply.data == words[i % 4] &&
		    prepared.prov.reply == (CM2_SEQ_PROV_UCCSD_ORDER |
		    CM2_SEQ_PROV_GANG_READ), "read %u: 0x%08x prov 0x%x",
		    (unsigned int)i, (unsigned int)prepared.reply.data,
		    (unsigned int)prepared.prov.reply);
	}

	c = core_of(&rig, 0);
	c.saved_word.word[1] = 0xabcdef01;
	set_core(&rig, 0, &c);
	c = core_of(&rig, 1);
	c.saved_word.word[1] = 0xabcdef01;
	set_core(&rig, 1, &c);
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    SEQ_UCSR0_TRAP_IMAGE, &prepared, &committed);
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSA, 0,
	    &prepared, &committed);
	(void)read_reg(context, &rig, 0, CM2_SEQ_REG_UCCSD);
	TEST_CHECK(context, read_reg(context, &rig, 0, CM2_SEQ_REG_UCCSD) ==
	    0xabcdef01, "UCSR0 bit 9: the saved word");
	seq_rig_destroy(&rig);
}

/*
 * A UCCSD write reaches every member of the write group with each
 * member's own host address and cursor: members whose addresses differ
 * store at their own, and only a member whose cursor stands at 3 stores.
 */
static void
test_uccsd_members(test_context_t *context)
{
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	seq_memories_view_t mem;
	seq_core_t c;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 4, false))
		return;
	join(&rig, 0, 0x7, 0, false);
	for (uint32_t x = 0; x < 3; x++) {
		c = core_of(&rig, x);
		c.uccsa = 0x20 + x;
		c.uccsd_cursor = x == 2 ? 2 : 3;
		c.uccsd_word.word[0] = 0x100 + x;
		set_core(&rig, x, &c);
	}
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSD,
	    0xabc, &prepared, &committed);
	for (uint32_t x = 0; x < 3; x++) {
		seq_memories_view(rig.seq, x, &mem);
		TEST_CHECK(context, (x == 2) == (mem.raw[0x20 + x].word[0] ==
		    0) && (x == 2 || (mem.raw[0x20 + x].word[0] == 0x100 + x &&
		    mem.raw[0x20 + x].word[3] == 0xabc)), "core %u: stored "
		    "at its own address only at cursor 3", (unsigned int)x);
	}
	TEST_CHECK(context, core_of(&rig, 0).uccsd_cursor == 0 &&
	    core_of(&rig, 2).uccsd_cursor == 3 &&
	    core_of(&rig, 2).uccsd_word.word[2] == 0xabc,
	    "each cursor steps from its own place");
	seq_rig_destroy(&rig);
}

/*
 * Registers 2 and 3 (design-sequencer.md 5.3): in register mode 1 UCCSA
 * is register 2, which keeps bits 10:0 and reads them back at once, bit
 * 11 reading 0 and bits 31:12 1, with REGISTERS_2_3; a write setting bit
 * 11 stops with nvm-access. In mode 2 UCCSA is register 3: a read
 * returns 0xFFFFFFFF with REGISTERS_2_3 and changes nothing, and a write
 * stops with nvm-access. Every access in mode 3 stops with
 * register-mode-3. A preparation that stops changes nothing, and its
 * commit changes no register.
 */
static void
test_registers_2_3(test_context_t *context)
{
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	cm2_error_t error = { 0 };
	seq_core_t before;
	uint64_t state;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	set_mode(&rig, 0, SEQ_REGISTER_MODE_REG2);
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSA,
	    0xfffff5a5 & ~SEQ_REG2_NVM_WRITE, &prepared, &committed);
	TEST_CHECK(context, core_of(&rig, 0).reg2 == 0x5a5 &&
	    prepared.prov.reply == CM2_SEQ_PROV_REGISTERS_2_3,
	    "register 2 keeps bits 10:0");
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCCSA, 0);
	TEST_CHECK(context, prepared.reply.data == 0xfffff5a5 &&
	    prepared.prov.reply == CM2_SEQ_PROV_REGISTERS_2_3,
	    "register 2 reads 0x%08x", (unsigned int)prepared.reply.data);

	state = digest(&rig);
	prepared = prepare(&rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSA,
	    SEQ_REG2_NVM_WRITE);
	TEST_CHECK(context, prepared.outcome == CM2_SEQ_STOP &&
	    prepared.stop == CM2_SEQ_STOP_NVM_ACCESS &&
	    prepared.prov.reply == CM2_SEQ_PROV_REGISTERS_2_3 &&
	    digest(&rig) == state, "a write setting bit 11 stops with "
	    "nvm-access, resting on seq-registers-2-3");

	/*
	 * TMC's hard-error report reads register 3 on every hard error
	 * (research survey 68): the read answers, and only a write stops.
	 */
	set_mode(&rig, 0, SEQ_REGISTER_MODE_REG3);
	state = digest(&rig);
	prepared = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCCSA, 0);
	TEST_CHECK(context, prepared.outcome == CM2_SEQ_ACCEPTED &&
	    prepared.reply.data == 0xffffffffu &&
	    prepared.prov.reply == CM2_SEQ_PROV_REGISTERS_2_3 &&
	    digest(&rig) == state, "mode 2 read: register 3 reads "
	    "0x%08x, resting on seq-registers-2-3, its preparation "
	    "changing nothing", (unsigned int)prepared.reply.data);
	before = core_of(&rig, 0);
	TEST_CHECK_STATUS(context, commit(&rig, &prepared, &committed,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, !committed.stopped &&
	    same_core(&before, seq_core(rig.seq, 0)) &&
	    seq_stop_record(rig.seq) == NULL,
	    "mode 2 read: its commit changes no register and does not stop");
	state = digest(&rig);
	prepared = prepare(&rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSA, 0);
	TEST_CHECK(context, prepared.outcome == CM2_SEQ_STOP &&
	    prepared.stop == CM2_SEQ_STOP_NVM_ACCESS &&
	    prepared.prov.reply == 0 && digest(&rig) == state,
	    "mode 2 write: nvm-access, changing nothing");
	set_mode(&rig, 0, SEQ_REGISTER_MODE_UNKNOWN);
	for (uint32_t k = CM2_SEQ_READ; k <= CM2_SEQ_WRITE; k++) {
		prepared = prepare(&rig, 0, (cm2_seq_op_kind_t)k,
		    CM2_SEQ_REG_UCCSA, 0);
		TEST_CHECK(context, prepared.outcome == CM2_SEQ_STOP &&
		    prepared.stop == CM2_SEQ_STOP_REGISTER_MODE_3, "mode 3 %s: "
		    "register-mode-3", kind_names[k]);
	}
	before = core_of(&rig, 0);
	TEST_CHECK_STATUS(context, commit(&rig, &prepared, &committed,
	    &error), CM2_OK, &error);
	TEST_CHECK(context, committed.stopped &&
	    same_core(&before, seq_core(rig.seq, 0)) &&
	    seq_stop_record(rig.seq) != NULL &&
	    seq_stop_record(rig.seq)->reason == CM2_SEQ_STOP_REGISTER_MODE_3,
	    "the stop's commit changes no register");
	seq_rig_destroy(&rig);
}

/*
 * A write that starts a core whose next word has BREAKPOINT holds it
 * before the word, with the trap image showing the word's address and
 * raw word and UCSR0 bit 4 read 1; CONTINUE releases it to run. With the
 * reset word pending, the start holds nothing.
 */
static void
test_breakpoint_write(test_context_t *context)
{
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	seq_memories_view_t mem;
	seq_core_t c;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	PUT(&rig, 0, 0x40, FIELD(BREAKPOINT, 1), JUMP(0x40));
	c = core_of(&rig, 0);
	c.reset_word_next = false;
	c.next_address = 0x40;
	c.bank = 1;
	set_core(&rig, 0, &c);

	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    SEQ_UCSR0_RUN, &prepared, &committed);
	c = core_of(&rig, 0);
	seq_memories_view(rig.seq, 0, &mem);
	TEST_CHECK(context, c.breakpoint_held && !seq_core_running(&c) &&
	    c.saved_address == 0x10040 && memcmp(&c.saved_word, &mem.raw[0x40],
	    sizeof(c.saved_word)) == 0, "the start holds the core before "
	    "its breakpoint word");
	TEST_CHECK(context, (read_reg(context, &rig, 0, CM2_SEQ_REG_UCSR0) &
	    SEQ_UCSR0_BREAKPOINT) != 0, "UCSR0 bit 4 reads 1");
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    SEQ_UCSR0_RUN | SEQ_UCSR0_CONTINUE, &prepared, &committed);
	c = core_of(&rig, 0);
	TEST_CHECK(context, !c.breakpoint_held && c.breakpoint_released &&
	    seq_core_running(&c), "CONTINUE releases it");
	seq_rig_destroy(&rig);

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	PUT(&rig, 0, 0x0, FIELD(BREAKPOINT, 1));
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    SEQ_UCSR0_RUN, &prepared, &committed);
	c = core_of(&rig, 0);
	TEST_CHECK(context, !c.breakpoint_held && seq_core_running(&c) &&
	    c.reset_word_next, "with the reset word pending the start holds "
	    "nothing");
	seq_rig_destroy(&rig);

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	PUT(&rig, 0, 0x40, FIELD(BREAKPOINT, 1), JUMP(0x40));
	run_at(&rig, 0, 0x40);
	(void)host_op(context, &rig, 0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0,
	    SEQ_UCSR0_RUN | SEQ_UCSR0_MASK_SEQ, &prepared, &committed);
	c = core_of(&rig, 0);
	TEST_CHECK(context, !c.breakpoint_held && seq_core_running(&c),
	    "a write to a running core starts nothing and holds nothing");
	seq_rig_destroy(&rig);
}

/*
 * cm2_seq_sample() takes nothing and makes no array call for a push, in
 * reset and with full chips, in strict mode; nor for a UCSR1 read, nor
 * for a UCSR0 read whose members all send their shift registers. A
 * UCSR0 read whose sample stops a strict array sets stopped and leaves
 * the sequencer unchanged.
 */
static void
test_samples(test_context_t *context)
{
	seq_core_t cores[2], c;
	cm2_seq_samples_t samples;
	cm2_error_t error = { 0 };
	cm2_seq_op_t op;
	seq_rig_t rig;
	uint64_t before;

	if (!open_rig(context, &rig, 2, true))
		return;
	attach_one(&rig);
	join(&rig, 1, 0x2, 1, true);
	reset_core(&rig, 0);
	fill(&rig, 1, SEQ_FIFO_INPUT, SEQ_FIFO_DEPTH, 1);
	c = core_of(&rig, 1);
	c.global_from_sr = true;
	set_core(&rig, 1, &c);
	before = digest(&rig);
	for (uint32_t host = 0; host < 2; host++) {
		static const struct {
			cm2_seq_op_kind_t	kind;
			cm2_seq_reg_t		reg;
		} quiet[] = {
			{ CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0 },
			{ CM2_SEQ_READ, CM2_SEQ_REG_UCSR1 },
		};

		for (size_t i = 0; i < CM2_NITEMS(quiet); i++) {
			op = seq_host_op(host, quiet[i].kind, quiet[i].reg, 0);
			TEST_CHECK_STATUS(context, cm2_seq_sample(rig.seq,
			    &rig.env, &rig.route, &op, &samples, &error),
			    CM2_OK, &error);
			TEST_CHECK(context, samples.taken == 0 &&
			    !samples.stopped, "host %u %s takes nothing",
			    (unsigned int)host, kind_names[quiet[i].kind]);
		}
	}
	op = seq_host_op(1, CM2_SEQ_READ, CM2_SEQ_REG_UCSR0, 0);
	TEST_CHECK_STATUS(context, cm2_seq_sample(rig.seq, &rig.env,
	    &rig.route, &op, &samples, &error), CM2_OK, &error);
	TEST_CHECK(context, samples.taken == 0 && digest(&rig) == before &&
	    cm2_array_run_state(rig.array) == CM2_ARRAY_RUNNING &&
	    nothing_recorded(&rig), "nothing sampled, nothing recorded");

	op = seq_host_op(0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR0, 0);
	cores[0] = core_of(&rig, 0);
	cores[1] = core_of(&rig, 1);
	TEST_CHECK_STATUS(context, cm2_seq_sample(rig.seq, &rig.env,
	    &rig.route, &op, &samples, &error), CM2_OK, &error);
	TEST_CHECK(context, samples.taken == 0x1 && samples.stopped &&
	    cm2_array_run_state(rig.array) != CM2_ARRAY_RUNNING &&
	    seq_failure(rig.seq) == NULL && seq_host_generation(rig.seq) == 0 &&
	    seq_stop_record(rig.seq) == NULL &&
	    same_core(&cores[0], seq_core(rig.seq, 0)) &&
	    same_core(&cores[1], seq_core(rig.seq, 1)) &&
	    fifo_count(&rig, 1, SEQ_FIFO_INPUT) == SEQ_FIFO_DEPTH,
	    "a strict sample stops the array and leaves the sequencer");
	seq_rig_destroy(&rig);
}

/* Fail rig's sequencer through a stale commit; its message. */
static void
fail_sequencer(test_context_t *context, seq_rig_t *rig)
{
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	cm2_error_t error = { 0 };

	prepared = prepare(rig, 0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, 1);
	TEST_CHECK_STATUS(context, cm2_seq_route_changed(rig->seq, &error),
	    CM2_OK, &error);
	TEST_CHECK_STATUS(context, commit(rig, &prepared, &committed, &error),
	    CM2_ERR_INTERNAL, &error);
}

/* The entry point a sticky-failure case calls on a failed sequencer. */
typedef enum entry_call {
	CALL_SLOT,
	CALL_COMMIT,
	CALL_HOST_BATCH,
	CALL_RESTORE,
	CALL_ROUTE_CHANGED
} entry_call_t;

static cm2_status_t
make_call(seq_rig_t *rig, entry_call_t call, cm2_error_t *error)
{
	static const uint8_t no_form[1];
	seq_host_batch_t batch;
	cm2_seq_committed_t committed;
	cm2_seq_prepared_t prepared;
	seq_slot_result_t result;
	seq_host_done_t done;
	bool stopped;

	bzero(&batch, sizeof(batch));
	batch.kind = CM2_SEQ_PUSH;
	batch.cores = 0x1;
	batch.source = -1;
	switch (call) {
	case CALL_SLOT:
		return (seq_rig_slot(rig, &result, error));
	case CALL_COMMIT:
		prepared = prepare(rig, 0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, 1);
		return (commit(rig, &prepared, &committed, error));
	case CALL_HOST_BATCH:
		return (seq_rig_host_batch(rig, &batch, &done, &stopped,
		    error));
	case CALL_RESTORE:
		return (seq_restore_state(rig->seq, &rig->env, no_form, 0,
		    &stopped, error));
	case CALL_ROUTE_CHANGED:
		return (cm2_seq_route_changed(rig->seq, error));
	}
	abort();
}

/*
 * Sticky failure: once an entry point has failed, every entry point is
 * refused with CM2_ERR_INTERNAL naming the first failure, which stays
 * the sequencer's, and changes nothing (state, cycle, timing, budget).
 * The readers and the pure host functions keep working.
 */
static void
test_sticky_failure(test_context_t *context)
{
	static const entry_call_t calls[] = {
		CALL_SLOT, CALL_COMMIT, CALL_HOST_BATCH, CALL_RESTORE,
		CALL_ROUTE_CHANGED,
	};
	char first[CM2_ERROR_MESSAGE_MAX];
	cm2_seq_prepared_t prepared;
	cm2_seq_lines_t lines;
	cm2_seq_skew_t skew;
	uint64_t before, used;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 2, false))
		return;
	attach_one(&rig);
	PUT(&rig, 1, 0x100, JUMP(0x100));
	run_at(&rig, 1, 0x100);
	fail_sequencer(context, &rig);
	if (!TEST_REQUIRE(context, seq_failure(rig.seq) != NULL,
	    "the stale commit failed nothing")) {
		seq_rig_destroy(&rig);
		return;
	}
	(void)snprintf(first, sizeof(first), "%s",
	    seq_failure(rig.seq)->message);
	before = digest(&rig);
	used = cm2_budget_used(&rig.budget, CM2_RESOURCE_MICROCYCLES);
	for (size_t i = 0; i < CM2_NITEMS(calls); i++) {
		cm2_error_t error = { 0 };

		TEST_CHECK_STATUS(context, make_call(&rig, calls[i], &error),
		    CM2_ERR_INTERNAL, &error);
		TEST_CHECK(context, strstr(error.message, first) != NULL &&
		    strcmp(seq_failure(rig.seq)->message, first) == 0 &&
		    digest(&rig) == before && cm2_budget_used(&rig.budget,
		    CM2_RESOURCE_MICROCYCLES) == used, "call %zu: %s", i,
		    error.message);
	}

	prepared = prepare(&rig, 0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, 1);
	cm2_seq_lines(rig.seq, 0, &lines);
	TEST_CHECK(context, prepared.outcome == CM2_SEQ_ACCEPTED &&
	    lines.ififo_capacity == SEQ_FIFO_DEPTH &&
	    seq_core(rig.seq, 1)->next_address == 0x100 &&
	    cm2_seq_route_in_step(rig.seq, &rig.route, &skew) &&
	    cm2_seq_next_change(rig.seq, &prepared, &rig.timing) == UINT64_MAX,
	    "the readers work on a failed sequencer");
	seq_rig_destroy(&rig);
}

/*
 * An R0 commit is an entry point: it advances the host generation by
 * one (the epoch cases show that a preparation made before it goes
 * stale); one after a failure is a case of test_sticky_failure.
 */
static void
test_route_changed_entry(test_context_t *context)
{
	cm2_error_t error = { 0 };
	uint64_t generation;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false))
		return;
	generation = seq_host_generation(rig.seq);
	TEST_CHECK_STATUS(context, cm2_seq_route_changed(rig.seq, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, seq_host_generation(rig.seq) == generation + 1 &&
	    seq_failure(rig.seq) == NULL, "an R0 commit advances the host "
	    "generation by one");
	seq_rig_destroy(&rig);
}

/*
 * A machine whose restore was refused for a truncated form, and one
 * refused for having run first, are released by seq_destroy(), the
 * sanitizer builds checking that nothing leaks.
 */
static void
test_destroy_abandoned(test_context_t *context)
{
	seq_form_bytes_t saved = { 0 };
	cm2_error_t error = { 0 };
	seq_rig_t rig;
	bool stopped;

	if (!open_rig(context, &rig, 2, false))
		return;
	seq_form_save(rig.seq, &saved);
	TEST_CHECK_STATUS(context, seq_restore_state(rig.seq, &rig.env,
	    saved.bytes, saved.length - 1, &stopped, &error), CM2_ERR_INVALID,
	    &error);
	TEST_CHECK(context, seq_failure(rig.seq) != NULL &&
	    !seq_batch_is_open(rig.seq), "the refused form fails the restore");
	seq_rig_destroy(&rig);

	if (!open_rig(context, &rig, 2, false))
		return;
	TEST_CHECK_STATUS(context, cm2_seq_route_changed(rig.seq, &error),
	    CM2_OK, &error);
	TEST_CHECK_STATUS(context, seq_restore_state(rig.seq, &rig.env,
	    saved.bytes, saved.length, &stopped, &error), CM2_ERR_INTERNAL,
	    &error);
	TEST_CHECK(context, seq_failure(rig.seq) != NULL &&
	    !seq_batch_is_open(rig.seq), "a restore of a used machine fails "
	    "it");
	seq_rig_destroy(&rig);
	seq_form_bytes_free(&saved);
}

/* How test_commit_forged forges a preparation the state does not give. */
typedef enum forgery {
	FORGE_POP_EMPTY,	/* an ACCEPTED pop of empty chips */
	FORGE_POP_WORD,		/* a pop whose reply is not the head */
	FORGE_PUSH_FULL,	/* an ACCEPTED push to full chips */
	FORGE_STOP_REASON,	/* a stop no member raises */
	FORGE_CORES,		/* cores the machine lacks */
	FORGE_REGISTER		/* a read changed to a write that stops */
} forgery_t;

/*
 * The commit checks a preparation against the state and the batch's
 * report, whatever made it: a forged preparation of the current epoch
 * fails with CM2_ERR_INTERNAL naming the mismatch and fails the
 * sequencer. Every forgery but a pop's reply is refused by the outcome
 * the state gives, or by the cores, before anything changes; the reply
 * is found against what the batch's pop removed.
 */
static void
test_commit_forged(test_context_t *context)
{
	static const struct {
		const char	*name;
		forgery_t	 forgery;
		const char	*message;
	} cases[] = {
		{ "a pop of empty chips", FORGE_POP_EMPTY,
		    "prepared ACCEPTED and the state gives WAIT" },
		{ "a pop of another word", FORGE_POP_WORD, "not the prepared" },
		{ "a push to full chips", FORGE_PUSH_FULL,
		    "prepared ACCEPTED and the state gives DROPPED" },
		{ "a stop no member raises", FORGE_STOP_REASON,
		    "prepared STOP and the state gives ACCEPTED" },
		{ "cores the machine lacks", FORGE_CORES, "of a machine of 1" },
		{ "a read changed to a write", FORGE_REGISTER,
		    "prepared ACCEPTED and the state gives STOP" },
	};

	for (size_t i = 0; i < CM2_NITEMS(cases); i++) {
		cm2_seq_committed_t committed;
		cm2_seq_prepared_t p;
		cm2_error_t error = { 0 };
		seq_rig_t rig;
		uint64_t before;

		if (!open_rig(context, &rig, 1, false))
			return;
		attach_one(&rig);
		switch (cases[i].forgery) {
		case FORGE_POP_EMPTY:
			p = prepare(&rig, 0, CM2_SEQ_POP, CM2_SEQ_REG_UCSR0, 0);
			p.outcome = CM2_SEQ_ACCEPTED;
			break;
		case FORGE_POP_WORD:
			fill(&rig, 0, SEQ_FIFO_OUTPUT, 1, 0x50);
			p = prepare(&rig, 0, CM2_SEQ_POP, CM2_SEQ_REG_UCSR0, 0);
			p.reply.data = 0x51;
			break;
		case FORGE_PUSH_FULL:
			fill(&rig, 0, SEQ_FIFO_INPUT, SEQ_FIFO_DEPTH, 1);
			p = prepare(&rig, 0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, 0);
			p.outcome = CM2_SEQ_ACCEPTED;
			break;
		case FORGE_STOP_REASON:
			p = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCCSD, 0);
			p.outcome = CM2_SEQ_STOP;
			p.stop = CM2_SEQ_STOP_NVM_ACCESS;
			break;
		case FORGE_CORES:
			p = prepare(&rig, 0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, 0);
			p.cores = 0x3;
			break;
		case FORGE_REGISTER:
			PUT(&rig, 0, 0x100, JUMP(0x100));
			run_at(&rig, 0, 0x100);
			p = prepare(&rig, 0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR0, 0);
			p.op.kind = CM2_SEQ_WRITE;
			p.op.reg = CM2_SEQ_REG_UCCSD;
			break;
		}
		before = digest(&rig);
		TEST_CHECK_STATUS(context, commit(&rig, &p, &committed,
		    &error), CM2_ERR_INTERNAL, &error);
		TEST_CHECK(context, strstr(error.message, cases[i].message) !=
		    NULL && seq_failure(rig.seq) != NULL &&
		    seq_stop_record(rig.seq) == NULL, "%s: %s", cases[i].name,
		    error.message);
		TEST_CHECK(context, (digest(&rig) == before) ==
		    (cases[i].forgery != FORGE_POP_WORD), "%s: the refusal "
		    "comes before the batch, or after it", cases[i].name);
		seq_rig_destroy(&rig);
	}
}

/* A slot observer that commits a host operation from inside the slot. */
typedef struct reentry {
	seq_rig_t		*rig;
	cm2_seq_prepared_t	 prepared;
	cm2_status_t		 status;
	cm2_error_t		 error;
	int			 calls;
} reentry_t;

static void
commit_inside_slot(void *self, uint32_t core CM2_UNUSED,
    const seq_samples_t *samples CM2_UNUSED,
    const seq_delta_t *delta CM2_UNUSED, const seq_effects_t *fx CM2_UNUSED)
{
	reentry_t *r = self;
	cm2_seq_committed_t committed;

	r->calls++;
	r->status = cm2_seq_commit(r->rig->seq, &r->rig->env, &r->prepared,
	    &committed, &r->error);
}

/*
 * A slot observer calling cm2_seq_commit() is a nested entry: the
 * commit is refused, which fails the sequencer, and the slot then
 * commits nothing.
 */
static void
test_observer_reentry(test_context_t *context)
{
	seq_slot_observer_t observer;
	seq_slot_result_t result;
	cm2_error_t error = { 0 };
	reentry_t r;
	seq_core_t before;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	PUT(&rig, 0, 0x100, JUMP(0x100));
	run_at(&rig, 0, 0x100);
	bzero(&r, sizeof(r));
	r.rig = &rig;
	r.prepared = prepare(&rig, 0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, 1);
	observer.self = &r;
	observer.core_slot = commit_inside_slot;
	rig.env.observer = &observer;
	before = core_of(&rig, 0);

	TEST_CHECK_STATUS(context, seq_rig_slot(&rig, &result, &error),
	    CM2_ERR_INTERNAL, &error);
	TEST_CHECK(context, r.calls == 1 && r.status == CM2_ERR_INTERNAL &&
	    strstr(r.error.message, "inside another") != NULL &&
	    failed_with(&rig, "inside another"), "the nested commit is "
	    "refused and fails the sequencer: %s", r.error.message);
	TEST_CHECK(context, same_core(&before, seq_core(rig.seq, 0)) &&
	    fifo_count(&rig, 0, SEQ_FIFO_INPUT) == 0,
	    "the slot commits nothing");
	seq_rig_destroy(&rig);
}

/* How a misuse a host operation must stop the process makes. */
typedef enum fatal_misuse {
	FATAL_STALE_SAMPLES,	/* samples of another epoch */
	FATAL_HOST_4,		/* host 4 */
	FATAL_UCSR1_WRITE,	/* a UCSR1 write */
	FATAL_KIND		/* a kind out of range */
} fatal_misuse_t;

/* A misuse, made on a rig. */
typedef struct misuse_call {
	seq_rig_t	*rig;
	fatal_misuse_t	 misuse;
} misuse_call_t;

static void
make_misuse(void *argument)
{
	misuse_call_t *call = argument;
	seq_rig_t *rig = call->rig;
	cm2_seq_samples_t samples;
	cm2_seq_prepared_t prepared;
	cm2_error_t error = { 0 };
	cm2_seq_op_t op = seq_host_op(0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, 0);

	(void)cm2_seq_sample(rig->seq, &rig->env, &rig->route, &op,
	    &samples, &error);
	switch (call->misuse) {
	case FATAL_STALE_SAMPLES:
		samples.epoch++;
		break;
	case FATAL_HOST_4:
		op.host = CM2_NEXUS_HOSTS;
		break;
	case FATAL_UCSR1_WRITE:
		op.kind = CM2_SEQ_WRITE;
		op.reg = CM2_SEQ_REG_UCSR1;
		break;
	case FATAL_KIND:
		op.kind = (cm2_seq_op_kind_t)(CM2_SEQ_WRITE + 1);
		break;
	}
	cm2_seq_prepare(rig->seq, &rig->route, &rig->timing, &op,
	    &samples, &prepared);
}

/* Whether misuse, made in a child, stops it through cm2_fatal(). */
static bool
misuse_stops(seq_rig_t *rig, fatal_misuse_t misuse)
{
	misuse_call_t call = { rig, misuse };

	return (test_child_aborts(make_misuse, &call));
}

/*
 * Samples of another epoch, a host of 4 or more, a UCSR1 write and an
 * operation kind out of range are bugs in the FEBI, which preparation
 * stops through cm2_fatal().
 */
static void
test_prepare_misuse(test_context_t *context)
{
	static const struct {
		const char	*name;
		fatal_misuse_t	 misuse;
	} cases[] = {
		{ "stale samples", FATAL_STALE_SAMPLES },
		{ "host 4", FATAL_HOST_4 },
		{ "a UCSR1 write", FATAL_UCSR1_WRITE },
		{ "a kind out of range", FATAL_KIND },
	};
	seq_rig_t rig;

	if (!open_rig(context, &rig, 1, false))
		return;
	attach_one(&rig);
	for (size_t i = 0; i < CM2_NITEMS(cases); i++)
		TEST_CHECK(context, misuse_stops(&rig, cases[i].misuse),
		    "%s did not stop the process", cases[i].name);
	seq_rig_destroy(&rig);
}

/*
 * The host's lines (design-partitions.md 6.4): the input side from the
 * lowest member of W(h), the output side from r(h), the exception over
 * W(h) with GROUP_ERROR where the members differ, each value's
 * provenance ORed over the members its side's operations act on; a host
 * without a target reads the absent values.
 */
static void
test_host_lines(test_context_t *context)
{
	cm2_seq_lines_t lines;
	seq_core_t c;
	seq_rig_t rig;

	if (!open_rig(context, &rig, 4, false))
		return;
	cm2_seq_host_lines(rig.seq, &rig.route, 0, &lines);
	TEST_CHECK(context, lines.ififo_capacity == 0 && !lines.ififo_ready &&
	    lines.ififo_empty && lines.ofifo_words == 0 && !lines.ofifo_ready &&
	    lines.ofifo_empty && !lines.exception && lines.prov.ififo_empty ==
	    0 && lines.prov.exception == 0, "no target: the absent values");

	fill(&rig, 0, SEQ_FIFO_INPUT, 300, 1);
	fill(&rig, 1, SEQ_FIFO_INPUT, 300, 1);
	fill(&rig, 3, SEQ_FIFO_OUTPUT, 5, 1);
	c = core_of(&rig, 1);
	c.ucsr1_latched = SEQ_UCSR1_STACK_FULL;
	c.ififo_head_full = true;
	set_core(&rig, 1, &c);
	join(&rig, 0, 0x3, 3, true);
	cm2_seq_host_lines(rig.seq, &rig.route, 0, &lines);
	TEST_CHECK(context, lines.ififo_capacity == 212 && lines.ififo_half &&
	    lines.prov.ififo_ready == CM2_SEQ_PROV_IFIFO_READY &&
	    lines.prov.ififo_capacity == CM2_SEQ_PROV_IFIFO_CAPACITY &&
	    lines.ofifo_words == 5 && lines.prov.ofifo_words == 0 &&
	    lines.exception && lines.prov.exception ==
	    (CM2_SEQ_PROV_EXCEPTION | CM2_SEQ_PROV_GROUP_ERROR),
	    "W {0, 1} read from 3: capacity %u, words %u, prov 0x%x",
	    (unsigned int)lines.ififo_capacity, (unsigned int)lines.ofifo_words,
	    (unsigned int)lines.prov.exception);
	seq_rig_destroy(&rig);
}

static const test_case_t cases[] = {
	TEST_CASE(test_outcome_rule),
	TEST_CASE(test_outcomes_reached),
	TEST_CASE(test_prepare_pure),
	TEST_CASE(test_epoch_stale),
	TEST_CASE(test_epoch_no_commit),
	TEST_CASE(test_epoch_immediate),
	TEST_CASE(test_groups_write),
	TEST_CASE(test_commit_out_of_step),
	TEST_CASE(test_groups_read),
	TEST_CASE(test_pop_answering_member),
	TEST_CASE(test_groups_mixed),
	TEST_CASE(test_route_in_step),
	TEST_CASE(test_slot_pending_skew),
	TEST_CASE(test_route_pending_skew),
	TEST_CASE(test_host_lines),
	TEST_CASE(test_host_fifo_fill),
	TEST_CASE(test_host_fifo_reset),
	TEST_CASE(test_host_fifo_pending),
	TEST_CASE(test_digest_dirty_flag),
	TEST_CASE(test_shape_steps),
	TEST_CASE(test_fifo_delivery),
	TEST_CASE(test_ucsr0_rules),
	TEST_CASE(test_ucsr0_global),
	TEST_CASE(test_ucsr1_rules),
	TEST_CASE(test_uccsa_rules),
	TEST_CASE(test_uccsd_rules),
	TEST_CASE(test_uccsd_members),
	TEST_CASE(test_registers_2_3),
	TEST_CASE(test_breakpoint_write),
	TEST_CASE(test_samples),
	TEST_CASE(test_sticky_failure),
	TEST_CASE(test_route_changed_entry),
	TEST_CASE(test_destroy_abandoned),
	TEST_CASE(test_commit_forged),
	TEST_CASE(test_observer_reentry),
	TEST_CASE(test_prepare_misuse),
};

int
main(void)
{
	return (test_main("seq_host", cases, CM2_NITEMS(cases)));
}

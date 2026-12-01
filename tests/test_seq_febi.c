/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The port's operations over a machine's sequencer (seq_febi.c;
 * design-sequencer.md 7.2): each binds the sequencer and the machine's
 * environment and converts nothing, so a script of host operations made
 * through the table leaves the same preparations, outcomes, lines and
 * state as the same script made through the cm2_seq_ functions directly,
 * on two rigs of two cores, whose host 0 reaches both.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/fastpath.h>

#include "seq/seq.h"
#include "seq/seq_port.h"
#include "seq/seq_units.h"
#include "support/seq_rig.h"
#include "support/seq_rig_host.h"
#include "harness.h"

#define CORES	2

/* The loader's halting reset pulse (manual 10.3). */
#define UCSR0_RESET_LOW		0x1ceu
#define UCSR0_RESET_HIGH	0x1cfu
#define UCSR0_HALTED		0x1c8u

static bool
open_rig(test_context_t *context, seq_rig_t *rig)
{
	seq_rig_params_t params = {
		.fastpaths = context->fastpaths,
		.cores = CORES,
		.microcycles = CM2_BUDGET_UNLIMITED,
	};
	cm2_error_t error = { 0 };

	return (TEST_REQUIRE_STATUS(context, seq_rig_create(rig, &params,
	    &error), CM2_OK, &error));
}

static bool
prepared_equal(const cm2_seq_prepared_t *a, const cm2_seq_prepared_t *b)
{
	return (a->op.kind == b->op.kind && a->op.reg == b->op.reg &&
	    a->op.host == b->op.host && a->op.word.data == b->op.word.data &&
	    a->op.word.parity_ok == b->op.word.parity_ok &&
	    a->cores == b->cores && a->source == b->source &&
	    a->arbitrated == b->arbitrated &&
	    a->reply.data == b->reply.data &&
	    a->reply.parity_ok == b->reply.parity_ok &&
	    a->epoch == b->epoch && a->prov.reply == b->prov.reply &&
	    a->prov.parity == b->prov.parity && a->outcome == b->outcome &&
	    a->stop == b->stop);
}

static bool
lines_equal(const cm2_seq_lines_t *a, const cm2_seq_lines_t *b)
{
	bool equal = a->exception == b->exception &&
	    a->prov.exception == b->prov.exception;

#define LINE_EQUAL(type, name)						\
	equal = equal && a->name == b->name &&				\
	    a->prov.name == b->prov.name;
	CM2_SEQ_FIFO_LINES(LINE_EQUAL)
#undef LINE_EQUAL
	return (equal);
}

/*
 * One host operation on both rigs, directly on one and through the
 * table on the other; the preparations, the lines before it, the next
 * change and, when the outcome commits, the commits and the state after
 * must agree.
 */
static void
both_do(test_context_t *context, seq_rig_t *direct, seq_rig_t *ported,
    seq_febi_t *port, const cm2_seq_op_t *op, const char *what)
{
	cm2_seq_prepared_t a, b;
	cm2_seq_committed_t committed_a, committed_b;
	cm2_seq_samples_t samples;
	cm2_seq_lines_t lines_a, lines_b;
	cm2_error_t error = { 0 };
	cm2_status_t status_a, status_b;

	cm2_seq_host_lines(direct->seq, &direct->route, op->host, &lines_a);
	seq_febi_ops.host_lines(port, &ported->route, op->host, &lines_b);
	TEST_CHECK(context, lines_equal(&lines_a, &lines_b), "%s: the lines "
	    "differ", what);

	seq_host_prepare(direct->seq, &direct->env, op, &a);
	if (!TEST_REQUIRE_STATUS(context, seq_febi_ops.sample(port,
	    &ported->route, op, &samples, &error), CM2_OK, &error))
		return;
	seq_febi_ops.prepare(port, &ported->route, op, &samples, &b);
	TEST_CHECK(context, prepared_equal(&a, &b), "%s: the preparations "
	    "differ", what);
	TEST_CHECK(context, cm2_seq_next_change(direct->seq, &a,
	    &direct->timing) == seq_febi_ops.next_change(port, &b),
	    "%s: the next changes differ", what);
	if (a.outcome != CM2_SEQ_ACCEPTED && a.outcome != CM2_SEQ_STOP)
		return;

	status_a = cm2_seq_commit(direct->seq, &direct->env, &a, &committed_a,
	    &error);
	status_b = seq_febi_ops.commit(port, &b, &committed_b,
	    &error);
	TEST_CHECK(context, status_a == CM2_OK && status_b == CM2_OK &&
	    committed_a.lines_changed == committed_b.lines_changed &&
	    committed_a.stopped == committed_b.stopped &&
	    seq_host_state_digest(direct->seq, &direct->env) ==
	    seq_host_state_digest(ported->seq, &ported->env),
	    "%s: the commits differ: %s", what, error.message);
}

static void
test_operations_pass_through(test_context_t *context)
{
	static const uint32_t ucsr0[] = { UCSR0_RESET_LOW, UCSR0_RESET_HIGH,
	    UCSR0_RESET_LOW, UCSR0_HALTED };
	seq_rig_t direct, ported;
	cm2_seq_skew_t skew_a, skew_b;
	cm2_seq_op_t op;
	seq_febi_t port;
	cm2_error_t error = { 0 };
	uint64_t generation;

	if (!open_rig(context, &direct))
		return;
	if (!open_rig(context, &ported)) {
		seq_rig_destroy(&direct);
		return;
	}
	port.seq = ported.seq;
	port.env = &ported.env;
	seq_host_route(&direct.route, 0, 0x3, 0, false);
	seq_host_route(&ported.route, 0, 0x3, 0, false);

	for (size_t i = 0; i < CM2_NITEMS(ucsr0); i++) {
		op = seq_host_op(0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCSR0, ucsr0[i]);
		both_do(context, &direct, &ported, &port, &op, "a UCSR0 write");
	}
	for (uint32_t word = 1; word <= 3; word++) {
		op = seq_host_op(0, CM2_SEQ_PUSH, CM2_SEQ_REG_UCSR0, word);
		both_do(context, &direct, &ported, &port, &op, "a push");
	}
	op = seq_host_op(0, CM2_SEQ_READ, CM2_SEQ_REG_UCSR0, 0);
	both_do(context, &direct, &ported, &port, &op, "a UCSR0 read");
	op = seq_host_op(0, CM2_SEQ_POP, CM2_SEQ_REG_UCSR0, 0);
	both_do(context, &direct, &ported, &port, &op, "a pop that waits");
	op = seq_host_op(0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSA, 0x10);
	both_do(context, &direct, &ported, &port, &op, "a UCCSA write");
	op = seq_host_op(0, CM2_SEQ_WRITE, CM2_SEQ_REG_UCCSD, 0x1234);
	both_do(context, &direct, &ported, &port, &op, "a UCCSD write");

	/* The in-step check and the R0 commit's generation pass through. */
	seq_host_route(&direct.route, 0, 0x1, 0, false);
	seq_host_route(&ported.route, 0, 0x1, 0, false);
	TEST_CHECK(context, cm2_seq_route_in_step(direct.seq, &direct.route,
	    &skew_a) == seq_febi_ops.route_in_step(&port, &ported.route,
	    &skew_b), "the in-step checks differ");
	generation = seq_host_generation(ported.seq);
	TEST_CHECK_STATUS(context, seq_febi_ops.route_changed(&port, &error),
	    CM2_OK, &error);
	TEST_CHECK(context, seq_host_generation(ported.seq) == generation + 1,
	    "the R0 commit through the table advanced the generation from "
	    "%llu to %llu", (unsigned long long)generation,
	    (unsigned long long)seq_host_generation(ported.seq));

	seq_rig_destroy(&direct);
	seq_rig_destroy(&ported);
}

static const test_case_t cases[] = {
	TEST_CASE(test_operations_pass_through),
};

int
main(void)
{
	return (test_main("seq_febi", cases, CM2_NITEMS(cases)));
}

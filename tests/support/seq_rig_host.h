/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Host operations for the sequencer's tests, through the host interface
 * of seq.h, on any machine that lends a sequencer and its environment:
 * the fixture's (f->seq, &f->machine) or the rig's (rig->seq,
 * &rig->env). Each operation takes its samples with cm2_seq_sample() and
 * is prepared with cm2_seq_prepare() under env->route and env->timing,
 * as the FEBI does at an access's cut.
 *
 * The state digest covers everything a host operation could change, so
 * a test can show that a preparation, or a refused commit, changed
 * nothing.
 */

#ifndef CM2_TESTS_SEQ_RIG_HOST_H
#define CM2_TESTS_SEQ_RIG_HOST_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/error.h>

#include "seq/seq.h"

/* A host operation: data is a WRITE's data or a PUSH's word. */
cm2_seq_op_t	seq_host_op(uint32_t host, cm2_seq_op_kind_t kind,
		    cm2_seq_reg_t reg, uint32_t data);

/*
 * Sample op at the current cut and prepare it from the result. A failed
 * sample is a bug in the test's machine and aborts.
 */
void		seq_host_prepare(const seq_t *seq, const seq_env_t *env,
		    const cm2_seq_op_t *op, cm2_seq_prepared_t *prepared);

/*
 * Prepare op as seq_host_prepare() does, then commit it; returns the
 * commit's status.
 */
cm2_status_t	seq_host_do(seq_t *seq, const seq_env_t *env,
		    const cm2_seq_op_t *op, cm2_seq_prepared_t *prepared,
		    cm2_seq_committed_t *committed, cm2_error_t *error);

/*
 * Make host's route: writers is W(host), and every core of it is put in
 * one group, writers, which every other group loses, so the groups stay
 * a partition; source is r(host), or -1, with direct telling whether the
 * direct bit names it. Other hosts keep theirs.
 */
void		seq_host_route(cm2_nexus_route_t *route, uint32_t host,
		    uint8_t writers, int8_t source, bool direct);

/*
 * A digest of every state a host operation can change: the sequencer's
 * state digest (seq_state_digest()), the host generation, each control
 * store's dirty flag, which the state digest leaves out as transient,
 * whether a batch is open, the timing state and the array's next cycle
 * and run state. The sequencer's failure is left
 * out, so a refusal that fails the sequencer can be shown to change
 * nothing else; seq_failure() tells it.
 */
uint64_t	seq_host_state_digest(const seq_t *seq, const seq_env_t *env);

#endif /* CM2_TESTS_SEQ_RIG_HOST_H */

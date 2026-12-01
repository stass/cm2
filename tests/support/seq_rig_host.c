/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Host operations for the sequencer's tests (see seq_rig_host.h).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>
#include <cm2/sha256.h>

#include "core/digest.h"
#include "core/timing_impl.h"
#include "seq/seq.h"
#include "seq/seq_units.h"
#include "support/seq_rig_host.h"

cm2_seq_op_t
seq_host_op(uint32_t host, cm2_seq_op_kind_t kind, cm2_seq_reg_t reg,
    uint32_t data)
{
	cm2_seq_op_t op;

	bzero(&op, sizeof(op));
	op.host = host;
	op.kind = kind;
	op.reg = reg;
	op.word.data = data;
	op.word.parity_ok = true;
	return (op);
}

void
seq_host_prepare(const seq_t *seq, const seq_env_t *env,
    const cm2_seq_op_t *op, cm2_seq_prepared_t *prepared)
{
	cm2_seq_samples_t samples;
	cm2_error_t error = { 0 };

	if (cm2_seq_sample(seq, env, env->route, op, &samples, &error) !=
	    CM2_OK) {
		fprintf(stderr, "seq_host_prepare: %s\n", error.message);
		abort();
	}
	cm2_seq_prepare(seq, env->route, env->timing, op, &samples, prepared);
}

cm2_status_t
seq_host_do(seq_t *seq, const seq_env_t *env, const cm2_seq_op_t *op,
    cm2_seq_prepared_t *prepared, cm2_seq_committed_t *committed,
    cm2_error_t *error)
{
	seq_host_prepare(seq, env, op, prepared);
	return (cm2_seq_commit(seq, env, prepared, committed, error));
}

void
seq_host_route(cm2_nexus_route_t *route, uint32_t host, uint8_t writers,
    int8_t source, bool direct)
{
	route->write_group[host] = writers;
	route->read_source[host] = source;
	route->direct[host] = direct;
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((writers & (1u << x)) != 0)
			route->group[x] = writers;
		else
			route->group[x] = (uint8_t)((route->group[x] &
			    ~writers) | (1u << x));
	}
}

/*
 * The sequencer's digest, then what it leaves out that a host operation
 * changes, then the timing state and the array's position.
 */
uint64_t
seq_host_state_digest(const seq_t *seq, const seq_env_t *env)
{
	uint64_t digest = seq_state_digest(seq);

	for (uint32_t x = 0; x < seq_core_count(seq); x++)
		digest = cm2_digest_word(digest,
		    seq_store_dirty(seq_core_store(seq, x)) ? 1 : 0);
	digest = cm2_digest_word(digest, seq_batch_is_open(seq) ? 1 : 0);
	digest = cm2_digest_word(digest, cm2_timing_digest(env->timing));
	digest = cm2_digest_word(digest, cm2_array_next_cycle(env->array));
	return (cm2_digest_word(digest,
	    (uint64_t)cm2_array_run_state(env->array)));
}

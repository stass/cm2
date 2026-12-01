/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The port's operations over a machine's sequencer (seq_febi_ops in
 * seq.h): each binds the context's sequencer and environment to the
 * cm2_seq_ function of its name and passes everything else through.
 */

#include <stdbool.h>
#include <stdint.h>

#include <cm2/error.h>

#include "core/internal.h"
#include "seq/seq.h"

static cm2_status_t	port_sample(void *context,
			    const cm2_nexus_route_t *route,
			    const cm2_seq_op_t *op, cm2_seq_samples_t *samples,
			    cm2_error_t *error);
static void		port_prepare(const void *context,
			    const cm2_nexus_route_t *route,
			    const cm2_seq_op_t *op,
			    const cm2_seq_samples_t *samples,
			    cm2_seq_prepared_t *prepared);
static cm2_status_t	port_commit(void *context,
			    const cm2_seq_prepared_t *prepared,
			    cm2_seq_committed_t *committed, cm2_error_t *error);
static void		port_host_lines(const void *context,
			    const cm2_nexus_route_t *route, uint32_t host,
			    cm2_seq_lines_t *lines);
static bool		port_route_in_step(const void *context,
			    const cm2_nexus_route_t *route,
			    cm2_seq_skew_t *skew);
static cm2_status_t	port_route_changed(void *context, cm2_error_t *error);
static uint64_t		port_next_change(const void *context,
			    const cm2_seq_prepared_t *prepared);

const cm2_seq_port_ops_t seq_febi_ops = {
	.sample = port_sample,
	.prepare = port_prepare,
	.commit = port_commit,
	.host_lines = port_host_lines,
	.route_in_step = port_route_in_step,
	.route_changed = port_route_changed,
	.next_change = port_next_change,
};

static cm2_status_t
port_sample(void *context, const cm2_nexus_route_t *route,
    const cm2_seq_op_t *op, cm2_seq_samples_t *samples, cm2_error_t *error)
{
	const seq_febi_t *port = context;

	return (cm2_seq_sample(port->seq, port->env, route, op, samples,
	    error));
}

static void
port_prepare(const void *context, const cm2_nexus_route_t *route,
    const cm2_seq_op_t *op, const cm2_seq_samples_t *samples,
    cm2_seq_prepared_t *prepared)
{
	const seq_febi_t *port = context;

	cm2_seq_prepare(port->seq, route, port->env->timing, op, samples,
	    prepared);
}

static cm2_status_t
port_commit(void *context, const cm2_seq_prepared_t *prepared,
    cm2_seq_committed_t *committed, cm2_error_t *error)
{
	const seq_febi_t *port = context;

	return (cm2_seq_commit(port->seq, port->env, prepared, committed,
	    error));
}

static void
port_host_lines(const void *context, const cm2_nexus_route_t *route,
    uint32_t host, cm2_seq_lines_t *lines)
{
	const seq_febi_t *port = context;

	cm2_seq_host_lines(port->seq, route, host, lines);
}

static bool
port_route_in_step(const void *context, const cm2_nexus_route_t *route,
    cm2_seq_skew_t *skew)
{
	const seq_febi_t *port = context;

	return (cm2_seq_route_in_step(port->seq, route, skew));
}

static cm2_status_t
port_route_changed(void *context, cm2_error_t *error)
{
	const seq_febi_t *port = context;

	return (cm2_seq_route_changed(port->seq, error));
}

static uint64_t
port_next_change(const void *context, const cm2_seq_prepared_t *prepared)
{
	const seq_febi_t *port = context;

	return (cm2_seq_next_change(port->seq, prepared, port->env->timing));
}

/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The host interface (design-sequencer.md 7.2): every host operation, a
 * FIFO push or pop or a register read or write, goes through the same
 * three steps, so there is one place where host operations change the
 * sequencer:
 *
 * 1. cm2_seq_sample() takes the array samples the operation rests on, at
 *    the access cut: only a UCSR0 read takes any, the global lines of the
 *    members of its group whose global source is the array;
 * 2. cm2_seq_prepare() resolves the cores the operation reaches from the
 *    route (resolve_target()) and prepares it on each of them, from
 *    committed state and the samples, writing only the preparation;
 * 3. cm2_seq_commit() refuses a preparation that does not describe the
 *    current state, then performs it once on every member through
 *    seq_host_batch().
 *
 * What an operation does to its group is decided in one place for both
 * preparation and commit: decide_outcome() runs the operation's guard
 * step on every member and then its shape step once, on the lowest
 * member, which gives the outcome and predicts the group state every
 * member is left in (design-state-schema.md 6.6), which the commit
 * checks; member_reply() gives a read's reply and write_provenance() a
 * write's bits; member_registers() the registers a READ or WRITE leaves.
 * Preparation is pure, and the commit decides the outcome again and
 * forms the registers from the state the preparation's epoch names, so
 * nothing a preparation carries is trusted beyond what the commit
 * checks.
 *
 * The epoch is derived, never maintained: the timing state's next start
 * tick plus the host generation. Every slot moves the start later and
 * every host commit and every R0 commit advances the generation, so a
 * preparation's epoch matches only the state it was prepared from.
 *
 * Beside them, pure readers give the lines a host's HSTAT reads
 * (cm2_seq_host_lines()), whether a route's groups are in step, and when
 * a waiting operation's lines can next change.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/array.h>
#include <cm2/error.h>

#include "core/internal.h"
#include "seq/seq.h"
#include "seq/seq_units.h"

static const char *const kind_names[CM2_SEQ_OP_KIND_COUNT] = {
	[CM2_SEQ_PUSH] = "PUSH",
	[CM2_SEQ_POP] = "POP",
	[CM2_SEQ_READ] = "READ",
	[CM2_SEQ_WRITE] = "WRITE",
};

static const char *const reg_names[] = {
	[CM2_SEQ_REG_UCSR0] = "UCSR0",
	[CM2_SEQ_REG_UCSR1] = "UCSR1",
	[CM2_SEQ_REG_UCCSA] = "UCCSA",
	[CM2_SEQ_REG_UCCSD] = "UCCSD",
};

static const char *const outcome_names[] = {
	[CM2_SEQ_ACCEPTED] = "ACCEPTED",
	[CM2_SEQ_DROPPED] = "DROPPED",
	[CM2_SEQ_WAIT] = "WAIT",
	[CM2_SEQ_STOP] = "STOP",
	[CM2_SEQ_NO_TARGET] = "NO_TARGET",
};

/*
 * The cores an operation reaches and, for a read, the read port's
 * sequencer r(u). The answering member is chosen from these once the
 * outcome is known (answering_member()).
 */
typedef struct host_target {
	uint8_t	cores;		/* the group it acts on; 0: no target */
	int8_t	read_source;	/* POP, READ: r(u); otherwise -1 */
	bool	direct;		/* POP, READ: r(u) by the direct bit */
} host_target_t;

/*
 * What the Nexus returns to a read's group: the returned global and
 * NEXUS ERROR, formed once for every member's reply.
 */
typedef struct group_lines {
	bool	global;		/* the OR of the members' global outputs */
	bool	global_halted;	/* the members not running decide it */
	bool	global_from_array; /* a member sends its section's lines */
	bool	error;		/* NEXUS ERROR: the members' composite OR */
	bool	error_differs;
} group_lines_t;

/*
 * An operation's outcome; with CM2_SEQ_STOP, the stop's reason and the
 * readings it rests on, from the guard step of the member that stops.
 */
typedef struct member_outcome {
	cm2_seq_outcome_t	outcome;
	cm2_seq_stop_reason_t	stop;	/* with CM2_SEQ_STOP */
	uint32_t		prov;	/* the readings a stop rests on */
} member_outcome_t;

/*
 * The group's outcome, and with STOP the lowest stopping member's; and,
 * when no member stops, the group state the shape step predicts every
 * member is left in.
 */
typedef struct group_outcome {
	member_outcome_t	outcome;
	int			stopping;	/* with STOP; else -1 */
	seq_group_state_t	predicted;
} group_outcome_t;

/* The registers and the store word a READ or WRITE leaves one member. */
typedef struct member_write {
	seq_core_t		registers;
	seq_store_word_t	store;
	bool			stores;	/* a fourth UCCSD write */
} member_write_t;

static void	check_op(const cm2_seq_op_t *op);
static uint8_t	route_mask(const seq_t *seq, uint8_t mask);
static uint8_t	group_of(const seq_t *seq, const cm2_nexus_route_t *route,
		    uint32_t core);
static void	resolve_target(const seq_t *seq,
		    const cm2_nexus_route_t *route, const cm2_seq_op_t *op,
		    host_target_t *target);
static int8_t	answering_member(const seq_t *seq, const cm2_seq_op_t *op,
		    const host_target_t *target);
static uint8_t	seq_tag_source(const seq_t *seq, uint8_t cores);
static uint64_t	current_epoch(const seq_t *seq,
		    const cm2_timing_state_t *timing);
static uint32_t	register_mode(const seq_core_t *core);
static bool	ucsr0_read(const cm2_seq_op_t *op);
static uint8_t	array_global_members(const seq_t *seq, uint8_t cores);
static void	form_group_lines(const seq_t *seq, uint8_t cores,
		    const cm2_seq_op_t *op, const cm2_seq_samples_t *samples,
		    group_lines_t *group);
static void	decide_outcome(const seq_t *seq, const cm2_seq_op_t *op,
		    uint8_t cores, group_outcome_t *g);
static bool	guard_step(const seq_t *seq, const cm2_seq_op_t *op,
		    uint32_t core, member_outcome_t *m);
static bool	register_stop(const seq_core_t *core, const cm2_seq_op_t *op,
		    member_outcome_t *m);
static bool	stop_when(bool stops, cm2_seq_stop_reason_t reason,
		    uint32_t prov, member_outcome_t *m);
static seq_shape_t shape_push;
static seq_shape_t shape_pop;
static seq_shape_t shape_read;
static seq_shape_t shape_write;
static void	shape_counts(const seq_group_state_t *state,
		    uint32_t *ififo_count, uint32_t *ofifo_count,
		    bool *in_reset);
static bool	read_replies(const seq_t *seq, const group_lines_t *group,
		    cm2_seq_prepared_t *prepared);
static void	member_reply(const seq_t *seq, const cm2_seq_op_t *op,
		    uint32_t core, const group_lines_t *group,
		    cm2_seq_word_t *reply, uint32_t *prov);
static uint32_t	register_value(const seq_t *seq, const cm2_seq_op_t *op,
		    uint32_t core, const group_lines_t *group, uint32_t *prov);
static uint32_t	write_provenance(const seq_t *seq, const cm2_seq_op_t *op,
		    uint8_t cores);
static uint32_t	group_provenance(const seq_t *seq,
		    const cm2_nexus_route_t *route,
		    const cm2_seq_prepared_t *prepared,
		    const group_lines_t *group, bool replies_differ);
static void	member_registers(const seq_t *seq, const cm2_seq_op_t *op,
		    uint32_t core, member_write_t *write);
static void	write_ucsr0(const seq_t *seq, uint32_t core, uint32_t data,
		    seq_core_t *after);
static cm2_status_t commit_prepared(seq_t *seq, const seq_env_t *env,
		    const cm2_seq_prepared_t *prepared,
		    cm2_seq_committed_t *committed, cm2_error_t *error);
static cm2_status_t check_preparation(const seq_t *seq,
		    const seq_env_t *env, const cm2_seq_prepared_t *prepared,
		    group_outcome_t *decided, cm2_error_t *error);
static cm2_status_t check_in_step_before(const seq_t *seq,
		    const cm2_seq_prepared_t *prepared, cm2_error_t *error);
static cm2_status_t form_batch(const seq_t *seq,
		    const cm2_seq_prepared_t *prepared, seq_host_batch_t *batch,
		    cm2_error_t *error);
static cm2_status_t check_done(const cm2_seq_prepared_t *prepared,
		    const seq_host_done_t *done, cm2_error_t *error);
static cm2_status_t check_predictions(const seq_t *seq,
		    const cm2_seq_prepared_t *prepared,
		    const group_outcome_t *decided,
		    const cm2_seq_lines_t after[CM2_ARRAY_MAX_SECTIONS],
		    cm2_error_t *error);
static cm2_status_t commit_stop(seq_t *seq, const seq_env_t *env,
		    const cm2_seq_prepared_t *prepared, uint32_t stopping,
		    cm2_seq_committed_t *committed, cm2_error_t *error);
static void	member_states(const seq_t *seq, uint8_t cores,
		    seq_group_state_t states[CM2_ARRAY_MAX_SECTIONS]);
static void	member_lines(const seq_t *seq, uint8_t cores,
		    cm2_seq_lines_t lines[CM2_ARRAY_MAX_SECTIONS]);

/*
 * A UCSR0 read whose group has a member sending its section's lines
 * samples those lines at the cut, members that are not running
 * included; every other operation takes nothing and makes no array call
 * (design-partitions.md 6.6).
 */
cm2_status_t
cm2_seq_sample(const seq_t *seq, const seq_env_t *env,
    const cm2_nexus_route_t *route, const cm2_seq_op_t *op,
    cm2_seq_samples_t *samples, cm2_error_t *error)
{
	host_target_t target;
	cm2_array_view_t view;
	cm2_status_t status;
	uint16_t value;
	uint8_t members;
	bool was_running;

	bzero(samples, sizeof(*samples));
	check_op(op);
	samples->epoch = current_epoch(seq, env->timing);
	if (!ucsr0_read(op))
		return (CM2_OK);
	resolve_target(seq, route, op, &target);
	members = array_global_members(seq, target.cores);
	if (members == 0)
		return (CM2_OK);

	was_running = cm2_array_run_state(env->array) == CM2_ARRAY_RUNNING;
	status = cm2_array_observe(env->array, CM2_ARRAY_NOW, &view, error);
	if (status != CM2_OK)
		return (status);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((members & (1u << x)) == 0)
			continue;
		status = cm2_array_sample(env->array, &view,
		    CM2_ARRAY_OUTPUT_GLOBAL, x, &value, error);
		if (status != CM2_OK)
			return (status);
		samples->global_lines[x] = (uint8_t)(value & 3u);
		samples->taken |= (uint8_t)(1u << x);
	}
	samples->stopped = was_running &&
	    cm2_array_run_state(env->array) != CM2_ARRAY_RUNNING;
	return (CM2_OK);
}

/*
 * The group's outcome (decide_outcome()); a STOP carries only what the
 * stop itself rests on, since it has no reply and no effect. An ACCEPTED
 * read names its answering member (answering_member()), and no other
 * outcome names one. The reply is the answering member's, and prov.reply
 * the OR of every member's own bits (read_replies(),
 * write_provenance()) and the group's (group_provenance()).
 */
void
cm2_seq_prepare(const seq_t *seq, const cm2_nexus_route_t *route,
    const cm2_timing_state_t *timing, const cm2_seq_op_t *op,
    const cm2_seq_samples_t *samples, cm2_seq_prepared_t *prepared)
{
	group_outcome_t decided;
	host_target_t target;
	group_lines_t group;
	bool replies_differ = false;

	bzero(prepared, sizeof(*prepared));
	check_op(op);
	prepared->op = *op;
	prepared->source = -1;
	prepared->epoch = current_epoch(seq, timing);
	if (samples->epoch != prepared->epoch)
		cm2_fatal("host %u's %s prepared with samples of epoch %llu in "
		    "epoch %llu", (unsigned int)op->host, kind_names[op->kind],
		    (unsigned long long)samples->epoch,
		    (unsigned long long)prepared->epoch);
	resolve_target(seq, route, op, &target);
	prepared->cores = target.cores;
	if (target.cores == 0) {
		prepared->outcome = CM2_SEQ_NO_TARGET;
		return;
	}

	decide_outcome(seq, op, target.cores, &decided);
	prepared->outcome = decided.outcome.outcome;
	prepared->stop = decided.outcome.stop;
	if (prepared->outcome == CM2_SEQ_STOP) {
		prepared->prov.reply = decided.outcome.prov;
		return;
	}
	if (prepared->outcome == CM2_SEQ_ACCEPTED &&
	    (op->kind == CM2_SEQ_POP || op->kind == CM2_SEQ_READ)) {
		prepared->source = answering_member(seq, op, &target);
		prepared->arbitrated = !target.direct;
	}
	form_group_lines(seq, target.cores, op, samples, &group);
	if (op->kind == CM2_SEQ_POP || op->kind == CM2_SEQ_READ)
		replies_differ = read_replies(seq, &group, prepared);
	else if (op->kind == CM2_SEQ_WRITE)
		prepared->prov.reply |= write_provenance(seq, op, target.cores);
	prepared->prov.reply |= group_provenance(seq, route, prepared, &group,
	    replies_differ);
	if (op->kind == CM2_SEQ_READ)
		prepared->prov.parity = CM2_SEQ_PROV_READ_PARITY;
}

/*
 * The commit is an entry point: it passes the entry funnel, so a commit
 * on a failed sequencer, from inside a slot or while a restore is open
 * is refused before it changes anything, and a commit that fails fails
 * the sequencer.
 */
cm2_status_t
cm2_seq_commit(seq_t *seq, const seq_env_t *env,
    const cm2_seq_prepared_t *prepared, cm2_seq_committed_t *committed,
    cm2_error_t *error)
{
	cm2_status_t status;

	bzero(committed, sizeof(*committed));
	status = seq_enter(seq, SEQ_ENTRY_RUN, error);
	if (status != CM2_OK)
		return (status);
	status = commit_prepared(seq, env, prepared, committed, error);
	return (seq_leave(seq, status, error));
}

/*
 * The input side from the lowest member of W(h), the output side from
 * r(h), the exception over W(h); each value's provenance is the OR of
 * that value's bits over every member of the group its side's
 * operations act on (design-partitions.md 6.4). A side without a group
 * keeps the absent values: no capacity, nothing ready, empty, no
 * exception, and no provenance.
 */
void
cm2_seq_host_lines(const seq_t *seq, const cm2_nexus_route_t *route,
    uint32_t host, cm2_seq_lines_t *lines)
{
	cm2_seq_lines_t member[CM2_ARRAY_MAX_SECTIONS];
	uint8_t writers, readers = 0;
	int8_t source;
	int lowest_writer;
	bool differs;

	if (host >= CM2_NEXUS_HOSTS)
		cm2_fatal("host %u out of range", (unsigned int)host);
	bzero(lines, sizeof(*lines));
	lines->ififo_empty = true;
	lines->ofifo_empty = true;

	writers = route_mask(seq, route->write_group[host]);
	source = route->read_source[host];
	if (source >= 0)
		readers = group_of(seq, route, (uint32_t)source);
	member_lines(seq, (uint8_t)(writers | readers), member);

	if (writers != 0) {
		lowest_writer = ffs(writers) - 1;
#define INPUT_SIDE(type, name)	lines->name = member[lowest_writer].name;
		CM2_SEQ_IFIFO_LINES(INPUT_SIDE)
#undef INPUT_SIDE
		lines->exception = seq_group_error(seq_core(seq, 0), writers,
		    &differs);
		if (differs)
			lines->prov.exception |= CM2_SEQ_PROV_GROUP_ERROR;
	}
	if (readers != 0) {
#define OUTPUT_SIDE(type, name)	lines->name = member[source].name;
		CM2_SEQ_OFIFO_LINES(OUTPUT_SIDE)
#undef OUTPUT_SIDE
	}
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((writers & (1u << x)) != 0) {
#define INPUT_PROV(type, name)	lines->prov.name |= member[x].prov.name;
			CM2_SEQ_IFIFO_LINES(INPUT_PROV)
#undef INPUT_PROV
			lines->prov.exception |= member[x].prov.exception;
		}
		if ((readers & (1u << x)) != 0) {
#define OUTPUT_PROV(type, name)	lines->prov.name |= member[x].prov.name;
			CM2_SEQ_OFIFO_LINES(OUTPUT_PROV)
#undef OUTPUT_PROV
		}
	}
}

/*
 * Each group once, from its lowest member, by the comparison the slot's
 * check uses (seq_group_states_in_step()).
 */
bool
cm2_seq_route_in_step(const seq_t *seq, const cm2_nexus_route_t *route,
    cm2_seq_skew_t *skew)
{
	seq_group_state_t member[CM2_ARRAY_MAX_SECTIONS];
	uint8_t group;
	int first;

	bzero(skew, sizeof(*skew));
	for (uint32_t x = 0; x < seq_core_count(seq); x++) {
		group = group_of(seq, route, x);
		first = ffs(group) - 1;
		if ((uint32_t)first != x)
			continue;
		member_states(seq, group, member);
		for (uint32_t m = x + 1; m < CM2_ARRAY_MAX_SECTIONS; m++) {
			if ((group & (1u << m)) == 0)
				continue;
			if (seq_group_states_in_step(&member[x], &member[m],
			    skew))
				continue;
			skew->cores = group;
			skew->first = (uint8_t)x;
			skew->other = (uint8_t)m;
			return (false);
		}
	}
	return (true);
}

/*
 * An R0 commit advances the host generation, which ends every loop
 * summary and makes every preparation stale. The generation is the
 * sequencer's state, so its advance passes the entry funnel like every
 * other change: a failed sequencer refuses it, and it can never fall
 * inside a host batch, whose key it is, nor meet a restore in progress,
 * whose batch is open.
 */
cm2_status_t
cm2_seq_route_changed(seq_t *seq, cm2_error_t *error)
{
	cm2_status_t status;

	status = seq_enter(seq, SEQ_ENTRY_RUN, error);
	if (status != CM2_OK)
		return (status);
	(void)seq_host_generation_advance(seq);
	return (seq_leave(seq, CM2_OK, error));
}

/*
 * A waiting operation is prepared again at each cut, and a commit by any
 * host makes its preparation stale, so what can change the lines it
 * waits on without a host commit is a slot of a member that runs; with
 * no member running nothing can.
 */
uint64_t
cm2_seq_next_change(const seq_t *seq, const cm2_seq_prepared_t *prepared,
    const cm2_timing_state_t *timing)
{
	if ((prepared->cores & seq_running_mask(seq)) == 0)
		return (UINT64_MAX);
	return (timing->next_start_tick);
}

/*
 * The FEBI's decode makes an operation out of range impossible, and a
 * UCSR1 write never arrives (design-febi.md 6.3): each is a bug in the
 * caller.
 */
static void
check_op(const cm2_seq_op_t *op)
{
	if (op->host >= CM2_NEXUS_HOSTS)
		cm2_fatal("a host operation names host %u",
		    (unsigned int)op->host);
	if ((uint32_t)op->kind >= (uint32_t)CM2_SEQ_OP_KIND_COUNT)
		cm2_fatal("host operation kind %u out of range",
		    (unsigned int)op->kind);
	if (op->kind == CM2_SEQ_PUSH || op->kind == CM2_SEQ_POP)
		return;
	if ((uint32_t)op->reg > (uint32_t)CM2_SEQ_REG_UCCSD)
		cm2_fatal("host register %u out of range",
		    (unsigned int)op->reg);
	if (op->kind == CM2_SEQ_WRITE && op->reg == CM2_SEQ_REG_UCSR1)
		cm2_fatal("host %u writes UCSR1, which only reads",
		    (unsigned int)op->host);
}

/* A route never names a sequencer the machine lacks. */
static uint8_t
route_mask(const seq_t *seq, uint8_t mask)
{
	uint32_t all = (1u << seq_core_count(seq)) - 1;

	if ((mask & ~all) != 0)
		cm2_fatal("the route names sequencers 0x%x of a machine of %u",
		    (unsigned int)mask, (unsigned int)seq_core_count(seq));
	return (mask);
}

/* G(core): the group the route puts core in, core always included. */
static uint8_t
group_of(const seq_t *seq, const cm2_nexus_route_t *route, uint32_t core)
{
	if (core >= seq_core_count(seq))
		cm2_fatal("the route names sequencer %u of a machine of %u",
		    (unsigned int)core, (unsigned int)seq_core_count(seq));
	return (route_mask(seq, (uint8_t)(route->group[core] | (1u << core))));
}

/*
 * PUSH and WRITE act on W(u); POP and READ on the group of the read
 * source r(u).
 */
static void
resolve_target(const seq_t *seq, const cm2_nexus_route_t *route,
    const cm2_seq_op_t *op, host_target_t *target)
{
	int8_t source;

	bzero(target, sizeof(*target));
	target->read_source = -1;
	switch (op->kind) {
	case CM2_SEQ_PUSH:
	case CM2_SEQ_WRITE:
		target->cores = route_mask(seq, route->write_group[op->host]);
		return;
	case CM2_SEQ_POP:
	case CM2_SEQ_READ:
		source = route->read_source[op->host];
		if (source < 0)
			return;
		target->cores = group_of(seq, route, (uint32_t)source);
		target->read_source = source;
		target->direct = route->direct[op->host];
		return;
	case CM2_SEQ_OP_KIND_COUNT:
		break;
	}
	cm2_fatal("host operation kind %u out of range",
	    (unsigned int)op->kind);
}

/*
 * The member whose word or value an accepted read returns: with the
 * direct bit, the sequencer the read port names; without it, a POP's by
 * the quarter tag (seq_tag_source()) and a register read's from r(u),
 * the lowest member of the write group (readings nexus-signal-path and
 * nexus-read-arbitration).
 */
static int8_t
answering_member(const seq_t *seq, const cm2_seq_op_t *op,
    const host_target_t *target)
{
	if (target->direct || op->kind != CM2_SEQ_POP)
		return (target->read_source);
	return ((int8_t)seq_tag_source(seq, target->cores));
}

/*
 * A POP without the direct bit answers from the member of the group
 * cores whose section the quarter tag of the lowest member's oldest
 * output word names; a tag that names a sequencer outside the group
 * comes from a chip select outside the group's sections, which every
 * member reads as its undriven bus, and the lowest member answers
 * (reading nexus-read-arbitration). Members that pushed under one
 * chip-select value hold one tag, so the lowest member's stands for
 * every member's. An accepted POP's group is in step, so every member's
 * chips hold a word.
 */
static uint8_t
seq_tag_source(const seq_t *seq, uint8_t cores)
{
	uint8_t lowest = (uint8_t)(ffs(cores) - 1);
	seq_memories_view_t mem;
	seq_ofifo_word_t oldest;

	seq_memories_view(seq, lowest, &mem);
	if (!seq_ofifo_peek(mem.ofifo, 0, &oldest))
		cm2_fatal("sequencer %u answers a POP from empty output chips",
		    (unsigned int)lowest);
	if ((cores & (1u << oldest.quarter)) != 0)
		return (oldest.quarter);
	return (lowest);
}

/* The derived epoch: unsigned, so its sum wraps rather than overflows. */
static uint64_t
current_epoch(const seq_t *seq, const cm2_timing_state_t *timing)
{
	return (timing->next_start_tick + seq_host_generation(seq));
}

static uint32_t
register_mode(const seq_core_t *core)
{
	return ((core->ucsr0_written >> SEQ_UCSR0_REGISTER_MODE_SHIFT) & 3u);
}

static bool
ucsr0_read(const cm2_seq_op_t *op)
{
	return (op->kind == CM2_SEQ_READ && op->reg == CM2_SEQ_REG_UCSR0);
}

/* The members of cores whose global source latch selects the array. */
static uint8_t
array_global_members(const seq_t *seq, uint8_t cores)
{
	uint8_t members = 0;

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((cores & (1u << x)) != 0 && !seq_core(seq, x)->global_from_sr)
			members |= (uint8_t)(1u << x);
	}
	return (members);
}

/*
 * NEXUS ERROR is the OR of the members' committed composite errors. For
 * a UCSR0 read, the returned global is the OR of the members' outputs:
 * bit 0 of a member's shift register when its source latch selects the
 * shift register, and otherwise the OR of its section's sampled global
 * lines (readings seq-global-path and nexus-signal-path); global_halted
 * says that the members not running decide it (reading
 * halted-section-unclocked; design-partitions.md 6.6). A member sending
 * its section's lines without a sample is a bug in the caller.
 */
static void
form_group_lines(const seq_t *seq, uint8_t cores, const cm2_seq_op_t *op,
    const cm2_seq_samples_t *samples, group_lines_t *group)
{
	bool output, running_output = false, halted_output = false;
	const seq_core_t *core;

	bzero(group, sizeof(*group));
	group->error = seq_group_error(seq_core(seq, 0), cores,
	    &group->error_differs);
	if (!ucsr0_read(op))
		return;
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((cores & (1u << x)) == 0)
			continue;
		core = seq_core(seq, x);
		if (core->global_from_sr) {
			output = (core->sr & 1u) != 0;
		} else {
			if ((samples->taken & (1u << x)) == 0)
				cm2_fatal("host %u reads UCSR0 without sequencer "
				    "%u's global sample", (unsigned int)op->host,
				    (unsigned int)x);
			group->global_from_array = true;
			output = (samples->global_lines[x] & 3u) != 0;
		}
		if (seq_core_running(core))
			running_output = running_output || output;
		else
			halted_output = halted_output || output;
	}
	group->global = running_output || halted_output;
	group->global_halted = halted_output && !running_output;
}

/*
 * A stop on any member stops the operation, with the lowest stopping
 * member's reason and provenance (design-partitions.md 6.3), so a group
 * in mixed run states cannot have its store written. Otherwise the shape
 * step runs once, on the lowest member's group state: a group is in step
 * at every boundary (design-partitions.md 4, invariant M6), so every
 * member's group state gives the same outcome and prediction. The
 * commit does not rely on it: it refuses a group not in step before the
 * operation (check_in_step_before()), and compares each member's
 * committed group state with the one prediction (check_predictions()).
 * Preparation and commit both decide through here.
 */
static void
decide_outcome(const seq_t *seq, const cm2_seq_op_t *op, uint8_t cores,
    group_outcome_t *g)
{
	seq_group_state_t before;

	bzero(g, sizeof(*g));
	g->outcome.outcome = CM2_SEQ_ACCEPTED;
	g->stopping = -1;
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((cores & (1u << x)) == 0)
			continue;
		if (guard_step(seq, op, x, &g->outcome)) {
			g->outcome.outcome = CM2_SEQ_STOP;
			g->stopping = (int)x;
			return;
		}
	}
	seq_group_state(seq, (uint32_t)(ffs(cores) - 1), &before);
	seq_host_shape(op, &before, &g->predicted, &g->outcome.outcome);
}

/*
 * The stops, which may read anything of the member: a push into a core
 * in reset, the rule seq_ififo_push_outcome() gives the push's commit,
 * and a register access where no source says what it does
 * (register_stop()). A pop never stops. *m is written only with a stop.
 */
static bool
guard_step(const seq_t *seq, const cm2_seq_op_t *op, uint32_t core,
    member_outcome_t *m)
{
	switch (op->kind) {
	case CM2_SEQ_PUSH:
		return (stop_when(seq_ififo_push_outcome(seq, core) ==
		    CM2_SEQ_STOP, CM2_SEQ_STOP_PUSH_IN_RESET, 0, m));
	case CM2_SEQ_POP:
		return (false);
	case CM2_SEQ_READ:
	case CM2_SEQ_WRITE:
		return (register_stop(seq_core(seq, core), op, m));
	case CM2_SEQ_OP_KIND_COUNT:
		break;
	}
	cm2_fatal("host operation kind %u out of range",
	    (unsigned int)op->kind);
}

/*
 * The modeled stops of a register access (design-sequencer.md 6.15):
 * UCCSA under register mode 3, whose meaning is unknown; under mode 2, a
 * write of register 3, which would drive the EEPROM (a read answers, in
 * register_value()); under mode 1, a register-2 write setting NVM write,
 * a stop that rests on mode 1 reaching register 2 (reading
 * seq-registers-2-3); a UCCSA write under mode 0 or any UCCSD access
 * while the core runs, since the host's address takes the store's
 * address lines only while the sequencer stops (companion 2.2). A UCCSA
 * read while running returns the micro-address and does not stop.
 */
static bool
register_stop(const seq_core_t *core, const cm2_seq_op_t *op,
    member_outcome_t *m)
{
	bool write = op->kind == CM2_SEQ_WRITE;

	switch (op->reg) {
	case CM2_SEQ_REG_UCSR0:
	case CM2_SEQ_REG_UCSR1:
		return (false);
	case CM2_SEQ_REG_UCCSA:
		switch (register_mode(core)) {
		case SEQ_REGISTER_MODE_ADDRESS:
			return (stop_when(write && seq_core_running(core),
			    CM2_SEQ_STOP_CONTROL_STORE_BUSY, 0, m));
		case SEQ_REGISTER_MODE_REG2:
			return (stop_when(write &&
			    (op->word.data & SEQ_REG2_NVM_WRITE) != 0,
			    CM2_SEQ_STOP_NVM_ACCESS, CM2_SEQ_PROV_REGISTERS_2_3,
			    m));
		case SEQ_REGISTER_MODE_REG3:
			return (stop_when(write, CM2_SEQ_STOP_NVM_ACCESS, 0, m));
		default:
			return (stop_when(true, CM2_SEQ_STOP_REGISTER_MODE_3, 0,
			    m));
		}
	case CM2_SEQ_REG_UCCSD:
		return (stop_when(seq_core_running(core),
		    CM2_SEQ_STOP_CONTROL_STORE_BUSY, 0, m));
	}
	cm2_fatal("host register %u out of range", (unsigned int)op->reg);
}

/* With stops, *m takes reason and the readings the stop rests on. */
static bool
stop_when(bool stops, cm2_seq_stop_reason_t reason, uint32_t prov,
    member_outcome_t *m)
{
	if (stops) {
		m->stop = reason;
		m->prov = prov;
	}
	return (stops);
}

/* Each kind's shape step, called directly so that it can inline. */
void
seq_host_shape(const cm2_seq_op_t *op, const seq_group_state_t *before,
    seq_group_state_t *after, cm2_seq_outcome_t *outcome)
{
	switch (op->kind) {
	case CM2_SEQ_PUSH:
		shape_push(op, before, after, outcome);
		return;
	case CM2_SEQ_POP:
		shape_pop(op, before, after, outcome);
		return;
	case CM2_SEQ_READ:
		shape_read(op, before, after, outcome);
		return;
	case CM2_SEQ_WRITE:
		shape_write(op, before, after, outcome);
		return;
	case CM2_SEQ_OP_KIND_COUNT:
		break;
	}
	cm2_fatal("host operation kind %u out of range",
	    (unsigned int)op->kind);
}

/*
 * The counts and the reset state a group state's lines give. A core in
 * reset holds no FIFO word and reads input capacity 0
 * (design-sequencer.md 6.5), so a core is in reset exactly when its
 * capacity reads 0 with its input chips empty; otherwise its input chips
 * hold 512 words less the capacity. The output chips' count is a line.
 */
static void
shape_counts(const seq_group_state_t *state, uint32_t *ififo_count,
    uint32_t *ofifo_count, bool *in_reset)
{
	*in_reset = state->ififo_capacity == 0 && state->ififo_empty;
	*ififo_count = *in_reset ? 0 :
	    SEQ_FIFO_DEPTH - (uint32_t)state->ififo_capacity;
	*ofifo_count = state->ofifo_words;
}

/* Dropped at full input chips, the holding register's place not counted. */
static void
shape_push(const cm2_seq_op_t *op CM2_UNUSED, const seq_group_state_t *before,
    seq_group_state_t *after, cm2_seq_outcome_t *outcome)
{
	uint32_t ififo, ofifo;
	bool in_reset;

	*after = *before;
	shape_counts(before, &ififo, &ofifo, &in_reset);
	if (ififo == SEQ_FIFO_DEPTH) {
		*outcome = CM2_SEQ_DROPPED;
		return;
	}
	*outcome = CM2_SEQ_ACCEPTED;
	seq_fifo_lines(ififo + 1, ofifo, in_reset, after);
}

/*
 * A pop waits on empty output chips; otherwise it takes one word, and a
 * pending word takes the freed place (seq_ofifo_host_pop()).
 */
static void
shape_pop(const cm2_seq_op_t *op CM2_UNUSED, const seq_group_state_t *before,
    seq_group_state_t *after, cm2_seq_outcome_t *outcome)
{
	uint32_t ififo, ofifo;
	bool in_reset;

	*after = *before;
	shape_counts(before, &ififo, &ofifo, &in_reset);
	if (ofifo == 0) {
		*outcome = CM2_SEQ_WAIT;
		return;
	}
	*outcome = CM2_SEQ_ACCEPTED;
	ofifo--;
	if (before->ofifo_pending_valid) {
		ofifo++;
		after->ofifo_pending_valid = false;
	}
	seq_fifo_lines(ififo, ofifo, in_reset, after);
}

/* A read changes no FIFO and no pending word. */
static void
shape_read(const cm2_seq_op_t *op CM2_UNUSED, const seq_group_state_t *before,
    seq_group_state_t *after, cm2_seq_outcome_t *outcome)
{
	*after = *before;
	*outcome = CM2_SEQ_ACCEPTED;
}

/*
 * A core is in reset after a UCSR0 write exactly when the written RESET
 * bit is set, and after a write of another register exactly when it was
 * before. A core in reset before or after holds no FIFO word and none
 * pending, as the host commit empties both FIFOs of a core whose
 * installed registers are in reset (seq_host_commit_core()); otherwise
 * the write changes neither.
 */
static void
shape_write(const cm2_seq_op_t *op, const seq_group_state_t *before,
    seq_group_state_t *after, cm2_seq_outcome_t *outcome)
{
	uint32_t ififo, ofifo;
	bool in_reset, reset_after;

	*after = *before;
	*outcome = CM2_SEQ_ACCEPTED;
	shape_counts(before, &ififo, &ofifo, &in_reset);
	reset_after = op->reg == CM2_SEQ_REG_UCSR0 ?
	    (op->word.data & SEQ_UCSR0_RESET) != 0 : in_reset;
	if (!in_reset && !reset_after)
		return;
	seq_fifo_lines(0, 0, reset_after, after);
	after->ofifo_pending_valid = false;
}

/*
 * A POP's or READ's replies, one per member: the source's becomes the
 * prepared reply when the operation is ACCEPTED, every member's own bits
 * join prov.reply, and the return tells whether the members' replies
 * differ, which an arbitrated read records.
 */
static bool
read_replies(const seq_t *seq, const group_lines_t *group,
    cm2_seq_prepared_t *prepared)
{
	cm2_seq_word_t first = { 0 }, reply;
	bool differ = false, seen = false;
	uint32_t prov;

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((prepared->cores & (1u << x)) == 0)
			continue;
		member_reply(seq, &prepared->op, x, group, &reply, &prov);
		prepared->prov.reply |= prov;
		if (!seen)
			first = reply;
		seen = true;
		differ = differ || reply.data != first.data ||
		    reply.parity_ok != first.parity_ok;
		if ((int)x == prepared->source &&
		    prepared->outcome == CM2_SEQ_ACCEPTED)
			prepared->reply = reply;
	}
	return (differ);
}

/*
 * One member's reply to a POP or READ and the provenance bits it rests
 * on: a POP's oldest output word and its parity flag, without its tag,
 * which carry none (0 from empty chips); a READ's register value with
 * good parity (reading seq-host-registers).
 */
static void
member_reply(const seq_t *seq, const cm2_seq_op_t *op, uint32_t core,
    const group_lines_t *group, cm2_seq_word_t *reply, uint32_t *prov)
{
	seq_memories_view_t mem;
	seq_ofifo_word_t oldest;

	bzero(reply, sizeof(*reply));
	*prov = 0;
	if (op->kind == CM2_SEQ_POP) {
		seq_memories_view(seq, core, &mem);
		if (seq_ofifo_peek(mem.ofifo, 0, &oldest)) {
			reply->data = oldest.data;
			reply->parity_ok = oldest.parity_ok;
		}
		return;
	}
	reply->data = register_value(seq, op, core, group, prov);
	reply->parity_ok = true;
}

/*
 * A register as a host reads it (design-sequencer.md 5.4, 7.2), with the
 * bits it rests on in *prov:
 * - UCSR0: section 5.4's composition, bit 26 the group's returned
 *   global; HOST_VALUE for bits 16 to 21 and 30:29, NEXUS for bits 22
 *   to 24, 26 and 31, IO_READY for bit 15, and the core's IFIFO_EMPTY,
 *   which bit 22 carries;
 * - UCSR1: the latches and bit 31 NEXUS ERROR over the group; HOST_VALUE
 *   for the reserved bits, and the composite error's EXCEPTION, which
 *   bits 0 and 31 carry;
 * - UCCSA in mode 0: with UCSR0 bit 9 the saved trap address; otherwise
 *   the micro-address the board drives, the host address while the core
 *   is halted, held or in reset and, with HOST_VALUE for the bank bits,
 *   the bank and next address while it runs; in mode 1, register 2 with
 *   REGISTERS_2_3; in mode 2, register 3, SEQ_REG3_READ, with
 *   REGISTERS_2_3;
 * - UCCSD: word cursor of the microword at the host address, or of the
 *   saved word with UCSR0 bit 9, with UCCSD_ORDER.
 * The accesses register_stop() stops read 0.
 */
static uint32_t
register_value(const seq_t *seq, const cm2_seq_op_t *op, uint32_t core,
    const group_lines_t *group, uint32_t *prov)
{
	const seq_core_t *c = seq_core(seq, core);
	bool trap_image = (c->ucsr0_written & SEQ_UCSR0_TRAP_IMAGE) != 0;
	const cm2_microword_t *word;
	cm2_seq_lines_t lines;
	seq_memories_view_t mem;

	*prov = 0;
	switch (op->reg) {
	case CM2_SEQ_REG_UCSR0:
		cm2_seq_lines(seq, core, &lines);
		*prov = CM2_SEQ_PROV_HOST_VALUE | CM2_SEQ_PROV_NEXUS |
		    CM2_SEQ_PROV_IO_READY | lines.prov.ififo_empty;
		return (seq_ucsr0_compose(c, &lines, group->global));
	case CM2_SEQ_REG_UCSR1:
		cm2_seq_lines(seq, core, &lines);
		*prov = CM2_SEQ_PROV_HOST_VALUE | lines.prov.exception;
		return (seq_ucsr1_compose(c, group->error));
	case CM2_SEQ_REG_UCCSA:
		switch (register_mode(c)) {
		case SEQ_REGISTER_MODE_ADDRESS:
			break;
		case SEQ_REGISTER_MODE_REG2:
			*prov = CM2_SEQ_PROV_REGISTERS_2_3;
			return (seq_reg2_compose(c));
		case SEQ_REGISTER_MODE_REG3:
			/*
			 * TMC's hard-error report reads register 3 on every
			 * hard error and only prints the value (research
			 * survey 68), so a read answers, with the reading's
			 * constant, where a write stops.
			 */
			*prov = CM2_SEQ_PROV_REGISTERS_2_3;
			return (SEQ_REG3_READ);
		default:
			return (0);
		}
		if (trap_image)
			return (c->saved_address);
		if (!seq_core_running(c))
			return (c->uccsa);
		*prov = CM2_SEQ_PROV_HOST_VALUE;
		return (seq_next_micro_address(c));
	case CM2_SEQ_REG_UCCSD:
		*prov = CM2_SEQ_PROV_UCCSD_ORDER;
		seq_memories_view(seq, core, &mem);
		word = trap_image ? &c->saved_word :
		    &mem.raw[c->uccsa & SEQ_STORE_ADDRESS_BITS];
		return (word->word[c->uccsd_cursor & 3u]);
	}
	cm2_fatal("host register %u out of range", (unsigned int)op->reg);
}

/*
 * What a WRITE's effect rests on, ORed over its members: RESET for a
 * UCSR0 write that sets RESET, REGISTERS_2_3 for a write of register 2,
 * UCCSD_ORDER for a UCCSD write.
 */
static uint32_t
write_provenance(const seq_t *seq, const cm2_seq_op_t *op, uint8_t cores)
{
	uint32_t prov = 0;

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((cores & (1u << x)) == 0)
			continue;
		if (op->reg == CM2_SEQ_REG_UCSR0 &&
		    (op->word.data & SEQ_UCSR0_RESET) != 0)
			prov |= CM2_SEQ_PROV_RESET;
		if (op->reg == CM2_SEQ_REG_UCCSA &&
		    register_mode(seq_core(seq, x)) == SEQ_REGISTER_MODE_REG2)
			prov |= CM2_SEQ_PROV_REGISTERS_2_3;
		if (op->reg == CM2_SEQ_REG_UCCSD)
			prov |= CM2_SEQ_PROV_UCCSD_ORDER;
	}
	return (prov);
}

/*
 * The group's bits (design-partitions.md 6.3): a PUSH rests on the
 * capacity and a POP on the word count as the host's lines give them;
 * an ACCEPTED read's reply on GANG_READ for a POP or a UCCSD read on a
 * group of two or more, and on ARBITRATION for an arbitrated POP or
 * READ on such a group whose members' replies differ; a UCSR1 read on
 * GROUP_ERROR when its members' composite errors differ; and a UCSR0
 * read on GLOBAL when a member sends its section's lines and on
 * HALTED_SECTION when the members not running decide bit 26.
 */
static uint32_t
group_provenance(const seq_t *seq, const cm2_nexus_route_t *route,
    const cm2_seq_prepared_t *prepared, const group_lines_t *group,
    bool replies_differ)
{
	const cm2_seq_op_t *op = &prepared->op;
	bool gang = (prepared->cores & (prepared->cores - 1u)) != 0;
	bool answered = prepared->outcome == CM2_SEQ_ACCEPTED;
	cm2_seq_lines_t host;
	uint32_t prov = 0;

	cm2_seq_host_lines(seq, route, op->host, &host);
	if (op->kind == CM2_SEQ_PUSH)
		prov |= host.prov.ififo_capacity;
	if (op->kind == CM2_SEQ_POP)
		prov |= host.prov.ofifo_words;
	if (answered && gang && (op->kind == CM2_SEQ_POP ||
	    (op->kind == CM2_SEQ_READ && op->reg == CM2_SEQ_REG_UCCSD)))
		prov |= CM2_SEQ_PROV_GANG_READ;
	if (answered && gang && prepared->arbitrated && replies_differ)
		prov |= CM2_SEQ_PROV_ARBITRATION;
	if (op->kind == CM2_SEQ_READ && op->reg == CM2_SEQ_REG_UCSR1 &&
	    group->error_differs)
		prov |= CM2_SEQ_PROV_GROUP_ERROR;
	if (ucsr0_read(op) && group->global_from_array)
		prov |= CM2_SEQ_PROV_GLOBAL;
	if (ucsr0_read(op) && group->global_halted)
		prov |= CM2_SEQ_PROV_HALTED_SECTION;
	return (prov);
}

/*
 * The registers a READ or WRITE hands one member's commit
 * (design-sequencer.md 7.2), which installs them through
 * seq_host_commit_core(), the reset image under RESET included: a READ
 * changes nothing but UCCSD's cursor, which steps; a WRITE applies its
 * register's rule. UCCSA in mode 0 takes the 18-bit host address and
 * returns the cursor to 0; in mode 1 register 2 keeps bits 10:0;
 * register_stop() stops a write in mode 2 or 3, so none reaches here. A
 * UCCSD write sets word cursor of the word being assembled, and the
 * fourth stores the word at the host address. The cursor counts 0 to 3
 * and wraps (reading seq-uccsd-word-order).
 */
static void
member_registers(const seq_t *seq, const cm2_seq_op_t *op, uint32_t core,
    member_write_t *write)
{
	const seq_core_t *c = seq_core(seq, core);
	seq_core_t *after = &write->registers;
	uint32_t data = op->word.data;

	bzero(write, sizeof(*write));
	*after = *c;
	switch (op->reg) {
	case CM2_SEQ_REG_UCSR0:
		if (op->kind == CM2_SEQ_WRITE)
			write_ucsr0(seq, core, data, after);
		return;
	case CM2_SEQ_REG_UCSR1:
		return;
	case CM2_SEQ_REG_UCCSA:
		if (op->kind == CM2_SEQ_READ)
			return;
		switch (register_mode(c)) {
		case SEQ_REGISTER_MODE_ADDRESS:
			after->uccsa = data & SEQ_UCCSA_BITS;
			after->uccsd_cursor = 0;
			return;
		case SEQ_REGISTER_MODE_REG2:
			after->reg2 = data & SEQ_REG2_KEPT;
			return;
		default:
			/* register_stop() stops every other UCCSA write. */
			cm2_fatal("UCCSA write under register mode %u accepted",
			    (unsigned int)register_mode(c));
		}
	case CM2_SEQ_REG_UCCSD:
		if (op->kind == CM2_SEQ_WRITE) {
			after->uccsd_word.word[c->uccsd_cursor & 3u] = data;
			if (c->uccsd_cursor == 3) {
				write->stores = true;
				write->store.raw = after->uccsd_word;
				write->store.address = (uint16_t)(c->uccsa &
				    SEQ_STORE_ADDRESS_BITS);
			}
		}
		after->uccsd_cursor = (uint8_t)((c->uccsd_cursor + 1u) & 3u);
		return;
	}
	cm2_fatal("host register %u out of range", (unsigned int)op->reg);
}

/*
 * A UCSR0 write (design-sequencer.md 5.4, 6.5, 6.8): the written bits
 * are stored; RESET ERROR clears the error latches; a trap request of 4
 * to 7 in bits 12:10 becomes the host's request, and any other value
 * leaves none (an inference: no source says what a write of 0 to 3 does
 * to a pending request, and the loader writes each request with RUN);
 * CONTINUE releases a core held at a breakpoint for one word; a write
 * that starts a core whose next word has BREAKPOINT, with no reset word
 * pending and no release, holds it before that word.
 */
static void
write_ucsr0(const seq_t *seq, uint32_t core, uint32_t data, seq_core_t *after)
{
	const seq_core_t *before = seq_core(seq, core);
	uint32_t request = (data >> SEQ_UCSR0_TRAP_REQUEST_SHIFT) & 7u;
	seq_memories_view_t mem;

	after->ucsr0_written = data & SEQ_UCSR0_WRITTEN_BITS;
	if ((data & SEQ_UCSR0_RESET_ERROR) != 0)
		after->ucsr1_latched = 0;
	after->host_trap = (uint8_t)(request >= SEQ_TRAP_VECTOR_HOST ?
	    request : 0);
	if ((data & SEQ_UCSR0_CONTINUE) != 0 && before->breakpoint_held) {
		after->breakpoint_held = false;
		after->breakpoint_released = true;
	}
	if (seq_core_running(before) || !seq_core_running(after) ||
	    after->reset_word_next || after->breakpoint_released)
		return;
	seq_memories_view(seq, core, &mem);
	(void)seq_breakpoint_hold(after, &mem.raw[after->next_address],
	    after->next_address, true);
}

/*
 * Every refusal comes before anything changes (check_preparation(),
 * form_batch()); then one host batch performs the operation on every
 * member, or, for a STOP, on none, and the batch's report is checked
 * against the preparation. A mismatch there is a bug in cm2, after which
 * the sequencer has failed.
 */
static cm2_status_t
commit_prepared(seq_t *seq, const seq_env_t *env,
    const cm2_seq_prepared_t *prepared, cm2_seq_committed_t *committed,
    cm2_error_t *error)
{
	cm2_seq_lines_t before[CM2_ARRAY_MAX_SECTIONS];
	cm2_seq_lines_t after[CM2_ARRAY_MAX_SECTIONS];
	group_outcome_t decided;
	seq_host_batch_t batch;
	seq_host_done_t done;
	cm2_status_t status;

	status = check_preparation(seq, env, prepared, &decided, error);
	if (status != CM2_OK)
		return (status);
	if (prepared->outcome == CM2_SEQ_STOP)
		return (commit_stop(seq, env, prepared,
		    (uint32_t)decided.stopping, committed, error));
	status = form_batch(seq, prepared, &batch, error);
	if (status != CM2_OK)
		return (status);

	member_lines(seq, prepared->cores, before);
	status = seq_host_batch(seq, env, &batch, &done, &committed->stopped,
	    error);
	if (status != CM2_OK)
		return (status);
	status = check_done(prepared, &done, error);
	if (status != CM2_OK)
		return (status);
	member_lines(seq, prepared->cores, after);
	status = check_predictions(seq, prepared, &decided, after, error);
	if (status != CM2_OK)
		return (status);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((prepared->cores & (1u << x)) != 0 &&
		    !seq_lines_equal(&before[x], &after[x]))
			committed->lines_changed = true;
	}
	return (CM2_OK);
}

/*
 * A preparation describes the state it was prepared from only while its
 * epoch is the current one, and only an ACCEPTED or STOP operation has a
 * commit; a run the sequencer or the array has stopped takes no more
 * host operations, as it takes no more slots. A group not in step is
 * refused (check_in_step_before()). The outcome is decided again from
 * the current state, into *decided with the one prediction, from the
 * lowest member, so a preparation whose operation or outcome was
 * changed after it was made cannot commit.
 */
static cm2_status_t
check_preparation(const seq_t *seq, const seq_env_t *env,
    const cm2_seq_prepared_t *prepared, group_outcome_t *decided,
    cm2_error_t *error)
{
	cm2_status_t status;
	const cm2_seq_op_t *op = &prepared->op;
	uint64_t epoch = current_epoch(seq, env->timing);
	const char *kind;

	check_op(op);
	kind = kind_names[op->kind];
	if (seq_stop_record(seq) != NULL)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "host %u's %s after the sequencer stopped the run (%s)",
		    (unsigned int)op->host, kind,
		    cm2_seq_stop_name(seq_stop_record(seq)->reason)));
	if (cm2_array_run_state(env->array) != CM2_ARRAY_RUNNING)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "host %u's %s after the array stopped or failed",
		    (unsigned int)op->host, kind));
	if (prepared->epoch != epoch)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "host %u's %s was prepared in epoch %llu and committed in "
		    "epoch %llu: stale, or committed twice",
		    (unsigned int)op->host, kind,
		    (unsigned long long)prepared->epoch,
		    (unsigned long long)epoch));
	if ((uint32_t)prepared->outcome > (uint32_t)CM2_SEQ_NO_TARGET)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "host %u's %s has outcome %u out of range",
		    (unsigned int)op->host, kind,
		    (unsigned int)prepared->outcome));
	if (prepared->outcome != CM2_SEQ_ACCEPTED &&
	    prepared->outcome != CM2_SEQ_STOP)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "host %u's %s committed with outcome %s, which has no "
		    "commit", (unsigned int)op->host, kind,
		    outcome_names[prepared->outcome]));
	if (prepared->cores == 0 ||
	    (prepared->cores >> seq_core_count(seq)) != 0)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "host %u's %s names sequencers 0x%x of a machine of %u",
		    (unsigned int)op->host, kind,
		    (unsigned int)prepared->cores,
		    (unsigned int)seq_core_count(seq)));
	status = check_in_step_before(seq, prepared, error);
	if (status != CM2_OK)
		return (status);
	decide_outcome(seq, op, prepared->cores, decided);
	if (decided->outcome.outcome != prepared->outcome ||
	    (prepared->outcome == CM2_SEQ_STOP &&
	    decided->outcome.stop != prepared->stop))
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "host %u's %s was prepared %s and the state gives %s",
		    (unsigned int)op->host, kind,
		    outcome_names[prepared->outcome],
		    outcome_names[decided->outcome.outcome]));
	return (CM2_OK);
}

/*
 * Every member's group state equals the lowest member's before the
 * operation, so the shape step's one run, on the lowest member, gives
 * each member the outcome and prediction its own group state would. A
 * group joined out of step breaks invariant M6 (design-partitions.md 4),
 * which the route's check keeps: a bug in cm2, after which the
 * sequencer has failed.
 */
static cm2_status_t
check_in_step_before(const seq_t *seq, const cm2_seq_prepared_t *prepared,
    cm2_error_t *error)
{
	const cm2_seq_op_t *op = &prepared->op;
	uint32_t lowest = (uint32_t)(ffs(prepared->cores) - 1);
	seq_group_state_t first, other;
	cm2_seq_skew_t skew;

	seq_group_state(seq, lowest, &first);
	for (uint32_t x = lowest + 1; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((prepared->cores & (1u << x)) == 0)
			continue;
		seq_group_state(seq, x, &other);
		if (seq_group_states_in_step(&first, &other, &skew))
			continue;
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "host %u's %s on sequencers 0x%x, not in step before it: "
		    "sequencer %u has %s %u, sequencer %u %u",
		    (unsigned int)op->host, kind_names[op->kind],
		    (unsigned int)prepared->cores, (unsigned int)lowest,
		    skew.line, (unsigned int)skew.first_value,
		    (unsigned int)x, (unsigned int)skew.other_value));
	}
	return (CM2_OK);
}

/*
 * The batch an ACCEPTED operation commits. A READ or WRITE forms every
 * member's registers and checks them first, as the commit will install
 * them (seq_host_registers_check()): the rules keep only the bits each
 * register holds, so a refusal is a bug in cm2.
 */
static cm2_status_t
form_batch(const seq_t *seq, const cm2_seq_prepared_t *prepared,
    seq_host_batch_t *batch, cm2_error_t *error)
{
	const cm2_seq_op_t *op = &prepared->op;
	member_write_t write;
	cm2_error_t why;

	bzero(batch, sizeof(*batch));
	batch->kind = op->kind;
	batch->cores = prepared->cores;
	batch->source = prepared->source;
	batch->word = op->word;
	if (op->kind != CM2_SEQ_READ && op->kind != CM2_SEQ_WRITE)
		return (CM2_OK);
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((prepared->cores & (1u << x)) == 0)
			continue;
		member_registers(seq, op, x, &write);
		if (seq_host_registers_check(seq, x, &write.registers,
		    &why) != CM2_OK)
			return (cm2_error_set(error, CM2_ERR_INTERNAL,
			    "host %u's %s of %s leaves sequencer %u's "
			    "registers out of range: %s",
			    (unsigned int)op->host,
			    kind_names[op->kind], reg_names[op->reg],
			    (unsigned int)x, why.message));
		batch->registers[x] = write.registers;
		batch->store[x] = write.store;
		if (write.stores)
			batch->stores |= (uint8_t)(1u << x);
	}
	return (CM2_OK);
}

/*
 * A PUSH's members accepted the word, and a POP's source removed the
 * prepared reply, word and parity flag.
 */
static cm2_status_t
check_done(const cm2_seq_prepared_t *prepared, const seq_host_done_t *done,
    cm2_error_t *error)
{
	const cm2_seq_op_t *op = &prepared->op;

	if (op->kind == CM2_SEQ_PUSH && done->outcome != CM2_SEQ_ACCEPTED)
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "host %u's prepared PUSH ended %s at its commit",
		    (unsigned int)op->host, outcome_names[done->outcome]));
	if (op->kind == CM2_SEQ_POP && (!done->popped ||
	    done->word.data != prepared->reply.data ||
	    done->word.parity_ok != prepared->reply.parity_ok))
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "host %u's POP of sequencer %d removed 0x%08x (%s), not "
		    "the prepared 0x%08x", (unsigned int)op->host,
		    (int)prepared->source, (unsigned int)done->word.data,
		    done->popped ? "popped" : "nothing",
		    (unsigned int)prepared->reply.data));
	return (CM2_OK);
}

/*
 * Each member's committed group state, formed from its registers and
 * after[member], its committed lines, is the one prediction, from the
 * lowest member (design-state-schema.md 6.6), which is what keeps
 * members in step: the group was in step before (check_in_step_before()),
 * so an effect that leaves a core other than predicted is a bug in cm2,
 * after which the sequencer has failed.
 */
static cm2_status_t
check_predictions(const seq_t *seq, const cm2_seq_prepared_t *prepared,
    const group_outcome_t *decided,
    const cm2_seq_lines_t after[CM2_ARRAY_MAX_SECTIONS], cm2_error_t *error)
{
	const cm2_seq_op_t *op = &prepared->op;
	seq_group_state_t committed;
	cm2_seq_skew_t skew;

	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((prepared->cores & (1u << x)) == 0)
			continue;
		seq_group_state_form(seq_core(seq, x), &after[x], &committed);
		if (seq_group_states_in_step(&committed, &decided->predicted,
		    &skew))
			continue;
		return (cm2_error_set(error, CM2_ERR_INTERNAL,
		    "host %u's %s left sequencer %u with %s %u where the "
		    "shape step predicted %u", (unsigned int)op->host,
		    kind_names[op->kind], (unsigned int)x, skew.line,
		    (unsigned int)skew.first_value,
		    (unsigned int)skew.other_value));
	}
	return (CM2_OK);
}

/*
 * A host operation's stop changes no core or FIFO: its batch takes no
 * member and only advances the host generation. The record names the
 * lowest stopping member, whose reason the preparation took, the host,
 * and that core's next micro-address, where it would go on; the cycle
 * is the next to issue, where the machine halts. Halting the machine is
 * the caller's, which ends the access as a stopped run on stopped.
 */
static cm2_status_t
commit_stop(seq_t *seq, const seq_env_t *env,
    const cm2_seq_prepared_t *prepared, uint32_t stopping,
    cm2_seq_committed_t *committed, cm2_error_t *error)
{
	const cm2_seq_op_t *op = &prepared->op;
	char text[CM2_MICROWORD_TEXT_MAX];
	seq_host_batch_t batch;
	seq_host_done_t done;
	cm2_seq_stop_t stop;
	cm2_status_t status;
	bool stopped;

	bzero(&batch, sizeof(batch));
	batch.kind = op->kind;
	batch.source = -1;
	status = seq_host_batch(seq, env, &batch, &done, &stopped, error);
	if (status != CM2_OK)
		return (status);

	bzero(&stop, sizeof(stop));
	stop.reason = prepared->stop;
	stop.core = stopping;
	stop.host = (int32_t)op->host;
	stop.cycle = cm2_array_next_cycle(env->array);
	stop.address = seq_next_micro_address(seq_core(seq, stopping));
	if (op->kind == CM2_SEQ_PUSH)
		(void)snprintf(text, sizeof(text), "host %u: PUSH",
		    (unsigned int)op->host);
	else
		(void)snprintf(text, sizeof(text), "host %u: %s %s",
		    (unsigned int)op->host, kind_names[op->kind],
		    reg_names[op->reg]);
	seq_stop_raise(seq, &stop, text);
	committed->stopped = true;
	return (CM2_OK);
}

/* The committed group state of each core of cores, into states[core]. */
static void
member_states(const seq_t *seq, uint8_t cores,
    seq_group_state_t states[CM2_ARRAY_MAX_SECTIONS])
{
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((cores & (1u << x)) != 0)
			seq_group_state(seq, x, &states[x]);
	}
}

/* The committed lines of each core of cores, into lines[core]. */
static void
member_lines(const seq_t *seq, uint8_t cores,
    cm2_seq_lines_t lines[CM2_ARRAY_MAX_SECTIONS])
{
	for (uint32_t x = 0; x < CM2_ARRAY_MAX_SECTIONS; x++) {
		if ((cores & (1u << x)) != 0)
			cm2_seq_lines(seq, x, &lines[x]);
	}
}

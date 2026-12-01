/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * HBUS transfers: every access to the Nexus, the sequencer's registers,
 * its FIFOs and the no-op, and the posted input-FIFO write and credit
 * built on the same preparation.
 *
 * One driver, run_transfer(), takes every transfer through its phases:
 *
 *  1. begin: fix the stamp T's first tick and the master's deadline D if
 *     any, and decide how the transfer ends at its first expiry, the HBUS
 *     expiry H (T plus the CSR code's waiting limit) or D (plan_expiry(),
 *     one control decision with bus error on timeout).
 *  2. the first cut, at T, where the caller has run the machine: read the
 *     reach (the HBUS enable and the route R0 forms). A master deadline
 *     in T's own tick expires the transfer before any preparation
 *     (design-febi.md 6.1: the first expiry cancels target preparation);
 *     it still launches, so what the enable and the expiry rest on is
 *     recorded first.
 *  3. at each cut, decide: record what the reach rests on (the sequencer
 *     samples under the route), prepare what the target would do
 *     (acknowledge it now, acknowledge and drop it, wait, acknowledge
 *     nothing, or stop) and what that rests on, changing nothing, and
 *     record that. Strict mode stops at either record, before anything
 *     changes. A modeled stop is a decision like the others.
 *  4. act on the first cut's decision: publish a stop, or launch the
 *     transaction once (its select, write data and transmitted parity
 *     bit, HBUS dirty for a FIFO access, or HSTAT's disabled indication
 *     when the HBUS is off). A transfer that waits advances to each later
 *     cut, reads the reach there and decides again, until it completes
 *     once at a cut or expires.
 *
 * The cuts of a wait are its candidate stamps: the first stamp after the
 * next slot that could change its target, where a fresh access would see
 * the slot, so each advance runs one slot. The next slot's start is
 * compared with the first tick of the first expiry before a candidate is
 * formed: a slot that begins at or past it cannot complete the transfer
 * in time. Preparation reserves nothing, so dropping a transfer at an
 * expiry leaves no word, no reservation and no eventual action.
 * Acceptance at a candidate C needs its first tick below the first ticks
 * of H and of D: readiness at an expiry boundary loses. When both limits
 * fall on one tick boundary the master's deadline wins, even if H is the
 * earlier nanosecond, and the transfer ends at D with TIMEOUT and no
 * HBUS-expiry effect (febi-deadline-abort). How long a wait lasts is not
 * itself a result: only an expiry, which records the expiry decision,
 * rests on the waiting limit.
 *
 * A posted write takes the same reach and preparation at its stamp, and
 * is applied, through the same record, launch and completion, only when
 * the preparation proves an immediate push (immediate_push()). The
 * credit asks the same question of the same preparation.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <strings.h>

#include <cm2/cdefs.h>
#include <cm2/error.h>
#include <cm2/inference.h>

#include "core/internal.h"
#include "febi/febi.h"
#include "febi/febi_impl.h"
#include "seq/seq_port.h"
#include "febi/nexus.h"

/* One transfer: its stamp and deadline, and what it recorded. */
typedef struct transfer {
	const fe_cycle_t	*cycle;
	const febi_decoded_t	*decoded;
	uint64_t		 stamp_tick;	/* first tick of T */
	uint64_t		 deadline_tick;	/* first tick of D, or none */

	/*
	 * Every entry this transfer has recorded, so a transfer that waits
	 * records each once however many cuts it decides at.
	 */
	febi_prov_t		 recorded;
} transfer_t;

/*
 * How a transfer ends at its first expiry, decided when it begins: no
 * access of this unit runs before the expiry, so the controls it reads
 * are the controls at the expiry.
 */
typedef struct expiry {
	febi_prov_t	rests_on;	/* the decision and the reply's rule */
	uint64_t	completion_ns;	/* D when the master wins, else H */
	uint64_t	tick;		/* first tick of completion_ns */
	bool		master;		/* TIMEOUT at the master's deadline */
	bool		berr;		/* the HBUS expiry's bit 16 */
} expiry_t;

/* A cut of a transfer: its stamp and that stamp's first tick. */
typedef struct cut {
	uint64_t	ns;
	uint64_t	tick;
} cut_t;

/* How a wait's advance to its next cut ended. */
typedef enum cut_result {
	CUT_STOPPED,		/* *stop holds why */
	CUT_EXPIRED,		/* no cut before the first expiry */
	CUT_REACHED		/* the machine is at the cut */
} cut_result_t;

/*
 * What a transfer reaches at its cut: whether the HBUS is enabled and
 * carries it to a target, and when it does, R0 and the route R0 forms.
 * enable_rests_on is what the enable decision rests on; rests_on adds R0's
 * provenance, through which every target is reached.
 */
typedef struct reach {
	cm2_nexus_route_t	route;		/* with on_hbus */
	febi_prov_t		enable_rests_on;
	febi_prov_t		rests_on;
	uint32_t		r0;		/* with on_hbus: stored bits */
	bool			enabled;	/* the HBUS enable */
	bool			on_hbus;	/* enabled, and not the no-op */
} reach_t;

/* What one preparation decided. */
typedef enum prep_kind {
	PREP_ACCEPT,		/* acknowledged: commit the target now */
	PREP_DROP,		/* acknowledged, and a full input FIFO
				   ignores the push: no target commit
				   (febi-ififo-full) */
	PREP_WAIT,		/* the sequencer waits: prepare again later */
	PREP_UNACK,		/* nothing acknowledges: wait for an expiry */
	PREP_STOP,		/* a stop the FEBI raises: one of its own,
				   or the sequencer's gang-skew of an R0
				   write */
	PREP_SEQ_STOP		/* the stop of a prepared sequencer
				   operation, which its commit records */
} prep_kind_t;

/* Which owner's register the transfer reaches. */
typedef enum prep_target {
	PREP_SEQUENCER,		/* a GBUS register or a FIFO */
	PREP_NEXUS_R0,
	PREP_NEXUS_SHADOW,
	PREP_NOTHING		/* the no-op, or the HBUS disabled */
} prep_target_t;

/* How the target's half of a completion ended. */
typedef enum commit_result {
	COMMIT_FAILED,		/* *stop holds the failure */
	COMMIT_DONE,		/* applied, or nothing to apply */
	COMMIT_DONE_THEN_STOPPED /* a register write applied; the
				   sequencer's halt sample then stopped
				   the machine */
} commit_result_t;

/* One preparation. */
typedef struct prep {
	cm2_seq_prepared_t	seq;		/* PREP_SEQUENCER */
	/*
	 * What the decision, reply and commit rest on beyond the reach:
	 * what the target's readers used, the target's own choices and
	 * provenance, the parity controls and policy, for a parity error
	 * bit 16, and for an unacknowledged transfer the expiry. It is
	 * assembled before any branch on what it covers and recorded, after
	 * the reach, before the transfer acts on the decision, a stop
	 * included.
	 */
	febi_prov_t		outcome_rests_on;
	/*
	 * What a read reply's parity flag rests on; it joins
	 * outcome_rests_on when the FEBI checks parity, and the retained
	 * parity bit carries it.
	 */
	febi_prov_t		reply_parity_rests_on;
	nexus_r0_write_t	r0_write;	/* PREP_NEXUS_R0, a write */
	cm2_seq_word_t		reply;		/* a read's reply */
	cm2_seq_skew_t		skew;		/* PREP_STOP: gang-skew */
	prep_kind_t		kind;
	prep_target_t		target;
	nexus_shadow_t		shadow;		/* PREP_NEXUS_SHADOW */
	uint32_t		stop_code;	/* PREP_STOP */
	bool			parity_error;	/* the FEBI's check fails:
						   no target commit and an
						   error reply */
	bool			berr;		/* parity_error's bit 16 */
	bool			forced_parity;	/* a write with bad parity */
	char			stop_message[CM2_ERROR_MESSAGE_MAX]; /* PREP_STOP */
} prep_t;

/* The inputs of the expiry decision: the transfer's stamp and deadline. */
typedef struct expiry_inputs {
	const cm2_timing_profile_t	*profile;
	uint64_t			 stamp_ns;
	uint64_t			 deadline_tick;	/* with has_deadline */
	uint32_t			 clock_hz;
	bool				 has_deadline;
} expiry_inputs_t;

/*
 * The expiry decision's result, packed: EXPIRY_MASTER alone when the
 * master's deadline wins, else the waiting limit in nanoseconds with
 * EXPIRY_BERR when bit 16 selects BERR.
 */
#define EXPIRY_MASTER		(UINT64_C(1) << 63)
#define EXPIRY_BERR		(UINT64_C(1) << 62)
#define EXPIRY_LIMIT_MASK	(EXPIRY_BERR - 1)

/* The inputs of the parity decision of an acknowledged transfer. */
typedef struct parity_inputs {
	febi_prov_t	reply_rests_on;	/* a read reply's parity flag's */
	bool		write;
	bool		push;		/* a write that is an input push */
	bool		reply_parity_ok;	/* a read's */
} parity_inputs_t;

/* The parity decision's result, packed. */
#define PARITY_FORCED		UINT64_C(1)	/* bit 11 forces a write */
#define PARITY_ERROR		UINT64_C(2)	/* the FEBI's check fails */

static cut_result_t advance_to_next_cut(febi_t *febi,
		    const expiry_t *expiry, const prep_t *prep, cut_t *cut,
		    febi_stop_t *stop);
static void	check_parity(const febi_t *febi, const fe_cycle_t *cycle,
		    bool push, prep_t *prep);
static commit_result_t commit_target(febi_t *febi, const fe_cycle_t *cycle,
		    const prep_t *prep, febi_stop_t *stop);
static bool	complete(febi_t *febi, transfer_t *transfer, prep_t *prep,
		    uint64_t completion_ns, fe_cycle_result_t *result,
		    febi_stop_t *stop);
static void	compose_reply(const transfer_t *transfer, const prep_t *prep,
		    uint64_t completion_ns, fe_cycle_result_t *result);
static bool	decide_at_cut(febi_t *febi, transfer_t *transfer,
		    const reach_t *reach, const expiry_t *expiry, prep_t *prep,
		    febi_stop_t *stop);
static uint64_t	decide_expiry(uint32_t controls, const void *arg,
		    febi_prov_t *rests_on);
static uint64_t	decide_parity(uint32_t controls, const void *arg,
		    febi_prov_t *rests_on);
static bool	expire(febi_t *febi, transfer_t *transfer,
		    const expiry_t *expiry, fe_cycle_result_t *result,
		    febi_stop_t *stop);
static bool	expire_at_first_cut(febi_t *febi, transfer_t *transfer,
		    const reach_t *reach, const expiry_t *expiry,
		    fe_cycle_result_t *result, febi_stop_t *stop);
static uint64_t	hbus_expiry_tick(uint64_t stamp_ns, uint64_t limit_ns,
		    uint32_t clock_hz);
static bool	immediate_push(const febi_t *febi, const reach_t *reach,
		    const prep_t *prep);
static bool	is_stop(const prep_t *prep);
static void	launch(febi_t *febi, const transfer_t *transfer,
		    const reach_t *reach);
static bool	odd_parity_bit(uint32_t data);
static bool	plan_expiry(const febi_t *febi, const transfer_t *transfer,
		    expiry_t *expiry, febi_stop_t *stop);
static bool	prepare(febi_t *febi, const fe_cycle_t *cycle,
		    const febi_decoded_t *decoded, const reach_t *reach,
		    prep_t *prep, febi_stop_t *stop);
static void	prepare_r0(febi_t *febi, const fe_cycle_t *cycle,
		    const reach_t *reach, prep_t *prep);
static bool	prepare_sequencer(febi_t *febi, const fe_cycle_t *cycle,
		    const febi_decoded_t *decoded, const reach_t *reach,
		    prep_t *prep, febi_stop_t *stop);
static void	prepare_shadow(febi_t *febi, const fe_cycle_t *cycle,
		    const reach_t *reach, prep_t *prep);
static void	prepare_stop(prep_t *prep, uint32_t code, const char *format,
		    ...) CM2_PRINTFLIKE(3, 4);
static bool	publish_stop(febi_t *febi, const prep_t *prep,
		    febi_stop_t *stop);
static void	reach_target(const febi_t *febi,
		    const febi_decoded_t *decoded, reach_t *reach);
static bool	record_decision(febi_t *febi, transfer_t *transfer,
		    febi_prov_t reach_rests_on, febi_prov_t decision_rests_on,
		    febi_stop_t *stop);
static void	retain_metadata(febi_t *febi, const fe_cycle_t *cycle,
		    const prep_t *prep);
static bool	run_transfer(febi_t *febi, transfer_t *transfer,
		    fe_cycle_result_t *result, febi_stop_t *stop);
static cm2_seq_reg_t sequencer_register(const febi_reg_desc_t *desc);
static bool	transfer_begin(febi_t *febi, const fe_cycle_t *cycle,
		    const febi_decoded_t *decoded, transfer_t *transfer,
		    febi_stop_t *stop);
static bool	within_limits(const expiry_t *expiry, uint64_t tick);

/* How a transfer ends at its first expiry: the limit code and bit 16. */
static const febi_decision_t expiry_decision = {
	.mask = FEBI_CSR_LIMIT_MASK | FEBI_CSR_ASYNC_HBUS |
	    FEBI_CSR_BERR_ON_TIMEOUT,
	.decide = decide_expiry,
};

/* febi-parity-policy for an acknowledged transfer. */
static const febi_decision_t parity_decision = {
	.mask = FEBI_CSR_FORCE_PARITY | FEBI_CSR_CHECK_PARITY,
	.decide = decide_parity,
};

bool
febi_hbus_cycle(febi_t *febi, const fe_cycle_t *cycle,
    const febi_decoded_t *decoded, fe_cycle_result_t *result,
    febi_stop_t *stop)
{
	transfer_t transfer;

	if (!transfer_begin(febi, cycle, decoded, &transfer, stop))
		return (false);
	return (run_transfer(febi, &transfer, result, stop));
}

/*
 * The one driver of a synchronous transfer. Every decision is made at a
 * cut before the first expiry and recorded before it is acted on, so no
 * outcome, a stop included, can affect the run once an expiry has
 * canceled the transfer, and none acts on an unrecorded inference. The
 * transaction launches once, at the first cut.
 */
static bool
run_transfer(febi_t *febi, transfer_t *transfer, fe_cycle_result_t *result,
    febi_stop_t *stop)
{
	cut_t cut = { .ns = transfer->cycle->stamp_ns,
	    .tick = transfer->stamp_tick };
	expiry_t expiry;
	reach_t reach;
	prep_t prep;

	if (!plan_expiry(febi, transfer, &expiry, stop))
		return (false);

	/* The first cut, at the stamp, where the caller ran the machine. */
	reach_target(febi, transfer->decoded, &reach);
	if (!within_limits(&expiry, cut.tick))
		return (expire_at_first_cut(febi, transfer, &reach, &expiry,
		    result, stop));
	if (!decide_at_cut(febi, transfer, &reach, &expiry, &prep, stop))
		return (false);
	if (is_stop(&prep))
		return (publish_stop(febi, &prep, stop));
	launch(febi, transfer, &reach);

	/* Each later cut of a wait, until it is decided otherwise. */
	while (prep.kind == PREP_WAIT) {
		switch (advance_to_next_cut(febi, &expiry, &prep, &cut, stop)) {
		case CUT_STOPPED:
			return (false);
		case CUT_EXPIRED:
			return (expire(febi, transfer, &expiry, result, stop));
		case CUT_REACHED:
			break;
		}
		reach_target(febi, transfer->decoded, &reach);
		if (!decide_at_cut(febi, transfer, &reach, &expiry, &prep,
		    stop))
			return (false);
		if (is_stop(&prep))
			return (publish_stop(febi, &prep, stop));
	}

	switch (prep.kind) {
	case PREP_ACCEPT:
	case PREP_DROP:
		return (complete(febi, transfer, &prep, cut.ns, result, stop));
	case PREP_UNACK:
		return (expire(febi, transfer, &expiry, result, stop));
	case PREP_WAIT:
	case PREP_STOP:
	case PREP_SEQ_STOP:
		break;
	}
	cm2_fatal("FEBI preparation kind %d after its wait", (int)prep.kind);
}

/*
 * A master deadline in the stamp's own tick: nothing is prepared, but the
 * transaction launches under the enable. The expiry is the decision, and
 * the launch reads only the enable of the reach, so the two are recorded
 * in decide_at_cut()'s order, the reach's part first, before the launch.
 */
static bool
expire_at_first_cut(febi_t *febi, transfer_t *transfer, const reach_t *reach,
    const expiry_t *expiry, fe_cycle_result_t *result, febi_stop_t *stop)
{
	if (!record_decision(febi, transfer, reach->enable_rests_on,
	    expiry->rests_on, stop))
		return (false);
	launch(febi, transfer, reach);
	return (expire(febi, transfer, expiry, result, stop));
}

/*
 * One decision at a cut within the limits, recorded in the order every
 * path records: the reach, then the decision. The sequencer samples under
 * the route, so what the reach rests on is recorded first, before the
 * target's preparation, and the decision after it; at a later cut of a
 * wait only entries not yet recorded are. How an unacknowledged transfer
 * ends rests on its expiry, so a strict stop on the expiry comes before
 * the launch.
 */
static bool
decide_at_cut(febi_t *febi, transfer_t *transfer, const reach_t *reach,
    const expiry_t *expiry, prep_t *prep, febi_stop_t *stop)
{
	if (!febi_record_new_or_stop(febi, reach->rests_on,
	    &transfer->recorded, stop))
		return (false);
	if (!prepare(febi, transfer->cycle, transfer->decoded, reach, prep,
	    stop))
		return (false);
	if (prep->kind == PREP_UNACK)
		febi_prov_merge(&prep->outcome_rests_on, expiry->rests_on);
	return (febi_record_new_or_stop(febi, prep->outcome_rests_on,
	    &transfer->recorded, stop));
}

/*
 * A posted write is the synchronous FIFO write at its stamp, performed
 * only when its preparation proves an immediate push; anything else (a
 * dropped word, a wait, a fault, a modeled stop the preparation would
 * raise, an inference strict mode would stop on) leaves the machine
 * untouched, nothing recorded, for the funnel's posting stop. An
 * immediate push is no stop, so the decision is recorded and the
 * transaction launches and completes as the synchronous write's does.
 * The machine runs to the stamp once, here; the reach is read there. A
 * post has no master deadline, and every waiting limit lasts at least a
 * tick at the unit's clock, which febi_create() requires (and
 * cm2_timing_init() asserts of every supported clock), so H's first tick
 * lies after the stamp's: the stamp's cut is always within the limits
 * and no expiry is planned.
 */
bool
febi_post(febi_t *febi, const fe_cycle_t *cycle, bool *accepted,
    febi_stop_t *stop)
{
	fe_posting_range_t window = febi_posting_range();
	fe_cycle_result_t result;
	febi_decoded_t decoded;
	transfer_t transfer;
	reach_t reach;
	prep_t prep;

	*accepted = false;
	febi_stop_begin_cycle(stop, cycle);
	if (!febi_cycle_valid(cycle, stop))
		return (false);
	if (!cycle->write || cycle->width != 4 || cycle->has_deadline ||
	    cycle->offset < window.first ||
	    cycle->offset - window.first >= window.size)
		return (febi_stop_fail(stop, CM2_STOP_FEBI,
		    CM2_ERR_INVALID, "a posted write that is not a D32 write "
		    "without a deadline in the posting window"));
	if (!febi_advance_to(febi, cycle->stamp_ns, stop))
		return (false);

	febi_decode(cycle->offset, cycle->width, cycle->write, &decoded);
	if (decoded.result != FEBI_DECODED ||
	    decoded.desc->target != FEBI_TARGET_FIFO)
		cm2_fatal("the posting window is not the FIFO's");
	if (!transfer_begin(febi, cycle, &decoded, &transfer, stop))
		return (false);
	reach_target(febi, &decoded, &reach);
	if (!prepare(febi, cycle, &decoded, &reach, &prep, stop))
		return (false);
	if (!immediate_push(febi, &reach, &prep))
		return (true);

	if (!record_decision(febi, &transfer, reach.rests_on,
	    prep.outcome_rests_on, stop))
		return (false);
	launch(febi, &transfer, &reach);
	if (!complete(febi, &transfer, &prep, cycle->stamp_ns, &result, stop))
		return (false);
	/* The latches sample the lines after the access, as after a cycle. */
	febi_sample(febi);
	*accepted = true;
	return (true);
}

/*
 * The credit: the sequencer's guaranteed capacity, capped at
 * FE_CREDIT_MAX, when a D32 write to the FIFO, prepared now as a posted
 * write is, would be an immediate push, and zero otherwise
 * (design-febi.md 6.5). Preparation needs no waiting limits, so the
 * credit forms no transfer, and a push takes no sample, so only a
 * sequencer that gives the push an outcome it cannot have fails the
 * preparation: the sequencer's internal error, as on the posted path.
 * The probe is no cycle any front end issued, so a failure names the
 * credit rather than a write at its offset. Nothing is recorded.
 */
bool
febi_credit(febi_t *febi, uint32_t *credit, febi_stop_t *stop)
{
	fe_cycle_t probe = {
		.offset = febi_posting_range().first,
		.width = 4,
		.write = true,
	};
	febi_host_lines_t lines;
	febi_decoded_t decoded;
	reach_t reach;
	prep_t prep;

	*credit = 0;
	febi_stop_begin(stop, FEBI_OPERATION_CREDIT, 0);
	febi_decode(probe.offset, probe.width, probe.write, &decoded);
	reach_target(febi, &decoded, &reach);
	if (!prepare(febi, &probe, &decoded, &reach, &prep, stop))
		return (false);
	if (!immediate_push(febi, &reach, &prep))
		return (true);
	febi_host_lines(febi, &lines);
	*credit = lines.input_capacity < FE_CREDIT_MAX ?
	    lines.input_capacity : FE_CREDIT_MAX;
	return (true);
}

/*
 * The stamp's first tick and the deadline's. The funnel keeps every
 * stamp's derived times within CM2_TIME_MAX_NS, so the conversions
 * cannot fail on them; a failure here is a caller's bug.
 */
static bool
transfer_begin(febi_t *febi, const fe_cycle_t *cycle,
    const febi_decoded_t *decoded, transfer_t *transfer, febi_stop_t *stop)
{
	cm2_error_t error;

	bzero(transfer, sizeof(*transfer));
	transfer->cycle = cycle;
	transfer->decoded = decoded;
	transfer->deadline_tick = UINT64_MAX;
	cm2_error_clear(&error);
	if (cm2_time_tick_ceil(cycle->stamp_ns, febi->clock_hz,
	    &transfer->stamp_tick, &error) != CM2_OK)
		return (febi_stop_failed(stop, CM2_STOP_FEBI, &error));
	if (cycle->has_deadline && cm2_time_tick_ceil(cycle->deadline_ns,
	    febi->clock_hz, &transfer->deadline_tick, &error) != CM2_OK)
		return (febi_stop_failed(stop, CM2_STOP_FEBI, &error));
	return (true);
}

/*
 * How the transfer ends at its first expiry, as one decision; pure. The
 * master's deadline returns TIMEOUT whatever bit 16 says
 * (febi-deadline-abort); the HBUS expiry replies as febi-error-response
 * says, at H. Two states of the reset controls that both let the master
 * win, or both expire at the same H with the same reply, record nothing.
 */
static bool
plan_expiry(const febi_t *febi, const transfer_t *transfer,
    expiry_t *expiry, febi_stop_t *stop)
{
	const fe_cycle_t *cycle = transfer->cycle;
	expiry_inputs_t inputs = {
		.profile = febi->profile,
		.stamp_ns = cycle->stamp_ns,
		.deadline_tick = transfer->deadline_tick,
		.clock_hz = febi->clock_hz,
		.has_deadline = cycle->has_deadline,
	};
	uint64_t decided, limit_ns;

	bzero(expiry, sizeof(*expiry));
	decided = febi_decide(febi, &expiry_decision, &inputs,
	    &expiry->rests_on);
	expiry->master = (decided & EXPIRY_MASTER) != 0;
	if (expiry->master) {
		expiry->completion_ns = cycle->deadline_ns;
		expiry->tick = transfer->deadline_tick;
		febi_prov_add(&expiry->rests_on,
		    CM2_INFERENCE_FEBI_DEADLINE_ABORT);
		return (true);
	}

	limit_ns = decided & EXPIRY_LIMIT_MASK;
	expiry->berr = (decided & EXPIRY_BERR) != 0;
	febi_prov_add(&expiry->rests_on, CM2_INFERENCE_FEBI_ERROR_RESPONSE);
	expiry->tick = hbus_expiry_tick(cycle->stamp_ns, limit_ns,
	    febi->clock_hz);
	if (expiry->tick == UINT64_MAX)
		return (febi_stop_fail(stop, CM2_STOP_FEBI,
		    CM2_ERR_INVALID, "HBUS expiry past the latest time"));
	/* A placed H is at most CM2_TIME_MAX_NS, so the sum is exact. */
	expiry->completion_ns = cycle->stamp_ns + limit_ns;
	return (true);
}

/*
 * The expiry under controls: the waiting limit of code 3:0 places H at
 * the stamp plus the limit (mode bit 19 changes no limit in cost model
 * 1). The master wins when D's first tick is not after H's. An H that
 * cannot be placed lies past every deadline the funnel admits, so the
 * master wins over it, and without a deadline plan_expiry() refuses it.
 */
static uint64_t
decide_expiry(uint32_t controls, const void *arg,
    febi_prov_t *rests_on CM2_UNUSED)
{
	const expiry_inputs_t *inputs = arg;
	uint64_t limit_ns, expiry_tick;

	limit_ns = cm2_timing_hbus_limit_ns(inputs->profile,
	    controls & FEBI_CSR_LIMIT_MASK,
	    (controls & FEBI_CSR_ASYNC_HBUS) != 0);
	if (limit_ns > EXPIRY_LIMIT_MASK)
		cm2_fatal("HBUS waiting limit of %llu ns",
		    (unsigned long long)limit_ns);
	expiry_tick = hbus_expiry_tick(inputs->stamp_ns, limit_ns,
	    inputs->clock_hz);
	if (inputs->has_deadline && inputs->deadline_tick <= expiry_tick)
		return (EXPIRY_MASTER);
	return (limit_ns |
	    ((controls & FEBI_CSR_BERR_ON_TIMEOUT) != 0 ? EXPIRY_BERR : 0));
}

/*
 * The first tick of the HBUS expiry H, the stamp plus the waiting limit,
 * or UINT64_MAX when H cannot be placed: when the sum passes 2^64 - 1 or
 * CM2_TIME_MAX_NS, or its conversion to a tick fails. The funnel
 * admits only stamps whose longest limit stays within CM2_TIME_MAX_NS, so
 * an unplaced H is a caller's bug; the expiry decision lets any deadline
 * win over it, and plan_expiry() refuses it without one.
 */
static uint64_t
hbus_expiry_tick(uint64_t stamp_ns, uint64_t limit_ns, uint32_t clock_hz)
{
	uint64_t expiry_ns, expiry_tick;

	if (__builtin_add_overflow(stamp_ns, limit_ns, &expiry_ns) ||
	    expiry_ns > CM2_TIME_MAX_NS)
		return (UINT64_MAX);
	if (cm2_time_tick_ceil(expiry_ns, clock_hz, &expiry_tick, NULL) !=
	    CM2_OK)
		return (UINT64_MAX);
	return (expiry_tick);
}

/* Whether a cut whose first tick is tick lies before the first expiry. */
static bool
within_limits(const expiry_t *expiry, uint64_t tick)
{
	return (tick < expiry->tick);
}

/*
 * The HBUS enable is decided first, since a disabled cycle reaches
 * nothing, and so is the no-op's; every other target is reached through
 * R0 and the route it forms, read through febi_r0() so they carry R0's
 * provenance.
 */
static void
reach_target(const febi_t *febi, const febi_decoded_t *decoded,
    reach_t *reach)
{
	bzero(reach, sizeof(*reach));
	reach->enabled = febi_control_bits(febi, FEBI_CSR_HBUS_ENABLE,
	    &reach->enable_rests_on) != 0;
	reach->rests_on = reach->enable_rests_on;
	reach->on_hbus = reach->enabled &&
	    decoded->desc->target != FEBI_TARGET_NOOP;
	if (reach->on_hbus)
		reach->r0 = febi_r0(febi, &reach->route, &reach->rests_on);
}

/*
 * A waiting transfer's advance to its next cut: the first stamp at which
 * a fresh access sees the next slot that could change its target, so the
 * advance runs that one slot. The slot's start is compared with the
 * first tick of the first expiry before a candidate is formed: one at or
 * past it, or no slot at all, cannot complete the transfer in time, and
 * it expires. Otherwise the candidate lies at or before that expiry, so
 * its conversions cannot fail on a time the funnel admits. Every slot
 * starting before the current cut's tick has run, so a next change
 * before it is the sequencer's bug; refusing it also keeps the cuts
 * strictly increasing.
 */
static cut_result_t
advance_to_next_cut(febi_t *febi, const expiry_t *expiry, const prep_t *prep,
    cut_t *cut, febi_stop_t *stop)
{
	uint64_t slot_tick, candidate_ns, candidate_tick;
	cm2_error_t error;

	slot_tick = febi->seq_ops->next_change(febi->seq, &prep->seq);
	if (slot_tick == UINT64_MAX)
		return (CUT_EXPIRED);
	if (slot_tick < cut->tick) {
		(void)febi_stop_fail(stop, CM2_STOP_SEQUENCER,
		    CM2_ERR_INTERNAL, "the sequencer's next change, tick %llu, "
		    "is before the cut's tick %llu",
		    (unsigned long long)slot_tick,
		    (unsigned long long)cut->tick);
		return (CUT_STOPPED);
	}
	if (!within_limits(expiry, slot_tick))
		return (CUT_EXPIRED);

	cm2_error_clear(&error);
	if (cm2_time_ns_after(slot_tick, febi->clock_hz, &candidate_ns,
	    &error) != CM2_OK) {
		(void)febi_stop_failed(stop, CM2_STOP_FEBI, &error);
		return (CUT_STOPPED);
	}
	if (cm2_time_tick_ceil(candidate_ns, febi->clock_hz, &candidate_tick,
	    &error) != CM2_OK) {
		(void)febi_stop_failed(stop, CM2_STOP_FEBI, &error);
		return (CUT_STOPPED);
	}
	if (!within_limits(expiry, candidate_tick))
		return (CUT_EXPIRED);

	if (!febi_advance_to(febi, candidate_ns, stop))
		return (CUT_STOPPED);
	cut->ns = candidate_ns;
	cut->tick = candidate_tick;
	return (CUT_REACHED);
}

/*
 * Decide what the cycle's target would do now, under the reach read at
 * the cut, and what that rests on beyond the reach. Every reader of a
 * Nexus register adds what its answer rests on. Returns false for a
 * failure or for a stop another subsystem raised at a sample.
 */
static bool
prepare(febi_t *febi, const fe_cycle_t *cycle, const febi_decoded_t *decoded,
    const reach_t *reach, prep_t *prep, febi_stop_t *stop)
{
	const febi_reg_desc_t *desc = decoded->desc;

	bzero(prep, sizeof(*prep));
	prep->target = PREP_NOTHING;
	if (!reach->on_hbus) {
		prep->kind = PREP_UNACK;
		febi_prov_add(&prep->outcome_rests_on,
		    CM2_INFERENCE_FEBI_MISSING_TARGET);
		return (true);
	}

	switch (desc->target) {
	case FEBI_TARGET_NEXUS_R0:
		prepare_r0(febi, cycle, reach, prep);
		return (true);
	case FEBI_TARGET_NEXUS_SHADOW:
		prepare_shadow(febi, cycle, reach, prep);
		return (true);
	case FEBI_TARGET_UCSR0:
	case FEBI_TARGET_UCSR1:
	case FEBI_TARGET_UCCSA:
	case FEBI_TARGET_UCCSD:
	case FEBI_TARGET_FIFO:
		/* U8: what loopback returns per register is not known. */
		if (nexus_loopback(reach->r0)) {
			prepare_stop(prep, FEBI_OWN_STOP_CODE(FEBI_STOP_LOOPBACK),
			    "GBUS %s in Nexus diagnostic loopback", desc->name);
			return (true);
		}
		return (prepare_sequencer(febi, cycle, decoded, reach, prep,
		    stop));
	case FEBI_TARGET_NOOP:
	case FEBI_TARGET_CSR:
	case FEBI_TARGET_VECTOR:
	case FEBI_TARGET_LAST_DATA:
	case FEBI_TARGET_HSTAT:
	case FEBI_TARGET_UCSR2:
	case FEBI_TARGET_EEPROM:
	case FEBI_TARGET_RESERVED:
		break;
	}
	cm2_fatal("%s is not an HBUS transfer", desc->name);
}

/* A stop the FEBI raises, as a decision: published after recording. */
static void
prepare_stop(prep_t *prep, uint32_t code, const char *format, ...)
{
	va_list arguments;

	prep->kind = PREP_STOP;
	prep->stop_code = code;
	va_start(arguments, format);
	(void)vsnprintf(prep->stop_message, sizeof(prep->stop_message),
	    format, arguments);
	va_end(arguments);
}

/*
 * A sequencer operation: the samples it rests on, then the sequencer's
 * own preparation under the route. Only an outcome the operation can
 * have (cm2_seq_outcome_allowed()) becomes a decision; anything else
 * fails before anything happens. Every outcome rests on the sequencer's
 * provenance.
 */
static bool
prepare_sequencer(febi_t *febi, const fe_cycle_t *cycle,
    const febi_decoded_t *decoded, const reach_t *reach, prep_t *prep,
    febi_stop_t *stop)
{
	cm2_seq_samples_t samples;
	cm2_seq_op_t op;
	cm2_error_t error;

	bzero(&op, sizeof(op));
	op.host = febi->host;
	op.word.data = cycle->write ? cycle->data : 0;
	op.word.parity_ok = true;
	if (decoded->desc->target == FEBI_TARGET_FIFO) {
		op.kind = cycle->write ? CM2_SEQ_PUSH : CM2_SEQ_POP;
		/* The FIFO keeps a forced push's flag for the sequencer. */
		if (cycle->write)
			op.word.parity_ok = febi_control_bits(febi,
			    FEBI_CSR_FORCE_PARITY,
			    &prep->outcome_rests_on) == 0;
	} else {
		op.kind = cycle->write ? CM2_SEQ_WRITE : CM2_SEQ_READ;
		op.reg = sequencer_register(decoded->desc);
	}

	/*
	 * A sample fails only when the array's drain fails; a strict stop
	 * the array raises at a sample is the array's, which recorded it,
	 * and ends the access before preparation (design-febi.md 16.1).
	 */
	bzero(&samples, sizeof(samples));
	cm2_error_clear(&error);
	if (febi->seq_ops->sample(febi->seq, &reach->route, &op, &samples,
	    &error) != CM2_OK)
		return (febi_stop_failed(stop, CM2_STOP_ARRAY, &error));
	if (samples.stopped)
		return (febi_stop_elsewhere(stop, CM2_ERR_UNSUPPORTED,
		    "the array stopped at a sample for %s",
		    decoded->desc->name));
	febi->seq_ops->prepare(febi->seq, &reach->route, &op, &samples,
	    &prep->seq);
	if (!cm2_seq_outcome_allowed(&op, prep->seq.outcome))
		return (febi_stop_fail(stop, CM2_STOP_SEQUENCER,
		    CM2_ERR_INTERNAL, "the sequencer gave %s outcome %d, which "
		    "it cannot have", decoded->desc->name,
		    (int)prep->seq.outcome));

	prep->target = PREP_SEQUENCER;
	febi_prov_merge(&prep->outcome_rests_on,
	    febi_prov_of_seq(prep->seq.prov.reply));
	if ((op.kind == CM2_SEQ_POP || op.kind == CM2_SEQ_READ) &&
	    nexus_read_field_ignored(reach->r0, febi->host, &reach->route))
		febi_prov_add(&prep->outcome_rests_on,
		    CM2_INFERENCE_NEXUS_SIGNAL_PATH);
	switch (prep->seq.outcome) {
	case CM2_SEQ_NO_TARGET:
		prep->kind = PREP_UNACK;
		febi_prov_add(&prep->outcome_rests_on,
		    CM2_INFERENCE_FEBI_MISSING_TARGET);
		return (true);
	case CM2_SEQ_WAIT:
		prep->kind = PREP_WAIT;
		febi_prov_add(&prep->outcome_rests_on,
		    CM2_INFERENCE_FEBI_FIFO_WAIT);
		return (true);
	case CM2_SEQ_STOP:
		/*
		 * A register write the FEBI's parity check fails never
		 * reaches the sequencer, so it is an error reply, not the
		 * sequencer's stop, as on the Nexus paths.
		 */
		if (op.kind == CM2_SEQ_WRITE)
			check_parity(febi, cycle, false, prep);
		prep->kind = prep->parity_error ? PREP_ACCEPT : PREP_SEQ_STOP;
		return (true);
	case CM2_SEQ_DROPPED:
		prep->kind = PREP_DROP;
		febi_prov_add(&prep->outcome_rests_on,
		    CM2_INFERENCE_FEBI_IFIFO_FULL);
		check_parity(febi, cycle, true, prep);
		return (true);
	case CM2_SEQ_ACCEPTED:
		prep->kind = PREP_ACCEPT;
		prep->reply = prep->seq.reply;
		prep->reply_parity_rests_on =
		    febi_prov_of_seq(prep->seq.prov.parity);
		check_parity(febi, cycle, op.kind == CM2_SEQ_PUSH, prep);
		return (true);
	}
	cm2_fatal("sequencer outcome %d passed its check",
	    (int)prep->seq.outcome);
}

/*
 * R0 reads its stored fields with this host's port and channel error. A
 * write follows the access-field rules of nexus_r0_prepare_write(); one
 * that would regroup the sequencers first asks the sequencer whether the
 * route the write would leave is in step, and stops with the
 * sequencer's gang-skew if not. R0's bits come from the reach, which
 * read them through febi_r0().
 */
static void
prepare_r0(febi_t *febi, const fe_cycle_t *cycle, const reach_t *reach,
    prep_t *prep)
{
	const nexus_state_t *nexus = &febi->state.nexus;

	prep->target = PREP_NEXUS_R0;
	prep->kind = PREP_ACCEPT;
	if (!cycle->write) {
		prep->reply.data = nexus_r0_read(reach->r0,
		    nexus->parity_events, febi->host);
		prep->reply.parity_ok = true;
		check_parity(febi, cycle, false, prep);
		return;
	}

	check_parity(febi, cycle, false, prep);
	if (prep->parity_error)
		return;
	nexus_r0_prepare_write(reach->r0, febi->host, cycle->data,
	    febi->sequencers, &prep->r0_write, &prep->outcome_rests_on);
	if (prep->r0_write.ignored)
		return;
	if (!febi->seq_ops->route_in_step(febi->seq, &prep->r0_write.route,
	    &prep->skew))
		prepare_stop(prep, CM2_STOP_CODE(CM2_STOP_SEQUENCER,
		    CM2_SEQ_STOP_GANG_SKEW), "the write would join "
		    "sequencers that are not in step (%s)",
		    prep->skew.line != NULL ? prep->skew.line : "?");
}

/*
 * A shadow access reaches the register R0's access field selects when
 * the field names this host. With no selection the response is unknown
 * (U14); with another host's claim no one acknowledges, as
 * nexus-access-control chooses. A write that would operate the NVRAM
 * (U4) or change the clock stops before changing anything. The Nexus's
 * readers add what each answer rests on (nexus.h).
 */
static void
prepare_shadow(febi_t *febi, const fe_cycle_t *cycle, const reach_t *reach,
    prep_t *prep)
{
	const nexus_state_t *nexus = &febi->state.nexus;
	febi_prov_t *rests_on = &prep->outcome_rests_on;
	uint32_t clock_code = (cycle->data & NEXUS_R3_CLOCK_MASK) >>
	    NEXUS_R3_CLOCK_SHIFT;
	bool clock_ok;

	prep->target = PREP_NEXUS_SHADOW;
	prep->shadow = nexus_shadow_target(reach->r0, febi->host, rests_on);
	switch (prep->shadow) {
	case NEXUS_SHADOW_NO_SELECTION:
		prepare_stop(prep,
		    FEBI_OWN_STOP_CODE(FEBI_STOP_SHADOW_NO_SELECTION),
		    "R0's access field selects no shadow register");
		return;
	case NEXUS_SHADOW_FOREIGN_CLAIM:
		prep->kind = PREP_UNACK;
		return;
	case NEXUS_SHADOW_R1:
	case NEXUS_SHADOW_R2:
	case NEXUS_SHADOW_R3:
		break;
	}
	prep->kind = PREP_ACCEPT;
	if (!cycle->write) {
		prep->reply.data = nexus_shadow_read(nexus, prep->shadow,
		    rests_on);
		prep->reply.parity_ok = true;
		check_parity(febi, cycle, false, prep);
		return;
	}

	check_parity(febi, cycle, false, prep);
	if (prep->parity_error)
		return;
	clock_ok = cm2_timing_clock_request_ok(febi->profile, febi->clock_hz,
	    clock_code);
	switch (nexus_shadow_prepare_write(nexus, prep->shadow, cycle->data,
	    clock_ok, rests_on)) {
	case NEXUS_SHADOW_NVRAM_ACTIVE:
		prepare_stop(prep, FEBI_OWN_STOP_CODE(FEBI_STOP_NVRAM),
		    "the write would operate the Nexus NVRAM, whose behavior "
		    "is unknown");
		return;
	case NEXUS_SHADOW_CLOCK_REFUSED:
		prepare_stop(prep, FEBI_OWN_STOP_CODE(FEBI_STOP_CLOCK_CHANGE),
		    "R3 clock code %u is not this machine's clock",
		    clock_code);
		return;
	case NEXUS_SHADOW_STORE:
		return;
	}
}

/*
 * febi-parity-policy for an acknowledged transfer, as one decision over
 * the force-parity and check-parity controls. A parity error's reply
 * rests on bit 16, a second decision.
 */
static void
check_parity(const febi_t *febi, const fe_cycle_t *cycle, bool push,
    prep_t *prep)
{
	parity_inputs_t inputs = {
		.reply_rests_on = prep->reply_parity_rests_on,
		.write = cycle->write,
		.push = push,
		.reply_parity_ok = prep->reply.parity_ok,
	};
	febi_prov_t *rests_on = &prep->outcome_rests_on;
	uint64_t parity;

	parity = febi_decide(febi, &parity_decision, &inputs, rests_on);
	prep->forced_parity = (parity & PARITY_FORCED) != 0;
	prep->parity_error = (parity & PARITY_ERROR) != 0;
	if (prep->parity_error) {
		febi_prov_add(rests_on, CM2_INFERENCE_FEBI_ERROR_RESPONSE);
		prep->berr = febi_control_bits(febi, FEBI_CSR_BERR_ON_TIMEOUT,
		    rests_on) != 0;
	}
}

/*
 * The parity decision under controls. A write carries the odd parity
 * bit, complemented when bit 11 forces a parity error; a forced push
 * keeps parity_ok false in the FIFO for the sequencer's own check, while
 * a forced register write is a parity error when bit 17 checks parity
 * and commits as written when it does not. A read checked with a failed
 * parity flag is a parity error; its check rests on what the flag rests
 * on.
 */
static uint64_t
decide_parity(uint32_t controls, const void *arg, febi_prov_t *rests_on)
{
	const parity_inputs_t *inputs = arg;
	bool checking = (controls & FEBI_CSR_CHECK_PARITY) != 0;
	uint64_t parity = 0;

	if (inputs->write) {
		if ((controls & FEBI_CSR_FORCE_PARITY) == 0)
			return (0);
		febi_prov_add(rests_on, CM2_INFERENCE_FEBI_PARITY_POLICY);
		parity |= PARITY_FORCED;
		if (checking && !inputs->push)
			parity |= PARITY_ERROR;
		return (parity);
	}
	if (!checking)
		return (0);
	febi_prov_merge(rests_on, inputs->reply_rests_on);
	if (!inputs->reply_parity_ok) {
		febi_prov_add(rests_on, CM2_INFERENCE_FEBI_PARITY_POLICY);
		parity |= PARITY_ERROR;
	}
	return (parity);
}

/*
 * The one admission a posted write and the credit share
 * (design-febi.md 6.5): a preparation that would commit only the push's
 * enqueue. It reached the sequencer's FIFO (the HBUS enabled, a route
 * with a target, no loopback, so the target is PREP_SEQUENCER and the
 * operation a push), the sequencer accepts the push (PREP_ACCEPT), the
 * parity controls force no error, and strict mode would not stop on
 * what the reach and the decision rest on. Any other preparation (a
 * disabled HBUS, no target, a push the full chips would drop,
 * push-in-reset, forced parity) is no immediate push. The old condition
 * latches do not matter.
 */
static bool
immediate_push(const febi_t *febi, const reach_t *reach, const prep_t *prep)
{
	febi_prov_t rests_on = reach->rests_on;

	if (prep->target != PREP_SEQUENCER ||
	    prep->seq.op.kind != CM2_SEQ_PUSH ||
	    prep->kind != PREP_ACCEPT || prep->forced_parity)
		return (false);
	febi_prov_merge(&rests_on, prep->outcome_rests_on);
	return (!febi_strict_refuses(febi, rests_on));
}

/* Whether a preparation decided a stop, which publish_stop() ends in. */
static bool
is_stop(const prep_t *prep)
{
	return (prep->kind == PREP_STOP || prep->kind == PREP_SEQ_STOP);
}

/*
 * Record what a decision rests on, before anything acts on it: what
 * reaching the target rests on first, then the decision itself, so every
 * path records in one order. Two paths record both here: a post, which
 * records only once its preparation has proved an immediate push (a push
 * takes no array sample, so recording the reach after its preparation
 * changes nothing), and an expiry at the first cut, which
 * prepares nothing. decide_at_cut() records the reach itself, before its
 * preparation's samples. Returns false for a strict stop or a failure.
 */
static bool
record_decision(febi_t *febi, transfer_t *transfer,
    febi_prov_t reach_rests_on, febi_prov_t decision_rests_on,
    febi_stop_t *stop)
{
	if (!febi_record_new_or_stop(febi, reach_rests_on,
	    &transfer->recorded, stop))
		return (false);
	return (febi_record_new_or_stop(febi, decision_rests_on,
	    &transfer->recorded, stop));
}

/*
 * The bookkeeping of a transaction that starts, at the transfer's first
 * cut, under the HBUS enable the reach decided there and its caller
 * recorded. With the HBUS disabled no transaction starts, and HSTAT
 * remembers the attempt. Otherwise the transaction's select and a
 * write's data and transmitted parity bit, odd over the word unless bit
 * 11 forces it, are retained at issue (febi-hbus-metadata,
 * febi-hbus-select; the no-op establishes no select and keeps the last),
 * and a FIFO access sets HBUS dirty, whether or not anything
 * acknowledges it later (febi-hbus-dirty). Each retained value carries
 * its inferences, and the controls it was made from, until a guest reads
 * it.
 */
static void
launch(febi_t *febi, const transfer_t *transfer, const reach_t *reach)
{
	febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	const fe_cycle_t *cycle = transfer->cycle;
	const febi_reg_desc_t *desc = transfer->decoded->desc;
	febi_prov_t metadata = febi_prov_of(CM2_INFERENCE_FEBI_HBUS_METADATA);
	int select = cycle->write ? desc->write_select : desc->read_select;
	bool forced;

	if (!reach->enabled) {
		unit->hbus_disabled_error = true;
		unit->disabled_prov = reach->enable_rests_on;
		return;
	}

	if (select != FEBI_NO_SELECT) {
		unit->last_select = (uint8_t)select;
		unit->select_prov = metadata;
	}
	febi_prov_add(&unit->select_prov, CM2_INFERENCE_FEBI_HBUS_SELECT);
	if (cycle->write) {
		unit->last_data = cycle->data;
		febi_lanes_set_prov(unit->data_prov, UINT32_MAX, metadata);
		unit->parity_prov = metadata;
		forced = febi_control_bits(febi, FEBI_CSR_FORCE_PARITY,
		    &unit->parity_prov) != 0;
		unit->last_parity = odd_parity_bit(cycle->data) != forced;
	}
	if (desc->target == FEBI_TARGET_FIFO)
		febi_set_condition(febi, FEBI_CSR_HBUS_DIRTY,
		    febi_prov_of(CM2_INFERENCE_FEBI_HBUS_DIRTY));
}

/*
 * Complete an acknowledged transfer once, at completion_ns: commit its
 * target, raise the Nexus parity event of a forced transfer the FEBI put
 * on the bus, retain its metadata, raise its parity error, and reply. The
 * caller samples the latches after the access. A register write after
 * whose commit the sequencer's halt sample stopped the machine is
 * finished the same way, sampling included, before the stop is reported,
 * so the stop never hides an applied write's effects; a failed commit
 * finishes nothing.
 */
static bool
complete(febi_t *febi, transfer_t *transfer, prep_t *prep,
    uint64_t completion_ns, fe_cycle_result_t *result, febi_stop_t *stop)
{
	const fe_cycle_t *cycle = transfer->cycle;
	bool stopped_after = false;

	switch (commit_target(febi, cycle, prep, stop)) {
	case COMMIT_FAILED:
		return (false);
	case COMMIT_DONE:
		break;
	case COMMIT_DONE_THEN_STOPPED:
		stopped_after = true;
		break;
	}
	/*
	 * Only a forced transfer that went out on the HBUS, acknowledged
	 * and not suppressed by the FEBI's own check, reaches the Nexus as
	 * a parity error (febi-parity-policy); a dropped push did go out.
	 * It sets after any R3 reset the same write commits.
	 */
	if (prep->forced_parity && !prep->parity_error)
		nexus_parity_event(&febi->state.nexus, febi->host);
	retain_metadata(febi, cycle, prep);
	if (prep->parity_error)
		febi_raise_error(febi, FEBI_CSR_PARITY_ERROR, febi_prov_none());
	compose_reply(transfer, prep, completion_ns, result);

	if (stopped_after) {
		/* A stopped access gets no sampling from its caller. */
		febi_sample(febi);
		return (febi_stop_elsewhere(stop, CM2_ERR_UNSUPPORTED,
		    "the sequencer stopped at its halt sample; the write is "
		    "committed"));
	}
	return (true);
}

/*
 * The target's half of a completion. A parity error suppresses a
 * register write or read, which never reaches its target, but not an
 * output pop: acknowledging the pop removes the word, so a bad word cannot
 * stick at the FIFO's head. A dropped push has no target commit: the
 * sequencer refuses to commit one, and nothing of it changes. Only a
 * register write takes a halt sample after its commit, so a stop the
 * sequencer reports after any other operation is its bug.
 */
static commit_result_t
commit_target(febi_t *febi, const fe_cycle_t *cycle, const prep_t *prep,
    febi_stop_t *stop)
{
	nexus_state_t *nexus = &febi->state.nexus;
	cm2_seq_committed_t committed;
	bool pop = prep->target == PREP_SEQUENCER &&
	    prep->seq.op.kind == CM2_SEQ_POP;
	cm2_error_t error;

	if (prep->kind == PREP_DROP || (prep->parity_error && !pop))
		return (COMMIT_DONE);
	switch (prep->target) {
	case PREP_SEQUENCER:
		bzero(&committed, sizeof(committed));
		cm2_error_clear(&error);
		if (febi->seq_ops->commit(febi->seq, &prep->seq, &committed,
		    &error) != CM2_OK) {
			(void)febi_stop_failed(stop, CM2_STOP_SEQUENCER,
			    &error);
			return (COMMIT_FAILED);
		}
		if (!committed.stopped)
			return (COMMIT_DONE);
		if (prep->seq.op.kind != CM2_SEQ_WRITE) {
			(void)febi_stop_fail(stop, CM2_STOP_SEQUENCER,
			    CM2_ERR_INTERNAL, "the sequencer stopped after "
			    "committing an operation that takes no halt "
			    "sample (kind %d)", (int)prep->seq.op.kind);
			return (COMMIT_FAILED);
		}
		return (COMMIT_DONE_THEN_STOPPED);
	case PREP_NEXUS_R0:
		if (!cycle->write || prep->r0_write.ignored)
			return (COMMIT_DONE);
		/*
		 * The sequencer learns of the change first, so a refusal
		 * leaves R0 as it was.
		 */
		cm2_error_clear(&error);
		if (febi->seq_ops->route_changed(febi->seq, &error) !=
		    CM2_OK) {
			(void)febi_stop_failed(stop, CM2_STOP_SEQUENCER,
			    &error);
			return (COMMIT_FAILED);
		}
		nexus_r0_commit_write(nexus, &prep->r0_write);
		return (COMMIT_DONE);
	case PREP_NEXUS_SHADOW:
		if (cycle->write)
			nexus_shadow_commit_write(nexus, prep->shadow,
			    cycle->data);
		return (COMMIT_DONE);
	case PREP_NOTHING:
		break;
	}
	cm2_fatal("commit of an unacknowledged transfer");
}

/*
 * The retained metadata of an acknowledged transfer: a write's validity,
 * a read's received parity bit and validity, and a successful read's
 * data, each carrying febi-hbus-metadata and what the reply's parity
 * rests on.
 */
static void
retain_metadata(febi_t *febi, const fe_cycle_t *cycle, const prep_t *prep)
{
	febi_unit_state_t *unit = FEBI_UNIT_OF(febi);
	febi_prov_t metadata = febi_prov_of(CM2_INFERENCE_FEBI_HBUS_METADATA);

	if (cycle->write) {
		unit->last_parity_valid = !prep->forced_parity;
		unit->valid_prov = metadata;
		return;
	}
	/* The received parity bit: the odd one unless the check fails. */
	febi_prov_merge(&metadata, prep->reply_parity_rests_on);
	unit->last_parity = prep->reply.parity_ok ==
	    odd_parity_bit(prep->reply.data);
	unit->parity_prov = metadata;
	unit->last_parity_valid = prep->reply.parity_ok;
	unit->valid_prov = metadata;
	if (!prep->parity_error) {
		unit->last_data = prep->reply.data;
		febi_lanes_set_prov(unit->data_prov, UINT32_MAX, metadata);
	}
}

/* The reply: an error reply for a parity error, else OK with read data. */
static void
compose_reply(const transfer_t *transfer, const prep_t *prep,
    uint64_t completion_ns, fe_cycle_result_t *result)
{
	const fe_cycle_t *cycle = transfer->cycle;
	const febi_decoded_t *decoded = transfer->decoded;

	result->completion_ns = completion_ns;
	if (prep->parity_error) {
		result->data = febi_error_reply(prep->berr, cycle->write,
		    decoded->lane_mask, decoded->shift, &result->status);
		return;
	}
	result->status = FE_OK;
	result->data = cycle->write ? 0 : prep->reply.data;
}

/*
 * End a launched transfer at its first expiry, as planned: one nothing
 * acknowledged, one still waiting, or one whose first cut the deadline
 * expired. What the expiry rests on is recorded first (a transfer that
 * recorded it already records nothing more), so a strict stop changes
 * nothing. Then the machine runs on to the expiry for the reply's state;
 * nothing of the canceled target happens then or later. The timeout
 * latch sets and disable-on-error applies. A failed read keeps the last
 * data.
 */
static bool
expire(febi_t *febi, transfer_t *transfer, const expiry_t *expiry,
    fe_cycle_result_t *result, febi_stop_t *stop)
{
	const fe_cycle_t *cycle = transfer->cycle;
	const febi_decoded_t *decoded = transfer->decoded;

	if (!febi_record_new_or_stop(febi, expiry->rests_on,
	    &transfer->recorded, stop))
		return (false);
	if (!febi_advance_to(febi, expiry->completion_ns, stop))
		return (false);

	febi_raise_error(febi, FEBI_CSR_TIMEOUT, febi_prov_none());
	result->completion_ns = expiry->completion_ns;
	if (expiry->master) {
		result->status = FE_TIMEOUT;
		result->data = 0;
	} else {
		result->data = febi_error_reply(expiry->berr, cycle->write,
		    decoded->lane_mask, decoded->shift, &result->status);
	}
	return (true);
}

/*
 * Publish a recorded stop decision. A stop the FEBI raises is reported
 * with its code; gang-skew carries the writing host and the sequencer's
 * skew. The sequencer's own stop is committed, which records it in the
 * machine's stop record, and reported as raised there.
 */
static bool
publish_stop(febi_t *febi, const prep_t *prep, febi_stop_t *stop)
{
	cm2_seq_committed_t committed;
	cm2_error_t error;

	if (prep->kind == PREP_STOP) {
		stop->skew = prep->skew;
		stop->host = febi->host;
		return (febi_stop_raise(stop, prep->stop_code,
		    CM2_ERR_UNSUPPORTED, "%s", prep->stop_message));
	}
	if (prep->kind != PREP_SEQ_STOP)
		cm2_fatal("publishing preparation kind %d as a stop",
		    (int)prep->kind);
	bzero(&committed, sizeof(committed));
	cm2_error_clear(&error);
	if (febi->seq_ops->commit(febi->seq, &prep->seq, &committed,
	    &error) != CM2_OK)
		return (febi_stop_failed(stop, CM2_STOP_SEQUENCER,
		    &error));
	if (!committed.stopped)
		return (febi_stop_fail(stop, CM2_STOP_SEQUENCER,
		    CM2_ERR_INTERNAL, "the sequencer committed a prepared "
		    "stop without stopping"));
	return (febi_stop_elsewhere(stop, CM2_ERR_UNSUPPORTED,
	    "the sequencer stopped: %s", cm2_seq_stop_name(prep->seq.stop)));
}

/* The sequencer register a GBUS register window names. */
static cm2_seq_reg_t
sequencer_register(const febi_reg_desc_t *desc)
{
	switch (desc->target) {
	case FEBI_TARGET_UCSR0:
		return (CM2_SEQ_REG_UCSR0);
	case FEBI_TARGET_UCSR1:
		return (CM2_SEQ_REG_UCSR1);
	case FEBI_TARGET_UCCSA:
		return (CM2_SEQ_REG_UCCSA);
	case FEBI_TARGET_UCCSD:
		return (CM2_SEQ_REG_UCCSD);
	case FEBI_TARGET_CSR:
	case FEBI_TARGET_VECTOR:
	case FEBI_TARGET_LAST_DATA:
	case FEBI_TARGET_HSTAT:
	case FEBI_TARGET_NEXUS_R0:
	case FEBI_TARGET_NEXUS_SHADOW:
	case FEBI_TARGET_UCSR2:
	case FEBI_TARGET_NOOP:
	case FEBI_TARGET_FIFO:
	case FEBI_TARGET_EEPROM:
	case FEBI_TARGET_RESERVED:
		break;
	}
	cm2_fatal("%s is not a sequencer register", desc->name);
}

/* The bit p that makes popcount(data) + p odd. */
static bool
odd_parity_bit(uint32_t data)
{
	return (__builtin_popcount(data) % 2 == 0);
}

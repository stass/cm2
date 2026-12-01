/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The front-end contract funnel (frontend/frontend.h).
 *
 * fe_access() takes an access through the same stages every time, in one
 * of three modes (access_mode_t below): synchronous, posted, or standing
 * in for a recorded posted write in replay's synchronous transform.
 *
 *  1. if the run has ended, answer DISCONNECT and do nothing else;
 *  2. check the access's own fields (a route's bug if they are wrong);
 *  3. check its stamp against the last completion and the quantum;
 *  4. unless synchronous, check the posting rules and take one credit;
 *  5. draw its records from the trace allowance;
 *  6. advance the machine to the stamp;
 *  7. posted: apply the write, which completes at its stamp, and return;
 *  8. perform the access through the port, with the bus timer's deadline;
 *  9. advance the machine to the completion;
 * 10. standing in: record the posted write as it was, and return;
 * 11. read the interrupt levels and the credit there;
 * 12. record the access and its reply, and move the two times on.
 *
 * A failure in stages 2 to 4 is a breach of the contract and ends the run
 * with PROTOCOL_ERROR; the access is not recorded, and replay reproduces
 * that end from the END record. A failure in stages 5 to 11 is a modeled
 * stop or a machine failure (one computing the credit, say); either ends
 * the run the same way: the access is recorded, followed directly by END,
 * so replay performs it too and stops at the same point. Either way the
 * call answers DISCONNECT, and so does every later one.
 *
 * Records are drawn from the trace allowance whether or not a recording is
 * being written, so where a run stops never depends on whether it is
 * recorded, and replay, which writes nothing, stops at the same access.
 * fe_begin() draws the header and two records ahead: the access or yield
 * that finds the allowance exhausted and END, which are written without
 * drawing, so the recording never outgrows the allowance.
 *
 * end_funnel_run() is the only way a run ends: it fills the end
 * information, records the selection of the disconnected image where the
 * stream's route and the end's reason call for it, writes END and closes
 * the recording. Breaches, modeled stops and fe_end() all go through it, so
 * END is written exactly once and the selection is recorded at most once,
 * whichever path ended the run. A recording that cannot be completed does
 * not change how the run ended; the end information says so beside it.
 */

#include <errno.h>
#include <stddef.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/config.h>
#include <cm2/error.h>

#include "core/digest.h"
#include "core/internal.h"
#include "core/schema.h"
#include "frontend/frontend.h"
#include "frontend/port.h"
#include "frontend/recording.h"
#include "frontend/standin.h"

/*
 * How an access is taken. Its caller chooses, and the mode is passed down
 * to every stage that treats the three differently:
 *
 *                    posting rules   records drawn   performed   delivery
 *   synchronous      no              2               cycle       yes
 *   posted           yes             1               post        no
 *   standing in      yes             1               cycle       no
 *
 * A delivery point is a reply the front end receives: it moves the last
 * reply and the credit. A write standing in for a posted one is checked,
 * drawn and recorded as that posted write was, so replay's synchronous
 * transform differs from the recorded run only in how the write reaches
 * the machine.
 */
typedef enum access_mode {
	MODE_SYNCHRONOUS,
	MODE_POSTED,
	MODE_STANDING_IN
} access_mode_t;

/*
 * Where a funnel is in its life. A fresh funnel either begins with
 * fe_begin() or is filled by fe_restore_state(); a filled one becomes
 * restored when fe_restore_finish() records the snapshot's digest, once
 * the whole snapshot has read back, and only a restored one begins with
 * fe_begin_restored(). One value, so no combination of separate flags
 * can describe a funnel that is none of these.
 */
typedef enum funnel_phase {
	FUNNEL_FRESH,		/* neither filled by a restore nor begun */
	FUNNEL_FILLED,		/* fe_restore_state() filled the fields */
	FUNNEL_RESTORED,	/* fe_restore_finish() recorded the digest */
	FUNNEL_BEGUN		/* fe_begin() or fe_begin_restored() began it */
} funnel_phase_t;

/*
 * struct fe_funnel and its generated saved-form functions, from
 * funnel.schema; the access hooks they reach the members through are
 * below, with the snapshot's entry points. A schema owner's fields and
 * members share one namespace, so the members that store the fields
 * last_completion_ns, last_reply_ns and credit are latest_completion_ns,
 * latest_reply_ns and credit_left.
 */
#include "frontend/funnel_state_gen.inc"

/* Whether the funnel's stream has begun. */
static bool
stream_begun(const fe_funnel_t *funnel)
{
	return (funnel->phase == FUNNEL_BEGUN);
}

static cm2_status_t answer_ended(fe_funnel_t *funnel,
		    const fe_access_t *access, fe_reply_t *reply);
static bool	charge_records(fe_funnel_t *funnel, unsigned int count);
static bool	check_cycle_result(const fe_cycle_t *cycle,
		    const fe_cycle_result_t *result, fe_stop_t *stop);
static bool	check_stamp(const fe_funnel_t *funnel, uint64_t stamp_ns,
		    cm2_error_t *why);
static bool	check_yield_stamp(const fe_funnel_t *funnel,
		    uint64_t stamp_ns, cm2_error_t *why);
static cm2_status_t disconnect(const fe_funnel_t *funnel, uint64_t stamp_ns,
		    fe_reply_t *reply);
static cm2_status_t end_in_breach(fe_funnel_t *funnel, uint64_t stamp_ns,
		    const cm2_error_t *why, fe_reply_t *reply);
static cm2_status_t end_in_stop(fe_funnel_t *funnel, uint64_t stamp_ns,
		    const fe_stop_t *stop, fe_reply_t *reply);
static cm2_status_t end_in_stop_after(fe_funnel_t *funnel,
		    const fe_record_t *request, uint64_t stamp_ns,
		    const fe_stop_t *stop, fe_reply_t *reply);
static void	abandon_recording(fe_funnel_t *funnel,
		    const cm2_error_t *why);
static void	close_recording(fe_funnel_t *funnel);
static void	end_funnel_run(fe_funnel_t *funnel, fe_end_t why,
		    uint32_t stop_code, uint64_t time_ns,
		    const cm2_error_t *cause);
static cm2_status_t end_status(fe_end_t why);
static cm2_status_t finish_unanswered(fe_funnel_t *funnel,
		    const fe_record_t *request, uint64_t completion_ns,
		    fe_status_t status, fe_reply_t *reply);
static void	funnel_stop(fe_stop_t *stop, uint32_t code,
		    cm2_status_t status, const char *format, ...)
		    CM2_PRINTFLIKE(4, 5);
static bool	keeps_time_bound(const fe_funnel_t *funnel,
		    uint64_t stamp_ns);
static void	note_completion(fe_funnel_t *funnel, uint64_t completion_ns);
static void	note_delivery(fe_funnel_t *funnel, uint64_t completion_ns,
		    uint32_t credit);
static void	note_recording_failure(fe_funnel_t *funnel, int host_errno,
		    const char *what);
static cm2_status_t perform_access(fe_funnel_t *funnel,
		    const fe_access_t *access, access_mode_t mode,
		    fe_reply_t *reply);
static cm2_status_t post_write(fe_funnel_t *funnel,
		    const fe_access_t *access, fe_reply_t *reply);
static void	preset_stop(fe_stop_t *stop);
static bool	read_delivery_state(fe_funnel_t *funnel, uint64_t stamp_ns,
		    uint8_t *irq_levels, uint32_t *credit, fe_stop_t *stop);
static void	record_bytes(fe_funnel_t *funnel, const uint8_t *bytes,
		    size_t length);
static void	record_one(fe_funnel_t *funnel, const fe_record_t *record);
static void	record_two(fe_funnel_t *funnel, const fe_record_t *first,
		    const fe_record_t *second);
static bool	selects_image(const fe_funnel_t *funnel, fe_end_t why);
static void	set_stop(fe_stop_t *stop, uint32_t code, cm2_status_t status,
		    const char *message);
static cm2_status_t take_access(fe_funnel_t *funnel,
		    const fe_access_t *access, access_mode_t mode,
		    fe_reply_t *reply);
static bool	take_credit(fe_funnel_t *funnel, const fe_access_t *access,
		    cm2_error_t *why);
static bool	write_all(int fd, const uint8_t *bytes, size_t length);
static void	digest_sink(void *self, const uint8_t *bytes, size_t length);

cm2_status_t
fe_funnel_create(const fe_port_t *port, fe_funnel_t **funnelp,
    cm2_error_t *error)
{
	const fe_port_ops_t *ops = port->ops;
	fe_funnel_t *funnel;

	*funnelp = NULL;
	if (ops == NULL || ops->advance == NULL || ops->cycle == NULL ||
	    ops->acknowledge == NULL || ops->bus_reset == NULL ||
	    ops->post == NULL || ops->irq_levels == NULL ||
	    ops->credit == NULL || ops->charge_trace == NULL ||
	    ops->record_image_selection == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "front-end port: an operation is missing"));
	if (port->units < 1 || port->units > FE_MAX_UNITS)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "front-end port: %u units, not 1 to %u", port->units,
		    FE_MAX_UNITS));
	if (port->disconnected.count > FE_IMAGE_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "front-end port: %u image entries, more than %u",
		    port->disconnected.count, FE_IMAGE_MAX));
	if (port->posting.first >= FE_UNIT_BYTES ||
	    port->posting.size > FE_UNIT_BYTES - port->posting.first)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "front-end port: posting range outside a unit's block"));
	if (port->reach_ns > FE_TIME_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "front-end port: a reach above 2^63 - 1 ns"));

	funnel = calloc(1, sizeof(*funnel));
	if (funnel == NULL)
		return (cm2_error_set(error, CM2_ERR_NOMEM,
		    "out of memory for the front-end funnel"));
	funnel->port = *port;
	funnel->record_fd = -1;
	*funnelp = funnel;
	return (CM2_OK);
}

void
fe_funnel_free(fe_funnel_t *funnel)
{
	if (funnel == NULL)
		return;
	if (funnel->record_fd >= 0)
		(void)close(funnel->record_fd);
	free(funnel);
}

cm2_status_t
fe_record_start(fe_funnel_t *funnel, int fd, const fe_record_ident_t *ident,
    cm2_error_t *error)
{
	cm2_status_t status;

	if (stream_begun(funnel) || funnel->record_fd >= 0) {
		(void)close(fd);
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a recording starts once, before the stream begins"));
	}
	status = fe_record_ident_check(ident, error);
	if (status != CM2_OK) {
		(void)close(fd);
		return (status);
	}
	funnel->record_ident = *ident;
	funnel->record_fd = fd;
	return (CM2_OK);
}

cm2_status_t
fe_begin(fe_funnel_t *funnel, const fe_stream_t *stream, fe_reply_t *initial,
    cm2_error_t *error)
{
	fe_record_header_t header;
	uint8_t bytes[FE_RECORD_HEADER_BYTES];
	fe_stop_t stop;
	uint32_t credit;
	uint8_t irq_levels;

	if (stream_begun(funnel))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the front-end stream has already begun"));
	if (funnel->phase != FUNNEL_FRESH)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "a restored stream begins with fe_begin_restored()"));
	if (fe_stream_check(stream, error) != CM2_OK)
		return (CM2_ERR_INVALID);
	funnel->stream = *stream;
	funnel->phase = FUNNEL_BEGUN;
	funnel->latest_completion_ns = stream->start_ns;
	funnel->latest_reply_ns = stream->start_ns;
	funnel->before_reply = fe_times(funnel);

	/*
	 * From here on the stream has begun, whatever happens: a run that
	 * ends now, or ended before through fe_end(), shows as a DISCONNECT
	 * state at the start.
	 */
	if (funnel->ended) {
		(void)disconnect(funnel, stream->start_ns, initial);
		return (CM2_OK);
	}

	/*
	 * The allowance admits the header and the two records kept ahead
	 * before anything is written, so the recording never outgrows it.
	 * Refused, the recording is closed empty first: END follows only an
	 * admitted header.
	 */
	if (!funnel->port.ops->charge_trace(funnel->port.machine,
	    FE_RECORD_HEADER_BYTES + 2 * FE_RECORD_BYTES)) {
		funnel_stop(&stop, FE_STOP_TRACE_ALLOWANCE, CM2_ERR_BUDGET,
		    "the trace allowance cannot hold the recording's header");
		if (funnel->record_fd >= 0)
			abandon_recording(funnel, &stop.error);
		(void)end_in_stop(funnel, stream->start_ns, &stop, initial);
		return (CM2_OK);
	}

	if (funnel->record_fd >= 0) {
		header.ident = funnel->record_ident;
		header.stream = *stream;
		/* A stream fe_begin() begins starts at power-up. */
		bzero(header.start_snapshot, sizeof(header.start_snapshot));
		fe_record_header_encode(&header, bytes);
		record_bytes(funnel, bytes, sizeof(bytes));
		if (funnel->ended) {
			(void)disconnect(funnel, stream->start_ns, initial);
			return (CM2_OK);
		}
	}
	/* The state at the start is the machine's once it has run there. */
	preset_stop(&stop);
	if (!funnel->port.ops->advance(funnel->port.machine, stream->start_ns,
	    &stop)) {
		(void)end_in_stop(funnel, stream->start_ns, &stop, initial);
		return (CM2_OK);
	}
	if (!read_delivery_state(funnel, stream->start_ns, &irq_levels,
	    &credit, &stop)) {
		(void)end_in_stop(funnel, stream->start_ns, &stop, initial);
		return (CM2_OK);
	}
	funnel->credit_left = credit;

	bzero(initial, sizeof(*initial));
	initial->completion_ns = stream->start_ns;
	initial->status = FE_OK;
	initial->irq_levels = irq_levels;
	initial->credit = credit;
	return (CM2_OK);
}

cm2_status_t
fe_access(fe_funnel_t *funnel, const fe_access_t *access, fe_reply_t *reply)
{
	return (take_access(funnel, access, access->posted ? MODE_POSTED :
	    MODE_SYNCHRONOUS, reply));
}

cm2_status_t
fe_access_standing_in(fe_funnel_t *funnel, const fe_access_t *posted,
    fe_reply_t *reply)
{
	if (posted->kind != FE_WRITE || !posted->posted)
		cm2_fatal("a stand-in for an access that was not posted");
	return (take_access(funnel, posted, MODE_STANDING_IN, reply));
}

/* The stages of fe_access() (top of this file), for an access in mode. */
static cm2_status_t
take_access(fe_funnel_t *funnel, const fe_access_t *access,
    access_mode_t mode, fe_reply_t *reply)
{
	fe_record_t record = { .type = FE_RECORD_ACCESS, .u.access = *access };
	cm2_error_t why;
	fe_stop_t stop;

	if (!stream_begun(funnel))
		cm2_fatal("fe_access called before fe_begin");
	if (funnel->ended)
		return (answer_ended(funnel, access, reply));

	cm2_error_clear(&why);
	if (fe_access_check(access, funnel->port.units, &why) != CM2_OK)
		return (end_in_breach(funnel, access->stamp_ns, &why, reply));
	if (!check_stamp(funnel, access->stamp_ns, &why))
		return (end_in_breach(funnel, access->stamp_ns, &why, reply));
	if (mode != MODE_SYNCHRONOUS && !take_credit(funnel, access, &why))
		return (end_in_breach(funnel, access->stamp_ns, &why, reply));

	if (!charge_records(funnel, mode == MODE_SYNCHRONOUS ? 2 : 1)) {
		funnel_stop(&stop, FE_STOP_TRACE_ALLOWANCE, CM2_ERR_BUDGET,
		    "the trace allowance is exhausted at %llu ns",
		    (unsigned long long)access->stamp_ns);
		return (end_in_stop_after(funnel, &record, access->stamp_ns,
		    &stop, reply));
	}
	preset_stop(&stop);
	if (!funnel->port.ops->advance(funnel->port.machine, access->stamp_ns,
	    &stop))
		return (end_in_stop_after(funnel, &record, access->stamp_ns,
		    &stop, reply));

	if (mode == MODE_POSTED)
		return (post_write(funnel, access, reply));
	return (perform_access(funnel, access, mode, reply));
}

cm2_status_t
fe_yield(fe_funnel_t *funnel, uint64_t stamp_ns, bool pausable, bool pause,
    fe_reply_t *reply)
{
	fe_record_t yield_record, reply_record;
	uint8_t irq_levels;
	uint32_t credit;
	cm2_error_t why;
	fe_stop_t stop;

	if (!stream_begun(funnel))
		cm2_fatal("fe_yield called before fe_begin");
	if (funnel->ended)
		return (disconnect(funnel, stamp_ns, reply));

	cm2_error_clear(&why);
	if (!check_yield_stamp(funnel, stamp_ns, &why))
		return (end_in_breach(funnel, stamp_ns, &why, reply));

	yield_record = (fe_record_t){ .type = FE_RECORD_YIELD,
	    .u.yield = { .stamp_ns = stamp_ns, .pause = pause,
	    .pausable = pausable } };
	if (!charge_records(funnel, 2)) {
		funnel_stop(&stop, FE_STOP_TRACE_ALLOWANCE, CM2_ERR_BUDGET,
		    "the trace allowance is exhausted at %llu ns",
		    (unsigned long long)stamp_ns);
		return (end_in_stop_after(funnel, &yield_record, stamp_ns,
		    &stop, reply));
	}
	preset_stop(&stop);
	if (!funnel->port.ops->advance(funnel->port.machine, stamp_ns, &stop))
		return (end_in_stop_after(funnel, &yield_record, stamp_ns,
		    &stop, reply));
	if (!read_delivery_state(funnel, stamp_ns, &irq_levels, &credit,
	    &stop))
		return (end_in_stop_after(funnel, &yield_record, stamp_ns,
		    &stop, reply));

	/* A pause asked for where the front end cannot stop has no effect. */
	bzero(reply, sizeof(*reply));
	reply->completion_ns = stamp_ns;
	reply->status = FE_OK;
	reply->irq_levels = irq_levels;
	reply->credit = credit;
	reply->pause = pausable && pause;

	reply_record = (fe_record_t){ .type = FE_RECORD_REPLY,
	    .u.reply = *reply };
	record_two(funnel, &yield_record, &reply_record);
	if (funnel->ended)
		return (disconnect(funnel, stamp_ns, reply));
	note_delivery(funnel, stamp_ns, credit);
	return (CM2_OK);
}

void
fe_end(fe_funnel_t *funnel, fe_end_t why, uint64_t time_ns)
{
	cm2_error_t cause;
	const char *message;

	switch (why) {
	case FE_END_EXIT:
		message = "the front end exited";
		break;
	case FE_END_STOP:
		cm2_fatal("fe_end with reason stop: only the machine stops");
	case FE_END_PROTOCOL_ERROR:
		message = "the front end broke the protocol";
		break;
	case FE_END_DETACHED:
		message = "the front end rejected a reply and detached";
		break;
	case FE_END_INTERRUPTED:
		message = "ended through the control channel";
		break;
	case FE_END_LOST:
		message = "the channel to the front end ended without a "
		    "goodbye";
		break;
	default:
		cm2_fatal("fe_end with reason %d", (int)why);
	}
	if (stream_begun(funnel) && !funnel->ended &&
	    !fe_end_time_valid(funnel, why, time_ns))
		cm2_fatal("fe_end: an end of reason %s at %llu ns, outside the "
		    "times that end can have", fe_end_name(why),
		    (unsigned long long)time_ns);
	cm2_error_clear(&cause);
	cm2_error_set(&cause, end_status(why), "%s", message);
	end_funnel_run(funnel, why, 0, time_ns, &cause);
}

bool
fe_end_time_valid(const fe_funnel_t *funnel, fe_end_t why, uint64_t time_ns)
{
	switch (why) {
	case FE_END_EXIT:
		return (fe_time_in_bounds(funnel, time_ns));
	case FE_END_DETACHED:
		return (fe_time_within(&funnel->before_reply,
		    funnel->stream.quantum_ns, time_ns));
	case FE_END_INTERRUPTED:
	case FE_END_LOST:
		return (time_ns == funnel->latest_completion_ns);
	case FE_END_PROTOCOL_ERROR:
		return (time_ns <= FE_TIME_MAX);
	case FE_END_STOP:
		break;
	}
	return (false);
}

const fe_end_info_t *
fe_ended(const fe_funnel_t *funnel)
{
	return (funnel->ended ? &funnel->end : NULL);
}

uint64_t
fe_last_completion(const fe_funnel_t *funnel)
{
	return (funnel->latest_completion_ns);
}

uint64_t
fe_last_reply(const fe_funnel_t *funnel)
{
	return (funnel->latest_reply_ns);
}

uint32_t
fe_credit(const fe_funnel_t *funnel)
{
	return (funnel->credit_left);
}

uint8_t
fe_units(const fe_funnel_t *funnel)
{
	return (funnel->port.units);
}

const fe_image_t *
fe_disconnected_image(const fe_funnel_t *funnel)
{
	return (&funnel->port.disconnected);
}

fe_posting_range_t
fe_posting_range(const fe_funnel_t *funnel)
{
	return (funnel->port.posting);
}

fe_times_t
fe_times(const fe_funnel_t *funnel)
{
	return ((fe_times_t){
	    .last_completion_ns = funnel->latest_completion_ns,
	    .last_reply_ns = funnel->latest_reply_ns });
}

bool
fe_time_within(const fe_times_t *times, uint64_t quantum_ns, uint64_t time_ns)
{
	if (time_ns < times->last_completion_ns)
		return (false);
	if (quantum_ns == 0)
		return (true);
	/*
	 * The last completion is never before the last reply, so time_ns -
	 * last_reply_ns cannot wrap.
	 */
	return (time_ns - times->last_reply_ns <= quantum_ns);
}

bool
fe_time_in_bounds(const fe_funnel_t *funnel, uint64_t time_ns)
{
	fe_times_t now = fe_times(funnel);

	return (fe_time_within(&now, funnel->stream.quantum_ns, time_ns));
}

const char *
fe_end_name(fe_end_t why)
{
	switch (why) {
	case FE_END_EXIT:
		return ("exit");
	case FE_END_STOP:
		return ("stop");
	case FE_END_PROTOCOL_ERROR:
		return ("protocol-error");
	case FE_END_DETACHED:
		return ("detached");
	case FE_END_INTERRUPTED:
		return ("interrupted");
	case FE_END_LOST:
		return ("lost");
	}
	return ("unknown");
}

const char *
fe_kind_name(fe_kind_t kind)
{
	switch (kind) {
	case FE_READ:
		return ("READ");
	case FE_WRITE:
		return ("WRITE");
	case FE_IACK:
		return ("IACK");
	case FE_RESET:
		return ("RESET");
	}
	return ("unknown");
}

const char *
fe_status_name(fe_status_t status)
{
	switch (status) {
	case FE_OK:
		return ("OK");
	case FE_BERR:
		return ("BERR");
	case FE_TIMEOUT:
		return ("TIMEOUT");
	case FE_PASS:
		return ("PASS");
	case FE_DISCONNECT:
		return ("DISCONNECT");
	}
	return ("unknown");
}

cm2_status_t
fe_stream_check(const fe_stream_t *stream, cm2_error_t *error)
{
	if (stream->route != FE_ROUTE_FULL_SYSTEM &&
	    stream->route != FE_ROUTE_USER_MODE &&
	    stream->route != FE_ROUTE_NATIVE_API)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "stream: route %d is not 1, 2 or 3", (int)stream->route));
	if (stream->start_ns > FE_TIME_MAX ||
	    stream->quantum_ns > FE_TIME_MAX ||
	    stream->bus_timeout_ns > FE_TIME_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "stream: a time is above 2^63 - 1 ns"));
	return (CM2_OK);
}

cm2_status_t
fe_access_check(const fe_access_t *access, uint8_t units, cm2_error_t *error)
{
	const char *kind = fe_kind_name(access->kind);
	uint8_t width = access->width;

	switch (access->kind) {
	case FE_READ:
	case FE_WRITE:
		if (width != 1 && width != 2 && width != 4)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "%s: width %u is not 1, 2 or 4", kind, width));
		if (access->unit >= units)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "%s: unit %u is not below %u", kind,
			    access->unit, units));
		if (access->offset >= FE_UNIT_BYTES ||
		    access->offset % width != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "%s: offset 0x%x is not a %u-byte aligned offset "
			    "in a unit's block", kind, access->offset, width));
		if (access->level != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "%s: level %u is not 0", kind, access->level));
		if (access->kind == FE_READ && access->data != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "READ: data 0x%x is not 0", access->data));
		if (width < 4 && (access->data >> (8 * width)) != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "WRITE: data 0x%x is wider than %u bytes",
			    access->data, width));
		if (access->kind == FE_READ && access->posted)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "READ: posted is set"));
		return (CM2_OK);
	case FE_IACK:
	case FE_RESET:
		if (width != (access->kind == FE_IACK ? 1 : 0))
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "%s: width %u is not %u", kind, width,
			    access->kind == FE_IACK ? 1 : 0));
		if (access->kind == FE_IACK &&
		    (access->level < 1 || access->level > 7))
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "IACK: level %u is not 1 to 7", access->level));
		if (access->kind == FE_RESET && access->level != 0)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "RESET: level %u is not 0", access->level));
		if (access->unit != 0 || access->offset != 0 ||
		    access->data != 0 || access->posted)
			return (cm2_error_set(error, CM2_ERR_INVALID,
			    "%s: unit, offset, data and posted must be zero",
			    kind));
		return (CM2_OK);
	}
	return (cm2_error_set(error, CM2_ERR_INVALID,
	    "access: kind %d is not 1 to 4", (int)access->kind));
}

/*
 * After the end every call is answered DISCONNECT. A posted write still
 * uses up the credit the front end last received: it could not know of
 * the end, but it may post no more than that. The session closes the
 * channel on a posted write that finds no credit left.
 */
static cm2_status_t
answer_ended(fe_funnel_t *funnel, const fe_access_t *access,
    fe_reply_t *reply)
{
	if (access->posted && funnel->credit_left > 0)
		funnel->credit_left--;
	return (disconnect(funnel, access->stamp_ns, reply));
}

static cm2_status_t
disconnect(const fe_funnel_t *funnel, uint64_t stamp_ns, fe_reply_t *reply)
{
	bzero(reply, sizeof(*reply));
	reply->completion_ns = stamp_ns;
	reply->status = FE_DISCONNECT;
	return (funnel->end.error.status);
}

/*
 * The stream's time rules for an access: not before the last completion,
 * not more than one quantum after the last reply, and within the time
 * bound (keeps_time_bound()).
 */
static bool
check_stamp(const fe_funnel_t *funnel, uint64_t stamp_ns, cm2_error_t *why)
{
	const fe_stream_t *stream = &funnel->stream;

	if (stamp_ns < funnel->latest_completion_ns) {
		cm2_error_set(why, CM2_ERR_INVALID,
		    "stamp %llu ns is before the last completion at %llu ns",
		    (unsigned long long)stamp_ns,
		    (unsigned long long)funnel->latest_completion_ns);
		return (false);
	}
	if (!fe_time_in_bounds(funnel, stamp_ns)) {
		cm2_error_set(why, CM2_ERR_INVALID,
		    "stamp %llu ns is more than one quantum (%llu ns) after "
		    "the last reply at %llu ns", (unsigned long long)stamp_ns,
		    (unsigned long long)stream->quantum_ns,
		    (unsigned long long)funnel->latest_reply_ns);
		return (false);
	}
	if (!keeps_time_bound(funnel, stamp_ns)) {
		cm2_error_set(why, CM2_ERR_INVALID,
		    "stamp %llu ns leaves no room for the quantum and the bus "
		    "timer, or the machine's reach, below 2^63 ns",
		    (unsigned long long)stamp_ns);
		return (false);
	}
	return (true);
}

/*
 * The time bound: the stamp of an access or a yield plus the larger of the
 * quantum plus the bus timeout, and the machine's reach, is at most
 * FE_TIME_MAX. So the bus timer's deadline, the next yield's time after
 * the latest completion, and every time the machine derives from the stamp
 * are times the front end can represent and the cost model admits. A
 * stream without a quantum counts it as 0. The quantum, the bus timeout
 * and the reach are each at most FE_TIME_MAX (fe_stream_check(),
 * fe_funnel_create()), so their sum cannot wrap 64 bits; it can pass
 * FE_TIME_MAX, and then no stamp keeps the bound.
 */
static bool
keeps_time_bound(const fe_funnel_t *funnel, uint64_t stamp_ns)
{
	uint64_t room_ns;

	room_ns = funnel->stream.quantum_ns + funnel->stream.bus_timeout_ns;
	if (funnel->port.reach_ns > room_ns)
		room_ns = funnel->port.reach_ns;
	if (room_ns > FE_TIME_MAX)
		return (false);
	return (stamp_ns <= FE_TIME_MAX - room_ns);
}

/*
 * The stream's time rules for a yield: exactly one quantum after the last
 * reply or, in a stream with no quantum rule (the native API), at or
 * after it; and, like every stamp, not before the last completion and
 * within the time bound.
 */
static bool
check_yield_stamp(const fe_funnel_t *funnel, uint64_t stamp_ns,
    cm2_error_t *why)
{
	uint64_t quantum_ns = funnel->stream.quantum_ns;

	if (quantum_ns == 0 && stamp_ns < funnel->latest_reply_ns) {
		cm2_error_set(why, CM2_ERR_INVALID,
		    "yield at %llu ns is before the last reply at %llu ns",
		    (unsigned long long)stamp_ns,
		    (unsigned long long)funnel->latest_reply_ns);
		return (false);
	}
	if (quantum_ns != 0 &&
	    stamp_ns != funnel->latest_reply_ns + quantum_ns) {
		cm2_error_set(why, CM2_ERR_INVALID,
		    "yield at %llu ns is not one quantum (%llu ns) after the "
		    "last reply at %llu ns", (unsigned long long)stamp_ns,
		    (unsigned long long)quantum_ns,
		    (unsigned long long)funnel->latest_reply_ns);
		return (false);
	}
	if (stamp_ns < funnel->latest_completion_ns) {
		cm2_error_set(why, CM2_ERR_INVALID,
		    "yield at %llu ns is before the last completion at %llu ns",
		    (unsigned long long)stamp_ns,
		    (unsigned long long)funnel->latest_completion_ns);
		return (false);
	}
	if (!keeps_time_bound(funnel, stamp_ns)) {
		cm2_error_set(why, CM2_ERR_INVALID,
		    "yield at %llu ns leaves no room for the quantum and the "
		    "bus timer, or the machine's reach, below 2^63 ns",
		    (unsigned long long)stamp_ns);
		return (false);
	}
	return (true);
}

/*
 * A posted write must be allowed, a 4-byte write (narrow cycles do not
 * post), in the posting range and within credit.
 */
static bool
take_credit(fe_funnel_t *funnel, const fe_access_t *access, cm2_error_t *why)
{
	fe_posting_range_t range = funnel->port.posting;
	uint32_t into_range;

	if (!funnel->stream.posting) {
		cm2_error_set(why, CM2_ERR_INVALID,
		    "a posted write in a stream without posting");
		return (false);
	}
	if (access->width != 4) {
		cm2_error_set(why, CM2_ERR_INVALID,
		    "a posted write of %u bytes; only 4-byte writes post",
		    access->width);
		return (false);
	}
	into_range = access->offset - range.first;
	if (access->offset < range.first || into_range >= range.size ||
	    access->width > range.size - into_range) {
		cm2_error_set(why, CM2_ERR_INVALID,
		    "a posted write to unit %u offset 0x%x, outside the "
		    "registers that may be posted", access->unit,
		    access->offset);
		return (false);
	}
	if (funnel->credit_left == 0) {
		cm2_error_set(why, CM2_ERR_INVALID,
		    "a posted write beyond the credit granted");
		return (false);
	}
	funnel->credit_left--;
	return (true);
}

static bool
charge_records(fe_funnel_t *funnel, unsigned int count)
{
	return (funnel->port.ops->charge_trace(funnel->port.machine,
	    (uint64_t)count * FE_RECORD_BYTES));
}

/*
 * Stage 7 of fe_access() (see the top of this file): a posted write is
 * applied at its stamp only if the machine accepts it there as a
 * synchronous write would complete: at once, with nothing but its
 * ordinary effects. Otherwise the run ends in the stop that names
 * posting, and a rerun with posting off shows what the synchronous write
 * would have done. The write completes at its stamp.
 */
static cm2_status_t
post_write(fe_funnel_t *funnel, const fe_access_t *access, fe_reply_t *reply)
{
	fe_record_t record = { .type = FE_RECORD_ACCESS, .u.access = *access };
	fe_cycle_t cycle;
	fe_stop_t stop;
	bool accepted;

	bzero(&cycle, sizeof(cycle));
	cycle.stamp_ns = access->stamp_ns;
	cycle.offset = access->offset;
	cycle.data = access->data;
	cycle.unit = access->unit;
	cycle.width = access->width;
	cycle.write = true;

	accepted = false;
	preset_stop(&stop);
	if (!funnel->port.ops->post(funnel->port.machine, &cycle, &accepted,
	    &stop))
		return (end_in_stop_after(funnel, &record, access->stamp_ns,
		    &stop, reply));
	if (!accepted) {
		funnel_stop(&stop, FE_STOP_POSTING, CM2_ERR_UNSUPPORTED,
		    "a write posted to unit %u offset 0x%x at %llu ns would "
		    "have waited or faulted if sent synchronously; run again "
		    "with posting off to see that", access->unit,
		    access->offset, (unsigned long long)access->stamp_ns);
		return (end_in_stop_after(funnel, &record, access->stamp_ns,
		    &stop, reply));
	}
	return (finish_unanswered(funnel, &record, access->stamp_ns, FE_OK,
	    reply));
}

/*
 * The end of a posted write, or of the write standing in for one: it is
 * recorded alone, as the posted write was, and moves the last completion;
 * it is no delivery point, so the last reply, the yield's time and the
 * credit stay where they were. Its reply, which no front end receives,
 * says how it completed.
 */
static cm2_status_t
finish_unanswered(fe_funnel_t *funnel, const fe_record_t *request,
    uint64_t completion_ns, fe_status_t status, fe_reply_t *reply)
{
	record_one(funnel, request);
	if (funnel->ended)
		return (disconnect(funnel, request->u.access.stamp_ns, reply));
	note_completion(funnel, completion_ns);

	bzero(reply, sizeof(*reply));
	reply->completion_ns = completion_ns;
	reply->status = status;
	reply->credit = funnel->credit_left;
	return (CM2_OK);
}

/*
 * Stages 8 to 12 of fe_access() (see the top of this file) for every
 * access but a posted write. A read or a write is one register cycle with
 * the bus timer's deadline; an acknowledge and a reset complete at their
 * stamp.
 */
static cm2_status_t
perform_access(fe_funnel_t *funnel, const fe_access_t *access,
    access_mode_t mode, fe_reply_t *reply)
{
	fe_record_t access_record = { .type = FE_RECORD_ACCESS,
	    .u.access = *access };
	fe_record_t reply_record;
	const fe_port_ops_t *ops = funnel->port.ops;
	void *machine = funnel->port.machine;
	fe_cycle_result_t result;
	fe_iack_result_t iack;
	fe_cycle_t cycle;
	uint8_t irq_levels;
	uint32_t credit;
	fe_stop_t stop;

	bzero(&result, sizeof(result));
	result.completion_ns = access->stamp_ns;
	result.status = FE_OK;
	switch (access->kind) {
	case FE_READ:
	case FE_WRITE:
		bzero(&cycle, sizeof(cycle));
		cycle.stamp_ns = access->stamp_ns;
		cycle.has_deadline = funnel->stream.bus_timeout_ns != 0;
		cycle.deadline_ns = access->stamp_ns +
		    funnel->stream.bus_timeout_ns;
		cycle.offset = access->offset;
		cycle.data = access->data;
		cycle.unit = access->unit;
		cycle.width = access->width;
		cycle.write = access->kind == FE_WRITE;
		preset_stop(&stop);
		if (!ops->cycle(machine, &cycle, &result, &stop))
			return (end_in_stop_after(funnel, &access_record,
			    access->stamp_ns, &stop, reply));
		if (!check_cycle_result(&cycle, &result, &stop))
			return (end_in_stop_after(funnel, &access_record,
			    access->stamp_ns, &stop, reply));
		break;
	case FE_IACK:
		bzero(&iack, sizeof(iack));
		preset_stop(&stop);
		if (!ops->acknowledge(machine, access->level, access->stamp_ns,
		    &iack, &stop))
			return (end_in_stop_after(funnel, &access_record,
			    access->stamp_ns, &stop, reply));
		result.status = iack.claimed ? FE_OK : FE_PASS;
		result.data = iack.claimed ? iack.vector : 0;
		break;
	case FE_RESET:
		preset_stop(&stop);
		if (!ops->bus_reset(machine, access->stamp_ns, &stop))
			return (end_in_stop_after(funnel, &access_record,
			    access->stamp_ns, &stop, reply));
		break;
	default:
		cm2_fatal("an access of kind %d passed its check",
		    (int)access->kind);
	}

	preset_stop(&stop);
	if (result.completion_ns > access->stamp_ns &&
	    !ops->advance(machine, result.completion_ns, &stop))
		return (end_in_stop_after(funnel, &access_record,
		    access->stamp_ns, &stop, reply));
	if (mode == MODE_STANDING_IN)
		return (finish_unanswered(funnel, &access_record,
		    result.completion_ns, result.status, reply));
	if (!read_delivery_state(funnel, access->stamp_ns, &irq_levels,
	    &credit, &stop))
		return (end_in_stop_after(funnel, &access_record,
		    access->stamp_ns, &stop, reply));

	/* A write, a failed cycle and a reset return no data. */
	bzero(reply, sizeof(*reply));
	reply->completion_ns = result.completion_ns;
	reply->status = result.status;
	reply->data = access->kind != FE_WRITE && result.status == FE_OK ?
	    result.data : 0;
	reply->irq_levels = irq_levels;
	reply->credit = credit;

	reply_record = (fe_record_t){ .type = FE_RECORD_REPLY,
	    .u.reply = *reply };
	record_two(funnel, &access_record, &reply_record);
	if (funnel->ended)
		return (disconnect(funnel, access->stamp_ns, reply));
	note_delivery(funnel, result.completion_ns, credit);
	return (CM2_OK);
}

/* An access that is no delivery point completed at completion_ns. */
static void
note_completion(fe_funnel_t *funnel, uint64_t completion_ns)
{
	funnel->latest_completion_ns = completion_ns;
}

/*
 * A delivery point, a reply the front end receives, at completion_ns. It
 * moves both times and gives the front end its credit; the times it
 * replaces bound a DETACH that rejects this reply (fe_end_time_valid()).
 */
static void
note_delivery(fe_funnel_t *funnel, uint64_t completion_ns, uint32_t credit)
{
	funnel->before_reply = fe_times(funnel);
	funnel->latest_completion_ns = completion_ns;
	funnel->latest_reply_ns = completion_ns;
	funnel->credit_left = credit;
}

/*
 * A register cycle's outcome must be one a reply can carry: a status a
 * cycle can have, a completion from the stamp to the deadline (to
 * FE_TIME_MAX without a bus timer), a TIMEOUT exactly at the deadline and
 * data no wider than the cycle. Anything else is the machine breaking its
 * side of the port.
 */
static bool
check_cycle_result(const fe_cycle_t *cycle, const fe_cycle_result_t *result,
    fe_stop_t *stop)
{
	bool late, data_too_wide;

	late = result->completion_ns > FE_TIME_MAX ||
	    (cycle->has_deadline && result->completion_ns > cycle->deadline_ns);
	data_too_wide = !cycle->write && result->status == FE_OK &&
	    cycle->width < 4 && (result->data >> (8 * cycle->width)) != 0;

	if (result->status != FE_OK && result->status != FE_BERR &&
	    result->status != FE_TIMEOUT) {
		funnel_stop(stop, FE_STOP_MACHINE_CONTRACT, CM2_ERR_INTERNAL,
		    "the machine gave a register cycle status %d",
		    (int)result->status);
		return (false);
	}
	if (result->completion_ns < cycle->stamp_ns || late) {
		funnel_stop(stop, FE_STOP_MACHINE_CONTRACT, CM2_ERR_INTERNAL,
		    "the machine completed a cycle stamped %llu ns at %llu ns",
		    (unsigned long long)cycle->stamp_ns,
		    (unsigned long long)result->completion_ns);
		return (false);
	}
	if (result->status == FE_TIMEOUT && (!cycle->has_deadline ||
	    result->completion_ns != cycle->deadline_ns)) {
		funnel_stop(stop, FE_STOP_MACHINE_CONTRACT, CM2_ERR_INTERNAL,
		    "the machine timed a cycle out at %llu ns, not at the "
		    "bus timer's deadline",
		    (unsigned long long)result->completion_ns);
		return (false);
	}
	if (data_too_wide) {
		funnel_stop(stop, FE_STOP_MACHINE_CONTRACT, CM2_ERR_INTERNAL,
		    "the machine read 0x%x in a %u-byte cycle", result->data,
		    cycle->width);
		return (false);
	}
	return (true);
}

/*
 * The interrupt levels and the credit at the machine's current time, for
 * the reply of the cycle at stamp_ns. A stop collecting the levels and a
 * failure computing the credit leave *stop for the caller, which ends the
 * run at stamp_ns. With posting off the credit is zero and the machine is
 * not asked for it.
 */
static bool
read_delivery_state(fe_funnel_t *funnel, uint64_t stamp_ns,
    uint8_t *irq_levels, uint32_t *credit, fe_stop_t *stop)
{
	const fe_port_ops_t *ops = funnel->port.ops;

	*irq_levels = 0;
	*credit = 0;

	/* The levels, then what the machine returned for them. */
	preset_stop(stop);
	if (!ops->irq_levels(funnel->port.machine, stamp_ns, irq_levels, stop))
		return (false);
	if ((*irq_levels & ~FE_IRQ_LEVEL_MASK) != 0) {
		funnel_stop(stop, FE_STOP_MACHINE_CONTRACT, CM2_ERR_INTERNAL,
		    "the machine requested interrupt levels 0x%02x",
		    *irq_levels);
		return (false);
	}

	/* The credit, then what the machine returned for it. */
	if (!funnel->stream.posting)
		return (true);
	preset_stop(stop);
	if (!ops->credit(funnel->port.machine, credit, stop))
		return (false);
	if (*credit > FE_CREDIT_MAX) {
		funnel_stop(stop, FE_STOP_MACHINE_CONTRACT, CM2_ERR_INTERNAL,
		    "the machine granted a credit of %u", *credit);
		return (false);
	}
	return (true);
}

static cm2_status_t
end_in_breach(fe_funnel_t *funnel, uint64_t stamp_ns, const cm2_error_t *why,
    fe_reply_t *reply)
{
	end_funnel_run(funnel, FE_END_PROTOCOL_ERROR, 0, stamp_ns, why);
	return (disconnect(funnel, stamp_ns, reply));
}

/*
 * A modeled stop. One the machine reported with no error status breaks
 * its side of the port, and ends the run as that instead.
 */
static cm2_status_t
end_in_stop(fe_funnel_t *funnel, uint64_t stamp_ns, const fe_stop_t *stop,
    fe_reply_t *reply)
{
	fe_stop_t contract;

	if (stop->error.status == CM2_OK) {
		funnel_stop(&contract, FE_STOP_MACHINE_CONTRACT,
		    CM2_ERR_INTERNAL, "the machine reported stop code %u with "
		    "no error", stop->code);
		stop = &contract;
	}
	end_funnel_run(funnel, FE_END_STOP, stop->code, stamp_ns,
	    &stop->error);
	return (disconnect(funnel, stamp_ns, reply));
}

/*
 * A modeled stop at an access or a yield that passed the contract's
 * checks (at the trace allowance, in an advance, in a cycle, collecting
 * the interrupt levels or failing to compute the credit): its record
 * comes first, so replay makes the same request and stops at the same
 * point, then END.
 */
static cm2_status_t
end_in_stop_after(fe_funnel_t *funnel, const fe_record_t *request,
    uint64_t stamp_ns, const fe_stop_t *stop, fe_reply_t *reply)
{
	record_one(funnel, request);
	return (end_in_stop(funnel, stamp_ns, stop, reply));
}

/*
 * Before each port call that can stop: a machine that returns false
 * without saying why leaves this, and the run ends as the machine breaking
 * the port rather than on whatever the stop held before. It runs before
 * every access's port calls, so its message is a fixed text, copied in
 * without a format of its own.
 */
static void
preset_stop(fe_stop_t *stop)
{
	set_stop(stop, FE_STOP_MACHINE_CONTRACT, CM2_ERR_INTERNAL,
	    "the machine stopped without saying why");
}

static void
funnel_stop(fe_stop_t *stop, uint32_t code, cm2_status_t status,
    const char *format, ...)
{
	char message[CM2_ERROR_MESSAGE_MAX];
	va_list arguments;

	va_start(arguments, format);
	(void)vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);
	set_stop(stop, code, status, message);
}

/* The one writer of a stop: every member, from a message already made. */
static void
set_stop(fe_stop_t *stop, uint32_t code, cm2_status_t status,
    const char *message)
{
	cm2_error_clear(&stop->error);
	(void)cm2_error_set(&stop->error, status, "%s", message);
	stop->code = code;
}

/*
 * The one place a run ends, in three steps:
 *  1. fix the end. The first end found is the run's end; a later one
 *     changes nothing (a recording write that fails while a stop's
 *     access is being recorded, for one). Later calls answer DISCONNECT
 *     because ended is set;
 *  2. if the front end answers from the disconnected image from now on
 *     (selects_image()), note that in the machine's record, which is
 *     still open, also after a modeled stop;
 *  3. write END into the recording, if one is being written, which is
 *     then complete and closed. A run that ends before its stream began
 *     has no header to follow, so its recording is closed empty. If END
 *     cannot be written, or the recording closed, the end stays the
 *     run's and the failure is noted beside it.
 */
static void
end_funnel_run(fe_funnel_t *funnel, fe_end_t why, uint32_t stop_code,
    uint64_t time_ns, const cm2_error_t *cause)
{
	fe_record_t end_record;
	uint8_t bytes[FE_RECORD_BYTES];

	if (funnel->ended)
		return;
	funnel->ended = true;
	funnel->end.why = why;
	funnel->end.stop_code = why == FE_END_STOP ? stop_code : 0;
	funnel->end.time_ns = time_ns;
	funnel->end.records = funnel->records;
	cm2_error_clear(&funnel->end.error);
	cm2_error_set(&funnel->end.error, why == FE_END_STOP ?
	    cause->status : end_status(why), "%s", cause->message);

	if (selects_image(funnel, why))
		funnel->port.ops->record_image_selection(funnel->port.machine);

	if (funnel->record_fd < 0)
		return;
	if (stream_begun(funnel)) {
		end_record = (fe_record_t){ .type = FE_RECORD_END, .u.end = {
		    .why = why, .stop_code = funnel->end.stop_code,
		    .records = funnel->records, .time_ns = time_ns } };
		fe_record_encode(&end_record, bytes);
		if (!write_all(funnel->record_fd, bytes, sizeof(bytes)))
			note_recording_failure(funnel, errno,
			    "END could not be written to the recording");
	}
	close_recording(funnel);
}

/*
 * Whether the run's end selects the disconnected image. A full-system
 * front end that outlives the run answers from it, and any end but the
 * front end's exit may leave it running, so every other end selects it,
 * also when no read follows (a lost channel whose QEMU has died, say).
 * Other routes serve no image, and a run that ends before its stream began
 * has no route. The stream and the reason decide it, so no end path has to
 * remember it, and replay, whose run ends through end_funnel_run() too, on
 * a stream with the recorded route, leaves the same machine record.
 */
static bool
selects_image(const fe_funnel_t *funnel, fe_end_t why)
{
	return (stream_begun(funnel) &&
	    funnel->stream.route == FE_ROUTE_FULL_SYSTEM && why != FE_END_EXIT);
}

/*
 * Close a recording before anything was written to it, so it stays
 * empty, and say why in the end's recording status: with no header it
 * cannot be replayed.
 */
static void
abandon_recording(fe_funnel_t *funnel, const cm2_error_t *why)
{
	if (funnel->end.recording.status == CM2_OK)
		(void)cm2_error_set(&funnel->end.recording, why->status,
		    "the recording is empty: %s", why->message);
	close_recording(funnel);
}

static void
close_recording(fe_funnel_t *funnel)
{
	if (close(funnel->record_fd) != 0)
		note_recording_failure(funnel, errno,
		    "the recording could not be closed");
	funnel->record_fd = -1;
}

/* The recording is incomplete; the first reason found is the one kept. */
static void
note_recording_failure(fe_funnel_t *funnel, int host_errno, const char *what)
{
	if (funnel->end.recording.status == CM2_OK)
		(void)cm2_error_set_errno(&funnel->end.recording, host_errno,
		    "%s", what);
}

static cm2_status_t
end_status(fe_end_t why)
{
	switch (why) {
	case FE_END_STOP:
		return (CM2_ERR_INTERNAL);	/* a stop carries its own */
	case FE_END_PROTOCOL_ERROR:
		return (CM2_ERR_INVALID);
	case FE_END_EXIT:
	case FE_END_DETACHED:
	case FE_END_INTERRUPTED:
	case FE_END_LOST:
		return (CM2_ERR_IO);
	}
	cm2_fatal("no status for end reason %d", (int)why);
}

static void
record_one(fe_funnel_t *funnel, const fe_record_t *record)
{
	uint8_t bytes[FE_RECORD_BYTES];

	funnel->records++;
	if (funnel->record_fd < 0)
		return;
	fe_record_encode(record, bytes);
	record_bytes(funnel, bytes, sizeof(bytes));
}

/* An access or a yield and its reply, written in one piece. */
static void
record_two(fe_funnel_t *funnel, const fe_record_t *first,
    const fe_record_t *second)
{
	uint8_t bytes[2 * FE_RECORD_BYTES];

	funnel->records += 2;
	if (funnel->record_fd < 0)
		return;
	fe_record_encode(first, bytes);
	fe_record_encode(second, bytes + FE_RECORD_BYTES);
	record_bytes(funnel, bytes, sizeof(bytes));
}

/*
 * A run that cannot be recorded cannot be compared, so a failed write
 * ends it in a modeled stop. The recording is closed first, so END is not
 * attempted on it: it ends truncated after its last complete record.
 */
static void
record_bytes(fe_funnel_t *funnel, const uint8_t *bytes, size_t length)
{
	cm2_error_t cause;
	int saved_errno;

	if (write_all(funnel->record_fd, bytes, length))
		return;
	saved_errno = errno;
	note_recording_failure(funnel, saved_errno,
	    "the recording could not be written");
	close_recording(funnel);
	cm2_error_clear(&cause);
	cm2_error_set_errno(&cause, saved_errno,
	    "the recording could not be written");
	end_funnel_run(funnel, FE_END_STOP, FE_STOP_RECORDING_WRITE,
	    funnel->latest_completion_ns, &cause);
}

static bool
write_all(int fd, const uint8_t *bytes, size_t length)
{
	ssize_t written;

	while (length > 0) {
		written = write(fd, bytes, length);
		if (written < 0 && errno == EINTR)
			continue;
		if (written <= 0) {
			if (written == 0)
				errno = EIO;
			return (false);
		}
		bytes += written;
		length -= (size_t)written;
	}
	return (true);
}

cm2_status_t
fe_check_rest(const fe_funnel_t *funnel, fe_route_t route,
    cm2_error_t *error)
{
	if (!stream_begun(funnel))
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the front-end stream has not begun"));
	if (funnel->ended)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the front-end run has ended"));
	if (funnel->stream.route != route)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the front-end stream is of route %d, not %d",
		    (int)funnel->stream.route, (int)route));
	if (funnel->latest_completion_ns != funnel->latest_reply_ns)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "the front-end stream is not at a delivery point: its "
		    "last completion %" PRIu64 " ns is after its last reply %"
		    PRIu64 " ns", funnel->latest_completion_ns,
		    funnel->latest_reply_ns));
	return (CM2_OK);
}

void
fe_save(const fe_funnel_t *funnel, const cm2_schema_writer_t *out)
{
	cm2_error_t error;

	if (fe_check_rest(funnel, funnel->stream.route, &error) != CM2_OK)
		cm2_fatal("fe_save: %s", error.message);
	fe_funnel_encode(funnel, NULL, out);
}

size_t
fe_saved_max_bytes(void)
{
	return (fe_funnel_max_bytes(NULL));
}

void
fe_saved_layout(const cm2_schema_writer_t *out)
{
	fe_funnel_layout(out);
}

bool
fe_differs(const fe_funnel_t *a, const fe_funnel_t *b, uint32_t set)
{
	return (fe_funnel_differs(a, b, NULL, set, NULL));
}

uint64_t
fe_state_digest(const fe_funnel_t *funnel)
{
	uint64_t digest = CM2_DIGEST_BASIS;
	cm2_schema_writer_t writer = { digest_sink, &digest };

	fe_funnel_encode(funnel, NULL, &writer);
	return (digest);
}

/*
 * The restore parses into a copy of the funnel, which the set hooks
 * write, checks the copy and only then assigns it, so a refusal leaves
 * the funnel as it was.
 */
cm2_status_t
fe_restore_state(fe_funnel_t *funnel, fe_route_t route,
    const uint8_t *bytes, size_t length, cm2_error_t *error)
{
	cm2_schema_reader_t reader = { bytes, length, 0 };
	size_t longest = fe_saved_max_bytes();
	fe_funnel_t restored;
	cm2_status_t status;

	if (funnel->phase != FUNNEL_FRESH)
		return (cm2_error_set(error, CM2_ERR_INVALID, "a restore fills "
		    "a funnel whose stream has not begun, once"));
	if (length > longest)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fe_funnel: a "
		    "saved form of %zu bytes, above its longest, %zu", length,
		    longest));
	restored = *funnel;
	status = fe_funnel_parse(&restored, NULL, &reader, error);
	if (status != CM2_OK)
		return (status);
	if (reader.offset != length)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fe_funnel: %zu "
		    "bytes left over after its saved form",
		    length - reader.offset));
	status = fe_funnel_relations(&restored, NULL, error);
	if (status != CM2_OK)
		return (status);
	if (restored.latest_completion_ns != restored.latest_reply_ns)
		return (cm2_error_set(error, CM2_ERR_INVALID, "fe_funnel: "
		    "last completion %" PRIu64 " ns other than the last reply %"
		    PRIu64 " ns, which no rest point has",
		    restored.latest_completion_ns, restored.latest_reply_ns));
	restored.stream.route = route;
	status = fe_stream_check(&restored.stream, error);
	if (status != CM2_OK)
		return (status);
	restored.phase = FUNNEL_FILLED;
	restored.records = 0;
	*funnel = restored;
	return (CM2_OK);
}

/*
 * The restored state at T is the stream's start: nothing advances and no
 * reply is collected, and the trace allowance is not charged, since the
 * restored total holds what fe_begin() charged when the saved stream
 * began. A recording's header that cannot be written closes the
 * recording, so nothing follows a partial header, and leaves the stream
 * not begun.
 */
cm2_status_t
fe_begin_restored(fe_funnel_t *funnel, cm2_error_t *error)
{
	fe_record_header_t header;
	uint8_t bytes[FE_RECORD_HEADER_BYTES];
	int saved_errno;

	if (funnel->phase != FUNNEL_RESTORED)
		return (cm2_error_set(error, CM2_ERR_INVALID, "only a funnel "
		    "a finished restore filled, whose stream has not begun, "
		    "begins from a snapshot"));
	if (funnel->record_fd >= 0 && !funnel->ended) {
		header.ident = funnel->record_ident;
		header.stream = funnel->stream;
		bcopy(funnel->restored_snapshot.bytes, header.start_snapshot,
		    sizeof(header.start_snapshot));
		fe_record_header_encode(&header, bytes);
		if (!write_all(funnel->record_fd, bytes, sizeof(bytes))) {
			saved_errno = errno;
			(void)close(funnel->record_fd);
			funnel->record_fd = -1;
			return (cm2_error_set_errno(error, saved_errno,
			    "the recording's header could not be written"));
		}
	}
	funnel->phase = FUNNEL_BEGUN;
	return (CM2_OK);
}

void
fe_restore_finish(fe_funnel_t *funnel, const cm2_sha256_digest_t *snapshot)
{
	static const char *const unfinishable[] = {
		[FUNNEL_FRESH] = "no restore has filled the funnel",
		[FUNNEL_RESTORED] = "the restore has already finished",
		[FUNNEL_BEGUN] = "the funnel's stream has begun",
	};

	if (funnel->phase != FUNNEL_FILLED)
		cm2_fatal("fe_restore_finish: %s", unfinishable[funnel->phase]);
	funnel->restored_snapshot = *snapshot;
	funnel->phase = FUNNEL_RESTORED;
}

bool
fe_restored_stream(const fe_funnel_t *funnel, fe_stream_t *stream,
    cm2_sha256_digest_t *snapshot)
{
	if (funnel->phase != FUNNEL_RESTORED)
		return (false);
	*stream = funnel->stream;
	*snapshot = funnel->restored_snapshot;
	return (true);
}

const char *
fe_route_key(fe_route_t route)
{
	switch (route) {
	case FE_ROUTE_FULL_SYSTEM:
		return ("full-system");
	case FE_ROUTE_USER_MODE:
		return ("user-mode");
	case FE_ROUTE_NATIVE_API:
		return ("native-api");
	}
	cm2_fatal("fe_route_key: route %d", (int)route);
}

/* The state digest's sink: FNV-1a over the saved form. */
static void
digest_sink(void *self, const uint8_t *bytes, size_t length)
{
	uint64_t *digest = self;

	*digest = cm2_digest_bytes(*digest, bytes, length);
}

/*
 * The times in the funnel's order, which every run keeps (note_delivery()
 * and the stamp checks): the start, then the two times before the
 * latest delivery point, then the two after it, each no earlier than the
 * one before; and a credit only while posting is allowed.
 */
static cm2_status_t
fe_funnel_relations_hook(const fe_funnel_t *state,
    const cm2_config_t *context CM2_UNUSED, cm2_error_t *error)
{
	const struct {
		const char	*name;
		uint64_t	 value;
	} times[] = {
		{ "start_ns", state->stream.start_ns },
		{ "before_reply_ns", state->before_reply.last_reply_ns },
		{ "before_completion_ns",
		    state->before_reply.last_completion_ns },
		{ "last_reply_ns", state->latest_reply_ns },
		{ "last_completion_ns", state->latest_completion_ns },
	};
	char why[CM2_ERROR_MESSAGE_MAX];

	for (size_t i = 1; i < CM2_NITEMS(times); i++) {
		if (times[i].value < times[i - 1].value) {
			(void)snprintf(why, sizeof(why), "before %s, 0x%"
			    PRIx64, times[i - 1].name, times[i - 1].value);
			return (cm2_schema_refuse(error, times[i].name,
			    CM2_SCHEMA_SCALAR, times[i].value, why));
		}
	}
	if (!state->stream.posting && state->credit_left > 0)
		return (cm2_schema_refuse(error, "credit", CM2_SCHEMA_SCALAR,
		    state->credit_left, "above 0 while posting is false"));
	return (CM2_OK);
}

/* The access hooks of the saved fields, each over its member. */

static void
fe_funnel_get_start_ns(const fe_funnel_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = state->stream.start_ns;
}

static void
fe_funnel_set_start_ns(fe_funnel_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	state->stream.start_ns = *element;
}

static void
fe_funnel_get_quantum_ns(const fe_funnel_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = state->stream.quantum_ns;
}

static void
fe_funnel_set_quantum_ns(fe_funnel_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	state->stream.quantum_ns = *element;
}

static void
fe_funnel_get_bus_timeout_ns(const fe_funnel_t *state,
    uint32_t index CM2_UNUSED, uint64_t *element)
{
	*element = state->stream.bus_timeout_ns;
}

static void
fe_funnel_set_bus_timeout_ns(fe_funnel_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	state->stream.bus_timeout_ns = *element;
}

static void
fe_funnel_get_instruction_ns(const fe_funnel_t *state,
    uint32_t index CM2_UNUSED, uint64_t *element)
{
	*element = state->stream.instruction_ns;
}

static void
fe_funnel_set_instruction_ns(fe_funnel_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	state->stream.instruction_ns = (uint32_t)*element;
}

static void
fe_funnel_get_posting(const fe_funnel_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = state->stream.posting;
}

static void
fe_funnel_set_posting(fe_funnel_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	state->stream.posting = *element != 0;
}

static void
fe_funnel_get_last_completion_ns(const fe_funnel_t *state,
    uint32_t index CM2_UNUSED, uint64_t *element)
{
	*element = state->latest_completion_ns;
}

static void
fe_funnel_set_last_completion_ns(fe_funnel_t *state,
    uint32_t index CM2_UNUSED, const uint64_t *element)
{
	state->latest_completion_ns = *element;
}

static void
fe_funnel_get_last_reply_ns(const fe_funnel_t *state,
    uint32_t index CM2_UNUSED, uint64_t *element)
{
	*element = state->latest_reply_ns;
}

static void
fe_funnel_set_last_reply_ns(fe_funnel_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	state->latest_reply_ns = *element;
}

static void
fe_funnel_get_before_completion_ns(const fe_funnel_t *state,
    uint32_t index CM2_UNUSED, uint64_t *element)
{
	*element = state->before_reply.last_completion_ns;
}

static void
fe_funnel_set_before_completion_ns(fe_funnel_t *state,
    uint32_t index CM2_UNUSED, const uint64_t *element)
{
	state->before_reply.last_completion_ns = *element;
}

static void
fe_funnel_get_before_reply_ns(const fe_funnel_t *state,
    uint32_t index CM2_UNUSED, uint64_t *element)
{
	*element = state->before_reply.last_reply_ns;
}

static void
fe_funnel_set_before_reply_ns(fe_funnel_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	state->before_reply.last_reply_ns = *element;
}

static void
fe_funnel_get_credit(const fe_funnel_t *state, uint32_t index CM2_UNUSED,
    uint64_t *element)
{
	*element = state->credit_left;
}

static void
fe_funnel_set_credit(fe_funnel_t *state, uint32_t index CM2_UNUSED,
    const uint64_t *element)
{
	state->credit_left = (uint32_t)*element;
}

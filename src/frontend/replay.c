/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * Replay of a recording through the funnel (fe_replay(), frontend.h).
 *
 * Replay is the comparison boundary for front-end runs: the machine is a
 * deterministic function of the access stream, and the recording holds
 * every input the funnel took (each access, each yield with its pause
 * request and whether it was pausable) and, in its header, every field
 * of the stream, the route and the front end's instruction time
 * included. Feeding the
 * inputs back through fe_access() and fe_yield() into a machine built
 * from the same configuration must therefore give every recorded reply
 * again, field by field, and the same END; and since the replayed stream
 * has the recorded route, its end leaves the machine's record as the
 * recorded end did, the selection of the disconnected image included.
 *
 * The records come in groups: a synchronous ACCESS or a YIELD and then its
 * REPLY, a posted ACCESS alone, and END last. A group that ended the run
 * in a modeled stop has END where its REPLY would be. Replay reads one
 * group at a time and reports the first record at which the replayed run
 * differs from the recorded one: a reply field, a run that stops where the
 * recording goes on (or goes on where it stopped), or a different END.
 *
 * What the funnel never writes makes a recording invalid rather than
 * different: a request that breaks the contract (the funnel ends the run
 * at it and records nothing of it), a REPLY with DISCONNECT, and an END
 * whose count is not the number of records before it.
 *
 * Ends found outside the funnel (the front end's goodbye or detach, a
 * malformed frame, a lost channel, a signal) are not funnel inputs; replay
 * applies them from the END record with fe_end(), at the recorded time,
 * when it reaches END with the run still going, provided that time is one
 * such an end can have (fe_end_time_valid()). A modeled stop is never
 * applied that way: the replayed machine must stop by itself.
 *
 * The synchronous transform replays the same stream, posting switch
 * included, and only sends each posted write as the synchronous write
 * that stands in for it (frontend/standin.h); everything else is compared
 * as in a plain replay.
 */

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/budget.h>
#include <cm2/error.h>
#include <cm2/sha256.h>

#include "core/inspect_impl.h"
#include "core/internal.h"
#include "frontend/frontend.h"
#include "frontend/observer.h"
#include "frontend/recording.h"
#include "frontend/standin.h"

/* What reading a fixed-size piece of the recording found. */
typedef enum read_result {
	READ_COMPLETE,		/* the whole piece */
	READ_END_OF_FILE,	/* nothing: the file ends here */
	READ_PARTIAL,		/* some bytes, then the end of the file */
	READ_FAILED		/* a host error; errno says which */
} read_result_t;

/*
 * One replay in progress. Its starting point is the funnel's: a funnel a
 * restore filled and finished starts from the snapshot it records, with
 * the stream that restore filled it with; any other starts at power-up.
 */
typedef struct replay {
	fe_funnel_t			*funnel;
	const fe_replay_options_t	*options;
	fe_divergence_t			*divergence;
	uint64_t			 next_index;	/* of the next record */
	int				 fd;
	bool				 from_snapshot;
	cm2_sha256_digest_t		 snapshot;	/* if from_snapshot */
	fe_stream_t			 restored;	/* if from_snapshot */
} replay_t;

static cm2_status_t check_header_machine(replay_t *replay,
		    const fe_record_header_t *header);
static bool	compare_end(replay_t *replay, uint64_t index,
		    const fe_record_end_t *recorded);
static bool	compare_reply(replay_t *replay, uint64_t index,
		    const fe_reply_t *recorded, const fe_reply_t *replayed);
static cm2_status_t diverge(replay_t *replay, uint64_t index,
		    const char *field, uint64_t recorded, uint64_t replayed);
static cm2_status_t fail(replay_t *replay, fe_replay_failure_t failure,
		    uint64_t index, const char *format, ...)
		    CM2_PRINTFLIKE(4, 5);
static cm2_status_t finish_at_end(replay_t *replay, uint64_t index,
		    const fe_record_end_t *end);
static bool	ended_in_breach(const replay_t *replay);
static cm2_status_t check_header_start(replay_t *replay,
		    const fe_record_header_t *header);
static void	hash_hex(const uint8_t hash[CM2_SHA256_DIGEST_SIZE],
		    char hex[CM2_SHA256_HEX_SIZE]);
static cm2_status_t next_record(replay_t *replay, fe_record_t *record,
		    uint64_t *index);
static read_result_t read_piece(int fd, uint8_t *bytes, size_t length);
static cm2_status_t read_header(replay_t *replay,
		    fe_record_header_t *header);
static cm2_status_t read_header_piece(replay_t *replay, uint8_t *bytes,
		    size_t length);
static cm2_status_t refuse_breach(replay_t *replay, uint64_t index);
static cm2_status_t refuse_header(replay_t *replay, cm2_status_t status,
		    const cm2_error_t *error);
static cm2_status_t replay_access(replay_t *replay, uint64_t index,
		    const fe_access_t *access, bool *finished);
static cm2_status_t replay_posted_stop(replay_t *replay,
		    uint64_t posted_index, bool *finished);
static cm2_status_t replay_answer(replay_t *replay, uint64_t request_index,
		    const fe_reply_t *replayed, bool *finished);
static cm2_status_t replay_yield(replay_t *replay, uint64_t index,
		    const fe_record_yield_t *yield, bool *finished);
static cm2_status_t replay_stream(replay_t *replay, bool *began);
static void	notify_ended(const replay_t *replay, bool began);
static void	observe_reply(const replay_t *replay);

cm2_status_t
fe_replay(fe_funnel_t *funnel, int fd, const fe_replay_options_t *options,
    fe_divergence_t *divergence)
{
	replay_t replay;
	cm2_status_t status;
	bool began = false;

	bzero(divergence, sizeof(*divergence));
	replay = (replay_t){ .funnel = funnel, .options = options,
	    .divergence = divergence, .fd = fd };
	replay.from_snapshot = fe_restored_stream(funnel, &replay.restored,
	    &replay.snapshot);
	status = replay_stream(&replay, &began);
	notify_ended(&replay, began);
	return (status);
}

/*
 * The replay itself: the header, then one group of records at a time to
 * END or the first failure. *began says whether the stream began, which
 * it does once the header has been accepted.
 */
static cm2_status_t
replay_stream(replay_t *replay, bool *began)
{
	fe_record_header_t header;
	fe_reply_t initial;
	fe_record_t record;
	cm2_error_t error;
	cm2_status_t status;
	uint64_t index;
	bool finished;

	status = read_header(replay, &header);
	if (status != CM2_OK)
		return (status);

	cm2_error_clear(&error);
	/*
	 * The header passed the stream's rules and the check of its starting
	 * point. A restored funnel, which has not begun, fails to begin only
	 * when a header for a recording of the replay cannot be written; any
	 * other fails only when the caller broke the rule that the funnel has
	 * not begun.
	 */
	if (replay->from_snapshot) {
		if (fe_begin_restored(replay->funnel, &error) != CM2_OK)
			return (fail(replay, FE_REPLAY_IO, 0, "%s",
			    error.message));
	} else if (fe_begin(replay->funnel, &header.stream, &initial,
	    &error) != CM2_OK) {
		cm2_fatal("fe_replay: %s", error.message);
	}
	*began = true;

	for (;;) {
		status = next_record(replay, &record, &index);
		if (status != CM2_OK)
			return (status);

		finished = false;
		switch (record.type) {
		case FE_RECORD_ACCESS:
			status = replay_access(replay, index,
			    &record.u.access, &finished);
			break;
		case FE_RECORD_YIELD:
			status = replay_yield(replay, index, &record.u.yield,
			    &finished);
			break;
		case FE_RECORD_END:
			status = finish_at_end(replay, index, &record.u.end);
			finished = true;
			break;
		case FE_RECORD_REPLY:
			status = fail(replay, FE_REPLAY_INVALID, index,
			    "a REPLY that follows no access or yield");
			break;
		}
		if (status != CM2_OK || finished)
			return (status);
	}
}

/*
 * Read one piece of the header, which must be whole.
 */
static cm2_status_t
read_header_piece(replay_t *replay, uint8_t *bytes, size_t length)
{
	switch (read_piece(replay->fd, bytes, length)) {
	case READ_COMPLETE:
		return (CM2_OK);
	case READ_END_OF_FILE:
	case READ_PARTIAL:
		return (fail(replay, FE_REPLAY_TRUNCATED, 0,
		    "the recording ends inside its header"));
	case READ_FAILED:
		break;
	}
	return (fail(replay, FE_REPLAY_IO, 0,
	    "the recording could not be read: %s", strerror(errno)));
}

/*
 * Read the header and decode it: it must be whole and one this cm2 reads,
 * and then name the replay's starting point (check_header_start()) and
 * the machine replay runs (check_header_machine()). The
 * prefix (magic, version, size) is read and checked first, so that a
 * recording of another format version is refused by its version even when
 * it is shorter than this version's header.
 */
static cm2_status_t
read_header(replay_t *replay, fe_record_header_t *header)
{
	uint8_t bytes[FE_RECORD_HEADER_BYTES];
	cm2_error_t error;
	cm2_status_t status;

	status = read_header_piece(replay, bytes, FE_RECORD_PREFIX_BYTES);
	if (status != CM2_OK)
		return (status);
	cm2_error_clear(&error);
	status = fe_record_prefix_check(bytes, &error);
	if (status != CM2_OK)
		return (refuse_header(replay, status, &error));

	status = read_header_piece(replay, bytes + FE_RECORD_PREFIX_BYTES,
	    FE_RECORD_HEADER_BYTES - FE_RECORD_PREFIX_BYTES);
	if (status != CM2_OK)
		return (status);
	status = fe_record_header_decode(bytes, header, NULL, &error);
	if (status != CM2_OK)
		return (refuse_header(replay, status, &error));

	/*
	 * The starting point first: a machine restored from a snapshot other
	 * than the recording's carries that snapshot's cost model, strict
	 * switch and totals, and a refusal for one of those would hide that
	 * it is the wrong snapshot.
	 */
	status = check_header_start(replay, header);
	if (status != CM2_OK)
		return (status);
	return (check_header_machine(replay, header));
}

/*
 * Fail on a header the decoder rejected: one of a format this cm2 does not
 * read is refused, any other is invalid.
 */
static cm2_status_t
refuse_header(replay_t *replay, cm2_status_t status, const cm2_error_t *error)
{
	if (status == CM2_ERR_UNSUPPORTED)
		return (fail(replay, FE_REPLAY_REFUSED, 0, "%s",
		    error->message));
	return (fail(replay, FE_REPLAY_INVALID, 0, "%s", error->message));
}

/*
 * The header must name the machine replay runs: the same configuration,
 * cost model, initial FEBI EEPROM and run parameters. A refusal names
 * the recorded value and this machine's, so the user can tell which
 * input differs.
 */
static cm2_status_t
check_header_machine(replay_t *replay, const fe_record_header_t *header)
{
	char recorded[CM2_SHA256_HEX_SIZE], expected[CM2_SHA256_HEX_SIZE];
	const fe_record_ident_t *ident = &header->ident;
	const fe_replay_options_t *options = replay->options;

	if (bcmp(ident->config_sha256, options->config_sha256,
	    sizeof(ident->config_sha256)) != 0) {
		hash_hex(ident->config_sha256, recorded);
		hash_hex(options->config_sha256, expected);
		return (fail(replay, FE_REPLAY_REFUSED, 0,
		    "the recording was made with configuration hash %s, but "
		    "this machine's is %s", recorded, expected));
	}
	if (ident->cost_model_version != options->cost_model_version)
		return (fail(replay, FE_REPLAY_REFUSED, 0,
		    "the recording was made with cost model %u, not %u",
		    ident->cost_model_version, options->cost_model_version));
	if (bcmp(ident->febi_eeprom_sha256, options->febi_eeprom_sha256,
	    sizeof(ident->febi_eeprom_sha256)) != 0) {
		hash_hex(ident->febi_eeprom_sha256, recorded);
		hash_hex(options->febi_eeprom_sha256, expected);
		return (fail(replay, FE_REPLAY_REFUSED, 0,
		    "the recording was made with initial FEBI EEPROM sha256 "
		    "%s, but this machine's is %s", recorded, expected));
	}
	for (int r = 0; r < CM2_RESOURCE_COUNT; r++) {
		if (ident->run.limits.limit[r] != options->run.limits.limit[r])
			return (fail(replay, FE_REPLAY_REFUSED, 0,
			    "the recording was made with a %s limit of "
			    "%" PRIu64 ", but this machine's is %" PRIu64,
			    cm2_resource_name((cm2_resource_t)r),
			    ident->run.limits.limit[r],
			    options->run.limits.limit[r]));
	}
	if (ident->run.strict != options->run.strict)
		return (fail(replay, FE_REPLAY_REFUSED, 0,
		    "the recording was made with the strict switch %s, but "
		    "this machine's is %s", ident->run.strict ? "on" : "off",
		    options->run.strict ? "on" : "off"));
	return (CM2_OK);
}

/*
 * The header must start where the replay does: at power-up when no
 * finished restore filled the funnel, and otherwise from the snapshot
 * that restore read, by the digest it computed, with the stream it
 * filled the funnel with, its route included. A refusal names both
 * starting points, or the stream's field that differs.
 */
static cm2_status_t
check_header_start(replay_t *replay, const fe_record_header_t *header)
{
	char recorded[CM2_SHA256_HEX_SIZE], filled[CM2_SHA256_HEX_SIZE];
	const fe_stream_t *restored = &replay->restored;
	bool from_power_up = fe_record_header_from_power_up(header);
	const char *differing;

	hash_hex(header->start_snapshot, recorded);
	if (!replay->from_snapshot) {
		if (from_power_up)
			return (CM2_OK);
		return (fail(replay, FE_REPLAY_REFUSED, 0, "the recording "
		    "starts from snapshot %s, but no restore filled the funnel, "
		    "so this replay starts at power-up", recorded));
	}
	cm2_sha256_format_hex(&replay->snapshot, filled);
	if (from_power_up)
		return (fail(replay, FE_REPLAY_REFUSED, 0, "the recording "
		    "starts at power-up, but a restore of snapshot %s filled "
		    "the funnel", filled));
	if (bcmp(header->start_snapshot, replay->snapshot.bytes,
	    sizeof(header->start_snapshot)) != 0)
		return (fail(replay, FE_REPLAY_REFUSED, 0, "the recording "
		    "starts from snapshot %s, but a restore of snapshot %s "
		    "filled the funnel", recorded, filled));
	if (header->stream.route != restored->route)
		return (fail(replay, FE_REPLAY_REFUSED, 0, "the recording's "
		    "stream is of route %d, the snapshot's of route %d",
		    (int)header->stream.route, (int)restored->route));
	differing = fe_stream_difference(&header->stream, restored);
	if (differing != NULL)
		return (fail(replay, FE_REPLAY_REFUSED, 0, "the recording's "
		    "stream differs from the snapshot's in its %s", differing));
	return (CM2_OK);
}

/* A 32-byte hash in the lowercase hexadecimal form sha256sum(1) prints. */
static void
hash_hex(const uint8_t hash[CM2_SHA256_DIGEST_SIZE],
    char hex[CM2_SHA256_HEX_SIZE])
{
	cm2_sha256_digest_t digest;

	bcopy(hash, digest.bytes, sizeof(digest.bytes));
	cm2_sha256_format_hex(&digest, hex);
}

/*
 * The next record, decoded and validated. A file that ends where a record
 * should start, or inside one, is truncated after its last whole record.
 */
static cm2_status_t
next_record(replay_t *replay, fe_record_t *record, uint64_t *index)
{
	uint8_t bytes[FE_RECORD_BYTES];
	cm2_error_t error;

	*index = replay->next_index;
	switch (read_piece(replay->fd, bytes, sizeof(bytes))) {
	case READ_COMPLETE:
		break;
	case READ_END_OF_FILE:
	case READ_PARTIAL:
		return (fail(replay, FE_REPLAY_TRUNCATED, *index,
		    "the recording ends without END, after %llu whole records",
		    (unsigned long long)*index));
	case READ_FAILED:
		return (fail(replay, FE_REPLAY_IO, *index,
		    "the recording could not be read: %s", strerror(errno)));
	}
	replay->next_index++;

	cm2_error_clear(&error);
	if (fe_record_decode(bytes, record, &error) != CM2_OK)
		return (fail(replay, FE_REPLAY_INVALID, *index, "%s",
		    error.message));
	return (CM2_OK);
}

/*
 * The ACCESS at index. In the synchronous transform a posted write goes
 * as the synchronous write that stands in for it, which must complete at
 * its stamp with FE_OK unless the run stopped there; its reply is not in
 * the recording, so nothing else of it is compared.
 */
static cm2_status_t
replay_access(replay_t *replay, uint64_t index, const fe_access_t *access,
    bool *finished)
{
	bool stands_in = access->posted && replay->options->synchronous;
	fe_reply_t reply;

	if (fe_ended(replay->funnel) != NULL)
		return (diverge(replay, index, "run", 1, 0));
	if (stands_in)
		(void)fe_access_standing_in(replay->funnel, access, &reply);
	else
		(void)fe_access(replay->funnel, access, &reply);
	if (ended_in_breach(replay))
		return (refuse_breach(replay, index));
	if (!access->posted) {
		observe_reply(replay);
		return (replay_answer(replay, index, &reply, finished));
	}

	if (fe_ended(replay->funnel) != NULL)
		return (replay_posted_stop(replay, index, finished));
	if (stands_in && reply.status != FE_OK)
		return (diverge(replay, index, "status", FE_OK, reply.status));
	if (stands_in && reply.completion_ns != access->stamp_ns)
		return (diverge(replay, index, "completion_ns",
		    access->stamp_ns, reply.completion_ns));
	return (CM2_OK);
}

/*
 * Whether the request just replayed ended the run in a breach: the run
 * went on before it (its caller checked), and only a breach ends a run
 * inside the funnel with PROTOCOL_ERROR.
 */
static bool
ended_in_breach(const replay_t *replay)
{
	const fe_end_info_t *end = fe_ended(replay->funnel);

	return (end != NULL && end->why == FE_END_PROTOCOL_ERROR);
}

/* The funnel records no request that breaks the contract. */
static cm2_status_t
refuse_breach(replay_t *replay, uint64_t index)
{
	return (fail(replay, FE_REPLAY_INVALID, index,
	    "record %llu breaks the contract, and no such request is "
	    "recorded: %s", (unsigned long long)index,
	    fe_ended(replay->funnel)->error.message));
}

/*
 * The replayed run ended at the posted write at posted_index, which has no
 * REPLY: the recorded run must have ended there too, with END next.
 * Otherwise the runs part at the posted write itself, and the divergence
 * is reported there.
 */
static cm2_status_t
replay_posted_stop(replay_t *replay, uint64_t posted_index, bool *finished)
{
	fe_record_t record;
	cm2_status_t status;
	uint64_t index;

	status = next_record(replay, &record, &index);
	if (status != CM2_OK)
		return (status);
	if (record.type != FE_RECORD_END)
		return (diverge(replay, posted_index, "run", 1, 0));
	*finished = true;
	return (finish_at_end(replay, index, &record.u.end));
}

static cm2_status_t
replay_yield(replay_t *replay, uint64_t index,
    const fe_record_yield_t *yield, bool *finished)
{
	fe_reply_t reply;

	if (fe_ended(replay->funnel) != NULL)
		return (diverge(replay, index, "run", 1, 0));
	(void)fe_yield(replay->funnel, yield->stamp_ns, yield->pausable,
	    yield->pause, &reply);
	if (ended_in_breach(replay))
		return (refuse_breach(replay, index));
	observe_reply(replay);
	return (replay_answer(replay, index, &reply, finished));
}

/*
 * The observer's two calls for a reply replay has computed, before it is
 * compared with the recorded one. The machine does not run in between, so
 * after_reply sees the point the reply was computed at. The time is the
 * funnel's last completion, which the stream's time rules bound, not the
 * reply's: a DISCONNECT carries its frame's unchecked stamp.
 */
static void
observe_reply(const replay_t *replay)
{
	const fe_observer_t *observer = replay->options->observer;
	uint64_t time_ns = fe_last_completion(replay->funnel);
	cm2_inspection_t inspection;

	if (observer == NULL)
		return;
	if (observer->before_reply != NULL)
		observer->before_reply(observer->context, time_ns);
	if (observer->after_reply != NULL) {
		cm2_inspection_init(&inspection, replay->options->observed);
		observer->after_reply(observer->context, &inspection, time_ns);
	}
}

/*
 * The observer's ended, once, as fe_replay() returns: with the funnel's end
 * when the run ended, as every whole replay does. A replay that failed
 * first cut the run short there, which ended reports as interrupted. A
 * recording refused before the stream began ran nothing, so ended gets no
 * handle and the reason not-begun.
 */
static void
notify_ended(const replay_t *replay, bool began)
{
	const fe_observer_t *observer = replay->options->observer;
	const fe_end_info_t *end;
	cm2_inspection_t inspection;

	if (observer == NULL || observer->ended == NULL)
		return;
	if (!began) {
		observer->ended(observer->context, NULL, FE_END_INTERRUPTED,
		    FE_OBSERVER_NOT_BEGUN);
		return;
	}
	cm2_inspection_init(&inspection, replay->options->observed);
	end = fe_ended(replay->funnel);
	if (end == NULL)
		observer->ended(observer->context, &inspection,
		    FE_END_INTERRUPTED, fe_end_name(FE_END_INTERRUPTED));
	else
		observer->ended(observer->context, &inspection, end->why,
		    fe_observer_end_reason(end));
}

/*
 * The record after a synchronous access or a yield, the request at
 * request_index whose reply the replayed run gave as *replayed: its REPLY,
 * or END if the recorded run stopped there, which the replayed run must
 * have done too.
 */
static cm2_status_t
replay_answer(replay_t *replay, uint64_t request_index,
    const fe_reply_t *replayed, bool *finished)
{
	fe_record_t record;
	cm2_status_t status;
	uint64_t index;

	status = next_record(replay, &record, &index);
	if (status != CM2_OK)
		return (status);

	switch (record.type) {
	case FE_RECORD_REPLY:
		if (fe_ended(replay->funnel) != NULL)
			return (diverge(replay, index, "run", 1, 0));
		if (!compare_reply(replay, index, &record.u.reply, replayed))
			return (CM2_ERR_MISMATCH);
		return (CM2_OK);
	case FE_RECORD_END:
		if (fe_ended(replay->funnel) == NULL)
			return (diverge(replay, index, "run", 0, 1));
		*finished = true;
		return (finish_at_end(replay, index, &record.u.end));
	case FE_RECORD_ACCESS:
	case FE_RECORD_YIELD:
		break;
	}
	return (fail(replay, FE_REPLAY_INVALID, index,
	    "record %llu is not followed by its REPLY",
	    (unsigned long long)request_index));
}

/*
 * END, at index: it must count the records before it. Apply an end found
 * outside the funnel if the replayed run is still going and the end's
 * time is one that end can have, compare the two ENDs, and require the
 * file to end there.
 */
static cm2_status_t
finish_at_end(replay_t *replay, uint64_t index, const fe_record_end_t *end)
{
	uint8_t extra;

	if (end->records != index)
		return (fail(replay, FE_REPLAY_INVALID, index,
		    "END counts %llu records, but %llu come before it",
		    (unsigned long long)end->records,
		    (unsigned long long)index));
	if (fe_ended(replay->funnel) == NULL) {
		if (end->why == FE_END_STOP)
			return (diverge(replay, index, "run", 0, 1));
		if (!fe_end_time_valid(replay->funnel, end->why,
		    end->time_ns))
			return (fail(replay, FE_REPLAY_INVALID, index,
			    "END %s at %llu ns, a time that end cannot have",
			    fe_end_name(end->why),
			    (unsigned long long)end->time_ns));
		fe_end(replay->funnel, end->why, end->time_ns);
	}
	if (!compare_end(replay, index, end))
		return (CM2_ERR_MISMATCH);

	switch (read_piece(replay->fd, &extra, 1)) {
	case READ_END_OF_FILE:
		return (CM2_OK);
	case READ_COMPLETE:
	case READ_PARTIAL:
		return (fail(replay, FE_REPLAY_INVALID, index,
		    "the recording goes on after END"));
	case READ_FAILED:
		break;
	}
	return (fail(replay, FE_REPLAY_IO, index,
	    "the recording could not be read: %s", strerror(errno)));
}

/* Every field of a reply. */
static bool
compare_reply(replay_t *replay, uint64_t index, const fe_reply_t *recorded,
    const fe_reply_t *replayed)
{
	const struct {
		const char	*field;
		uint64_t	 recorded;
		uint64_t	 replayed;
	} fields[] = {
		{ "completion_ns", recorded->completion_ns,
		    replayed->completion_ns },
		{ "status", recorded->status, replayed->status },
		{ "data", recorded->data, replayed->data },
		{ "irq_levels", recorded->irq_levels, replayed->irq_levels },
		{ "credit", recorded->credit, replayed->credit },
		{ "pause", recorded->pause, replayed->pause },
	};

	for (size_t i = 0; i < CM2_NITEMS(fields); i++) {
		if (fields[i].recorded != fields[i].replayed) {
			(void)diverge(replay, index, fields[i].field,
			    fields[i].recorded, fields[i].replayed);
			return (false);
		}
	}
	return (true);
}

/*
 * The two ENDs. END's count was checked against its place; the funnel's
 * own count is compared too, as a check of replay itself.
 */
static bool
compare_end(replay_t *replay, uint64_t index, const fe_record_end_t *recorded)
{
	const fe_end_info_t *replayed = fe_ended(replay->funnel);
	const struct {
		const char	*field;
		uint64_t	 recorded;
		uint64_t	 replayed;
	} fields[] = {
		{ "end", recorded->why, replayed->why },
		{ "stop_code", recorded->stop_code, replayed->stop_code },
		{ "end_time_ns", recorded->time_ns, replayed->time_ns },
		{ "records", recorded->records, replayed->records },
	};

	for (size_t i = 0; i < CM2_NITEMS(fields); i++) {
		if (fields[i].recorded != fields[i].replayed) {
			(void)diverge(replay, index, fields[i].field,
			    fields[i].recorded, fields[i].replayed);
			return (false);
		}
	}
	return (true);
}

/*
 * A divergence. The field "run" compares whether the run goes on, 1 for
 * going on and 0 for ended, at a record where the two runs part.
 */
static cm2_status_t
diverge(replay_t *replay, uint64_t index, const char *field,
    uint64_t recorded, uint64_t replayed)
{
	fe_divergence_t *divergence = replay->divergence;

	divergence->failure = FE_REPLAY_DIVERGED;
	divergence->record = index;
	divergence->field = field;
	divergence->recorded = recorded;
	divergence->replayed = replayed;
	cm2_error_clear(&divergence->error);
	return (cm2_error_set(&divergence->error, CM2_ERR_MISMATCH,
	    "record %llu: %s differs: recorded %llu, replayed %llu",
	    (unsigned long long)index, field, (unsigned long long)recorded,
	    (unsigned long long)replayed));
}

static cm2_status_t
fail(replay_t *replay, fe_replay_failure_t failure, uint64_t index,
    const char *format, ...)
{
	fe_divergence_t *divergence = replay->divergence;
	char message[CM2_ERROR_MESSAGE_MAX];
	cm2_status_t status;
	va_list arguments;

	va_start(arguments, format);
	(void)vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);

	switch (failure) {
	case FE_REPLAY_DIVERGED:
	case FE_REPLAY_REFUSED:
		status = CM2_ERR_MISMATCH;
		break;
	case FE_REPLAY_TRUNCATED:
	case FE_REPLAY_INVALID:
		status = CM2_ERR_INVALID;
		break;
	case FE_REPLAY_IO:
	default:
		status = CM2_ERR_IO;
		break;
	}
	divergence->failure = failure;
	divergence->record = index;
	divergence->field = NULL;
	cm2_error_clear(&divergence->error);
	return (cm2_error_set(&divergence->error, status, "%s", message));
}

static read_result_t
read_piece(int fd, uint8_t *bytes, size_t length)
{
	size_t done;
	ssize_t got;

	done = 0;
	while (done < length) {
		got = read(fd, bytes + done, length - done);
		if (got < 0 && errno == EINTR)
			continue;
		if (got < 0)
			return (READ_FAILED);
		if (got == 0)
			return (done == 0 ? READ_END_OF_FILE : READ_PARTIAL);
		done += (size_t)got;
	}
	return (READ_COMPLETE);
}

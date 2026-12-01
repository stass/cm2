/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The front-end contract funnel.
 *
 * Every FEBI access a front end makes, whichever route it comes from (the
 * felink session that serves QEMU, replay of a recording and the native
 * API), enters the machine through fe_access() or fe_yield(). The
 * funnel is the one home of every rule of the front-end contract:
 *
 *  - time order: no access is stamped before the last completion, and none
 *    more than one quantum after the last reply; a yield comes exactly one
 *    quantum after the last reply;
 *  - the bus timer: an access the FEBI has not finished by its stamp plus
 *    the bus timeout ends there, in FE_TIMEOUT;
 *  - posting: a write sent without waiting for its reply must target a
 *    register that may be posted, fit the credit granted in the last
 *    reply, and be accepted by the machine at its stamp;
 *  - the end of the run: the first end found is the run's end, and from
 *    then on every call answers FE_DISCONNECT and performs nothing; on a
 *    full-system stream every end but the front end's exit selects the
 *    disconnected image, which the machine's record notes before END;
 *  - the recording: every input the funnel takes and every reply it gives
 *    crosses here, so this is the one place that writes it.
 *
 * Two times anchor the time rules. The last completion is the latest
 * completion of any access, the stamp of a posted write included. The
 * last reply is the completion of the latest reply to a synchronous access
 * or a yield. A posted write is not a delivery point, which is why yields
 * count from the last reply. Both start at the stream's start_ns.
 *
 * Accesses name a FEBI unit and a byte offset in its 64 KB register block,
 * never a bus address: translating a route's addresses is the route's job.
 * The funnel reaches the machine only through the port of frontend/port.h,
 * which is private to the funnel and to the machine that implements it, so
 * no route can reach the FEBI's accessors except through these calls.
 *
 * Nothing here reads host time or depends on thread scheduling: a run is a
 * function of the machine, the stream's parameters and the calls made, so
 * replaying a recording reproduces every reply.
 */

#ifndef CM2_FRONTEND_FRONTEND_H
#define CM2_FRONTEND_FRONTEND_H

#include <stdbool.h>
#include <stdint.h>

#include <cm2/budget.h>
#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/sha256.h>
#include <cm2/timing.h>

#include "core/schema.h"

/* FEBI units a configuration may have, and each unit's register block. */
#define FE_MAX_UNITS		4
#define FE_UNIT_BYTES		0x10000u

/* Entries of the disconnected image (felink's HELLO_REPLY has room for 16). */
#define FE_IMAGE_MAX		16

/* The largest credit a reply may grant (felink's REPLY rule). */
#define FE_CREDIT_MAX		65535u

/* Interrupt levels are 1 to 7; bit L-1 of a level mask is level L. */
#define FE_IRQ_LEVEL_MASK	0x7fu

/*
 * Every time is a count of nanoseconds that never exceeds 2^63 - 1: the
 * range of QEMU's signed 64-bit virtual clock, and the cost model's
 * CM2_TIME_MAX_NS, so the front end and the cost model share one time
 * range. Streams, stamps and completions outside it are refused, so a sum
 * of a time and a quantum or a bus timeout, both within the range too,
 * never wraps 64 bits, and every completion the funnel gives a front end
 * is one it can represent.
 */
#define FE_TIME_MAX		CM2_TIME_MAX_NS

/* Length of a front end's version string, NUL-padded, as in HELLO. */
#define FE_VERSION_BYTES	48

/*
 * Modeled stops the funnel raises itself. The machine reports its own
 * stops through the port with codes of its own; the funnel's carry 0xFE in
 * the top byte so that the two sets cannot collide.
 */
#define FE_STOP_POSTING			UINT32_C(0xfe000001)
#define FE_STOP_TRACE_ALLOWANCE		UINT32_C(0xfe000002)
#define FE_STOP_RECORDING_WRITE		UINT32_C(0xfe000003)
#define FE_STOP_MACHINE_CONTRACT	UINT32_C(0xfe000004)

/*
 * The kinds of access a front end makes. A bus reset is an access too: it
 * reaches every unit at one time, and its place in the stream matters.
 * The values are the recording's and felink's.
 */
typedef enum fe_kind {
	FE_READ = 1,		/* register read */
	FE_WRITE = 2,		/* register write */
	FE_IACK = 3,		/* interrupt acknowledge at one level */
	FE_RESET = 4		/* bus reset */
} fe_kind_t;

typedef enum fe_status {
	FE_OK = 0,		/* completed; data valid for READ and IACK */
	FE_BERR = 1,		/* a unit signalled a bus error */
	FE_TIMEOUT = 2,		/* not answered by stamp + bus timeout */
	FE_PASS = 3,		/* IACK only: no unit requests this level */
	FE_DISCONNECT = 4	/* the run has ended: nothing was performed */
} fe_status_t;

/* Why a run ended; the values are the recording's END reasons. */
typedef enum fe_end {
	FE_END_EXIT = 1,		/* the front end exited normally */
	FE_END_STOP = 2,		/* a modeled stop */
	FE_END_PROTOCOL_ERROR = 3,	/* a malformed frame or a contract breach */
	FE_END_DETACHED = 4,		/* the front end rejected a reply */
	FE_END_INTERRUPTED = 5,		/* "end", or its end, on control */
	FE_END_LOST = 6			/* the channel ended without a goodbye */
} fe_end_t;

/* Which route produced a stream; the values are the recording header's. */
typedef enum fe_route {
	FE_ROUTE_FULL_SYSTEM = 1,
	FE_ROUTE_USER_MODE = 2,
	FE_ROUTE_NATIVE_API = 3
} fe_route_t;

typedef struct fe_access {
	uint64_t	stamp_ns;	/* front-end time at which it starts */
	fe_kind_t	kind;
	uint32_t	offset;		/* byte offset in the unit's 64 KB block */
	uint32_t	data;		/* WRITE data, zero-extended to 32 bits */
	uint8_t		width;		/* 1, 2 or 4; 1 for IACK; 0 for RESET */
	uint8_t		unit;		/* FEBI unit (READ, WRITE); else 0 */
	uint8_t		level;		/* 1 to 7 (IACK); else 0 */
	bool		posted;		/* WRITE sent without waiting */
} fe_access_t;

typedef struct fe_reply {
	uint64_t	completion_ns;	/* stamp_ns to stamp_ns + bus timeout */
	fe_status_t	status;
	uint32_t	data;		/* READ data or IACK vector, zero-extended */
	uint32_t	credit;		/* FIFO writes that may be posted next */
	uint8_t		irq_levels;	/* bit L-1 set: some unit requests level L */
	bool		pause;		/* yields only: stop at this delivery point */
} fe_reply_t;

/*
 * One stream of accesses as the funnel checks it, set once by fe_begin()
 * and written into the recording's header. The route decides one thing
 * in the funnel: only a full-system stream's front end answers from the
 * disconnected image once the run has ended, so only the end of such a
 * stream records that selection (design-frontend.md 6.5, "Ending a run").
 *
 * instruction_ns is data: the time one front-end instruction takes, as
 * the front end announced it, 0 for one that counts no instructions,
 * such as the native API. The funnel checks no access against it, since
 * every stamp is already a time on the front end's clock; the
 * recording's header and the funnel's snapshot row hold it, so the
 * stream a run records and resumes is the one the front end announced.
 */
typedef struct fe_stream {
	uint64_t	start_ns;	/* initial last completion and last reply */
	uint64_t	quantum_ns;	/* 0: no quantum rule (native API) */
	uint64_t	bus_timeout_ns;	/* 0: no bus timer (native API) */
	uint32_t	instruction_ns;	/* front end's; 0: counts none */
	fe_route_t	route;		/* the route that produces the stream */
	bool		posting;	/* posted writes allowed */
} fe_stream_t;

/*
 * Two streams compared by their encodings in a recording's header
 * (recording.c), so a field is compared exactly when recordings carry
 * it, and padding bytes, which are unspecified, never count.
 * fe_stream_difference() returns NULL for equal streams, and otherwise
 * the name of the first field that differs, such as "quantum", for a
 * refusal to quote.
 */
const char	*fe_stream_difference(const fe_stream_t *a,
		    const fe_stream_t *b);
bool		 fe_streams_equal(const fe_stream_t *a, const fe_stream_t *b);

/*
 * The disconnected image: the FEBI's registers as the front end shows them
 * once the run has ended (CM side disconnected, no interrupt requested).
 * A read at offset o of the whole window (unit n's block starts at
 * n * FE_UNIT_BYTES) takes the value of the first entry with
 * (o & mask) == match, or default_value when none matches.
 */
typedef struct fe_image_entry {
	uint32_t	mask;
	uint32_t	match;
	uint32_t	value;
} fe_image_entry_t;

typedef struct fe_image {
	fe_image_entry_t	entries[FE_IMAGE_MAX];
	uint32_t		default_value;
	uint8_t			count;		/* entries in use */
} fe_image_t;

/*
 * The registers of each unit where a write may be posted: the byte offsets
 * first to first + size - 1 of every unit's block.
 */
typedef struct fe_posting_range {
	uint32_t	first;
	uint32_t	size;
} fe_posting_range_t;

/*
 * How a run ended, as END records it and the result file reports it. The
 * status is a modeled stop's own, CM2_ERR_INVALID for a protocol error,
 * and CM2_ERR_IO for every end in which the front end went away.
 * recording is CM2_OK when the run's recording, if one was written, holds
 * everything up to END and was closed; otherwise it says why not (a write
 * or the close failed), and the recording cannot be replayed whole.
 */
typedef struct fe_end_info {
	cm2_error_t	error;		/* the end's status and diagnostic */
	cm2_error_t	recording;	/* CM2_OK: the recording is whole */
	uint64_t	time_ns;	/* when the run ended */
	uint64_t	records;	/* records of the stream before END */
	uint32_t	stop_code;	/* FE_END_STOP only; else 0 */
	fe_end_t	why;
} fe_end_info_t;

/*
 * The parameters of a run, beside the machine's configuration and cost
 * model, that can change what the run does: the budget limits, which can
 * stop it, and the strict switch, which turns an inference the machine's
 * record lacks into a stop. A recording carries them, and a replay builds
 * its machine with the recorded ones alone, so it runs under the rules
 * the run had. The fast paths are not among them: each is defined equal
 * to the path it replaces.
 */
typedef struct fe_run_params {
	/* CM2_BUDGET_UNLIMITED for a resource with no limit. */
	cm2_budget_limits_t	limits;
	bool			strict;
} fe_run_params_t;

/*
 * What a recording's header names besides the stream and the starting
 * snapshot: the machine, and the felink session that drove it. The
 * machine is its configuration, carried whole as its canonical text
 * (cm2_config_format()) and named by the text's SHA-256, its initial
 * FEBI EEPROM digest, its cost model and its run parameters; a replay
 * builds the machine from the text, the cost model and the run
 * parameters alone (machine_params_of_recording()). Nothing of the
 * front end's own is named: no image, guest configuration or clock base,
 * which the program that runs the front end records beside the
 * recording.
 */
typedef struct fe_record_ident {
	uint8_t		config_sha256[32];	/* of config_text's text */
	uint8_t		febi_eeprom_sha256[32];	/* initial EEPROM contents */
	uint32_t	cost_model_version;
	uint16_t	felink_major;		/* zero when no felink session */
	uint16_t	felink_minor;
	uint8_t		version[FE_VERSION_BYTES]; /* printable, NUL-padded */
	fe_run_params_t	run;
	/* The canonical text, 1 to CM2_CONFIG_TEXT_MAX - 1 bytes, NUL-padded. */
	char		config_text[CM2_CONFIG_TEXT_MAX];
} fe_record_ident_t;

/*
 * A recording's whole header: the caller's identification, the stream,
 * and the digest of the snapshot the stream starts from. The funnel
 * writes the last two from how the stream begins, never from the caller:
 * a stream fe_begin() begins starts at power-up, and its start_snapshot
 * is zero. A header read from a file may hold any digest.
 */
typedef struct fe_record_header {
	fe_record_ident_t	ident;
	fe_stream_t		stream;
	uint8_t			start_snapshot[32];	/* zero: power-up */
} fe_record_header_t;

/*
 * What replay checks a recording against, the identity of the machine the
 * funnel drives, and how it replays it.
 */
typedef struct fe_replay_options {
	uint8_t		config_sha256[32];	/* the machine's configuration */
	uint8_t		febi_eeprom_sha256[32];	/* its initial EEPROM */
	uint32_t	cost_model_version;	/* the machine's cost model */
	fe_run_params_t	run;			/* the machine's */
	/*
	 * Send every posted write as a synchronous write that stands in for
	 * it: checked against the posting rules, drawn from the trace
	 * allowance and recorded as the posted write was, it must complete
	 * at its stamp with FE_OK, and every reply and END must equal the
	 * recorded ones. This is the posted-against-synchronous comparison.
	 */
	bool		synchronous;
	/*
	 * Who watches the replay (frontend/observer.h), or NULL, and the
	 * machine its inspection handles reach, or NULL for a stand-in
	 * machine. Replay calls before_reply and after_reply after each
	 * synchronous reply it has computed while the run goes on, and
	 * ended once before it returns.
	 */
	const struct fe_observer	*observer;
	struct cm2_machine		*observed;
} fe_replay_options_t;

typedef enum fe_replay_failure {
	FE_REPLAY_DIVERGED = 1,		/* a replayed value differs */
	FE_REPLAY_TRUNCATED = 2,	/* the recording ends without END */
	FE_REPLAY_INVALID = 3,		/* a header or record breaks a rule */
	FE_REPLAY_REFUSED = 4,		/* made for another machine or cost model */
	FE_REPLAY_IO = 5		/* the recording could not be read */
} fe_replay_failure_t;

/*
 * Where and how a replay failed. record is the index of the record
 * concerned, 0 being the first after the header; field names the field
 * that differs, for FE_REPLAY_DIVERGED.
 */
typedef struct fe_divergence {
	cm2_error_t		error;		/* the whole report, for people */
	uint64_t		record;
	uint64_t		recorded;
	uint64_t		replayed;
	const char		*field;
	fe_replay_failure_t	failure;
} fe_divergence_t;

/* The funnel's state; created with fe_funnel_create() (frontend/port.h). */
typedef struct fe_funnel fe_funnel_t;

/*
 * Start the stream: the initial last completion and last reply, and the
 * rules the funnel checks. Called once, before the first access. Runs the
 * machine to start_ns and fills *initial with the state there: status
 * FE_OK, the interrupt levels and the credit (zero with posting off), or
 * FE_DISCONNECT if the run ended at once (the trace allowance cannot hold
 * the recording's header and the two records it keeps ahead, the header
 * could not be written, the machine stopped on its way to start_ns, or
 * fe_end() came first). Fails with CM2_ERR_INVALID, changing nothing, if
 * the stream has already begun, a restore has filled the funnel, or the
 * stream breaks fe_stream_check(). The stream starts at power-up, so a
 * recording's header names no starting snapshot.
 */
cm2_status_t	fe_begin(fe_funnel_t *funnel, const fe_stream_t *stream,
		    fe_reply_t *initial, cm2_error_t *error);

/*
 * Snapshots (design-snapshot.md 5.4, 6.1, 6.2, 7.2).
 *
 * fe_check_rest(): CM2_OK when the stream has begun on route, has not
 * ended and is at a delivery point, its last completion equal to its
 * last reply; otherwise CM2_ERR_INVALID naming the first condition that
 * fails.
 *
 * fe_save() writes the saved form, generated from funnel.schema, of a
 * funnel at rest (one not at rest is the caller's bug and stops the
 * process); fe_saved_max_bytes() is the form's longest,
 * fe_saved_layout() its layout text's lines, fe_state_digest() the
 * state digest of its saved fields and fe_differs() whether two funnels
 * differ in a field of set, CM2_SCHEMA_SAVED or CM2_SCHEMA_COMPARED, at
 * rest or not.
 *
 * fe_restore_state() parses and checks a saved form into a funnel whose
 * stream has not begun and which no restore has filled: the elements,
 * the times in the funnel's order, no credit with posting off, and a
 * last completion equal to the last reply. The stream's route, which
 * the form does not hold, is route, the snapshot header's.
 * CM2_ERR_INVALID naming the field or relation; a refusal leaves the
 * funnel as it was. The count of records drawn starts again from 0.
 *
 * fe_restore_finish() records snapshot, the digest of the snapshot whose
 * restore filled the funnel, once the whole snapshot has read back:
 * machine_restore_finish() calls it after the last section, so the
 * digest is the one the restore computed, never a caller's. Calling it
 * on a funnel no restore filled, or twice, stops the process.
 *
 * fe_begin_restored() begins the stream a restore filled: it writes the
 * recording's header, if fe_record_start() came first, naming the digest
 * fe_restore_finish() recorded as the starting snapshot; and marks the
 * stream begun, without charging the budget, advancing the machine or
 * collecting a reply. CM2_ERR_INVALID unless a restore has filled the
 * funnel and finished, and its stream has not begun; CM2_ERR_IO for a
 * header that cannot be written, which closes the recording and leaves
 * the stream not begun.
 *
 * fe_route_key() is a route's key in a snapshot's layout text, such as
 * "full-system": lowercase letters and hyphens.
 */
cm2_status_t	fe_check_rest(const fe_funnel_t *funnel, fe_route_t route,
		    cm2_error_t *error);
void		fe_save(const fe_funnel_t *funnel,
		    const cm2_schema_writer_t *out);
size_t		fe_saved_max_bytes(void);
void		fe_saved_layout(const cm2_schema_writer_t *out);
uint64_t	fe_state_digest(const fe_funnel_t *funnel);
bool		fe_differs(const fe_funnel_t *a, const fe_funnel_t *b,
		    uint32_t set);
cm2_status_t	fe_restore_state(fe_funnel_t *funnel, fe_route_t route,
		    const uint8_t *bytes, size_t length, cm2_error_t *error);
void		fe_restore_finish(fe_funnel_t *funnel,
		    const cm2_sha256_digest_t *snapshot);
cm2_status_t	fe_begin_restored(fe_funnel_t *funnel, cm2_error_t *error);
const char	*fe_route_key(fe_route_t route);

/*
 * Whether a restore has filled the funnel and finished, and its stream
 * has not begun; if so, *stream is the restored stream, route included,
 * and *snapshot the digest fe_restore_finish() recorded, which replay
 * compares with a recording's header and its options.
 */
bool		fe_restored_stream(const fe_funnel_t *funnel,
		    fe_stream_t *stream, cm2_sha256_digest_t *snapshot);

/*
 * Perform one access at its stamp and fill *reply. Returns CM2_OK while
 * the run goes on. If the run has ended, in this call or before it,
 * returns the end's status (fe_ended()'s error.status) and fills *reply with an
 * FE_DISCONNECT reply at the stamp; nothing is performed or recorded.
 * A posted write that is accepted gets a reply too, FE_OK at its stamp,
 * which a route does not send. The caller owns access and reply.
 */
cm2_status_t	fe_access(fe_funnel_t *funnel, const fe_access_t *access,
		    fe_reply_t *reply);

/*
 * Deliver a yield at stamp_ns. pausable says the front end can stop at
 * this delivery point, and pause asks it to; both are recorded, and
 * reply->pause is set when both hold. Returns as fe_access() does.
 */
cm2_status_t	fe_yield(fe_funnel_t *funnel, uint64_t stamp_ns,
		    bool pausable, bool pause, fe_reply_t *reply);

/*
 * End the run for a reason found outside the funnel, at time_ns. If the
 * run has not ended, records the selection of the disconnected image when
 * the stream is a full-system one and why is not FE_END_EXIT, then writes
 * END; does nothing otherwise. May be called
 * before fe_begin(), when there is nothing to record. The reason is never
 * FE_END_STOP, which only the machine reports, and once the stream has
 * begun time_ns must pass fe_end_time_valid(); either is a caller's bug
 * and aborts.
 */
void		fe_end(fe_funnel_t *funnel, fe_end_t why, uint64_t time_ns);

/*
 * Whether a run that goes on may end for why at time_ns: the time each
 * end found outside the funnel has, which replay checks an END against
 * before it applies it.
 *  - EXIT, the front end's goodbye: within the bounds every frame keeps
 *    (fe_time_in_bounds());
 *  - DETACHED: within those bounds as they stood before the latest reply,
 *    the one the front end rejected (the felink session admits only the
 *    stamp of the request that reply answered, which lies within them);
 *  - INTERRUPTED and LOST: at the last completion, the latest time the
 *    run reached;
 *  - PROTOCOL_ERROR: any time up to FE_TIME_MAX, since a breach ends the
 *    run at its own stamp, whatever that is;
 *  - STOP: never.
 */
bool		fe_end_time_valid(const fe_funnel_t *funnel, fe_end_t why,
		    uint64_t time_ns);

/*
 * Record every access and reply to fd, under the identification ident;
 * the stream and the starting snapshot of the header are fe_begin()'s
 * (fe_record_header_t). Called before
 * fe_begin(), which writes the header. Takes ownership of fd, even on
 * failure: the funnel writes END and closes it when the run ends, and
 * closes it when the funnel is freed (a run that has not ended then leaves
 * the recording truncated). END follows only a header: a run that ends
 * before fe_begin() leaves the recording empty, and so does one whose
 * trace allowance cannot admit the header and the two records kept
 * ahead, which fe_begin() charges before it writes anything (the end's
 * recording status then says why). Fails with
 * CM2_ERR_INVALID for an identification that breaks the header's rules,
 * or a call after fe_begin() or a second call.
 */
cm2_status_t	fe_record_start(fe_funnel_t *funnel, int fd,
		    const fe_record_ident_t *ident, cm2_error_t *error);

/*
 * Replay the recording open on fd into funnel, which must not have begun
 * and whose machine must be freshly built from the recording's
 * configuration, cost model and run parameters, or, for a replay from a
 * snapshot, restored from it. The funnel is the starting point: one a
 * finished restore filled replays from the snapshot whose digest it
 * holds (fe_restored_stream()), and any other from power-up. A header
 * that names another configuration, initial FEBI EEPROM, cost model or
 * run parameters than options does, another starting point than the
 * funnel's, or another stream than the restored one, is refused before
 * the first access. Every record goes through fe_access(), fe_yield() and
 * fe_end(), pause requests included, and every reply field and the END
 * record are compared with the recorded ones. Returns CM2_OK if every
 * reply matched and the end was reproduced; otherwise fills *divergence
 * with the first divergence, the truncation point or what is wrong with
 * the recording, and returns CM2_ERR_MISMATCH (diverged or refused),
 * CM2_ERR_INVALID (truncated or invalid) or CM2_ERR_IO. Reads fd only;
 * the caller closes it.
 */
cm2_status_t	fe_replay(fe_funnel_t *funnel, int fd,
		    const fe_replay_options_t *options,
		    fe_divergence_t *divergence);

/*
 * The state of the funnel, for routes. fe_ended() is NULL while the run
 * goes on.
 */
const fe_end_info_t	*fe_ended(const fe_funnel_t *funnel);
uint64_t	fe_last_completion(const fe_funnel_t *funnel);
uint64_t	fe_last_reply(const fe_funnel_t *funnel);
uint32_t	fe_credit(const fe_funnel_t *funnel);
uint8_t		fe_units(const fe_funnel_t *funnel);
const fe_image_t *fe_disconnected_image(const fe_funnel_t *funnel);
fe_posting_range_t fe_posting_range(const fe_funnel_t *funnel);

/* The two times that anchor the time rules (see the top of this file). */
typedef struct fe_times {
	uint64_t	last_completion_ns;
	uint64_t	last_reply_ns;
} fe_times_t;

/* The funnel's two times now. */
fe_times_t	fe_times(const fe_funnel_t *funnel);

/*
 * Whether time_ns lies within the bounds every frame keeps while the
 * stream runs, given its two times and quantum: at least the last
 * completion, and, with a nonzero quantum, at most one quantum after the
 * last reply. fe_time_in_bounds() applies it to the funnel's times now,
 * and fe_end_time_valid() to the times before the latest reply.
 */
bool		fe_time_within(const fe_times_t *times, uint64_t quantum_ns,
		    uint64_t time_ns);
bool		fe_time_in_bounds(const fe_funnel_t *funnel, uint64_t time_ns);

/* Short names, such as "protocol-error", as the result file writes them. */
const char	*fe_end_name(fe_end_t why);
const char	*fe_kind_name(fe_kind_t kind);
const char	*fe_status_name(fe_status_t status);

/*
 * Check a stream the way fe_begin() does: a route of fe_route_t, and a
 * start, quantum and bus timeout of at most FE_TIME_MAX. The recording
 * reader uses it on a header's stream.
 */
cm2_status_t	fe_stream_check(const fe_stream_t *stream, cm2_error_t *error);

/*
 * Check an access the way the funnel does before anything else: kind,
 * width, unit (below units), offset and its alignment, level, data
 * zero-extended to the width, and the posted flag only on a write. The
 * recording reader uses it with FE_MAX_UNITS.
 */
cm2_status_t	fe_access_check(const fe_access_t *access, uint8_t units,
		    cm2_error_t *error);

/*
 * Whether a front end's version string is printable ASCII (0x20 to 0x7e)
 * followed only by NUL bytes, as HELLO and the recording header require.
 */
bool		fe_version_valid(const uint8_t version[FE_VERSION_BYTES]);

#endif /* CM2_FRONTEND_FRONTEND_H */

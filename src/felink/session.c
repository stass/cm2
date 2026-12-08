/* SPDX-License-Identifier: BSD-2-Clause */

/*
 * The felink session (felink/session.h).
 *
 * felink_serve() is one loop: wait for input on felink or the control
 * channel, then act on what came. A request goes to serve_control(); the
 * start of a frame to receive_frame(), which reads the frame whole and
 * checks it (header, payload, the direction, since the machine never
 * receives its own frame types, and the sequence number), and then to
 * the state's handler. Serving translates an access to a unit and an
 * offset and asks the funnel.
 *
 * The session ends a run, or a session that began none, only through
 * end_run(), which keeps the end in the outcome's end record
 * (felink_end_t), unless an end came before it, and then ends the run in
 * the funnel. The funnel also ends a run on its own, in a modeled stop or
 * a breach of the contract; take_funnel_end() takes such an end into the
 * record, named by the frame that caused it, right after each call that
 * can end it, and, named by the funnel's message alone, before any later
 * end and before "ended" is written. So the record always holds the first
 * end, whoever made it and whatever followed, and "ended" says it word for
 * word.
 *
 * Neither writes "ended". report_ended() writes it once the run or
 * the session has ended, and it is called where anything leaves the
 * session: before every frame sent (send_frame()), before every wait of
 * the session's own (session_wait()) and after the loop. So "ended"
 * precedes the reply of the frame that ended the run and every later
 * reply, and never waits on a front end that has gone quiet or stopped
 * reading. The control channel's writer alone waits for room on its own,
 * since "ended" is one of its reports and a report waits only for the
 * program it is for. After each frame the funnel handled,
 * report_time_due() writes the time report the frame made due, before
 * "ended" and the reply. A report that cannot be written is the control
 * channel's end, which ends the run as "end" does, after the frame in
 * hand has been answered.
 *
 * Requests are read while the run goes on. Once the run or the session
 * has ended they are not read at all: a later "end" could change nothing,
 * so a program that keeps sending cannot keep the session from reading
 * BYE. Until then, when felink and the channel are both ready between
 * frames they take turns, a request first unless the last turn was the
 * channel's, so neither can hold the other off. Inside a frame the
 * channel is looked at only while the rest of the frame has not yet
 * arrived, and a request found then is served before the frame is read
 * on, so an "end" reaches a front end that stops inside a frame too.
 * Where such an "end" falls, before or after the frame, depends on how
 * the frame's bytes arrive; the recording captures where it fell, so
 * replay is unaffected.
 *
 * A frame the machine sends goes out whole, or felink is lost on the
 * way (send_bytes()); no state of the session cuts a frame short. The
 * socket calls of both channels go through the control channel's
 * felink_io_t, the system's unless a test stands in.
 *
 * Once the exchange has ended, the front end's clock can no longer be
 * bounded from above, but it never goes back: a BYE in closing must be no
 * earlier than the last time the front end is known to have reached,
 * closing_floor_ns.
 */

#include <sys/types.h>
#include <sys/socket.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <cm2/config.h>
#include <cm2/error.h>
#include <cm2/sha256.h>
#include <cm2/timing.h>

#include "core/inspect_impl.h"
#include "core/internal.h"
#include "felink/control.h"
#include "felink/felink.h"
#include "felink/io.h"
#include "felink/session.h"
#include "frontend/frontend.h"
#include "frontend/recording.h"

/* Bytes read from the socket at once; frames are taken out of them. */
#define RECEIVE_BUFFER_BYTES	4096

typedef enum session_state {
	SESSION_WAITING,	/* for HELLO */
	SESSION_SERVING,
	SESSION_CLOSING,	/* for BYE */
	SESSION_ENDED
} session_state_t;

/* What a wait for input found. */
typedef enum session_input {
	INPUT_FRAME,		/* felink holds the start of a frame */
	INPUT_CONTROL,		/* the control channel is readable */
	INPUT_CLOSED		/* felink ended, or the wait failed */
} session_input_t;

/* What reading the rest of a frame came to. */
typedef enum receive_result {
	RECEIVE_COMPLETE,
	RECEIVE_CLOSED		/* end of file or a read error */
} receive_result_t;

/*
 * Why the control channel ended the run: the "end" request, the channel's
 * own end, or a malformed or misplaced request. The words are what
 * "ended" says for each.
 */
typedef enum control_cause {
	CONTROL_END_REQUEST,
	CONTROL_CHANNEL_CLOSED,
	CONTROL_MALFORMED
} control_cause_t;

/* Whether "ended" gives an end's text, or says none. */
typedef enum ended_text {
	ENDED_GIVES_TEXT,
	ENDED_SAYS_NONE		/* the program asked, or the front end exited */
} ended_text_t;

/* Which side one of the session's waits found ready. */
typedef struct session_ready {
	bool	felink;
	bool	control;	/* never while requests are not read */
} session_ready_t;

/* What one read into the receive buffer gave. */
typedef enum fill_result {
	FILL_BYTES,		/* the buffer holds new bytes */
	FILL_NOTHING_YET,	/* none now: wait, or read again */
	FILL_CLOSED		/* end of file or a read error */
} fill_result_t;

typedef struct session {
	fe_funnel_t		*funnel;
	const felink_launch_t	*launch;
	const felink_io_t	*io;
	felink_control_t	*control;
	felink_outcome_t	*outcome;
	/*
	 * The sequence number of the frame being received or handled; it
	 * moves on once that frame has been handled, so a frame is named by
	 * its own number whatever breaks it.
	 */
	uint64_t		 frame_seq;
	/* The next time report is due when the last completion reaches it. */
	uint64_t		 next_report_ns;
	/* In closing: the latest time the front end's clock has reached. */
	uint64_t		 closing_floor_ns;
	/*
	 * The stamp of the request the latest REPLY answered, valid while
	 * reply_rejectable: until the next frame, which says the front end
	 * accepted that reply. It is the one stamp a DETACH may carry.
	 */
	uint64_t		 rejectable_stamp_ns;
	size_t			 buffer_start;	/* unread bytes of buffer */
	size_t			 buffer_end;
	session_state_t		 state;
	int			 fd;
	/* What ended felink without BYE: an error, or 0 for end of file. */
	int			 felink_errno;
	uint16_t		 minor;		/* negotiated */
	/* Something broke the clock's bounds: even BYE leaves it unclean. */
	bool			 clock_tainted;
	/*
	 * The latest frame was answered by a REPLY a DETACH may reject. Set
	 * by send_reply(); serve_frame() is the only place that clears it.
	 */
	bool			 reply_rejectable;
	bool			 ended_reported;
	bool			 observer_ended;	/* ended was called */
	/* The last wait served the channel: felink goes first if ready. */
	bool			 felink_turn;
	uint8_t			 buffer[RECEIVE_BUFFER_BYTES];
	uint8_t			 frame_bytes[FELINK_MAX_FRAME_BYTES];
} session_t;

static void	accept_hello(session_t *session, const felink_frame_t *frame);
static bool	await_frame_bytes(session_t *session);
static session_input_t await_input(session_t *session);
static bool	await_room(session_t *session);
static cm2_status_t check_launch(const fe_funnel_t *funnel,
		    const felink_launch_t *launch, cm2_error_t *error);
static void	close_malformed(session_t *session, const char *format, ...)
		    CM2_PRINTFLIKE(2, 3);
static const char *detach_meaning(felink_detach_reason_t reason);
static void	diagnose(const session_t *session, const char *format, ...)
		    CM2_PRINTFLIKE(2, 3);
static void	end_by_control(session_t *session, control_cause_t cause);
static const char *end_reason(const session_t *session, fe_end_t why);
static void	end_run(session_t *session, fe_end_t why, uint64_t time_ns,
		    ended_text_t ended, const char *format, ...)
		    CM2_PRINTFLIKE(5, 6);
static fill_result_t fill_buffer(session_t *session);
static void	handle_bye(session_t *session, const felink_frame_t *frame);
static void	handle_detach(session_t *session, const felink_frame_t *frame,
		    bool reply_rejectable);
static void	handle_frame(session_t *session, const felink_frame_t *frame);
static void	handle_hello(session_t *session, const felink_frame_t *frame);
static void	lose_channel(session_t *session);
static void	lose_felink(session_t *session, int error);
static uint64_t	next_multiple_after(uint64_t time_ns, uint64_t interval_ns);
static void	notify_ended(session_t *session);
static receive_result_t read_bytes(session_t *session, uint8_t *bytes,
		    size_t length);
static bool	receive_frame(session_t *session, felink_frame_t *frame);
static void	record_end(session_t *session, const char *reason,
		    ended_text_t ended, const char *text);
static void	refuse_hello(session_t *session, const felink_frame_t *frame,
		    felink_hello_status_t status, felink_hello_field_t field,
		    const char *format, ...) CM2_PRINTFLIKE(5, 6);
static void	report_ended(session_t *session);
static void	report_time_due(session_t *session, bool ended_before);
static bool	requests_are_read(const session_t *session);
static bool	run_has_ended(const session_t *session);
static void	send_bytes(session_t *session, const uint8_t *bytes,
		    size_t length);
static void	send_frame(session_t *session, const felink_frame_t *frame);
static void	send_answer(session_t *session,
		    const felink_frame_t *request, const fe_reply_t *reply,
		    bool ended_before);
static void	send_reply(session_t *session, const felink_frame_t *request,
		    const fe_reply_t *reply);
static void	serve_access(session_t *session, const felink_frame_t *frame);
static void	serve_control(session_t *session);
static void	serve_frame(session_t *session, const felink_frame_t *frame);
static void	serve_yield(session_t *session, const felink_frame_t *frame);
static int	session_wait(session_t *session, short felink_events,
		    int timeout_ms, session_ready_t *ready);
static void	take_funnel_end(session_t *session,
		    const felink_frame_t *frame);
static void	take_request(session_t *session, felink_request_t request);
static bool	translate_access(session_t *session,
		    const felink_access_t *wire, fe_access_t *access);

/*
 * The window is the configured units' blocks, each 64 KB above the last
 * from febi-vme-base, answering the one modifier febi-vme-am, which the
 * configuration's rules hold below 64.
 */
cm2_status_t
felink_machine_facts(const cm2_config_t *config, uint32_t cost_model_version,
    felink_machine_t *machine, cm2_error_t *error)
{
	cm2_frontend_timing_t timing;
	cm2_status_t status;

	status = cm2_cost_model_frontend(cost_model_version, &timing, error);
	if (status != CM2_OK)
		return (status);
	if (config->febi_vme_am >= 64)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "felink: address modifier %u out of range",
		    config->febi_vme_am));

	bzero(machine, sizeof(*machine));
	machine->am_mask = UINT64_C(1) << config->febi_vme_am;
	machine->quantum_ns = timing.quantum_ns;
	machine->base = config->febi_vme_base;
	machine->size = config->febi_units * FE_UNIT_BYTES;
	return (CM2_OK);
}

cm2_status_t
felink_serve(int fd, fe_funnel_t *funnel, const felink_launch_t *launch,
    felink_outcome_t *outcome, cm2_error_t *error)
{
	felink_frame_t frame;
	session_t session;
	cm2_status_t status;

	bzero(outcome, sizeof(*outcome));
	status = check_launch(funnel, launch, error);
	if (status == CM2_OK && (fcntl(fd, F_GETFL) & O_NONBLOCK) == 0)
		status = cm2_error_set(error, CM2_ERR_INVALID, "felink: the "
		    "descriptor is not non-blocking");
	if (status != CM2_OK) {
		if (launch->record_fd >= 0)
			(void)close(launch->record_fd);
		return (status);
	}

	bzero(&session, sizeof(session));
	session.funnel = funnel;
	session.launch = launch;
	session.io = launch->control->io;
	session.control = launch->control;
	session.outcome = outcome;
	session.frame_seq = 1;
	session.state = SESSION_WAITING;
	session.fd = fd;

	while (session.state != SESSION_ENDED) {
		/*
		 * A report that could not be written, by the session or by its
		 * caller, ended the channel, which ends the run as "end" does.
		 */
		if (felink_control_write_failed(session.control))
			end_by_control(&session, CONTROL_CHANNEL_CLOSED);
		if (session.state == SESSION_ENDED)
			break;

		switch (await_input(&session)) {
		case INPUT_CONTROL:
			serve_control(&session);
			break;
		case INPUT_FRAME:
			if (receive_frame(&session, &frame)) {
				handle_frame(&session, &frame);
				session.frame_seq++;
			}
			break;
		case INPUT_CLOSED:
			lose_channel(&session);
			break;
		}
		notify_ended(&session);
	}
	report_ended(&session);
	notify_ended(&session);

	/* A session that kept its recording descriptor never began. */
	if (!outcome->accepted && launch->record_fd >= 0)
		(void)close(launch->record_fd);
	return (CM2_OK);
}

/*
 * The launch's window must be whole 64 KB units inside the 32-bit address
 * space, the funnel's units exactly, so every translated address and
 * every posting window is exact; and the timer and the quantum must be
 * real ones.
 */
static cm2_status_t
check_launch(const fe_funnel_t *funnel, const felink_launch_t *launch,
    cm2_error_t *error)
{
	const felink_machine_t *machine = &launch->machine;
	uint64_t window_end;

	window_end = (uint64_t)machine->base + machine->size;
	if (machine->base % FE_UNIT_BYTES != 0 ||
	    machine->size != (uint64_t)fe_units(funnel) * FE_UNIT_BYTES ||
	    window_end > UINT64_C(1) << 32)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "felink launch: window 0x%08x size 0x%x is not the "
		    "funnel's %u units of 64 KB inside the address space",
		    machine->base, machine->size, fe_units(funnel)));
	if (machine->quantum_ns == 0 || launch->bus_timeout_ns == 0 ||
	    machine->quantum_ns > FELINK_TIME_MAX ||
	    launch->bus_timeout_ns > FELINK_TIME_MAX ||
	    launch->report_interval_ns > FELINK_TIME_MAX)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "felink launch: quantum and bus timeout must be nonzero "
		    "times, and the report interval a time"));
	if (launch->control == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "felink launch: no control channel"));
	if (launch->record_fd >= 0 && launch->record_ident == NULL)
		return (cm2_error_set(error, CM2_ERR_INVALID,
		    "felink launch: a recording without an identification"));
	if (launch->record_fd >= 0)
		return (fe_record_ident_check(launch->record_ident, error));
	return (CM2_OK);
}

/*
 * Wait until felink holds the start of a frame or the control channel
 * holds bytes, in one wait on both (session_wait()). When both are ready
 * they take turns: the channel first, so an "end" sent before a frame
 * reaches the frame, unless the last wait served the channel, so a
 * program that keeps sending cannot hold felink off. Bytes already
 * buffered count as the start of a frame, after a look at the channel
 * that does not wait.
 */
static session_input_t
await_input(session_t *session)
{
	session_ready_t ready;
	bool buffered, felink_ready;

	for (;;) {
		buffered = session->buffer_start < session->buffer_end;
		if (session_wait(session, POLLIN, buffered ? 0 : -1,
		    &ready) < 0) {
			if (errno == EINTR)
				continue;
			session->felink_errno = errno;
			return (INPUT_CLOSED);
		}
		felink_ready = buffered || ready.felink;
		if (ready.control && !(felink_ready && session->felink_turn)) {
			session->felink_turn = true;
			return (INPUT_CONTROL);
		}
		if (!felink_ready)
			continue;
		session->felink_turn = false;
		if (buffered)
			return (INPUT_FRAME);
		switch (fill_buffer(session)) {
		case FILL_BYTES:
			return (INPUT_FRAME);
		case FILL_NOTHING_YET:
			continue;
		case FILL_CLOSED:
			return (INPUT_CLOSED);
		}
	}
}

/*
 * One read of felink into the empty receive buffer: new bytes, nothing
 * yet (the socket is non-blocking, or the read was interrupted), or
 * felink's end, with felink_errno set to the read's error, or 0 for end
 * of file.
 */
static fill_result_t
fill_buffer(session_t *session)
{
	ssize_t got;

	got = session->io->recv(session->io->context, session->fd,
	    session->buffer, sizeof(session->buffer));
	if (got > 0) {
		session->buffer_start = 0;
		session->buffer_end = (size_t)got;
		return (FILL_BYTES);
	}
	if (got < 0 && (errno == EINTR || felink_io_would_block(errno)))
		return (FILL_NOTHING_YET);
	session->felink_errno = got < 0 ? errno : 0;
	return (FILL_CLOSED);
}

/*
 * Requests are read while the run goes on and the channel can still
 * give them: once the run or the session has ended, none could change
 * anything.
 */
static bool
requests_are_read(const session_t *session)
{
	return (felink_control_reading(session->control) &&
	    !run_has_ended(session));
}

/*
 * One read of the control channel, at most a line's worth, then the
 * requests it completed, in order, while the run goes on, then what
 * stopped them: no whole line yet, the run's end, a malformed or
 * misplaced request, which is shown on the diagnostics and ends the run
 * as "end" does, or the channel's end, which does too.
 */
static void
serve_control(session_t *session)
{
	char shown[FELINK_CONTROL_WORD_MAX];
	felink_request_t request;
	felink_control_line_t line;

	felink_control_receive(session->control);
	line = FELINK_LINE_NONE;
	while (!run_has_ended(session)) {
		line = felink_control_next(session->control, &request);
		if (line != FELINK_LINE_REQUEST)
			break;
		take_request(session, request);
	}

	switch (line) {
	case FELINK_LINE_NONE:
	case FELINK_LINE_REQUEST:
		return;
	case FELINK_LINE_MALFORMED:
		felink_control_shown(session->control, shown);
		diagnose(session, "malformed control request: %s", shown);
		end_by_control(session, CONTROL_MALFORMED);
		return;
	case FELINK_LINE_CLOSED:
		end_by_control(session, CONTROL_CHANNEL_CLOSED);
		return;
	}
}

/*
 * One well-formed request, read while the run goes on. "end" ends the
 * run. pause and check need a snapshot file or a pause that this session
 * was not started with, so each is out of its place and refused, which
 * makes it the malformed request serve_control() then reads.
 */
static void
take_request(session_t *session, felink_request_t request)
{
	if (request == FELINK_REQUEST_END)
		end_by_control(session, CONTROL_END_REQUEST);
	else
		felink_control_refuse(session->control, request);
}

/*
 * Whether the run has ended, or the session has ended without one: the
 * funnel says, since every end goes through end_run(), which ends the
 * funnel's run also before a stream has begun.
 */
static bool
run_has_ended(const session_t *session)
{
	return (fe_ended(session->funnel) != NULL);
}

/*
 * The control channel ended the run. Before HELLO there is no exchange to
 * keep, so felink is shut down at once and the session ends without a
 * stream. While serving, the run ends at the last completion; the frame
 * in hand, if any, has been answered or is being sent, every later frame
 * that awaits a reply gets DISCONNECT, and the session reads on for BYE.
 * Once the run has ended, an end changes nothing; the session's own loop
 * still calls this when a report cannot be written, at any time. "ended"
 * has text none after "end", and names the cause otherwise.
 */
static void
end_by_control(session_t *session, control_cause_t cause)
{
	static const char *const cause_text[] = {
		[CONTROL_END_REQUEST] = "the program asked to end",
		[CONTROL_CHANNEL_CLOSED] = "control channel closed",
		[CONTROL_MALFORMED] = "malformed control request",
	};

	if (run_has_ended(session))
		return;
	end_run(session, FE_END_INTERRUPTED,
	    fe_last_completion(session->funnel),
	    cause == CONTROL_END_REQUEST ? ENDED_SAYS_NONE : ENDED_GIVES_TEXT,
	    "%s", cause_text[cause]);
	if (session->state == SESSION_WAITING) {
		(void)shutdown(session->fd, SHUT_RDWR);
		session->state = SESSION_ENDED;
	}
}

/*
 * One frame, wholly checked: the header, a frame type the front end
 * sends, the payload and the sequence number. Returns false when there is
 * no frame to act on; the session has then ended or been closed.
 */
static bool
receive_frame(session_t *session, felink_frame_t *frame)
{
	felink_header_t header;
	receive_result_t result;
	cm2_error_t error;
	size_t payload_bytes;

	result = read_bytes(session, session->frame_bytes, FELINK_HEADER_BYTES);
	if (result == RECEIVE_CLOSED) {
		lose_channel(session);
		return (false);
	}

	cm2_error_clear(&error);
	if (felink_decode_header(session->frame_bytes, &header, &error) !=
	    CM2_OK) {
		close_malformed(session, "%s", error.message);
		return (false);
	}
	if (header.type == FELINK_HELLO_REPLY || header.type == FELINK_REPLY) {
		close_malformed(session, "the front end sent a %s frame",
		    felink_type_name((uint8_t)header.type));
		return (false);
	}

	payload_bytes = header.length - FELINK_HEADER_BYTES;
	result = read_bytes(session, session->frame_bytes +
	    FELINK_HEADER_BYTES, payload_bytes);
	if (result == RECEIVE_CLOSED) {
		lose_channel(session);
		return (false);
	}

	if (felink_decode(&header, session->frame_bytes, session->minor,
	    frame, &error) != CM2_OK) {
		close_malformed(session, "%s", error.message);
		return (false);
	}
	if (frame->seq != session->frame_seq) {
		close_malformed(session, "%s with sequence number %llu, "
		    "expected %llu", felink_type_name((uint8_t)frame->type),
		    (unsigned long long)frame->seq,
		    (unsigned long long)session->frame_seq);
		return (false);
	}
	return (true);
}

/* A checked frame, by the session's state. */
static void
handle_frame(session_t *session, const felink_frame_t *frame)
{
	switch (session->state) {
	case SESSION_WAITING:
		handle_hello(session, frame);
		return;
	case SESSION_SERVING:
		serve_frame(session, frame);
		return;
	case SESSION_CLOSING:
		if (frame->type == FELINK_BYE) {
			handle_bye(session, frame);
			return;
		}
		close_malformed(session, "a %s frame (sequence %llu) after "
		    "the exchange ended", felink_type_name((uint8_t)frame->type),
		    (unsigned long long)frame->seq);
		return;
	case SESSION_ENDED:
		return;
	}
}

/*
 * HELLO, first and once, in the order of cm2-qemu
 * docs/interop/vme-remote.rst, Validation. The codec has checked the header
 * and, for major 1, every field's rule. Another major is refused with status
 * 1 before any other field counts. Then each value the machine must accept is
 * compared in offset order, and the first that differs is refused with status
 * 2 naming its offset: the flags, which are zero for a session started
 * without a restored stream (RESUME comes with -r); the window and its
 * address modifiers, which the configuration gives; the bus timer serve was
 * started with; and the quantum the cost model gives. The start time is the
 * machine's to check only when it resumes a stream, so any valid one is
 * accepted here.
 *
 * Any instruction time is accepted, 0 included, which a front end that
 * counts no instructions reports. The rate belongs to the front-end
 * machine, and the CM computes nothing from it: every stamp is already a
 * time on the front end's clock. The stream and the recording's header
 * keep it as HELLO brought it.
 */
static void
handle_hello(session_t *session, const felink_frame_t *frame)
{
	const felink_machine_t *machine = &session->launch->machine;
	const felink_launch_t *launch = session->launch;
	const felink_hello_t *hello = &frame->u.hello;

	if (frame->type != FELINK_HELLO) {
		close_malformed(session, "the first frame is %s, not HELLO",
		    felink_type_name((uint8_t)frame->type));
		return;
	}
	bcopy(hello->version, session->outcome->version, FE_VERSION_BYTES);

	if (hello->major != FELINK_MAJOR) {
		refuse_hello(session, frame, FELINK_REFUSED_MAJOR,
		    FELINK_FIELD_NONE, "major: front end %u, machine %u",
		    hello->major, FELINK_MAJOR);
		return;
	}
	if (hello->flags != 0) {
		refuse_hello(session, frame, FELINK_REFUSED_FIELD,
		    FELINK_FIELD_FLAGS, "flags: front end 0x%02x, machine 0x00",
		    hello->flags);
		return;
	}
	if (hello->am_mask != machine->am_mask) {
		refuse_hello(session, frame, FELINK_REFUSED_FIELD,
		    FELINK_FIELD_AM_MASK,
		    "am_mask: front end 0x%016llx, machine 0x%016llx",
		    (unsigned long long)hello->am_mask,
		    (unsigned long long)machine->am_mask);
		return;
	}
	if (hello->base != machine->base) {
		refuse_hello(session, frame, FELINK_REFUSED_FIELD,
		    FELINK_FIELD_BASE, "base: front end %u, machine %u",
		    hello->base, machine->base);
		return;
	}
	if (hello->size != machine->size) {
		refuse_hello(session, frame, FELINK_REFUSED_FIELD,
		    FELINK_FIELD_SIZE, "size: front end %u, machine %u",
		    hello->size, machine->size);
		return;
	}
	if (hello->bus_timeout_ns != launch->bus_timeout_ns) {
		refuse_hello(session, frame, FELINK_REFUSED_FIELD,
		    FELINK_FIELD_BUS_TIMEOUT,
		    "bus_timeout_ns: front end %llu, -E %llu",
		    (unsigned long long)hello->bus_timeout_ns,
		    (unsigned long long)launch->bus_timeout_ns);
		return;
	}
	if (hello->quantum_ns != machine->quantum_ns) {
		refuse_hello(session, frame, FELINK_REFUSED_FIELD,
		    FELINK_FIELD_QUANTUM,
		    "quantum_ns: front end %llu, machine %llu",
		    (unsigned long long)hello->quantum_ns,
		    (unsigned long long)machine->quantum_ns);
		return;
	}
	accept_hello(session, frame);
}

/*
 * A refusal says the machine's major and a minor, the status and the
 * refused field, and nothing after it. The front end cannot start, so
 * the session ends here, without a stream: the end is noted before the
 * refusal goes out, so a request served while it is sent finds the
 * session ended and cannot become the first end.
 */
static void
refuse_hello(session_t *session, const felink_frame_t *frame,
    felink_hello_status_t status, felink_hello_field_t field,
    const char *format, ...)
{
	char message[CM2_ERROR_MESSAGE_MAX], refused[32];
	felink_frame_t reply;
	va_list arguments;
	uint16_t minor;

	va_start(arguments, format);
	(void)vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);

	/*
	 * A refusal of the major names the version the machine speaks, its
	 * highest minor under FELINK_MAJOR; a refusal of a value names the
	 * minor it would have used, the lower of the two.
	 */
	if (status == FELINK_REFUSED_MAJOR)
		minor = FELINK_MINOR;
	else if (frame->u.hello.minor < FELINK_MINOR)
		minor = frame->u.hello.minor;
	else
		minor = FELINK_MINOR;
	bzero(&reply, sizeof(reply));
	reply.seq = frame->seq;
	reply.type = FELINK_HELLO_REPLY;
	reply.u.hello_reply.major = FELINK_MAJOR;
	reply.u.hello_reply.minor = minor;
	reply.u.hello_reply.status = status;
	reply.u.hello_reply.field = field;

	session->outcome->refused = true;
	session->outcome->refusal = status;
	session->outcome->refused_field = field;
	/* No stream began, so "ended" says not-begun, not the reason. */
	if (field == FELINK_FIELD_NONE)
		(void)snprintf(refused, sizeof(refused), "status %u",
		    (unsigned int)status);
	else
		(void)snprintf(refused, sizeof(refused), "status %u, field %u",
		    (unsigned int)status, (unsigned int)field);
	end_run(session, FE_END_PROTOCOL_ERROR, 0, ENDED_GIVES_TEXT,
	    "HELLO refused with %s: %s", refused, message);
	session->state = SESSION_ENDED;
	send_frame(session, &reply);
}

/*
 * Accepting begins a full-system stream at HELLO's start, with the lower
 * of the two minors and posting only if both the registry and that minor
 * allow it, and hands the front end the disconnected image before
 * anything can fail; the funnel records the image's selection when the
 * run ends other than by BYE. The session serves before HELLO_REPLY goes
 * out, since a request seen while it is sent ends a run that has begun,
 * and the launch hears of the beginning first (felink_launch_t.began).
 */
static void
accept_hello(session_t *session, const felink_frame_t *frame)
{
	const felink_launch_t *launch = session->launch;
	const felink_hello_t *hello = &frame->u.hello;
	felink_hello_reply_t *answer;
	fe_record_ident_t ident;
	fe_posting_range_t range;
	felink_frame_t reply;
	fe_stream_t stream;
	fe_reply_t initial;
	cm2_error_t error;

	session->minor = hello->minor < FELINK_MINOR ? hello->minor :
	    FELINK_MINOR;
	stream = (fe_stream_t){
		.start_ns = hello->start_ns,
		.quantum_ns = hello->quantum_ns,
		.bus_timeout_ns = hello->bus_timeout_ns,
		.instruction_ns = hello->instruction_ns,
		.route = FE_ROUTE_FULL_SYSTEM,
		.posting = launch->posting && session->minor >= 1,
	};

	cm2_error_clear(&error);
	if (launch->record_fd >= 0) {
		ident = *launch->record_ident;
		ident.felink_major = FELINK_MAJOR;
		ident.felink_minor = session->minor;
		bcopy(hello->version, ident.version, FE_VERSION_BYTES);
		if (fe_record_start(session->funnel, launch->record_fd, &ident,
		    &error) != CM2_OK)
			cm2_fatal("felink: a checked recording did not start: "
			    "%s", error.message);
	}
	if (fe_begin(session->funnel, &stream, &initial, &error) != CM2_OK)
		cm2_fatal("felink: the session's stream did not begin: %s",
		    error.message);
	take_funnel_end(session, frame);
	session->outcome->accepted = true;
	session->outcome->minor = session->minor;
	session->state = SESSION_SERVING;
	if (launch->began != NULL)
		launch->began(launch->context);
	if (launch->report_interval_ns != 0)
		session->next_report_ns = next_multiple_after(stream.start_ns,
		    launch->report_interval_ns);

	bzero(&reply, sizeof(reply));
	reply.seq = frame->seq;
	reply.type = FELINK_HELLO_REPLY;
	answer = &reply.u.hello_reply;
	answer->major = FELINK_MAJOR;
	answer->minor = session->minor;
	answer->status = FELINK_ACCEPTED;
	answer->image = *fe_disconnected_image(session->funnel);
	if (initial.status == FE_OK) {
		answer->irq_levels = initial.irq_levels;
		answer->credit = initial.credit;
	}
	if (stream.posting) {
		range = fe_posting_range(session->funnel);
		answer->window_count = fe_units(session->funnel);
		for (uint8_t unit = 0; unit < answer->window_count; unit++) {
			answer->windows[unit].base = launch->machine.base +
			    unit * FE_UNIT_BYTES + range.first;
			answer->windows[unit].size = range.size;
		}
	}
	send_frame(session, &reply);
}

/*
 * Every frame while serving comes here, so here alone a frame ends the
 * window in which the latest REPLY may be rejected: whatever the frame
 * is, the front end sent it after that reply. Only a DETACH, which must
 * come first, uses the window; a REPLY sent for this frame opens the
 * next (send_reply()).
 */
static void
serve_frame(session_t *session, const felink_frame_t *frame)
{
	/* Captured first: a DETACH asks about the window before this frame. */
	bool reply_rejectable = session->reply_rejectable;

	session->reply_rejectable = false;
	switch (frame->type) {
	case FELINK_ACCESS:
		serve_access(session, frame);
		return;
	case FELINK_YIELD:
		serve_yield(session, frame);
		return;
	case FELINK_DETACH:
		handle_detach(session, frame, reply_rejectable);
		return;
	case FELINK_BYE:
		handle_bye(session, frame);
		return;
	case FELINK_HELLO:
	case FELINK_HELLO_REPLY:
	case FELINK_REPLY:
		break;
	}
	close_malformed(session, "a %s frame while serving",
	    felink_type_name((uint8_t)frame->type));
}

/*
 * A posted write after the run has ended is dropped, but it still counts
 * against the credit the front end last received; one beyond it is
 * malformed.
 */
static void
serve_access(session_t *session, const felink_frame_t *frame)
{
	fe_access_t access;
	fe_reply_t reply;
	bool ended_before;

	if (!translate_access(session, &frame->u.access, &access))
		return;
	ended_before = fe_ended(session->funnel) != NULL;
	if (access.posted && ended_before && fe_credit(session->funnel) == 0) {
		close_malformed(session, "a posted write beyond the credit, "
		    "after the run ended");
		return;
	}

	(void)fe_access(session->funnel, &access, &reply);
	take_funnel_end(session, frame);
	report_time_due(session, ended_before);
	if (access.posted)
		return;
	send_answer(session, frame, &reply, ended_before);
}

/*
 * A yield. This session takes no pause request, so no yield asks to
 * stop; whether the front end could have stopped is recorded all the
 * same.
 */
static void
serve_yield(session_t *session, const felink_frame_t *frame)
{
	fe_reply_t reply;
	bool ended_before;

	ended_before = fe_ended(session->funnel) != NULL;
	(void)fe_yield(session->funnel, frame->u.yield.stamp_ns,
	    frame->u.yield.pausable, false, &reply);
	take_funnel_end(session, frame);
	report_time_due(session, ended_before);
	send_answer(session, frame, &reply, ended_before);
}

/*
 * The time report a frame the funnel has handled made due, before its
 * reply: when the last completion has reached the next multiple of the
 * interval, one report covering every multiple passed. A frame handled
 * after the run ended makes none, so none follows "ended". A report that
 * failed ended the channel, and with it the run, after this frame.
 */
static void
report_time_due(session_t *session, bool ended_before)
{
	uint64_t interval_ns = session->launch->report_interval_ns;
	uint64_t last_completion_ns;

	last_completion_ns = fe_last_completion(session->funnel);
	if (interval_ns != 0 && !ended_before &&
	    last_completion_ns >= session->next_report_ns) {
		(void)felink_control_report_time(session->control,
		    last_completion_ns);
		session->next_report_ns = next_multiple_after(
		    last_completion_ns, interval_ns);
	}
}

/*
 * The first multiple of interval_ns after time_ns. Both are at most
 * 2^63 - 1, so the result, at most their sum, does not wrap.
 */
static uint64_t
next_multiple_after(uint64_t time_ns, uint64_t interval_ns)
{
	return ((time_ns / interval_ns + 1) * interval_ns);
}

/*
 * A read or write at VME address a, under a modifier the window answers,
 * reaches unit (a - base) / 64 KB at offset (a - base) % 64 KB. The window
 * is exactly the configured units, so the unit is always one of them. An
 * acknowledge carries its level and a reset nothing.
 */
static bool
translate_access(session_t *session, const felink_access_t *wire,
    fe_access_t *access)
{
	const felink_launch_t *launch = session->launch;
	uint64_t window_offset;

	bzero(access, sizeof(*access));
	access->stamp_ns = wire->stamp_ns;
	access->kind = wire->kind;
	access->width = wire->width;
	access->level = wire->level;
	access->data = wire->data;
	access->posted = wire->posted;
	if (wire->kind != FE_READ && wire->kind != FE_WRITE)
		return (true);

	if (((launch->machine.am_mask >> wire->am) & 1) == 0) {
		close_malformed(session, "address "
		    "modifier 0x%02x is not one the window answers", wire->am);
		return (false);
	}
	window_offset = (uint64_t)wire->address - launch->machine.base;
	if (wire->address < launch->machine.base ||
	    window_offset + wire->width > launch->machine.size) {
		close_malformed(session, "address "
		    "0x%08x is outside the window", wire->address);
		return (false);
	}
	access->unit = (uint8_t)(window_offset / FE_UNIT_BYTES);
	access->offset = (uint32_t)(window_offset % FE_UNIT_BYTES);
	return (true);
}

/*
 * DETACH: the front end rejected the latest REPLY and serves the
 * disconnected image from now on. A DETACH rejects the reply just sent,
 * before any other frame, and carries the stamp of the request that reply
 * answered (vme-remote.rst, DETACH); reply_rejectable says no frame came
 * between. No earlier completion or posted write is later than that
 * stamp, so the front end's clock was at it, and a BYE must come no
 * earlier.
 *
 * Any other DETACH is a breach: the run ends with a protocol error and
 * the clock is unclean, whatever BYE then says; the DETACH's stamp is
 * not trusted, so BYE's floor is the last completion.
 */
static void
handle_detach(session_t *session, const felink_frame_t *frame,
    bool reply_rejectable)
{
	const felink_detach_t *detach = &frame->u.detach;
	char breach[CM2_ERROR_MESSAGE_MAX];

	session->state = SESSION_CLOSING;
	if (reply_rejectable &&
	    detach->stamp_ns == session->rejectable_stamp_ns) {
		/*
		 * fe_end() aborts (cm2_fatal) on a DETACHED end outside the
		 * bounds as they stood before the latest reply
		 * (fe_end_time_valid()). This stamp lies within them: the
		 * funnel admitted the request at it under exactly those
		 * bounds, which its delivery then saved (note_delivery()).
		 */
		end_run(session, FE_END_DETACHED, detach->stamp_ns,
		    ENDED_GIVES_TEXT, "reason %u: %s",
		    (unsigned int)detach->reason,
		    detach_meaning(detach->reason));
		session->closing_floor_ns = detach->stamp_ns;
		return;
	}

	if (reply_rejectable)
		(void)snprintf(breach, sizeof(breach), "stamped %llu ns, not "
		    "%llu ns, the stamp of the request whose reply it rejects",
		    (unsigned long long)detach->stamp_ns,
		    (unsigned long long)session->rejectable_stamp_ns);
	else
		(void)snprintf(breach, sizeof(breach), "it does not directly "
		    "follow a REPLY, so it rejects none");
	end_run(session, FE_END_PROTOCOL_ERROR,
	    fe_last_completion(session->funnel), ENDED_GIVES_TEXT,
	    "DETACH %llu: %s", (unsigned long long)frame->seq, breach);
	session->clock_tainted = true;
	session->closing_floor_ns = fe_last_completion(session->funnel);
}

/* What each DETACH reason says the front end found wrong in a reply. */
static const char *
detach_meaning(felink_detach_reason_t reason)
{
	switch (reason) {
	case FELINK_DETACH_FIELD:
		return ("a field broke its rule");
	case FELINK_DETACH_SEQUENCE:
		return ("the sequence number was wrong");
	case FELINK_DETACH_COMPLETION:
		return ("a completion outside the stamp-to-deadline range");
	case FELINK_DETACH_PAUSE:
		return ("PAUSE on a reply to a frame other than a pausable "
		    "YIELD");
	}
	return ("unknown");
}

/*
 * BYE, the front end's last frame. While the machine still serves, the
 * front end's clock cannot pass the next yield, so BYE keeps the bounds
 * of every frame. Once the exchange has ended the guest may have run on,
 * and BYE need only be no earlier than the last time the front end's
 * clock is known to have reached. A BYE outside its bounds ends the clock
 * uncleanly, so a bad clock never reaches a session's high-water mark;
 * so does anything that broke the clock's bounds before it. This is the
 * one place the outcome's clock_clean is set.
 */
static void
handle_bye(session_t *session, const felink_frame_t *frame)
{
	uint64_t final_ns = frame->u.bye.final_ns;
	bool serving = session->state == SESSION_SERVING;
	bool in_bounds;

	if (serving)
		in_bounds = fe_end_time_valid(session->funnel, FE_END_EXIT,
		    final_ns);
	else
		in_bounds = final_ns >= session->closing_floor_ns;

	session->outcome->have_final = true;
	session->outcome->final_ns = final_ns;
	session->outcome->clock_clean = in_bounds && !session->clock_tainted;
	session->state = SESSION_ENDED;
	if (!in_bounds) {
		end_run(session, FE_END_PROTOCOL_ERROR,
		    fe_last_completion(session->funnel), ENDED_GIVES_TEXT,
		    "BYE %llu: its clock %llu ns breaks its bounds",
		    (unsigned long long)frame->seq,
		    (unsigned long long)final_ns);
		return;
	}
	/*
	 * A BYE while serving is the front end exiting, which ends the run
	 * unless something ended it already. In closing the run has ended:
	 * the DISCONNECT or the DETACH that began closing came from its end.
	 */
	if (serving)
		end_run(session, FE_END_EXIT, final_ns, ENDED_SAYS_NONE,
		    "the front end exited");
}

/*
 * A frame that cannot be trusted ends the run and the channel at once,
 * with no reply: its sequence number may be wrong too. Once "ended" has
 * gone out, it cannot name the frame, so the diagnostics do.
 */
static void
close_malformed(session_t *session, const char *format, ...)
{
	char message[CM2_ERROR_MESSAGE_MAX];
	va_list arguments;

	va_start(arguments, format);
	(void)vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);

	if (session->ended_reported)
		diagnose(session, "malformed frame: %s", message);
	end_run(session, FE_END_PROTOCOL_ERROR,
	    fe_last_completion(session->funnel), ENDED_GIVES_TEXT,
	    "frame %llu: %s", (unsigned long long)session->frame_seq, message);
	(void)shutdown(session->fd, SHUT_RDWR);
	session->clock_tainted = true;
	session->state = SESSION_ENDED;
}

/*
 * felink ended without BYE: at end of file, or with the error of a read,
 * a send or a wait.
 */
static void
lose_channel(session_t *session)
{
	uint64_t time_ns = fe_last_completion(session->funnel);

	if (session->felink_errno != 0)
		end_run(session, FE_END_LOST, time_ns, ENDED_GIVES_TEXT, "%s",
		    strerror(session->felink_errno));
	else if (session->state == SESSION_WAITING)
		end_run(session, FE_END_LOST, time_ns, ENDED_GIVES_TEXT,
		    "end of file before HELLO");
	else
		end_run(session, FE_END_LOST, time_ns, ENDED_GIVES_TEXT,
		    "end of file without BYE");
	session->clock_tainted = true;
	session->state = SESSION_ENDED;
}

/*
 * A send or a wait to send failed with error: felink is shut down and
 * lost, as at end of file, with the error as the end's text.
 */
static void
lose_felink(session_t *session, int error)
{
	session->felink_errno = error;
	(void)shutdown(session->fd, SHUT_RDWR);
	lose_channel(session);
}

/* The END reason why, as "ended" says it, or not-begun before a stream. */
static const char *
end_reason(const session_t *session, fe_end_t why)
{
	return (session->outcome->accepted ? fe_end_name(why) :
	    FE_OBSERVER_NOT_BEGUN);
}

/*
 * The one way the session ends a run, or a session that began no stream:
 * keep the end in the record unless one came before it, the funnel's
 * included, then end the run in the funnel at time_ns for why, which
 * changes nothing once it has ended. The funnel takes an end before its
 * stream has begun too, and records nothing for it; "ended" then says
 * not-begun, whatever why is.
 */
static void
end_run(session_t *session, fe_end_t why, uint64_t time_ns,
    ended_text_t ended, const char *format, ...)
{
	char text[CM2_ERROR_MESSAGE_MAX];
	va_list arguments;

	take_funnel_end(session, NULL);
	va_start(arguments, format);
	(void)vsnprintf(text, sizeof(text), format, arguments);
	va_end(arguments);
	record_end(session, end_reason(session, why), ended, text);
	fe_end(session->funnel, why, time_ns);
}

/*
 * Put the funnel's own end in the record, if the funnel has ended the run
 * and the record is still empty. A modeled stop's text is its
 * explanation. A breach's text is the funnel's message, prefixed with the
 * frame's type and sequence number when frame, the frame whose funnel
 * call found the breach, is given. Called with that frame right after
 * each funnel call that can end the run, and with NULL before any later
 * end is recorded and before "ended" is written.
 */
static void
take_funnel_end(session_t *session, const felink_frame_t *frame)
{
	const fe_end_info_t *end = fe_ended(session->funnel);
	felink_end_t *record = &session->outcome->end;
	char text[CM2_ERROR_MESSAGE_MAX];

	if (record->reason != NULL || end == NULL)
		return;
	if (end->why == FE_END_STOP || frame == NULL)
		(void)snprintf(text, sizeof(text), "%s", end->error.message);
	else
		(void)snprintf(text, sizeof(text), "%s %llu: %s",
		    felink_type_name((uint8_t)frame->type),
		    (unsigned long long)frame->seq, end->error.message);
	record_end(session, fe_end_name(end->why), ENDED_GIVES_TEXT, text);
	if (end->why == FE_END_STOP) {
		record->has_stop_code = true;
		record->stop_code = end->stop_code;
	}
}

/* Keep the first end in the record; later ones add nothing. */
static void
record_end(session_t *session, const char *reason, ended_text_t ended,
    const char *text)
{
	felink_end_t *record = &session->outcome->end;

	if (record->reason != NULL)
		return;
	record->reason = reason;
	record->text_in_ended = ended == ENDED_GIVES_TEXT;
	(void)strlcpy(record->text, text, sizeof(record->text));
}

/*
 * "ended", once, as soon as the run or the session has ended: the first
 * end's record, and the control stores' digests. Every way the session
 * ends goes through end_run(), and the funnel's own end is taken here at
 * the latest, so the record is never empty here.
 */
static void
report_ended(session_t *session)
{
	const felink_launch_t *launch = session->launch;
	const felink_end_t *record = &session->outcome->end;
	const felink_store_digests_t *store_given;
	felink_store_digests_t store;

	if (session->ended_reported || !run_has_ended(session))
		return;
	take_funnel_end(session, NULL);
	if (record->reason == NULL)
		cm2_fatal("felink: the session ended without end_run()");
	session->ended_reported = true;

	/* A callback that sets no count meets format_store()'s count check. */
	bzero(&store, sizeof(store));
	store_given = NULL;
	if (launch->store_digests != NULL &&
	    launch->store_digests(launch->context, &store))
		store_given = &store;
	(void)felink_control_report_ended(session->control, record->reason,
	    record->has_stop_code ? &record->stop_code : NULL, store_given,
	    record->text_in_ended ? record->text : NULL);
}

/* A line on the diagnostics, if the session has any. */
static void
diagnose(const session_t *session, const char *format, ...)
{
	va_list arguments;

	if (session->launch->diagnostics == NULL)
		return;
	va_start(arguments, format);
	(void)vfprintf(session->launch->diagnostics, format, arguments);
	va_end(arguments);
	(void)fputc('\n', session->launch->diagnostics);
	(void)fflush(session->launch->diagnostics);
}

/*
 * A reply goes out only if it keeps every rule the front end will check;
 * the funnel guarantees that, so a failure here is the machine's own bug.
 * DISCONNECT moves the session to closing; its completion is a time the
 * front end's clock has reached, and so is the last completion before it.
 */
static void
send_reply(session_t *session, const felink_frame_t *request,
    const fe_reply_t *reply)
{
	felink_frame_t frame;
	cm2_error_t error;

	bzero(&frame, sizeof(frame));
	frame.seq = request->seq;
	frame.type = FELINK_REPLY;
	frame.u.reply.completion_ns = reply->completion_ns;
	frame.u.reply.status = reply->status;
	frame.u.reply.data = reply->data;
	frame.u.reply.credit = reply->credit;
	frame.u.reply.irq_levels = reply->irq_levels;
	frame.u.reply.pause = reply->pause;

	cm2_error_clear(&error);
	if (felink_check_reply(&frame.u.reply, request,
	    session->launch->bus_timeout_ns, &error) != CM2_OK)
		cm2_fatal("felink: the funnel gave an invalid reply to %s %llu: "
		    "%s", felink_type_name((uint8_t)request->type),
		    (unsigned long long)request->seq, error.message);
	if (reply->status == FE_DISCONNECT) {
		session->closing_floor_ns = fe_last_completion(session->funnel);
		if (reply->completion_ns > session->closing_floor_ns)
			session->closing_floor_ns = reply->completion_ns;
		session->state = SESSION_CLOSING;
	}
	switch (request->type) {
	case FELINK_ACCESS:
		session->rejectable_stamp_ns = request->u.access.stamp_ns;
		break;
	case FELINK_YIELD:
		session->rejectable_stamp_ns = request->u.yield.stamp_ns;
		break;
	case FELINK_HELLO:
	case FELINK_HELLO_REPLY:
	case FELINK_REPLY:
	case FELINK_DETACH:
	case FELINK_BYE:
		/* felink_check_reply() has refused these above. */
		cm2_fatal("felink: a REPLY to a %s frame",
		    felink_type_name((uint8_t)request->type));
	}
	session->reply_rejectable = true;
	send_frame(session, &frame);
}

/*
 * The reply to a frame the funnel served. A reply of the run, the one
 * that ends it included, goes out between the observer's two calls:
 * before_reply may pace it, after_reply sees the machine at the point the
 * reply was computed at, since the machine does not run in between. A
 * reply to a frame that came after the run had ended goes out alone.
 *
 * The observer's time is the funnel's last completion, not the reply's:
 * a breach's DISCONNECT carries the breaching frame's unchecked stamp,
 * which a breach never makes a completion, so pacing waits at most what
 * the stream's time rules allow, a quantum and a bus timeout.
 */
static void
send_answer(session_t *session, const felink_frame_t *request,
    const fe_reply_t *reply, bool ended_before)
{
	const fe_observer_t *observer = session->launch->observer;
	uint64_t time_ns = fe_last_completion(session->funnel);
	cm2_inspection_t inspection;

	if (ended_before || observer == NULL) {
		send_reply(session, request, reply);
		return;
	}
	if (observer->before_reply != NULL)
		observer->before_reply(observer->context, time_ns);
	send_reply(session, request, reply);
	if (observer->after_reply != NULL) {
		cm2_inspection_init(&inspection, session->launch->observed);
		observer->after_reply(observer->context, &inspection, time_ns);
	}
}

/*
 * The observer's ended, once, as soon as the run has ended and the frame
 * that ended it has been answered, and before the session serves on until
 * BYE. A session that began no stream ends with the funnel's stand-in end,
 * named not-begun, and no handle, since nothing ran.
 */
static void
notify_ended(session_t *session)
{
	const fe_observer_t *observer = session->launch->observer;
	const fe_end_info_t *end = fe_ended(session->funnel);
	cm2_inspection_t inspection;

	if (observer == NULL || observer->ended == NULL || end == NULL ||
	    session->observer_ended)
		return;
	session->observer_ended = true;
	if (!session->outcome->accepted) {
		observer->ended(observer->context, NULL, end->why,
		    FE_OBSERVER_NOT_BEGUN);
		return;
	}
	cm2_inspection_init(&inspection, session->launch->observed);
	observer->ended(observer->context, &inspection, end->why,
	    fe_observer_end_reason(end));
}

/*
 * Every frame the machine sends goes out here, after "ended" if the run
 * or the session has ended.
 */
static void
send_frame(session_t *session, const felink_frame_t *frame)
{
	uint8_t bytes[FELINK_MAX_FRAME_BYTES];
	cm2_error_t error;
	size_t length;

	report_ended(session);
	cm2_error_clear(&error);
	if (felink_check(frame, session->minor, &error) != CM2_OK)
		cm2_fatal("felink: the machine built an invalid %s: %s",
		    felink_type_name((uint8_t)frame->type), error.message);
	length = felink_encode(frame, bytes);
	send_bytes(session, bytes, length);
}

/*
 * Send bytes whole, or lose felink, which ends the session, and return
 * either way: the session's state tells which. The socket is
 * non-blocking, so the machine never blocks inside send(): when the front
 * end's side is full it waits for room (await_room()), and sends on.
 * Nothing but felink's loss stops a frame half sent: a frame is the front
 * end's, and any end the control channel brings while it waits ends the
 * run, not the frame.
 * Any other failure of a send or of its wait, the front end having
 * closed its end or any other error, loses felink at once, as end of
 * file does, with the error as the end's text.
 */
static void
send_bytes(session_t *session, const uint8_t *bytes, size_t length)
{
	ssize_t sent;

	while (length > 0) {
		sent = session->io->send(session->io->context, session->fd,
		    bytes, length);
		if (sent > 0) {
			bytes += sent;
			length -= (size_t)sent;
			continue;
		}
		if (sent < 0 && errno == EINTR)
			continue;
		if (sent < 0 && felink_io_would_block(errno) &&
		    await_room(session))
			continue;
		lose_felink(session, sent < 0 ? errno : EPIPE);
		return;
	}
}

/*
 * Wait for room to send on felink, in a wait that watches the control
 * channel too while requests are read (session_wait()), so a front end
 * that stops reading cannot keep an "end" from ending the run; a request
 * that comes is served, and the wait is over either way. False, with
 * errno, when the wait failed.
 */
static bool
await_room(session_t *session)
{
	session_ready_t ready;

	if (session_wait(session, POLLOUT, -1, &ready) < 0)
		return (errno == EINTR);
	if (ready.control)
		serve_control(session);
	return (true);
}

/*
 * Wait for the rest of a frame that has begun, in a wait that watches the
 * control channel too while requests are read, as await_room() does; a
 * request that comes is served, and the wait is over either way. False,
 * with felink_errno set, when the wait failed.
 */
static bool
await_frame_bytes(session_t *session)
{
	session_ready_t ready;

	if (session_wait(session, POLLIN, -1, &ready) < 0) {
		if (errno == EINTR)
			return (true);
		session->felink_errno = errno;
		return (false);
	}
	if (ready.control)
		serve_control(session);
	return (true);
}

/*
 * Every wait of the session's own: one poll() on felink for
 * felink_events and on the control channel for input while requests are
 * read (requests_are_read()), so this is the one place that leaves the
 * channel out once the run or the session has ended. "ended" goes out
 * first, so that report never waits on a front end. Fills *ready and
 * returns poll()'s result, with errno, when negative.
 */
static int
session_wait(session_t *session, short felink_events, int timeout_ms,
    session_ready_t *ready)
{
	struct pollfd poll_fds[2];
	bool watch_control;
	int result;

	report_ended(session);
	watch_control = requests_are_read(session);
	poll_fds[0] = (struct pollfd){ .fd = session->fd,
	    .events = felink_events };
	/* poll(2) ignores a negative descriptor: the channel left out. */
	poll_fds[1] = (struct pollfd){ .fd = watch_control ?
	    session->control->fd : -1, .events = POLLIN };
	result = session->io->poll(session->io->context, poll_fds, 2,
	    timeout_ms);
	ready->felink = result > 0 && poll_fds[0].revents != 0;
	ready->control = result > 0 && watch_control &&
	    poll_fds[1].revents != 0;
	return (result);
}

/*
 * Fill bytes from the socket, through the receive buffer, waiting for the
 * front end as long as it takes (await_frame_bytes()). The channel is
 * looked at only in that wait, when the rest of the frame has not yet
 * arrived; a request found then is served, so an "end" ends the run even
 * while a front end holds a frame half sent. The frame is still read
 * whole, and answered as any frame after the end.
 */
static receive_result_t
read_bytes(session_t *session, uint8_t *bytes, size_t length)
{
	size_t available, piece;

	while (length > 0) {
		if (session->buffer_start == session->buffer_end) {
			switch (fill_buffer(session)) {
			case FILL_BYTES:
				break;
			case FILL_NOTHING_YET:
				if (!await_frame_bytes(session))
					return (RECEIVE_CLOSED);
				continue;
			case FILL_CLOSED:
				return (RECEIVE_CLOSED);
			}
		}
		available = session->buffer_end - session->buffer_start;
		piece = length < available ? length : available;
		bcopy(session->buffer + session->buffer_start, bytes, piece);
		session->buffer_start += piece;
		bytes += piece;
		length -= piece;
	}
	return (RECEIVE_COMPLETE);
}
